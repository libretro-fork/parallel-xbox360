/* A breakpoint nobody debugs: a compiled one goes to the core's own exception
 * handlers, and Break() is no exception at all. Either would end the frontend
 * otherwise. */
#include <cstdint>
#include <cstdio>

#include "xenia/base/debugging.h"
#include "xenia/base/exception_handler.h"
#include "xenia/base/platform.h"

#if XE_COMPILER_MSVC
#include <intrin.h>
#endif

#if !XE_PLATFORM_WIN32
#include "xenia/base/logging.h"
#include "xenia/base/threading.h"

/* What the handler reaches for a real fault only. */
namespace xe {
namespace logging {
bool IsLogEnabled(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() { return {nullptr, 0}; }
void AppendLogLine(LogLevel, const char, size_t) {}
}  // namespace internal
}  // namespace logging
namespace threading {
bool Fiber::IsStackOverflowFault(const void*) { return false; }
}  // namespace threading
}  // namespace xe
#endif

static unsigned taken;
static unsigned wrong;

static bool Take(xe::Exception* ex, void* data) {
  ++taken;
  if (data != &taken ||
      ex->code() != xe::Exception::Code::kIllegalInstruction) {
    ++wrong;
  }
  /* The PC is on the breakpoint, but for x86-64 POSIX, where it is past it. */
#if XE_ARCH_ARM64
  ex->set_resume_pc(ex->pc() + 4);
#elif XE_PLATFORM_WIN32
  ex->set_resume_pc(ex->pc() + 1);
#endif
  return true;
}

int main() {
  if (xe::debugging::IsDebuggerAttached()) {
    std::puts("SKIP: a debugger takes the breakpoints");
    return 0;
  }
  xe::debugging::Break();
  xe::ExceptionHandler::Install(Take, &taken);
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
  xe::ExceptionHandler::Uninstall(Take, &taken);
  if (taken != 3 || wrong) {
    std::printf("FAIL: %u of 3 breakpoints taken, %u wrong\n", taken, wrong);
    return 1;
  }
  std::puts("breakpoints without a debugger: ok");
  return 0;
}
