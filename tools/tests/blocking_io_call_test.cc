// xe::kernel::BlockingIoCall: a caller's closure lent to whoever runs it.
#include <cstdio>
#include <cstdlib>
#include <new>

#include "xenia/kernel/blocking_io_call.h"

static unsigned long allocations;
void* operator new(std::size_t size) {
  ++allocations;
  void* block = std::malloc(size ? size : 1);
  if (!block) std::abort();
  return block;
}
void operator delete(void* block) noexcept { std::free(block); }
void operator delete(void* block, std::size_t) noexcept { std::free(block); }

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      std::printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static void Run(xe::kernel::BlockingIoCall call) { call(); }

int main() {
  using xe::kernel::BlockingIoCall;
  // More captured than a std::function holds without allocating.
  long a = 1, b = 2, c = 3, d = 4, e = 5, sum = 0;
  int runs = 0;
  auto closure = [&]() {
    sum += a + b + c + d + e;
    ++runs;
  };
  const unsigned long before = allocations;
  Run(BlockingIoCall::Borrow(closure));
  Run(BlockingIoCall::Borrow(closure));
  CHECK(runs == 2 && sum == 30);
  // The closure itself is run, where it stands: nothing was copied.
  CHECK(BlockingIoCall::Borrow(closure).context == &closure);
  CHECK(allocations == before);

  // One that changes what it holds, and one that may not.
  int count = 0;
  auto counting = [count]() mutable { return ++count; };
  BlockingIoCall::Borrow(counting)();
  BlockingIoCall::Borrow(counting)();
  CHECK(counting() == 3);
  const auto fixed = [&runs]() { runs += 10; };
  BlockingIoCall::Borrow(fixed)();
  CHECK(runs == 12);
  CHECK(allocations == before);

  if (failures) return 1;
  std::printf("PASS: blocking I/O closures lent without a copy or an "
              "allocation\n");
  return 0;
}
