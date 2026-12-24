/* What a title can ask of the guest memory heaps, on the real ones. No GPU,
 * guest code or frontend. */
#include "xenia/memory.h"
#include "xenia/base/logging.h"
#include "xenia/base/profiling.h"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %u: %s\n", unsigned(__LINE__), #x); std::abort(); } } while (0)

static const uint32_t kBoth = xe::kMemoryAllocationReserve | xe::kMemoryAllocationCommit;
static const uint32_t kReadWrite = xe::kMemoryProtectRead | xe::kMemoryProtectWrite;

int main() {
  xe::InitializeLogging("guest_heap_test");
  xe::Profiler::Initialize();
  xe::Memory memory;
  CHECK(memory.Initialize());
  uint32_t a, b, c, size, protect;

  // Freeing the first page of a heap when nothing is there. Its region of no
  // pages was walked as four billion.
  xe::BaseHeap* large = memory.LookupHeap(0x40000000);
  const uint32_t large_free = large->unreserved_page_count();
  CHECK(!large->Release(0x40000000));
  CHECK(large->Alloc(65536, 65536, kBoth, kReadWrite, false, &a) && a == 0x40000000);
  CHECK(large->Release(a) && !large->Release(a));
  CHECK(large->unreserved_page_count() == large_free);

  // An address of no page of the heap: MmDeleteKernelStack passes any.
  CHECK(!large->Release(0) && !large->Release(0x7F000000) && !large->Release(0xFFFFFFFF));
  CHECK(!large->Decommit(0x7F000000, 4096) && !large->Protect(0x7EFF0000, 0x20000, kReadWrite));
  CHECK(!large->QueryProtect(0x7F000000, &protect) && !large->QuerySize(0x7F000000, &size));

  // One page more than the heap has left was written past the page table.
  xe::BaseHeap* small = memory.LookupHeap(0);
  const uint32_t small_free = small->unreserved_page_count();
  xe::BaseHeap* image = memory.LookupHeap(0x90000000);
  CHECK(!image->AllocFixed(0x9FFFF000, 0x2000, 4096, kBoth, kReadWrite));
  CHECK(image->AllocFixed(0x9FFFF000, 0x1000, 4096, kBoth, kReadWrite));
  CHECK(image->Release(0x9FFFF000));

  // A size near 4 GB came out as one page.
  CHECK(!small->Alloc(0xFFFFF001, 4096, kBoth, kReadWrite, false, &a) && !a);
  CHECK(!small->Alloc(0x40001000, 4096, kBoth, kReadWrite, false, &a));

  // A region freed inside another is not free twice when that one goes.
  CHECK(small->AllocFixed(0x10000000, 0x8000, 4096, kBoth, kReadWrite));
  CHECK(small->AllocFixed(0x10002000, 0x2000, 4096, kBoth, kReadWrite));
  CHECK(small->Release(0x10002000));
  CHECK(small->Release(0x10000000, &size) && size == 0x8000);
  CHECK(small->unreserved_page_count() == small_free);
  CHECK(small->IsRangeUnallocated(0x10000000, 0x8000));

  // A physical allocation is as large as it was asked for, whatever its
  // alignment: rounded up to that too, it took over the pages after it.
  xe::BaseHeap* physical = memory.LookupHeapByType(true, 4096);
  const uint32_t physical_free = physical->unreserved_page_count();
  const uint32_t low = physical->heap_base() + 0x4000000, high = low + 0xFFFFF;
  CHECK(physical->AllocRange(low, high, 0x1000, 0x10000, kBoth, kReadWrite, false, &a));
  CHECK(physical->AllocRange(a, high, 0x1000, 0x1000, kBoth, kReadWrite, false, &b));
  CHECK(b == a + 0x1000);
  CHECK(physical->AllocRange(low, high, 0x1000, 0x10000, kBoth, kReadWrite, false, &c));
  CHECK(physical->QuerySize(a, &size) && size == 0x1000);
  CHECK(physical->Release(a));
  CHECK(physical->AllocRange(low, high, 0x1000, 0x10000, kBoth, kReadWrite, false, &a));
  CHECK(b == a + 0x1000);
  CHECK(physical->QuerySize(b, &size) && size == 0x1000);
  CHECK(physical->Release(a) && physical->Release(b) && physical->Release(c));
  CHECK(physical->unreserved_page_count() == physical_free);

  std::puts("PASS: frees of nothing and of no page, ranges past a heap's end, regions within regions, physical sizes kept apart from alignments");
  return 0;
}
