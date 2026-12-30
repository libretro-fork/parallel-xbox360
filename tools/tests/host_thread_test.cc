/* The core's host threads, events, semaphores and timers, on the platform's
 * own implementation. */
#include "xenia/base/threading.h"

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
using std::chrono::milliseconds;

#define CHECK(x) \
  do { \
    if (!(x)) { \
      std::printf("FAIL: line %d: %s\n", __LINE__, #x); \
      std::fflush(stdout); \
      std::_Exit(1); \
    } \
  } while (0)

static int64_t Now() {
  return std::chrono::duration_cast<milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch()).count();
}
static bool Waits(WaitHandle* handle, int ms = 0) {
  const WaitResult result = Wait(handle, false, milliseconds(ms));
  CHECK(result == WaitResult::kSuccess || result == WaitResult::kTimeout);
  return result == WaitResult::kTimeout;
}

static void TestObjects() {
  auto single = Event::CreateAutoResetEvent(true), manual = Event::CreateManualResetEvent(false);
  CHECK(!Waits(single.get()) && Waits(single.get()));
  const int64_t start = Now();
  CHECK(Waits(manual.get(), 30) && Now() - start >= 28);
  manual->Set();
  CHECK(!Waits(manual.get()) && !Waits(manual.get()));
  manual->Reset();
  CHECK(Waits(manual.get()));
  CHECK(!Semaphore::Create(2, 1) && !Semaphore::Create(-1, 1) && !Semaphore::Create(0, 0));
  auto semaphore = Semaphore::Create(1, 3);
  int before = 7;
  CHECK(!semaphore->Release(3, &before));
#ifndef _WIN32  // Wine takes none for a number, which Windows does not.
  CHECK(!semaphore->Release(0, nullptr));
#endif
  CHECK(semaphore->Release(2, &before) && before == 1);
  CHECK(!Waits(semaphore.get()) && !Waits(semaphore.get()) && !Waits(semaphore.get()) && Waits(semaphore.get()));
  // One is signalled as the other is waited for.
  CHECK(SignalAndWait(single.get(), semaphore.get(), false, milliseconds(5)) == WaitResult::kTimeout);
  CHECK(SignalAndWait(semaphore.get(), single.get(), false, milliseconds(0)) == WaitResult::kSuccess);
  CHECK(!Waits(semaphore.get()));

  WaitHandle* handles[] = {single.get(), manual.get(), semaphore.get()};
  CHECK(WaitAny(handles, 3, false, milliseconds(5)).first == WaitResult::kTimeout);
  semaphore->Release(1, nullptr);
  CHECK(WaitAny(handles, 3, false) == std::make_pair(WaitResult::kSuccess, size_t(2)));
  single->Set();
  manual->Set();
  CHECK(WaitAll(handles, 3, false, milliseconds(5)) == WaitResult::kTimeout);
  semaphore->Release(1, nullptr);
  CHECK(WaitAll(handles, 3, false) == WaitResult::kSuccess);
  CHECK(Waits(single.get()) && Waits(semaphore.get()) && !Waits(manual.get()));

  std::vector<Fence> fences(2);
  auto thread = Thread::Create({}, [&] {
    fences[0].Wait();
    fences[1].Signal();
  });
  CHECK(!fences[1].TryWait());
  fences[0].Signal();
  fences[1].Wait();
  CHECK(!fences[1].TryWait() && !Waits(thread.get(), 5000));
}

static void TestTimers() {
  std::atomic<int> calls{0};
  const auto count = [](void* calls) { ++*static_cast<std::atomic<int>*>(calls); };
  auto single = Timer::CreateSynchronizationTimer(), manual = Timer::CreateManualResetTimer();
  const auto in = [](int ms) { return Timer::WClock_::now() + milliseconds(ms); };
  CHECK(Waits(single.get()) && single->Set(in(20), milliseconds(0), count, &calls));
  CHECK(!Waits(single.get(), 5000) && Waits(single.get(), 30));
  CHECK(manual->Set(in(5), milliseconds(5), count, &calls));
  CHECK(!Waits(manual.get(), 5000) && !Waits(manual.get()));
  for (int64_t start = Now(); calls < 6;) CHECK(Now() - start < 5000);
  CHECK(manual->Cancel());
  const int then = calls;
  Sleep(milliseconds(30));
  CHECK(calls == then);
  // Set over and over, and gone while it runs.
  for (int i = 0; i < 300; ++i) {
    auto timer = Timer::CreateSynchronizationTimer();
    CHECK(timer->Set(in(0), milliseconds(1), count, &calls) && !Waits(timer.get(), 5000));
    CHECK(timer->Set(in(i & 1), milliseconds(0), count, &calls));
  }
}

static void TestThreads() {
  std::atomic<int> ran{0};
  // Every one runs, and is over when it was waited for.
  for (int i = 0; i < 200; ++i) {
    Thread::CreationParameters params;
    params.stack_size = 256 * 1024;
    params.create_suspended = i & 1;
    auto thread = Thread::Create(params, [&] {
      CHECK(Thread::GetCurrentThread());
      ++ran;
    });
    CHECK(thread);
    thread->set_name("a name longer than most hosts have room for");
    uint32_t count = 9;
    if (i & 1) {
      if (i % 4 == 1) Sleep(std::chrono::microseconds(100));
      CHECK(ran == i && thread->Suspend(&count) && count == 1);
      CHECK(thread->Resume(&count) && count == 2 && ran == i);
      CHECK(thread->Resume(&count) && count == 1);
    }
    CHECK(!Waits(thread.get(), 5000) && !Waits(thread.get()));
    CHECK(ran == i + 1);
  }

  // Suspended and resumed while it starts, and while it suspends itself.
  for (int i = 0; i < 6000; ++i) {
    Thread::CreationParameters params;
    params.stack_size = 256 * 1024;
    params.create_suspended = i % 3 == 0;
    std::atomic<bool> suspends{false}, back{false};
    auto thread = Thread::Create(params, [&] {
      if (i % 3 == 2) {
        suspends = true;
        CHECK(Thread::GetCurrentThread()->Suspend());
        back = true;
      }
    });
    if (params.create_suspended) CHECK(thread->Resume());
    if (i % 3 == 2) {
      while (!suspends) MaybeYield();
      while (!back) {
        if (thread->Resume() && !back && thread->Suspend()) thread->Resume();
      }
    } else {
      for (int j = 0; j < 3; ++j) {
        if (thread->Suspend()) thread->Resume();
      }
    }
    CHECK(!Waits(thread.get(), 5000));
  }

  // One that is suspended stands still, wherever it is.
  std::atomic<bool> stop{false};
  std::atomic<uint32_t> turns{0};
  auto event = Event::CreateAutoResetEvent(false);
  auto busy = Thread::Create({}, [&] {
    while (!stop) {
      ++turns;
      Wait(event.get(), false, milliseconds(1));
    }
  });
  for (int i = 0; i < 100; ++i) {
    CHECK(busy->Suspend());
    Sleep(milliseconds(1));  // it takes a moment
    const uint32_t then = turns;
    event->Set();
    if (i % 10 == 0) {
      Sleep(milliseconds(5));
      CHECK(turns - then <= 1);
    }
    CHECK(busy->Resume());
    for (const int64_t start = Now(); turns == then;) CHECK(Now() - start < 5000);
  }
  uint32_t left = 9;
  busy->Resume(&left);
  CHECK(left == 0);
  stop = true;
  CHECK(!Waits(busy.get(), 5000));

  // One that is ended is, also where it would have waited for good.
  for (int i = 0; i < 60; ++i) {
    auto never = Event::CreateAutoResetEvent(false), other = Event::CreateAutoResetEvent(false);
    std::atomic<bool> there{false};
    auto thread = Thread::Create({}, [&] {
      WaitHandle* handles[] = {never.get(), other.get()};
      there = true;
      if (i % 3 == 0) Wait(never.get(), false);
      if (i % 3 == 1) WaitAny(handles, 2, false);
      if (i % 3 == 2) Thread::Exit(3);
      CHECK(!"it went on");
    });
    while (!there) MaybeYield();
    if (i & 4) Sleep(milliseconds(1));
    if (i % 3 != 2) thread->Terminate(1);
    CHECK(!Waits(thread.get(), 5000));
  }
}

/* What a round trip between two threads takes, for comparing. */
static void Measure() {
  auto ping = Event::CreateAutoResetEvent(false), pong = Event::CreateAutoResetEvent(false);
  const int turns = 100000;
  auto thread = Thread::Create({}, [&] {
    for (int i = 0; i < turns; ++i) {
      Wait(ping.get(), false);
      pong->Set();
    }
  });
  auto start = std::chrono::steady_clock::now();
  const auto each = [&](int count) {
    const auto now = std::chrono::steady_clock::now();
    const double ns = std::chrono::duration<double, std::nano>(now - start).count() / count;
    start = now;
    return ns;
  };
  for (int i = 0; i < turns; ++i) {
    ping->Set();
    Wait(pong.get(), false);
  }
  const double trip = each(turns);
  Wait(thread.get(), false);
  start = std::chrono::steady_clock::now();
  for (int i = 0; i < 1000000; ++i) {
    ping->Set();
    Wait(ping.get(), false);
  }
  const double alone = each(1000000);
  WaitHandle* handles[] = {pong.get(), ping.get()};
  for (int i = 0; i < 1000000; ++i) {
    ping->Set();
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
  TestTimers();
  TestThreads();
  std::puts("PASS: host events, semaphores, timers and threads");
  return 0;
}
