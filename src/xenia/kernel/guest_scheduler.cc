/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "libretro/core_draw_stats.h"
#include "xenia/kernel/guest_scheduler.h"

#include <algorithm>
#include <new>
#include <chrono>
#include <cstdio>

#include "xenia/base/assert.h"
#include "libretro/core_clock.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/mutex.h"
#include "xenia/base/profiling.h"
#include "xenia/cpu/backend/backend.h"
#include "xenia/cpu/ppc/ppc_context.h"
#include "xenia/cpu/processor.h"
#include "xenia/kernel/kernel_flags.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xobject.h"
#include "xenia/kernel/xthread.h"

namespace xe {
namespace kernel {

// How long a thread runs before one of its priority gets a turn.
static constexpr uint32_t kQuantumUs = 1000;

// Logical CPU index of the host thread currently executing, or -1 on any
// non-dispatch thread. Set by each CPU's RunLoop.
static thread_local int t_current_cpu = -1;

// Set while a shared I/O worker is inside a queued call, so code reached from
// it can tell it is not on a guest thread.
static thread_local bool t_in_blocking_call = false;
// The lane of the call that runs on this thread.
static thread_local GuestScheduler::CallLane* t_call_lane = nullptr;

// Off a dispatch thread there is no CPU to index, so the caller must bail.
static bool OnDispatchThread(const char* what) {
  if (t_current_cpu >= 0) {
    return true;
  }
  XELOGW("GuestScheduler: {} called off a dispatch thread, ignoring", what);
  return false;
}

static XThread* ThreadOf(const xe_ready_link* link) {
  return static_cast<XThread*>(link->item);
}

// Clamps a thread's priority to the ready-queue index range [0, 31].
static int ClampPriority(int32_t priority) {
  return priority < 0 ? 0 : (priority > 31 ? 31 : priority);
}

// Priority levels selectable during a background-scheduling window, verbatim
// from the console. Admits 0-9 and locks out 10-17, and also clears 19, 22, 25
// and 28 for reasons nobody has characterised - kept as-is rather than
// tidied.
static constexpr uint32_t kBackgroundReadyMask = 0xEDB403FFu;
// Window length. The console arms its decrementer for 50000 ticks, which at
// the Xenon timebase of 49.875 MHz is almost exactly 1 ms.
static constexpr uint32_t kBackgroundWindowUs = 1002;
// Floor on the spacing between windows, just under a frame so a real vblank is
// never skipped. Our vblank hook runs free with the refresh cap off.
static constexpr uint32_t kBackgroundPeriodUs = 16000;

// Consumes the head-requeue request left by a preemption or a re-poll wake.
static bool TakeHeadRequeue(XThread::SchedulerLinks& links) {
  bool at_head = links.preempted || links.repoll_preempt;
  links.preempted = false;
  links.repoll_preempt = false;
  return at_head;
}

// Reporting threshold for the lock case.
static constexpr uint32_t kLockPreemptDeferReport = 65536;

// JIT safepoint handler. The cold path cleared the flag, so the deferred
// cases re-set it to retry at the next safepoint.
static void PreemptCurrentFiber(void* /*raw_context*/) {
  XThread* self = XThread::GetCurrentFiberThread();
  if (!self) {
    return;
  }
  auto* context = self->thread_state()->context();
  auto& links = self->scheduler_links();
  // A co-resident fiber would re-enter the recursive lock on this host thread
  // and silently break mutual exclusion, which is why the switch waits. Report
  // a fiber stuck here instead - it means guest code is spinning under the
  // global lock, which the lock's own holder has to resolve.
  if (xe::global_critical_region::is_held_by_current_thread()) {
    context->preempt_requested = 1;
    if (++links.preempt_defers_lock == kLockPreemptDeferReport) {
      XELOGW(
          "GuestScheduler: fiber tid={:08X} '{}' has declined {} preemptions "
          "holding the global critical region; co-resident fibers cannot run",
          self->thread_id(), self->thread_name(), kLockPreemptDeferReport);
    }
    return;
  }
  links.preempt_defers_lock = 0;
  // At DISPATCH_LEVEL the console defers a switch, for the quantum or a readied
  // thread alike, until IRQL drops below DISPATCH_LEVEL. A DPC runs to
  // completion before anything else on its processor. Host teardown has no
  // console counterpart and doesn't wait.
  auto* kpcr = context->TranslateVirtualGPR<X_KPCR*>(context->r[13]);
  // User code runs at PASSIVE_LEVEL and its r13 is not the KPCR.
  const bool in_user_code =
      self->user_mode() && self->user_mode()->in_user_code;
  if (!in_user_code && kpcr->current_irql >= 2 &&
      !self->kernel_state()->guest_scheduler()->shutting_down()) {
    ++links.preempt_defers_irql;
    context->preempt_requested = 1;
    return;
  }
  links.preempt_defers_irql = 0;
  // Where the console would interrupt user code, saving its CR in the trap
  // frame, which code running meanwhile may change.
  if (in_user_code) {
    self->SaveInterruptedUserCr();
  }
  // Involuntary quantum end, so no yield to a lower-priority thread.
  self->kernel_state()->guest_scheduler()->YieldCurrentThread(true, false);
  if (in_user_code) {
    self->RestoreInterruptedUserCr();
  }
}

// Raw host ticks per us for the watchdog's deadline math, 0 if unusable.
static double CalibrateTicksPerUs() {
  // Median of three short samples. A single busy-spin sample can be stretched
  // by a migration between big and little cores or a DVFS transition mid-loop,
  // and the accept range below is far too wide to catch a merely skewed one.
  double samples[3] = {};
  for (double& sample : samples) {
    uint64_t qpc0 = xe_clock_ns();
    uint64_t tsc0 = xe_clock_cycles();
    uint64_t qpc_end = qpc0 + 500000;
    while (xe_clock_ns() < qpc_end) {
    }
    uint64_t qpc1 = xe_clock_ns();
    uint64_t tsc1 = xe_clock_cycles();
    double secs = qpc1 > qpc0 ? double(qpc1 - qpc0) / 1e9 : 0.0;
    sample = secs > 0.0 ? double(tsc1 - tsc0) / (secs * 1e6) : 0.0;
  }
  if (samples[0] > samples[1]) {
    std::swap(samples[0], samples[1]);
  }
  if (samples[1] > samples[2]) {
    std::swap(samples[1], samples[2]);
  }
  if (samples[0] > samples[1]) {
    std::swap(samples[0], samples[1]);
  }
  double per_us = samples[1];
  // Spans an x86 TSC at 1-6 GHz and an ARM64 generic timer at 1-100 MHz.
  if (per_us < 0.5 || per_us > 100000.0) {
    return 0.0;
  }
  return per_us;
}

GuestScheduler::GuestScheduler(KernelState* kernel_state)
    : kernel_state_(kernel_state), pause_gate_(xe_pause_gate_new()) {
  if (!pause_gate_) throw std::bad_alloc();
  xe_address_table_init(global_lock_hazard_callers_, 32);
  xe_pointer_pool_init(&posted_memory_);
  xe_call_ring_init(&io_pool_calls_);
  io_mailbox_ = xe_io_mailbox_new();
  if (!io_mailbox_) {
    xe_pause_gate_free(pause_gate_);
    throw std::bad_alloc();
  }
}

GuestScheduler::~GuestScheduler() {
  Shutdown();
  xe_pause_gate_free(pause_gate_);
  xe_io_mailbox_free(io_mailbox_);
  while (void* memory = xe_pointer_pool_take(&posted_memory_)) {
    ::operator delete(memory);
  }
}

void GuestScheduler::SetPaused(bool paused) {
  xe_pause_gate_set(pause_gate_, paused);
  if (!paused) return;
  // Only the CPU's idle fiber acknowledges, after all guest values have been
  // spilled. Wake idle CPUs too; a paused CPU must not wait for guest work.
  std::lock_guard<std::mutex> lock(lock_);
  for (Cpu& cpu : cpus_) {
    if (cpu.current_thread)
      cpu.current_thread->thread_state()->context()->preempt_requested = 1;
    cpu.ready_event.Set();
  }
}

bool GuestScheduler::WaitUntilPaused(int64_t timeout_us) {
  if (!started_.load()) return paused();
  return xe_pause_gate_wait_workers(pause_gate_, (1u << kMaxCpus) - 1,
                                    timeout_us) != 0;
}

int GuestScheduler::DispatchCpuOf(uint8_t guest_cpu) const {
  // Wrap rather than fold to 0: an out-of-range guest CPU is already unusual,
  // and folding every one of them onto CPU 0 stacks them on the dispatch
  // thread the main thread already uses.
  return guest_cpu % kMaxCpus;
}

int GuestScheduler::CpuOf(XThread* thread) const {
  return DispatchCpuOf(thread->guest_object<X_KTHREAD>()->current_cpu);
}

void GuestScheduler::EnsureStarted() {
  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true)) {
    return;
  }
  xe::cpu::backend::preempt_yield_handler = &PreemptCurrentFiber;
  double ticks_per_us = CalibrateTicksPerUs();
  ticks_per_us_ = ticks_per_us;
  quantum_ticks_ = static_cast<uint64_t>(ticks_per_us * kQuantumUs);
  background_ticks_ = static_cast<uint64_t>(ticks_per_us * kBackgroundWindowUs);
  background_period_ticks_ =
      static_cast<uint64_t>(ticks_per_us * kBackgroundPeriodUs);
  if (quantum_ticks_) {
    XELOGI("GuestScheduler: preemption slice = {} us ({} ticks)", kQuantumUs,
           quantum_ticks_);
  } else {
    // Priority and wake preemption still work, they raise the flag directly.
    XELOGW(
        "GuestScheduler: no timeslice preemption ({}), a fiber that never "
        "yields or waits can hog its CPU",
        ticks_per_us > 0.0 ? "the quantum is 0"
                           : "host tick counter did not calibrate");
  }

  if (quantum_ticks_) {
    xe::threading::Thread::CreationParameters params;
    watchdog_thread_ =
        xe::threading::Thread::Create(params, [this]() { WatchdogLoop(); });
    watchdog_thread_->set_name("Guest Scheduler Watchdog");
  }
  for (int i = 0; i < kMaxCpus; ++i) {
    xe::threading::Thread::CreationParameters params;
    cpus_[i].host_thread =
        xe::threading::Thread::Create(params, [this, i]() { RunLoop(i); });
    char name[16];
    std::snprintf(name, sizeof(name), "Guest CPU %d", i);
    cpus_[i].host_thread->set_name(name);
  }
}

void GuestScheduler::Shutdown() {
  if (!started_.load() && !io_started_.load()) {
    return;
  }
  if (stopped_.load()) {
    return;
  }
  shutting_down_.store(true);
  xe_pause_gate_stop(pause_gate_);
  for (Cpu& cpu : cpus_) {
    cpu.ready_event.Set();
  }
  io_event_.Set();
  watchdog_event_.Set();
  for (Cpu& cpu : cpus_) {
    if (!cpu.host_thread) {
      continue;
    }
    // Join before reset(), which only closes the handle. A spinning fiber
    // only leaves via the preempt flag, so keep raising it until the loop
    // drains.
    int waited_ms = 0;
    while (xe::threading::Wait(cpu.host_thread.get(), false, 50) ==
           xe::threading::WaitResult::kTimeout) {
      {
        std::lock_guard<std::mutex> lock(lock_);
        for (int i = 0; i < kMaxCpus; ++i) {
          if (XThread* running = cpus_[i].current_thread) {
            running->thread_state()->context()->preempt_requested = 1;
          }
        }
      }
      for (int i = 0; i < kMaxCpus; ++i) {
        cpus_[i].ready_event.Set();
      }
      waited_ms += 50;
      if (waited_ms % 2000 == 0) {
        XELOGW(
            "GuestScheduler: shutdown has waited {} ms for a dispatch thread, "
            "its fiber is not reaching a safepoint",
            waited_ms);
      }
    }
    cpu.host_thread.reset();
  }
  // Every dispatch thread has exited, so no fiber reaches a safepoint again.
  xe::cpu::backend::preempt_yield_handler = nullptr;
  if (watchdog_thread_) {
    xe::threading::Wait(watchdog_thread_.get(), false);
    watchdog_thread_.reset();
  }
  // Waits out a racing EnsureIoWorker and stops later ones starting a worker.
  std::call_once(io_once_, [] {});
  // Before the leftover fibers are reclaimed, so no worker still writes into a
  // parked fiber's stack.
  if (io_thread_) {
    xe::threading::Wait(io_thread_.get(), false);
    io_thread_.reset();
  }
  for (IoPoolWorker& worker : io_pool_) {
    // As above, for this one.
    std::call_once(worker.once, [] {});
    if (worker.thread) {
      worker.event.Set();
      xe::threading::Wait(worker.thread.get(), false);
      worker.thread.reset();
    }
  }
  // Free calls no worker is left to run. One that lives in its caller's frame
  // is the caller's to keep, and its caller is not coming back either.
  while (xe_io_message* message = xe_io_mailbox_take(io_mailbox_)) {
    DropCall(static_cast<HostCall*>(message->context));
  }
  DropPoolCalls();
  // Everything still linked is unreachable now that the dispatch threads are
  // gone. Reclaim each thread so a relaunch does not leak it and its stack.
  xe_ready_list leftovers = {};
  {
    std::lock_guard<std::mutex> lock(lock_);
    for (Cpu& cpu : cpus_) {
      for (xe_ready_list& level : cpu.ready.levels) {
        xe_ready_list_take(&leftovers, &level);
      }
      retro_atomic_store_relaxed_int(&cpu.ready.summary, 0);
      xe_ready_list_take(&leftovers, &cpu.blocked);
      xe_ready_list_take(&leftovers, &cpu.suspended);
      if (cpu.exited_thread) {
        xe_ready_list_append(&leftovers,
                             &cpu.exited_thread->scheduler_links().link);
        cpu.exited_thread = nullptr;
      }
      cpu.yield_to_other = nullptr;
      cpu.current_thread = nullptr;
      cpu.has_blocked.store(false, std::memory_order_relaxed);
    }
    for (xe_ready_link* link = leftovers.first; link; link = link->next) {
      auto& links = ThreadOf(link)->scheduler_links();
      links.queued = false;
      links.blocked = false;
      links.suspended = false;
    }
  }
  while (xe_ready_link* link = leftovers.first) {
    xe_ready_list_remove(&leftovers, link);
    XThread* const thread = ThreadOf(link);
    // A parked waiter's registration would otherwise dangle on the object.
    XObject::AbandonCooperativeWait(thread);
    thread->ReclaimExited();
  }
  stopped_.store(true);
}

void GuestScheduler::EnqueueReady(XThread* thread, int cpu_index,
                                  bool yield_to_other) {
  {
    std::lock_guard<std::mutex> lock(lock_);
    auto& links = thread->scheduler_links();
    // The single gate for every "make it runnable" request, so a state that
    // already owns its wake-up is a silent no-op. Blocked and suspended move
    // via RereadyBlocked and ResumeThread, all three lists sharing one link.
    if (links.blocked || links.suspended) {
      return;
    }
    // A running fiber's context is not saved until it yields, so only the
    // dispatch thread that owns it, links.cpu, may re-queue it.
    if (links.running && links.cpu != t_current_cpu) {
      return;
    }
    if (links.queued) {
      return;
    }
    links.queued = true;
    links.cpu = cpu_index;
    LinkReadyLocked(cpus_[cpu_index], thread, TakeHeadRequeue(links));
    if (yield_to_other) {
      cpus_[cpu_index].yield_to_other = thread;
    }
  }
  // Only a parked dispatch thread needs the syscall.
  if (cpus_[cpu_index].parked.load()) {
    cpus_[cpu_index].ready_event.Set();
  }
}

void GuestScheduler::MarkReady(XThread* thread) {
  assert_not_null(thread);
  // Don't re-enqueue a terminated thread, or a stray Resume could revive a
  // zombie.
  if (thread->guest_object<X_KTHREAD>()->thread_state ==
      KTHREAD_STATE_TERMINATED) {
    return;
  }
  EnqueueReady(thread, CpuOf(thread));
}

void GuestScheduler::ResumeThread(XThread* thread) {
  assert_not_null(thread);
  {
    std::lock_guard<std::mutex> lock(lock_);
    auto& links = thread->scheduler_links();
    if (links.suspended) {
      Cpu& cpu = cpus_[links.cpu];
      xe_ready_list_remove(&cpu.suspended, &links.link);
      links.suspended = false;
    }
  }
  // Only enqueues if it was never queued, e.g. created suspended.
  MarkReady(thread);
}

bool GuestScheduler::ParkSuspended(XThread* thread, int cpu_index) {
  std::lock_guard<std::mutex> lock(lock_);
  auto& links = thread->scheduler_links();
  // Re-read under the lock, a Resume racing the dispatcher's check would have
  // found us not yet parked and parking anyway would strand the thread.
  // Termination overrides suspension, run it so it can exit.
  if (thread->suspend_count() == 0 ||
      links.terminate_pending.load(std::memory_order_relaxed)) {
    return false;
  }
  // Clearing running last, so it is never both unowned and unlisted.
  links.suspended = true;
  links.cpu = cpu_index;
  links.quantum_deadline_tick = 0;
  xe_ready_list_append(&cpus_[cpu_index].suspended, &links.link);
  links.running = false;
  return true;
}

void GuestScheduler::UnlinkLocked(XThread* thread) {
  auto& links = thread->scheduler_links();
  if (links.cpu >= 0) {
    Cpu& cpu = cpus_[links.cpu];
    if (links.queued) {
      xe_ready_queue_remove(&cpu.ready, &links.link, links.queued_prio);
    } else if (links.blocked) {
      xe_ready_list_remove(&cpu.blocked, &links.link);
    } else if (links.suspended) {
      xe_ready_list_remove(&cpu.suspended, &links.link);
    }
  }
  links.queued = false;
  links.blocked = false;
  links.suspended = false;
}

XThread* GuestScheduler::DequeueReady(int cpu_index) {
  std::lock_guard<std::mutex> lock(lock_);
  Cpu& cpu = cpus_[cpu_index];
  uint32_t summary = xe_ready_queue_summary(&cpu.ready);
  if (!summary) {
    return nullptr;
  }

  // Strict priority alone lets a high-priority yield-spinner deadlock on the
  // lower-priority co-resident it depends on, so a voluntary yield opts out.
  XThread* yielder = cpu.yield_to_other;
  cpu.yield_to_other = nullptr;

  // Prefer the low priority band while a window is open. Unlike the console we
  // still run the locked-out band rather than idle, so a wrong mask can only
  // slow a thread down, never strand it.
  if (cpu.background_until_tick) {
    if (xe_clock_cycles() >= cpu.background_until_tick) {
      cpu.background_until_tick = 0;
    } else if (uint32_t banded = summary & kBackgroundReadyMask) {
      summary = banded;
    }
  }

  int level = xe_ready_highest(summary);
  xe_ready_link* link = cpu.ready.levels[level].first;
  // HACK with no console analogue, off unless guest_scheduler_spin_quanta is
  // set. The console starves this case too, so anything promoted here is a
  // thread the hardware would not have run. Background mode above is the real
  // mechanism - this only keeps a title moving whose defect is still unfound.
  if (yielder && ThreadOf(link) == yielder) {
    if (xe_ready_link* other = xe_ready_queue_after(&cpu.ready, link, level)) {
      link = other;
      level = ThreadOf(other)->scheduler_links().queued_prio;
    }
  }
  xe_ready_queue_remove(&cpu.ready, link, level);
  // Owned from here, not from SwitchTo, because in between it is in no list
  // and a concurrent MarkReady would queue it onto another CPU.
  XThread* const thread = ThreadOf(link);
  thread->scheduler_links().queued = false;
  thread->scheduler_links().running = true;
  return thread;
}

void GuestScheduler::LinkReadyLocked(Cpu& cpu, XThread* thread, bool at_head) {
  auto& links = thread->scheduler_links();
  int prio = ClampPriority(thread->priority());
  links.queued_prio = prio;
  xe_ready_queue_add(&cpu.ready, &links.link, prio, at_head);
  // Outranking the running fiber flags it, so its next JIT safepoint yields
  // and the dispatcher picks us.
  XThread* running = cpu.current_thread;
  if (running && running != thread &&
      prio > ClampPriority(running->priority())) {
    running->scheduler_links().preempted = true;
    running->thread_state()->context()->preempt_requested = 1;
  }
}

void GuestScheduler::RequeueForPriority(XThread* thread) {
  std::lock_guard<std::mutex> lock(lock_);
  auto& links = thread->scheduler_links();
  if (!links.queued || links.cpu < 0) {
    return;
  }
  Cpu& cpu = cpus_[links.cpu];
  xe_ready_queue_remove(&cpu.ready, &links.link, links.queued_prio);
  LinkReadyLocked(cpu, thread, false);
}

void GuestScheduler::MigrateForAffinity(XThread* thread) {
  int target = -1;
  {
    std::lock_guard<std::mutex> lock(lock_);
    auto& links = thread->scheduler_links();
    // A running fiber's context is not saved yet, so only its own dispatch
    // thread may move it. Parked ones re-home when they are made ready.
    if (!links.queued || links.running || links.cpu < 0) {
      return;
    }
    target = CpuOf(thread);
    if (target == links.cpu) {
      return;
    }
    Cpu& from = cpus_[links.cpu];
    xe_ready_queue_remove(&from.ready, &links.link, links.queued_prio);
    if (from.yield_to_other == thread) {
      from.yield_to_other = nullptr;
    }
    links.cpu = target;
    LinkReadyLocked(cpus_[target], thread, TakeHeadRequeue(links));
  }
  if (cpus_[target].parked.load()) {
    cpus_[target].ready_event.Set();
  }
}

bool GuestScheduler::ForgetThread(XThread* thread) {
  std::lock_guard<std::mutex> lock(lock_);
  auto& links = thread->scheduler_links();
  // A thread that ever ran has a live fiber stack and one a dispatch thread
  // owns is about to be switched to, so neither may be freed.
  const bool reclaimable = !links.has_run && !links.running;
  UnlinkLocked(thread);
  // Drop every raw pointer a CPU may still hold to it. A fiber detaching itself
  // keeps current_thread, which SwitchTo clears on the way out.
  for (Cpu& cpu : cpus_) {
    if (cpu.yield_to_other == thread) {
      cpu.yield_to_other = nullptr;
    }
    if (cpu.exited_thread == thread) {
      cpu.exited_thread = nullptr;
    }
    if (cpu.current_thread == thread && !links.running) {
      cpu.current_thread = nullptr;
    }
  }
  return reclaimable;
}

bool GuestScheduler::TerminateThread(XThread* thread) {
  int wake_cpu = -1;
  {
    std::lock_guard<std::mutex> lock(lock_);
    auto& links = thread->scheduler_links();
    links.terminate_pending.store(true, std::memory_order_relaxed);
    if (stopped_.load() || !started_.load()) {
      // No dispatcher will ever run it again, detach it and let the caller
      // free the stack, parked frames and all.
      UnlinkLocked(thread);
      assert_false(links.running);
      return !links.running;
    }
    if (links.running) {
      // Force it to a safepoint, where ExitIfTerminated ends it.
      thread->thread_state()->context()->preempt_requested = 1;
      return false;
    }
    if (links.blocked || links.suspended) {
      // Termination overrides a wait or suspend. Dispatch it so it exits on
      // its own stack and the idle loop reclaims it.
      UnlinkLocked(thread);
      links.queued = true;
      LinkReadyLocked(cpus_[links.cpu], thread, true);
      wake_cpu = links.cpu;
    } else if (!links.queued && !links.has_run) {
      // Created suspended and never queued, nothing is on its stack.
      return true;
    }
    // A queued thread diverts at its resume point, and one that already
    // exited or crashed is the dispatcher's to reclaim.
  }
  if (wake_cpu >= 0 && cpus_[wake_cpu].parked.load()) {
    cpus_[wake_cpu].ready_event.Set();
  }
  return false;
}

void GuestScheduler::SwitchTo(XThread* next) {
  assert_not_null(next);
  assert_not_null(next->dispatch_fiber());
  auto& links = next->scheduler_links();
  if (!links.has_run) {
    links.has_run = true;
    dispatched_any_.store(true);
    XELOGI("GuestScheduler: first run tid={:08X} '{}'", next->thread_id(),
           next->thread_name());
  }
  {
    std::lock_guard<std::mutex> lock(lock_);
    assert_true(links.running);
    cpus_[t_current_cpu].switch_seq.fetch_add(1, std::memory_order_relaxed);
    cpus_[t_current_cpu].current_thread = next;
    // Grant a fresh slice only if the previous one was consumed. A preempted
    // thread resumes with its remainder, so its quantum end still arrives.
    if (!links.quantum_deadline_tick) {
      links.quantum_deadline_tick = xe_clock_cycles() + quantum_ticks_;
    }
    cpus_[t_current_cpu].quantum_deadline_tick = links.quantum_deadline_tick;
  }
  XThread::SetCurrentThread(next);
  next->guest_object<X_KTHREAD>()->thread_state = KTHREAD_STATE_RUNNING;
  // A flag raised while this fiber was off-CPU is stale, the dispatcher
  // already served it. A raise racing this clear is restored by the watchdog.
  next->thread_state()->context()->preempt_requested = 0;
  // The profiler keys its scope stack by host thread, so without this every
  // fiber dispatched here would nest its scopes inside whichever one ran
  // before it. A yield resumes this line, so the restore below pairs with it.
  // With no log of its own the fiber shares this dispatch thread's, which
  // misattributes but still records.
  void* fiber_log = links.profiler_log;
  void* dispatch_log = fiber_log ? Profiler::SwapThreadLog(fiber_log) : nullptr;
  next->dispatch_fiber()->SwitchTo();
  if (fiber_log) {
    Profiler::SwapThreadLog(dispatch_log);
  }
  // Back on the idle fiber.
  {
    std::lock_guard<std::mutex> lock(lock_);
    links.running = false;
    cpus_[t_current_cpu].current_thread = nullptr;
  }
  XThread::SetCurrentThread(nullptr);
}

void GuestScheduler::ReportGlobalLockHazard() {
  XThread* self = XThread::GetCurrentThread();
  const uint32_t guest_lr =
      self ? uint32_t(self->thread_state()->context()->lr) : 0;
  size_t index;
  const int inserted = xe_address_table_insert(
      global_lock_hazard_callers_, xe::countof(global_lock_hazard_callers_),
      guest_lr, &index);
  if (inserted < 0 ||
      (inserted && index + 1 == xe::countof(global_lock_hazard_callers_))) {
    retro_atomic_store_relaxed_int(&global_lock_hazard_saturated_, 1);
  }
  if (inserted <= 0) {
    return;
  }
  XELOGW(
      "GuestScheduler: fiber tid={:08X} '{}' yielded while holding the global "
      "critical region (guest lr={:08X}). A co-resident fiber can now re-enter "
      "the recursive lock.",
      self ? self->thread_id() : 0, self ? self->thread_name().c_str() : "?",
      guest_lr);
}

void GuestScheduler::YieldToScheduler() {
  if (!OnDispatchThread("YieldToScheduler")) {
    return;
  }
  if (!retro_atomic_load_relaxed_int(&global_lock_hazard_saturated_) &&
      xe::global_critical_region::is_held_by_current_thread()) {
    ReportGlobalLockHazard();
  }
  cpus_[t_current_cpu].idle_fiber->SwitchTo();
}

void GuestScheduler::ExitIfTerminated() {
  XThread* self = XThread::GetCurrentFiberThread();
  if (!self || !self->scheduler_links().terminate_pending.load(
                   std::memory_order_relaxed)) {
    return;
  }
  // The wait registration may be newer than the one Terminate abandoned.
  XObject::AbandonCooperativeWait(self);
  // A park or dispatch since the terminate may have overwritten this.
  self->guest_object<X_KTHREAD>()->thread_state = KTHREAD_STATE_TERMINATED;
  NotifyThreadExited(self);
  YieldToScheduler();  // never returns
}

bool GuestScheduler::YieldCurrentThread(bool quantum_end, bool to_lower) {
  if (!OnDispatchThread("YieldCurrentThread")) {
    return false;
  }
  // An externally terminated thread stops here.
  ExitIfTerminated();
  XThread* self = XThread::GetCurrentThread();
  auto& links = self->scheduler_links();
  // Neither a preemption nor a re-poll wake is a quantum end, so both resume at
  // the head with the rest of the slice and no decay.
  bool keep_slice = links.preempted || links.repoll_preempt;
  // Only a slice actually run out leaves a spinning fiber. A wait or voluntary
  // yield means it can give up the CPU, and a bump that kept its slice did not
  // cost it one.
  if (to_lower) {
    links.unyielded_quanta = 0;
  } else if (!keep_slice) {
    ++links.unyielded_quanta;
  }
  if (quantum_end && !keep_slice) {
    self->OnQuantumEnd();
  }
  if (!keep_slice) {
    links.quantum_deadline_tick = 0;
  }
  int cpu_index = t_current_cpu;
  uint64_t seq_before =
      cpus_[cpu_index].switch_seq.load(std::memory_order_relaxed);
  // Re-queue on the current CPU, not the affinity CPU, because our context is
  // not saved until the yield below and another CPU must not grab it yet.
  EnqueueReady(self, t_current_cpu, to_lower);
  YieldToScheduler();
  // Terminated while queued.
  ExitIfTerminated();
  // One dispatch is our own resume, more means another fiber ran in between.
  // A migration to another CPU counts as scheduling activity outright.
  return t_current_cpu != cpu_index ||
         cpus_[cpu_index].switch_seq.load(std::memory_order_relaxed) -
                 seq_before >
             1;
}

bool GuestScheduler::YieldExecution(bool quantum_end) {
  if (!OnDispatchThread("YieldExecution")) {
    return false;
  }
  XThread* self = XThread::GetCurrentThread();
  auto& links = self->scheduler_links();
  int cpu_index = t_current_cpu;
  Cpu& cpu = cpus_[cpu_index];
  // Anything RunLoop would act on before re-dispatching this fiber.
  if (xe_ready_queue_summary(&cpu.ready) ||
      self->thread_state()->context()->preempt_requested || links.preempted ||
      links.repoll_preempt ||
      links.terminate_pending.load(std::memory_order_relaxed) ||
      cpu.repoll_now.load(std::memory_order_relaxed) || self->suspend_count() ||
      CpuOf(self) != cpu_index || xe_clock_ms() >= cpu.next_timed_repoll_ms) {
    return YieldCurrentThread(quantum_end);
  }
  links.unyielded_quanta = 0;
  return false;
}

void GuestScheduler::SpinYield(uint32_t host_sleep_ms) {
  XThread* self = XThread::GetCurrentFiberThread();
  if (self) {
    // The holder we spin on may be a fiber queued behind us on this same
    // dispatch thread, so yielding the host thread would never let it run.
    auto* scheduler = self->kernel_state()->guest_scheduler();
    if (host_sleep_ms) {
      // Parking rather than re-queueing, so a lone fiber idles instead of
      // spinning its dispatch thread at full speed.
      scheduler->BlockCurrentThread();
    } else {
      scheduler->YieldCurrentThread(false);
    }
    return;
  }
  if (host_sleep_ms) {
    xe::threading::SleepMs(host_sleep_ms);
  } else {
    xe::threading::MaybeYield();
  }
}

void GuestScheduler::EnsureIoWorker() {
  std::call_once(io_once_, [this]() {
    xe::threading::Thread::CreationParameters params;
    io_thread_ =
        xe::threading::Thread::Create(params, [this]() { IoWorkerLoop(); });
    io_thread_->set_name("Guest I/O");
    io_started_.store(true);
  });
}

bool GuestScheduler::CurrentThreadOffloadsBlockingCalls() {
  if (!XThread::GetCurrentFiberThread()) {
    return false;
  }
  // The offloaded call can need the global critical region itself, and only
  // this fiber can release it, so holding it means running inline.
  return !xe::global_critical_region::is_held_by_current_thread();
}

void GuestScheduler::WaitOnFence(xe::threading::Fence& fence) {
  XThread* self = XThread::GetCurrentFiberThread();
  if (!self) {
    fence.Wait();
    return;
  }
  auto* scheduler = self->kernel_state()->guest_scheduler();
  self->set_cooperative_wait_shape(XThread::CooperativeWaitKind::kFence,
                                   nullptr, 0);
  while (!fence.TryWait()) {
    // The signaler touches the fence on this stack, terminate must not free
    // it.
    scheduler->BlockCurrentThread(0, 0, false, false);
  }
  self->clear_cooperative_wait_shape();
}

void* GuestScheduler::TakePostedMemory() {
  void* const memory = xe_pointer_pool_take(&posted_memory_);
  return memory ? memory : ::operator new(kPostedBytes);
}

void GuestScheduler::ReturnPostedMemory(void* memory) {
  if (!xe_pointer_pool_put(&posted_memory_, memory)) {
    ::operator delete(memory);
  }
}

void GuestScheduler::PostHostCallRecord(HostCall* call,
                                        BlockingCallClass call_class,
                                        CallLane* lane) {
  call->message.context = call;
  xe_pause_gate_work_begin(pause_gate_);
  if (lane) {
    if (AddToLane(lane, call, call_class)) {
      PostLane(lane);
    }
    return;
  }
  if (!EnqueueBlockingCall(call, call_class)) {
    RunBlockingCall(call);
  }
}

bool GuestScheduler::AddToLane(CallLane* lane, HostCall* call,
                               BlockingCallClass call_class) {
  if (!xe_call_lane_add(&lane->calls, &call->message.link)) {
    return false;
  }
  lane->owner->Retain();
  lane->scheduler = this;
  lane->call_class = call_class;
  return true;
}

void GuestScheduler::PostLane(CallLane* lane) {
  // Nobody looks at the record of the last one any more, as it was entered.
  lane->runner.invoke = &RunLane;
  lane->runner.drop = &DropLane;
  lane->runner.context = lane;
  PostHostCallRecord(&lane->runner, lane->call_class);
}

static GuestScheduler::HostCall* NextInLane(GuestScheduler::CallLane* lane) {
  return static_cast<GuestScheduler::HostCall*>(
      reinterpret_cast<xe_io_message*>(xe_call_lane_first(&lane->calls))
          ->context);
}

bool GuestScheduler::RunNextInLane(CallLane* lane) {
  CallLane* const previous = t_call_lane;
  t_call_lane = lane;
  RunBlockingCall(NextInLane(lane));
  t_call_lane = previous;
  return xe_call_lane_done(&lane->calls) != 0;
}

void GuestScheduler::RunLane(void* context) {
  auto* const lane = static_cast<CallLane*>(context);
  XObject* const owner = lane->owner;
  while (lane->scheduler->RunNextInLane(lane)) {
  }
  owner->Release();
}

void GuestScheduler::DropLane(void* context) {
  auto* const lane = static_cast<CallLane*>(context);
  XObject* const owner = lane->owner;
  do {
    DropCall(NextInLane(lane));
  } while (xe_call_lane_done(&lane->calls));
  owner->Release();
}

void GuestScheduler::RunHostCall(BlockingIoCall call,
                                 BlockingCallClass call_class, CallLane* lane) {
  if (!lane || lane == t_call_lane) {
    call();
    return;
  }
  struct Request {
    HostCall record;
    BlockingIoCall call;
    std::atomic<bool> done{false};
    // What the caller waits for in the end, so this is gone after that is set.
    xe::threading::Event finished{false, false};

    static void Run(void* context) {
      auto* const request = static_cast<Request*>(context);
      request->call();
      request->done.store(true);
      request->finished.Set();
    }
  } request;
  request.call = call;
  request.record.invoke = &Request::Run;
  request.record.context = &request;
  request.record.message.context = &request.record;
  xe_pause_gate_work_begin(pause_gate_);
  if (AddToLane(lane, &request.record, call_class)) {
    // Another can still have come before it.
    bool more = true;
    while (more && !request.done.load()) {
      more = RunNextInLane(lane);
    }
    // The others are for a worker.
    if (more) {
      PostLane(lane);
    } else {
      lane->owner->Release();
    }
  }
  xe::threading::Wait(&request.finished, false);
}

bool GuestScheduler::EnqueueBlockingCall(HostCall* call,
                                         BlockingCallClass call_class) {
  if (call_class == BlockingCallClass::kConcurrent) {
    return EnqueuePoolCall(call);
  }
  EnsureIoWorker();
  if (shutting_down_.load()) return false;
  xe_io_mailbox_push(io_mailbox_, &call->message);
  io_event_.Set();
  return true;
}

bool GuestScheduler::CurrentThreadIsBlockingCallWorker() {
  return t_in_blocking_call;
}

void GuestScheduler::RunBlockingCall(HostCall* call) {
  const bool previous_worker = t_in_blocking_call;
  t_in_blocking_call = true;
  // Read out first: the record may be gone the moment the call is entered.
  void (*const invoke)(void*) = call->invoke;
  void* const context = call->context;
  try {
    invoke(context);
  } catch (...) {
    t_in_blocking_call = previous_worker;
    xe_pause_gate_work_end(pause_gate_);
    throw;
  }
  t_in_blocking_call = previous_worker;
  xe_pause_gate_work_end(pause_gate_);
}

void GuestScheduler::IoWorkerLoop() {
  Profiler::ThreadEnter("GuestScheduler IO");
  while (!shutting_down_.load()) {
    xe_io_message* message = xe_io_mailbox_take(io_mailbox_);
    if (!message) {
      xe::threading::Wait(&io_event_, false);
      continue;
    }
    RunBlockingCall(static_cast<HostCall*>(message->context));
  }
}

void GuestScheduler::DropCall(HostCall* call) {
  if (call->drop) {
    call->drop(call->context);
  }
}

void GuestScheduler::DropPoolCalls() {
  while (void* call = xe_call_ring_take(&io_pool_calls_)) {
    DropCall(static_cast<HostCall*>(call));
  }
}

void GuestScheduler::WakePoolWorker() {
  const int idle = xe_call_ring_wake(&io_pool_calls_);
  if (idle >= 0) {
    io_pool_[idle].event.Set();
    return;
  }
  // All that there are have a call that may take long.
  const int index =
      io_pool_count_.load(std::memory_order_relaxed) < kMaxIoPoolThreads
          ? io_pool_count_.fetch_add(1)
          : kMaxIoPoolThreads;
  if (index >= kMaxIoPoolThreads) {
    return;
  }
  IoPoolWorker& worker = io_pool_[index];
  std::call_once(worker.once, [this, &worker, index]() {
    xe::threading::Thread::CreationParameters params;
    worker.thread = xe::threading::Thread::Create(
        params, [this, index]() { IoPoolWorkerLoop(index); });
    char name[16];
    std::snprintf(name, sizeof(name), "Guest I/O %d", index);
    worker.thread->set_name(name);
    io_started_.store(true);
  });
}

bool GuestScheduler::EnqueuePoolCall(HostCall* call) {
  if (shutting_down_.load() || !xe_call_ring_post(&io_pool_calls_, call)) {
    return false;
  }
  WakePoolWorker();
  if (shutting_down_.load()) {
    // It may have come after the last look for what no worker is left to run.
    DropPoolCalls();
  }
  return true;
}

void GuestScheduler::IoPoolWorkerLoop(int index) {
  Profiler::ThreadEnter("GuestScheduler IO Pool");
  while (!shutting_down_.load()) {
    void* call = xe_call_ring_take(&io_pool_calls_);
    if (!call) {
      xe_call_ring_sleep(&io_pool_calls_, index);
      call = xe_call_ring_take(&io_pool_calls_);
      if (!call && !shutting_down_.load()) {
        xe::threading::Wait(&io_pool_[index].event, false);
      }
      const bool woken = !xe_call_ring_stay(&io_pool_calls_, index);
      if (!call) {
        continue;
      }
      if (woken) {
        WakePoolWorker();
      }
    }
    RunBlockingCall(static_cast<HostCall*>(call));
  }
}

void GuestScheduler::WakeAll() {
  if (!started_.load()) {
    return;
  }
  // Skip the lock when no CPU has a blocked waiter. A stale hint costs at
  // most one backoff interval.
  bool any_blocked = false;
  for (int i = 0; i < kMaxCpus; ++i) {
    if (cpus_[i].has_blocked.load()) {
      any_blocked = true;
      break;
    }
  }
  if (!any_blocked) {
    return;
  }
  // Ask each CPU with a blocked waiter to re-poll, bumping its runner only when
  // a waiter outranks it - an equal-priority bump would head-requeue it past
  // ready threads on every signal. The waiter may not re-poll ready, so this is
  // repoll_preempt and not links.preempted.
  {
    std::lock_guard<std::mutex> lock(lock_);
    for (int i = 0; i < kMaxCpus; ++i) {
      Cpu& cpu = cpus_[i];
      if (!cpu.blocked.first) {
        continue;
      }
      cpu.repoll_now.store(true, std::memory_order_relaxed);
      XThread* running = cpu.current_thread;
      if (running &&
          cpu.max_blocked_prio > ClampPriority(running->priority())) {
        running->scheduler_links().repoll_preempt = true;
        running->thread_state()->context()->preempt_requested = 1;
      }
    }
  }
  for (int i = 0; i < kMaxCpus; ++i) {
    if (cpus_[i].has_blocked.load(std::memory_order_relaxed) &&
        cpus_[i].parked.load()) {
      cpus_[i].ready_event.Set();
    }
  }
}

void GuestScheduler::WakeForSignal(const XObject* object) {
  if (!started_.load()) {
    return;
  }
  bool any_blocked = false;
  for (int i = 0; i < kMaxCpus; ++i) {
    if (cpus_[i].has_blocked.load()) {
      any_blocked = true;
      break;
    }
  }
  if (!any_blocked) {
    return;
  }
  bool wake[kMaxCpus] = {};
  {
    std::lock_guard<std::mutex> lock(lock_);
    // Wake the CPUs hosting a waiter whose wait includes this object. The
    // walk is bounded by the blocked population, which the empty-yield fast
    // path keeps small.
    for (int i = 0; i < kMaxCpus; ++i) {
      Cpu& cpu = cpus_[i];
      if (!cpu.blocked.first) {
        continue;
      }
      bool any_watcher = false;
      int watcher_prio = 0;
      for (xe_ready_link* link = cpu.blocked.first; link; link = link->next) {
        XThread* const t = ThreadOf(link);
        auto& links = t->scheduler_links();
        bool watches = t->cooperative_wait_object() == object;
        if (!watches) {
          for (uint8_t j = 0; j < links.wait_gate_count; ++j) {
            if (links.wait_gate_objects[j] == object) {
              watches = true;
              break;
            }
          }
        }
        if (watches) {
          int prio = ClampPriority(t->priority());
          watcher_prio = any_watcher ? std::max(watcher_prio, prio) : prio;
          any_watcher = true;
        }
      }
      if (!any_watcher) {
        continue;
      }
      cpu.repoll_now.store(true, std::memory_order_relaxed);
      XThread* running = cpu.current_thread;
      // Speculative like WakeAll's, so a re-poll wake rather than a preemption.
      if (running && watcher_prio > ClampPriority(running->priority())) {
        running->scheduler_links().repoll_preempt = true;
        running->thread_state()->context()->preempt_requested = 1;
      }
      wake[i] = true;
    }
  }
  for (int i = 0; i < kMaxCpus; ++i) {
    if (wake[i] && cpus_[i].parked.load()) {
      cpus_[i].ready_event.Set();
    }
  }
}

void GuestScheduler::NotifyThreadExited(XThread* thread) {
  if (!OnDispatchThread("NotifyThreadExited")) {
    return;
  }
  XELOGI("GuestScheduler: exited tid={:08X} '{}'", thread->thread_id(),
         thread->thread_name());
  // This CPU's dispatch loop reclaims it, since we can't drop the last handle
  // while running on its fiber.
  cpus_[t_current_cpu].exited_thread = thread;
}

void GuestScheduler::BlockCurrentThread(uint64_t deadline_ms,
                                        uint32_t wait_epoch, bool alertable,
                                        bool interruptible) {
  if (!OnDispatchThread("BlockCurrentThread")) {
    return;
  }
  if (interruptible) {
    ExitIfTerminated();
  }
  XThread* self = XThread::GetCurrentThread();
  int cpu_index = t_current_cpu;
  // Gate only types whose every satisfying transition calls
  // WakeCooperativeWaiters, anything else polls every pass.
  XObject* wait_object = self->cooperative_wait_object();
  bool gated = false;
  if (wait_object) {
    gated = wait_object->SignalsCooperativeWaiters();
  } else if (self->cooperative_wait_set_count()) {
    // Multi-wait: gated on the summed epoch of its whole set. Without this it
    // re-readied on every pass, which is most of the scheduler's churn in
    // titles that park worker pools on WaitForMultipleObjects.
    gated = true;
  } else if (deadline_ms && !alertable &&
             static_cast<XThread::CooperativeWaitKind>(
                 self->scheduler_links().wait_kind) ==
                 XThread::CooperativeWaitKind::kDelay) {
    // Pure timed sleep: only the clock can end it, so park until the deadline
    // instead of waking every kPollBackoffMs. Keyed to the delay wait kind -
    // a timed wait whose objects could not be tracked (a 9+ object
    // WaitMultiple) also arrives here objectless with a deadline, and gating
    // that would leave its signals unseen until the deadline or backstop.
    gated = true;
  }
  {
    std::lock_guard<std::mutex> lock(lock_);
    // A signal between the caller's failed poll and this park bumped the epoch
    // but walked the blocked list before we joined it, so nothing would re-poll
    // us before the backstop. Compare under the walk's own lock and poke this
    // CPU on a mismatch; returning to re-poll instead livelocks when the epoch
    // churns faster than a park roundtrip.
    if (gated) {
      uint32_t epoch_now = 0;
      bool epoch_gated = false;
      if (wait_object) {
        epoch_now = wait_object->cooperative_signal_epoch();
        epoch_gated = true;
      } else if (self->cooperative_wait_set_count()) {
        epoch_now = self->cooperative_wait_set_epoch();
        epoch_gated = true;
      }
      // Likewise a kernel APC inserted after the caller last checked.
      if ((epoch_gated && epoch_now != wait_epoch) ||
          (interruptible && self->HasDeliverableKernelApc())) {
        cpus_[cpu_index].repoll_now.store(true, std::memory_order_relaxed);
      }
    }
    auto& links = self->scheduler_links();
    // Park self (running, in no list) on this CPU's blocked list.
    links.blocked = true;
    links.preempted = false;
    links.repoll_preempt = false;
    links.unyielded_quanta = 0;
    links.cpu = cpu_index;
    links.wait_gated = gated;
    links.wait_alertable = alertable;
    links.wait_interruptible = interruptible;
    links.wait_epoch = wait_epoch;
    links.wait_deadline_ms = deadline_ms;
    // A wait consumes the slice.
    links.quantum_deadline_tick = 0;
    Cpu& cpu = cpus_[cpu_index];
    xe_ready_list_append(&cpu.blocked, &links.link);
    int prio = ClampPriority(self->priority());
    if (prio > cpu.max_blocked_prio) {
      cpu.max_blocked_prio = prio;
    }
    // Timed need of this waiter: the poll cadence for ungated and alertable
    // waits, a gated deadline, nothing for a quiet gated wait.
    uint64_t due = gated ? deadline_ms : 0;
    if (!gated || alertable) {
      uint64_t cadence = xe_clock_ms() + kPollBackoffMs;
      if (!due || cadence < due) {
        due = cadence;
      }
    }
    if (due && due < cpu.next_timed_repoll_ms) {
      cpu.next_timed_repoll_ms = due;
    }
    // seq_cst pairs with the wake pre-filters' loads: epoch-read-then-store
    // here vs bump-then-load there, so at least one side always sees the other.
    cpu.has_blocked.store(true);
  }
  self->guest_object<X_KTHREAD>()->thread_state = KTHREAD_STATE_WAITING;
  YieldToScheduler();
  // Terminated while parked, TerminateThread re-readied us to exit here.
  if (interruptible) {
    ExitIfTerminated();
  }
}

void GuestScheduler::RereadyBlocked(int cpu_index) {
  uint32_t wake_mask = 0;
  {
    std::lock_guard<std::mutex> lock(lock_);
    Cpu& cpu = cpus_[cpu_index];
    uint64_t now_ms = xe_clock_ms();
    bool force_all = now_ms >= cpu.next_force_repoll_ms;
    if (force_all) {
      cpu.next_force_repoll_ms = now_ms + kRepollBackstopMs;
    }
    // Earliest timed need among the waiters kept parked, the backstop bounds
    // it. Waiters re-readied below re-park through BlockCurrentThread, which
    // lowers it again before this CPU can sleep.
    uint64_t next_due = cpu.next_force_repoll_ms;
    int kept_max_prio = -1;
    xe_ready_link* next;
    for (xe_ready_link* link = cpu.blocked.first; link; link = next) {
      next = link->next;
      XThread* const t = ThreadOf(link);
      auto& links = t->scheduler_links();
      // Skip a gated waiter whose wait cannot have resolved yet.
      if (links.wait_gated && !force_all) {
        // Three gate kinds: a single object's epoch, a multi-wait's summed
        // epoch, or (neither) a pure timed sleep that only the deadline below
        // can resolve.
        XObject* obj = t->cooperative_wait_object();
        bool may_have_resolved = false;
        if (obj) {
          may_have_resolved =
              obj->cooperative_signal_epoch() != links.wait_epoch;
        } else if (links.wait_gate_count) {
          may_have_resolved =
              t->cooperative_wait_set_epoch() != links.wait_epoch;
        }
        if (!may_have_resolved &&
            !(links.wait_deadline_ms && now_ms >= links.wait_deadline_ms) &&
            !(links.wait_alertable && t->HasPendingUserApc()) &&
            !(links.wait_interruptible && t->HasDeliverableKernelApc())) {
          int prio = ClampPriority(t->priority());
          if (prio > kept_max_prio) {
            kept_max_prio = prio;
          }
          if (links.wait_deadline_ms && links.wait_deadline_ms < next_due) {
            next_due = links.wait_deadline_ms;
          }
          if (links.wait_alertable && now_ms + kPollBackoffMs < next_due) {
            // APCs inserted without a WakeAll are only found by polling.
            next_due = now_ms + kPollBackoffMs;
          }
          continue;
        }
      }
      xe_ready_list_remove(&cpu.blocked, link);
      links.blocked = false;
      links.queued = true;
      // Its current guest CPU, not the one it blocked on, since
      // KeSetAffinityThread may have moved it while blocked.
      int target = CpuOf(t);
      links.cpu = target;
      LinkReadyLocked(cpus_[target], t, TakeHeadRequeue(links));
      if (target != cpu_index) {
        wake_mask |= uint32_t(1) << target;
      }
    }
    cpu.max_blocked_prio = kept_max_prio;
    cpu.next_timed_repoll_ms = next_due;
    cpu.has_blocked.store(cpu.blocked.first != nullptr,
                          std::memory_order_relaxed);
  }
  // Wake any other dispatch thread that received a ready fiber (this one runs).
  for (int i = 0; i < kMaxCpus; ++i) {
    if ((wake_mask & (uint32_t(1) << i)) && cpus_[i].parked.load()) {
      cpus_[i].ready_event.Set();
    }
  }
}

void GuestScheduler::RunLoop(int cpu_index) {
  XE_DRAW_SCOPE(XE_DRAW_GUEST);
  t_current_cpu = cpu_index;
  char name[24];
  std::snprintf(name, sizeof(name), "GuestScheduler CPU %d", cpu_index);
  Profiler::ThreadEnter(name);
  Cpu& cpu = cpus_[cpu_index];
  // Adopt this host thread's stack as this CPU's idle fiber.
  cpu.idle_fiber = xe::threading::Fiber::CreateFromThread();
  XELOGI("GuestScheduler: CPU {} dispatch loop started", cpu_index);

  while (!shutting_down_.load()) {
    if (!xe_pause_gate_wait_index(pause_gate_, static_cast<unsigned>(cpu_index))) break;
    // Re-poll blocked waiters on a timer even while other fibers run, or a
    // busy fiber that rarely waits would starve them. The timer runs at what
    // the parked waiters actually need, a wake skips it entirely.
    uint64_t now = xe_clock_ms();
    if (cpu.repoll_now.exchange(false, std::memory_order_relaxed) ||
        now >= cpu.next_timed_repoll_ms) {
      RereadyBlocked(cpu_index);
    }

    XThread* next = DequeueReady(cpu_index);
    if (next) {
      // Honor an affinity change that landed while it was queued or running
      // here. Safe now, an off-CPU thread's context is saved.
      int home = CpuOf(next);
      auto& links = next->scheduler_links();
      if (home != cpu_index &&
          !links.terminate_pending.load(std::memory_order_relaxed)) {
        {
          std::lock_guard<std::mutex> lock(lock_);
          links.running = false;
          links.queued = true;
          links.cpu = home;
          LinkReadyLocked(cpus_[home], next, TakeHeadRequeue(links));
        }
        if (cpus_[home].parked.load()) {
          cpus_[home].ready_event.Set();
        }
        XELOGD("GuestScheduler: migrated tid={:08X} to CPU {}",
               next->thread_id(), home);
        continue;
      }
      // A suspend landing while the thread ran or was queued takes effect here.
      if (next->suspend_count() > 0 && ParkSuspended(next, cpu_index)) {
        continue;
      }
      cpu.exited_thread = nullptr;
      SwitchTo(next);
      if (cpu.exited_thread) {
        // On the idle fiber with the exited fiber parked on its final yield, so
        // reclaiming never frees a stack still in use.
        XThread* dead = cpu.exited_thread;
        cpu.exited_thread = nullptr;
        dead->ReclaimExited();
      }
      continue;
    }

    // Nothing ready, so sleep until the next re-poll if waiters are blocked (a
    // MarkReady wakes us sooner), otherwise idle until something is runnable.
    // Park before re-checking the queues, so a wake that saw parked still
    // false is caught here instead of slept through.
    cpu.parked.store(true);
    bool have_blocked;
    bool have_work;
    {
      std::lock_guard<std::mutex> lock(lock_);
      have_blocked = cpu.blocked.first != nullptr;
      have_work = xe_ready_queue_summary(&cpu.ready) != 0 ||
                  cpu.repoll_now.load(std::memory_order_relaxed);
    }
    if (have_work) {
      cpu.parked.store(false);
      continue;
    }
    if (!have_blocked) {
      if (dispatched_any_.load()) {
        xe::threading::Wait(&cpu.ready_event, false);
        cpu.parked.store(false);
        continue;
      }
      // Nothing has ever run, so poll instead of sleeping forever and say so.
      xe::threading::Wait(&cpu.ready_event, false, 1000);
      cpu.parked.store(false);
      bool warned = false;
      if (!dispatched_any_.load() &&
          never_dispatched_warned_.compare_exchange_strong(warned, true)) {
        XELOGW(
            "GuestScheduler: no guest fiber dispatched after 1s, every guest "
            "thread is unqueued (created suspended and never resumed?)");
      }
      continue;
    }
    now = xe_clock_ms();
    uint64_t due = cpu.next_timed_repoll_ms;
    uint64_t sleep_ms = due > now ? due - now : 0;
    xe::threading::Wait(&cpu.ready_event, false, sleep_ms);
    cpu.parked.store(false);
  }
  XELOGI("GuestScheduler: CPU {} dispatch loop exited (shutting_down={})",
         cpu_index, shutting_down_.load());
}

void GuestScheduler::EnterBackgroundMode() {
  if (!started_.load() || !background_ticks_) {
    return;
  }
  uint32_t processors = kernel_state_->GetBackgroundProcessors();
  uint64_t now = xe_clock_cycles();
  std::lock_guard<std::mutex> lock(lock_);
  for (int i = 0; i < kMaxCpus; ++i) {
    if (!(processors & (uint32_t(1) << i))) {
      continue;
    }
    Cpu& cpu = cpus_[i];
    if (now < cpu.background_next_tick) {
      continue;
    }
    cpu.background_until_tick = now + background_ticks_;
    cpu.background_next_tick = now + background_period_ticks_;
    // Bump a runner the window locks out so the band change lands now rather
    // than at its next slice end. Not a slice it ran out, so no decay.
    XThread* running = cpu.current_thread;
    if (!running ||
        !(xe_ready_queue_summary(&cpu.ready) & kBackgroundReadyMask)) {
      continue;
    }
    uint32_t running_bit = uint32_t(1) << ClampPriority(running->priority());
    if (!(running_bit & kBackgroundReadyMask)) {
      running->scheduler_links().repoll_preempt = true;
      running->thread_state()->context()->preempt_requested = 1;
    }
  }
}

// Names what a fiber is parked on, for the no-progress dump.
static const char* WaitObjectKind(XObject* object) {
  if (!object) {
    return "none";
  }
  switch (object->type()) {
    case XObject::Type::Event:
      return "event";
    case XObject::Type::Semaphore:
      return "semaphore";
    case XObject::Type::Mutant:
      return "mutant";
    case XObject::Type::Thread:
      return "thread";
    case XObject::Type::Timer:
      return "timer";
    default:
      return "other";
  }
}

namespace {
const char* CooperativeWaitKindName(uint8_t kind) {
  switch (static_cast<XThread::CooperativeWaitKind>(kind)) {
    case XThread::CooperativeWaitKind::kSingle:
      return "single";
    case XThread::CooperativeWaitKind::kMultiAny:
      return "multi-any";
    case XThread::CooperativeWaitKind::kMultiAll:
      return "multi-all";
    case XThread::CooperativeWaitKind::kDelay:
      return "delay";
    case XThread::CooperativeWaitKind::kFence:
      return "fence";
    default:
      return "none";
  }
}

// "multi-any[4] handles=F8000030,F8000034,..." - the handles cross-reference
// against the signal ring dumped alongside.
const char* FormatWaitShape(const XThread::SchedulerLinks& links,
                            char (&out)[128]) {
  const uint32_t count = links.wait_handle_count;
  const uint32_t shown = std::min(count, uint32_t(8));
  int length = std::snprintf(out, sizeof(out), "%s",
                             CooperativeWaitKindName(links.wait_kind));
  if (count) {
    length += std::snprintf(out + length, sizeof(out) - length,
                            "[%u] handles=", unsigned(count));
  }
  for (uint32_t i = 0; i < shown; ++i) {
    length += std::snprintf(out + length, sizeof(out) - length, "%s%08X",
                            i ? "," : "", unsigned(links.wait_handles[i]));
  }
  if (count > shown) {
    std::snprintf(out + length, sizeof(out) - length, ",...");
  }
  return out;
}
}  // namespace

void GuestScheduler::ReportNoProgress() {
  XELOGW(
      "GuestScheduler: no guest frame presented in {} watchdog ticks while the "
      "dispatch threads keep switching. Every fiber below is waiting on "
      "something none of them is producing:",
      no_progress_ticks_);
  uint64_t now_ms = xe_clock_ms();
  std::lock_guard<std::mutex> lock(lock_);
  for (int i = 0; i < kMaxCpus; ++i) {
    Cpu& cpu = cpus_[i];
    if (XThread* running = cpu.current_thread) {
      auto* context = running->thread_state()->context();
      auto* kpcr = context->TranslateVirtualGPR<X_KPCR*>(context->r[13]);
      XELOGW(
          "  CPU {} running tid={:08X} '{}' prio={} last_safepoint={:08X} "
          "lr={:08X} irql={} preempt_requested={} ready_summary={:#x}",
          i, running->thread_id(), running->thread_name(),
          ClampPriority(running->priority()),
          uint32_t(context->last_safepoint_pc), uint32_t(context->lr),
          uint32_t(kpcr->current_irql), uint32_t(context->preempt_requested),
          xe_ready_queue_summary(&cpu.ready));
    } else {
      XELOGW("  CPU {} idle, ready_summary={:#x}", i,
             xe_ready_queue_summary(&cpu.ready));
    }
    // Parked fibers are the interesting half: the cycle is whatever they are
    // all waiting for.
    int listed = 0;
    for (xe_ready_link* link = cpu.blocked.first; link && listed < 8;
         link = link->next, ++listed) {
      XThread* const t = ThreadOf(link);
      auto& links = t->scheduler_links();
      XObject* obj = t->cooperative_wait_object();
      auto* context = t->thread_state()->context();
      char shape[128];
      int64_t due_in = links.wait_deadline_ms
                           ? int64_t(links.wait_deadline_ms) - int64_t(now_ms)
                           : -1;
      XELOGW(
          "    blocked tid={:08X} '{}' last_safepoint={:08X} lr={:08X} on {} "
          "obj={} wait={} gated={} alertable={} epoch={} deadline_in_ms={}",
          t->thread_id(), t->thread_name(),
          uint32_t(context->last_safepoint_pc), uint32_t(context->lr),
          WaitObjectKind(obj), static_cast<const void*>(obj),
          FormatWaitShape(links, shape), links.wait_gated ? 1 : 0,
          links.wait_alertable ? 1 : 0, links.wait_epoch, due_in);
    }
    // Ready-but-not-running fibers matter too: a queue that never drains
    // means the CPU is rotating between the same few spinners.
    for (int prio = 31; prio >= 0; --prio) {
      for (xe_ready_link* link = cpu.ready.levels[prio].first; link;
           link = link->next) {
        XThread* const t = ThreadOf(link);
        auto* context = t->thread_state()->context();
        XELOGW(
            "    ready   tid={:08X} '{}' last_safepoint={:08X} lr={:08X} "
            "prio={}",
            t->thread_id(), t->thread_name(),
            uint32_t(context->last_safepoint_pc), uint32_t(context->lr), prio);
      }
    }
  }

}

void GuestScheduler::WatchdogLoop() {
  Profiler::ThreadEnter("GuestScheduler Watchdog");
  // Microseconds, not milliseconds: an integer division to ms floors every
  // sub-millisecond quantum to the same 1 ms tick, so the setting would stop
  // meaning anything below 1000. The host still adds wakeup slack, so a short
  // quantum is a target rather than a guarantee.
  uint64_t period_us = kQuantumUs;
  if (period_us < kMinWatchdogPeriodUs) {
    period_us = kMinWatchdogPeriodUs;
  }
  while (!shutting_down_.load()) {
    if (period_us >= 1000) {
      // Event wait so Shutdown's Set is observed immediately.
      xe::threading::Wait(&watchdog_event_, false, period_us / 1000);
    } else {
      // Wait only takes milliseconds, so a sub-millisecond period sleeps
      // instead. Shutdown latency is then bounded by the period itself.
      xe::threading::NanoSleep(int64_t(period_us) * 1000);
    }
    if (shutting_down_.load()) {
      break;
    }
    // No-progress detection, outside lock_ (ReportNoProgress takes it).
    // Only meaningful once something has been dispatched, so a title still
    // loading is not reported.
    uint32_t frame = xe::logging::GetFrameNumber();
    if (frame != last_frame_number_ || !dispatched_any_.load() ||
        paused()) {
      last_frame_number_ = frame;
      no_progress_ticks_ = 0;
      no_progress_reported_ = false;
    } else if (++no_progress_ticks_ >= kNoProgressReportTicks &&
               !no_progress_reported_) {
      no_progress_reported_ = true;
      ReportNoProgress();
    }

    uint64_t now = xe_clock_cycles();
    std::lock_guard<std::mutex> lock(lock_);
    for (int i = 0; i < kMaxCpus; ++i) {
      XThread* running = cpus_[i].current_thread;
      if (running && now >= cpus_[i].quantum_deadline_tick) {
        running->thread_state()->context()->preempt_requested = 1;
      }
      // Stall detector: a dispatch count that has not moved for a whole
      // window separates the wedge modes - flag still set means the fiber
      // never reaches a safepoint or declines each one (see irql_defers and
      // lock_defers), flag cleared means it yields but makes no progress.
      uint64_t seq = cpus_[i].switch_seq.load(std::memory_order_relaxed);
      if (!running || seq != stall_last_seq_[i]) {
        stall_last_seq_[i] = seq;
        stall_ticks_[i] = 0;
        stall_reported_[i] = false;
        continue;
      }
      if (++stall_ticks_[i] < kStallReportTicks || stall_reported_[i]) {
        continue;
      }
      stall_reported_[i] = true;
      auto* context = running->thread_state()->context();
      auto* kpcr = context->TranslateVirtualGPR<X_KPCR*>(context->r[13]);
      XELOGW(
          "GuestScheduler: CPU {} has not switched fibers in {} watchdog "
          "ticks. Running tid={:08X} '{}' prio={} last_safepoint={:08X} "
          "lr={:08X} irql={} preempt_requested={} irql_defers={} "
          "lock_defers={} ready_summary={:#x}",
          i, stall_ticks_[i], running->thread_id(), running->thread_name(),
          ClampPriority(running->priority()),
          uint32_t(context->last_safepoint_pc), uint32_t(context->lr),
          uint32_t(kpcr->current_irql), uint32_t(context->preempt_requested),
          running->scheduler_links().preempt_defers_irql,
          running->scheduler_links().preempt_defers_lock,
          xe_ready_queue_summary(&cpus_[i].ready));
    }
  }
}

}  // namespace kernel
}  // namespace xe
