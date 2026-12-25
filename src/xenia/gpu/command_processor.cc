/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/gpu/command_processor.h"

#include <retro_atomic.h>

#include <algorithm>
#include <atomic>

#include "libretro/core_draw_stats.h"
#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/byte_stream.h"
#include "xenia/base/clock.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/profiling.h"
#include "xenia/base/threading.h"
#include "xenia/gpu/draw_util.h"
#include "xenia/gpu/gpu_flags.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/gpu/shader.h"
#include "xenia/gpu/texture_info.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/user_module.h"
#include "xenia/ui/presenter.h"

#if !defined(NDEBUG)

#define XE_ENABLE_GPU_REG_WRITE_LOGGING 1
#endif

DEFINE_bool(clear_memory_page_state, false,
            "Refresh state of memory pages to enable gpu written data. "
            "Uses mostly lock-free double-buffering for minimal overhead. "
            "(Enable if rendering breaks, at a minor performance cost)",
            "GPU");

DEFINE_string(
    occlusion_query, "fast",
    "Controls hardware occlusion query behavior for EVENT_WRITE_ZPD.\n"
    "Used for effects like lens flares, object culling, and auto-exposure.\n"
    "Titles that use QueryBatch are not currently supported and fall back to\n"
    "fake mode, regardless of this setting.\n"
    " fake: Write a fake result without asking the GPU. Safe for most games,\n"
    "       though some effects may look slightly wrong.\n"
    " fast: Ask the GPU but don't wait for the answer. Writes a cached\n"
    "       result immediately and updates it when the GPU catches up.\n"
    "       Cached results bias toward visible when guessing. (default)\n"
    " fast-alt: Variant of fast mode that keeps cached zero results for\n"
    "           unresolved reports. May improve effects relying on precise\n"
    "           visibility, but may be less stable for occlusion culling.\n"
    " strict: Ask the GPU and wait for the real result before continuing.\n"
    "         Most accurate, but may be somewhat less performant.",
    "GPU");

DEFINE_bool(
    occlusion_query_full_counters, false,
    "Controls in-shader emulation of the ZFail, StencilFail and Total ZPD "
    "counters to supplement both native and counter-based ZPass testing.\n"
    "Most titles only use the ZPass counter, so this is off by default since "
    "it's typically slow and rife with readback sync.\n"
    "RTV/FBO approximates Total and ZFail, whereas ROV/FSI uses depth/stencil "
    "tests in-shader to count everything like Xenos does.",
    "GPU");

DEFINE_bool(
    occlusion_query_viz, false,
    "Enables VIZ_QUERY (VIZ) visibility tests for draws with a VIZ token. "
    "VIZ is the 360's version of conditional rendering / predication queries.\n"
    "Titles mostly use it to combat overdraw, but it can also be used for "
    "post-process effects like lens flares. When enabled, coarse occlusion "
    "queries feed predicates which, when available, can skip draws that "
    "aren't visible.\n"
    "Since VIZ is primarily a GPU mechanism, most readback sync is avoided. "
    "With that said, VIZ and standard occlusion queries can both cause a "
    "noticeable penalty with ROV and FSI, especially when combined.",
    "GPU");

DEFINE_bool(
    readback_resolve, true,
    "Copy render-to-texture output back into guest RAM when the CPU accesses "
    "it. The output stays on the GPU, where GPU-side consumers read it, and "
    "the CPU access that needs it waits for it to be copied. Off leaves guest "
    "RAM without it, which breaks games that read it back.",
    "GPU");

namespace xe {
namespace gpu {

bool IsMemexportAwaited(bool used_vertex, bool used_pixel) {
  return used_pixel;
}

static ZPDMode ParseZPDMode() {
  const std::string& mode = cvars::occlusion_query;
  if (mode == "strict") {
    return ZPDMode::kStrict;
  } else if (mode == "fast") {
    return ZPDMode::kFast;
  } else if (mode == "fast-alt") {
    return ZPDMode::kFastAlt;
  } else {
    // Default to "fake" for any unrecognized value.
    return ZPDMode::kFake;
  }
}
using namespace xe::gpu::xenos;

CommandProcessor::CommandProcessor(GraphicsSystem* graphics_system,
                                   kernel::KernelState* kernel_state)
    : reader_(nullptr, 0),
      memory_(graphics_system->memory()),
      kernel_state_(kernel_state),
      graphics_system_(graphics_system),
      register_file_(graphics_system_->register_file()),
      worker_running_(1),
      write_ptr_index_event_(xe::threading::Event::CreateAutoResetEvent(false)),
      write_ptr_index_(0) {
  assert_not_null(write_ptr_index_event_);
  pending_tasks_.reset(xe_gpu_tasks_new([](void* context) noexcept {
    static_cast<CommandProcessor*>(context)->write_ptr_index_event_->Set();
  },this));
  if (!pending_tasks_) throw std::bad_alloc();
  pause_gate_.reset(xe_pause_gate_new());
  if (!pause_gate_) throw std::bad_alloc();
  // Parse and cache ZPD mode once.
  cached_zpd_mode_ = ParseZPDMode();
}

CommandProcessor::~CommandProcessor() = default;

bool CommandProcessor::Initialize() {
  if (!xe_gpu_tasks_reopen(pending_tasks_.get())) return false;
  // Initialize the gamma ramps to their default (linear) values - taken from
  // what games set when starting with the sRGB (return value 1)
  // VdGetCurrentDisplayGamma.
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t value = i * 0x3FF / 0xFF;
    reg::DC_LUT_30_COLOR& gamma_ramp_entry = gamma_ramp_256_entry_table_[i];
    gamma_ramp_entry.color_10_blue = value;
    gamma_ramp_entry.color_10_green = value;
    gamma_ramp_entry.color_10_red = value;
  }
  for (uint32_t i = 0; i < 128; ++i) {
    reg::DC_LUT_PWL_DATA gamma_ramp_entry = {};
    gamma_ramp_entry.base = (i * 0xFFFF / 0x7F) & ~UINT32_C(0x3F);
    gamma_ramp_entry.delta = i < 0x7F ? 0x200 : 0;
    for (uint32_t j = 0; j < 3; ++j) {
      gamma_ramp_pwl_rgb_[i][j] = gamma_ramp_entry;
    }
  }

  retro_atomic_store_release_int(&worker_running_, 1);
  worker_thread_ =
      kernel::object_ref<kernel::XHostThread>(new kernel::XHostThread(
          kernel_state_, 128 * 1024, 0,
          [this]() {
            WorkerThreadMain();
            return 0;
          },
          kernel_state_->GetIdleProcess()));
  worker_thread_->set_name("GPU Commands");
  xe_gpu_tasks_set_owner(pending_tasks_.get(),
      static_cast<kernel::XThread*>(worker_thread_.get()));
  if (XFAILED(worker_thread_->Create())) {
    retro_atomic_store_release_int(&worker_running_,0);
    xe_gpu_tasks_set_owner(pending_tasks_.get(),nullptr);
    worker_thread_.reset();
    xe_gpu_tasks_cancel_all(pending_tasks_.get());
    return false;
  }

  return true;
}

void CommandProcessor::Shutdown() {
  // Already stopped if drained early during relaunch (stopped again at
  // teardown).
  if (!worker_thread_) {
    xe_gpu_tasks_cancel_all(pending_tasks_.get());
    return;
  }

  xe_gpu_tasks_close(pending_tasks_.get());

  retro_atomic_store_release_int(&worker_running_, 0);
  xe_pause_gate_stop(pause_gate_.get());
  write_ptr_index_event_->Set();
  worker_thread_->Wait(0, 0, 0, nullptr);
  xe_gpu_tasks_set_owner(pending_tasks_.get(),nullptr);
  worker_thread_.reset();
  xe_gpu_tasks_cancel_all(pending_tasks_.get());
}

void CommandProcessor::InitializeShaderStorage(
    const std::filesystem::path& cache_root, uint32_t title_id, bool blocking) {
}

void CommandProcessor::RestoreRegisters(uint32_t first_register,
                                        const uint32_t* register_values,
                                        uint32_t register_count,
                                        bool execute_callbacks) {
  if (first_register > RegisterFile::kRegisterCount ||
      RegisterFile::kRegisterCount - first_register < register_count) {
    XELOGW(
        "CommandProcessor::RestoreRegisters out of bounds (0x{:X} registers "
        "starting with 0x{:X}, while a total of 0x{:X} registers are stored)",
        register_count, first_register, RegisterFile::kRegisterCount);
    if (first_register > RegisterFile::kRegisterCount) {
      return;
    }
    register_count =
        std::min(uint32_t(RegisterFile::kRegisterCount) - first_register,
                 register_count);
  }
  if (execute_callbacks) {
    for (uint32_t i = 0; i < register_count; ++i) {
      WriteRegister(first_register + i, register_values[i]);
    }
  } else {
    std::memcpy(register_file_->values + first_register, register_values,
                sizeof(uint32_t) * register_count);
  }
}
// Cold ABI glue: native exceptions must unwind a C++ frame, not C code.
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void CallGpuTaskParts(xe_gpu_task_fn fn,void* context,
    const void* first,size_t first_size,const void* second,size_t second_size) {
  unsigned char payload[XE_GPU_TASK_LARGE_BYTES];
  if(!xe_gpu_tasks_copy_parts(payload,sizeof(payload),first,first_size,second,second_size))
    throw std::bad_alloc();
  fn(context,payload,first_size+second_size);
}

void CommandProcessor::CallInThread(xe_gpu_task_fn fn,void* context,
    const void* data,size_t size,xe_gpu_task_fn cancel) {
  CallInThreadParts(fn,context,data,size,nullptr,0,cancel);
}
void CommandProcessor::CallInThreadParts(xe_gpu_task_fn fn,void* context,
    const void* first,size_t first_size,const void* second,size_t second_size,
    xe_gpu_task_fn cancel) {
  if (!fn || !xe_gpu_tasks_payload_valid(first,first_size,second,second_size) ||
      xe_gpu_tasks_closed(pending_tasks_.get())) throw std::bad_alloc();
  // Only the consumer may inspect its private pending chain.
  auto* owner=static_cast<kernel::XThread*>(xe_gpu_tasks_owner(pending_tasks_.get()));
  if (owner && kernel::XThread::IsInThread(owner) &&
      xe_gpu_tasks_empty(pending_tasks_.get())) {
    if (!second_size) fn(context,first,first_size);
    else CallGpuTaskParts(fn,context,first,first_size,second,second_size);
  } else if (!xe_gpu_tasks_submit(pending_tasks_.get(),fn,cancel,context,
                 first,first_size,second,second_size)) {
    throw std::bad_alloc();
  }
}

void CommandProcessor::ClearCaches() {}

void CommandProcessor::InvalidateGpuMemory() {}

void CommandProcessor::ClearReadbackBuffers() {}

bool CommandProcessor::IsReadbackResolveEnabled() const {
  return cvars::readback_resolve;
}
// Guest swaps and vblanks, counted for the libretro core's run stats
static_assert(sizeof(size_t) == sizeof(uint64_t));
retro_atomic_size_t g_guest_swaps{0}, g_guest_vblanks{0};

void CommandProcessor::RecordGuestSwap() {
  retro_atomic_fetch_add_size(&g_guest_swaps, 1);
}

void CommandProcessor::WorkerThreadMain() {
  XE_DRAW_SCOPE(XE_DRAW_GPU);
  if (!SetupContext()) {
    xe::FatalError("Unable to setup command processor internal state");
    return;
  }

  while (retro_atomic_load_acquire_int(&worker_running_)) {
    xe_gpu_task_view task;
    while (retro_atomic_load_acquire_int(&worker_running_) &&
           xe_gpu_tasks_take(pending_tasks_.get(),&task)) {
      try { task.task->run(task.task->context,task.task->data,task.task->size); }
      catch (...) { xe_gpu_tasks_finish(pending_tasks_.get(),&task); throw; }
      xe_gpu_tasks_finish(pending_tasks_.get(),&task);
    }

    uint32_t write_ptr_index = static_cast<uint32_t>(retro_atomic_load_acquire_int(&write_ptr_index_));
    if (write_ptr_index == 0xBAADF00D || read_ptr_index_ == write_ptr_index) {
      SCOPE_profile_cpu_i("gpu", "xe::gpu::CommandProcessor::Stall");
      // We've run out of commands to execute.
      // We spin here waiting for new ones, as the overhead of waiting on our
      // event is too high.
      PrepareForWait();
      uint32_t loop_count = 0;
      do {
        // If we spin around too much, revert to a "low-power" state.
        if (loop_count > 500) {
          constexpr int wait_time_ms = 2;
          xe::threading::Wait(write_ptr_index_event_.get(), true,
                              std::chrono::milliseconds(wait_time_ms));
          // Strict ZPD may still owe the guest a report it's spinning on with
          // nothing left in the ring.
          if (zpd_.awaited) {
            PrepareForWait();
          }
        } else {
          xe::threading::MaybeYield();
        }
        loop_count++;
        write_ptr_index = static_cast<uint32_t>(retro_atomic_load_acquire_int(&write_ptr_index_));
      } while (retro_atomic_load_acquire_int(&worker_running_) && xe_gpu_tasks_empty(pending_tasks_.get()) &&
               (write_ptr_index == 0xBAADF00D ||
                read_ptr_index_ == write_ptr_index));
      ReturnFromWait();
      if (!retro_atomic_load_acquire_int(&worker_running_) || !xe_gpu_tasks_empty(pending_tasks_.get())) {
        continue;
      }
    }
    assert_true(read_ptr_index_ != write_ptr_index);

    // Execute. Note that we handle wraparound transparently.
    ++guest_write_batch_;
    SyncVIZEnabled();
    read_ptr_index_ = ExecutePrimaryBuffer(read_ptr_index_, write_ptr_index);

    // ExecutePrimaryBuffer republishes this every read_ptr_update_freq_ dwords
    // as it drains, this is the final position for the burst.
    // Keep in mind that the gpu also updates the cpu-side copy if the write
    // pointer and read pointer would be equal
    if (read_ptr_writeback_ptr_) {
      xe::store_and_swap<uint32_t>(
          memory_->TranslatePhysical(read_ptr_writeback_ptr_), read_ptr_index_);
    }

    // FIXME: We're supposed to process the WAIT_UNTIL register at this point,
    // but no games seem to actually use it.
  }

  ShutdownContext();
}

void CommandProcessor::Pause() {
  if (!PauseForState(2000000)) XELOGE("GPU worker did not reach its state pause boundary");
}

bool CommandProcessor::PauseForState(int64_t timeout_us) {
  auto* owner=static_cast<kernel::XThread*>(xe_gpu_tasks_owner(pending_tasks_.get()));
  if (timeout_us < 0 || (owner && kernel::XThread::IsInThread(owner))) return false;
  if (!owner || !retro_atomic_load_acquire_int(&worker_running_)) return false;
  const bool was_paused=is_paused();
  if (!was_paused) {
    xe_pause_gate_set(pause_gate_.get(), 1);
    const int generation = xe_pause_gate_generation(pause_gate_.get());
    // Owned by this processor, so timing out never leaves a callback holding
    // a pointer to a frontend stack fence or a caller's serialization buffer.
    try {
      CallInThread([](void* context,const void* data,size_t) {
        int generation;
        std::memcpy(&generation,data,sizeof(generation));
        xe_pause_gate_wait_generation(
            static_cast<CommandProcessor*>(context)->pause_gate_.get(),0,generation);
      },this,&generation,sizeof(generation));
    } catch (...) {
      xe_pause_gate_set(pause_gate_.get(), 0);
      throw;
    }
  }
  if (xe_pause_gate_wait_workers(pause_gate_.get(), 1, timeout_us)) return true;
  if (!was_paused) xe_pause_gate_set(pause_gate_.get(), 0);
  return false;
}

void CommandProcessor::Resume() {
  xe_pause_gate_set(pause_gate_.get(), 0);
}

bool CommandProcessor::Save(ByteStream* stream) {
  if (!is_paused() || !xe_pause_gate_wait_workers(pause_gate_.get(), 1, 0)) return false;

  stream->Write<uint32_t>(primary_buffer_ptr_);
  stream->Write<uint32_t>(primary_buffer_size_);
  stream->Write<uint32_t>(read_ptr_index_);
  stream->Write<uint32_t>(read_ptr_update_freq_);
  stream->Write<uint32_t>(read_ptr_writeback_ptr_);
  stream->Write<uint32_t>(static_cast<uint32_t>(retro_atomic_load_acquire_int(&write_ptr_index_)));

  return true;
}

bool CommandProcessor::Restore(ByteStream* stream) {
  if (!is_paused() || !xe_pause_gate_wait_workers(pause_gate_.get(), 1, 0)) return false;

  primary_buffer_ptr_ = stream->Read<uint32_t>();
  primary_buffer_size_ = stream->Read<uint32_t>();
  read_ptr_index_ = stream->Read<uint32_t>();
  read_ptr_update_freq_ = stream->Read<uint32_t>();
  read_ptr_writeback_ptr_ = stream->Read<uint32_t>();
  retro_atomic_store_release_int(&write_ptr_index_, static_cast<int>(stream->Read<uint32_t>()));

  return true;
}

bool CommandProcessor::SetupContext() {
  ResetVIZState();
  ResetZPDState();
  SyncVIZEnabled();
  return true;
}

void CommandProcessor::ShutdownContext() {
  ResetVIZState();
  ResetZPDState();
}
void CommandProcessor::InitializeRingBuffer(uint32_t ptr, uint32_t size_log2) {
  // The title's numbers: a ring that is not in physical memory is none.
  const uint32_t physical = ptr & 0x1FFFFFFF;
  if (size_log2 > 25 || (uint32_t(1) << (size_log2 + 3)) > 0x20000000 - physical) {
    XELOGE("CommandProcessor: no ring buffer of 2^{} qwords at {:08X}",
           size_log2, ptr);
    return;
  }
  read_ptr_index_ = 0;
  primary_buffer_ptr_ = ptr;
  primary_buffer_size_ = uint32_t(1) << (size_log2 + 3);

  std::memset(kernel_state_->memory()->TranslatePhysical(primary_buffer_ptr_),
              0, primary_buffer_size_);
}

void CommandProcessor::EnableReadPointerWriteBack(uint32_t ptr,
                                                  uint32_t block_size_log2) {
  // CP_RB_RPTR_ADDR Ring Buffer Read Pointer Address 0x70C
  // ptr = RB_RPTR_ADDR, pointer to write back the address to.
  read_ptr_writeback_ptr_ = ptr;
  // CP_RB_CNTL Ring Buffer Control 0x704
  // block_size = RB_BLKSZ, log2 of the number of quadwords read between
  // updates of the read pointer. Kept in dwords, the unit read_ptr_index_ and
  // the write-back use. Usually 6, so 128 dwords.
  read_ptr_update_freq_ = (uint32_t(1) << std::min(block_size_log2, 19u)) * 2;
}

void CommandProcessor::UpdateWritePointer(uint32_t value) {
  retro_atomic_store_release_int(&write_ptr_index_, static_cast<int>(value));
  write_ptr_index_event_->SetBoostPriority();
}

void CommandProcessor::HandleSpecialRegisterWrite(uint32_t index,
                                                  uint32_t value) {
  RegisterFile& regs = *register_file_;
  // Scratch register writeback.
  if (index >= XE_GPU_REG_SCRATCH_REG0 && index <= XE_GPU_REG_SCRATCH_REG7) {
    uint32_t scratch_reg = index - XE_GPU_REG_SCRATCH_REG0;
    if ((1 << scratch_reg) & regs.values[XE_GPU_REG_SCRATCH_UMSK]) {
      // Enabled - write to address.
      SubmitResolvesForGuestSync();
      uint32_t scratch_addr = regs.values[XE_GPU_REG_SCRATCH_ADDR];
      uint32_t mem_addr = scratch_addr + (scratch_reg * 4);
      xe::store_and_swap<uint32_t>(memory_->TranslatePhysical(mem_addr), value);
    }
  } else {
    switch (index) {
      // If this is a COHER register, set the dirty flag.
      // This will block the command processor the next time it WAIT_MEM_REGs
      // and allow us to synchronize the memory.
      case XE_GPU_REG_COHER_STATUS_HOST: {
        regs.values[index] |= UINT32_C(0x80000000);
      } break;

      case XE_GPU_REG_DC_LUT_RW_INDEX: {
        // Reset the sequential read / write component index (see the M56
        // DC_LUT_SEQ_COLOR documentation).
        gamma_ramp_rw_component_ = 0;
      } break;

      case XE_GPU_REG_DC_LUT_SEQ_COLOR: {
        // Should be in the 256-entry table writing mode.
        assert_zero(regs[XE_GPU_REG_DC_LUT_RW_MODE] & 0b1);
        auto gamma_ramp_rw_index = regs.Get<reg::DC_LUT_RW_INDEX>();
        // DC_LUT_SEQ_COLOR is in the red, green, blue order, but the write
        // enable mask is blue, green, red.
        bool write_gamma_ramp_component =
            (regs[XE_GPU_REG_DC_LUT_WRITE_EN_MASK] &
             (UINT32_C(1) << (2 - gamma_ramp_rw_component_))) != 0;
        if (write_gamma_ramp_component) {
          reg::DC_LUT_30_COLOR& gamma_ramp_entry =
              gamma_ramp_256_entry_table_[gamma_ramp_rw_index.rw_index];
          // Bits 0:5 are hardwired to zero.
          uint32_t gamma_ramp_seq_color =
              regs.Get<reg::DC_LUT_SEQ_COLOR>().seq_color >> 6;
          switch (gamma_ramp_rw_component_) {
            case 0:
              gamma_ramp_entry.color_10_red = gamma_ramp_seq_color;
              break;
            case 1:
              gamma_ramp_entry.color_10_green = gamma_ramp_seq_color;
              break;
            case 2:
              gamma_ramp_entry.color_10_blue = gamma_ramp_seq_color;
              break;
          }
        }
        if (++gamma_ramp_rw_component_ >= 3) {
          gamma_ramp_rw_component_ = 0;
          reg::DC_LUT_RW_INDEX new_gamma_ramp_rw_index = gamma_ramp_rw_index;
          ++new_gamma_ramp_rw_index.rw_index;
          WriteRegister(
              XE_GPU_REG_DC_LUT_RW_INDEX,
              xe::memory::Reinterpret<uint32_t>(new_gamma_ramp_rw_index));
        }
        if (write_gamma_ramp_component) {
          OnGammaRamp256EntryTableValueWritten();
        }
      } break;

      case XE_GPU_REG_DC_LUT_PWL_DATA: {
        // Should be in the PWL writing mode.
        assert_not_zero(regs[XE_GPU_REG_DC_LUT_RW_MODE] & 0b1);
        auto gamma_ramp_rw_index = regs.Get<reg::DC_LUT_RW_INDEX>();
        // Bit 7 of the index is ignored for PWL.
        uint32_t gamma_ramp_rw_index_pwl = gamma_ramp_rw_index.rw_index & 0x7F;
        // DC_LUT_PWL_DATA is likely in the red, green, blue order because
        // DC_LUT_SEQ_COLOR is, but the write enable mask is blue, green, red.
        bool write_gamma_ramp_component =
            (regs[XE_GPU_REG_DC_LUT_WRITE_EN_MASK] &
             (UINT32_C(1) << (2 - gamma_ramp_rw_component_))) != 0;
        if (write_gamma_ramp_component) {
          reg::DC_LUT_PWL_DATA& gamma_ramp_entry =
              gamma_ramp_pwl_rgb_[gamma_ramp_rw_index_pwl]
                                 [gamma_ramp_rw_component_];
          auto gamma_ramp_value = regs.Get<reg::DC_LUT_PWL_DATA>();
          // Bits 0:5 are hardwired to zero.
          gamma_ramp_entry.base = gamma_ramp_value.base & ~UINT32_C(0x3F);
          gamma_ramp_entry.delta = gamma_ramp_value.delta & ~UINT32_C(0x3F);
        }
        if (++gamma_ramp_rw_component_ >= 3) {
          gamma_ramp_rw_component_ = 0;
          reg::DC_LUT_RW_INDEX new_gamma_ramp_rw_index = gamma_ramp_rw_index;
          // TODO(Triang3l): Should this increase beyond 7 bits for PWL?
          // Direct3D 9 explicitly sets rw_index to 0x80 after writing the last
          // PWL entry. However, the DC_LUT_RW_INDEX documentation says that for
          // PWL, the bit 7 is ignored.
          new_gamma_ramp_rw_index.rw_index =
              (gamma_ramp_rw_index.rw_index & ~UINT32_C(0x7F)) |
              ((gamma_ramp_rw_index_pwl + 1) & 0x7F);
          WriteRegister(
              XE_GPU_REG_DC_LUT_RW_INDEX,
              xe::memory::Reinterpret<uint32_t>(new_gamma_ramp_rw_index));
        }
        if (write_gamma_ramp_component) {
          OnGammaRampPWLValueWritten();
        }
      } break;

      case XE_GPU_REG_DC_LUT_30_COLOR: {
        // Should be in the 256-entry table writing mode.
        assert_zero(regs[XE_GPU_REG_DC_LUT_RW_MODE] & 0b1);
        auto gamma_ramp_rw_index = regs.Get<reg::DC_LUT_RW_INDEX>();
        uint32_t gamma_ramp_write_enable_mask =
            regs[XE_GPU_REG_DC_LUT_WRITE_EN_MASK] & 0b111;
        if (gamma_ramp_write_enable_mask) {
          reg::DC_LUT_30_COLOR& gamma_ramp_entry =
              gamma_ramp_256_entry_table_[gamma_ramp_rw_index.rw_index];
          auto gamma_ramp_value = regs.Get<reg::DC_LUT_30_COLOR>();
          if (gamma_ramp_write_enable_mask & 0b001) {
            gamma_ramp_entry.color_10_blue = gamma_ramp_value.color_10_blue;
          }
          if (gamma_ramp_write_enable_mask & 0b010) {
            gamma_ramp_entry.color_10_green = gamma_ramp_value.color_10_green;
          }
          if (gamma_ramp_write_enable_mask & 0b100) {
            gamma_ramp_entry.color_10_red = gamma_ramp_value.color_10_red;
          }
        }
        // TODO(Triang3l): Should this reset the component write index? If this
        // increase is assumed to behave like a full DC_LUT_RW_INDEX write, it
        // probably should. Currently this also calls WriteRegister for
        // DC_LUT_RW_INDEX, which resets gamma_ramp_rw_component_ as well.
        gamma_ramp_rw_component_ = 0;
        reg::DC_LUT_RW_INDEX new_gamma_ramp_rw_index = gamma_ramp_rw_index;
        ++new_gamma_ramp_rw_index.rw_index;
        WriteRegister(
            XE_GPU_REG_DC_LUT_RW_INDEX,
            xe::memory::Reinterpret<uint32_t>(new_gamma_ramp_rw_index));
        if (gamma_ramp_write_enable_mask) {
          OnGammaRamp256EntryTableValueWritten();
        }
      } break;
    }
  }
}
void CommandProcessor::WriteRegister(uint32_t index, uint32_t value) {
  // chrispy: rearrange check order, place set after checks

  if (XE_LIKELY(index < RegisterFile::kRegisterCount)) {
    register_file_->values[index] = value;

    // quick pre-test
    // todo: figure out just how unlikely this is. if very (it ought to be,
    // theres a ton of registers other than these) make this predicate
    // branchless and mark with unlikely, then make HandleSpecialRegisterWrite
    // noinline yep, its very unlikely. these ORS here are meant to be bitwise
    // ors, so that we do not do branching evaluation of the conditions (we will
    // almost always take all of the branches)

    unsigned expr = (index - XE_GPU_REG_SCRATCH_REG0 < 8) |
                    (index == XE_GPU_REG_COHER_STATUS_HOST) |
                    ((index - XE_GPU_REG_DC_LUT_RW_INDEX) <=
                     (XE_GPU_REG_DC_LUT_30_COLOR - XE_GPU_REG_DC_LUT_RW_INDEX));
    // chrispy: reordered for msvc branch probability (assumes if is taken and
    // else is not)
    if (XE_LIKELY(expr == 0)) {
      XE_MSVC_REORDER_BARRIER();

    } else {
      HandleSpecialRegisterWrite(index, value);
    }
  } else {
    XELOGW("CommandProcessor::WriteRegister index out of bounds: {}", index);
    return;
  }
}
void CommandProcessor::WriteRegistersFromMem(uint32_t start_index,
                                             uint32_t* base,
                                             uint32_t num_registers) {
  for (uint32_t i = 0; i < num_registers; ++i) {
    uint32_t data = xe::load_and_swap<uint32_t>(base + i);
    this->WriteRegister(start_index + i, data);
  }
}

void CommandProcessor::WriteRegisterRangeFromRing(xe::RingBuffer* ring,
                                                  uint32_t base,
                                                  uint32_t num_registers) {
  for (uint32_t i = 0; i < num_registers; ++i) {
    uint32_t data = ring->ReadAndSwap<uint32_t>();
    WriteRegister(base + i, data);
  }
}

void CommandProcessor::WriteALURangeFromRing(xe::RingBuffer* ring,
                                             uint32_t base,
                                             uint32_t num_times) {
  WriteRegisterRangeFromRing(ring, base + 0x4000, num_times);
}

void CommandProcessor::WriteFetchRangeFromRing(xe::RingBuffer* ring,
                                               uint32_t base,
                                               uint32_t num_times) {
  WriteRegisterRangeFromRing(ring, base + 0x4800, num_times);
}

void CommandProcessor::WriteBoolRangeFromRing(xe::RingBuffer* ring,
                                              uint32_t base,
                                              uint32_t num_times) {
  WriteRegisterRangeFromRing(ring, base + 0x4900, num_times);
}

void CommandProcessor::WriteLoopRangeFromRing(xe::RingBuffer* ring,
                                              uint32_t base,
                                              uint32_t num_times) {
  WriteRegisterRangeFromRing(ring, base + 0x4908, num_times);
}

void CommandProcessor::WriteREGISTERSRangeFromRing(xe::RingBuffer* ring,
                                                   uint32_t base,
                                                   uint32_t num_times) {
  WriteRegisterRangeFromRing(ring, base + 0x2000, num_times);
}

void CommandProcessor::WriteALURangeFromMem(uint32_t start_index,
                                            uint32_t* base,
                                            uint32_t num_registers) {
  WriteRegistersFromMem(start_index + 0x4000, base, num_registers);
}

void CommandProcessor::WriteFetchRangeFromMem(uint32_t start_index,
                                              uint32_t* base,
                                              uint32_t num_registers) {
  WriteRegistersFromMem(start_index + 0x4800, base, num_registers);
}

void CommandProcessor::WriteBoolRangeFromMem(uint32_t start_index,
                                             uint32_t* base,
                                             uint32_t num_registers) {
  WriteRegistersFromMem(start_index + 0x4900, base, num_registers);
}

void CommandProcessor::WriteLoopRangeFromMem(uint32_t start_index,
                                             uint32_t* base,
                                             uint32_t num_registers) {
  WriteRegistersFromMem(start_index + 0x4908, base, num_registers);
}

void CommandProcessor::WriteREGISTERSRangeFromMem(uint32_t start_index,
                                                  uint32_t* base,
                                                  uint32_t num_registers) {
  WriteRegistersFromMem(start_index + 0x2000, base, num_registers);
}
XE_NOINLINE
void CommandProcessor::WriteOneRegisterFromRing(uint32_t base,
                                                uint32_t num_times) {
  for (uint32_t m = 0; m < num_times; m++) {
    uint32_t reg_data = reader_.ReadAndSwap<uint32_t>();
    uint32_t target_index = base;
    WriteRegister(target_index, reg_data);
  }
}
void CommandProcessor::MakeCoherent() {
  SCOPE_profile_cpu_f("gpu");

  // Status host often has 0x01000000 or 0x03000000.
  // This is likely toggling VC (vertex cache) or TC (texture cache).
  // Or, it also has a direction in here maybe - there is probably
  // some way to check for dest coherency (what all the COHER_DEST_BASE_*
  // registers are for).
  // Best docs I've found on this are here:
  // https://web.archive.org/web/20160711162346/https://amd-dev.wpengine.netdna-cdn.com/wordpress/media/2013/10/R6xx_R7xx_3D.pdf
  // https://cgit.freedesktop.org/xorg/driver/xf86-video-radeonhd/tree/src/r6xx_accel.c?id=3f8b6eccd9dba116cc4801e7f80ce21a879c67d2#n454

  volatile uint32_t* regs_volatile = register_file_->values;
  auto status_host = xe::memory::Reinterpret<reg::COHER_STATUS_HOST>(
      uint32_t(regs_volatile[XE_GPU_REG_COHER_STATUS_HOST]));
  uint32_t base_host = regs_volatile[XE_GPU_REG_COHER_BASE_HOST];
  uint32_t size_host = regs_volatile[XE_GPU_REG_COHER_SIZE_HOST];

  if (!status_host.status) {
    return;
  }

  const char* action = "N/A";
  if (status_host.vc_action_ena && status_host.tc_action_ena) {
    action = "VC | TC";
  } else if (status_host.tc_action_ena) {
    action = "TC";
  } else if (status_host.vc_action_ena) {
    action = "VC";
  }

  // TODO(benvanik): notify resource cache of base->size and type.
  XELOGGPU("Make {:08X} -> {:08X} ({}b) coherent, action = {}", base_host,
           base_host + size_host, size_host, action);

  // Mark coherent.
  regs_volatile[XE_GPU_REG_COHER_STATUS_HOST] = 0;
}

void CommandProcessor::PrepareForWait() {
  if (zpd_.awaited) {
    PrepareZPDForWait();
  }
  if (viz_.outstanding) {
    PollCompletedSubmission();
  }
}

void CommandProcessor::ReturnFromWait() {}

void CommandProcessor::ResetZPDState() {
  zpd_mode_ = GetZPDMode();
  active_segment_ = {};
  fake_zpd_sample_count_ = 0;
  zpd_force_fake_fallback_ = false;
  // Guest writeback. GetData (usually) wakes on the ZPass lanes and QueryBatch
  // Lock on ZPass_A or StencilFail_B, so those four are written last, in one
  // copy.
  xe_zpd_reset(
      &zpd_, zpd_mode_ == ZPDMode::kStrict, zpd_mode_ == ZPDMode::kFastAlt,
      [](void* user, uint32_t address, const xe_zpd_counts* counts) {
        auto* guest =
            static_cast<CommandProcessor*>(user)
                ->memory_
                ->TranslatePhysical<xenos::xe_gpu_depth_sample_counts*>(
                    address);
        const uint64_t total =
            counts->z_fail + counts->z_pass + counts->stencil_fail;
        guest->Total_A = xe_zpd_half_a(total);
        guest->Total_B = xe_zpd_half_b(total);
        guest->ZFail_A = xe_zpd_half_a(counts->z_fail);
        guest->ZFail_B = xe_zpd_half_b(counts->z_fail);
        xenos::xe_gpu_depth_sample_counts values;
        values.ZPass_A = xe_zpd_half_a(counts->z_pass);
        values.ZPass_B = xe_zpd_half_b(counts->z_pass);
        values.StencilFail_A = xe_zpd_half_a(counts->stencil_fail);
        values.StencilFail_B = xe_zpd_half_b(counts->stencil_fail);
        std::memcpy(&guest->ZPass_A, &values.ZPass_A,
                    sizeof(values) -
                        offsetof(xenos::xe_gpu_depth_sample_counts, ZPass_A));
      },
      this);
}

void CommandProcessor::ResetVIZState() {
  active_segment_.viz = {};
  xe_viz_reset(&viz_);
  draw_util::SetVIZSurveys(false);
}

void CommandProcessor::OnVIZSurveyDraw(bool measured) {
  const reg::PA_SC_VIZ_QUERY viz_query =
      register_file_->Get<reg::PA_SC_VIZ_QUERY>();
  if (viz_query.viz_query_ena) {
    xe_viz_survey(&viz_, viz_query.viz_query_id,
                  measured && active_segment_.segment_active
                      ? active_segment_.viz
                      : xe_viz_none());
  }
}

void CommandProcessor::SyncVIZEnabled() {
  const bool enabled = cvars::occlusion_query_viz;
  if (viz_.enabled == enabled) {
    return;
  }
  if (active_segment_.viz.generation) {
    CloseQuerySegment();
    active_segment_.viz = {};
  }
  xe_viz_enable(&viz_, enabled);
  draw_util::SetVIZSurveys(enabled);
}

bool CommandProcessor::PrepareVIZDraw(uint32_t token) {
  viz_.predicate = {};
  uint32_t id;
  if (!viz_.enabled || !xe_viz_token(token, &id)) {
    return true;
  }
  if (xe_viz_undecided(&viz_, id)) {
    // Pick up resolves that already completed.
    PumpQueryResolves();
  }
  const int verdict = xe_viz_decide(&viz_, id);
  if (verdict == XE_VIZ_DRAW) {
    return true;
  }

  // Only culled or predicated draws pay for the memexport and copy checks.
  // Any unanalyzed memexport shader might export.
  const bool memexport_used_vertex =
      active_vertex_shader_ && (!active_vertex_shader_->is_ucode_analyzed() ||
                                active_vertex_shader_->memexport_eM_written());
  const bool memexport_used_pixel =
      active_pixel_shader_ && (!active_pixel_shader_->is_ucode_analyzed() ||
                               active_pixel_shader_->memexport_eM_written());
  if (memexport_used_vertex || memexport_used_pixel ||
      register_file_->Get<reg::RB_MODECONTROL>().edram_mode ==
          xenos::EdramMode::kCopy) {
    viz_.predicate = {};
    return true;
  }
  return verdict == XE_VIZ_PREDICATE;
}

// Only called by EVENT_WRITE_ZPD. This closes the report's segment since the
// last event and queues its counter snapshot.
void CommandProcessor::QueueZPDReport(uint32_t report_address) {
  if (active_segment_.report) {
    CloseQuerySegment();
  }

  bool awaited = false;
  if (zpd_mode_ == ZPDMode::kStrict) {
    // See EVENT_WRITE_ZPD for additional information on the pending sentinel.
    const uint32_t kPendingSentinel = xe::byte_swap(0xFFFFFEEDu);
    const auto* guest =
        memory_->TranslatePhysical<xenos::xe_gpu_depth_sample_counts*>(
            report_address);
    awaited = guest->ZPass_A == kPendingSentinel ||
              guest->ZFail_A == kPendingSentinel;
  }
  // The fast modes write a guess now and correct it when the real delta lands.
  // Unknown still means visible. Replaying the last real delta for the same
  // report is usually a better guess than one fake sample. fast-alt is the
  // same as fast, but can replay zeroes, which often improves correctness
  // (545107FC, 454108D4, 4D5307D2), but stale zeroes tend to break occlusion
  // culling tests, resulting in popping primitives (4D5308AB, 4D530805).
  xe_zpd_event(&zpd_, report_address, awaited);

  // The next report's segment opens at its first draw.
  // Report runs without draws between them never use any pool slots.
  active_segment_.segment_pending_begin = true;
}

void CommandProcessor::OpenQuerySegment(bool can_close_submission) {
  ActiveQuerySegment& segment = active_segment_;
  if (segment.segment_active || query_segment_opening_ || !CanOpenQuery()) {
    return;
  }
  const bool report =
      zpd_.current.handle && segment.segment_pending_begin && !segment.survey;
  const bool viz = segment.viz.generation;
  if (!report && !viz) {
    return;
  }

  EnsureQueryResources();
  if (!IsQueryPoolReady()) {
    if (viz) {
      xe_viz_lost(&viz_, segment.viz);
    }
    if (report) {
      // Fall back to fake results for the rest of the session.
      zpd_force_fake_fallback_ = true;
      zpd_.current = {};
      segment = {};
    } else {
      segment.viz = {};
    }
    return;
  }

  // Frees any slots from completed submissions before asking for new ones.
  PumpQueryResolves();

  segment.report = report;
  query_segment_opening_ = true;
  QueryOpenResult result = OpenQuery(can_close_submission);
  query_segment_opening_ = false;
  if (result == QueryOpenResult::kPoolExhausted &&
      zpd_mode_ != ZPDMode::kStrict) {
    // Fast modes favor forward progress over accuracy. Report at least one
    // passing sample instead of waiting for a slot to become available.
    if (report) {
      zpd_.current.delta.z_pass =
          std::max<uint64_t>(zpd_.current.delta.z_pass, 1);
      segment.segment_pending_begin = false;
    }
    if (viz) {
      xe_viz_lost(&viz_, segment.viz);
    }
    segment.report = false;
    segment.viz = {};
    return;
  }
  if (result != QueryOpenResult::kOpened) {
    segment.report = false;
    if (result != QueryOpenResult::kDeferred) {
      if (viz) {
        xe_viz_lost(&viz_, segment.viz);
        segment.viz = {};
      }
    }
    // A deferred segment opens at the next opportunity with these consumers.
    return;
  }
  segment.segment_active = true;
  if (report) {
    segment.segment_pending_begin = false;
  }
}

// Closes the active host segment without ending the report.
// BeginQuery/EndQuery can't cross D3D12 command list or Vulkan render pass
// boundaries. The result accumulates across all pieces.
void CommandProcessor::CloseQuerySegment() {
  ActiveQuerySegment& segment = active_segment_;
  if (!segment.segment_active) {
    return;
  }
  uint64_t submission = 0;
  const bool closed = CloseQuery(segment.report ? zpd_.current.handle : 0,
                                 segment.viz, submission);
  if (segment.report && closed) {
    ++zpd_.current.segments;
    zpd_.current.last_submission = submission;
  }
  if (segment.viz.generation) {
    if (closed) {
      xe_viz_closed(&viz_, segment.viz);
    } else {
      // The segment is lost but its draws ran, so the query stays visible.
      xe_viz_lost(&viz_, segment.viz);
    }
  }
  // The report resumes at the next opportunity if this segment counted for
  // it, or if it was still waiting for one around a survey.
  const bool pending_begin = segment.report || segment.segment_pending_begin;
  segment = {};
  segment.segment_pending_begin = pending_begin;
}

void CommandProcessor::UpdateQuerySegment(uint32_t scale_area, bool count_total,
                                          bool survey) {
  ActiveQuerySegment& segment = active_segment_;
  const reg::PA_SC_VIZ_QUERY viz_query =
      register_file_->Get<reg::PA_SC_VIZ_QUERY>();
  const xe_viz_handle viz_active =
      viz_query.viz_query_ena ? xe_viz_measuring(&viz_, viz_query.viz_query_id)
                              : xe_viz_none();
  const bool viz = viz_active.generation != 0;
  // Surveys are killed after hi-Z on hardware, so no report counts them.
  const bool report = !survey && segment.report_measuring();
  if (!segment.report && !report && !viz) {
    return;
  }
  count_total &= report;

  // Close the segment and start a fresh one for this draw when the draw scale
  // or hybrid Total counting changed in the middle of a report, when a report
  // would share a segment with surveys, or when a new ID would inherit earlier
  // draws. Later draws without the ID only err towards visible.
  if (segment.segment_active &&
      ((segment.report &&
        ((segment.scale_area && segment.scale_area != scale_area) ||
         segment.count_total != count_total)) ||
       segment.report != report ||
       (viz && !(segment.viz.id == viz_active.id &&
                 segment.viz.generation == viz_active.generation)))) {
    CloseQuerySegment();
  }

  segment.scale_area = scale_area;
  segment.count_total = count_total;

  if (segment.segment_active) {
    return;
  }
  segment.survey = survey;
  segment.viz = viz_active;
  OpenQuerySegment(false);
}

void CommandProcessor::OnQueryResolved(uint64_t report_handle,
                                       const xe_viz_handle& viz,
                                       const xe_zpd_counts& raw_counts,
                                       uint32_t scale_area) {
  if (report_handle) {
    xe_zpd_answer(&zpd_, report_handle, &raw_counts, scale_area);
  }
  if (viz.generation) {
    xe_viz_answer(&viz_, viz, raw_counts.z_pass != 0);
  }
}

void CommandProcessor::PrepareZPDForWait() {
  PollCompletedSubmission();
  PumpPendingRetire();

  // Draw-less queries still can't be written until the reports ahead resolve.
  const xe_zpd_report* report = xe_zpd_blocking(&zpd_);
  if (!report) {
    return;
  }
  if (AwaitQueryResolve(report->handle, report->last_submission)) {
    PumpPendingRetire();
    return;
  }

  const uint64_t now_ms = Clock::QueryHostUptimeMillis();
  if (!zpd_.stuck_since_ms) {
    zpd_.stuck_since_ms = now_ms;
    return;
  }
  if (now_ms - zpd_.stuck_since_ms < kStrictZPDRetireDeadlineMs) {
    return;
  }
  xe_zpd_give_up(&zpd_);
  PumpPendingRetire();
}

void CommandProcessor::PumpPendingRetire() {
  if (zpd_.count) {
    xe_zpd_retire(&zpd_, Clock::QueryHostUptimeMillis(),
                  kFastZPDRetireDeadlineMs);
  }
}

#define COMMAND_PROCESSOR CommandProcessor
#include "pm4_command_processor_implement.h"
}  // namespace gpu
}  // namespace xe
