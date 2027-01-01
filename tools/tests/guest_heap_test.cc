/* What a title can ask of the guest memory heaps, on the real ones. No GPU,
 * guest code or frontend. */
#include "xenia/memory.h"
#include "xenia/base/logging.h"
#include "xenia/base/mutex.h"
#include "xenia/base/profiling.h"
#include <cstdio>
#include <cstdlib>
#include <thread>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %u: %s\n", unsigned(__LINE__), #x); std::abort(); } } while (0)

static const uint32_t kBoth = xe::kMemoryAllocationReserve | xe::kMemoryAllocationCommit;
static const uint32_t kReadWrite = xe::kMemoryProtectRead | xe::kMemoryProtectWrite;

struct Provided {
  xe::Memory::PhysicalAccess first;
  uint32_t calls, start, length;
  bool free;
};

// Whether another thread can take the global lock during the first call.
static void OnAccess(void* context, uint32_t start, uint32_t length, xe::Memory::PhysicalAccess access) {
  auto* provided = static_cast<Provided*>(context);
  if (provided->calls++) return;
  provided->first = access;
  provided->start = start;
  provided->length = length;
  std::thread([provided] {
    auto& mutex = xe::global_critical_region::mutex();
    provided->free = mutex.try_lock();
    if (provided->free) mutex.unlock();
  }).join();
}

// What waits for the GPU there stalls only who asked, not every thread that
// needs the lock.
static void TestProvided(xe::Memory& memory) {
  xe::BaseHeap* heap = memory.LookupHeapByType(true, 65536);
  uint32_t address, physical;
  CHECK(heap->Alloc(0x40000, 65536, kBoth, kReadWrite, false, &address));
  physical = memory.GetPhysicalAddress(address);
  Provided provided = {};
  void* const callback = memory.RegisterPhysicalMemoryReadCallback(OnAccess, &provided);
  memory.EnablePhysicalMemoryAccessCallbacks(physical + 0x10000, 0x10000, true, true);
  CHECK(heap->Protect(address, 0x40000, kReadWrite));
  CHECK(provided.calls && provided.free && provided.first == xe::Memory::PhysicalAccess::kWrite);
  CHECK(provided.start <= physical + 0x10000 && provided.start + provided.length >= physical + 0x20000);
  CHECK(provided.length < 0x40000);
  // It can be written and is waited for no more.
  *memory.TranslateVirtual<volatile uint32_t*>(address + 0x10000) = 1;
  provided = {};
  CHECK(heap->Protect(address, 0x40000, kReadWrite) && !provided.calls);
  // To be read only, nothing has to be there.
  memory.EnablePhysicalMemoryAccessCallbacks(physical, 0x10000, true, true);
  CHECK(heap->Protect(address, 0x40000, xe::kMemoryProtectRead) && !provided.calls);
  CHECK(heap->Protect(address, 0x40000, kReadWrite) && provided.free);
  // Nor for a range that goes.
  provided = {};
  memory.EnablePhysicalMemoryAccessCallbacks(physical, 0x10000, true, true);
  CHECK(heap->Release(address));
  CHECK(provided.first == xe::Memory::PhysicalAccess::kDiscard);
  memory.UnregisterPhysicalMemoryReadCallback(callback);
}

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

  TestProvided(memory);

  std::puts("PASS: frees of nothing and of no page, ranges past a heap's end, regions within regions, physical sizes kept apart from alignments, waits for the GPU without the lock");
  return 0;
}
