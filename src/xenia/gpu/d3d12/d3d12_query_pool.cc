/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/gpu/d3d12/d3d12_query_pool.h"


#include "xenia/base/logging.h"
#include "xenia/gpu/d3d12/deferred_command_list.h"
#include "xenia/ui/d3d12/d3d12_provider.h"
#include "xenia/ui/d3d12/d3d12_util.h"

namespace xe {
namespace gpu {
namespace d3d12 {

bool D3D12QueryPool::EnsureInitialized(const ui::d3d12::D3D12Provider& provider,
                                       bool initialize_counter) {
  if (tried_) {
    return rtv_initialized();
  }
  // Once, with the context: a title that draws waits for no memory. Counters
  // are cleared as they are taken, so none is ever stale.
  tried_ = true;
  xe_query_slots_reset(&slots, false);

  ID3D12Device* device = provider.GetDevice();

  if (!rtv_initialized()) {
    D3D12_QUERY_HEAP_DESC heap_desc = {};
    heap_desc.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION;
    heap_desc.Count = XE_QUERY_SLOTS;
    heap_desc.NodeMask = 0;

    if (FAILED(
            device->CreateQueryHeap(&heap_desc, IID_PPV_ARGS(&query_heap_)))) {
      XELOGW(
          "D3D12QueryPool: Failed to create the ZPD query "
          "heap, falling back to fake sample counts.");
      return false;
    }

    D3D12_RESOURCE_DESC buffer_desc;
    ui::d3d12::util::FillBufferResourceDesc(buffer_desc,
                                            sizeof(uint64_t) * XE_QUERY_SLOTS,
                                            D3D12_RESOURCE_FLAG_NONE);

    if (FAILED(device->CreateCommittedResource(
            &ui::d3d12::util::kHeapPropertiesReadback,
            provider.GetHeapFlagCreateNotZeroed(), &buffer_desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&readback_buffer_)))) {
      XELOGW(
          "D3D12QueryPool: Failed to allocate the ZPD query "
          "readback buffer, falling back to fake sample counts.");
      Shutdown();
      return false;
    }
    readback_buffer_->SetName(L"ZPD Occlusion Readback Buffer");

    D3D12_RANGE read_range = {};
    read_range.Begin = 0;
    read_range.End = sizeof(uint64_t) * XE_QUERY_SLOTS;

    void* mapping = nullptr;
    if (FAILED(readback_buffer_->Map(0, &read_range, &mapping))) {
      XELOGW(
          "D3D12QueryPool: Failed to map the ZPD query "
          "readback buffer, falling back to fake sample counts.");
      Shutdown();
      return false;
    }

    readback_mapping_ = reinterpret_cast<uint64_t*>(mapping);
  }

  if (!initialize_counter || counter_initialized()) {
    return true;
  }

  D3D12_RESOURCE_DESC counter_buffer_desc;
  ui::d3d12::util::FillBufferResourceDesc(
      counter_buffer_desc, XE_ZPD_SLOT_BYTES * XE_QUERY_SLOTS,
      D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  if (FAILED(device->CreateCommittedResource(
          &ui::d3d12::util::kHeapPropertiesDefault,
          provider.GetHeapFlagCreateNotZeroed(), &counter_buffer_desc,
          D3D12_RESOURCE_STATE_COMMON, nullptr,
          IID_PPV_ARGS(&counter_buffer_)))) {
    XELOGW(
        "D3D12QueryPool: Failed to create the ZPD counter "
        "buffer, falling back to fake sample counts.");
    return false;
  }
  counter_buffer_->SetName(L"ZPD Counter Buffer");
  counter_buffer_state_ = D3D12_RESOURCE_STATE_COMMON;
  counter_buffer_state_submission_ = UINT64_MAX;

  D3D12_RESOURCE_DESC readback_buffer_desc;
  ui::d3d12::util::FillBufferResourceDesc(readback_buffer_desc,
                                          XE_ZPD_SLOT_BYTES * XE_QUERY_SLOTS,
                                          D3D12_RESOURCE_FLAG_NONE);
  if (FAILED(device->CreateCommittedResource(
          &ui::d3d12::util::kHeapPropertiesReadback,
          provider.GetHeapFlagCreateNotZeroed(), &readback_buffer_desc,
          D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
          IID_PPV_ARGS(&counter_readback_buffer_)))) {
    XELOGW(
        "D3D12QueryPool: Failed to create the ZPD counter readback "
        "buffer, falling back to fake sample counts.");
    counter_buffer_.Reset();
    return false;
  }
  counter_readback_buffer_->SetName(L"ZPD Counter Readback Buffer");

  D3D12_RANGE read_range = {};
  read_range.Begin = 0;
  read_range.End = XE_ZPD_SLOT_BYTES * XE_QUERY_SLOTS;

  void* mapping = nullptr;
  if (FAILED(counter_readback_buffer_->Map(0, &read_range, &mapping))) {
    XELOGW(
        "D3D12QueryPool: Failed to map the ZPD counter readback "
        "buffer, falling back to fake sample counts.");
    counter_readback_buffer_.Reset();
    counter_buffer_.Reset();
    return false;
  }

  counter_readback_mapping_ = reinterpret_cast<uint32_t*>(mapping);
  return true;
}

void D3D12QueryPool::Shutdown() {
  slots.count = 0;
  xe_query_clear(&slots.copy_host);
  xe_query_clear(&slots.copy_counter);
  tried_ = false;

  if (readback_mapping_ && readback_buffer_) {
    // CPU never writes to this READBACK buffer - empty written range.
    D3D12_RANGE written_range = {0, 0};
    readback_buffer_->Unmap(0, &written_range);
  }

  readback_mapping_ = nullptr;
  readback_buffer_.Reset();
  query_heap_.Reset();

  if (counter_readback_mapping_ && counter_readback_buffer_) {
    D3D12_RANGE written_range = {0, 0};
    counter_readback_buffer_->Unmap(0, &written_range);
  }

  counter_readback_mapping_ = nullptr;
  counter_readback_buffer_.Reset();
  counter_buffer_.Reset();
  counter_buffer_state_ = D3D12_RESOURCE_STATE_COMMON;
  counter_buffer_state_submission_ = UINT64_MAX;
}

void D3D12QueryPool::BeginQuery(DeferredCommandList& deferred_command_list,
                                uint32_t query_index) const {
  assert_true(query_heap_ && query_index < XE_QUERY_SLOTS);
  deferred_command_list.D3DBeginQuery(query_heap_.Get(),
                                      D3D12_QUERY_TYPE_OCCLUSION, query_index);
}

void D3D12QueryPool::EndQuery(DeferredCommandList& deferred_command_list,
                              uint32_t query_index) const {
  assert_true(query_heap_ && query_index < XE_QUERY_SLOTS);
  deferred_command_list.D3DEndQuery(query_heap_.Get(),
                                    D3D12_QUERY_TYPE_OCCLUSION, query_index);
}

void D3D12QueryPool::TransitionCounterBuffer(
    DeferredCommandList& deferred_command_list, uint64_t submission,
    D3D12_RESOURCE_STATES new_state) {
  // The buffer decayed to COMMON when the previous submission finished, so
  // start each submission from COMMON regardless of the last tracked state.
  if (submission != counter_buffer_state_submission_) {
    counter_buffer_state_ = D3D12_RESOURCE_STATE_COMMON;
    counter_buffer_state_submission_ = submission;
  }
  if (counter_buffer_state_ == new_state) {
    return;
  }
  D3D12_RESOURCE_BARRIER barrier = {};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = counter_buffer_.Get();
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = counter_buffer_state_;
  barrier.Transition.StateAfter = new_state;
  deferred_command_list.D3DResourceBarrier(1, &barrier);
  counter_buffer_state_ = new_state;
}

void D3D12QueryPool::ClearCounter(DeferredCommandList& deferred_command_list,
                                  uint64_t submission, uint32_t query_index) {
  assert_true(counter_initialized() && query_index < XE_QUERY_SLOTS);
  // WriteBufferImmediate writes as a copy, so the buffer must be in COPY_DEST.
  // The transition also orders this reset after any atomic adds from the
  // previous query that owned the same slot.
  TransitionCounterBuffer(deferred_command_list, submission,
                          D3D12_RESOURCE_STATE_COPY_DEST);

  // Only the selected slot needs to be reset.
  D3D12_GPU_VIRTUAL_ADDRESS counter_address =
      counter_buffer_->GetGPUVirtualAddress() +
      static_cast<uint64_t>(query_index) * XE_ZPD_SLOT_BYTES;
  for (uint32_t i = 0; i < XE_ZPD_SLOT_WORDS; ++i) {
    deferred_command_list.D3DWriteBufferImmediate(
        counter_address + i * sizeof(uint32_t), 0u);
  }

  // Return to UNORDERED_ACCESS for the pixel shader atomic adds. This also
  // orders the reset before them so the next query sees the cleared value.
  TransitionCounterBuffer(deferred_command_list, submission,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
}

void D3D12QueryPool::FlushResolveBatch(
    DeferredCommandList& deferred_command_list, uint64_t submission,
    bool submission_open) {
  if (!submission_open ||
      (!slots.copy_host.count && !slots.copy_counter.count)) {
    return;
  }
  xe_query_run run = {0, 0};

  if (slots.copy_host.count) {
    assert_true(rtv_initialized());
    while (
        xe_query_next(&slots.copy_host, nullptr, run.start + run.count, &run)) {
      deferred_command_list.D3DResolveQueryData(
          query_heap_.Get(), D3D12_QUERY_TYPE_OCCLUSION, run.start, run.count,
          readback_buffer_.Get(), run.start * sizeof(uint64_t));
    }
    xe_query_clear(&slots.copy_host);
  }

  if (!slots.copy_counter.count) {
    return;
  }

  assert_true(counter_initialized());

  // The shader path writes counters through UAV atomics, so resolve on
  // this path means copying the finished slots out of the UAV buffer.
  // The whole buffer is transitioned for the copy and then returned to
  // UNORDERED_ACCESS since D3D12 state is tracked per resource, not per range.
  TransitionCounterBuffer(deferred_command_list, submission,
                          D3D12_RESOURCE_STATE_COPY_SOURCE);

  run.start = run.count = 0;
  while (xe_query_next(&slots.copy_counter, nullptr, run.start + run.count,
                       &run)) {
    const uint64_t offset = uint64_t(run.start) * XE_ZPD_SLOT_BYTES;
    deferred_command_list.D3DCopyBufferRegion(
        counter_readback_buffer_.Get(), offset, counter_buffer_.Get(), offset,
        uint64_t(run.count) * XE_ZPD_SLOT_BYTES);
  }
  xe_query_clear(&slots.copy_counter);

  TransitionCounterBuffer(deferred_command_list, submission,
                          D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
}

xe_zpd_counts D3D12QueryPool::GetQueryReadbackValue(uint32_t query_index,
                                                    bool counter,
                                                    bool hybrid) const {
  assert_true(query_index < XE_QUERY_SLOTS && readback_mapping_);
  const uint32_t* counter_slot =
      counter_readback_mapping_
          ? counter_readback_mapping_ + query_index * XE_ZPD_SLOT_WORDS
          : nullptr;
  if (counter) {
    assert_not_null(counter_slot);
    return xe_zpd_slot(counter_slot);
  }
  uint64_t passed = readback_mapping_[query_index];
  if (hybrid) {
    assert_not_null(counter_slot);
    return xe_zpd_passed_of(passed, counter_slot[XE_ZPD_SLOT_TOTAL]);
  }
  return xe_zpd_passed(passed);
}

}  // namespace d3d12
}  // namespace gpu
}  // namespace xe
