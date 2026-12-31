/* A breakpoint nobody debugs: a compiled one goes to the core's own exception
 * handlers, and Break() is no exception at all. Either would end the frontend
 * otherwise. */
#include <cstdint>
#include <cstdio>

#include "libretro/core_host_fault.h"
#include "xenia/base/debugging.h"
#include "xenia/base/platform.h"

#if XE_COMPILER_MSVC
#include <intrin.h>
#endif

static unsigned taken;
static unsigned wrong;

static int Take(xe_host_fault* fault, void* data) {
  ++taken;
  if (data != &taken || fault->kind != XE_FAULT_INSTRUCTION) {
    ++wrong;
  }
  /* The PC is on the breakpoint, but for x86-64 POSIX, where it is past it. */
#if XE_ARCH_ARM64
  xe_fault_set_pc(fault, xe_fault_pc(fault) + 4);
#elif XE_PLATFORM_WIN32
  xe_fault_set_pc(fault, xe_fault_pc(fault) + 1);
#endif
  return 1;
}

int main() {
  if (xe::debugging::IsDebuggerAttached()) {
    std::puts("SKIP: a debugger takes the breakpoints");
    return 0;
  }
  xe::debugging::Break();
  if (!xe_fault_install(Take, &taken)) {
    std::puts("FAIL: no handler");
    return 1;
  }
  xe::debugging::Break();
  if (taken) {
    std::puts("FAIL: Break() raised an exception with no debugger attached");
    return 1;
  }
  for (unsigned i = 0; i < 3; ++i) {
#if XE_COMPILER_MSVC
    __debugbreak();
#elif XE_ARCH_AMD64
    asm volatile("int3");
#else
    asm volatile("brk #0xF000");
#endif
  }
  xe_fault_uninstall(Take, &taken);
  if (taken != 3 || wrong) {
    std::printf("FAIL: %u of 3 breakpoints taken, %u wrong\n", taken, wrong);
    return 1;
  }
  std::puts("breakpoints without a debugger: ok");
  return 0;
}
