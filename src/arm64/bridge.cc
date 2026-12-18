#include "arm64/bridge.h"

#include <array>
#include <atomic>
#include <mutex>
#include <utility>

#include "abi/sysv_abi.h"

namespace elixir::arm64 {
namespace {
static_assert(offsetof(CallFrame, fp) == 48 && offsetof(CallFrame, overflow) == 176);
struct Target {
  std::uint64_t address;
  EntryHandler handler;
  void* context;
};
constexpr std::size_t kCapacity = 2048;
std::array<Target, kCapacity> targets{};
std::atomic<std::size_t> used{};
std::mutex target_mutex;
}

extern "C" ELIXIR_SYSV ELIXIR_NAKED void elixir_arm64_call_sysv(void*, CallFrame*) {
  __asm__ volatile(
      "pushq %r12\n\t"
      "pushq %r13\n\t"
      "subq $264, %rsp\n\t"
      "movq %rdi, %r12\n\t"
      "movq %rsi, %r13\n\t"
      "leaq 176(%r13), %rsi\n\t"
      "movq %rsp, %rdi\n\t"
      "movl $32, %ecx\n\t"
      "rep movsq\n\t"
      "movq 0(%r13), %rdi\n\t"
      "movq 8(%r13), %rsi\n\t"
      "movq 16(%r13), %rdx\n\t"
      "movq 24(%r13), %rcx\n\t"
      "movq 32(%r13), %r8\n\t"
      "movq 40(%r13), %r9\n\t"
      "movdqu 48(%r13), %xmm0\n\t"
      "movdqu 64(%r13), %xmm1\n\t"
      "movdqu 80(%r13), %xmm2\n\t"
      "movdqu 96(%r13), %xmm3\n\t"
      "movdqu 112(%r13), %xmm4\n\t"
      "movdqu 128(%r13), %xmm5\n\t"
      "movdqu 144(%r13), %xmm6\n\t"
      "movdqu 160(%r13), %xmm7\n\t"
      "movl $8, %eax\n\t"
      "callq *%r12\n\t"
      "movq %rax, 0(%r13)\n\t"
      "movq %rdx, 8(%r13)\n\t"
      "movdqu %xmm0, 48(%r13)\n\t"
      "movdqu %xmm1, 64(%r13)\n\t"
      "addq $264, %rsp\n\t"
      "popq %r13\n\t"
      "popq %r12\n\t"
      "retq\n\t");
}

ELIXIR_GUEST_API ELIXIR_ASM_CALLED void elixir_arm64_callback(std::size_t id, CallFrame* frame,
                                                                       const std::uint64_t* stack) {
  if (id >= used.load(std::memory_order_acquire)) {
    frame->gp[0] = 0;
    return;
  }
  const auto& target = targets[id];
  target.handler(target.context, target.address, *frame, stack);
}

extern "C" ELIXIR_SYSV ELIXIR_NAKED ELIXIR_ASM_CALLED void elixir_arm64_receive() {
  __asm__ volatile(
      "subq $440, %rsp\n\t"
      "movq %rdi, 0(%rsp)\n\t"
      "movq %rsi, 8(%rsp)\n\t"
      "movq %rdx, 16(%rsp)\n\t"
      "movq %rcx, 24(%rsp)\n\t"
      "movq %r8, 32(%rsp)\n\t"
      "movq %r9, 40(%rsp)\n\t"
      "movdqu %xmm0, 48(%rsp)\n\t"
      "movdqu %xmm1, 64(%rsp)\n\t"
      "movdqu %xmm2, 80(%rsp)\n\t"
      "movdqu %xmm3, 96(%rsp)\n\t"
      "movdqu %xmm4, 112(%rsp)\n\t"
      "movdqu %xmm5, 128(%rsp)\n\t"
      "movdqu %xmm6, 144(%rsp)\n\t"
      "movdqu %xmm7, 160(%rsp)\n\t"
      "movq %r10, %rdi\n\t"
      "movq %rsp, %rsi\n\t"
      "leaq 448(%rsp), %rdx\n\t"
      "callq elixir_arm64_callback\n\t"
      "movq 0(%rsp), %rax\n\t"
      "movq 8(%rsp), %rdx\n\t"
      "movdqu 48(%rsp), %xmm0\n\t"
      "movdqu 64(%rsp), %xmm1\n\t"
      "addq $440, %rsp\n\t"
      "retq\n\t");
}

namespace {
template <std::size_t I>
ELIXIR_SYSV ELIXIR_NAKED void Enter() {
  __asm__ volatile("movl %0, %%r10d\n\tjmp elixir_arm64_receive\n\t" : : "i"(I));
}

template <std::size_t... I>
auto Entries(std::index_sequence<I...>) {
  return std::array<abi::SysvFn<void()>, sizeof...(I)>{{&Enter<I>...}};
}
}

void* HostEntry(std::uint64_t address, EntryHandler handler, void* context) {
  if (!address || !handler) return nullptr;
  static const auto entries = Entries(std::make_index_sequence<kCapacity>{});
  std::lock_guard lock(target_mutex);
  const auto count = used.load(std::memory_order_relaxed);
  for (std::size_t i = 0; i < count; ++i) {
    const auto& target = targets[i];
    if (target.address == address && target.handler == handler && target.context == context)
      return reinterpret_cast<void*>(entries[i]);
  }
  if (count == kCapacity) return nullptr;
  targets[count] = {address, handler, context};
  used.store(count + 1, std::memory_order_release);
  return reinterpret_cast<void*>(entries[count]);
}

void CallHost(void* target, CallFrame& frame) {
  elixir_arm64_call_sysv(target, &frame);
}
}
