// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/webkit_bridge.h"

#include <windows.h>
#include <objbase.h>
#include <wrl.h>

#include <WebView2.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "abi/sysv_abi.h"
#include "mac/bridge_rules.h"
#include "mac/sdl_bridge.h"
#include "platform/windows/guest_tls.h"

namespace {

using elixir::abi::SysvFn;
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Json = nlohmann::json;

constexpr std::uint64_t kViewType = 0x5765625669657700ull;
constexpr int kPolicyNavigation = 0;
constexpr int kPolicyNewWindow = 1;
constexpr int kPolicyResponse = 2;
constexpr int kLoadStarted = 0;
constexpr int kLoadRedirected = 1;
constexpr int kLoadCommitted = 2;
constexpr int kLoadFinished = 3;
constexpr int kNavigationLinkClicked = 0;
constexpr int kNavigationOther = 5;
constexpr std::uint32_t kNetworkErrors = 1;
constexpr std::uint32_t kPolicyErrors = 2;
constexpr int kNetworkErrorFailed = 399;
constexpr int kNetworkErrorCancelled = 302;
constexpr int kPolicyErrorCannotShow = 101;
constexpr int kMatchFunction = 8;
constexpr int kMatchData = 16;
constexpr int kScriptAtDocumentEnd = 1;
constexpr int kScriptTopFrameOnly = 1;
constexpr std::size_t kLargestMessageBytes = 1u << 20;
constexpr std::size_t kLargestScriptResultBytes = 8u << 20;
constexpr char kSessionCookieName[] = ".ROBLOSECURITY";

void EnterGuest() noexcept {
  if (elixir::platform::CurrentGuestThread() == nullptr) elixir::platform::EnsureGuestThread();
}

std::wstring Wide(std::string_view text) {
  if (text.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring wide(static_cast<std::size_t>(size > 0 ? size : 0), L'\0');
  if (size > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
  return wide;
}

std::string Narrow(const wchar_t* text) {
  if (text == nullptr || text[0] == 0) return {};
  const int length = static_cast<int>(wcslen(text));
  const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
  std::string narrow(static_cast<std::size_t>(size > 0 ? size : 0), '\0');
  if (size > 0) WideCharToMultiByte(CP_UTF8, 0, text, length, narrow.data(), size, nullptr, nullptr);
  return narrow;
}

std::string Taken(LPWSTR text) {
  std::string value = Narrow(text);
  if (text != nullptr) CoTaskMemFree(text);
  return value;
}

char* Copied(const std::string& text) {
  char* copy = static_cast<char*>(std::malloc(text.size() + 1));
  if (copy != nullptr) std::memcpy(copy, text.c_str(), text.size() + 1);
  return copy;
}

std::string Text(const char* text) { return text != nullptr ? std::string(text) : std::string(); }

enum class Kind {
  kPlain,
  kDate,
  kValue,
  kRequest,
  kAction,
  kResponse,
  kDecision,
  kUserScript,
  kContentManager,
  kSettings,
  kWindow,
  kView,
  kResult,
};

struct Object {
  explicit Object(Kind kind) : kind(kind) {}
  Object(const Object&) = default;
  Object& operator=(const Object&) = default;
  virtual ~Object() = default;
  Kind kind;
  long refs = 1;
};

void Release(Object* object) {
  if (object != nullptr && --object->refs == 0) delete object;
}

template <typename T>
T* As(void* pointer, Kind kind) {
  auto* object = static_cast<Object*>(pointer);
  return object != nullptr && object->kind == kind ? static_cast<T*>(object) : nullptr;
}

struct Handler {
  std::uint64_t id = 0;
  std::string name;
  void* function = nullptr;
  void* data = nullptr;
};

struct Emitter : Object {
  using Object::Object;
  std::vector<Handler> handlers;
};

struct Date : Object {
  Date() : Object(Kind::kDate) {}
  long long seconds = 0;
};

struct Cookie {
  std::string name;
  std::string value;
  std::string domain;
  std::string path;
  bool secure = false;
  bool expiring = false;
  Date expires;
};

bool SameCookie(const Cookie& a, const Cookie& b) {
  const auto path = [](const Cookie& cookie) { return cookie.path.empty() ? std::string("/") : cookie.path; };
  return a.name == b.name && a.domain == b.domain && path(a) == path(b);
}

struct Value : Object {
  enum class Type { kUndefined, kNull, kBoolean, kNumber, kString, kOther };
  Value() : Object(Kind::kValue) {}
  Type type = Type::kUndefined;
  bool boolean = false;
  double number = 0.0;
  std::string text;
};

struct Request : Object {
  Request() : Object(Kind::kRequest) {}
  std::string uri;
  std::vector<std::pair<std::string, std::string>> headers;
};

struct Action : Object {
  Action() : Object(Kind::kAction) {}
  ~Action() override { Release(request); }
  Request* request = nullptr;
  int type = kNavigationOther;
};

struct Response : Object {
  Response() : Object(Kind::kResponse) {}
  std::string uri;
  unsigned status = 200;
};

struct Decision : Object {
  Decision() : Object(Kind::kDecision) {}
  ~Decision() override {
    if (!decided && decide) decide(false);
    Release(action);
    Release(response);
  }
  int kind = kPolicyNavigation;
  Action* action = nullptr;
  Response* response = nullptr;
  bool decided = false;
  std::function<void(bool)> decide;
};

void Trace(const std::string& line);

void Decide(Decision* decision, bool use) {
  if (decision == nullptr || decision->decided) return;
  decision->decided = true;
  Trace(std::string("a decision of kind ") + std::to_string(decision->kind) + (use ? ": go on" : ": stop"));
  if (!decision->decide) return;
  const std::function<void(bool)> decide = std::move(decision->decide);
  decision->decide = nullptr;
  decide(use);
}

struct UserScript : Object {
  UserScript() : Object(Kind::kUserScript) {}
  std::string source;
  bool top_frame_only = false;
  bool at_end = false;
};

struct View;

struct ContentManager : Emitter {
  ContentManager() : Emitter(Kind::kContentManager) {}
  ~ContentManager() override;
  std::vector<UserScript> scripts;
  std::vector<std::string> names;
  std::vector<View*> views;
};

struct Settings : Object {
  Settings() : Object(Kind::kSettings) {}
  View* view = nullptr;
  std::string user_agent;
  bool developer = false;
};

struct Window : Object {
  Window() : Object(Kind::kWindow) {}
  ~Window() override;
  View* view = nullptr;
  unsigned id = 0;
};

struct View : Emitter {
  View() : Emitter(Kind::kView) { settings.view = this; }
  ~View() override;
  unsigned serial = 0;
  ContentManager* manager = nullptr;
  Settings settings;
  Window* window = nullptr;
  ComPtr<ICoreWebView2Controller> controller;
  ComPtr<ICoreWebView2> webview;
  HWND parent = nullptr;
  RECT bounds{0, 0, 1, 1};
  double raster = 1.0;
  bool shown = false;
  bool was_shown = false;
  bool dark = false;
  bool creating = false;
  int installing = 0;
  int scripts_generation = 0;
  std::vector<std::wstring> script_ids;
  std::vector<std::function<void(View*)>> pending;
  std::string uri;
  std::string title;
  bool can_go_back = false;
  bool can_go_forward = false;
  double zoom = 1.0;
  std::string asked_uri;
  std::string going_to;
  std::uint64_t current = 0;
  std::uint64_t started = ~0ull;
  std::uint64_t committed = ~0ull;
  std::vector<std::uint64_t> dropped;
  bool own_page_pending = false;
  bool own_page = false;

  bool Dropped(std::uint64_t navigation) const {
    return std::find(dropped.begin(), dropped.end(), navigation) != dropped.end();
  }
  void Drop(std::uint64_t navigation) {
    if (!Dropped(navigation)) dropped.push_back(navigation);
    if (dropped.size() > 32) dropped.erase(dropped.begin());
  }
};

struct Result : Object {
  Result() : Object(Kind::kResult) {}
  ~Result() override {
    Release(value);
    for (Cookie* cookie : cookies) delete cookie;
  }
  Value* value = nullptr;
  bool failed = false;
  std::string message;
  std::vector<Cookie*> cookies;
};

struct GuestError {
  std::uint32_t domain;
  int code;
  char* message;
};

struct GuestList {
  void* data;
  GuestList* next;
  GuestList* previous;
};

struct State {
  ComPtr<ICoreWebView2Environment> environment;
  bool starting = false;
  bool unavailable = false;
  bool com_ready = false;
  std::wstring folder;
  std::vector<View*> views;
  std::deque<std::function<void()>> queue;
  std::vector<Cookie> cookies;
  unsigned next_serial = 1;
  unsigned next_window = 1;
  std::uint64_t next_handler = 1;
  void (*note)(const std::string& line) = nullptr;
  Object session{Kind::kPlain};
  Object cookie_manager{Kind::kPlain};
  Object display_manager{Kind::kPlain};
  Object display{Kind::kPlain};
};

State& Shared() {
  static State* state = new State();
  return *state;
}

void Note(const std::string& line) {
  if (Shared().note != nullptr) {
    Shared().note("web pages: " + line);
  } else {
    std::fprintf(stderr, "[elixir] web pages: %s\n", line.c_str());
  }
}

bool Tracing() {
  static const bool on = GetEnvironmentVariableW(L"ELIXIR_WEB_TRACE", nullptr, 0) != 0;
  return on;
}

void Trace(const std::string& line) {
  if (Tracing()) Note("trace: " + line);
}

std::string Hex(HRESULT result) {
  char text[16];
  std::snprintf(text, sizeof(text), "0x%08lX", static_cast<unsigned long>(result));
  return text;
}

View* FindView(unsigned serial) {
  for (View* view : Shared().views) {
    if (view->serial == serial) return view;
  }
  return nullptr;
}

void Post(std::function<void()> work) {
  Shared().queue.push_back(std::move(work));
  elixir::mac::WakeEventLoop();
}

std::vector<Handler> HandlersFor(const Emitter* emitter, std::string_view name) {
  std::vector<Handler> found;
  for (const Handler& handler : emitter->handlers) {
    if (handler.name == name) found.push_back(handler);
  }
  return found;
}

void PostLoadChanged(unsigned serial, int event) {
  Post([serial, event] {
    View* view = FindView(serial);
    if (view == nullptr) return;
    ++view->refs;
    for (const Handler& handler : HandlersFor(view, "load-changed")) {
      EnterGuest();
      reinterpret_cast<SysvFn<void(void*, int, void*)>>(handler.function)(view, event, handler.data);
    }
    Release(view);
  });
}

void PostLoadFailed(unsigned serial, int event, std::string uri, std::uint32_t domain, int code, std::string message) {
  Post([serial, event, uri = std::move(uri), domain, code, message = std::move(message)] {
    View* view = FindView(serial);
    if (view == nullptr) return;
    ++view->refs;
    for (const Handler& handler : HandlersFor(view, "load-failed")) {
      auto* error = new GuestError{domain, code, Copied(message)};
      EnterGuest();
      reinterpret_cast<SysvFn<int(void*, int, const char*, GuestError*, void*)>>(handler.function)(
          view, event, uri.c_str(), error, handler.data);
      std::free(error->message);
      delete error;
    }
    Release(view);
  });
}

void PostDecision(unsigned serial, int kind, std::string uri, int type, unsigned status,
                  std::function<void(bool)> decide) {
  Post([serial, kind, uri = std::move(uri), type, status, decide = std::move(decide)]() mutable {
    View* view = FindView(serial);
    if (view == nullptr) {
      if (decide) decide(false);
      return;
    }
    auto* decision = new Decision();
    decision->kind = kind;
    decision->decide = std::move(decide);
    if (kind == kPolicyResponse) {
      decision->response = new Response();
      decision->response->uri = uri;
      decision->response->status = status;
    } else {
      decision->action = new Action();
      decision->action->type = type;
      decision->action->request = new Request();
      decision->action->request->uri = uri;
    }
    ++view->refs;
    int handled = 0;
    for (const Handler& handler : HandlersFor(view, "decide-policy")) {
      EnterGuest();
      handled = reinterpret_cast<SysvFn<int(void*, void*, int, void*)>>(handler.function)(view, decision, kind,
                                                                                         handler.data);
      if (handled != 0) break;
    }
    if (handled == 0) Decide(decision, true);
    Release(decision);
    Release(view);
  });
}

void MarkStarted(View* view) {
  if (view->started == view->current) return;
  view->started = view->current;
  PostLoadChanged(view->serial, kLoadStarted);
}

std::string WithoutFragment(const std::string& uri) { return uri.substr(0, uri.find('#')); }

std::function<void(bool)> StopsWhenDeclined(unsigned serial, std::uint64_t navigation) {
  return [serial, navigation](bool use) {
    if (use) return;
    View* view = FindView(serial);
    if (view == nullptr) return;
    view->Drop(navigation);
    if (view->current == navigation && view->webview != nullptr) view->webview->Stop();
  };
}

void StartWithoutAsking(View* view, const std::string& uri) {
  if (view->started == view->current) return;
  PostDecision(view->serial, kPolicyNavigation, uri, kNavigationOther, 0,
               StopsWhenDeclined(view->serial, view->current));
  MarkStarted(view);
}

void RunPending(View* view) {
  if (view->webview == nullptr || view->installing != 0) return;
  std::vector<std::function<void(View*)>> pending = std::move(view->pending);
  view->pending.clear();
  const unsigned serial = view->serial;
  for (const std::function<void(View*)>& work : pending) {
    View* live = FindView(serial);
    if (live == nullptr || live->webview == nullptr) return;
    work(live);
  }
}

void StartView(View* view);

void Run(View* view, std::function<void(View*)> work) {
  if (view->webview != nullptr && view->installing == 0 && view->pending.empty()) {
    work(view);
    return;
  }
  view->pending.push_back(std::move(work));
  if (view->webview == nullptr) StartView(view);
}

std::string Wrapped(const UserScript& script) {
  std::string source = script.source;
  if (script.at_end) {
    source = "document.addEventListener('DOMContentLoaded',function(){" + source + "\n});";
  }
  if (script.top_frame_only) source = "if(window.top===window){" + source + "\n}";
  return source;
}

void InstallScripts(View* view) {
  if (view->webview == nullptr) return;
  for (const std::wstring& id : view->script_ids) view->webview->RemoveScriptToExecuteOnDocumentCreated(id.c_str());
  view->script_ids.clear();
  std::vector<std::string> sources;
  if (view->manager != nullptr) {
    sources.push_back(elixir::mac::MessageHandlerScript(view->manager->names));
    for (const UserScript& script : view->manager->scripts) sources.push_back(Wrapped(script));
  }
  const int generation = ++view->scripts_generation;
  const unsigned serial = view->serial;
  view->installing = static_cast<int>(sources.size());
  for (const std::string& source : sources) {
    View* asked = FindView(serial);
    if (asked == nullptr || asked->webview == nullptr || asked->scripts_generation != generation) return;
    const HRESULT added = asked->webview->AddScriptToExecuteOnDocumentCreated(
        Wide(source).c_str(),
        Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [serial, generation](HRESULT error, LPCWSTR id) -> HRESULT {
              View* live = FindView(serial);
              if (live == nullptr) return S_OK;
              if (generation != live->scripts_generation) {
                if (SUCCEEDED(error) && id != nullptr && live->webview != nullptr) {
                  live->webview->RemoveScriptToExecuteOnDocumentCreated(id);
                }
                return S_OK;
              }
              if (live->installing > 0) --live->installing;
              if (SUCCEEDED(error) && id != nullptr) live->script_ids.emplace_back(id);
              RunPending(live);
              return S_OK;
            })
            .Get());
    if (FAILED(added)) {
      View* live = FindView(serial);
      if (live != nullptr && live->scripts_generation == generation && live->installing > 0) --live->installing;
    }
  }
  if (View* live = FindView(serial); live != nullptr && live->scripts_generation == generation) RunPending(live);
}

void ApplySettings(View* view) {
  if (view->webview == nullptr) return;
  ComPtr<ICoreWebView2Settings> settings;
  if (FAILED(view->webview->get_Settings(&settings)) || settings == nullptr) return;
  settings->put_AreDevToolsEnabled(view->settings.developer ? TRUE : FALSE);
  settings->put_IsStatusBarEnabled(FALSE);
  settings->put_IsBuiltInErrorPageEnabled(FALSE);
  ComPtr<ICoreWebView2Settings2> agent;
  if (!view->settings.user_agent.empty() && SUCCEEDED(settings.As(&agent)) && agent != nullptr) {
    agent->put_UserAgent(Wide(view->settings.user_agent).c_str());
  }
  ComPtr<ICoreWebView2Settings4> filling;
  if (SUCCEEDED(settings.As(&filling)) && filling != nullptr) {
    filling->put_IsPasswordAutosaveEnabled(FALSE);
    filling->put_IsGeneralAutofillEnabled(FALSE);
  }
}

void ApplyBackground(View* view) {
  ComPtr<ICoreWebView2Controller2> colours;
  if (view->controller == nullptr || FAILED(view->controller.As(&colours)) || colours == nullptr) return;
  colours->put_DefaultBackgroundColor(view->dark ? COREWEBVIEW2_COLOR{255, 32, 32, 32}
                                                 : COREWEBVIEW2_COLOR{255, 255, 255, 255});
}

bool GameIsInFront(HWND window) {
  return window != nullptr && GetForegroundWindow() == GetAncestor(window, GA_ROOT);
}

void ApplyPlace(View* view) {
  if (view->controller == nullptr) return;
  ComPtr<ICoreWebView2Controller3> scaling;
  if (SUCCEEDED(view->controller.As(&scaling)) && scaling != nullptr) {
    double current = 0.0;
    scaling->get_RasterizationScale(&current);
    if (std::fabs(current - view->raster) > 0.001) scaling->put_RasterizationScale(view->raster);
  }
  view->controller->put_Bounds(view->bounds);
  const bool show = view->shown && view->parent != nullptr;
  if (show == view->was_shown) return;
  view->was_shown = show;
  view->controller->put_IsVisible(show ? TRUE : FALSE);
  if (!GameIsInFront(view->parent)) return;
  if (show) {
    view->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
  } else {
    SetFocus(view->parent);
  }
}

ComPtr<ICoreWebView2CookieManager> Cookies() {
  for (View* view : Shared().views) {
    if (view->webview == nullptr) continue;
    ComPtr<ICoreWebView2_2> second;
    ComPtr<ICoreWebView2CookieManager> manager;
    if (SUCCEEDED(view->webview.As(&second)) && second != nullptr && SUCCEEDED(second->get_CookieManager(&manager)) &&
        manager != nullptr) {
      return manager;
    }
  }
  return nullptr;
}

void StoreCookie(ICoreWebView2CookieManager* manager, const Cookie& cookie) {
  ComPtr<ICoreWebView2Cookie> made;
  if (FAILED(manager->CreateCookie(Wide(cookie.name).c_str(), Wide(cookie.value).c_str(), Wide(cookie.domain).c_str(),
                                   Wide(cookie.path.empty() ? std::string("/") : cookie.path).c_str(), &made)) ||
      made == nullptr) {
    return;
  }
  made->put_IsSecure(cookie.secure ? TRUE : FALSE);
  if (cookie.name == kSessionCookieName) made->put_IsHttpOnly(TRUE);
  if (cookie.expiring) made->put_Expires(static_cast<double>(cookie.expires.seconds));
  manager->AddOrUpdateCookie(made.Get());
}

void RememberCookie(const Cookie& cookie) {
  std::vector<Cookie>& known = Shared().cookies;
  known.erase(std::remove_if(known.begin(), known.end(),
                             [&cookie](const Cookie& other) { return SameCookie(other, cookie); }),
              known.end());
  known.push_back(cookie);
}

void ForgetCookie(const Cookie& cookie) {
  std::vector<Cookie>& known = Shared().cookies;
  known.erase(std::remove_if(known.begin(), known.end(),
                             [&cookie](const Cookie& other) { return SameCookie(other, cookie); }),
              known.end());
}

Value* ValueOf(const Json& json) {
  auto* value = new Value();
  if (json.is_null()) {
    value->type = Value::Type::kNull;
  } else if (json.is_boolean()) {
    value->type = Value::Type::kBoolean;
    value->boolean = json.get<bool>();
  } else if (json.is_number()) {
    value->type = Value::Type::kNumber;
    value->number = json.get<double>();
  } else if (json.is_string()) {
    value->type = Value::Type::kString;
    value->text = json.get<std::string>();
  } else {
    value->type = Value::Type::kOther;
    value->text = json.dump();
  }
  return value;
}

void OnWebMessage(unsigned serial, ICoreWebView2WebMessageReceivedEventArgs* args) {
  View* view = FindView(serial);
  if (view == nullptr || view->manager == nullptr) return;
  LPWSTR raw_source = nullptr;
  args->get_Source(&raw_source);
  const std::string source = Taken(raw_source);
  if (!elixir::mac::PageMayUseHandlers(source, view->own_page)) return;
  LPWSTR raw = nullptr;
  if (FAILED(args->get_WebMessageAsJson(&raw)) || raw == nullptr) return;
  const std::string text = Taken(raw);
  if (text.size() > kLargestMessageBytes) return;
  const Json message = Json::parse(text, nullptr, false, false);
  if (message.is_discarded() || !message.is_object() || !message.contains("handler") ||
      !message["handler"].is_string()) {
    return;
  }
  const std::string name = message["handler"].get<std::string>();
  ContentManager* manager = view->manager;
  if (std::find(manager->names.begin(), manager->names.end(), name) == manager->names.end()) return;
  Value* body = ValueOf(message.contains("body") ? message["body"] : Json());
  Post([serial, name, body] {
    View* live = FindView(serial);
    if (live != nullptr && live->manager != nullptr) {
      ContentManager* target = live->manager;
      ++target->refs;
      for (const Handler& handler : HandlersFor(target, "script-message-received::" + name)) {
        EnterGuest();
        reinterpret_cast<SysvFn<void(void*, void*, void*)>>(handler.function)(target, body, handler.data);
      }
      Release(target);
    }
    Release(body);
  });
}

void WatchPage(View* view) {
  const unsigned serial = view->serial;
  ICoreWebView2* page = view->webview.Get();
  EventRegistrationToken token{};
  page->add_NavigationStarting(
      Callback<ICoreWebView2NavigationStartingEventHandler>(
          [serial](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            View* live = FindView(serial);
            if (live == nullptr) return S_OK;
            LPWSTR raw = nullptr;
            args->get_Uri(&raw);
            const std::string uri = Taken(raw);
            BOOL redirected = FALSE;
            args->get_IsRedirected(&redirected);
            BOOL by_user = FALSE;
            args->get_IsUserInitiated(&by_user);
            const int type = by_user != FALSE ? kNavigationLinkClicked : kNavigationOther;
            UINT64 navigation = 0;
            args->get_NavigationId(&navigation);
            const bool own_page = live->own_page_pending && uri.rfind("data:text/html", 0) == 0;
            if (!elixir::mac::PageMayLoad(uri, live->own_page_pending)) {
              args->put_Cancel(TRUE);
              live->Drop(navigation);
              Note("a page that may not be shown here was not loaded (" + elixir::mac::PageForLog(uri) + ")");
              PostDecision(serial, kPolicyNavigation, uri, type, 0, nullptr);
              return S_OK;
            }
            Trace("view " + std::to_string(serial) + ": navigation " + std::to_string(navigation) +
                  (redirected != FALSE ? " is sent on to " : " starts for ") + elixir::mac::PageForLog(uri));
            live->own_page_pending = false;
            live->own_page = own_page;
            live->going_to = uri;
            if (redirected != FALSE && navigation == live->current) {
              live->asked_uri.clear();
              PostDecision(serial, kPolicyNavigation, uri, type, 0, StopsWhenDeclined(serial, navigation));
              PostLoadChanged(serial, kLoadRedirected);
              return S_OK;
            }
            live->current = navigation;
            if (elixir::mac::IsSecurePage(uri)) {
              live->asked_uri = WithoutFragment(uri);
            } else {
              live->asked_uri.clear();
              PostDecision(serial, kPolicyNavigation, uri, type, 0, StopsWhenDeclined(serial, navigation));
              MarkStarted(live);
            }
            return S_OK;
          })
          .Get(),
      &token);
  page->add_FrameNavigationStarting(
      Callback<ICoreWebView2NavigationStartingEventHandler>(
          [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            LPWSTR raw = nullptr;
            args->get_Uri(&raw);
            if (!elixir::mac::FrameMayLoad(Taken(raw))) args->put_Cancel(TRUE);
            return S_OK;
          })
          .Get(),
      &token);
  page->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT);
  page->add_WebResourceRequested(
      Callback<ICoreWebView2WebResourceRequestedEventHandler>(
          [serial](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
            View* live = FindView(serial);
            if (live == nullptr || live->asked_uri.empty()) return S_OK;
            ComPtr<ICoreWebView2WebResourceRequest> request;
            if (FAILED(args->get_Request(&request)) || request == nullptr) return S_OK;
            LPWSTR raw = nullptr;
            request->get_Uri(&raw);
            if (WithoutFragment(Taken(raw)) != live->asked_uri) return S_OK;
            live->asked_uri.clear();
            Trace("view " + std::to_string(serial) + ": its request waits for the app's word");
            const std::string uri = live->going_to;
            const std::uint64_t navigation = live->current;
            ComPtr<ICoreWebView2Deferral> deferral;
            if (FAILED(args->GetDeferral(&deferral)) || deferral == nullptr) {
              StartWithoutAsking(live, uri);
              return S_OK;
            }
            ComPtr<ICoreWebView2WebResourceRequestedEventArgs> held(args);
            PostDecision(serial, kPolicyNavigation, uri, kNavigationOther, 0,
                         [serial, navigation, held, deferral](bool use) {
                           View* decided = FindView(serial);
                           if (!use) {
                             if (decided != nullptr) decided->Drop(navigation);
                             ComPtr<ICoreWebView2WebResourceResponse> nothing;
                             if (Shared().environment != nullptr &&
                                 SUCCEEDED(Shared().environment->CreateWebResourceResponse(
                                     nullptr, 204, L"No Content", L"", &nothing)) &&
                                 nothing != nullptr) {
                               held->put_Response(nothing.Get());
                             }
                           }
                           deferral->Complete();
                           if (use && decided != nullptr && decided->current == navigation) MarkStarted(decided);
                         });
            return S_OK;
          })
          .Get(),
      &token);
  page->add_ContentLoading(Callback<ICoreWebView2ContentLoadingEventHandler>(
                               [serial](ICoreWebView2*, ICoreWebView2ContentLoadingEventArgs* args) -> HRESULT {
                                 View* live = FindView(serial);
                                 if (live == nullptr) return S_OK;
                                 UINT64 navigation = 0;
                                 args->get_NavigationId(&navigation);
                                 BOOL error_page = FALSE;
                                 args->get_IsErrorPage(&error_page);
                                 if (error_page != FALSE || navigation != live->current || live->Dropped(navigation)) {
                                   return S_OK;
                                 }
                                 Trace("view " + std::to_string(serial) + ": navigation " +
                                       std::to_string(navigation) + " shows its content");
                                 StartWithoutAsking(live, live->going_to);
                                 live->committed = navigation;
                                 PostLoadChanged(serial, kLoadCommitted);
                                 return S_OK;
                               })
                               .Get(),
                           &token);
  page->add_SourceChanged(Callback<ICoreWebView2SourceChangedEventHandler>(
                              [serial](ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
                                View* live = FindView(serial);
                                if (live == nullptr) return S_OK;
                                LPWSTR raw = nullptr;
                                sender->get_Source(&raw);
                                live->uri = Taken(raw);
                                return S_OK;
                              })
                              .Get(),
                          &token);
  page->add_HistoryChanged(Callback<ICoreWebView2HistoryChangedEventHandler>(
                               [serial](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                                 View* live = FindView(serial);
                                 if (live == nullptr) return S_OK;
                                 BOOL back = FALSE;
                                 BOOL forward = FALSE;
                                 sender->get_CanGoBack(&back);
                                 sender->get_CanGoForward(&forward);
                                 live->can_go_back = back != FALSE;
                                 live->can_go_forward = forward != FALSE;
                                 return S_OK;
                               })
                               .Get(),
                           &token);
  page->add_DocumentTitleChanged(Callback<ICoreWebView2DocumentTitleChangedEventHandler>(
                                     [serial](ICoreWebView2* sender, IUnknown*) -> HRESULT {
                                       View* live = FindView(serial);
                                       if (live == nullptr) return S_OK;
                                       LPWSTR raw = nullptr;
                                       sender->get_DocumentTitle(&raw);
                                       live->title = Taken(raw);
                                       return S_OK;
                                     })
                                     .Get(),
                                 &token);
  page->add_NavigationCompleted(
      Callback<ICoreWebView2NavigationCompletedEventHandler>(
          [serial](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
            View* live = FindView(serial);
            if (live == nullptr) return S_OK;
            UINT64 navigation = 0;
            args->get_NavigationId(&navigation);
            if (navigation == live->current) live->asked_uri.clear();
            if (live->Dropped(navigation)) {
              live->dropped.erase(std::remove(live->dropped.begin(), live->dropped.end(), navigation),
                                  live->dropped.end());
              return S_OK;
            }
            if (navigation != live->current) return S_OK;
            BOOL success = FALSE;
            args->get_IsSuccess(&success);
            COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
            args->get_WebErrorStatus(&status);
            int http = 0;
            ComPtr<ICoreWebView2NavigationCompletedEventArgs2> more;
            if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&more))) && more != nullptr) more->get_HttpStatusCode(&http);
            Trace("view " + std::to_string(serial) + ": navigation " + std::to_string(navigation) +
                  (success != FALSE ? " ended well" : " ended badly") + ", web status " +
                  std::to_string(static_cast<int>(status)) + ", HTTP " + std::to_string(http));
            const bool committed = live->committed == navigation;
            const std::string uri = committed && !live->uri.empty() ? live->uri : live->going_to;
            StartWithoutAsking(live, uri);
            if (success != FALSE || (http >= 400 && committed)) {
              if (!committed) {
                live->committed = navigation;
                PostLoadChanged(serial, kLoadCommitted);
              }
              PostDecision(serial, kPolicyResponse, uri, kNavigationOther,
                           http > 0 ? static_cast<unsigned>(http) : 200u, nullptr);
              PostLoadChanged(serial, kLoadFinished);
              return S_OK;
            }
            const bool cancelled = status == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED ||
                                   status == COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED;
            PostLoadFailed(serial, committed ? kLoadCommitted : kLoadStarted, uri, kNetworkErrors,
                           cancelled ? kNetworkErrorCancelled : kNetworkErrorFailed,
                           cancelled ? "the load was cancelled" : "the page could not be loaded");
            return S_OK;
          })
          .Get(),
      &token);
  page->add_NewWindowRequested(
      Callback<ICoreWebView2NewWindowRequestedEventHandler>(
          [serial](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
            args->put_Handled(TRUE);
            LPWSTR raw = nullptr;
            args->get_Uri(&raw);
            const std::string uri = Taken(raw);
            PostDecision(serial, kPolicyNewWindow, uri, kNavigationOther, 0, [serial, uri](bool use) {
              if (!use) return;
              Post([serial, uri] {
                View* opener = FindView(serial);
                if (opener == nullptr) return;
                auto* action = new Action();
                action->request = new Request();
                action->request->uri = uri;
                ++opener->refs;
                for (const Handler& handler : HandlersFor(opener, "create")) {
                  EnterGuest();
                  reinterpret_cast<SysvFn<void*(void*, void*, void*)>>(handler.function)(opener, action, handler.data);
                }
                Release(opener);
                Release(action);
              });
            });
            return S_OK;
          })
          .Get(),
      &token);
  page->add_WebMessageReceived(
      Callback<ICoreWebView2WebMessageReceivedEventHandler>(
          [serial](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            OnWebMessage(serial, args);
            return S_OK;
          })
          .Get(),
      &token);
  page->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
                              [serial](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*) -> HRESULT {
                                Post([serial] {
                                  View* live = FindView(serial);
                                  if (live == nullptr) return;
                                  ++live->refs;
                                  for (const Handler& handler : HandlersFor(live, "web-process-terminated")) {
                                    EnterGuest();
                                    reinterpret_cast<SysvFn<void(void*, int, void*)>>(handler.function)(live, 0,
                                                                                                      handler.data);
                                  }
                                  Release(live);
                                });
                                return S_OK;
                              })
                              .Get(),
                          &token);
  page->add_PermissionRequested(
      Callback<ICoreWebView2PermissionRequestedEventHandler>(
          [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
            args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
            return S_OK;
          })
          .Get(),
      &token);
  ComPtr<ICoreWebView2_4> downloads;
  if (SUCCEEDED(view->webview.As(&downloads)) && downloads != nullptr) {
    downloads->add_DownloadStarting(
        Callback<ICoreWebView2DownloadStartingEventHandler>(
            [](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
              args->put_Cancel(TRUE);
              args->put_Handled(TRUE);
              Note("a download that a page asked for was not started");
              return S_OK;
            })
            .Get(),
        &token);
  }
  ComPtr<ICoreWebView2_18> launches;
  if (SUCCEEDED(view->webview.As(&launches)) && launches != nullptr) {
    launches->add_LaunchingExternalUriScheme(
        Callback<ICoreWebView2LaunchingExternalUriSchemeEventHandler>(
            [](ICoreWebView2*, ICoreWebView2LaunchingExternalUriSchemeEventArgs* args) -> HRESULT {
              args->put_Cancel(TRUE);
              return S_OK;
            })
            .Get(),
        &token);
  }
}

void FailPending(View* view) {
  view->pending.clear();
  PostLoadFailed(view->serial, kLoadStarted, view->uri, kPolicyErrors, kPolicyErrorCannotShow,
                 "web pages cannot be shown on this PC");
}

bool EnsureEnvironment() {
  State& state = Shared();
  if (state.environment != nullptr) return true;
  if (state.unavailable) return false;
  if (state.starting) return true;
  if (!state.com_ready) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (com == RPC_E_CHANGED_MODE) {
      state.unavailable = true;
      Note("none can be shown: Roblox's main thread cannot host them on this PC");
      return false;
    }
    state.com_ready = true;
  }
  state.starting = true;
  Trace("asking for the WebView2 environment on thread " + std::to_string(GetCurrentThreadId()));
  const HRESULT started = CreateCoreWebView2EnvironmentWithOptions(
      nullptr, state.folder.empty() ? nullptr : state.folder.c_str(), nullptr,
      Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
          [](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
            State& shared = Shared();
            shared.starting = false;
            Trace("the WebView2 environment answered " + Hex(result));
            const std::vector<View*> views = shared.views;
            if (FAILED(result) || environment == nullptr) {
              shared.unavailable = true;
              Note("none can be shown: Microsoft Edge WebView2 could not start");
              for (View* view : views) FailPending(view);
              return S_OK;
            }
            shared.environment = environment;
            for (View* view : views) {
              if (!view->pending.empty() || view->parent != nullptr) StartView(view);
            }
            return S_OK;
          })
          .Get());
  Trace("the request for the environment returned " + Hex(started));
  if (FAILED(started)) {
    state.starting = false;
    state.unavailable = true;
    Note("none can be shown: Microsoft Edge WebView2 is not installed on this PC");
    return false;
  }
  return true;
}

void StartView(View* view) {
  if (view->webview != nullptr || view->creating) return;
  if (view->parent == nullptr) view->parent = static_cast<HWND>(elixir::mac::FirstWindowHandle());
  Trace("view " + std::to_string(view->serial) + ": starting, " +
        (view->parent != nullptr ? "it has a window" : "no window yet"));
  if (view->parent == nullptr) return;
  const unsigned asking = view->serial;
  if (!EnsureEnvironment()) {
    if (FindView(asking) == view) FailPending(view);
    return;
  }
  State& state = Shared();
  if (FindView(asking) != view || state.environment == nullptr || view->webview != nullptr || view->creating) return;
  ComPtr<ICoreWebView2Environment10> environment;
  ComPtr<ICoreWebView2ControllerOptions> options;
  if (FAILED(state.environment.As(&environment)) || environment == nullptr ||
      FAILED(environment->CreateCoreWebView2ControllerOptions(&options)) || options == nullptr ||
      FAILED(options->put_IsInPrivateModeEnabled(TRUE))) {
    if (!state.unavailable) Note("none can be shown: this version of Microsoft Edge WebView2 is too old");
    state.unavailable = true;
    FailPending(view);
    return;
  }
  view->creating = true;
  const unsigned serial = view->serial;
  const HRESULT asked = environment->CreateCoreWebView2ControllerWithOptions(
      view->parent, options.Get(),
      Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
          [serial](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
            View* live = FindView(serial);
            if (live == nullptr) {
              if (controller != nullptr) controller->Close();
              return S_OK;
            }
            live->creating = false;
            Trace("view " + std::to_string(serial) + ": its controller answered " + Hex(result));
            const bool first = Cookies() == nullptr;
            if (FAILED(result) || controller == nullptr || FAILED(controller->get_CoreWebView2(&live->webview)) ||
                live->webview == nullptr) {
              Note("a view for a page could not be made");
              FailPending(live);
              return S_OK;
            }
            live->controller = controller;
            live->was_shown = false;
            controller->put_IsVisible(FALSE);
            controller->put_ZoomFactor(live->zoom);
            ComPtr<ICoreWebView2Controller3> scaling;
            if (SUCCEEDED(live->controller.As(&scaling)) && scaling != nullptr) {
              scaling->put_ShouldDetectMonitorScaleChanges(FALSE);
            }
            ApplyBackground(live);
            ApplySettings(live);
            WatchPage(live);
            if (ComPtr<ICoreWebView2CookieManager> cookies = Cookies(); first && cookies != nullptr) {
              for (const Cookie& cookie : Shared().cookies) StoreCookie(cookies.Get(), cookie);
            }
            ApplyPlace(live);
            InstallScripts(live);
            return S_OK;
          })
          .Get());
  Trace("view " + std::to_string(serial) + ": the request for its controller returned " + Hex(asked));
  if (FAILED(asked)) {
    view->creating = false;
    FailPending(view);
  }
}

void CloseView(View* view) {
  if (view->controller != nullptr) view->controller->Close();
  view->controller = nullptr;
  view->webview = nullptr;
  view->creating = false;
  view->was_shown = false;
  view->installing = 0;
  ++view->scripts_generation;
  view->pending.clear();
  view->script_ids.clear();
}

ContentManager::~ContentManager() {
  for (View* view : views) view->manager = nullptr;
}

Window::~Window() {
  if (view != nullptr) {
    view->window = nullptr;
    CloseView(view);
  }
}

View::~View() {
  CloseView(this);
  State& state = Shared();
  state.views.erase(std::remove(state.views.begin(), state.views.end(), this), state.views.end());
  if (manager != nullptr) {
    manager->views.erase(std::remove(manager->views.begin(), manager->views.end(), this), manager->views.end());
    Release(manager);
  }
  if (window != nullptr) window->view = nullptr;
}

void RefreshScripts(ContentManager* manager) {
  for (View* view : std::vector<View*>(manager->views)) {
    if (view->webview == nullptr) continue;
    InstallScripts(view);
    view->webview->ExecuteScript(Wide(elixir::mac::MessageHandlerScript(manager->names)).c_str(), nullptr);
  }
}

void Complete(void* source, void* callback, void* data, Result* result) {
  if (callback == nullptr) {
    Release(result);
    return;
  }
  Post([source, callback, data, result] {
    EnterGuest();
    reinterpret_cast<SysvFn<void(void*, void*, void*)>>(callback)(source, result, data);
    Release(result);
  });
}

ELIXIR_SYSV int elixir_webkit_g_main_context_iteration(void*, int) {
  State& state = Shared();
  static bool seen = false;
  if (!seen) {
    seen = true;
    Trace("the Mac engine's loop reached the web views on thread " + std::to_string(GetCurrentThreadId()));
  }
  if (state.queue.empty()) return 0;
  const std::function<void()> work = std::move(state.queue.front());
  state.queue.pop_front();
  work();
  return 1;
}

ELIXIR_SYSV void elixir_webkit_g_set_prgname(const char*) {}

ELIXIR_SYSV void* elixir_webkit_g_object_ref(void* object) {
  if (object != nullptr) ++static_cast<Object*>(object)->refs;
  return object;
}

ELIXIR_SYSV void* elixir_webkit_g_object_ref_sink(void* object) { return object; }

ELIXIR_SYSV void elixir_webkit_g_object_unref(void* object) {
  State& state = Shared();
  if (object == &state.session || object == &state.cookie_manager || object == &state.display_manager ||
      object == &state.display) {
    return;
  }
  Release(static_cast<Object*>(object));
}

ELIXIR_SYSV std::uint64_t elixir_webkit_g_signal_connect_data(void* instance, const char* name, void* function,
                                                             void* data, void*, int) {
  auto* object = static_cast<Object*>(instance);
  if (object == nullptr || name == nullptr || function == nullptr ||
      (object->kind != Kind::kView && object->kind != Kind::kContentManager)) {
    return 0;
  }
  auto* emitter = static_cast<Emitter*>(object);
  Handler handler;
  handler.id = Shared().next_handler++;
  handler.name = name;
  handler.function = function;
  handler.data = data;
  emitter->handlers.push_back(handler);
  return handler.id;
}

ELIXIR_SYSV std::uint32_t elixir_webkit_g_signal_handlers_disconnect_matched(void* instance, int mask, std::uint32_t,
                                                                            std::uint32_t, void*, void* function,
                                                                            void* data) {
  auto* object = static_cast<Object*>(instance);
  if (object == nullptr || (object->kind != Kind::kView && object->kind != Kind::kContentManager)) return 0;
  auto* emitter = static_cast<Emitter*>(object);
  const std::size_t before = emitter->handlers.size();
  emitter->handlers.erase(std::remove_if(emitter->handlers.begin(), emitter->handlers.end(),
                                         [&](const Handler& handler) {
                                           if ((mask & kMatchFunction) != 0 && handler.function != function) return false;
                                           if ((mask & kMatchData) != 0 && handler.data != data) return false;
                                           return (mask & (kMatchFunction | kMatchData)) != 0;
                                         }),
                          emitter->handlers.end());
  return static_cast<std::uint32_t>(before - emitter->handlers.size());
}

ELIXIR_SYSV void elixir_webkit_g_error_free(GuestError* error) {
  if (error == nullptr) return;
  std::free(error->message);
  delete error;
}

ELIXIR_SYSV const char* elixir_webkit_g_quark_to_string(std::uint32_t quark) {
  return quark == kPolicyErrors ? "WebKitPolicyError" : "WebKitNetworkError";
}

ELIXIR_SYSV void elixir_webkit_g_free(void* memory) { std::free(memory); }

ELIXIR_SYSV void elixir_webkit_g_list_free(GuestList* list) {
  while (list != nullptr) {
    GuestList* next = list->next;
    delete list;
    list = next;
  }
}

ELIXIR_SYSV void* elixir_webkit_g_date_time_new_from_unix_utc(std::int64_t seconds) {
  auto* date = new Date();
  date->seconds = seconds;
  return date;
}

ELIXIR_SYSV std::int64_t elixir_webkit_g_date_time_to_unix(void* date) {
  const Date* value = As<Date>(date, Kind::kDate);
  return value != nullptr ? value->seconds : 0;
}

ELIXIR_SYSV void elixir_webkit_g_date_time_unref(void* date) { Release(static_cast<Object*>(date)); }

ELIXIR_SYSV void* elixir_webkit_g_object_new(std::uint64_t type, const char* first, void* first_value,
                                            const char* second, void* second_value, const char*) {
  if (type != kViewType) return nullptr;
  auto* view = new View();
  State& state = Shared();
  view->serial = state.next_serial++;
  const auto take = [view](const char* name, void* value) {
    if (name == nullptr || std::strcmp(name, "user-content-manager") != 0) return;
    ContentManager* manager = As<ContentManager>(value, Kind::kContentManager);
    if (manager == nullptr) return;
    ++manager->refs;
    view->manager = manager;
    manager->views.push_back(view);
  };
  take(first, first_value);
  if (first != nullptr) take(second, second_value);
  state.views.push_back(view);
  return view;
}

ELIXIR_SYSV void elixir_webkit_gtk_disable_setlocale() {}

ELIXIR_SYSV int elixir_webkit_gtk_init_check() {
  Trace("the Mac engine starts its web views on thread " + std::to_string(GetCurrentThreadId()));
  return 1;
}

ELIXIR_SYSV void* elixir_webkit_gtk_window_new() {
  auto* window = new Window();
  window->id = Shared().next_window++;
  return window;
}

ELIXIR_SYSV void elixir_webkit_gtk_window_set_child(void* window, void* child) {
  Window* target = As<Window>(window, Kind::kWindow);
  View* view = As<View>(child, Kind::kView);
  if (target == nullptr || view == nullptr) return;
  target->view = view;
  view->window = target;
}

ELIXIR_SYSV void elixir_webkit_gtk_window_set_decorated(void*, int) {}
ELIXIR_SYSV void elixir_webkit_gtk_window_set_default_size(void*, int, int) {}

ELIXIR_SYSV void elixir_webkit_gtk_window_present(void* window) {
  Window* target = As<Window>(window, Kind::kWindow);
  if (target != nullptr && target->view != nullptr) StartView(target->view);
}

ELIXIR_SYSV void elixir_webkit_gtk_window_destroy(void* window) { Release(As<Window>(window, Kind::kWindow)); }
ELIXIR_SYSV void elixir_webkit_gtk_widget_realize(void*) {}

ELIXIR_SYSV int elixir_webkit_gtk_widget_grab_focus(void* widget) {
  View* view = As<View>(widget, Kind::kView);
  if (view != nullptr && view->controller != nullptr && view->shown) {
    view->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
  }
  return 1;
}

ELIXIR_SYSV void elixir_webkit_gtk_widget_add_css_class(void*, const char*) {}
ELIXIR_SYSV void* elixir_webkit_gtk_css_provider_new() { return new Object(Kind::kPlain); }
ELIXIR_SYSV void elixir_webkit_gtk_css_provider_load_from_string(void*, const char*) {}
ELIXIR_SYSV void elixir_webkit_gtk_style_context_add_provider_for_display(void*, void*, std::uint32_t) {}
ELIXIR_SYSV void* elixir_webkit_gtk_widget_get_native(void* widget) { return widget; }
ELIXIR_SYSV void* elixir_webkit_gtk_native_get_surface(void* native) { return native; }
ELIXIR_SYSV void elixir_webkit_gdk_set_allowed_backends(const char*) {}
ELIXIR_SYSV void elixir_webkit_gdk_gl_context_clear_current() {}
ELIXIR_SYSV void* elixir_webkit_gdk_display_manager_get() { return &Shared().display_manager; }
ELIXIR_SYSV void* elixir_webkit_gdk_display_manager_get_default_display(void*) { return &Shared().display; }
ELIXIR_SYSV void* elixir_webkit_gdk_wayland_surface_get_wl_surface(void* surface) { return surface; }

ELIXIR_SYSV std::uint32_t elixir_webkit_wl_proxy_get_id(void* proxy) {
  const Window* window = As<Window>(proxy, Kind::kWindow);
  return window != nullptr ? window->id : 0;
}

ELIXIR_SYSV std::uint64_t elixir_webkit_webkit_web_view_get_type() { return kViewType; }
ELIXIR_SYSV void* elixir_webkit_webkit_network_session_new(const char*, const char*) { return &Shared().session; }

ELIXIR_SYSV void* elixir_webkit_webkit_network_session_get_cookie_manager(void*) {
  return &Shared().cookie_manager;
}

ELIXIR_SYSV void* elixir_webkit_webkit_user_content_manager_new() { return new ContentManager(); }

ELIXIR_SYSV void elixir_webkit_webkit_user_content_manager_add_script(void* manager, void* script) {
  ContentManager* target = As<ContentManager>(manager, Kind::kContentManager);
  const UserScript* source = As<UserScript>(script, Kind::kUserScript);
  if (target == nullptr || source == nullptr) return;
  UserScript copy;
  copy.source = source->source;
  copy.top_frame_only = source->top_frame_only;
  copy.at_end = source->at_end;
  target->scripts.push_back(copy);
  RefreshScripts(target);
}

ELIXIR_SYSV void elixir_webkit_webkit_user_content_manager_remove_all_scripts(void* manager) {
  ContentManager* target = As<ContentManager>(manager, Kind::kContentManager);
  if (target == nullptr) return;
  target->scripts.clear();
  RefreshScripts(target);
}

ELIXIR_SYSV void* elixir_webkit_webkit_user_script_new(const char* source, int frames, int time, const char* const*,
                                                      const char* const*) {
  auto* script = new UserScript();
  script->source = Text(source);
  script->top_frame_only = frames == kScriptTopFrameOnly;
  script->at_end = time == kScriptAtDocumentEnd;
  return script;
}

ELIXIR_SYSV void elixir_webkit_webkit_user_script_unref(void* script) { Release(static_cast<Object*>(script)); }

ELIXIR_SYSV int elixir_webkit_webkit_user_content_manager_register_script_message_handler(void* manager,
                                                                                         const char* name,
                                                                                         const char*) {
  ContentManager* target = As<ContentManager>(manager, Kind::kContentManager);
  const std::string wanted = Text(name);
  if (target == nullptr || !elixir::mac::IsHandlerName(wanted)) return 0;
  if (std::find(target->names.begin(), target->names.end(), wanted) == target->names.end()) {
    target->names.push_back(wanted);
    RefreshScripts(target);
  }
  return 1;
}

ELIXIR_SYSV void elixir_webkit_webkit_user_content_manager_unregister_script_message_handler(void* manager,
                                                                                            const char* name,
                                                                                            const char*) {
  ContentManager* target = As<ContentManager>(manager, Kind::kContentManager);
  if (target == nullptr) return;
  const std::string gone = Text(name);
  const std::size_t before = target->names.size();
  target->names.erase(std::remove(target->names.begin(), target->names.end(), gone), target->names.end());
  if (target->names.size() != before) RefreshScripts(target);
}

ELIXIR_SYSV int elixir_webkit_webkit_web_view_can_go_back(void* widget) {
  const View* view = As<View>(widget, Kind::kView);
  return view != nullptr && view->can_go_back ? 1 : 0;
}

ELIXIR_SYSV int elixir_webkit_webkit_web_view_can_go_forward(void* widget) {
  const View* view = As<View>(widget, Kind::kView);
  return view != nullptr && view->can_go_forward ? 1 : 0;
}

ELIXIR_SYSV void elixir_webkit_webkit_web_view_go_back(void* widget) {
  View* view = As<View>(widget, Kind::kView);
  if (view != nullptr && view->webview != nullptr) view->webview->GoBack();
}

ELIXIR_SYSV void elixir_webkit_webkit_web_view_go_forward(void* widget) {
  View* view = As<View>(widget, Kind::kView);
  if (view != nullptr && view->webview != nullptr) view->webview->GoForward();
}

ELIXIR_SYSV void* elixir_webkit_webkit_web_view_get_settings(void* widget) {
  View* view = As<View>(widget, Kind::kView);
  return view != nullptr ? &view->settings : nullptr;
}

ELIXIR_SYSV void elixir_webkit_webkit_web_view_set_zoom_level(void* widget, double level) {
  View* view = As<View>(widget, Kind::kView);
  if (view == nullptr || !std::isfinite(level) || level < 0.25 || level > 5.0) return;
  view->zoom = level;
  if (view->controller != nullptr) view->controller->put_ZoomFactor(level);
}

ELIXIR_SYSV void elixir_webkit_webkit_settings_set_user_agent(void* settings, const char* agent) {
  Settings* target = As<Settings>(settings, Kind::kSettings);
  if (target == nullptr) return;
  target->user_agent = Text(agent);
  if (target->view != nullptr) ApplySettings(target->view);
}

ELIXIR_SYSV void elixir_webkit_webkit_settings_set_enable_developer_extras(void* settings, int enabled) {
  Settings* target = As<Settings>(settings, Kind::kSettings);
  if (target == nullptr) return;
  target->developer = enabled != 0;
  if (target->view != nullptr) ApplySettings(target->view);
}

ELIXIR_SYSV void elixir_webkit_webkit_settings_set_enable_tabs_to_links(void*, int) {}
ELIXIR_SYSV void elixir_webkit_webkit_settings_set_allow_file_access_from_file_urls(void*, int) {}
ELIXIR_SYSV void elixir_webkit_webkit_settings_set_allow_universal_access_from_file_urls(void*, int) {}
ELIXIR_SYSV void elixir_webkit_webkit_settings_set_enable_write_console_messages_to_stdout(void*, int) {}

ELIXIR_SYSV void* elixir_webkit_webkit_uri_request_new(const char* uri) {
  auto* request = new Request();
  request->uri = Text(uri);
  return request;
}

ELIXIR_SYSV void* elixir_webkit_webkit_uri_request_get_http_headers(void* request) {
  return As<Request>(request, Kind::kRequest);
}

ELIXIR_SYSV void elixir_webkit_soup_message_headers_replace(void* headers, const char* name, const char* value) {
  Request* request = As<Request>(headers, Kind::kRequest);
  const std::string field = Text(name);
  const std::string text = Text(value);
  if (request == nullptr || field.empty()) return;
  const auto plain = [](const std::string& part, bool is_name) {
    for (const char c : part) {
      const unsigned char byte = static_cast<unsigned char>(c);
      if (byte < 0x20 || byte == 0x7F) return false;
      if (is_name && (c == ':' || c == ' ')) return false;
    }
    return true;
  };
  if (!plain(field, true) || !plain(text, false)) return;
  for (auto& [existing, existing_value] : request->headers) {
    if (_stricmp(existing.c_str(), field.c_str()) == 0) {
      existing_value = text;
      return;
    }
  }
  request->headers.emplace_back(field, text);
}

void Navigate(View* view, const std::string& uri, const std::vector<std::pair<std::string, std::string>>& headers) {
  std::wstring fields;
  for (const auto& [name, value] : headers) {
    if (_stricmp(name.c_str(), "Host") == 0 || _stricmp(name.c_str(), "Content-Length") == 0 ||
        _stricmp(name.c_str(), "Connection") == 0 || _stricmp(name.c_str(), "Cookie") == 0 ||
        _stricmp(name.c_str(), "User-Agent") == 0) {
      continue;
    }
    fields += Wide(name) + L": " + Wide(value) + L"\r\n";
  }
  ComPtr<ICoreWebView2_2> second;
  ComPtr<ICoreWebView2Environment2> environment;
  ComPtr<ICoreWebView2WebResourceRequest> request;
  if (!fields.empty() && SUCCEEDED(view->webview.As(&second)) && second != nullptr &&
      SUCCEEDED(Shared().environment.As(&environment)) && environment != nullptr &&
      SUCCEEDED(environment->CreateWebResourceRequest(Wide(uri).c_str(), L"GET", nullptr, fields.c_str(), &request)) &&
      request != nullptr && SUCCEEDED(second->NavigateWithWebResourceRequest(request.Get()))) {
    return;
  }
  view->webview->Navigate(Wide(uri).c_str());
}

ELIXIR_SYSV void elixir_webkit_webkit_web_view_load_request(void* widget, void* request) {
  View* view = As<View>(widget, Kind::kView);
  const Request* asked = As<Request>(request, Kind::kRequest);
  if (view == nullptr || asked == nullptr) return;
  const std::string uri = asked->uri;
  if (!elixir::mac::PageMayLoad(uri, false)) {
    Note("a page that may not be shown here was not loaded (" + elixir::mac::PageForLog(uri) + ")");
    PostDecision(view->serial, kPolicyNavigation, uri, kNavigationOther, 0, nullptr);
    PostLoadFailed(view->serial, kLoadStarted, uri, kPolicyErrors, kPolicyErrorCannotShow,
                   "this address cannot be shown");
    return;
  }
  if (view->uri.empty()) view->uri = uri;
  const std::vector<std::pair<std::string, std::string>> headers = asked->headers;
  Run(view, [uri, headers](View* live) { Navigate(live, uri, headers); });
}

ELIXIR_SYSV void elixir_webkit_webkit_web_view_load_html(void* widget, const char* html, const char*) {
  View* view = As<View>(widget, Kind::kView);
  if (view == nullptr) return;
  const std::string page = Text(html);
  Run(view, [page](View* live) {
    live->own_page_pending = true;
    if (FAILED(live->webview->NavigateToString(Wide(page).c_str()))) live->own_page_pending = false;
  });
}

ELIXIR_SYSV void elixir_webkit_webkit_web_view_reload(void* widget) {
  View* view = As<View>(widget, Kind::kView);
  if (view != nullptr && view->webview != nullptr) view->webview->Reload();
}

ELIXIR_SYSV const char* elixir_webkit_webkit_web_view_get_title(void* widget) {
  const View* view = As<View>(widget, Kind::kView);
  return view != nullptr ? view->title.c_str() : "";
}

ELIXIR_SYSV int elixir_webkit_webkit_script_dialog_get_dialog_type(void*) { return 0; }
ELIXIR_SYSV const char* elixir_webkit_webkit_script_dialog_get_message(void*) { return ""; }
ELIXIR_SYSV const char* elixir_webkit_webkit_script_dialog_prompt_get_default_text(void*) { return ""; }
ELIXIR_SYSV void elixir_webkit_webkit_script_dialog_prompt_set_text(void*, const char*) {}
ELIXIR_SYSV void elixir_webkit_webkit_script_dialog_confirm_set_confirmed(void*, int) {}

ELIXIR_SYSV void elixir_webkit_webkit_web_view_stop_loading(void* widget) {
  View* view = As<View>(widget, Kind::kView);
  if (view == nullptr) return;
  view->pending.clear();
  if (view->webview != nullptr) view->webview->Stop();
}

ELIXIR_SYSV const char* elixir_webkit_webkit_web_view_get_uri(void* widget) {
  const View* view = As<View>(widget, Kind::kView);
  return view != nullptr ? view->uri.c_str() : "";
}

struct GuestColour {
  float red;
  float green;
  float blue;
  float alpha;
};

ELIXIR_SYSV void elixir_webkit_webkit_web_view_set_background_color(void* widget, const void* colour) {
  View* view = As<View>(widget, Kind::kView);
  if (view == nullptr || colour == nullptr) return;
  view->dark = static_cast<const GuestColour*>(colour)->alpha < 0.5f;
  ApplyBackground(view);
}
ELIXIR_SYSV void elixir_webkit_webkit_web_view_execute_editing_command(void*, const char*) {}

ELIXIR_SYSV void elixir_webkit_webkit_web_view_evaluate_javascript(void* widget, const char* script,
                                                                  std::int64_t length, const char*, const char*,
                                                                  void*, void* callback, void* data) {
  View* view = As<View>(widget, Kind::kView);
  if (view == nullptr || script == nullptr) return;
  const std::string source = length >= 0 ? std::string(script, static_cast<std::size_t>(length)) : std::string(script);
  const unsigned serial = view->serial;
  Run(view, [source, serial, callback, data](View* live) {
    const HRESULT asked = live->webview->ExecuteScript(
        Wide(source).c_str(),
        Callback<ICoreWebView2ExecuteScriptCompletedHandler>([serial, callback, data](HRESULT error,
                                                                                    LPCWSTR json) -> HRESULT {
          auto* result = new Result();
          const std::string text = Narrow(json);
          const Json parsed = text.size() <= kLargestScriptResultBytes ? Json::parse(text, nullptr, false, false)
                                                                       : Json(Json::value_t::discarded);
          if (FAILED(error) || parsed.is_discarded()) {
            result->failed = true;
            result->message = "the script could not be run";
          } else {
            result->value = ValueOf(parsed);
          }
          Complete(FindView(serial), callback, data, result);
          return S_OK;
        }).Get());
    if (FAILED(asked)) {
      auto* result = new Result();
      result->failed = true;
      result->message = "the script could not be run";
      Complete(live, callback, data, result);
    }
  });
}

ELIXIR_SYSV void* elixir_webkit_webkit_web_view_evaluate_javascript_finish(void*, void* result, GuestError** error) {
  Result* done = As<Result>(result, Kind::kResult);
  if (done == nullptr || done->failed || done->value == nullptr) {
    if (error != nullptr) {
      *error = new GuestError{kNetworkErrors, kNetworkErrorFailed,
                              Copied(done != nullptr ? done->message : std::string("no result"))};
    }
    return nullptr;
  }
  ++done->value->refs;
  return done->value;
}

ELIXIR_SYSV void elixir_webkit_webkit_policy_decision_use(void* decision) {
  Decide(As<Decision>(decision, Kind::kDecision), true);
}

ELIXIR_SYSV void elixir_webkit_webkit_policy_decision_ignore(void* decision) {
  Decide(As<Decision>(decision, Kind::kDecision), false);
}

ELIXIR_SYSV void* elixir_webkit_webkit_navigation_policy_decision_get_navigation_action(void* decision) {
  const Decision* asked = As<Decision>(decision, Kind::kDecision);
  return asked != nullptr ? asked->action : nullptr;
}

ELIXIR_SYSV void* elixir_webkit_webkit_navigation_action_get_request(void* action) {
  const Action* asked = As<Action>(action, Kind::kAction);
  return asked != nullptr ? asked->request : nullptr;
}

ELIXIR_SYSV int elixir_webkit_webkit_navigation_action_get_navigation_type(void* action) {
  const Action* asked = As<Action>(action, Kind::kAction);
  return asked != nullptr ? asked->type : kNavigationOther;
}

ELIXIR_SYSV const char* elixir_webkit_webkit_uri_request_get_uri(void* request) {
  const Request* asked = As<Request>(request, Kind::kRequest);
  return asked != nullptr ? asked->uri.c_str() : "";
}

ELIXIR_SYSV void* elixir_webkit_webkit_response_policy_decision_get_response(void* decision) {
  const Decision* asked = As<Decision>(decision, Kind::kDecision);
  return asked != nullptr ? asked->response : nullptr;
}

ELIXIR_SYSV int elixir_webkit_webkit_response_policy_decision_is_main_frame_main_resource(void*) { return 1; }

ELIXIR_SYSV std::uint32_t elixir_webkit_webkit_uri_response_get_status_code(void* response) {
  const Response* answer = As<Response>(response, Kind::kResponse);
  return answer != nullptr ? answer->status : 0;
}

ELIXIR_SYSV const char* elixir_webkit_webkit_uri_response_get_uri(void* response) {
  const Response* answer = As<Response>(response, Kind::kResponse);
  return answer != nullptr ? answer->uri.c_str() : "";
}

ELIXIR_SYSV void elixir_webkit_webkit_cookie_manager_get_all_cookies(void* manager, void*, void* callback,
                                                                    void* data) {
  const auto known = [] {
    auto* result = new Result();
    for (const Cookie& cookie : Shared().cookies) result->cookies.push_back(new Cookie(cookie));
    return result;
  };
  ComPtr<ICoreWebView2CookieManager> cookies = Cookies();
  if (cookies == nullptr) {
    Complete(manager, callback, data, known());
    return;
  }
  const HRESULT asked = cookies->GetCookies(
      nullptr, Callback<ICoreWebView2GetCookiesCompletedHandler>(
                   [manager, callback, data, known](HRESULT error, ICoreWebView2CookieList* list) -> HRESULT {
                     if (FAILED(error) || list == nullptr) {
                       Complete(manager, callback, data, known());
                       return S_OK;
                     }
                     auto* result = new Result();
                     UINT count = 0;
                     list->get_Count(&count);
                     for (UINT i = 0; i < count; ++i) {
                       ComPtr<ICoreWebView2Cookie> found;
                       if (FAILED(list->GetValueAtIndex(i, &found)) || found == nullptr) continue;
                       auto* cookie = new Cookie();
                       LPWSTR text = nullptr;
                       found->get_Name(&text);
                       cookie->name = Taken(text);
                       text = nullptr;
                       found->get_Value(&text);
                       cookie->value = Taken(text);
                       text = nullptr;
                       found->get_Domain(&text);
                       cookie->domain = Taken(text);
                       text = nullptr;
                       found->get_Path(&text);
                       cookie->path = Taken(text);
                       BOOL secure = FALSE;
                       found->get_IsSecure(&secure);
                       cookie->secure = secure != FALSE;
                       BOOL session = TRUE;
                       found->get_IsSession(&session);
                       double expires = -1.0;
                       found->get_Expires(&expires);
                       if (session == FALSE && expires > 0.0) {
                         cookie->expiring = true;
                         cookie->expires.seconds = static_cast<long long>(expires);
                       }
                       result->cookies.push_back(cookie);
                     }
                     std::vector<Cookie>& remembered = Shared().cookies;
                     remembered.clear();
                     for (const Cookie* cookie : result->cookies) remembered.push_back(*cookie);
                     Complete(manager, callback, data, result);
                     return S_OK;
                   })
                   .Get());
  if (FAILED(asked)) Complete(manager, callback, data, known());
}

ELIXIR_SYSV GuestList* elixir_webkit_webkit_cookie_manager_get_all_cookies_finish(void*, void* result, GuestError**) {
  Result* done = As<Result>(result, Kind::kResult);
  if (done == nullptr) return nullptr;
  GuestList* head = nullptr;
  GuestList* tail = nullptr;
  for (Cookie* cookie : done->cookies) {
    auto* node = new GuestList{cookie, nullptr, tail};
    if (tail != nullptr) tail->next = node;
    if (head == nullptr) head = node;
    tail = node;
  }
  done->cookies.clear();
  return head;
}

ELIXIR_SYSV void elixir_webkit_webkit_cookie_manager_add_cookie(void* manager, void* cookie, void*, void* callback,
                                                               void* data) {
  const auto* given = static_cast<const Cookie*>(cookie);
  if (given != nullptr && !given->name.empty()) {
    RememberCookie(*given);
    if (ComPtr<ICoreWebView2CookieManager> cookies = Cookies(); cookies != nullptr) {
      StoreCookie(cookies.Get(), *given);
    }
  }
  Complete(manager, callback, data, new Result());
}

ELIXIR_SYSV int elixir_webkit_webkit_cookie_manager_add_cookie_finish(void*, void*, GuestError**) { return 1; }

ELIXIR_SYSV void elixir_webkit_webkit_cookie_manager_delete_cookie(void* manager, void* cookie, void*, void* callback,
                                                                  void* data) {
  const auto* given = static_cast<const Cookie*>(cookie);
  if (given != nullptr && !given->name.empty()) {
    ForgetCookie(*given);
    if (ComPtr<ICoreWebView2CookieManager> cookies = Cookies(); cookies != nullptr) {
      cookies->DeleteCookiesWithDomainAndPath(Wide(given->name).c_str(), Wide(given->domain).c_str(),
                                              Wide(given->path.empty() ? std::string("/") : given->path).c_str());
    }
  }
  Complete(manager, callback, data, new Result());
}

ELIXIR_SYSV int elixir_webkit_webkit_cookie_manager_delete_cookie_finish(void*, void*, GuestError**) { return 1; }

ELIXIR_SYSV void* elixir_webkit_soup_cookie_new(const char* name, const char* value, const char* domain,
                                               const char* path, int) {
  auto* cookie = new Cookie();
  cookie->name = Text(name);
  cookie->value = Text(value);
  cookie->domain = Text(domain);
  cookie->path = Text(path);
  return cookie;
}

ELIXIR_SYSV void elixir_webkit_soup_cookie_free(void* cookie) { delete static_cast<Cookie*>(cookie); }
ELIXIR_SYSV const char* elixir_webkit_soup_cookie_get_name(void* cookie) {
  return static_cast<const Cookie*>(cookie)->name.c_str();
}
ELIXIR_SYSV const char* elixir_webkit_soup_cookie_get_value(void* cookie) {
  return static_cast<const Cookie*>(cookie)->value.c_str();
}
ELIXIR_SYSV const char* elixir_webkit_soup_cookie_get_domain(void* cookie) {
  return static_cast<const Cookie*>(cookie)->domain.c_str();
}
ELIXIR_SYSV const char* elixir_webkit_soup_cookie_get_path(void* cookie) {
  return static_cast<const Cookie*>(cookie)->path.c_str();
}
ELIXIR_SYSV int elixir_webkit_soup_cookie_get_secure(void* cookie) {
  return static_cast<const Cookie*>(cookie)->secure ? 1 : 0;
}
ELIXIR_SYSV void* elixir_webkit_soup_cookie_get_expires(void* cookie) {
  auto* asked = static_cast<Cookie*>(cookie);
  return asked->expiring ? &asked->expires : nullptr;
}
ELIXIR_SYSV void elixir_webkit_soup_cookie_set_secure(void* cookie, int secure) {
  static_cast<Cookie*>(cookie)->secure = secure != 0;
}

ELIXIR_SYSV void elixir_webkit_soup_cookie_set_expires(void* cookie, void* date) {
  auto* target = static_cast<Cookie*>(cookie);
  const Date* given = As<Date>(date, Kind::kDate);
  target->expiring = given != nullptr;
  target->expires.seconds = given != nullptr ? given->seconds : 0;
}

const Value* ValueAt(void* value) { return As<Value>(value, Kind::kValue); }

ELIXIR_SYSV int elixir_webkit_jsc_value_is_undefined(void* value) {
  const Value* found = ValueAt(value);
  return found == nullptr || found->type == Value::Type::kUndefined ? 1 : 0;
}
ELIXIR_SYSV int elixir_webkit_jsc_value_is_null(void* value) {
  const Value* found = ValueAt(value);
  return found != nullptr && found->type == Value::Type::kNull ? 1 : 0;
}
ELIXIR_SYSV int elixir_webkit_jsc_value_is_string(void* value) {
  const Value* found = ValueAt(value);
  return found != nullptr && found->type == Value::Type::kString ? 1 : 0;
}
ELIXIR_SYSV int elixir_webkit_jsc_value_is_number(void* value) {
  const Value* found = ValueAt(value);
  return found != nullptr && found->type == Value::Type::kNumber ? 1 : 0;
}
ELIXIR_SYSV int elixir_webkit_jsc_value_is_boolean(void* value) {
  const Value* found = ValueAt(value);
  return found != nullptr && found->type == Value::Type::kBoolean ? 1 : 0;
}
ELIXIR_SYSV char* elixir_webkit_jsc_value_to_string(void* value) {
  const Value* found = ValueAt(value);
  return Copied(found != nullptr ? found->text : std::string());
}
ELIXIR_SYSV double elixir_webkit_jsc_value_to_double(void* value) {
  const Value* found = ValueAt(value);
  return found != nullptr ? found->number : 0.0;
}
ELIXIR_SYSV int elixir_webkit_jsc_value_to_boolean(void* value) {
  const Value* found = ValueAt(value);
  return found != nullptr && found->boolean ? 1 : 0;
}
ELIXIR_SYSV char* elixir_webkit_jsc_value_to_json(void* value, std::uint32_t) {
  const Value* found = ValueAt(value);
  return Copied(found != nullptr ? found->text : std::string("null"));
}

ELIXIR_SYSV void elixir_webkit_place(void* window, void* sdl_window, int x, int y, int width, int height, int shown) {
  Window* target = As<Window>(window, Kind::kWindow);
  if (target == nullptr || target->view == nullptr) return;
  View* view = target->view;
  const HWND parent = static_cast<HWND>(elixir::mac::WindowHandle(sdl_window));
  const float scale = elixir::mac::WindowScaleInEffect(sdl_window);
  const float stretch = elixir::mac::WindowStretchInEffect(sdl_window);
  const double unscale = scale > 0.0f && scale < 1.0f ? 1.0 / static_cast<double>(scale) : 1.0;
  const double widen = stretch > 0.0f && stretch < 1.0f ? unscale / static_cast<double>(stretch) : unscale;
  view->bounds.left = static_cast<LONG>(std::lround(x * widen));
  view->bounds.top = static_cast<LONG>(std::lround(y * unscale));
  view->bounds.right = static_cast<LONG>(std::lround((x + std::max(width, 1)) * widen));
  view->bounds.bottom = static_cast<LONG>(std::lround((y + std::max(height, 1)) * unscale));
  view->raster = unscale;
  view->shown = shown != 0 && parent != nullptr;
  Trace("view " + std::to_string(view->serial) + ": placed at " + std::to_string(view->bounds.left) + "," +
        std::to_string(view->bounds.top) + " size " + std::to_string(view->bounds.right - view->bounds.left) + "x" +
        std::to_string(view->bounds.bottom - view->bounds.top) + (view->shown ? ", shown" : ", hidden") +
        (parent != nullptr ? "" : ", in no window"));
  if (parent != nullptr && view->parent != parent) {
    view->parent = parent;
    if (view->controller != nullptr) view->controller->put_ParentWindow(parent);
  }
  if (view->controller != nullptr) {
    ApplyPlace(view);
  } else if (view->shown || !view->pending.empty()) {
    StartView(view);
  }
}

struct Entry {
  const char* name;
  void* address;
};

#define ELIXIR_WEBKIT(name) {#name, reinterpret_cast<void*>(&elixir_webkit_##name)}
const Entry kEntries[] = {
    ELIXIR_WEBKIT(g_main_context_iteration),
    ELIXIR_WEBKIT(g_set_prgname),
    ELIXIR_WEBKIT(g_object_ref_sink),
    ELIXIR_WEBKIT(g_object_unref),
    ELIXIR_WEBKIT(g_object_ref),
    ELIXIR_WEBKIT(g_signal_connect_data),
    ELIXIR_WEBKIT(g_signal_handlers_disconnect_matched),
    ELIXIR_WEBKIT(g_error_free),
    ELIXIR_WEBKIT(g_quark_to_string),
    ELIXIR_WEBKIT(g_free),
    ELIXIR_WEBKIT(g_list_free),
    ELIXIR_WEBKIT(g_date_time_new_from_unix_utc),
    ELIXIR_WEBKIT(g_date_time_to_unix),
    ELIXIR_WEBKIT(g_date_time_unref),
    ELIXIR_WEBKIT(g_object_new),
    ELIXIR_WEBKIT(gtk_disable_setlocale),
    ELIXIR_WEBKIT(gtk_init_check),
    ELIXIR_WEBKIT(gtk_window_new),
    ELIXIR_WEBKIT(gtk_window_set_child),
    ELIXIR_WEBKIT(gtk_window_set_decorated),
    ELIXIR_WEBKIT(gtk_window_set_default_size),
    ELIXIR_WEBKIT(gtk_window_present),
    ELIXIR_WEBKIT(gtk_window_destroy),
    ELIXIR_WEBKIT(gtk_widget_realize),
    ELIXIR_WEBKIT(gtk_widget_grab_focus),
    ELIXIR_WEBKIT(gtk_widget_add_css_class),
    ELIXIR_WEBKIT(gtk_css_provider_new),
    ELIXIR_WEBKIT(gtk_css_provider_load_from_string),
    ELIXIR_WEBKIT(gtk_style_context_add_provider_for_display),
    ELIXIR_WEBKIT(gtk_widget_get_native),
    ELIXIR_WEBKIT(gtk_native_get_surface),
    ELIXIR_WEBKIT(gdk_set_allowed_backends),
    ELIXIR_WEBKIT(gdk_gl_context_clear_current),
    ELIXIR_WEBKIT(gdk_display_manager_get),
    ELIXIR_WEBKIT(gdk_display_manager_get_default_display),
    ELIXIR_WEBKIT(gdk_wayland_surface_get_wl_surface),
    ELIXIR_WEBKIT(wl_proxy_get_id),
    ELIXIR_WEBKIT(webkit_web_view_get_type),
    ELIXIR_WEBKIT(webkit_network_session_new),
    ELIXIR_WEBKIT(webkit_network_session_get_cookie_manager),
    ELIXIR_WEBKIT(webkit_user_content_manager_new),
    ELIXIR_WEBKIT(webkit_user_content_manager_add_script),
    ELIXIR_WEBKIT(webkit_user_content_manager_remove_all_scripts),
    ELIXIR_WEBKIT(webkit_user_script_new),
    ELIXIR_WEBKIT(webkit_user_script_unref),
    ELIXIR_WEBKIT(webkit_user_content_manager_register_script_message_handler),
    ELIXIR_WEBKIT(webkit_user_content_manager_unregister_script_message_handler),
    ELIXIR_WEBKIT(webkit_web_view_can_go_back),
    ELIXIR_WEBKIT(webkit_web_view_can_go_forward),
    ELIXIR_WEBKIT(webkit_web_view_go_back),
    ELIXIR_WEBKIT(webkit_web_view_go_forward),
    ELIXIR_WEBKIT(webkit_web_view_get_settings),
    ELIXIR_WEBKIT(webkit_web_view_set_zoom_level),
    ELIXIR_WEBKIT(webkit_settings_set_user_agent),
    ELIXIR_WEBKIT(webkit_settings_set_enable_developer_extras),
    ELIXIR_WEBKIT(webkit_settings_set_enable_tabs_to_links),
    ELIXIR_WEBKIT(webkit_settings_set_allow_file_access_from_file_urls),
    ELIXIR_WEBKIT(webkit_settings_set_allow_universal_access_from_file_urls),
    ELIXIR_WEBKIT(webkit_settings_set_enable_write_console_messages_to_stdout),
    ELIXIR_WEBKIT(webkit_web_view_load_request),
    ELIXIR_WEBKIT(webkit_uri_request_new),
    ELIXIR_WEBKIT(webkit_uri_request_get_http_headers),
    ELIXIR_WEBKIT(soup_message_headers_replace),
    ELIXIR_WEBKIT(webkit_web_view_load_html),
    ELIXIR_WEBKIT(webkit_web_view_reload),
    ELIXIR_WEBKIT(webkit_web_view_get_title),
    ELIXIR_WEBKIT(webkit_script_dialog_get_dialog_type),
    ELIXIR_WEBKIT(webkit_script_dialog_get_message),
    ELIXIR_WEBKIT(webkit_script_dialog_prompt_get_default_text),
    ELIXIR_WEBKIT(webkit_script_dialog_prompt_set_text),
    ELIXIR_WEBKIT(webkit_script_dialog_confirm_set_confirmed),
    ELIXIR_WEBKIT(webkit_web_view_stop_loading),
    ELIXIR_WEBKIT(webkit_web_view_get_uri),
    ELIXIR_WEBKIT(webkit_web_view_set_background_color),
    ELIXIR_WEBKIT(webkit_web_view_execute_editing_command),
    ELIXIR_WEBKIT(webkit_web_view_evaluate_javascript),
    ELIXIR_WEBKIT(webkit_web_view_evaluate_javascript_finish),
    ELIXIR_WEBKIT(webkit_policy_decision_use),
    ELIXIR_WEBKIT(webkit_policy_decision_ignore),
    ELIXIR_WEBKIT(webkit_navigation_policy_decision_get_navigation_action),
    ELIXIR_WEBKIT(webkit_navigation_action_get_request),
    ELIXIR_WEBKIT(webkit_navigation_action_get_navigation_type),
    ELIXIR_WEBKIT(webkit_uri_request_get_uri),
    ELIXIR_WEBKIT(webkit_response_policy_decision_get_response),
    ELIXIR_WEBKIT(webkit_response_policy_decision_is_main_frame_main_resource),
    ELIXIR_WEBKIT(webkit_uri_response_get_status_code),
    ELIXIR_WEBKIT(webkit_uri_response_get_uri),
    ELIXIR_WEBKIT(webkit_cookie_manager_get_all_cookies),
    ELIXIR_WEBKIT(webkit_cookie_manager_get_all_cookies_finish),
    ELIXIR_WEBKIT(webkit_cookie_manager_add_cookie),
    ELIXIR_WEBKIT(webkit_cookie_manager_add_cookie_finish),
    ELIXIR_WEBKIT(webkit_cookie_manager_delete_cookie),
    ELIXIR_WEBKIT(webkit_cookie_manager_delete_cookie_finish),
    ELIXIR_WEBKIT(soup_cookie_new),
    ELIXIR_WEBKIT(soup_cookie_free),
    ELIXIR_WEBKIT(soup_cookie_get_name),
    ELIXIR_WEBKIT(soup_cookie_get_value),
    ELIXIR_WEBKIT(soup_cookie_get_domain),
    ELIXIR_WEBKIT(soup_cookie_get_path),
    ELIXIR_WEBKIT(soup_cookie_get_secure),
    ELIXIR_WEBKIT(soup_cookie_get_expires),
    ELIXIR_WEBKIT(soup_cookie_set_secure),
    ELIXIR_WEBKIT(soup_cookie_set_expires),
    ELIXIR_WEBKIT(jsc_value_is_undefined),
    ELIXIR_WEBKIT(jsc_value_is_null),
    ELIXIR_WEBKIT(jsc_value_is_string),
    ELIXIR_WEBKIT(jsc_value_is_number),
    ELIXIR_WEBKIT(jsc_value_is_boolean),
    ELIXIR_WEBKIT(jsc_value_to_string),
    ELIXIR_WEBKIT(jsc_value_to_double),
    ELIXIR_WEBKIT(jsc_value_to_boolean),
    ELIXIR_WEBKIT(jsc_value_to_json),
};
#undef ELIXIR_WEBKIT

}

namespace elixir::mac {

void SetWebKitDataFolder(const std::filesystem::path& folder) { Shared().folder = folder.wstring(); }

void SetWebKitNote(void (*note)(const std::string& line)) { Shared().note = note; }

std::size_t RegisterWebKitExports(std::unordered_map<std::string, void*>& exports) {
  std::size_t count = 0;
  for (const Entry& entry : kEntries) {
    exports[entry.name] = entry.address;
    ++count;
  }
  exports[kWebViewPlaceName] = reinterpret_cast<void*>(&elixir_webkit_place);
  return count + 1;
}

}
