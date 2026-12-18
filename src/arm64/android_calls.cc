#include "arm64/android_calls.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

#include "bionic/guest_types.h"

namespace elixir::arm64 {
namespace {

using Word = std::uint64_t;
using RawStat = bionic::guest::Stat;
using PackedEvent = bionic::guest::EpollEvent;

struct Stat {
  Word device, inode;
  std::uint32_t mode, links, uid, gid;
  Word rdev, pad;
  std::int64_t size;
  std::int32_t block_size, pad2;
  std::int64_t blocks;
  bionic::guest::Timespec accessed, modified, changed;
  Word reserved;
};
static_assert(sizeof(Stat) == 128 && offsetof(Stat, accessed) == 72);

struct EpollEvent {
  std::uint32_t events, pad;
  Word data;
};
static_assert(sizeof(EpollEvent) == 16 && offsetof(EpollEvent, data) == 8);

struct Operation {
  unsigned number;
  const char* name;
  bool wide = false;
  unsigned bionic_number = 0;
};

constexpr Operation operations[] = {
    {19, "eventfd"}, {20, "epoll_create1"}, {21, "epoll_ctl"}, {22, "epoll_pwait"},
    {23, "dup"}, {24, "dup3"}, {25, "fcntl"}, {29, "ioctl"}, {32, "flock"}, {34, "mkdirat"},
    {35, "unlinkat"}, {36, "symlinkat"}, {37, "linkat"}, {38, "renameat"}, {43, "statfs"},
    {44, "fstatfs"}, {45, "truncate"}, {46, "ftruncate"}, {48, "faccessat"}, {49, "chdir"},
    {50, "fchdir"}, {52, "fchmod"}, {56, "openat"}, {57, "close"}, {59, "pipe2"},
    {61, "getdents64", true}, {62, "lseek", true}, {63, "read", true}, {64, "write", true},
    {65, "readv", true}, {66, "writev", true}, {67, "pread64", true}, {68, "pwrite64", true},
    {71, "sendfile", true}, {78, "readlinkat", true}, {79, "fstatat"}, {80, "fstat"},
    {82, "fsync"}, {83, "fdatasync"}, {85, "timerfd_create"}, {86, "timerfd_settime"},
    {87, "timerfd_gettime"}, {88, "utimensat"}, {98, "syscall", true, 202},
    {101, "nanosleep"}, {113, "clock_gettime"}, {114, "clock_getres"},
    {115, "syscall", true, 230}, {123, "syscall", true, 204}, {124, "sched_yield"},
    {160, "uname"}, {163, "getrlimit"}, {165, "getrusage"}, {168, "syscall", true, 309},
    {169, "gettimeofday"}, {172, "getpid"}, {173, "getppid"}, {174, "getuid"},
    {175, "geteuid"}, {176, "getgid"}, {177, "getegid"}, {178, "gettid"}, {179, "sysinfo"},
    {198, "socket"}, {199, "socketpair"}, {200, "bind"}, {201, "listen"}, {202, "accept"},
    {203, "connect"}, {204, "getsockname"}, {205, "getpeername"}, {206, "sendto", true},
    {207, "recvfrom", true}, {208, "setsockopt"}, {209, "getsockopt"}, {210, "shutdown"},
    {211, "sendmsg", true}, {212, "recvmsg", true}, {215, "munmap"}, {216, "mremap", true},
    {222, "mmap", true}, {226, "mprotect"}, {227, "msync"}, {228, "mlock"}, {229, "munlock"},
    {232, "mincore"}, {233, "madvise"}, {242, "accept4"}, {261, "prlimit64"},
    {276, "renameat2"}, {278, "getrandom", true}, {279, "memfd_create"}, {283, "syscall", true, 324},
    {285, "copy_file_range", true}, {291, "statx"}, {436, "close_range"}, {439, "faccessat"}
};

int* GuestErrno(Resolver symbol, void* context) {
  void* address = symbol(context, "libc.so", "__errno");
  if (!address) return nullptr;
  CallFrame call{};
  CallHost(address, call);
  return reinterpret_cast<int*>(call.gp[0]);
}

}

bool Syscall(cpu::Registers& regs, Resolver symbol, void* context, std::string& error, bool libc) {
  const Word number = regs.x[libc ? 0 : 8];
  const auto* entry = std::lower_bound(std::begin(operations), std::end(operations), number,
                                       [](const auto& op, Word target) { return op.number < target; });
  auto* host = symbol && entry != std::end(operations) && entry->number == number
                   ? symbol(context, "libc.so", entry->name) : nullptr;
  int* guest_errno = symbol ? GuestErrno(symbol, context) : nullptr;
  if (!host) {
    if (libc && guest_errno) *guest_errno = 38;
    regs.x[0] = libc ? Word(-1) : Word(-38);
    return true;
  }
  CallFrame frame{};
  const auto* args = regs.x.data() + (libc ? 1 : 0);
  if (entry->bionic_number) {
    frame.gp[0] = entry->bionic_number;
    std::copy_n(args, 5, frame.gp + 1);
    frame.overflow[0] = args[5];
  } else {
    std::copy_n(args, 6, frame.gp);
    if (number == 48) frame.gp[3] = 0;
  }
  const int saved = guest_errno ? *guest_errno : 0;
  if (guest_errno && !libc) *guest_errno = 0;
  if (!AndroidCall(entry->name, host, frame, regs, error)) CallHost(host, frame);
  Word result = entry->wide ? frame.gp[0] : Word(static_cast<std::int32_t>(frame.gp[0]));
  if (!libc) {
    if (result == Word(-1) && guest_errno && *guest_errno) result = Word(-*guest_errno);
    if (guest_errno) *guest_errno = saved;
  }
  regs.x[0] = result;
  return error.empty();
}

bool AndroidCall(std::string_view name, void* host, CallFrame& frame, cpu::Registers& regs, std::string& error) {
  const auto done = [&] {
    regs.x[0] = frame.gp[0];
    return true;
  };
  if (name == "getauxval") {
    switch (frame.gp[0]) {
      case 15: frame.gp[0] = reinterpret_cast<Word>("aarch64"); return done();
      case 16: frame.gp[0] = 3; return done();
      case 26: frame.gp[0] = 0; return done();
      default: return false;
    }
  }
  if (name == "uname") {
    auto* output = reinterpret_cast<bionic::guest::Utsname*>(frame.gp[0]);
    CallHost(host, frame);
    if (output && static_cast<int>(frame.gp[0]) == 0) {
      std::memset(output->machine, 0, sizeof(output->machine));
      std::memcpy(output->machine, "aarch64", 8);
    }
    return done();
  }
  if (name == "mallinfo" || name == "mallinfo2") {
    if (!regs.x[8]) {
      error = "ARM64 mallinfo missing indirect output address";
      return true;
    }
    frame.gp[0] = regs.x[8];
    CallHost(host, frame);
    return done();
  }
  if (name == "epoll_ctl" && frame.gp[3] && frame.gp[1] != 2) {
    EpollEvent source;
    std::memcpy(&source, reinterpret_cast<const void*>(frame.gp[3]), sizeof(source));
    const PackedEvent translated{source.events, source.data};
    frame.gp[3] = reinterpret_cast<Word>(&translated);
    CallHost(host, frame);
    return done();
  }
  if (name == "epoll_wait" || name == "epoll_pwait" || name == "epoll_pwait64" || name == "epoll_pwait2") {
    auto* destination = reinterpret_cast<std::uint8_t*>(frame.gp[1]);
    const auto maximum = static_cast<int>(frame.gp[2]);
    CallHost(host, frame);
    const int count = static_cast<int>(frame.gp[0]);
    if (count > 0 && (count > maximum || !destination)) {
      error = "ARM64 epoll invalid event count";
      return true;
    }
    for (int i = count; i > 0;) {
      --i;
      PackedEvent value;
      std::memcpy(&value, destination + i * sizeof(value), sizeof(value));
      const EpollEvent out{value.events, 0, value.data};
      std::memcpy(destination + i * sizeof(out), &out, sizeof(out));
    }
    return done();
  }
  const bool relative = name == "fstatat" || name == "fstatat64";
  if (relative || name == "stat" || name == "stat64" || name == "lstat" || name == "lstat64" ||
      name == "fstat" || name == "fstat64") {
    auto& argument = frame.gp[relative ? 2 : 1];
    if (!argument) return false;
    auto* output = reinterpret_cast<void*>(argument);
    RawStat temp{};
    argument = reinterpret_cast<Word>(&temp);
    CallHost(host, frame);
    if (static_cast<int>(frame.gp[0]) == 0) {
      const Stat st{temp.st_dev, temp.st_ino, temp.st_mode, static_cast<std::uint32_t>(temp.st_nlink),
                    temp.st_uid, temp.st_gid, temp.st_rdev, 0, temp.st_size, static_cast<std::int32_t>(temp.st_blksize),
                    0, temp.st_blocks, temp.st_atim, temp.st_mtim, temp.st_ctim, 0};
      std::memcpy(output, &st, sizeof(st));
    }
    return done();
  }
  return false;
}

}
