/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_GUEST_SCHEDULER_H_
#define XENIA_KERNEL_GUEST_SCHEDULER_H_

#include "libretro/core_pause_gate.h"
#include "libretro/core_io_mailbox.h"
#include "libretro/core_address_table.h"
#include "libretro/core_call_lane.h"
#include "libretro/core_call_ring.h"
#include "libretro/core_lent_pointer.h"
#include "libretro/core_ready_list.h"
#include "libretro/core_thread_mail.h"
#include "libretro/core_pointer_pool.h"
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>  // call_once
#include <new>
#include <type_traits>
#include <utility>

#include "xenia/base/threading.h"
#include "xenia/kernel/blocking_io_call.h"

namespace xe {
namespace kernel {

class KernelState;
class XObject;
class XThread;

// Cooperative, in-kernel scheduler for guest threads.
//
// Each of the 360's 6 logical CPUs has its own dispatch host thread. Each
// guest thread runs as a host fiber pinned by its guest current_cpu to one
// dispatch thread. Fibers on different dispatch threads run truly in
// parallel, while fibers sharing one are cooperatively scheduled, switching
// at yield points (waits, delays,
// NtYieldExecution, exit) and at JIT safepoints, which test a per-context
// preempt flag raised by the watchdog on slice expiry, by a priority
// preemption or by a wake.
//
// There is no lock. A CPU's queues, and the threads in them, are its dispatch
// thread's alone, and everybody else leaves word in the CPU's mailbox
// (libretro/core_thread_mail.h), which the dispatch thread looks into whenever
// it picks a fiber.
class GuestScheduler {
 public:
  explicit GuestScheduler(KernelState* kernel_state);
  ~GuestScheduler();

  // The libretro core's pause: no guest fiber is dispatched while paused (one
  // running keeps going until it yields).
  void SetPaused(bool paused);
  bool WaitUntilPaused(int64_t timeout_us);
  bool paused() const { return xe_pause_gate_is_paused(pause_gate_) != 0; }

  // Starts the per-CPU dispatch threads the first time it is called (no-op
  // after).
  void EnsureStarted();
  void Shutdown();

  // Adds |thread| to its CPU's ready queue by guest affinity and wakes that
  // CPU. Idempotent and safe to call from any host thread. A thread already
  // running, queued, blocked or suspended is left alone.
  void MarkReady(XThread* thread);

  // Returns |thread| to its CPU's ready queue once its guest suspend count has
  // dropped to zero. No-op for a thread suspended while running or queued,
  // which is not parked yet and just gets dispatched again.
  void ResumeThread(XThread* thread);

  // Re-links a ready thread into its correct priority level after a priority
  // change. No-op if not queued.
  void RequeueForPriority(XThread* thread);

  // Moves a ready thread to the CPU its guest affinity now names, which the
  // dispatch loop only does once the old CPU dequeues it.
  void MigrateForAffinity(XThread* thread);

  // Yields from a spin loop. On a fiber this hands the dispatch thread to the
  // next ready fiber, since a co-resident holder can only run if we yield.
  // Off the fiber path it yields (or briefly sleeps) the host thread.
  static void SpinYield(uint32_t host_sleep_ms = 0);

  // Has the CPUs with a parked waiter of |object| re-poll now, flagging the
  // running fiber to yield at the next safepoint if a waiter outranks it. Call
  // after signaling a host primitive a cooperative wait polls. Untracked waits
  // (9+ object sets) poll on the backoff cadence, which remains the backstop
  // throughout.
  void WakeForSignal(XObject* object);

  // Likewise for the CPU of |thread|, after an APC was queued to it.
  void WakeForApc(XThread* thread);

  // Whether an offloaded call may overlap the others. Set from the device, see
  // vfs::Device::supports_concurrent_io.
  enum class BlockingCallClass {
    kSerial,
    kConcurrent,
  };

  struct CallLane;

  // Runs |fn|, a blocking host call such as a disc read, on an I/O worker
  // without waiting. kSerial calls share one worker, kConcurrent calls go to a
  // pool so one slow call cannot hold up the rest. Runs inline once shutdown
  // has begun.
  template <typename Fn>
  void PostHostCall(Fn&& fn, BlockingCallClass call_class,
                    CallLane* lane = nullptr) {
    using Posted = PostedClosure<std::decay_t<Fn>>;
    static_assert(sizeof(Posted) <= kPostedBytes &&
                  alignof(Posted) <= alignof(std::max_align_t));
    auto* posted =
        new (TakePostedMemory()) Posted{{}, this, std::forward<Fn>(fn)};
    posted->call.invoke = &Posted::Invoke;
    posted->call.drop = &Posted::Drop;
    posted->call.context = posted;
    PostHostCallRecord(&posted->call, call_class, lane);
  }

  // A posted call's record: its place in the worker's queue and what to run.
  // PostHostCall keeps one with its closure in memory that the next call takes
  // over. A caller that waits
  // for its call can keep one in its own frame and post that, which
  // allocates nothing: the record is the caller's again as soon as |invoke|
  // is entered, and |invoke| must not return before the caller may let go of
  // it. Nothing reads the record after calling |invoke|.
  struct HostCall {
    xe_io_message message;
    void (*invoke)(void* context);
    void* context;
    // Instead of |invoke| when no worker is left for it, or null.
    void (*drop)(void* context) = nullptr;
  };
  // The calls for one object, a file, which run one at a time and in the order
  // they came. No worker waits for another's: the one that brings a call to an
  // empty lane runs those that come meanwhile. |owner| is held for as long.
  struct CallLane {
    explicit CallLane(XObject* owner) : owner(owner) {
      xe_call_lane_init(&calls);
    }
    xe_call_lane calls;
    XObject* const owner;
    // Of who runs it.
    GuestScheduler* scheduler = nullptr;
    BlockingCallClass call_class = BlockingCallClass::kSerial;
    HostCall runner;
  };

  void PostHostCallRecord(HostCall* call, BlockingCallClass call_class,
                          CallLane* lane = nullptr);

  // Runs |call| in the caller's own thread, which may block, when its turn in
  // |lane| comes. From a call in the lane it is part of that one.
  void RunHostCall(BlockingIoCall call, BlockingCallClass call_class,
                   CallLane* lane);

  // True when the calling thread is a scheduler-managed fiber, so a blocking
  // host call would stall other fibers and should be offloaded instead.
  static bool CurrentThreadOffloadsBlockingCalls();

  // True inside a call posted by PostHostCall, so on a shared I/O worker
  // rather than a guest thread.
  static bool CurrentThreadIsBlockingCallWorker();

  // Dispatch thread index a guest CPU maps to, for co-residency checks.
  int DispatchCpuOf(uint8_t guest_cpu) const;

  bool shutting_down() const { return shutting_down_.load(); }

  // Waits on a host Fence. On a fiber it polls and parks instead of blocking
  // the dispatch thread, so an unbounded wait such as a UI dialog does not
  // freeze the guest threads sharing it. The Fence must have one waiter.
  static void WaitOnFence(xe::threading::Fence& fence);

  // Opens a background-scheduling window on the background processors, as the
  // console does from its vblank DPC. Those CPUs prefer the low priority band
  // for its duration. Safe to call off a dispatch thread.
  void EnterBackgroundMode();

  // Yields the running guest fiber back to its CPU's idle fiber. Returns (on
  // the calling fiber) once the dispatcher switches back into it.
  void YieldToScheduler();

  // Cooperative yield: re-queue the current thread on its current CPU, then let
  // that CPU pick the next ready thread. |quantum_end| decays priority, for a
  // safepoint expiry or NtYieldExecution. |to_lower| lets the next dispatch
  // prefer another ready thread even if lower priority, matching real
  // NtYieldExecution, and preemption passes false to keep strict priority.
  // Returns true if another fiber ran on this CPU during the yield, so
  // NtYieldExecution can report NO_YIELD_PERFORMED like NT.
  bool YieldCurrentThread(bool quantum_end, bool to_lower = true);

  // YieldCurrentThread, returning false without a switch if nothing could run.
  bool YieldExecution(bool quantum_end);

  // Parks the running guest fiber on its CPU's blocked list and yields. Returns
  // once the dispatcher re-readies it so the wait can re-poll. A single-object
  // wait on an epoch-bumping type is re-readied only when the epoch moves past
  // |wait_epoch|, |deadline_ms| (absolute host uptime, 0 = none) arrives, a
  // user APC lands on an alertable waiter or a kernel APC on an interruptible
  // one. Anything else re-polls every pass. |interruptible| false keeps a
  // terminate from ending the fiber at a park whose waker holds a pointer into
  // this stack.
  void BlockCurrentThread(uint64_t deadline_ms = 0, uint32_t wait_epoch = 0,
                          bool alertable = false, bool interruptible = true);

  // Marks the running guest fiber finished so its CPU can reclaim it, dropping
  // the final handle once control is back on the idle fiber. Call before the
  // final YieldToScheduler().
  void NotifyThreadExited(XThread* thread);

  // Detaches the calling fiber, which crashed, so that it is never dispatched
  // again. It has to yield after this.
  void ForgetCurrentThread();

  // Handles a fiber-backed thread terminated from another host thread. Returns
  // true if the caller may reclaim it now, nothing will ever stand on its
  // stack again. Otherwise its dispatcher runs it to a safepoint or wait
  // resume point where it exits and is reclaimed.
  bool TerminateThread(XThread* thread);

  // Ends the calling fiber now if an external Terminate marked it, handing it
  // to the dispatcher for reclaim. Returns otherwise.
  void ExitIfTerminated();

  KernelState* kernel_state() const { return kernel_state_; }

 private:
  // Xbox 360 logical CPU count, also the maximum number of dispatch threads.
  static constexpr int kMaxCpus = 6;
  // Re-poll cadence for waiters that resolve only by polling: ungated waits
  // and the APC check of alertable waiters. Quiet gated waiters do not tick
  // at this rate, they wake on signals, deadlines and the backstop.
  static constexpr uint64_t kPollBackoffMs = 1;
  // At least this often every blocked fiber re-polls regardless of the epoch
  // gate, so a missed epoch bump costs a latency blip, not a hang.
  static constexpr uint64_t kRepollBackstopMs = 64;
  // Floor on the watchdog's wake period. Below this the wakeups cost more than
  // the preemption accuracy is worth on a mobile SoC.
  static constexpr uint64_t kMinWatchdogPeriodUs = 250;

  // What a CPU is asked to do with a thread that it has, as bits.
  enum Wanted : int {
    kWantedArrived = 1,     // from another CPU, to be run on this one
    kWantedReady = 2,       // run it, if nothing keeps it from that
    kWantedResumed = 4,     // its suspend count is 0
    kWantedPriority = 8,    // it has another
    kWantedAffinity = 16,   // it has another CPU
    kWantedTerminate = 32,  // run it for it to end
  };

  // Per-CPU dispatch state, each driven by its own host thread. Ready and
  // blocked fibers are intrusive FIFOs linked through
  // XThread::scheduler_links().link (a thread is in at most one list). What is
  // not atomic is that host thread's alone.
  struct Cpu {
    Cpu() { xe_lent_pointer_init(&current_thread); }
    // Ready fibers by priority level. Any thread may look at the summary.
    xe_ready_queue ready = {};
    // The fiber running on this CPU, which others look at to have it yield.
    xe_lent_pointer current_thread;
    // Set by a voluntary yield, so the next DequeueReady prefers any other
    // ready thread over the yielder, even a lower-priority one.
    XThread* yield_to_other = nullptr;
    xe_ready_list blocked = {};
    xe_ready_list suspended = {};
    // Ended, and maybe still looked at by somebody who wanted them to yield.
    xe_ready_list exited = {};
    std::unique_ptr<xe::threading::Thread> host_thread;
    std::unique_ptr<xe::threading::Fiber> idle_fiber;
    xe::threading::Event ready_event{false, false};
    // Raw-tick end of the running fiber's slice, stamped by SwitchTo and
    // compared by the watchdog.
    std::atomic<uint64_t> quantum_deadline_tick{0};
    // Makes RunLoop re-poll blocked waiters now instead of on the backoff
    // timer. Set by wakers, consumed by RunLoop.
    std::atomic<bool> repoll_now{false};
    // True while RunLoop sleeps in a ready_event wait. Wakers skip the
    // SetEvent syscall otherwise, a busy dispatch thread looks again anyway.
    // RunLoop looks once more after setting this, so a wake that only saw it
    // false is never slept through.
    std::atomic<bool> parked{false};
    // Has RunLoop log what its fibers wait for.
    std::atomic<bool> report_wanted{false};
    // Counts fiber dispatches on this CPU, so a yielder can tell whether
    // anything else ran before it resumed.
    std::atomic<uint64_t> switch_seq{0};
    // Raw-tick end of an open background-scheduling window. Until then
    // DequeueReady prefers the low priority band.
    std::atomic<uint64_t> background_until_tick{0};
    // Earliest raw tick a new window may open, so the duty cycle stays put
    // however often the vblank hook fires.
    std::atomic<uint64_t> background_next_tick{0};
    // Absolute host ms of the next forced full re-poll.
    uint64_t next_force_repoll_ms = 0;
    // Absolute host ms of the next timed re-poll: the earliest gated
    // deadline, the poll cadence while ungated or alertable waiters are
    // parked, or the backstop. 0 = due now.
    uint64_t next_timed_repoll_ms = 0;
  };

  // The dispatch thread a thread is pinned to by its guest current_cpu.
  int CpuOf(XThread* thread) const;

  // Leaves word with the CPU that has |thread|, or does it here on that CPU.
  void Ask(XThread* thread, int wanted);
  // Gives |thread|, in no list, to another CPU, where it gets ready.
  void MoveTo(XThread* thread, int cpu_index);
  // Does what the calling dispatch thread's CPU was asked.
  void OpenMail(int cpu_index);
  void DoWanted(int cpu_index, XThread* thread, int wanted);
  // Wakes a dispatch thread that sleeps. After what it is woken for.
  void WakeCpu(int cpu_index);
  // Calls |fn| with the thread whose fiber runs on a CPU, if there is one. It
  // is not freed meanwhile.
  template <typename Fn>
  void WithCurrent(int cpu_index, Fn&& fn);
  // Has that fiber yield at its next safepoint if this outranks it.
  void PreemptForPriority(int cpu_index, int priority);

  // All of these are for the CPU's own dispatch thread.
  // Queues |thread|, in no list, on the CPU it is pinned to.
  void MakeReady(int cpu_index, XThread* thread);
  XThread* DequeueReady(int cpu_index);
  void SwitchTo(XThread* next);
  void RereadyBlocked(int cpu_index);
  void ReclaimExited(int cpu_index);
  void LeaveBlocked(int cpu_index, XThread* thread);
  // Parks a thread whose suspend count is nonzero until Resume drops it.
  // Returns false if the count already reached zero, meaning run it instead.
  bool ParkSuspended(XThread* thread, int cpu_index);
  void ReportCpu(int cpu_index);
  void RunLoop(int cpu_index);
  // Raises preempt_requested on any CPU whose running fiber outlived its
  // slice, since a dispatch thread cannot tick while it runs a fiber.
  void WatchdogLoop();
  // False once shutdown has begun.
  bool EnqueueBlockingCall(HostCall* call, BlockingCallClass call_class);
  // Lazily starts the serial I/O worker on the first kSerial offload.
  void EnsureIoWorker();
  void IoWorkerLoop();
  // Queues a kConcurrent call, growing the pool when every worker is busy.
  bool EnqueuePoolCall(HostCall* call);
  // Wakes one worker, or starts one with all of them at work.
  void WakePoolWorker();
  void IoPoolWorkerLoop(int index);
  // Lets go of a call that no worker is left to run.
  static void DropCall(HostCall* call);
  void DropPoolCalls();
  // Runs one queued call. The record is not touched once the call is entered.
  void RunBlockingCall(HostCall* call);
  // True if the caller has to run it, which holds its owner from then on.
  bool AddToLane(CallLane* lane, HostCall* call, BlockingCallClass call_class);
  void PostLane(CallLane* lane);
  static void RunLane(void* context);
  static void DropLane(void* context);
  // Runs the next in it. False if that was the last.
  bool RunNextInLane(CallLane* lane);
  // Links a thread into a CPU's ready list at its priority level, and flags the
  // CPU's running fiber if outranked.
  void LinkReady(Cpu& cpu, XThread* thread, bool at_head);
  // Out-of-line so the yield fast path stays a single relaxed bool load.
  void ReportGlobalLockHazard();

  KernelState* kernel_state_;

  // Preemption timeslice in raw host ticks, calibrated once in EnsureStarted.
  uint64_t quantum_ticks_ = 0;
  // Length of a background-scheduling window, in raw host ticks.
  uint64_t background_ticks_ = 0;
  // Minimum spacing between windows, in raw host ticks.
  uint64_t background_period_ticks_ = 0;
  std::unique_ptr<xe::threading::Thread> watchdog_thread_;
  xe::threading::Event watchdog_event_{false, false};
  // No-progress detection. The stall detector above only catches a CPU that
  // stops switching fibers; the other wedge mode has every CPU rotating
  // healthily while the guest presents no frames, because the fibers are all
  // waiting on something none of them will produce. Triggered off the present
  // counter, it dumps what every CPU is running or waiting on.
  static constexpr uint32_t kNoProgressReportTicks = 2000;  // ~2 s
  uint32_t last_frame_number_ = 0;
  uint32_t no_progress_ticks_ = 0;
  bool no_progress_reported_ = false;
  void ReportNoProgress();

  // Watchdog-only stall detection state.
  static constexpr uint32_t kStallReportTicks = 2000;  // ~2 s at a 1 ms period
  uint64_t stall_last_seq_[kMaxCpus] = {};
  uint32_t stall_ticks_[kMaxCpus] = {};
  bool stall_reported_[kMaxCpus] = {};

  Cpu cpus_[kMaxCpus];
  xe_mailbox mailboxes_[kMaxCpus];

  // A fiber yielding while it holds the recursive global lock lets a
  // co-resident fiber re-enter it, silently breaking mutual exclusion. Each
  // distinct guest caller is logged once, then the check goes cold.
  retro_atomic_int_t global_lock_hazard_saturated_{0};
  retro_atomic_64_t global_lock_hazard_callers_[32];

  std::atomic<bool> started_{false};
  std::atomic<bool> shutting_down_{false};
  xe_pause_gate* pause_gate_ = nullptr;
  // Set once Shutdown has joined the dispatch threads and reclaimed every
  // leftover fiber. TerminateThread then frees threads directly.
  std::atomic<bool> stopped_{false};
  // Until something has been dispatched, idle CPUs poll slowly instead of
  // sleeping so a title that never starts can be reported.
  std::atomic<bool> dispatched_any_{false};
  std::atomic<bool> never_dispatched_warned_{false};

  // A record with the closure it owns, which it gives back when it is run.
  template <typename Fn>
  struct PostedClosure {
    HostCall call;
    GuestScheduler* scheduler;
    Fn fn;

    static void Drop(void* context) {
      auto* posted = static_cast<PostedClosure*>(context);
      GuestScheduler* const scheduler = posted->scheduler;
      posted->~PostedClosure();
      scheduler->ReturnPostedMemory(posted);
    }
    static void Invoke(void* context) {
      // However the closure ends.
      const std::unique_ptr<void, void (*)(void*)> owned(context, &Drop);
      static_cast<PostedClosure*>(context)->fn();
    }
  };
  static constexpr size_t kPostedBytes = 192;
  void* TakePostedMemory();
  void ReturnPostedMemory(void* memory);
  xe_pointer_pool posted_memory_;
  // Calibrated in EnsureStarted, used to render ready-list wait times.
  double ticks_per_us_ = 0.0;

  std::once_flag io_once_;
  std::atomic<bool> io_started_{false};
  xe_io_mailbox* io_mailbox_ = nullptr;
  std::unique_ptr<xe::threading::Thread> io_thread_;
  xe::threading::Event io_event_{false, false};

  // Pool for the calls a device lets overlap, grown on demand. The workers
  // sit blocked in a host read, so the bound is not a host core count.
  static constexpr int kMaxIoPoolThreads = 4;
  struct IoPoolWorker {
    std::once_flag once;
    xe::threading::Event event{false, false};
    std::unique_ptr<xe::threading::Thread> thread;
  };
  IoPoolWorker io_pool_[kMaxIoPoolThreads];
  std::atomic<int> io_pool_count_{0};
  xe_call_ring io_pool_calls_;
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_GUEST_SCHEDULER_H_
