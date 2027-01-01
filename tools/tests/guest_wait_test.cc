/* What ends a guest thread's wait: every signal an event gives, a header the
 * title writes itself, memory that held another object, and a request that is
 * done. The guest threads share one CPU, so each runs until it waits. */
#include "guest_export_harness.h"
#include "libretro/core_clock.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_threading.h"
#include "xenia/kernel/xevent.h"
#include "xenia/kernel/xfile.h"
#include "xenia/kernel/xiocompletion.h"
#include "xenia/kernel/xmutant.h"
#include "xenia/kernel/xnotifylistener.h"
#include "xenia/kernel/xobject.h"
#include "xenia/kernel/xsemaphore.h"
#include "xenia/kernel/xtimer.h"
#include <atomic>
#include <thread>
#include <vector>
using namespace xe::kernel;

static constexpr uint32_t kTimeout = 0x102, kPending = 0x103;
static unsigned group;  // all of them, or the one a caller picks

// A guest thread on CPU 0 which has started, and its handle.
struct Guest {
  explicit Guest(std::function<void()> work) {
    auto* made = new XHostThread(kernel_state(), 64 * 1024, 1u << 24,
        [work = std::move(work)]() { work(); return 0; },
        kernel_state()->GetSystemProcess(), true);
    thread = object_ref<XHostThread>(made);
    CHECK(!thread->Create());
  }
  static KernelState* kernel_state() { return emulator->kernel_state(); }
  object_ref<XHostThread> thread;
};
static int64_t Ms(int64_t ms) { return -ms * 10000; }
// Waits up to @ms, with the timeout at @at.
static uint32_t WaitObject(uint32_t object, uint32_t at, int64_t ms) {
  Put64(at, uint64_t(Ms(ms)));
  return Call("KeWaitForSingleObject", {object, 3, 0, 0, at});
}
static uint32_t WaitHandle(uint32_t handle, uint32_t at, int64_t ms) {
  Put64(at, uint64_t(Ms(ms)));
  return Call("NtWaitForSingleObjectEx", {handle, 0, 0, at});
}
static void Sleep(uint32_t at, int64_t ms) {
  Put64(at, uint64_t(Ms(ms)));
  Call("KeDelayExecutionThread", {0, 0, at});
}
static void Finish(Guest& guest) { CHECK(!WaitHandle(guest.thread->handle(), scratch + 0x3F0, 20000)); }

// @sets signals from one thread, with none of @count waiters run in between.
static unsigned Woken(uint32_t manual, unsigned count, const std::function<void(uint32_t)>& signal, bool any = false) {
  const uint32_t event = scratch + 0x200, other = scratch + 0x240;
  std::atomic<unsigned> woken{0}, waiting{0};
  std::vector<std::unique_ptr<Guest>> guests;
  Call("KeInitializeEvent", {event, manual ? 0u : 1u, 0});
  Call("KeInitializeEvent", {other, 1, 0});
  for (unsigned i = 0; i < count; ++i)
    guests.push_back(std::make_unique<Guest>([&, i]() {
      const uint32_t at = scratch + 0x400 + i * 0x20;
      uint32_t result;
      ++waiting;
      if (any) {
        Put64(at, uint64_t(Ms(400))); Put32(at + 8, other); Put32(at + 12, event);
        result = Call("KeWaitForMultipleObjects", {2, at + 8, 1, 3, 0, 0, at, 0});
        woken += result == 1;
      } else {
        woken += WaitObject(event, at, 400) == 0;
      }
    }));
  Guest setter([&]() {
    while (waiting != count) Sleep(scratch + 0x3E0, 5);
    Sleep(scratch + 0x3E0, 30);
    signal(event);
  });
  Finish(setter);
  for (auto& guest : guests) Finish(*guest);
  return woken;
}

static void Signals() {
  auto set = [](uint32_t event) { CHECK(!Call("KeSetEvent", {event, 0, 0})); };
  // One waiter for each set, whether or not the first has run by the second.
  CHECK(Woken(0, 2, [&](uint32_t e) { set(e); set(e); }) == 2);
  CHECK(Woken(0, 3, [&](uint32_t e) { set(e); Call("KePulseEvent", {e, 0, 0}); }) == 2);
  CHECK(Woken(0, 2, [&](uint32_t e) { set(e); set(e); }, true) == 2);
  // A set the waiters used up leaves the event as it was; one more is kept.
  CHECK(Woken(0, 1, [&](uint32_t e) { set(e); CHECK(!Get32(e + 4)); set(e); CHECK(Get32(e + 4) == 1);
                                     CHECK(Call("KeResetEvent", {e}) == 1); }) == 1);
  // Everyone who waited, though it is reset before they run.
  CHECK(Woken(1, 3, [&](uint32_t e) { set(e); CHECK(Call("KeResetEvent", {e}) == 1); }) == 3);
  CHECK(Woken(1, 3, [&](uint32_t e) { Call("KePulseEvent", {e, 0, 0}); CHECK(!Get32(e + 4)); }) == 3);
  CHECK(Woken(1, 2, [&](uint32_t e) { set(e); Call("KeResetEvent", {e}); }, true) == 2);
}

static void States() {
  const uint32_t event = scratch + 0x200, out = scratch + 0x300, at = scratch + 0x310;
  // What the state was, from both kinds of call.
  Call("KeInitializeEvent", {event, 0, 0});
  CHECK(!Call("KeSetEvent", {event, 0, 0}) && Call("KeSetEvent", {event, 0, 0}) == 1);
  CHECK(Call("KeResetEvent", {event}) == 1 && !Call("KeResetEvent", {event}));
  CHECK(!Call("NtCreateEvent", {out, 0, 0, 0}));
  const uint32_t handle = Get32(out);
  CHECK(!Call("NtSetEvent", {handle, out}) && !Get32(out));
  CHECK(!Call("NtSetEvent", {handle, out}) && Get32(out) == 1);
  // KeResetEvent as the XDK inlines it, on an event waited for by handle.
  auto object = Guest::kernel_state()->object_table()->LookupObject<XEvent>(handle);
  Put32(object->guest_object() + 4, 0);
  CHECK(WaitHandle(handle, at, 0) == kTimeout);
  Put32(object->guest_object() + 4, 1);
  CHECK(!WaitHandle(handle, at, 0));
  CHECK(!Call("NtQueryEvent", {handle, out}) && Get32(out + 4) == 1);
  Put32(object->guest_object() + 4, 0);
  CHECK(!Call("NtQueryEvent", {handle, out}) && !Get32(out + 4));
  Call("NtClose", {handle});
}

static void Reused() {
  const uint32_t object = scratch + 0x200, at = scratch + 0x310;
  // A semaphore where an event was, and the other way round.
  for (unsigned round = 0; round < 3; ++round) {
    Call("KeInitializeEvent", {object, 1, 0});
    CHECK(!Call("KeSetEvent", {object, 0, 0}));
    Call("KeInitializeSemaphore", {object, 1, 4 + round});
    CHECK(!WaitObject(object, at, 0) && WaitObject(object, at, 0) == kTimeout);
    CHECK(!Call("KeReleaseSemaphore", {object, 0, 3 + round, 0}));
    CHECK(Call("KeReleaseSemaphore", {object, 0, 1, 0}) == 3 + round);
    for (unsigned i = 0; i < 4 + round; ++i) CHECK(!WaitObject(object, at, 0));
    CHECK(WaitObject(object, at, 0) == kTimeout);
  }
}

static uint32_t Open(uint32_t at, const char* path, uint32_t options) {
  const uint32_t length = uint32_t(std::strlen(path));
  std::memcpy(At(at + 0x40), path, length + 1);
  Put32(at, 0); Put32(at + 4, at + 0x10); Put32(at + 8, 64);
  Put32(at + 0x10, length << 16 | (length + 1)); Put32(at + 0x14, at + 0x40);
  CHECK(!Call("NtCreateFile", {at + 0x20, 0xC0100080, at, at + 0x28, 0, 0x80, 0, 3, options}));
  return Get32(at + 0x20);
}

// Keeps the I/O workers busy, so what is asked of them next stays pending.
static void Occupy(int ms) {
  using Class = GuestScheduler::BlockingCallClass;
  auto nap = [ms]() { xe::threading::SleepMs(ms); };
  Guest::kernel_state()->guest_scheduler()->PostHostCall(nap, Class::kSerial);
  for (unsigned i = 0; i < 4; ++i) Guest::kernel_state()->guest_scheduler()->PostHostCall(nap, Class::kConcurrent);
}

static void Exits() {
  const uint32_t at = scratch + 0x500, block = scratch + 0x600, buffer = scratch + 0x1000;
  const uint32_t file = Open(at, "box:\\data", 0x40);
  // A save library's thread: it asks and is gone, and who waited for it takes
  // the request for done.
  for (unsigned round = 0; round < 3; ++round) {
    std::memset(At(buffer), 0xCC, 16);
    Occupy(250);
    Guest saver([&]() {
      Put64(at + 0x80, 0);
      CHECK(Call("NtReadFile", {file, 0, 0, 0, block, buffer, 1, at + 0x80}) == kPending);
      CHECK(Get32(block) == kPending);
    });
    Finish(saver);
    CHECK(!Get32(block) && Get32(block + 4) == 1 && *At(buffer) == 'x');
  }
  Call("NtClose", {file});
}

static void Requests() {
  const uint32_t at = scratch + 0x500, block = scratch + 0x600, buffer = scratch + 0x1000;
  const uint32_t file = Open(at, "box:\\data", 0x40);
  CHECK(!Call("NtCreateEvent", {at + 0x90, 0, 1, 0}));
  const uint32_t event = Get32(at + 0x90);
  auto status = [&]() { return reinterpret_cast<std::atomic<uint32_t>*>(At(block))->load(); };
  // A title that looks at the status block, then asks again with the same event
  // and this time waits: only the request it asked for ends that wait.
  for (unsigned round = 0; round < 4000; ++round) {
    Put64(at + 0x80, 0);
    CHECK(Call("NtReadFile", {file, round & 1 ? 0 : event, 0, 0, block, buffer, 1, at + 0x80}) == kPending);
    while (status()) std::this_thread::yield();
    CHECK(Call("NtReadFile", {file, round & 1 ? 0 : event, 0, 0, block, buffer, 1, at + 0x80}) == kPending);
    CHECK(!WaitHandle(round & 1 ? file : event, at + 0x98, 20000));
    CHECK(!Get32(block) && Get32(block + 4) == 1);
  }
  Call("NtClose", {event});
  Call("NtClose", {file});
}

static size_t Objects() {
  auto* table = emulator->kernel_state()->object_table();
  return table->GetObjectsByType<XEvent>().size() + table->GetObjectsByType<XSemaphore>().size() +
         table->GetObjectsByType<XTimer>().size() + table->GetObjectsByType<XMutant>().size();
}

// Objects in the title's own memory that it sets up time and again, as it does
// one on its stack for each request: the kernel keeps one for each address.
static void Again() {
  const uint32_t object = scratch + 0x200, at = scratch + 0x500, times = 2000;
  Call("KeInitializeEvent", {object, 1, 0});
  Call("KeInitializeEvent", {object + 0x40, 1, 0});
  const size_t before = Objects();
  for (uint32_t i = 0; i < times; ++i) {
    const bool manual = i & 2, set = i & 1;
    if (i % 3) {
      Call("KeInitializeEvent", {object, manual ? 0u : 1u, set});
    } else {
      // As the XDK does it inline, over whatever was there.
      std::memset(At(object), 0, 16);
      At(object)[0] = manual ? 0 : 1;
      Put32(object + 4, set);
    }
    CHECK(WaitObject(object, at, 0) == (set ? 0 : kTimeout));
    CHECK(Get32(object + 4) == (set && manual ? 1 : 0));
    CHECK(Call("KeSetEvent", {object, 1, 0}) == (set && manual ? 1u : 0u));
    CHECK(!WaitObject(object, at, 0) && WaitObject(object, at, 0) == (manual ? 0 : kTimeout));
  }
  CHECK(Objects() == before);
  for (uint32_t i = 0; i < times; ++i) {
    Call("KeInitializeSemaphore", {object, 1, 2 + (i & 1)});
    CHECK(Call("KeReleaseSemaphore", {object, 1, 1, 0}) == 1);
    CHECK(!WaitObject(object, at, 0) && !WaitObject(object, at, 0) && WaitObject(object, at, 0) == kTimeout);
    Call("KeInitializeTimerEx", {object + 0x40, i & 1, 0});
    Put64(at, 0);
    Call("KeSetTimerEx", {object + 0x40, uint64_t(Ms(100000)), 0, 0});
    CHECK(Objects() == before);
  }
  Call("KeInitializeEvent", {object, 1, 0});
  Call("KeInitializeEvent", {object + 0x40, 1, 0});
  CHECK(Objects() == before);

  // One that is still waited on is left to who waits, and the new one is
  // another: its signal is not theirs.
  std::atomic<uint32_t> result{1};
  Guest waiter([&]() { result = WaitObject(object, scratch + 0x420, 300); });
  Sleep(at, 50);
  Call("KeInitializeEvent", {object, 1, 0});
  CHECK(!Call("KeSetEvent", {object, 1, 0}));
  Finish(waiter);
  CHECK(result == kTimeout);
  CHECK(Objects() == before);
}

// Threads enter a critical section before it is initialized, as one of Dead or
// Alive 4's does. They get it afterwards, one at a time, and not while it is
// had by the one who initialized it.
static void Sections() {
  const uint32_t section = scratch + 0x200, at = scratch + 0x310;
  for (unsigned round = 0; round < 6; ++round) {
    const unsigned count = 1 + round % 3;
    std::atomic<unsigned> entered{0}, inside{0}, came{0};
    std::vector<std::unique_ptr<Guest>> guests;
    std::memset(At(section), 0, 28);
    for (unsigned i = 0; i < count; ++i)
      guests.push_back(std::make_unique<Guest>([&, i]() {
        ++came;
        Call("RtlEnterCriticalSection", {section});
        CHECK(!inside.fetch_add(1));
        Sleep(scratch + 0x400 + i * 0x20, 5);
        ++entered;
        CHECK(inside.fetch_sub(1) == 1);
        Call("RtlLeaveCriticalSection", {section});
      }));
    Guest maker([&]() {
      while (came != count) Sleep(at, 2);
      Sleep(at, 20);
      CHECK(!entered && !Call("RtlTryEnterCriticalSection", {section}));
      if (round < 3) Call("RtlInitializeCriticalSection", {section});
      else CHECK(!Call("RtlInitializeCriticalSectionAndSpinCount", {section, 1000}));
      Call("RtlEnterCriticalSection", {section});
      CHECK(!inside.fetch_add(1));
      Sleep(at, 20);
      CHECK(!entered && inside.fetch_sub(1) == 1);
      Call("RtlLeaveCriticalSection", {section});
    });
    Finish(maker);
    for (auto& guest : guests) Finish(*guest);
    CHECK(entered == count);
    // Free again: nobody was counted in too often.
    CHECK(*reinterpret_cast<int32_t*>(At(section) + 0x10) == -1 && !Get32(section + 0x18));
  }
}

// OBJECT_ATTRIBUTES for @name at @at, which takes 0x30 bytes.
static uint32_t Named(uint32_t at, const char* name) {
  const uint32_t length = uint32_t(std::strlen(name));
  std::memset(At(at), 0, 12);
  Put32(at + 4, at + 12);
  Put32(at + 12, (length << 16) | (length + 1)); Put32(at + 16, at + 20);
  std::memcpy(At(at + 20), name, length + 1);
  return at;
}

// Names, listeners and an object that a wait is given twice.
static void Lists() {
  const uint32_t at = scratch + 0x200, name = scratch + 0x300, out = scratch + 0x380;
  CHECK(!Call("NtCreateEvent", {out, Named(name, "Twice"), 0, 0}));
  const uint32_t first = Get32(out);
  CHECK(!Call("NtDuplicateObject", {first, out, 0}));
  const uint32_t second = Get32(out);
  CHECK(first != second);
  // Its name outlives the handle it was made with.
  Call("NtClose", {first});
  CHECK(Call("NtCreateEvent", {out, Named(name, "tWICE"), 0, 0}) == 0x40000000);
  CHECK(Get32(out) == second);
  Call("NtClose", {second});
  Call("NtClose", {second});
  CHECK(!Call("NtCreateEvent", {out, Named(name, "Twice"), 1, 1}));
  const uint32_t event = Get32(out);
  // Any of the same object twice, with and without its signal; both of them.
  Put32(at, event); Put32(at + 4, event);
  Put64(at + 8, uint64_t(Ms(10)));
  CHECK(!Call("NtWaitForMultipleObjectsEx", {2, at, 1, 0, 0, at + 8}));
  CHECK(Call("NtWaitForMultipleObjectsEx", {2, at, 1, 0, 0, at + 8}) == kTimeout);
  CHECK(Call("NtWaitForMultipleObjectsEx", {2, at, 0, 0, 0, at + 8}) == kTimeout);
  Call("NtSetEvent", {event, 0});
  CHECK(!Call("NtWaitForMultipleObjectsEx", {2, at, 0, 0, 0, at + 8}));
  CHECK(Call("NtWaitForSingleObjectEx", {event, 0, 0, at + 8}) == kTimeout);
  Call("NtClose", {event});
  // A listener is gone with its handle and gets nothing more.
  auto* kernel = emulator->kernel_state();
  auto listeners = [kernel]() { return kernel->object_table()->GetObjectsByType<XNotifyListener>().size(); };
  XNotifyListener* made = new XNotifyListener(kernel);
  made->Initialize(~uint64_t(0), 0, 10);
  const uint32_t listener = made->handle();
  made->Release();
  const size_t before = listeners();
  while (Call("XNotifyGetNext", {listener, 0, out, out + 4}));
  for (uint32_t i = 0; i < 20; ++i) kernel->BroadcastNotification(9 + i % 2, i);
  CHECK(Call("XNotifyGetNext", {listener, 10, out, out + 4}) == 1);
  CHECK(Get32(out) == 10 && Get32(out + 4) == 1);
  for (uint32_t i = 0; i < 20; ++i) {
    if (i == 1) continue;
    CHECK(Call("XNotifyGetNext", {listener, 0, out, out + 4}) == 1);
    CHECK(Get32(out) == 9 + i % 2 && Get32(out + 4) == i);
  }
  CHECK(!Call("XNotifyGetNext", {listener, 0, out, out + 4}));
  Call("NtClose", {listener});
  CHECK(listeners() == before - 1);
  kernel->BroadcastNotification(9, 1);
  // Procedure calls that are taken back before they run, around a request that is
  // not complete when the kernel ends. No title's module is there to start the
  // thread that would run them.
  const uint32_t dpcs = scratch + 0x400;
  std::memset(At(dpcs), 0, 0x100);
  for (uint32_t i = 0; i < 6; ++i) {
    if (i == 3) {
      const uint32_t overlapped = scratch + 0x600;
      std::memset(At(overlapped), 0, 0x20);
      kernel->CompleteOverlappedDeferredEx(
          [](uint32_t&, uint32_t&) -> xe::X_RESULT { return 0; }, overlapped);
      CHECK(Get32(overlapped) == 997);
    }
    kernel->QueueDpc(dpcs + i * 0x20, i, 0);
    kernel->QueueDpc(dpcs + i * 0x20, i, 0);
  }
  for (uint32_t i : {4, 0, 5, 2, 1, 3}) {
    CHECK(kernel->RemoveDpc(dpcs + i * 0x20));
    CHECK(!kernel->RemoveDpc(dpcs + i * 0x20));
  }
}

// Requests are each complete some time after they were made, and not after one
// another. Nothing else waits for them: they were slept for on the thread that
// runs timers' procedure calls.
static void DeferredRequests() {
  auto* kernel = emulator->kernel_state();
  const uint32_t dpc = scratch + 0x400, first = scratch + 0x2000, count = 20;
  std::memset(At(dpc), 0, 0x20);
  std::memset(At(first), 0, count * 0x20);
  std::atomic<uint32_t> done{0}, in_order{0};
  std::atomic<bool> dpc_ran{false};
  const uint64_t start = xe_clock_ms();
  for (uint32_t i = 0; i < count; ++i) {
    kernel->CompleteOverlappedDeferredEx(
        [&, i](uint32_t& extended, uint32_t& length) -> xe::X_RESULT {
          if (!i) dpc_ran = !kernel->RemoveDpc(dpc);
          in_order += done == i;
          extended = length = i;
          return 0;
        },
        first + i * 0x20, [&] { ++done; });
  }
  kernel->StartDispatchThread();
  xe::threading::SleepMs(5);
  kernel->QueueDpc(dpc, 1, 2);
  CHECK(Get32(first) == 997 && !done);
  while (done < count) {
    CHECK(xe_clock_ms() - start < 5000);
    xe::threading::SleepMs(1);
  }
  const uint64_t took = xe_clock_ms() - start;
  CHECK(took >= 24 && took < 400);
  CHECK(dpc_ran && in_order == count);
  for (uint32_t i = 0; i < count; ++i)
    CHECK(!Get32(first + i * 0x20) && Get32(first + i * 0x20 + 4) == i);
  // One that is not when the kernel ends.
  kernel->CompleteOverlappedDeferredEx(
      [](uint32_t&, uint32_t&) -> xe::X_RESULT { return 0; }, first);
}

// A thread of its own that suspends itself goes on when it is resumed as often
// as it was suspended.
static void SelfSuspended() {
  const uint32_t rounds = 300;
  std::atomic<uint32_t> passed{0};
  xe::kernel::XThread* self = nullptr;
  std::atomic<bool> there{false};
  auto thread = xe::kernel::object_ref<xe::kernel::XHostThread>(new xe::kernel::XHostThread(
      emulator->kernel_state(), 128 * 1024, 0, [&]() {
        self = xe::kernel::XThread::GetCurrentThread();
        there = true;
        for (uint32_t i = 0; i < rounds; ++i) {
          uint32_t before = 9;
          CHECK(self->Suspend(&before) == X_STATUS_SUCCESS && !before);
          ++passed;
        }
        return 0;
      }, emulator->kernel_state()->GetSystemProcess()));
  CHECK(thread->Create() == X_STATUS_SUCCESS);
  while (!there) xe::threading::MaybeYield();
  auto* count = reinterpret_cast<std::atomic_uint8_t*>(
      &thread->guest_object<xe::kernel::X_KTHREAD>()->suspend_count);
  for (uint32_t i = 0; i < rounds; ++i) {
    while (!*count) xe::threading::MaybeYield();
    uint32_t before = 9;
    if (i % 3 == 0) {
      CHECK(count->fetch_add(1) == 1);
      CHECK(thread->Resume(&before) == X_STATUS_SUCCESS && before == 2);
      if (i % 30 == 0) xe::threading::SleepMs(2);
      CHECK(passed == i);
    }
    CHECK(thread->Resume(&before) == X_STATUS_SUCCESS && before == 1);
  }
  xe::threading::Wait(thread->thread(), false);
  CHECK(passed == rounds);
}

// A thread of the system's is alerted out of a delay and a wait, and neither
// stopped nor ended from outside.
static void Alerted() {
  using namespace xe::kernel::xboxkrnl;
  auto* state = emulator->kernel_state();
  const uint32_t at = scratch + 0x2800;
  auto never = object_ref<XEvent>(new XEvent(state));
  never->Initialize(true, false);
  std::atomic<int> stage{0};
  X_STATUS ended[2] = {};
  auto thread = object_ref<XHostThread>(new XHostThread(state, 128 * 1024, 0, [&]() {
    auto* self = XThread::GetCurrentThread();
    uint64_t long_time = uint64_t(Ms(20000));
    for (int i = 0; i < 2; ++i) {
      stage = i * 2 + 1;
      ended[i] = i ? never->Wait(3, 1, 1, &long_time) : self->Delay(1, 1, long_time);
      CHECK(xeKeRemoveQueueApc(emulator->memory()->TranslateVirtual<XAPC*>(at),
                               self->thread_state()->context()));
      stage = i * 2 + 2;
      while (stage == i * 2 + 2) xe::threading::SleepMs(1);
    }
    return 0;
  }, state->GetSystemProcess()));
  CHECK(thread->Create() == X_STATUS_SUCCESS);
  const uint64_t start = xe_clock_ms();
  for (int i = 0; i < 2; ++i) {
    while (stage != i * 2 + 1) xe::threading::SleepMs(1);
    xe::threading::SleepMs(i * 20);
    CHECK(thread->Suspend() == X_STATUS_ACCESS_DENIED);
    CHECK(thread->Terminate(1) == X_STATUS_ACCESS_DENIED);
    auto* apc = emulator->memory()->TranslateVirtual<XAPC*>(at);
    xeKeInitializeApc(apc, thread->guest_object(), 0, 0, 0x82000000, 1, 0);
    CHECK(xeInsertQueueApcAndWake(thread.get(), apc, 0, 0,
                                  XThread::GetCurrentThread()->thread_state()->context()));
    while (stage != i * 2 + 2) {
      CHECK(xe_clock_ms() - start < 10000);
      xe::threading::SleepMs(1);
    }
    CHECK(ended[i] == X_STATUS_USER_APC);
    stage = 0;
  }
  xe::threading::Wait(thread->thread(), false);
}

// Timers as they come due, again and again, set anew, and taken back.
static void Timers() {
  const uint32_t timer = scratch + 0x200, at = scratch + 0x310;
  for (uint32_t type = 0; type < 2; ++type) {
    const bool manual = !type;
    Call("KeInitializeTimerEx", {timer, type, 0});
    CHECK(WaitObject(timer, at, 0) == kTimeout);
    for (unsigned i = 0; i < 20; ++i) {
      const uint64_t start = xe_clock_ms();
      CHECK(!Call("KeSetTimerEx", {timer, uint64_t(Ms(100000)), 0, 0}));
      CHECK(Call("KeSetTimerEx", {timer, uint64_t(Ms(3)), 0, 0}) == 1);
      CHECK(!WaitObject(timer, at, 10000));
      CHECK(xe_clock_ms() - start >= 2);
      CHECK(WaitObject(timer, at, 0) == (manual ? 0 : kTimeout));
      CHECK(!Call("KeCancelTimer", {timer}));
    }
    CHECK(!Call("KeSetTimerEx", {timer, uint64_t(Ms(20)), 0, 0}));
    CHECK(Call("KeCancelTimer", {timer}) == 1);
    CHECK(WaitObject(timer, at, 40) == kTimeout);
    // One that is late starts at once.
    CHECK(!Call("KeSetTimerEx", {timer, 0, 2, 0}));
    for (unsigned i = 0; i < 20; ++i) CHECK(!WaitObject(timer, at, 10000));
    CHECK(Call("KeCancelTimer", {timer}) == 1);
  }
}

// Host calls that threads hand to the I/O workers. Three that take long hold up
// none of the others.
static void Posted() {
  using Class = xe::kernel::GuestScheduler::BlockingCallClass;
  auto* scheduler = emulator->kernel_state()->guest_scheduler();
  const uint32_t at = scratch + 0x310;
  std::atomic<unsigned> ran{0}, held{0};
  std::atomic<bool> release{false};
  const auto wait_for = [&](std::atomic<unsigned>& value, unsigned wanted) {
    for (unsigned i = 0; value.load() != wanted; ++i) {
      CHECK(i < 10000);
      Sleep(at, 1);
    }
  };
  for (unsigned i = 0; i < 3; ++i) {
    scheduler->PostHostCall([&]() {
      ++held;
      while (!release.load()) xe::threading::SleepMs(1);
      --held;
    }, Class::kConcurrent);
  }
  wait_for(held, 3);
  for (unsigned i = 0; i < 1000; ++i) {
    scheduler->PostHostCall([&]() { ++ran; }, i % 5 ? Class::kConcurrent : Class::kSerial);
    if (i % 100 == 0) wait_for(ran, i + 1);
  }
  wait_for(ran, 1000);
  CHECK(held.load() == 3);
  release = true;
  wait_for(held, 0);
}

// A time that is not below 0 is a date, by the title's clock.
static void Dates() {
  Guest guest([]() {
    const uint32_t event = scratch + 0x200, timer = scratch + 0x240, at = scratch + 0x400;
    const auto took = [&](const std::function<uint32_t()>& wait, uint32_t result) {
      const uint64_t start = xe_clock_ms();
      CHECK(wait() == result);
      return xe_clock_ms() - start;
    };
    const auto in = [&](int64_t ms) {
      Call("KeQuerySystemTime", {at + 8});
      return xe::load_and_swap<uint64_t>(At(at + 8)) + uint64_t(ms * 10000);
    };
    Call("KeInitializeEvent", {event, 0, 0});
    Call("KeInitializeTimerEx", {timer, 0});
    const auto wait = [&]() { return Call("KeWaitForSingleObject", {event, 3, 0, 0, at}); };
    Put64(at, in(60));
    uint64_t ms = took(wait, kTimeout);
    CHECK(ms >= 55 && ms < 5000);
    Put64(at, in(-60));
    CHECK(took(wait, kTimeout) < 50);
    Put64(at, 1);
    CHECK(took(wait, kTimeout) < 50);
    Put64(at, in(40));
    ms = took([&]() { return Call("KeDelayExecutionThread", {0, 0, at}); }, 0);
    CHECK(ms >= 35 && ms < 5000);
    ms = took([&]() {
      Call("KeSetTimerEx", {timer, in(40), 0, 0});
      return WaitObject(timer, at, 5000);
    }, 0);
    CHECK(ms >= 35 && ms < 4000);
  });
  Finish(guest);
}

// Completion ports: what is put in them comes out once, in that order, to who
// waited for longest, and who only looks takes nothing.
static void Ports() {
  const uint32_t at = scratch + 0x500, out = scratch + 0x540, buffer = scratch + 0x1000;
  CHECK(!Call("NtCreateIoCompletion", {at, 0x1F0003, 0, 0}));
  const uint32_t port = Get32(at);
  const auto put = [&](uint32_t number) {
    CHECK(!Call("NtSetIoCompletion", {port, number, number + 1, number + 2, number + 3}));
  };
  const auto take = [&](uint32_t to, int64_t ms) {
    Put64(to + 0x10, uint64_t(Ms(ms)));
    return Call("NtRemoveIoCompletion", {port, to, to + 4, to + 8, to + 0x10});
  };
  const auto took = [&](uint32_t to, int64_t ms, uint32_t number) {
    CHECK(!take(to, ms));
    CHECK(Get32(to) == number && Get32(to + 4) == number + 1);
    CHECK(Get32(to + 8) == number + 2 && Get32(to + 12) == number + 3);
  };
  Guest alone([&]() {
    uint64_t start = xe_clock_ms();
    CHECK(take(out, 0) == kTimeout && take(out, 40) == kTimeout);
    CHECK(xe_clock_ms() - start >= 35 && xe_clock_ms() - start < 5000);
    CHECK(WaitHandle(port, at + 0x10, 0) == kTimeout);
    for (uint32_t i = 0; i < 100; ++i) put(i * 10);
    CHECK(!WaitHandle(port, at + 0x10, 0) && !WaitHandle(port, at + 0x10, 0));
    for (uint32_t i = 0; i < 100; ++i) took(out, i & 1 ? 1000 : 0, i * 10);
    CHECK(take(out, 0) == kTimeout);
  });
  Finish(alone);
  // Three that wait, and one that comes later and finds none for itself.
  std::vector<std::unique_ptr<Guest>> guests;
  unsigned waiting = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    guests.push_back(std::make_unique<Guest>([&, i]() {
      const uint32_t mine = scratch + 0x600 + i * 0x40;
      while (waiting != i) Sleep(mine + 0x20, 1);
      ++waiting;
      if (i < 3) {
        took(mine, 20000, i * 10);
      } else {
        CHECK(take(mine, 60) == kTimeout);
      }
    }));
  }
  Guest putter([&]() {
    while (waiting != 4) Sleep(scratch + 0x780, 1);
    for (uint32_t i = 0; i < 3; ++i) put(i * 10);
  });
  Finish(putter);
  for (auto& guest : guests) Finish(*guest);
  // From the host's threads, with no time in between.
  std::atomic<unsigned> sum{0};
  guests.clear();
  for (uint32_t i = 0; i < 3; ++i) {
    guests.push_back(std::make_unique<Guest>([&, i]() {
      const uint32_t mine = scratch + 0x600 + i * 0x40;
      for (unsigned n = 0; n < 1000; ++n) {
        CHECK(!take(mine, 20000));
        sum += Get32(mine);
      }
    }));
  }
  auto object = Guest::kernel_state()->object_table()->LookupObject<XIOCompletion>(port);
  std::vector<std::thread> threads;
  for (unsigned i = 0; i < 3; ++i) {
    threads.emplace_back([&]() {
      for (uint32_t n = 0; n < 1000; ++n) object->QueueNotification({n, 0, 0, 0});
    });
  }
  for (auto& thread : threads) thread.join();
  for (auto& guest : guests) Finish(*guest);
  CHECK(sum == 3 * 999 * 1000 / 2);

  // A file's requests are done one at a time, in the order they were made.
  const uint32_t file = Open(at, "box:\\data", 0x40);
  Put32(at + 0x90, port); Put32(at + 0x94, 77);
  CHECK(!Call("NtSetInformationFile", {file, at + 0x98, at + 0x90, 8, 30}));
  Guest reader([&]() {
    Put64(at + 0x80, 0);
    for (unsigned round = 0; round < 50; ++round) {
      for (uint32_t i = 1; i <= 40; ++i) {
        CHECK(Call("NtReadFile", {file, 0, 0, i, scratch + 0x800 + i * 8, buffer + i, 1, at + 0x80}) == kPending);
      }
      // One that is waited for, in between: after those, before the next.
      auto held = Guest::kernel_state()->object_table()->LookupObject<XFile>(file);
      CHECK(!held->SetTimes(0, 0, 0) && !Get32(scratch + 0x800 + 40 * 8));
      for (uint32_t i = 1; i <= 40; ++i) {
        CHECK(!take(out, 20000));
        CHECK(Get32(out) == 77 && Get32(out + 4) == i && !Get32(out + 8) && Get32(out + 12) == 1);
      }
    }
  });
  Finish(reader);
  // From threads of the host's, which do them themselves.
  threads.clear();
  auto held = Guest::kernel_state()->object_table()->LookupObject<XFile>(file);
  for (unsigned i = 0; i < 4; ++i) {
    threads.emplace_back([&, i]() {
      for (unsigned n = 0; n < 500; ++n) {
        uint32_t bytes = 0;
        CHECK(!held->Read(buffer + i, 1, 0, &bytes, 0, false) && bytes == 1);
      }
    });
  }
  for (auto& thread : threads) thread.join();
  Call("NtClose", {file});
  Call("NtClose", {port});
}

// A timer whose expiry queues a DPC to a processor is taken back by who has the
// kernel's lock, as closing its last handle does, while it expires.
static void Expiring() {
  const uint32_t timer = scratch + 0x200, dpc = scratch + 0x280;
  Call("KeInitializeTimerEx", {timer, 0, 0});
  Call("KeInitializeDpc", {dpc, 0x82000000, 0});
  At(dpc)[3] = 1;
  // On the DPC's processor, so that it does not get to run.
  Guest guest([&]() {
    auto native = XObject::GetNativeObject<XTimer>(Guest::kernel_state(), At(timer));
    CHECK(native);
    for (unsigned round = 0; round < 5; ++round) {
      auto global_lock = xe::global_critical_region::AcquireDirect();
      Call("KeSetTimerEx", {timer, 0, 0, dpc});
      xe::threading::SleepMs(20);
      native->Cancel();
      CHECK(Get32(timer + 4) == 1);
      CHECK(Call("KeRemoveQueueDpc", {dpc}) == 1);
    }
    // Set and taken back from several threads: one setting is left, or none.
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < 3; ++i) {
      threads.emplace_back([&, i]() {
        for (unsigned n = 0; n < 3000; ++n) {
          if (n % 5 == i) native->Cancel();
          else native->SetTimer(-int64_t(n % 3 * 100), n % 2, 0, 0, false);
        }
      });
    }
    for (auto& thread : threads) thread.join();
    native->Cancel();
    Call("KeInitializeTimerEx", {timer, 0, 0});
  });
  Finish(guest);
}

// Threads on all processors that signal each other, while the host's threads
// stop them, let them go on, give them other priorities and other processors,
// and end them. Nobody is forgotten, and no wait gets lost.
static void Scheduled() {
  auto* state = Guest::kernel_state();
  constexpr uint32_t kThreads = 18, kTurns = 3000;
  struct Ring {
    object_ref<XHostThread> thread;
    object_ref<XSemaphore> mine;
  } ring[kThreads];
  std::atomic<uint32_t> turns{0}, done{0};
  std::atomic<bool> go_on{true};
  for (auto& one : ring) {
    one.mine = object_ref<XSemaphore>(new XSemaphore(state));
    CHECK(one.mine->Initialize(0, 1000000));
  }
  // Three things go round: one for each group of six.
  for (uint32_t i = 0; i < kThreads; ++i) {
    ring[i].thread = object_ref<XHostThread>(new XHostThread(state, 64 * 1024, (1u << (i % 6)) << 24, [&, i]() {
      for (uint32_t n = 0; n < kTurns; ++n) {
        uint64_t long_time = uint64_t(Ms(60000));
        CHECK(!ring[i].mine->Wait(3, 1, 0, &long_time));
        ++turns;
        CHECK(ring[(i + 3) % kThreads].mine->ReleaseSemaphore(1, nullptr));
      }
      ++done;
      return 0;
    }, state->GetSystemProcess(), true));
    CHECK(!ring[i].thread->Create());
  }
  for (uint32_t i = 0; i < 3; ++i) CHECK(ring[i].mine->ReleaseSemaphore(1, nullptr));
  std::vector<std::thread> hosts;
  for (uint32_t h = 0; h < 3; ++h) {
    hosts.emplace_back([&, h]() {
      for (uint32_t n = h * 7919; go_on; n = n * 1103515245u + 12345u) {
        XThread* const thread = ring[(n >> 16) % kThreads].thread.get();
        switch ((n >> 24) % 4) {
          case 0:
            thread->Suspend();
            if (n & 0x8000) std::this_thread::yield();
            thread->Resume();
            break;
          case 1: thread->SetPriority((n >> 8) % 16); break;
          case 2: thread->SetActiveCpu(uint8_t((n >> 8) % 6)); break;
          default: std::this_thread::sleep_for(std::chrono::microseconds(50)); break;
        }
      }
    });
  }
  const uint64_t start = xe_clock_ms();
  while (done != kThreads) {
    CHECK(xe_clock_ms() - start < 120000);
    Sleep(scratch + 0x310, 5);
  }
  go_on = false;
  for (auto& host : hosts) host.join();
  CHECK(turns == kThreads * kTurns);
  for (auto& one : ring) CHECK(!WaitHandle(one.thread->handle(), scratch + 0x310, 20000));

  // Ended as they wait, as they run, as they are stopped and before they start.
  for (uint32_t round = 0; round < 40; ++round) {
    auto never = object_ref<XEvent>(new XEvent(state));
    never->Initialize(true, false);
    std::vector<object_ref<XHostThread>> threads;
    for (uint32_t i = 0; i < 12; ++i) {
      auto thread = object_ref<XHostThread>(new XHostThread(state, 64 * 1024,
          (1u << (i % 6)) << 24 | (i % 4 == 3 ? 1 : 0), [&, i, never = never.get()]() {
        while (i % 4 == 1) state->guest_scheduler()->YieldCurrentThread(true);
        never->Wait(3, 1, 0, nullptr);
        CHECK(false);
        return 0;
      }, state->GetSystemProcess(), true));
      CHECK(!thread->Create());
      if (i % 4 == 2) thread->Suspend();
      threads.push_back(std::move(thread));
    }
    if (round & 1) Sleep(scratch + 0x310, 2);
    std::thread other([&]() {
      for (uint32_t i = 0; i < 12; i += 2) CHECK(!threads[i]->Terminate(i));
    });
    for (uint32_t i = 1; i < 12; i += 2) CHECK(!threads[i]->Terminate(i));
    other.join();
    for (auto& thread : threads) {
      CHECK(!thread->Wait(3, 1, 0, nullptr));
    }
  }
}

static void Test(const fs::path&) {
  if (!group || group == 1) Signals();
  if (!group || group == 2) States();
  if (!group || group == 3) Reused();
  if (!group || group == 4) Exits();
  if (!group || group == 5) Requests();
  if (!group || group == 6) Again();
  if (!group || group == 7) Sections();
  if (!group || group == 8) Lists();
  if (!group || group == 9) Timers();
  if (!group || group == 10) Posted();
  if (!group || group == 11) DeferredRequests();
  if (!group || group == 12) SelfSuspended();
  if (!group || group == 13) Dates();
  if (!group || group == 14) Alerted();
  if (!group || group == 15) Ports();
  if (!group || group == 16) Expiring();
  if (!group || group == 17) Scheduled();
}

int main(int argc, char** argv) {
  if (argc > 1) group = unsigned(std::atoi(argv[1]));
  return RunGuestTest("guest_wait_test", "box:", "box", Test, "guest waits PASS", {"data"});
}
