/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/gpu/shared_memory.h"

#include "xenia/base/assert.h"
#include "xenia/base/logging.h"
#include "xenia/base/profiling.h"
#include "xenia/base/xxhash.h"

namespace xe {
namespace gpu {

SharedMemory::SharedMemory(Memory& memory) : memory_(memory) {
  page_size_log2_ = xe::log2_ceil(uint32_t(xe::memory::page_size()));
}

SharedMemory::~SharedMemory() { ShutdownCommon(); }

bool SharedMemory::InitializeCommon() {
  // The existing 32 dirty chunks each cover 64 validity words (4 KiB minimum
  // host pages for the 512 MiB guest aperture). Reject unsupported geometry.
  if (page_size_log2_ < 12 || page_size_log2_ > kBufferSizeLog2 ||
      !xe_upload_scan_init(&upload_ranges_, kBufferSize >> page_size_log2_)) {
    return false;
  }
  // Without memory for it every page is protected.
  if (!xe_upload_scan_init(&compared_ranges_, kBufferSize >> page_size_log2_) ||
      !xe_compared_pages_init(&compared_pages_, kBufferSize >> page_size_log2_,
                              page_size_log2_)) {
    XELOGW("SharedMemory: No memory to compare pages in");
  }
  if (!xe_memory_watch_init(&watches_, page_size_log2_)) {
    XELOGE("SharedMemory: No memory to watch pages with");
    return false;
  }
  size_t num_system_page_flags_entries =
      ((kBufferSize >> page_size_log2_) + 63) / 64;
  num_system_page_flags_ = static_cast<uint32_t>(num_system_page_flags_entries);

  // Two flag arrays (valid, valid_and_gpu_written), 8 bytes per 64-page entry.
  uint64_t* system_page_flags_base = (uint64_t*)memory::AllocFixed(
      nullptr, num_system_page_flags_ * 2 * sizeof(uint64_t),
      memory::AllocationType::kReserveCommit, memory::PageAccess::kReadWrite);

  if (!system_page_flags_base) {
    XELOGE("SharedMemory: Failed to allocate system page flags");
    return false;
  }

  system_page_flags_valid_ = (xe_page_valid_word*)system_page_flags_base;
  system_page_flags_valid_and_gpu_written_ =
      system_page_flags_base + num_system_page_flags_;

  xe_page_valid_clear(system_page_flags_valid_, num_system_page_flags_);
  memset(system_page_flags_valid_and_gpu_written_, 0,
         8 * num_system_page_flags_entries);

  memory_invalidation_callback_handle_ =
      memory_.RegisterPhysicalMemoryInvalidationCallback(
          MemoryInvalidationCallbackThunk, this);
  return true;
}

void SharedMemory::InitializeSparseHostGpuMemory(uint32_t granularity_log2) {
  assert_true(granularity_log2 <= kBufferSizeLog2);
  assert_true(granularity_log2 >= kHostGpuMemoryOptimalSparseAllocationLog2);
  assert_true(host_gpu_memory_sparse_granularity_log2_ == UINT32_MAX);
  host_gpu_memory_sparse_granularity_log2_ = granularity_log2;
}

void SharedMemory::ShutdownCommon() {
  FireWatches(0, (kBufferSize - 1) >> page_size_log2_, false);
  xe_memory_watch_free(&watches_);

  if (memory_invalidation_callback_handle_ != nullptr) {
    memory_.UnregisterPhysicalMemoryInvalidationCallback(
        memory_invalidation_callback_handle_);
    memory_invalidation_callback_handle_ = nullptr;
  }

  if (host_gpu_memory_sparse_used_bytes_) {
    host_gpu_memory_sparse_used_bytes_ = 0;
    COUNT_profile_set("gpu/shared_memory/host_gpu_memory_sparse_used_mb", 0);
  }
  if (host_gpu_memory_sparse_allocations_) {
    host_gpu_memory_sparse_allocations_ = 0;
    COUNT_profile_set("gpu/shared_memory/host_gpu_memory_sparse_allocations",
                      0);
  }
  std::memset(host_gpu_memory_sparse_allocated_, 0,
              sizeof(host_gpu_memory_sparse_allocated_));
  host_gpu_memory_sparse_granularity_log2_ = UINT32_MAX;

  // One AllocFixed backs both flag arrays; valid_ is its base pointer.
  if (system_page_flags_valid_) {
    memory::DeallocFixed((void*)system_page_flags_valid_, 0,
                         memory::DeallocationType::kRelease);
    system_page_flags_valid_ = nullptr;
  }

  system_page_flags_valid_and_gpu_written_ = nullptr;
  num_system_page_flags_ = 0;
  xe_upload_scan_destroy(&upload_ranges_);
  xe_upload_scan_destroy(&compared_ranges_);
  xe_compared_pages_free(&compared_pages_);
}

void SharedMemory::InvalidateAllPages() {
  auto global_lock = global_critical_region_.Acquire();

  xe_compared_pages_clear(&compared_pages_);

  xe_page_valid_clear(system_page_flags_valid_, num_system_page_flags_);
  if (system_page_flags_valid_and_gpu_written_) {
    std::memset(system_page_flags_valid_and_gpu_written_, 0,
                num_system_page_flags_ * sizeof(uint64_t));
  }

  // Mark all chunks dirty so the next copy refreshes everything.
  dirty_blocks_ = 0xFFFFFFFF;
  gpu_written_data_dirty_ = true;
}

void SharedMemory::ClearCache() {
  xe_compared_pages_clear(&compared_pages_);
  // Keeping GPU-written data, so "invalidated by GPU".
  FireWatches(0, (kBufferSize - 1) >> page_size_log2_, true);
  SetSystemPageBlocksValidWithGpuDataWritten();
}

void SharedMemory::SetSystemPageBlocksValidWithGpuDataWritten() {
  auto global_lock = global_critical_region_.Acquire();

  if (gpu_written_data_dirty_) {
    // Only copy the chunks that changed. Read and reset the dirty bitmap.
    uint32_t dirty_mask = dirty_blocks_;
    dirty_blocks_ = 0;
    gpu_written_data_dirty_ = false;

    uint32_t dirty_count = xe::bit_count(dirty_mask);

    // Past ~50% dirty, refresh the full array without per-chunk bookkeeping.
    // Stores remain atomic because the resident-page fast path is lock-free.
    if (dirty_count == 0 || dirty_count > 16) {
      xe_page_valid_copy(system_page_flags_valid_,
                          system_page_flags_valid_and_gpu_written_,
                          num_system_page_flags_, 0, num_system_page_flags_);
    } else {
      while (dirty_mask) {
        uint32_t block_index;
        xe::bit_scan_forward(dirty_mask, &block_index);
        dirty_mask &= ~(1u << block_index);

        // Each chunk is 64 entries of 8 bytes.
        uint32_t entry_offset = block_index * 64;
        xe_page_valid_copy(system_page_flags_valid_,
                            system_page_flags_valid_and_gpu_written_,
                            num_system_page_flags_, entry_offset, 64);
      }
    }
  }
}

SharedMemory::GlobalWatchHandle SharedMemory::RegisterGlobalWatch(
    GlobalWatchCallback callback, void* callback_context) {
  auto global_lock = global_critical_region_.Acquire();
  for (GlobalWatch& watch : global_watches_) {
    if (!watch.callback) {
      watch.callback = callback;
      watch.callback_context = callback_context;
      return &watch;
    }
  }
  assert_always();
  return nullptr;
}

void SharedMemory::UnregisterGlobalWatch(GlobalWatchHandle handle) {
  auto global_lock = global_critical_region_.Acquire();
  static_cast<GlobalWatch*>(handle)->callback = nullptr;
}

SharedMemory::WatchHandle SharedMemory::WatchMemoryRange(
    uint32_t start, uint32_t length, WatchCallback callback,
    void* callback_context, void* callback_data, uint64_t callback_argument) {
  if (length == 0 || start >= kBufferSize) {
    return nullptr;
  }
  length = std::min(length, kBufferSize - start);
  // chrispy: Not required the global lock is always held by the caller
  // auto global_lock = global_critical_region_.Acquire();
  xe_watch* const watch =
      xe_memory_watch_add(&watches_, start >> page_size_log2_,
                          (start + length - 1) >> page_size_log2_);
  if (watch) {
    watch->callback = reinterpret_cast<void (*)(void)>(callback);
    watch->context = callback_context;
    watch->data = callback_data;
    watch->argument = callback_argument;
  }
  return watch;
}

void SharedMemory::UnwatchMemoryRanges(WatchHandle* first, WatchHandle* second) {
  auto global_lock = global_critical_region_.Acquire();
  xe_watch* const first_watch = static_cast<xe_watch*>(*first);
  xe_watch* const second_watch = static_cast<xe_watch*>(*second);
  *first = nullptr;
  *second = nullptr;
  if (first_watch) xe_memory_watch_remove(&watches_, first_watch);
  if (second_watch && second_watch != first_watch) {
    xe_memory_watch_remove(&watches_, second_watch);
  }
}

void SharedMemory::FireWatches(uint32_t page_first, uint32_t page_last,
                               bool invalidated_by_gpu) {
  uint32_t address_first = page_first << page_size_log2_;
  uint32_t address_last =
      (page_last << page_size_log2_) + ((1 << page_size_log2_) - 1);

  auto global_lock = global_critical_region_.Acquire();

  // Fire global watches.
  for (const GlobalWatch& global_watch : global_watches_) {
    if (global_watch.callback) {
      global_watch.callback(global_lock, global_watch.callback_context,
                            address_first, address_last, invalidated_by_gpu);
    }
  }

  // Fire per-range watches.
  xe_watch_cursor cursor;
  xe_watch watch;
  xe_memory_watch_written(&watches_, page_first, page_last, &cursor);
  while (xe_memory_watch_next(&watches_, &cursor, &watch)) {
    reinterpret_cast<WatchCallback>(watch.callback)(global_lock, watch.context,
                                                    watch.data, watch.argument,
                                                    invalidated_by_gpu);
  }
}

void SharedMemory::RangeWrittenByGpu(uint32_t start, uint32_t length,
                                     bool written_to_buffer) {
  if (length == 0 || start >= kBufferSize) {
    return;
  }
  length = std::min(length, kBufferSize - start);
  uint32_t end = start + length - 1;
  uint32_t page_first = start >> page_size_log2_;
  uint32_t page_last = end >> page_size_log2_;

  // Written by the GPU they have to be protected.
  xe_compared_pages_drop(&compared_pages_, page_first, page_last);

  // Trigger modification callbacks so, for instance, resolved data is loaded to
  // the texture.
  FireWatches(page_first, page_last, true);

  // Mark the range as valid (so pages are not reuploaded until modified by the
  // CPU) and watch it so the CPU can reuse it and this will be caught.
  // written_to_buffer also marks it GPU-authoritative, which must not happen
  // when the write went to guest RAM instead - that would keep the buffer's
  // stale copy across cache clears.
  MakeRangeValid(start, length, written_to_buffer);
}

bool SharedMemory::AllocateSparseHostGpuMemoryRange(
    uint32_t offset_allocations, uint32_t length_allocations) {
  assert_always(
      "Sparse host GPU memory allocation has been initialized, but the "
      "implementation doesn't provide AllocateSparseHostGpuMemoryRange");
  return false;
}

void SharedMemory::MakeRangeValid(uint32_t start, uint32_t length,
                                  bool written_by_gpu) {
  if (length == 0 || start >= kBufferSize) {
    return;
  }
  length = std::min(length, kBufferSize - start);
  uint32_t last = start + length - 1;
  uint32_t page_first = start >> page_size_log2_;
  const uint32_t page_last = last >> page_size_log2_;
  // The compared ones among them are not valid for longer than now.
  while (uint32_t count = xe_compared_pages_others(&compared_pages_,
                                                   &page_first, page_last)) {
    MakePagesValid(page_first, page_first + count - 1, written_by_gpu);
    page_first += count;
  }
}

void SharedMemory::MakePagesValid(uint32_t valid_page_first,
                                  uint32_t valid_page_last,
                                  bool written_by_gpu) {
  uint32_t valid_block_first = valid_page_first >> 6;
  uint32_t valid_block_last = valid_page_last >> 6;

  {
    auto global_lock = global_critical_region_.Acquire();

    for (uint32_t i = valid_block_first; i <= valid_block_last; ++i) {
      uint64_t valid_bits = UINT64_MAX;
      if (i == valid_block_first) {
        valid_bits &= ~((uint64_t(1) << (valid_page_first & 63)) - 1);
      }
      if (i == valid_block_last && (valid_page_last & 63) != 63) {
        valid_bits &= (uint64_t(1) << ((valid_page_last & 63) + 1)) - 1;
      }
      xe_page_valid_or(system_page_flags_valid_ + i, valid_bits);
      if (written_by_gpu) {
        system_page_flags_valid_and_gpu_written_[i] |= valid_bits;
        // Mark the touched chunk dirty so the next copy picks it up.
        gpu_written_data_dirty_ = true;
        dirty_blocks_ |= 1u << (i >> 6);
      } else {
        system_page_flags_valid_and_gpu_written_[i] &= ~valid_bits;
      }
    }
  }

  if (memory_invalidation_callback_handle_) {
    // A page that isn't writable here gets no watch. A later guest
    // protect-to-writable invalidates it unconditionally, so its writes are
    // still caught.
    memory().EnablePhysicalMemoryAccessCallbacks(
        valid_page_first << page_size_log2_,
        (valid_page_last - valid_page_first + 1) << page_size_log2_, true,
        false);
  }
}

bool SharedMemory::RequestRange(uint32_t start, uint32_t length) {
  if (!length) {
    // Some texture or buffer is empty, for example - safe to draw in this case.
    return true;
  }
  if (start > kBufferSize || (kBufferSize - start) < length) {
    return false;
  }

  SCOPE_profile_cpu_f("gpu");

  if (!EnsureHostGpuMemoryAllocated(start, length)) {
    return false;
  }

  uint32_t page_first = start >> page_size_log2_;
  uint32_t page_last = (start + length - 1) >> page_size_log2_;
  // Resident requests avoid the critical region. All live accesses to these
  // hint words are atomic, including bulk refresh/reset writers.
  if (system_page_flags_valid_ && xe_upload_all_valid_unchecked(
          system_page_flags_valid_, page_first, page_last)) {
    return true;
  }
  // Whoever asks here may watch the range, for which it must become valid.
  xe_compared_pages_drop(&compared_pages_, page_first, page_last);
  {
    auto global_lock = global_critical_region_.Acquire();
    if (!xe_upload_scan_collect(&upload_ranges_, system_page_flags_valid_,
                                 page_first, page_last)) return false;
  }
  if (!upload_ranges_.count) {
    return true;
  }
  return UploadRanges(upload_ranges_.data, upload_ranges_.count);
}

bool SharedMemory::RequestUnwatchedRange(uint32_t start, uint32_t length) {
  if (!length) {
    return true;
  }
  if (start > kBufferSize || (kBufferSize - start) < length) {
    return false;
  }
  if (ReadsGuestMemory()) {
    return true;
  }
  if (!compared_pages_.page_count) {
    return RequestRange(start, length);
  }

  SCOPE_profile_cpu_f("gpu");

  if (!EnsureHostGpuMemoryAllocated(start, length)) {
    return false;
  }

  const uint32_t page_first = start >> page_size_log2_;
  const uint32_t page_last = (start + length - 1) >> page_size_log2_;
  if (xe_upload_all_valid_unchecked(system_page_flags_valid_, page_first,
                                    page_last)) {
    return true;
  }
  {
    auto global_lock = global_critical_region_.Acquire();
    if (!xe_upload_scan_collect(&upload_ranges_, system_page_flags_valid_,
                                page_first, page_last)) {
      return false;
    }
  }
  if (!upload_ranges_.count) {
    return true;
  }
  // Something the title has freed cannot be read. What to do with it is known
  // where it is uploaded.
  if (memory_.GetPhysicalHeap()->QueryRangeAccess(
          page_first << page_size_log2_,
          (page_last << page_size_log2_) +
              ((uint32_t(1) << page_size_log2_) - 1)) ==
      memory::PageAccess::kNoAccess) {
    xe_compared_pages_drop(&compared_pages_, page_first, page_last);
    return UploadRanges(upload_ranges_.data, upload_ranges_.count);
  }
  const uint32_t count = xe_compared_pages_filter(
      &compared_pages_, upload_ranges_.data, upload_ranges_.count,
      memory_.TranslatePhysical<const uint8_t*>(0), guest_write_batch_,
      guest_frame_,
      [](const void* data, size_t size) { return XXH3_64bits(data, size); },
      compared_ranges_.data);
  if (!count) {
    return true;
  }
  if (!UploadRanges(compared_ranges_.data, count)) {
    // Which of them the GPU has now is not known.
    xe_compared_pages_clear(&compared_pages_);
    return false;
  }
  return true;
}

bool SharedMemory::IsRangeValid(uint32_t start, uint32_t length) const {
  if (!length) {
    return true;
  }
  if (start > kBufferSize || (kBufferSize - start) < length) {
    return false;
  }

  const uint32_t page_first = start >> page_size_log2_;
  const uint32_t page_last = (start + length - 1) >> page_size_log2_;
  return system_page_flags_valid_ && xe_upload_all_valid_unchecked(
      system_page_flags_valid_, page_first, page_last);
}

std::pair<uint32_t, uint32_t> SharedMemory::MemoryInvalidationCallbackThunk(
    void* context_ptr, uint32_t physical_address_start, uint32_t length,
    bool exact_range) {
  return reinterpret_cast<SharedMemory*>(context_ptr)
      ->MemoryInvalidationCallback(physical_address_start, length, exact_range);
}

std::pair<uint32_t, uint32_t> SharedMemory::MemoryInvalidationCallback(
    uint32_t physical_address_start, uint32_t length, bool exact_range) {
  if (length == 0 || physical_address_start >= kBufferSize) {
    return std::make_pair(uint32_t(0), UINT32_MAX);
  }
  length = std::min(length, kBufferSize - physical_address_start);
  uint32_t physical_address_last = physical_address_start + (length - 1);

  uint32_t page_first = physical_address_start >> page_size_log2_;
  uint32_t page_last = physical_address_last >> page_size_log2_;
  uint32_t block_first = page_first >> 6;
  uint32_t block_last = page_last >> 6;

  auto global_lock = global_critical_region_.Acquire();

  if (!exact_range) {
    // Check if a somewhat wider range (up to 256 KB with 4 KB pages) can be
    // invalidated - if no GPU-written data nearby that was not intended to be
    // invalidated since it's not in sync with CPU memory and can't be
    // reuploaded. It's a lot cheaper to upload some excess data than to catch
    // access violations - with 4 KB callbacks, 58410824 (being a
    // software-rendered game) runs at 4 FPS on Intel Core i7-3770, with 64 KB,
    // the CPU game code takes 3 ms to run per frame, but with 256 KB, it's
    // 0.7 ms.
    if (page_first & 63) {
      uint64_t gpu_written_start =
          system_page_flags_valid_and_gpu_written_[block_first];
      gpu_written_start &= (uint64_t(1) << (page_first & 63)) - 1;
      page_first =
          (page_first & ~uint32_t(63)) + (64 - xe::lzcnt(gpu_written_start));
    }
    if ((page_last & 63) != 63) {
      uint64_t gpu_written_end =
          system_page_flags_valid_and_gpu_written_[block_last];
      gpu_written_end &= ~((uint64_t(1) << ((page_last & 63) + 1)) - 1);
      page_last = (page_last & ~uint32_t(63)) +
                  (std::max(xe::tzcnt(gpu_written_end), uint8_t(1)) - 1);
    }
  }

  uint32_t dirty_blocks_mask = 0;
  for (uint32_t i = block_first; i <= block_last; ++i) {
    uint64_t invalidate_bits = UINT64_MAX;
    if (i == block_first) {
      invalidate_bits &= ~((uint64_t(1) << (page_first & 63)) - 1);
    }
    if (i == block_last && (page_last & 63) != 63) {
      invalidate_bits &= (uint64_t(1) << ((page_last & 63) + 1)) - 1;
    }
    xe_page_valid_and(system_page_flags_valid_ + i, ~invalidate_bits);
    system_page_flags_valid_and_gpu_written_[i] &= ~invalidate_bits;
    // Track which chunks changed for partial copying.
    dirty_blocks_mask |= (1u << (i >> 6));
  }

  // GPU-written flags changed due to CPU invalidation.
  gpu_written_data_dirty_ = true;
  dirty_blocks_ |= dirty_blocks_mask;

  FireWatches(page_first, page_last, false);

  return std::make_pair(page_first << page_size_log2_,
                        (page_last - page_first + 1) << page_size_log2_);
}

bool SharedMemory::EnsureHostGpuMemoryAllocated(uint32_t start,
                                                uint32_t length) {
  const uint32_t granularity_log2 = host_gpu_memory_sparse_granularity_log2_;
  if (granularity_log2 == UINT32_MAX || !length) {
    return true;
  }
  if (start > kBufferSize || kBufferSize - start < length) {
    return false;
  }
  const auto is_allocated = [this](uint32_t index) {
    return (host_gpu_memory_sparse_allocated_[index >> 6] >> (index & 63)) & 1;
  };
  // Whole host pages are uploaded.
  uint32_t allocation =
      start >> page_size_log2_ << page_size_log2_ >> granularity_log2;
  const uint32_t allocation_last =
      ((start + length - 1) | ((uint32_t(1) << page_size_log2_) - 1)) >>
      granularity_log2;
  while (allocation <= allocation_last) {
    if (is_allocated(allocation)) {
      ++allocation;
      continue;
    }
    uint32_t end = allocation + 1;
    while (end <= allocation_last && !is_allocated(end)) {
      ++end;
    }
    if (!AllocateSparseHostGpuMemoryRange(allocation, end - allocation)) {
      return false;
    }
    host_gpu_memory_sparse_used_bytes_ += (end - allocation)
                                          << granularity_log2;
    for (; allocation < end; ++allocation) {
      host_gpu_memory_sparse_allocated_[allocation >> 6] |=
          uint64_t(1) << (allocation & 63);
    }
    ++host_gpu_memory_sparse_allocations_;
    COUNT_profile_set("gpu/shared_memory/host_gpu_memory_sparse_allocations",
                      host_gpu_memory_sparse_allocations_);
    COUNT_profile_set(
        "gpu/shared_memory/host_gpu_memory_sparse_used_mb",
        (host_gpu_memory_sparse_used_bytes_ + ((1 << 20) - 1)) >> 20);
  }
  return true;
}

}  // namespace gpu
}  // namespace xe
