/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/platform_win.h"
#include "xenia/base/threading.h"

XE_NTDLL_IMPORT(NtDelayExecution, cls_NtDelayExecution,
                NtDelayExecutionPointer);

namespace xe {
namespace threading {

uint32_t current_thread_system_id() {
  return static_cast<uint32_t>(GetCurrentThreadId());
}

// checked ntoskrnl, it does not modify delay, so we can place this as a
// constant and avoid creating a stack variable
static const LARGE_INTEGER sleepdelay0_for_maybeyield{{0LL}};

void MaybeYield() {
  // chrispy: SwitchToThread will only switch to a ready thread on the current
  // processor, so if one is not ready we end up spinning, constantly calling
  // switchtothread without doing any work, heating up the users cpu sleep(0)
  // however will yield to threads on other processors and surrenders the
  // current timeslice
  NtDelayExecutionPointer.invoke(0, &sleepdelay0_for_maybeyield);
}
void NanoSleep(int64_t ns) {
  // nanosleep is done in 100 nanosecond increments
  int64_t in_nt_increments = ns / 100LL;
  if (in_nt_increments == 0 && ns != 0) {
    // if we're explicitly requesting a delay of 0 ns, let it go through,
    // otherwise if it was less than a 100ns increment we round up to 100ns
    in_nt_increments = 1;
  }
  in_nt_increments = -in_nt_increments;
  NtDelayExecutionPointer.invoke(0, &in_nt_increments);
}
void SyncMemory() { MemoryBarrier(); }

void SleepUs(uint64_t us) {
  if (us < 100) {
    MaybeYield();
  } else {
    // INFINITE is no time.
    ::Sleep(DWORD(std::min<uint64_t>(us / 1000, INFINITE - 1)));
  }
}

void NanoSleepPrecise(int64_t ns) { NanoSleep(ns); }

TlsHandle AllocateTlsHandle() { return TlsAlloc(); }

bool FreeTlsHandle(TlsHandle handle) { return TlsFree(handle) ? true : false; }

uintptr_t GetTlsValue(TlsHandle handle) {
  return reinterpret_cast<uintptr_t>(TlsGetValue(handle));
}

bool SetTlsValue(TlsHandle handle, uintptr_t value) {
  return TlsSetValue(handle, reinterpret_cast<void*>(value)) ? true : false;
}

}  // namespace threading
}  // namespace xe
