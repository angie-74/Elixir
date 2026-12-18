#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "arm64/bridge.h"
#include "arm64/cpu/machine.h"
#include "arm64/elf/image.h"
#include "arm64/runtime.h"

namespace elixir::arm64 {

using Word = std::uint64_t;
using cpu::Registers;

struct Gate {
  std::string name;
  void* fn = nullptr;
  unsigned index = 0;
  unsigned callback = 0;
  unsigned va_list = 0;
};

struct GuestStack {
  unsigned char* memory = nullptr;
  Word base = 0;
  Word end = 0;
  Word tp = 0;
  Word cursor = 0;
  unsigned depth = 0;
  void* env = nullptr;
  const void* env_table = nullptr;
  Word guest_env = 0;
  GuestStack();
  ~GuestStack();
};

class Machine {
 public:
  explicit Machine(Lookup lookup);
  bool Open(const std::filesystem::path& library, std::string& error);
  void* Callback(Word address, bool jni = false, unsigned arity = 6);
  bool Call(Registers& regs, std::string& error, const Word* extra = nullptr, unsigned count = 0);
  Word Import(const std::string& name, void* address, unsigned index = 0);
  Word Env(void* value, bool vm);
  Word Export(std::string_view name) const { return image->Find(name); }
  void Report(const std::string& error);
  Lookup api;
  std::unique_ptr<elf::Image> image;
  std::atomic<bool> stopping{};
  static thread_local GuestStack stack;

 private:
  static bool Service(void* context, std::uint32_t id, Registers& regs, std::string& error);
  static void Reverse(void*, Word address, CallFrame&, const Word*);
  bool Dispatch(const Gate& gate, Registers& regs, CallFrame& frame, std::string& error);
  bool Jni(const Gate& gate, CallFrame& frame, std::string& error);
  bool Loader(const Gate& gate, CallFrame& frame, std::string& error);
  bool Syscall(Registers& regs, std::string& error);
  void* Host(const char* lib, const char* name);
  Word LookupGuest(const char* lib, const char* name);
  struct CallbackInfo {
    Machine* machine;
    bool jni;
    unsigned arity;
  };
  std::recursive_mutex mutex;
  std::unordered_map<Word, CallbackInfo> callbacks;
  std::unordered_map<Word, Word> guest_callbacks;
  std::unordered_map<std::string, std::size_t> gate_ids;
  std::unordered_map<std::string, std::unique_ptr<std::string>> libraries;
  std::unordered_map<Word, std::string> library_keys;
  std::vector<Word> vm_slots;
  std::vector<Word> env_slots;
  void* vm_host = nullptr;
  Word vm_guest = 0;
  Word canary = 0;
  static constexpr unsigned kSlots = 8192;
  alignas(16) std::array<std::array<std::uint32_t,2>, kSlots> stubs{};
  std::array<Gate, kSlots> gates{};
  std::atomic<unsigned> stub_count{};
};
}
