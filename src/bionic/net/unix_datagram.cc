// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "bionic/net/net_internal.h"

#include <chrono>
#include <cstring>
#include <map>

extern "C" ELIXIR_SYSV int elixir_bionic_fcntl(int fd, int command, std::uint64_t arg);
extern "C" ELIXIR_SYSV int elixir_bionic_getpid();
extern "C" ELIXIR_SYSV std::uint32_t elixir_bionic_getuid();
extern "C" ELIXIR_SYSV std::uint32_t elixir_bionic_getgid();

namespace elixir::bionic::net::internal {

std::atomic<int> g_unix_datagram_sockets{0};

namespace {

constexpr std::size_t kSunPath = 2;
constexpr std::size_t kMaxMessages = 1024;
constexpr std::size_t kMaxQueuedBytes = 8u << 20;
constexpr std::size_t kMaxMessageBytes = 1u << 20;
constexpr std::size_t kMaxPassedFds = 253;

std::mutex& NamesLock() {
  static std::mutex lock;
  return lock;
}

std::map<std::string, std::weak_ptr<SocketState>>& Names() {
  static auto* names = new std::map<std::string, std::weak_ptr<SocketState>>();
  return *names;
}

int ParseName(const void* address, g_socklen length, std::string* name) {
  if (address == nullptr) return guest::kEFAULT;
  if (static_cast<std::int32_t>(length) < 0 || length > sizeof(guest::SockaddrUn)) return guest::kEINVAL;
  if (length < kSunPath) return guest::kEINVAL;
  std::uint16_t family;
  std::memcpy(&family, address, sizeof(family));
  if (family != guest::kAF_UNIX) return guest::kEINVAL;
  const char* path = static_cast<const char*>(address) + kSunPath;
  const std::size_t room = length - kSunPath;
  if (room == 0) {
    name->clear();
    return 0;
  }
  if (path[0] == '\0') {
    name->assign(path, room);
    return 0;
  }
  std::size_t end = 0;
  while (end < room && path[end] != '\0') ++end;
  name->assign(path, end);
  return 0;
}

SocketPtr FindBound(const std::string& name) {
  std::lock_guard<std::mutex> guard(NamesLock());
  const auto found = Names().find(name);
  if (found == Names().end()) return nullptr;
  SocketPtr state = found->second.lock();
  if (state == nullptr || state->unix_datagram == nullptr || state->unix_datagram->closed()) {
    Names().erase(found);
    return nullptr;
  }
  return state;
}

int BindName(const SocketPtr& state, const std::string& name) {
  std::lock_guard<std::mutex> guard(NamesLock());
  auto& slot = Names()[name];
  SocketPtr owner = slot.lock();
  if (owner != nullptr && owner != state && owner->unix_datagram != nullptr && !owner->unix_datagram->closed()) {
    return guest::kEADDRINUSE;
  }
  slot = state;
  {
    std::lock_guard<std::mutex> name_guard(state->name_lock);
    state->unix_name = name;
  }
  state->bound.store(true);
  return 0;
}

int Autobind(const SocketPtr& state) {
  for (int attempt = 0; attempt < 64; ++attempt) {
    const int bound = BindName(state, UnixAutobindName());
    if (bound != guest::kEADDRINUSE) return bound;
  }
  return guest::kENOSPC;
}

void CloseFds(std::vector<int>* fds) noexcept {
  for (int fd : *fds) {
    if (fd >= 0) GuestClose(fd);
  }
  fds->clear();
}

struct ControlIn {
  std::vector<int> fds;
};

int ReadControl(const guest::Msghdr* msg, ControlIn* out) {
  if (msg == nullptr || msg->msg_controllen == 0) return 0;
  if (msg->msg_control == nullptr) return guest::kEFAULT;
  const auto* cursor = static_cast<const std::uint8_t*>(msg->msg_control);
  std::size_t remaining = msg->msg_controllen;
  while (remaining >= sizeof(guest::Cmsghdr)) {
    guest::Cmsghdr header;
    std::memcpy(&header, cursor, sizeof(header));
    if (header.cmsg_len < sizeof(guest::Cmsghdr) || header.cmsg_len > remaining) return guest::kEINVAL;
    const std::uint8_t* data = cursor + sizeof(guest::Cmsghdr);
    const std::size_t data_length = header.cmsg_len - sizeof(guest::Cmsghdr);
    if (header.cmsg_level == guest::kSOL_SOCKET && header.cmsg_type == guest::kSCM_RIGHTS) {
      const std::size_t count = data_length / sizeof(int);
      if (out->fds.size() + count > kMaxPassedFds) return guest::kEINVAL;
      for (std::size_t i = 0; i < count; ++i) {
        int fd;
        std::memcpy(&fd, data + i * sizeof(int), sizeof(fd));
        out->fds.push_back(fd);
      }
    } else if (header.cmsg_level == guest::kSOL_SOCKET && header.cmsg_type == guest::kSCM_CREDENTIALS) {
      if (data_length < sizeof(GuestUcred)) return guest::kEINVAL;
      GuestUcred claimed;
      std::memcpy(&claimed, data, sizeof(claimed));
      if (claimed.pid != elixir_bionic_getpid()) return guest::kEPERM;
    } else {
      return guest::kEINVAL;
    }
    const std::size_t aligned = (header.cmsg_len + 7) & ~static_cast<std::size_t>(7);
    if (aligned >= remaining) break;
    cursor += aligned;
    remaining -= aligned;
  }
  return 0;
}

bool AppendControl(guest::Msghdr* msg, std::size_t* used, int type, const void* data, std::size_t length) {
  const std::size_t space = (sizeof(guest::Cmsghdr) + length + 7) & ~static_cast<std::size_t>(7);
  if (msg->msg_control == nullptr || *used + sizeof(guest::Cmsghdr) + length > msg->msg_controllen) return false;
  auto* at = static_cast<std::uint8_t*>(msg->msg_control) + *used;
  guest::Cmsghdr header{};
  header.cmsg_len = sizeof(guest::Cmsghdr) + length;
  header.cmsg_level = guest::kSOL_SOCKET;
  header.cmsg_type = type;
  std::memcpy(at, &header, sizeof(header));
  std::memcpy(at + sizeof(header), data, length);
  *used += *used + space <= msg->msg_controllen ? space : sizeof(guest::Cmsghdr) + length;
  return true;
}

}

UnixDatagram::UnixDatagram(SOCKET token) : token_(token) {}

UnixDatagram::~UnixDatagram() { Close(); }

bool UnixDatagram::closed() noexcept {
  std::lock_guard<std::mutex> guard(lock_);
  return closed_;
}

UnixDatagram::PushResult UnixDatagram::Push(UnixMessage* message) noexcept {
  std::lock_guard<std::mutex> guard(lock_);
  if (closed_) return kClosed;
  if (queue_.size() >= kMaxMessages || bytes_ + message->bytes.size() > kMaxQueuedBytes) return kFull;
  bytes_ += message->bytes.size();
  try {
    queue_.push_back(std::move(*message));
  } catch (...) {
    bytes_ -= message->bytes.size();
    return kFull;
  }
  const char token = 1;
  Note(Tally::kUnixPush);
  send(token_, &token, 1, 0);
  return kPushed;
}

bool UnixDatagram::WaitForSpace(std::int64_t timeout_us) noexcept {
  std::unique_lock<std::mutex> guard(lock_);
  const auto roomy = [this] { return closed_ || (queue_.size() < kMaxMessages && bytes_ < kMaxQueuedBytes); };
  if (timeout_us <= 0) {
    space_.wait(guard, roomy);
    return true;
  }
  return space_.wait_for(guard, std::chrono::microseconds(timeout_us), roomy);
}

bool UnixDatagram::Take(UnixMessage* out, bool peek) noexcept {
  {
    std::lock_guard<std::mutex> guard(lock_);
    if (queue_.empty()) return false;
    if (peek) {
      out->bytes = queue_.front().bytes;
      out->sender = queue_.front().sender;
      out->credentials = queue_.front().credentials;
      out->fds.clear();
      return true;
    }
    *out = std::move(queue_.front());
    queue_.pop_front();
    bytes_ -= out->bytes.size();
    char token;
    Note(Tally::kUnixTake);
    recv(token_, &token, 1, 0);
  }
  space_.notify_all();
  return true;
}

std::int64_t UnixDatagram::NextSize() noexcept {
  std::lock_guard<std::mutex> guard(lock_);
  return queue_.empty() ? 0 : static_cast<std::int64_t>(queue_.front().bytes.size());
}

void UnixDatagram::Close() noexcept {
  std::deque<UnixMessage> dropped;
  {
    std::lock_guard<std::mutex> guard(lock_);
    if (closed_) return;
    closed_ = true;
    dropped.swap(queue_);
    bytes_ = 0;
  }
  space_.notify_all();
  for (UnixMessage& message : dropped) CloseFds(&message.fds);
}

SOCKET NewUnixDatagramHostSocket() noexcept {
  const SOCKET s = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
  if (s == INVALID_SOCKET) return INVALID_SOCKET;
  sockaddr_in loopback{};
  loopback.sin_family = AF_INET;
  loopback.sin_addr.S_un.S_addr = htonl(INADDR_LOOPBACK);
  sockaddr_in name{};
  int length = sizeof(name);
  const int buffer = 1 << 20;
  if (bind(s, reinterpret_cast<sockaddr*>(&loopback), sizeof(loopback)) != 0 ||
      getsockname(s, reinterpret_cast<sockaddr*>(&name), &length) != 0 ||
      connect(s, reinterpret_cast<sockaddr*>(&name), sizeof(name)) != 0) {
    const int error = WSAGetLastError();
    closesocket(s);
    WSASetLastError(error);
    return INVALID_SOCKET;
  }
  setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof(buffer));
  return s;
}

void AdoptUnixDatagram(const SocketPtr& state) {
  state->emulated_unix = true;
  state->unix_datagram = std::make_shared<UnixDatagram>(state->socket);
  g_unix_datagram_sockets.fetch_add(1, std::memory_order_relaxed);
}

int UnixDatagramBind(const SocketPtr& state, const void* address, g_socklen length) noexcept {
  try {
    if (state->bound.load()) return guest::kEINVAL;
    std::string name;
    const int parsed = ParseName(address, length, &name);
    if (parsed != 0) return parsed;
    return name.empty() ? Autobind(state) : BindName(state, name);
  } catch (...) {
    return guest::kENOMEM;
  }
}

int UnixDatagramConnect(const SocketPtr& state, const void* address, g_socklen length) noexcept {
  try {
    if (address == nullptr) return guest::kEFAULT;
    if (length >= sizeof(std::uint16_t)) {
      std::uint16_t family;
      std::memcpy(&family, address, sizeof(family));
      if (family == guest::kAF_UNSPEC) {
        std::lock_guard<std::mutex> guard(state->name_lock);
        state->unix_peer.clear();
        state->phase.store(SockPhase::kFresh);
        return 0;
      }
    }
    std::string name;
    const int parsed = ParseName(address, length, &name);
    if (parsed != 0) return parsed;
    if (name.empty()) return guest::kEINVAL;
    if (FindBound(name) == nullptr) return name[0] == '\0' ? guest::kECONNREFUSED : guest::kENOENT;
    std::lock_guard<std::mutex> guard(state->name_lock);
    state->unix_peer = name;
    state->phase.store(SockPhase::kConnected);
    return 0;
  } catch (...) {
    return guest::kENOMEM;
  }
}

int UnixDatagramSend(int fd, const SocketPtr& state, const WSABUF* buffers, DWORD count, int flags,
                     const void* address, g_socklen address_length, const guest::Msghdr* control,
                     bool nonblocking_known, bool nonblocking, std::size_t* sent) noexcept {
  std::vector<int> in_flight;
  try {
    if (state->shut_wr.load()) return guest::kEPIPE;
    std::string target_name;
    if (address != nullptr && address_length != 0) {
      const int parsed = ParseName(address, address_length, &target_name);
      if (parsed != 0) return parsed;
    }
    if (target_name.empty()) {
      std::lock_guard<std::mutex> guard(state->name_lock);
      target_name = state->unix_peer;
    }
    if (target_name.empty()) return guest::kENOTCONN;
    SocketPtr target = FindBound(target_name);
    if (target == nullptr) return target_name[0] == '\0' ? guest::kECONNREFUSED : guest::kENOENT;

    UnixMessage message;
    for (DWORD i = 0; i < count; ++i) {
      if (message.bytes.size() + buffers[i].len > kMaxMessageBytes) return guest::kEMSGSIZE;
      message.bytes.append(buffers[i].buf, buffers[i].len);
    }
    ControlIn control_in;
    const int parsed_control = ReadControl(control, &control_in);
    if (parsed_control != 0) return parsed_control;
    for (int passed : control_in.fds) {
      const int copy = elixir_bionic_fcntl(passed, guest::kF_DUPFD_CLOEXEC, 0);
      if (copy < 0) {
        CloseFds(&in_flight);
        return guest::kEBADF;
      }
      in_flight.push_back(copy);
    }
    if (!state->bound.load() && state->hints[kHintPassCred].load() != 0) Autobind(state);
    {
      std::lock_guard<std::mutex> guard(state->name_lock);
      message.sender = state->unix_name;
    }
    message.credentials.pid = elixir_bionic_getpid();
    message.credentials.uid = elixir_bionic_getuid();
    message.credentials.gid = elixir_bionic_getgid();
    message.fds = in_flight;
    const std::size_t length = message.bytes.size();
    const bool dont_wait =
        (flags & guest::kMSG_DONTWAIT) != 0 || (nonblocking_known ? nonblocking : FdIsNonBlocking(fd, state.get()));
    for (;;) {
      const UnixDatagram::PushResult pushed = target->unix_datagram->Push(&message);
      if (pushed == UnixDatagram::kPushed) break;
      if (pushed == UnixDatagram::kClosed) {
        CloseFds(&in_flight);
        return guest::kECONNREFUSED;
      }
      if (dont_wait || !target->unix_datagram->WaitForSpace(state->snd_timeout_us.load())) {
        CloseFds(&in_flight);
        NoteWouldBlock(state.get(), true);
        return guest::kEAGAIN;
      }
    }
    *sent = length;
    return 0;
  } catch (...) {
    CloseFds(&in_flight);
    return guest::kENOMEM;
  }
}

int UnixDatagramReceive(int fd, const SocketPtr& state, WSABUF* buffers, DWORD count, int flags, guest::Msghdr* msg,
                        void* address, g_socklen* address_length, bool nonblocking_known, bool nonblocking,
                        const Deadline* deadline, std::size_t* received) noexcept {
  try {
    const bool peek = (flags & guest::kMSG_PEEK) != 0;
    const bool dont_wait =
        (flags & guest::kMSG_DONTWAIT) != 0 || (nonblocking_known ? nonblocking : FdIsNonBlocking(fd, state.get()));
    UnixMessage message;
    for (;;) {
      if (state->unix_datagram->Take(&message, peek)) break;
      if (state->shut_rd.load()) {
        *received = 0;
        if (msg != nullptr) {
          msg->msg_controllen = 0;
          msg->msg_flags = 0;
        }
        return 0;
      }
      if (dont_wait) {
        NoteWouldBlock(state.get(), false);
        return guest::kEAGAIN;
      }
      std::int64_t timeout_us = state->rcv_timeout_us.load();
      if (deadline != nullptr && !deadline->infinite()) {
        const std::int64_t left = deadline->RemainingNs() / 1000;
        if (left <= 0) return guest::kEAGAIN;
        if (timeout_us <= 0 || left < timeout_us) timeout_us = left;
      }
      const int waited = WaitSocket(state->socket, POLLRDNORM, timeout_us, &state->shut_rd);
      if (waited != 0) return waited;
    }

    std::size_t copied = 0;
    for (DWORD i = 0; i < count && copied < message.bytes.size(); ++i) {
      const std::size_t n = std::min<std::size_t>(buffers[i].len, message.bytes.size() - copied);
      std::memcpy(buffers[i].buf, message.bytes.data() + copied, n);
      copied += n;
    }
    const bool truncated = copied < message.bytes.size();
    *received = truncated && (flags & guest::kMSG_TRUNC) != 0 ? message.bytes.size() : copied;

    if (address != nullptr && address_length != nullptr) {
      guest::SockaddrStorage value;
      const std::uint32_t value_length = message.sender.empty() ? 0 : UnixSockaddr(message.sender, &value);
      if (value_length == 0) {
        *address_length = 0;
      } else {
        const int stored = CopySockaddrOut(value, value_length, address, address_length);
        if (stored != 0) {
          CloseFds(&message.fds);
          return stored;
        }
      }
    }

    int out_flags = truncated ? guest::kMSG_TRUNC : 0;
    if (msg != nullptr) {
      std::size_t used = 0;
      if (state->hints[kHintPassCred].load() != 0) {
        if (!AppendControl(msg, &used, guest::kSCM_CREDENTIALS, &message.credentials, sizeof(message.credentials))) {
          out_flags |= guest::kMSG_CTRUNC;
        }
      }
      if (!message.fds.empty()) {
        std::size_t fit = 0;
        if (msg->msg_control != nullptr && msg->msg_controllen >= used + sizeof(guest::Cmsghdr)) {
          fit = std::min<std::size_t>(message.fds.size(),
                                      (msg->msg_controllen - used - sizeof(guest::Cmsghdr)) / sizeof(int));
        }
        if (fit < message.fds.size()) out_flags |= guest::kMSG_CTRUNC;
        if (fit > 0) {
          const bool cloexec = (flags & guest::kMSG_CMSG_CLOEXEC) != 0;
          for (std::size_t i = 0; i < fit; ++i) {
            if (!cloexec) elixir_bionic_fcntl(message.fds[i], guest::kF_SETFD, 0);
          }
          AppendControl(msg, &used, guest::kSCM_RIGHTS, message.fds.data(), fit * sizeof(int));
          message.fds.erase(message.fds.begin(), message.fds.begin() + static_cast<std::ptrdiff_t>(fit));
        }
      }
      msg->msg_controllen = used;
      msg->msg_flags = out_flags;
    }
    CloseFds(&message.fds);
    return 0;
  } catch (...) {
    return guest::kENOMEM;
  }
}

std::atomic<bool> g_unix_datagram_enabled{false};

void UnixDatagramClose(const SocketPtr& state) noexcept {
  if (state == nullptr || state->unix_datagram == nullptr) return;
  {
    std::lock_guard<std::mutex> guard(NamesLock());
    for (auto it = Names().begin(); it != Names().end();) {
      SocketPtr owner = it->second.lock();
      if (owner == nullptr || owner == state) {
        it = Names().erase(it);
      } else {
        ++it;
      }
    }
  }
  state->unix_datagram->Close();
  g_unix_datagram_sockets.fetch_sub(1, std::memory_order_relaxed);
}

}

namespace elixir::bionic::net {

void SetUnixDatagramSockets(bool enabled) noexcept {
  internal::g_unix_datagram_enabled.store(enabled, std::memory_order_release);
}

bool UnixDatagramSocketsEnabled() noexcept {
  return internal::g_unix_datagram_enabled.load(std::memory_order_acquire);
}

}
