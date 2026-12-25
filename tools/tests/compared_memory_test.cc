// SharedMemory over real guest memory and real faults, without a GPU: what a
// draw reads is what the title wrote, however the pages are looked after, and a
// page somebody watches is protected again.
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "xenia/base/memory.h"
#include "xenia/gpu/shared_memory.h"
#include "xenia/memory.h"

#define CHECK(x)                                              \
  do {                                                        \
    if (!(x)) {                                               \
      std::printf("FAIL: %s:%d %s\n", __FILE__, __LINE__, #x); \
      return 1;                                               \
    }                                                         \
  } while (0)

namespace {

class TestSharedMemory final : public xe::gpu::SharedMemory {
 public:
  explicit TestSharedMemory(xe::Memory& memory)
      : SharedMemory(memory), gpu(kBufferSize) {
    ready = InitializeCommon();
  }
  ~TestSharedMemory() override { ShutdownCommon(); }
  uint32_t page_size() const { return uint32_t(1) << page_size_log2(); }

  bool ready = false;
  bool fail = false;
  unsigned uploaded_pages = 0;
  std::vector<uint8_t> gpu;

 private:
  bool UploadRanges(xe_upload_range* ranges, uint32_t count) override {
    if (fail) {
      return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t start = ranges[i].first << page_size_log2();
      const uint32_t length = ranges[i].second << page_size_log2();
      MakeRangeValid(start, length, false);
      std::memcpy(gpu.data() + start,
                  memory().TranslatePhysical<const uint8_t*>(start), length);
      uploaded_pages += ranges[i].second;
    }
    return true;
  }
};

void Hit(const xe::global_unique_lock_type&, void* context, void*, uint64_t,
         bool) {
  ++*static_cast<unsigned*>(context);
}

int Run() {
  auto memory = std::make_unique<xe::Memory>();
  CHECK(memory->Initialize());
  TestSharedMemory shared(*memory);
  CHECK(shared.ready);
  const uint32_t page = shared.page_size();
  constexpr uint32_t kPages = 8;
  const uint32_t address = memory->SystemHeapAlloc(
      kPages * page, page, xe::kSystemHeapPhysical);
  CHECK(address);
  const uint32_t physical = memory->GetPhysicalAddress(address);
  volatile uint8_t* const title = memory->TranslateVirtual<uint8_t*>(address);

  uint32_t batch = 0, frame = 0;
  // Whether a write to the page would fault.
  auto is_protected = [&](uint32_t index) {
    size_t length = page;
    xe::memory::PageAccess access;
    return !xe::memory::QueryProtect(
               const_cast<uint8_t*>(title) + index * page, length, access) ||
           access != xe::memory::PageAccess::kReadWrite;
  };
  auto draw = [&](uint32_t first, uint32_t count) {
    const uint32_t start = physical + first * page, length = count * page;
    shared.SetGuestWriteBatch(batch, frame);
    return shared.RequestUnwatchedRange(start, length) &&
           !std::memcmp(shared.gpu.data() + start,
                        const_cast<uint8_t*>(title) + first * page, length);
  };

  // Filled every frame. At first through faults, then without.
  for (; frame < 40; ++frame) {
    for (uint32_t i = 0; i < 4; ++i) {
      title[i * page + frame] = uint8_t(frame + i + 1);
      ++batch;
      CHECK(draw(i, 1));
      CHECK(draw(i, 1));
    }
    CHECK(draw(4, 4));
  }
  for (uint32_t i = 0; i < 4; ++i) {
    CHECK(!is_protected(i));
    CHECK(!shared.IsRangeValid(physical + i * page, page));
  }
  CHECK(is_protected(6));

  // Nothing written, nothing uploaded; and once for each page written.
  shared.uploaded_pages = 0;
  ++batch;
  CHECK(draw(0, 4) && !shared.uploaded_pages);
  title[2 * page + 77] ^= 0xFF;
  ++batch;
  CHECK(draw(0, 4) && shared.uploaded_pages == 1);

  // A texture there: it has to hear of the next write.
  unsigned hits = 0;
  CHECK(shared.RequestRange(physical + page, page));
  CHECK(shared.IsRangeValid(physical + page, page) && is_protected(1));
  {
    auto lock = xe::global_critical_region::Acquire();
    CHECK(shared.WatchMemoryRange(physical + page, page, Hit, &hits, nullptr,
                                  0));
  }
  title[page + 5] ^= 0xFF;
  CHECK(hits == 1);
  ++batch;
  CHECK(draw(0, 4));

  // What the GPU writes is not to be taken for the title's.
  shared.RangeWrittenByGpu(physical + 3 * page, page);
  CHECK(shared.IsRangeValid(physical + 3 * page, page) && is_protected(3));
  title[3 * page] ^= 0xFF;
  ++batch;
  CHECK(draw(3, 1));

  // An upload that failed is made up for.
  for (uint32_t i = 0; i < 6; ++i, ++frame) {
    title[i] ^= 0xFF;
    ++batch;
    CHECK(draw(0, 1));
  }
  title[9] ^= 0xFF;
  ++batch;
  shared.fail = true;
  shared.SetGuestWriteBatch(batch, frame);
  CHECK(!shared.RequestUnwatchedRange(physical, page));
  shared.fail = false;
  CHECK(draw(0, 1));

  // All of the GPU's memory gone.
  shared.InvalidateAllPages();
  std::fill(shared.gpu.begin() + physical,
            shared.gpu.begin() + physical + kPages * page, uint8_t(0xEE));
  CHECK(draw(0, kPages));

  // No longer written: protected again, and not looked at any more.
  for (uint32_t i = 0; i < 60; ++i, ++frame) {
    ++batch;
    CHECK(draw(0, 4));
  }
  for (uint32_t i = 0; i < 4; ++i) {
    CHECK(is_protected(i));
  }
  title[0] ^= 0xFF;
  ++batch;
  CHECK(draw(0, 4));

  // A title that says it is about to write, where it can: a watch fires and its
  // page is writable, and nobody asks the host about the others.
  xe::BaseHeap* const heap = memory->LookupHeap(address);
  auto* const alias = memory->TranslatePhysical<uint8_t*>(physical);
  for (uint32_t i = 0; i < 2 * XE_COMPARED_QUIET; ++i, ++frame) {
    ++batch;
    CHECK(draw(0, kPages));
  }
  CHECK(is_protected(1) && is_protected(2));
  hits = 0;
  {
    auto lock = xe::global_critical_region::Acquire();
    CHECK(shared.WatchMemoryRange(physical + page, page, Hit, &hits, nullptr,
                                  0));
  }
  CHECK(xe::memory::Protect(alias + page, page,
                            xe::memory::PageAccess::kReadOnly));
  const uint32_t read_write = xe::kMemoryProtectRead | xe::kMemoryProtectWrite;
  uint32_t old_protect = 0;
  CHECK(heap->Protect(address + page, page, read_write));
  CHECK(hits == 1 && !is_protected(1) && is_protected(2));
  CHECK(!shared.IsRangeValid(physical + page, page));
  {
    size_t length = page;
    xe::memory::PageAccess access;
    CHECK(xe::memory::QueryProtect(alias + page, length, access));
    CHECK(access == xe::memory::PageAccess::kReadOnly);
  }
  CHECK(xe::memory::Protect(alias + page, page,
                            xe::memory::PageAccess::kReadWrite));
  title[page + 9] ^= 0xFF;
  ++batch;
  CHECK(draw(1, 1));
  // And a change is one.
  CHECK(heap->Protect(address + page, page, xe::kMemoryProtectRead));
  CHECK(is_protected(1));
  CHECK(heap->Protect(address + page, page, read_write, &old_protect));
  CHECK(!is_protected(1) && old_protect == xe::kMemoryProtectRead);
  title[page + 9] ^= 0xFF;
  ++batch;
  CHECK(draw(1, 1));

  // Freed by the title, and asked for all the same.
  for (uint32_t i = 0; i < 8; ++i, ++frame) {
    title[i] ^= 0xFF;
    ++batch;
    CHECK(draw(0, 1));
  }
  memory->SystemHeapFree(address);
  shared.fail = true;  // as the renderers do with memory that is not there
  ++batch;
  shared.SetGuestWriteBatch(batch, frame);
  shared.RequestUnwatchedRange(physical, page);
  return 0;
}

}  // namespace

int main() {
  const int result = Run();
  if (!result) {
    std::puts("compared memory: PASS");
  }
  std::fflush(stdout);
  return result;
}
