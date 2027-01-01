/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Delivers resolve output into guest RAM when the CPU accesses it, shared by
// the D3D12 and Vulkan command processors. A resolve leaves its output in the
// shared memory buffer, where the GPU reads it, and arms a read watch over its
// destination. The first CPU access of a watched page copies the output of the
// resolve that last wrote it into guest RAM, from the faulting thread, before
// the access proceeds.
//
// Like command_processor_memexport.inc, this is #included into each backend's
// class body so each gets its own inlinable copy with no inheritance or virtual
// dispatch. The include site must already provide SharedMemory, the base
// memory_ (Memory*), texture_cache_, xenia/memory.h (VirtualHeap,
// IsWritableProtect), xenia/base/assert.h, xenia/base/logging.h,
// xenia/gpu/draw_util.h, xenia/gpu/registers.h, the C89
// core_resolve_recent.h/
// core_resolve_provide.h/core_resolve_staged.h declarations,
// and <algorithm> <cstring> <memory>. No include guard: injected into a class
// body.
//
// The GPU thread says which resolve wrote what and never waits for a reader,
// but for a draw that writes guest RAM itself. Any number of readers copy at
// once, each the pages it has claimed, and wait for the GPU with nothing held
// that another needs for other pages.
//
// It must also define, before including this:
//   using OwnProcessor = <the class>
//   bool EndResolveSubmission()
//     Submits what has been recorded, without waiting for it.
// And call OnResolveSubmissionEnded on the GPU thread whenever a submission is
// handed to the GPU, and SubmitRequestedResolve once IssueCopy is done.
//   uint64_t GetResolveSubmittedThrough() const
//     The last submission handed to the GPU, from any thread.
//   bool FaultCopyResolveToGuestRam(
//       const xe_resolve_copy_plan& ranges, uint32_t slot)
//     Copies ranges of the shared memory buffer into guest RAM from the
//     faulting thread and waits for it. Without the guest RAM host buffer the
//     copy lands in a CPU-readable buffer, for CopyPackedRangesToGuestRam. With
//     zero-copy the resolve wrote guest RAM itself, so it only waits. Called
//     with the pages claimed, so it may neither take the global lock nor need
//     the GPU thread. What it needs besides is there XE_CLAIM_SLOTS times, and
//     |slot| is the caller's for as long.
//   bool RecordStagedResolve(const xe_resolve_staged_copy& staged)
//     On the GPU thread, records the copy of a resolve's output from the shared
//     memory buffer into the staged buffer, or with zero-copy what makes its
//     writes visible to the CPU, in the current submission. False when it has
//     no staged buffer or cannot be waited for.
//   const uint8_t* AwaitStagedResolve(const xe_resolve_staged_copy& staged)
//     From any thread that has borrowed the copy: waits for its submission, and
//     only for that. The mapped staged buffer, or null when it cannot be waited
//     for. Any address will do with zero-copy.
//   bool CanStageResolves() const
//     Whether RecordStagedResolve can work at all. Not without the host buffer,
//     as exports then write the shared memory buffer, over output they do not
//     have copied to guest RAM before.
//   bool ResolveFaultCopyUsesStaging() const
//     Whether the native destination is packed readback staging.
//   bool EnsureMemexportRangeInDeviceBuffer(uint32_t base, uint32_t size)
//     Copies memexport output in the host buffer into the shared memory buffer.
// And include command_processor_readback_staging.inc.

using ResolveOwner = xe_resolve_owner_state;

// How much of a guest range is committed and writable, so copying GPU output
// back into it is safe. Writing past that corrupts memory the guest never
// committed.
uint32_t WritableGuestRangeLength(uint32_t address, uint32_t length) const {
  VirtualHeap* physical_heap = memory_->GetPhysicalHeap();
  if (!physical_heap || !length) {
    return 0;
  }
  HeapAllocationInfo alloc_info;
  // The region is counted in whole pages from the one the address is in, and
  // only as far as the range, not to the end of a region that may be a large
  // pool, as this runs for every resolve.
  uint32_t page_offset = address & (physical_heap->page_size() - 1);
  if (!physical_heap->QueryRegionInfo(address, &alloc_info,
                                      length + page_offset) ||
      !(alloc_info.state & kMemoryAllocationCommit) ||
      !IsWritableProtect(alloc_info.protect)) {
    return 0;
  }
  uint64_t region_end =
      uint64_t(address - page_offset) + alloc_info.region_size;
  if (uint64_t(address) >= region_end) {
    return 0;
  }
  return uint32_t(std::min(uint64_t(length), region_end - uint64_t(address)));
}

// Whether a resolve's whole destination is writable - it is copied back whole
// or not at all. An empty range still has to name writable memory.
bool IsResolveDestinationResident(uint32_t address, uint32_t length) const {
  return length ? WritableGuestRangeLength(address, length) == length
                : WritableGuestRangeLength(address, 1) != 0;
}

// From the read callback on the faulting thread, with or without the global
// lock: records which resolves' output the CPU read, for the next resolve of
// the same destinations, and provides it.
void MarkResolvePagesRead(uint32_t physical_address, uint32_t length) {
  const xe_resolve_provider provider = ResolveProvider();
  xe_resolve_note_read(&provider, physical_address, length);
  ProvideResolveOutput(physical_address, length, false);
}

// Before a write drops the read watch: the write has to land over what the GPU
// wrote there, not under it.
void PrepareResolvePagesForWrite(uint32_t address, uint32_t length) {
  ProvideResolveOutput(address, length, true);
}

// Before recording a draw that writes guest RAM directly, so a later fault copy
// of older resolve output can't land over it. May wait for the GPU.
void ProvideResolveOutputForGpuWrite(uint32_t address, uint32_t length) {
  if (!resolve_pages_.owners || !length ||
      address >= SharedMemory::kBufferSize) {
    return;
  }
  length = std::min(length, SharedMemory::kBufferSize - address);
  // Only submitted resolves can be copied.
  if (resolve_unsubmitted_owner_ &&
      HasUnsubmittedResolveOutput(address, length)) {
    EndResolveSubmission();
  }
  ProvideResolveOutput(address, length, false);
}

// Whether an unsubmitted resolve owns uncopied output in these pages.
bool HasUnsubmittedResolveOutput(uint32_t address, uint32_t length) {
  uint32_t first_page, last_page;
  if (!resolve_pages_.owners ||
      !xe_resolve_page_window(address, length, &first_page, &last_page)) {
    return false;
  }
  uint64_t submitted = GetResolveSubmittedThrough();
  uint64_t last_owner_key = 0;
  for (uint32_t page = first_page; page <= last_page; ++page) {
    uint64_t owner_key =
        xe_resolve_owner_load(&resolve_pages_, page);
    if (!owner_key || owner_key == last_owner_key) {
      continue;
    }
    last_owner_key = owner_key;
    const ResolveOwner* owner = xe_resolve_owners_find(&resolve_owners_, owner_key);
    if (!owner) continue;
    const uint64_t state = xe_resolve_state_load(owner);
    if (xe_resolve_uncopied(state) &&
        xe_resolve_state_submission(state) > submitted) {
      return true;
    }
  }
  return false;
}

// When the host is about to make these pages' contents irrelevant, or already
// has: nothing a resolve wrote there needs copying, and later accesses are of
// something else.
void DiscardResolvePages(uint32_t address, uint32_t length) {
  const xe_resolve_provider provider = ResolveProvider();
  xe_resolve_discard(&provider, address, length);
}

// Copies into guest RAM the output of the resolves owning these pages that
// nothing has copied yet, so the access sees what the GPU wrote. Only the pages
// each resolve still owns, as the CPU may have written pages a later resolve
// took over since. The resolve has to be submitted already, as a fault can't
// make the GPU thread submit without deadlocking, as it may hold the global
// lock, so a read racing its submission gets the previous contents, as it would
// on the console, and the watch this access used up is armed again once it is.
// A write the copy can't precede lands in guest RAM, so
// the later copy of an edge page it hit takes only the resolve's own bytes.
void ProvideResolveOutput(uint32_t address, uint32_t length, bool write) {
  const xe_resolve_provider provider = ResolveProvider();
  xe_resolve_provide(&provider, address, length, write);
}

xe_resolve_provider ResolveProvider() {
  xe_resolve_provider provider;
  provider.pages = &resolve_pages_;
  provider.owners = &resolve_owners_;
  provider.rearm = &resolve_rearm_;
  provider.claims = &resolve_claims_;
  provider.context = this;
  provider.packed = ResolveFaultCopyUsesStaging();
  provider.submitted = [](void* context) -> uint64_t {
    return static_cast<OwnProcessor*>(context)->GetResolveSubmittedThrough();
  };
  provider.copy = [](void* context, uint64_t key, uint64_t submission,
                     const xe_resolve_copy_plan* ranges, uint32_t slot) -> int {
    return static_cast<OwnProcessor*>(context)->CopyResolveToGuestRam(
        key, submission, *ranges, slot);
  };
  return provider;
}

// With the pages claimed, from where the output is there soonest.
bool CopyResolveToGuestRam(uint64_t resolve_key, uint64_t submission,
                           const xe_resolve_copy_plan& ranges, uint32_t slot) {
  if (const xe_resolve_staged_copy* staged =
          xe_resolve_staged_borrow(&resolve_staged_, resolve_key, submission)) {
    const bool copied = CopyStagedResolveToGuestRam(*staged, ranges);
    xe_resolve_staged_return(&resolve_staged_, staged);
    if (copied) {
      return true;
    }
  }
  return FaultCopyResolveToGuestRam(ranges, slot);
}

// Copies ranges packed back to back in source into guest RAM, through the
// physical view, which the read watch does not protect.
void CopyPackedRangesToGuestRam(
    const void* source,
    const xe_resolve_copy_plan& ranges) {
  const uint8_t* source_bytes = static_cast<const uint8_t*>(source);
  xe_resolve_copy_cursor cursor = xe_resolve_cursor_make(&ranges);
  xe_memexport_run range;
  while (xe_resolve_next(&cursor, &range)) {
    std::memcpy(memory_->TranslatePhysical(range.base), source_bytes, range.size);
    source_bytes += range.size;
  }
}

// With the pages claimed, waits for the staged output only.
bool CopyStagedResolveToGuestRam(const xe_resolve_staged_copy& staged,
                                 const xe_resolve_copy_plan& ranges) {
  xe_resolve_copy_cursor cursor = xe_resolve_cursor_make(&ranges);
  xe_memexport_run range;
  uint32_t offset;
  while (staged.size && xe_resolve_next(&cursor, &range)) {
    if (!xe_resolve_staged_at(&staged, range.base, range.size, &offset)) {
      return false;
    }
  }
  const uint8_t* source = ranges.count ? AwaitStagedResolve(staged) : nullptr;
  if (!source) {
    return false;
  }
  cursor = xe_resolve_cursor_make(&ranges);
  while (staged.size && xe_resolve_next(&cursor, &range)) {
    xe_resolve_staged_at(&staged, range.base, range.size, &offset);
    std::memcpy(memory_->TranslatePhysical(range.base), source + offset,
                range.size);
  }
  return true;
}

// On the GPU thread, after a resolve the CPU will likely read is published.
// Readers leave it alone until its submission is handed to the GPU.
void StageResolveOutput(uint64_t resolve_key, uint32_t address,
                        uint32_t length, bool zero_copy) {
  if (!CanStageResolves()) {
    return;
  }
  const xe_resolve_staged_copy* place = xe_resolve_staged_place(
      &resolve_staged_, resolve_key, GetCurrentSubmission(),
      GetCompletedSubmission(), address, length, !zero_copy);
  if (place && !RecordStagedResolve(*place)) {
    xe_resolve_staged_drop(&resolve_staged_, resolve_key);
  }
}

// Records a resolve of [address, length), already recorded into the current
// submission, for ProvideResolveOutput. is_scaled means its output is not in
// the shared memory buffer, so it can't be copied.
void NoteResolveForReadback(uint32_t address, uint32_t length, bool is_scaled) {
  if (!length || address >= SharedMemory::kBufferSize) return;
  length = std::min(length, SharedMemory::kBufferSize - address);
  if (!is_scaled) {
    DropStagedMemexportOutput(address, length);
    // Before this resolve takes the pages over.
    uint32_t first_page_base = address & ~uint32_t(4095);
    uint32_t end = address + length;
    uint32_t last_page_end = (end + 4095) & ~uint32_t(4095);
    bool first_pulled = PullMemexportEdgeBytes(first_page_base, address);
    bool last_pulled = PullMemexportEdgeBytes(end, last_page_end);
    // Pulled pages are current in the shared memory buffer, not the host one.
    if (first_pulled) {
      ClearMemexportPages(first_page_base, 4096);
    }
    if (last_pulled) {
      ClearMemexportPages(last_page_end - 4096, 4096);
    }
  }
  uint64_t resolve_key = MakeReadbackResolveKey(address, length);
  xe_resolve_staged_drop(&resolve_staged_, resolve_key);
  const xe_resolve_provider provider = ResolveProvider();
  const int recorded =
      xe_resolve_record(&provider, address, length, GetCurrentSubmission(),
                        resolve_frame_index_, !is_scaled);
  assert_true(recorded >= 0);
  if (recorded < 0) return;
  // Only pages no later resolve has overwritten count, so a read of a smaller
  // resolve landing inside it is not a read of it.
  const bool read_before = recorded != 0;
  // The watch is one-shot, so it is re-armed on every resolve. Only once the
  // owner is published: a fault still on the previous arm would otherwise see
  // the previous output as copied and drop the watch.
  memory_->EnablePhysicalMemoryAccessCallbacks(address, length, false, true);
  if (is_scaled) {
    return;
  }
  resolve_unsubmitted_owner_ = true;
  // A destination the CPU has read recently will likely be read again, and
  // possibly before the next guest sync point submits it, so it is submitted as
  // soon as IssueCopy is done, outside its debug marker scope.
  if (ResolveReadRecently(resolve_key, read_before)) {
    // Only where the last output was read: a copy nobody reads is a loss.
    if (read_before) {
      StageResolveOutput(resolve_key, address, length,
                         shared_memory_->is_zero_copy());
    }
    resolve_submit_requested_ = true;
  }
}

// A fault copy takes whole pages from the shared memory buffer, so export
// output in the host buffer sharing a resolve's edge page is copied there
// first, unless an uncopied resolve owns the page and that buffer is current.
// Returns whether it copied.
bool PullMemexportEdgeBytes(uint32_t start, uint32_t end) {
  if (start >= end || !IsMemexportRange(start, end - start)) {
    return false;
  }
  if (resolve_pages_.owners) {
    uint64_t owner_key =
        xe_resolve_owner_load(&resolve_pages_, start >> 12);
    if (owner_key) {
      const ResolveOwner* owner = xe_resolve_owners_find(&resolve_owners_, owner_key);
      if (owner && xe_resolve_uncopied(xe_resolve_state_load(owner))) {
        return false;
      }
    }
  }
  return EnsureMemexportRangeInDeviceBuffer(start, end - start);
}

// On the GPU thread, once IssueCopy is done.
void SubmitRequestedResolve() {
  if (!resolve_submit_requested_) {
    return;
  }
  resolve_submit_requested_ = false;
  EndResolveSubmission();
}

// On the GPU thread when a submission has been handed to the GPU: resolves
// recorded into it can now be copied from a fault, so the watches reads racing
// them used up are armed again.
void OnResolveSubmissionEnded() {
  resolve_unsubmitted_owner_ = false;
  retro_atomic_thread_fence_seq_cst();
  xe_memexport_cursor cursor;
  if (!xe_resolve_rearm_begin(&resolve_rearm_, &cursor)) {
    return;
  }
  xe_memexport_run range;
  while (xe_memexport_next(&cursor, &range)) {
    memory_->EnablePhysicalMemoryAccessCallbacks(range.base, range.size,
                                                 false, true);
  }
  xe_resolve_rearm_finish(&resolve_rearm_);
}

// Before the guest can learn the GPU got past a resolve, the resolve has to be
// submitted, so ProvideResolveOutput can copy its output from the fault.
void SubmitResolvesForGuestSync() override {
  if (resolve_unsubmitted_owner_) {
    EndResolveSubmission();
  }
}

// Whether the CPU has read this destination's output within the last
// XE_RESOLVE_RECENT_FRAMES. Not only since its last resolve: one resolved twice
// between two reads would have its second output unread by then.
bool ResolveReadRecently(uint64_t resolve_key, bool read_before) {
  return xe_resolve_recent_read(&resolve_read_frames_, resolve_key,
                                resolve_frame_index_, read_before) != 0;
}

// Ends the resolve frame.
void NoteResolveFrame() { ++resolve_frame_index_; }

// What a scaled resolve's readback needs before it can touch the GPU. False
// means it cannot be read back at all, with the reason already logged.
struct ScaledResolveReadbackInfo {
  uint32_t pixel_size_log2;
  uint32_t tile_count;
  // Whole 32x32 tiles only, a partial tail is truncated rather than copying
  // stale bytes to the guest.
  uint32_t readback_length;
  uint32_t scale_x;
  uint32_t scale_y;
  uint64_t scaled_start;
  uint64_t scaled_readback_length;
};
bool GetScaledResolveReadbackInfo(uint32_t address, uint32_t length,
                                  reg::RB_COPY_DEST_INFO copy_dest_info,
                                  ScaledResolveReadbackInfo& info_out) {
  // Texel size from the normalized copy_dest_info, not a re-read of
  // RB_COPY_DEST_INFO, for depth the register can hold a different size.
  uint32_t pixel_size_log2 =
      draw_util::GetResolveDownscalePixelSizeLog2(copy_dest_info);
  if (pixel_size_log2 > 3) {
    // 128bpp, which the downscale shader's tiled addressing reversal cannot
    // handle.
    XELOGGPU(
        "Skipping readback of a resolution-scaled resolve to a 128bpp "
        "destination - not supported by the downscale shader");
    return false;
  }
  // The scaled addressing is periodic per guest group, so the written extent
  // must be group-aligned for the per-tile reversal to be valid.
  uint32_t group_bytes_log2 = pixel_size_log2 <= 2 ? 7 : 6;
  if (address & ((uint32_t(1) << group_bytes_log2) - 1)) {
    XELOGGPU(
        "Skipping readback of a resolution-scaled resolve to 0x{:08X} - the "
        "destination is not aligned to the scaled addressing group size",
        address);
    return false;
  }
  uint32_t tile_size_1x = (32u * 32u) << pixel_size_log2;
  uint32_t tile_count = length / tile_size_1x;
  if (!tile_count) {
    return false;
  }
  uint32_t scale_x = texture_cache_->draw_resolution_scale_x();
  uint32_t scale_y = texture_cache_->draw_resolution_scale_y();
  assert_true(scale_x >= 1 &&
              scale_x <= TextureCache::kMaxDrawResolutionScaleAlongAxis);
  assert_true(scale_y >= 1 &&
              scale_y <= TextureCache::kMaxDrawResolutionScaleAlongAxis);
  assert_true(scale_x > 1 || scale_y > 1);
  uint32_t readback_length = tile_count * tile_size_1x;
  uint32_t scale_area = scale_x * scale_y;
  uint64_t scaled_start = uint64_t(address) * scale_area;
  uint64_t scaled_readback_length = uint64_t(readback_length) * scale_area;
  // The source is bound at the written extent, which starts later than the
  // destination base, so the extent has to be inside the current range.
  uint64_t range_start_scaled =
      texture_cache_->GetCurrentScaledResolveRangeStartScaled();
  uint64_t range_length_scaled =
      texture_cache_->GetCurrentScaledResolveRangeLengthScaled();
  if (!range_length_scaled || scaled_start < range_start_scaled ||
      scaled_start + scaled_readback_length >
          range_start_scaled + range_length_scaled) {
    XELOGGPU(
        "Skipping readback of a resolution-scaled resolve to 0x{:08X} - the "
        "written extent is not within the current scaled resolve range",
        address);
    return false;
  }
  info_out.pixel_size_log2 = pixel_size_log2;
  info_out.tile_count = tile_count;
  info_out.readback_length = readback_length;
  info_out.scale_x = scale_x;
  info_out.scale_y = scale_y;
  info_out.scaled_start = scaled_start;
  info_out.scaled_readback_length = scaled_readback_length;
  return true;
}

// Allocates the page owners. Called from each backend's SetupContext, which
// then registers the per-backend read callback thunk.
bool InitResolveReadWatch(size_t native_copy_stride = 0) {
  static_assert(SharedMemory::kBufferSize == XE_MEMEXPORT_BUFFER_SIZE);
  static_assert(XE_CLAIM_PAGES == XE_MEMEXPORT_PAGE_COUNT);
  resolve_claims_ready_ = xe_page_claims_init(&resolve_claims_) != 0;
  return resolve_claims_ready_ &&
         xe_resolve_readback_init_slots(&resolve_pages_, native_copy_stride,
                                        XE_CLAIM_SLOTS) != 0;
}

// Unregisters the read callback and drops all tracking. Called from each
// backend's ShutdownContext.
void ResetResolveReadWatch() {
  if (resolve_read_callback_) {
    memory_->UnregisterPhysicalMemoryReadCallback(resolve_read_callback_);
    resolve_read_callback_ = nullptr;
  }
  xe_resolve_readback_destroy(&resolve_pages_);
  xe_resolve_owners_reset(&resolve_owners_);
  xe_resolve_staged_reset(&resolve_staged_);
  if (resolve_claims_ready_) {
    xe_page_claims_free(&resolve_claims_);
    resolve_claims_ready_ = false;
  }
  resolve_unsubmitted_owner_ = false;
  resolve_submit_requested_ = false;
  xe_resolve_rearm_reset(&resolve_rearm_);
  xe_resolve_recent_reset(&resolve_read_frames_);
}

// Per guest page, the key of the resolve that last wrote it, or 0. Written on
// the GPU thread and by discards, read on faulting threads, so atomic.
// Compact D3D12 or final native Vulkan records share a cold allocation with
// page keys. Faults borrow these records through recording and CPU delivery.
xe_resolve_readback_owner resolve_pages_;
// The pages that faults copy to. Held while they wait for the GPU, so nothing
// may take the global lock while it has any.
xe_page_claims resolve_claims_;
bool resolve_claims_ready_ = false;
// Resolve output by destination key, for ProvideResolveOutput. Rows are the GPU
// thread's, and any thread changes their states.
xe_resolve_owners_storage resolve_owners_;
// Copies of output made with the resolve. The GPU thread's, and borrowed by
// readers.
struct StagedResolves : xe_resolve_staged {
  StagedResolves() { xe_resolve_staged_reset(this); }
} resolve_staged_;
// Pages whose watches an access consumed before copying could finish.
xe_resolve_rearm_storage resolve_rearm_;
// Frame the CPU last read each destination's output, by resolve key. GPU thread
// only.
xe_resolve_recent_storage resolve_read_frames_;
// A resolve not copied into guest RAM is recorded since the last submission,
// and one is to be submitted after IssueCopy. GPU thread only.
bool resolve_unsubmitted_owner_ = false;
bool resolve_submit_requested_ = false;
uint32_t resolve_frame_index_ = 0;
// Handle from RegisterPhysicalMemoryReadCallback, or null when not armed.
void* resolve_read_callback_ = nullptr;
