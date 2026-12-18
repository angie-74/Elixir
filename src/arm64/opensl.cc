#include "arm64/opensl.h"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <vector>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>

#include "arm64/internal.h"
#include "mocktail/audio/opensl_runtime_abi.h"

namespace elixir::arm64 {
namespace {
namespace sl = mocktail::audio::opensl_abi;

enum class Kind { Object, Engine, Play, Record, Queue, Volume, Configuration };

struct Description {
  const char* name;
  unsigned count;
  int callback;
  unsigned arity;
};

constexpr unsigned kSlots = sizeof(sl::EngineTable) / sizeof(Word);
constexpr Description kInterfaces[] = {
    {"OpenSL.Object", sizeof(sl::ObjectTable) / sizeof(Word), 4, 6},
    {"OpenSL.Engine", kSlots, -1, 0},
    {"OpenSL.Play", sizeof(sl::PlayTable) / sizeof(Word), 4, 3},
    {"OpenSL.Record", 12, 4, 3},
    {"OpenSL.Queue", sizeof(sl::BufferQueueTable) / sizeof(Word), 3, 2},
    {"OpenSL.Volume", sizeof(sl::VolumeTable) / sizeof(Word), -1, 0},
    {"OpenSL.Configuration", sizeof(sl::AndroidConfigurationTable) / sizeof(Word), -1, 0}};
static_assert(sizeof(sl::DataLocatorOutputMix) == 16 && sizeof(sl::DataSink) == 16);
static_assert(sizeof(sl::BufferQueueTable) == sizeof(sl::AndroidSimpleBufferQueueTable));
static_assert(sizeof(sl::PlayTable) == 12 * sizeof(Word) && kSlots == 15);

const Description& Describe(Kind kind) { return kInterfaces[static_cast<unsigned>(kind)]; }

struct Group {
  unsigned active = 0;
  bool retiring = false;
};

struct Interface {
  std::shared_ptr<Group> group;
  bool recorder = false;
  std::array<Word, kSlots> slots{};
  const Word* table = slots.data();
  Machine* runtime = nullptr;
  Word host = 0;
  Kind kind = Kind::Object;
  Word owner = 0;
  Word engine = 0;
  Word registration = 0;
  Word Guest() { return reinterpret_cast<Word>(&table); }
};

using Proxy = std::shared_ptr<Interface>;

struct Registration {
  Proxy caller;
  void* callback = nullptr;
  Word context = 0;
};

struct Registry {
  std::mutex mutex;
  std::condition_variable changed;
  std::unordered_map<Word, Proxy> interfaces;
  std::unordered_map<Word, Registration> callbacks;
  Word next_id = 1;
};

Registry& State() {
  static auto* state = new Registry;
  return *state;
}

Proxy FindInterface(Machine& runtime, Word guest) {
  auto& state = State();
  std::lock_guard lock(state.mutex);
  auto it = state.interfaces.find(guest);
  if (it == state.interfaces.end() || it->second->runtime != &runtime) return {};
  return it->second;
}

Word GuestLocked(Registry& state, Machine& runtime, Word host) {
  for (const auto& [key, iface] : state.interfaces) {
    if (iface->host == host && iface->runtime == &runtime) return key;
  }
  return 0;
}

Word Wrap(Machine& runtime, Word host, Kind kind, const Proxy& parent, bool recorder, std::string& error) {
  auto& state = State();
  {
    std::lock_guard lock(state.mutex);
    if (const auto guest = GuestLocked(state, runtime, host)) return guest;
  }
  const auto* table = *reinterpret_cast<void* const* const*>(host);
  if (!table) {
    error = "OpenSL ES host returned a null interface table";
    return 0;
  }
  auto iface = std::make_shared<Interface>();
  iface->runtime = &runtime;
  iface->host = host;
  iface->group = parent ? parent->group : std::make_shared<Group>();
  iface->recorder = recorder;
  iface->kind = kind;
  const auto guest = iface->Guest();
  iface->owner = kind == Kind::Object ? guest : parent->owner;
  iface->engine = parent ? parent->engine : guest;
  const auto& type = Describe(kind);
  for (unsigned i = 0; i < type.count; ++i) {
    if (!table[i]) continue;
    const auto service = runtime.Import(type.name, table[i], i);
    if (!service) {
      error = "no ARM64 service slots left for OpenSL ES";
      return 0;
    }
    iface->slots[i] = service;
  }
  std::lock_guard lock(state.mutex);
  if (const auto existing = GuestLocked(state, runtime, host)) return existing;
  state.interfaces.emplace(guest, std::move(iface));
  return guest;
}

bool Registered(Registry& state, const Proxy& caller) {
  const auto it = state.interfaces.find(caller->Guest());
  return it != state.interfaces.end() && it->second == caller;
}

struct ActiveCall {
  std::shared_ptr<Group> held;

  bool Acquire(const Proxy& caller) {
    auto& state = State();
    std::unique_lock lock(state.mutex);
    state.changed.wait(lock, [&] { return !caller->group->retiring || !Registered(state, caller); });
    if (!Registered(state, caller)) return false;
    held = caller->group;
    ++held->active;
    return true;
  }

  ~ActiveCall() {
    if (!held) return;
    auto& state = State();
    std::lock_guard lock(state.mutex);
    if (--held->active == 0 && held->retiring) state.changed.notify_all();
  }
};

void Destroy(const Proxy& object) {
  auto& state = State();
  const auto guest = object->Guest();
  auto& group = *object->group;
  std::vector<sl::Object> recorders;
  {
    std::unique_lock lock(state.mutex);
    state.changed.wait(lock, [&] { return !group.retiring || !Registered(state, object); });
    if (!Registered(state, object)) return;
    if (guest == object->engine) recorders.reserve(state.interfaces.size());
    group.retiring = true;
    state.changed.wait(lock, [&] { return group.active == 0; });
    for (auto it = state.interfaces.begin(); it != state.interfaces.end();) {
      const auto& iface = it->second;
      if (iface->owner == guest || iface->engine == guest) {
        if (iface->recorder && iface != object) recorders.push_back(reinterpret_cast<sl::Object>(iface->host));
        state.callbacks.erase(iface->registration);
        it = state.interfaces.erase(it);
      } else {
        ++it;
      }
    }
  }
  state.changed.notify_all();
  for (auto recorder : recorders) (*recorder)->Destroy(recorder);
  const auto host = reinterpret_cast<sl::Object>(object->host);
  (*host)->Destroy(host);
  {
    std::lock_guard lock(state.mutex);
    group.retiring = false;
  }
  state.changed.notify_all();
}

bool Identify(Machine& runtime, Word iid, Kind& kind) {
  if (!iid || !runtime.api.symbol) return false;
  struct Id { const char* name; Kind kind; };
  constexpr Id ids[] = {
      {"SL_IID_ENGINE", Kind::Engine}, {"SL_IID_ANDROIDSIMPLEBUFFERQUEUE", Kind::Queue},
      {"SL_IID_BUFFERQUEUE", Kind::Queue}, {"SL_IID_PLAY", Kind::Play}, {"SL_IID_RECORD", Kind::Record},
      {"SL_IID_VOLUME", Kind::Volume}, {"SL_IID_ANDROIDCONFIGURATION", Kind::Configuration}};
  for (const auto& id : ids) {
    auto* slot = runtime.api.symbol(runtime.api.context, "libOpenSLES.so", id.name);
    if (!slot) continue;
    const auto expected = *static_cast<const sl::InterfaceId*>(slot);
    const auto actual = reinterpret_cast<sl::InterfaceId>(iid);
    if (expected && (actual == expected || std::memcmp(actual, expected, sizeof(sl::InterfaceIdValue)) == 0)) {
      kind = id.kind;
      return true;
    }
  }
  return false;
}

void Invoke(Word host, const void* token, Word event = 0, Word result = 0, Word parameter = 0,
            Word pointer = 0) noexcept {
  auto& state = State();
  Registration binding;
  {
    std::lock_guard lock(state.mutex);
    auto it = state.callbacks.find(reinterpret_cast<Word>(token));
    if (it == state.callbacks.end() || it->second.caller->host != host) return;
    binding = it->second;
    if (pointer) pointer = GuestLocked(state, *binding.caller->runtime, pointer);
  }
  if (binding.caller->runtime->stopping.load(std::memory_order_acquire)) return;
  CallFrame call{{binding.caller->Guest(), binding.context, event, result, parameter, pointer}};
  CallHost(binding.callback, call);
}

void MOCKTAIL_OPENSL_API_ENTRY QueueCallback(sl::AndroidSimpleBufferQueue caller, void* token) {
  Invoke(reinterpret_cast<Word>(caller), token);
}

void MOCKTAIL_OPENSL_API_ENTRY PlayCallback(sl::Play caller, void* token, sl::Uint32 event) {
  Invoke(reinterpret_cast<Word>(caller), token, event);
}

void MOCKTAIL_OPENSL_API_ENTRY ObjectCallback(sl::Object caller, const void* token, sl::Uint32 event,
                                             sl::Result result, sl::Uint32 parameter, void* pointer) {
  Invoke(reinterpret_cast<Word>(caller), token, event, result, parameter, reinterpret_cast<Word>(pointer));
}

void Register(const Gate& gate, CallFrame& frame, const Proxy& caller) {
  auto& state = State();
  Word id = 0;
  if (frame.gp[1]) {
    const auto arity = Describe(caller->kind).arity;
    auto* callback = caller->runtime->Callback(frame.gp[1], false, arity);
    if (!callback) {
      frame.gp[0] = sl::kResultParameterInvalid;
      return;
    }
    std::lock_guard lock(state.mutex);
    id = state.next_id++;
    state.callbacks.emplace(id, Registration{caller, callback, frame.gp[2]});
    frame.gp[1] = arity == 6 ? reinterpret_cast<Word>(&ObjectCallback) :
                  arity == 3 ? reinterpret_cast<Word>(&PlayCallback) : reinterpret_cast<Word>(&QueueCallback);
    frame.gp[2] = id;
  }
  CallHost(gate.fn, frame);
  std::lock_guard lock(state.mutex);
  if (static_cast<sl::Result>(frame.gp[0]) == sl::kResultSuccess && state.interfaces.count(caller->Guest())) {
    state.callbacks.erase(caller->registration);
    caller->registration = id;
  } else {
    state.callbacks.erase(id);
  }
}

void ReturnInterface(Machine& runtime, const Gate& gate, CallFrame& frame, const Proxy& caller, unsigned argument,
                     Kind kind, std::string& error) {
  auto* output = reinterpret_cast<void*>(frame.gp[argument]);
  if (!output) {
    frame.gp[0] = sl::kResultParameterInvalid;
    return;
  }
  Word host = 0;
  frame.gp[argument] = reinterpret_cast<Word>(&host);
  CallHost(gate.fn, frame);
  if (argument != 0) frame.gp[argument] = reinterpret_cast<Word>(output);
  Word guest = 0;
  if (static_cast<sl::Result>(frame.gp[0]) == sl::kResultSuccess) {
    if (host) {
      const bool recorder = caller && caller->kind == Kind::Engine && gate.index == 3;
      guest = Wrap(runtime, host, kind, caller, recorder, error);
      if (!guest && kind == Kind::Object) {
        const auto object = reinterpret_cast<sl::Object>(host);
        (*object)->Destroy(object);
      }
    }
    if (!guest) frame.gp[0] = sl::kResultInternalError;
  }
  std::memcpy(output, &guest, sizeof(guest));
}

void CreateObject(Machine& runtime, const Gate& gate, CallFrame& frame, const Proxy& caller, std::string& error) {
  sl::DataSink sink{};
  sl::DataLocatorOutputMix locator{};
  Proxy mix;
  const unsigned output = gate.index == 4 ? 4 : 3;
  const Word original = frame.gp[output];
  if ((gate.index == 2 || gate.index == 4) && original) {
    std::memcpy(&sink, reinterpret_cast<const void*>(original), sizeof(sink));
    if (sink.locator && *static_cast<const sl::Uint32*>(sink.locator) == sl::kDataLocatorOutputMix) {
      std::memcpy(&locator, sink.locator, sizeof(locator));
      mix = FindInterface(runtime, reinterpret_cast<Word>(locator.output_mix));
      if (!mix || mix->kind != Kind::Object || mix->engine != caller->engine) {
        frame.gp[0] = sl::kResultParameterInvalid;
        return;
      }
      locator.output_mix = reinterpret_cast<sl::Object>(mix->host);
      sink.locator = &locator;
      frame.gp[output] = reinterpret_cast<Word>(&sink);
    }
  }
  ReturnInterface(runtime, gate, frame, caller, 1, Kind::Object, error);
  frame.gp[output] = original;
}
}

void ReleaseOpenSl(Machine& runtime) {
  auto& state = State();
  for (;;) {
    Proxy engine;
    {
      std::lock_guard lock(state.mutex);
      for (const auto& [guest, candidate] : state.interfaces) {
        if (candidate->runtime == &runtime && guest == candidate->engine) {
          engine = candidate;
          break;
        }
      }
    }
    if (!engine) return;
    Destroy(engine);
  }
}

bool OpenSl(Machine& runtime, const Gate& gate, CallFrame& frame, std::string& error) {
  if (gate.name.empty() || (gate.name.front() != 's' && gate.name.front() != 'O')) return false;
  if (gate.name == "slCreateEngine") {
    ReturnInterface(runtime, gate, frame, {}, 0, Kind::Object, error);
    return true;
  }
  if (gate.name == "slQueryNumSupportedEngineInterfaces" || gate.name == "slQuerySupportedEngineInterfaces") {
    CallHost(gate.fn, frame);
    return true;
  }
  if (gate.name.rfind("OpenSL.", 0) != 0) return false;
  auto caller = FindInterface(runtime, frame.gp[0]);
  if (!caller || gate.name != Describe(caller->kind).name || gate.index >= Describe(caller->kind).count || !gate.fn) {
    frame.gp[0] = sl::kResultParameterInvalid;
    return true;
  }
  if (caller->kind == Kind::Object && gate.index == 6) {
    Destroy(caller);
    frame.gp[0] = 0;
    return true;
  }
  ActiveCall dispatch;
  if (!dispatch.Acquire(caller) || (*reinterpret_cast<void* const* const*>(caller->host))[gate.index] != gate.fn) {
    frame.gp[0] = sl::kResultParameterInvalid;
    return true;
  }
  frame.gp[0] = caller->host;
  if (caller->kind == Kind::Object && gate.index == 3) {
    Kind kind;
    if (!frame.gp[1] || !frame.gp[2]) {
      frame.gp[0] = sl::kResultParameterInvalid;
    } else if (!Identify(runtime, frame.gp[1], kind)) {
      std::memset(reinterpret_cast<void*>(frame.gp[2]), 0, sizeof(Word));
      frame.gp[0] = sl::kResultFeatureUnsupported;
    } else {
      ReturnInterface(runtime, gate, frame, caller, 2, kind, error);
    }
  } else if (static_cast<int>(gate.index) == Describe(caller->kind).callback) {
    Register(gate, frame, caller);
  } else if (caller->kind == Kind::Engine && gate.index < 10) {
    CreateObject(runtime, gate, frame, caller, error);
  } else {
    CallHost(gate.fn, frame);
  }
  return true;
}

}
