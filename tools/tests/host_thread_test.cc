/* The core's host threads, events and semaphores. */
#include "xenia/base/threading.h"
#include "libretro/core_clock.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

// Nothing here is logged.
#include "xenia/base/logging.h"
namespace xe::logging {
bool IsLogEnabled(LogLevel, uint32_t) { return false; }
namespace internal {
std::pair<char*, size_t> GetThreadBuffer() { return {nullptr, 0}; }
void AppendLogLine(LogLevel, const char, size_t) {}
void AppendLogLine(LogLevel, const char, const std::string_view) {}
}  // namespace internal
}  // namespace xe::logging

using namespace xe::threading;

#define CHECK(x) \
  do { \
    if (!(x)) { \
      std::printf("FAIL: line %d: %s\n", __LINE__, #x); \
      std::fflush(stdout); \
      std::_Exit(1); \
    } \
  } while (0)

static int64_t Now() {
  return xe_clock_ms();
}
static bool Waits(WaitHandle* handle, int ms = 0) {
  const WaitResult result = Wait(handle, false, ms);
  CHECK(result == WaitResult::kSuccess || result == WaitResult::kTimeout);
  return result == WaitResult::kTimeout;
}

static void TestObjects() {
  Event single(false, true), manual(true, false);
  CHECK(!Waits(&single) && Waits(&single) && Waits(&manual));
  manual.Set();
  CHECK(!Waits(&manual) && !Waits(&manual));
  manual.Reset();
  CHECK(Waits(&manual, 5));

  Semaphore semaphore(2, 1);
  CHECK(Waits(&semaphore) && !semaphore.Release(1, nullptr));
  CHECK(!semaphore.Initialize(-1, 1) && !semaphore.Initialize(0, 0) && semaphore.Initialize(1, 3));
  int before = 9;
  CHECK(!semaphore.Release(0, &before) && !semaphore.Release(3, &before) && before == 9);
  CHECK(semaphore.Release(2, &before) && before == 1);
  CHECK(!Waits(&semaphore) && !Waits(&semaphore) && !Waits(&semaphore) && Waits(&semaphore));

  WaitHandle* handles[] = {&single, &manual, &semaphore};
  CHECK(WaitAny(handles, 3, false, 5).first == WaitResult::kTimeout);
  semaphore.Release(1, nullptr);
  CHECK(WaitAny(handles, 3, false) == std::make_pair(WaitResult::kSuccess, size_t(2)));
  single.Set();
  manual.Set();
  CHECK(WaitAll(handles, 3, false, 5) == WaitResult::kTimeout);
  semaphore.Release(1, nullptr);
  CHECK(WaitAll(handles, 3, false) == WaitResult::kSuccess);
  CHECK(Waits(&single) && Waits(&semaphore) && !Waits(&manual));

  std::vector<Fence> fences(2);
  auto thread = Thread::Create({}, [&] {
    fences[0].Wait();
    fences[1].Signal();
  });
  CHECK(!fences[1].TryWait());
  fences[0].Signal();
  fences[1].Wait();
  CHECK(!fences[1].TryWait() && !Waits(thread.get(), 5000));

  // A pulse lets through who waits, and leaves nothing.
  manual.Reset();
  manual.Pulse();
  CHECK(Waits(&manual));
  std::atomic<bool> through{false};
  auto waiter = Thread::Create({}, [&] {
    Wait(&manual, false);
    through = true;
  });
  for (const int64_t start = Now(); !through; SleepMs(1)) {
    CHECK(Now() - start < 5000);
    manual.Pulse();
  }
  CHECK(!Waits(waiter.get(), 5000) && Waits(&manual));
}

static void TestThreads() {
  std::atomic<int> ran{0};
  // Every one runs, and is over when it was waited for.
  for (int i = 0; i < 300; ++i) {
    Thread::CreationParameters params;
    params.stack_size = 256 * 1024;
    params.create_suspended = i & 1;
    std::atomic<bool> cleaned{false};
    auto thread = Thread::Create(params, [&] {
      ++ran;
      if (i % 3 == 1) Thread::Exit();
      if (i % 3 == 2) throw i;
      cleaned = true;
    });
    CHECK(thread);
    thread->set_name("a name longer than most hosts have room for");
    if (i & 1) {
      if (i % 4 == 1) SleepUs(100);
      CHECK(ran == i && Waits(thread.get()));
      CHECK(thread->Resume());
    }
    CHECK(!thread->Resume());
    CHECK(!Waits(thread.get(), 5000) && !Waits(thread.get()));
    CHECK(ran == i + 1 && cleaned == (i % 3 == 0));
  }

  // An alertable wait or sleep ends when it is told to, another does not.
  Event never(true, false), go(false, false), there(false, false);
  int results[4] = {};
  auto thread = Thread::Create({}, [&] {
    WaitHandle* handles[] = {&never, &go};
    there.Set();
    results[0] = Wait(&never, true) == WaitResult::kUserCallback;
    there.Set();
    results[1] = WaitAll(handles, 2, true) == WaitResult::kUserCallback;
    there.Set();
    results[2] = AlertableSleep(kForever) == SleepResult::kAlerted;
    there.Set();
    results[3] = Wait(&go, false) == WaitResult::kSuccess &&
                 Wait(&never, true, 0) == WaitResult::kUserCallback &&
                 Wait(&never, true, 1) == WaitResult::kTimeout;
  });
  for (int i = 0; i < 4; ++i) {
    CHECK(!Waits(&there, 5000));
    SleepMs(i * 2);
    thread->InterruptAlertableWait();
  }
  CHECK(Waits(thread.get(), 20));
  go.Set();
  CHECK(!Waits(thread.get(), 5000));
  CHECK(results[0] && results[1] && results[2] && results[3]);
}

/* What a round trip between two threads takes, for comparing. */
static void Measure() {
  Event ping(false, false), pong(false, false);
  const int turns = 100000;
  auto thread = Thread::Create({}, [&] {
    for (int i = 0; i < turns; ++i) {
      Wait(&ping, false);
      pong.Set();
    }
  });
  auto start = xe_clock_ns();
  const auto each = [&](int count) {
    const auto now = xe_clock_ns();
    const double ns = double(now - start) / count;
    start = now;
    return ns;
  };
  for (int i = 0; i < turns; ++i) {
    ping.Set();
    Wait(&pong, false);
  }
  const double trip = each(turns);
  Wait(thread.get(), false);
  start = xe_clock_ns();
  for (int i = 0; i < 1000000; ++i) {
    ping.Set();
    Wait(&ping, false);
  }
  const double alone = each(1000000);
  WaitHandle* handles[] = {&pong, &ping};
  for (int i = 0; i < 1000000; ++i) {
    ping.Set();
    WaitAny(handles, 2, false);
  }
  std::printf("round trip %.0f ns, set and wait %.0f ns, with any of two %.0f ns\n",
              trip, alone, each(1000000));
}

int main(int argc, char** argv) {
  if (argc > 1) {
    Measure();
    return 0;
  }
  TestObjects();
  TestThreads();
  std::puts("PASS: host events, semaphores, alerts and threads");
  return 0;
}
