/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Staging buffers for reading GPU output back into guest RAM, shared by the
// D3D12 and Vulkan command processors. Like command_processor_memexport.inc,
// this is #included into each backend's class body so each gets its own
// inlinable copy with no inheritance or virtual dispatch.
//
// The memexport fallback for hosts without the guest RAM host buffer: output
// stays in the device-local buffer and reaches guest RAM by a GPU copy into a
// host-visible buffer and a CPU copy out.
//
// The include site must already provide memory_ (Memory*), frame_current_,
// AlignReadbackBufferSize, xenia/base/assert.h, xenia/base/logging.h,
// xenia/base/memory.h, libretro/core_memexport_staged.h, <cstdint> and
// <cstring>. It must also define, before including this:
//   struct ReadbackStagingBuffer
//     One host-visible buffer, persistently mapped as `void* mapped`.
//   bool CreateReadbackStagingBuffer(ReadbackStagingBuffer&, uint32_t size)
//   void DestroyReadbackStagingBuffer(ReadbackStagingBuffer&)
//   void PrepareReadbackStagingEviction()
//     Called once before an eviction's first destroy, for backends that drain
//     rather than defer.
// No include guard: injected into a class body.

// Returns the index of the buffer for this key, or XE_STAGED_NONE if it could
// not be made. A key carries its own length, so a buffer is sized once.
uint32_t AcquireReadbackStaging(uint64_t key, uint32_t length) {
  if (!length) {
    return XE_STAGED_NONE;
  }
  uint32_t index = xe_staged_find(&memexport_staged_, key, frame_current_);
  if (index != XE_STAGED_NONE) {
    assert_true(memexport_staged_.buffers[index].size >= length);
    return index;
  }
  // Age eviction alone only runs at frame close, so a title that never swaps
  // would have more and more of them.
  const uint32_t size = AlignReadbackBufferSize(length);
  bool eviction_prepared = false;
  while ((index = xe_staged_surplus(&memexport_staged_, size,
                                    frame_current_)) != XE_STAGED_NONE) {
    if (!eviction_prepared) {
      PrepareReadbackStagingEviction();
      eviction_prepared = true;
    }
    DestroyReadbackStaging(index);
  }
  index = xe_staged_room(&memexport_staged_);
  if (index == XE_STAGED_NONE ||
      !CreateReadbackStagingBuffer(readback_staging_buffers_[index], size)) {
    return XE_STAGED_NONE;
  }
  xe_staged_made(&memexport_staged_, index, key, size, frame_current_);
  return index;
}

// Copies length bytes out of a staging buffer into guest RAM at address. The
// GPU copy into the staging buffer must already have completed.
void ReadbackStagingToGuestRam(const ReadbackStagingBuffer& buffer,
                               uint32_t source_offset, uint32_t address,
                               uint32_t length) {
  if (buffer.mapped == nullptr || !length) {
    return;
  }
  uint8_t* dest = memory_->TranslatePhysical(address);
  uint8_t* source = static_cast<uint8_t*>(buffer.mapped) + source_offset;
  // vastcpy's non-temporal stores need both pointers and the length to be
  // cache-line aligned.
  uintptr_t unaligned = reinterpret_cast<uintptr_t>(dest) |
                        reinterpret_cast<uintptr_t>(source) | uintptr_t(length);
  if (unaligned & 63) {
    std::memcpy(dest, source, length);
  } else {
    memory::vastcpy(dest, source, length);
  }
}

// Trims staged export output a later resolve overwrote, keeping the rest.
void DropStagedMemexportOutput(uint32_t address, uint32_t length) {
  xe_staged_drop(&memexport_staged_, address, length);
}

// Releases staging buffers untouched for kReadbackBufferEvictionAgeFrames.
// Called once per frame.
void EvictOldReadbackStaging() {
  if (frame_current_ <= kReadbackBufferEvictionAgeFrames) {
    return;
  }
  bool eviction_prepared = false;
  uint32_t index;
  while ((index = xe_staged_old(
              &memexport_staged_,
              frame_current_ - kReadbackBufferEvictionAgeFrames)) !=
         XE_STAGED_NONE) {
    if (!eviction_prepared) {
      PrepareReadbackStagingEviction();
      eviction_prepared = true;
    }
    DestroyReadbackStaging(index);
  }
}

// Only safe where teardown is, the backend hook does not defer past shutdown.
void ClearReadbackStagingBuffers() {
  while (memexport_staged_.used) {
    DestroyReadbackStaging(memexport_staged_.used - 1);
  }
}

void DestroyReadbackStaging(uint32_t index) {
  DestroyReadbackStagingBuffer(readback_staging_buffers_[index]);
  xe_staged_gone(&memexport_staged_, index);
}

// Which buffer is for which export range, keyed by MakeReadbackResolveKey, and
// what is still to be copied out.
xe_staged memexport_staged_ = {};
ReadbackStagingBuffer readback_staging_buffers_[XE_STAGED_BUFFERS];
