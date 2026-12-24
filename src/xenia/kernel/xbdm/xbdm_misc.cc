/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xbdm/xbdm_misc.h"
#include "xenia/base/logging.h"
#include "xenia/base/string_util.h"
#include "xenia/cpu/processor.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xbdm/xbdm_private.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_memory.h"
#include "xenia/kernel/xthread.h"
#include "xenia/vfs/devices/host_path_device.h"
#include "xenia/xbox.h"

DECLARE_bool(debug);

DEFINE_bool(force_mount_devkit, false, "Force devkit mount", "Storage");

DEFINE_int32(
    console_type, -1,
    "Console Type Identifier: -1 - Retail, 0 - Development Kit, 1 - Test Kit",
    "Kernel");

namespace xe {
namespace kernel {
namespace xbdm {

dword_result_t DmAllocatePool_entry(dword_t bytes) {
  return kernel_memory()->SystemHeapAlloc(bytes);
};
DECLARE_XBDM_EXPORT1(DmAllocatePool, kDebug, kImplemented);

dword_result_t DmFreePool_entry(lpvoid_t data_ptr) {
  kernel_state()->memory()->SystemHeapFree(data_ptr.guest_address());

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmFreePool, kDebug, kImplemented);

dword_result_t DmGetXboxName_entry(lpstring_t name_ptr,
                                   lpdword_t max_name_size_ptr) {
  if (!name_ptr || !max_name_size_ptr) {
    return X_E_INVALIDARG;
  }

  const size_t xbox_name_size =
      xe::string_util::size_in_bytes(DmXboxName, true);

  if (xbox_name_size > *max_name_size_ptr) {
    return XBDM_BUFFER_TOO_SMALL;
  }

  xe::string_util::copy_truncating(name_ptr, DmXboxName, xbox_name_size);

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmGetXboxName, kDebug, kImplemented)

dword_result_t DmGetConsoleType_entry(lpdword_t console_type_out) {
  if (!console_type_out) {
    return X_E_INVALIDARG;
  }

  *console_type_out = static_cast<uint32_t>(cvars::console_type);

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmGetConsoleType, kDebug, kImplemented);

dword_result_t DmIsDebuggerPresent_entry() {
  return static_cast<uint32_t>(cvars::debug);
}
DECLARE_XBDM_EXPORT1(DmIsDebuggerPresent, kDebug, kStub);

dword_result_t DmSendNotificationString_entry(lpstring_t notify_string_ptr) {
  if (!notify_string_ptr) {
    return X_E_INVALIDARG;
  }

  XELOGI("(DmSendNotificationString) {}", notify_string_ptr.value());

  if (cpu::DebugListener* listener =
          kernel_state()->processor()->debug_listener()) {
    listener->OnDebugPrint(notify_string_ptr.value());
  }

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmSendNotificationString, kDebug, kStub);

uint32_t DmRegisterCommandProcessorEx(char* cmd_handler_name_ptr,
                                      xe::be<uint32_t>* handler_fn,
                                      uint32_t thread) {
  if (!cmd_handler_name_ptr) {
    return X_E_INVALIDARG;
  }

  return XBDM_SUCCESSFUL;
}

dword_result_t DmRegisterCommandProcessor_entry(lpstring_t cmd_handler_name_ptr,
                                                lpdword_t handler_fn) {
  // Return success to prevent some games from crashing
  return DmRegisterCommandProcessorEx(cmd_handler_name_ptr, handler_fn, 0);
}
DECLARE_XBDM_EXPORT1(DmRegisterCommandProcessor, kDebug, kStub);

dword_result_t DmRegisterCommandProcessorEx_entry(
    lpstring_t cmd_handler_name_ptr, lpdword_t handler_fn, dword_t thread) {
  // Return success to prevent some games from stalling
  return DmRegisterCommandProcessorEx(cmd_handler_name_ptr, handler_fn, thread);
}
DECLARE_XBDM_EXPORT1(DmRegisterCommandProcessorEx, kDebug, kStub);

dword_result_t DmCaptureStackBackTrace_entry(dword_t frames_to_capture,
                                             lpvoid_t backtrace_ptr) {
  if (!backtrace_ptr || frames_to_capture > MAX_FRAMES_TO_CAPTURE) {
    return X_E_INVALIDARG;
  }

  backtrace_ptr.Zero(frames_to_capture * sizeof(uint32_t));

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT2(DmCaptureStackBackTrace, kDebug, kStub, kHighFrequency);

dword_result_t DmWalkLoadedModules_entry(
    lpdword_t walk_modules_ptr, pointer_t<DMN_MODULE_LOAD> module_load_ptr) {
  if (!walk_modules_ptr || !module_load_ptr) {
    return X_E_INVALIDARG;
  }

  module_load_ptr.Zero();

  // Some games will loop forever unless this code is returned
  return XBDM_ENDOFLIST;
}
DECLARE_XBDM_EXPORT1(DmWalkLoadedModules, kDebug, kStub);

dword_result_t DmCloseLoadedModules_entry(lpdword_t walk_modules_ptr) {
  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmCloseLoadedModules, kDebug, kStub);

dword_result_t DmMapDevkitDrive_entry(const ppc_context_t& ctx) {
  if (cvars::force_mount_devkit) {
    return 0;
  }

  auto devkit_device =
      std::make_unique<xe::vfs::HostPathDevice>("\\DEVKIT", "devkit", false);

  auto fs = kernel_state()->file_system();

  if (!devkit_device->Initialize()) {
    XELOGE("Unable to scan devkit path");
    return XBDM_UNSUCCESSFUL;
  }

  if (!fs->RegisterDevice(std::move(devkit_device))) {
    XELOGE("Unable to register devkit path");
    return XBDM_UNSUCCESSFUL;
  }

  fs->RegisterSymbolicLink("DEVKIT:", "\\DEVKIT");
  fs->RegisterSymbolicLink("e:", "\\DEVKIT");
  return 0;
}
DECLARE_XBDM_EXPORT1(DmMapDevkitDrive, kDebug, kImplemented);

dword_result_t DmFindPdbSignature_entry(
    lpvoid_t base_address, pointer_t<DM_PDB_SIGNATURE> pdb_signature_ptr) {
  if (!base_address || !pdb_signature_ptr) {
    return X_E_INVALIDARG;
  }

  pdb_signature_ptr.Zero();

  return X_ERROR_INVALID_PARAMETER;
}
DECLARE_XBDM_EXPORT1(DmFindPdbSignature, kDebug, kStub);

dword_result_t DmGetXbeInfo_entry(lpstring_t name,
                                  pointer_t<DM_XBE> xbe_info_ptr) {
  if (!xbe_info_ptr) {
    return X_E_INVALIDARG;
  }

  xbe_info_ptr.Zero();

  // TODO(gibbed): 4D5307DC appears to expect this as success?
  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmGetXbeInfo, kDebug, kStub);

dword_result_t DmGetConsoleDebugMemoryStatus_entry(
    lpdword_t memory_config_ptr) {
  if (!memory_config_ptr) {
    return X_E_INVALIDARG;
  }

  *memory_config_ptr = DM_CONSOLEMEMCONFIG_NOADDITIONALMEM;

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmGetConsoleDebugMemoryStatus, kDebug, kStub);

dword_result_t DmGetSystemInfo_entry(pointer_t<XBDM_SYSTEM_INFO> info) {
  if (!info) {
    return X_E_INVALIDARG;
  }

  info->base_kernel_version.major = info->kernel_version.major = 2;
  info->base_kernel_version.minor = info->kernel_version.minor = 0;
  info->base_kernel_version.qfe = info->kernel_version.qfe = 0;

  info->base_kernel_version.build = kBaseKernelBuildVersion;
  info->kernel_version.build = kernel_state()->GetKernelVersion()->build;

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmGetSystemInfo, kDebug, kStub);

// Both ranges are the title's, which may name memory it does not have.
static uint32_t CopyDebugMemory(uint32_t dest, uint32_t src, uint32_t size,
                                xe::be<uint32_t>* bytes_copied) {
  if (!dest || !src || !size) {
    return X_E_INVALIDARG;
  }

  if (bytes_copied) {
    *bytes_copied = 0;
  }

  auto memory = kernel_memory();
  if (memory->QueryRangeAccess(dest, size) != memory::PageAccess::kReadWrite ||
      memory->QueryRangeAccess(src, size) == memory::PageAccess::kNoAccess) {
    XELOGE("DmSetMemory/DmGetMemory: can't copy {} bytes from {:08X} to {:08X}",
           size, src, dest);
    return XBDM_UNSUCCESSFUL;
  }

  std::memmove(memory->TranslateVirtual(dest), memory->TranslateVirtual(src),
               size);

  if (bytes_copied) {
    *bytes_copied = size;
  }

  return XBDM_SUCCESSFUL;
}

dword_result_t DmSetMemory_entry(lpvoid_t dest_ptr, dword_t buf_size,
                                 lpvoid_t src_ptr, lpdword_t bytes_written) {
  return CopyDebugMemory(dest_ptr.guest_address(), src_ptr.guest_address(),
                         buf_size, bytes_written);
}
DECLARE_XBDM_EXPORT1(DmSetMemory, kDebug, kImplemented);

dword_result_t DmGetMemory_entry(lpvoid_t src_ptr, dword_t buf_size,
                                 lpvoid_t dest_ptr, lpdword_t bytes_written) {
  return CopyDebugMemory(dest_ptr.guest_address(), src_ptr.guest_address(),
                         buf_size, bytes_written);
}
DECLARE_XBDM_EXPORT1(DmGetMemory, kDebug, kImplemented);

dword_result_t DmGetThreadInfoEx_entry(
    dword_t thread_id, pointer_t<DM_THREAD_INFO_EX> thread_info) {
  if (!thread_info) {
    return X_E_INVALIDARG;
  }

  thread_info.Zero();

  auto thread = kernel_state()->GetThreadByID(thread_id);

  if (!thread) {
    return XBDM_UNSUCCESSFUL;
  }

  // Kept with the thread: a title that polls this used up a page a call.
  const uint32_t thread_info_address = thread->GetDebugInfoAddress();
  if (!thread_info_address) {
    return XBDM_UNSUCCESSFUL;
  }

  // The four words, then the name.
  auto words = kernel_state()->memory()->TranslateVirtual<xe::be<uint32_t>*>(
      thread_info_address);
  const uint32_t tls_base_address = thread_info_address;
  const uint32_t start_address = thread_info_address + 4;
  const uint32_t stack_base_address = thread_info_address + 8;
  const uint32_t stack_limit_address = thread_info_address + 12;
  words[0] = thread->pcr_ptr();
  words[1] = thread->start_address();
  words[2] = thread->stack_base();
  words[3] = thread->stack_limit();

  const std::string name = thread->name();
  const uint32_t thread_name_address = thread_info_address + 16;
  const uint32_t thread_name_size = static_cast<uint32_t>(
      std::min<size_t>(name.size() + 1, XThread::kDebugInfoSize - 16));
  xe::string_util::copy_truncating(reinterpret_cast<char*>(words + 4), name,
                                   thread_name_size);

  thread_info->size = sizeof(DM_THREAD_INFO_EX);
  thread_info->suspend_count = thread->suspend_count();
  thread_info->priority = thread->priority();
  thread_info->tls_base_ptr = tls_base_address;
  thread_info->start_ptr = start_address;
  thread_info->stack_base_ptr = stack_base_address;
  thread_info->stack_limit_ptr = stack_limit_address;
  thread_info->create_time = thread->creation_time();
  thread_info->stack_slack_space = 0;
  thread_info->thread_name_ptr = thread_name_address;
  thread_info->thread_name_length = thread_name_size;
  thread_info->current_processor = 0;

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmGetThreadInfoEx, kDebug, kSketchy);

dword_result_t DmGetThreadList_entry(lpdword_t thread_ids_ptr,
                                     lpdword_t thread_ids_size_ptr) {
  if (!thread_ids_ptr || !thread_ids_size_ptr) {
    return X_E_INVALIDARG;
  }

  const uint32_t array_entries = *thread_ids_size_ptr;

  auto thread_ids = kernel_state()->GetAllThreadIDs();
  uint32_t thread_ids_count = static_cast<uint32_t>(thread_ids.size());

  if (thread_ids_count > array_entries) {
    return XBDM_BUFFER_TOO_SMALL;
  }

  // The number is the title's: a list is cleared only where all of it is.
  if (array_entries > UINT32_MAX / sizeof(uint32_t) ||
      kernel_memory()->QueryRangeAccess(thread_ids_ptr.guest_address(),
                                        array_entries * sizeof(uint32_t)) !=
          memory::PageAccess::kReadWrite) {
    return X_E_INVALIDARG;
  }

  std::memset(thread_ids_ptr, 0, array_entries * sizeof(uint32_t));

  for (uint32_t i = 0; const auto thread_id : thread_ids) {
    thread_ids_ptr[i] = thread_id;
    i++;
  }

  *thread_ids_size_ptr = thread_ids_count;

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmGetThreadList, kDebug, kImplemented);

dword_result_t DmSuspendThread_entry(dword_t thread_id) {
  auto thread = kernel_state()->GetThreadByID(thread_id);

  if (!thread) {
    return XBDM_UNSUCCESSFUL;
  }

  X_STATUS result = thread->Suspend();

  if (XFAILED(result)) {
    return XBDM_UNSUCCESSFUL;
  }

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmSuspendThread, kDebug, kImplemented);

dword_result_t DmResumeThread_entry(dword_t thread_id) {
  auto thread = kernel_state()->GetThreadByID(thread_id);

  if (!thread) {
    return XBDM_UNSUCCESSFUL;
  }

  X_STATUS result = thread->Resume();

  if (XFAILED(result)) {
    return XBDM_UNSUCCESSFUL;
  }

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmResumeThread, kDebug, kImplemented);

dword_result_t DmOpenNotificationSession_entry(dword_t flags,
                                               lpvoid_t dmn_session_ptr) {
  if (!dmn_session_ptr) {
    return X_E_INVALIDARG;
  }

  *dmn_session_ptr = 0;

  // Prevents 555308C2 from crashing
  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmOpenNotificationSession, kDebug, kStub);

dword_result_t DmNotify_entry(lpvoid_t dmn_session_ptr, dword_t notification,
                              lpvoid_t callback_ptr) {
  if (!dmn_session_ptr) {
    return X_E_INVALIDARG;
  }

  // Prevents 555308C2 from crashing
  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmNotify, kDebug, kStub);

dword_result_t DmStartProfiling_entry(lpstring_t log_file_name_ptr,
                                      dword_t buffer_size) {
  if (!log_file_name_ptr) {
    return X_E_INVALIDARG;
  }

  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmStartProfiling, kDebug, kStub);

dword_result_t DmStopProfiling_entry() { return XBDM_SUCCESSFUL; }
DECLARE_XBDM_EXPORT1(DmStopProfiling, kDebug, kStub);

dword_result_t DmSetProfilingOptions_entry(dword_t flags) {
  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmSetProfilingOptions, kDebug, kStub);

dword_result_t DmSetDumpMode_entry(dword_t dump_mode) {
  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmSetDumpMode, kDebug, kStub);

struct X_DM_QUERY_MEMORY_STATISTICS_RESULT {
  xe::be<uint32_t> size;
  xe::be<uint32_t> total_pages;
  xe::be<uint32_t> available_pages;
  xe::be<uint32_t> stack_pages;
  xe::be<uint32_t> virtual_page_table_pages;
  xe::be<uint32_t> system_page_table_pages;
  xe::be<uint32_t> pool_pages;
  xe::be<uint32_t> virtual_mapped_pages;
  xe::be<uint32_t> image_pages;
  xe::be<uint32_t> file_cache_pages;
  xe::be<uint32_t> contiguous_pages;
  xe::be<uint32_t> debugger_pages;
};
static_assert_size(X_DM_QUERY_MEMORY_STATISTICS_RESULT, 48);

dword_result_t DmQueryTitleMemoryStatistics_entry(
    pointer_t<X_DM_QUERY_MEMORY_STATISTICS_RESULT> stats_ptr) {
  if (!stats_ptr || stats_ptr->size != sizeof(X_DM_QUERY_MEMORY_STATISTICS_RESULT)) {
    return X_E_INVALIDARG;
  }

  xe::kernel::xboxkrnl::X_MM_QUERY_STATISTICS_RESULT stats;
  stats.size = sizeof(xe::kernel::xboxkrnl::X_MM_QUERY_STATISTICS_RESULT);
  dword_result_t result = xe::kernel::xboxkrnl::xeMmQueryStatistics(&stats);
  if (XFAILED(result)) {
    return X_HRESULT_FROM_NT(result);
  }

  stats_ptr->available_pages = stats.title.available_pages;
  stats_ptr->stack_pages = stats.title.stack_pages;
  stats_ptr->virtual_page_table_pages = stats.title.page_table_pages;
  stats_ptr->system_page_table_pages = 0;
  stats_ptr->pool_pages = stats.title.pool_pages;
  stats_ptr->virtual_mapped_pages =
      stats.title.heap_pages + stats.title.virtual_pages;
  stats_ptr->image_pages = stats.title.image_pages;
  stats_ptr->file_cache_pages = stats.title.cache_pages;
  stats_ptr->contiguous_pages = stats.title.physical_pages;
  stats_ptr->debugger_pages = 0;
  stats_ptr->total_pages =
      stats_ptr->available_pages + stats_ptr->stack_pages +
      stats_ptr->virtual_page_table_pages + stats_ptr->pool_pages +
      stats_ptr->virtual_mapped_pages + stats_ptr->image_pages +
      stats_ptr->file_cache_pages + stats_ptr->contiguous_pages;
  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmQueryTitleMemoryStatistics, kDebug, kStub);

dword_result_t DmIsFastCAPEnabled_entry() { return XBDM_UNSUCCESSFUL; }
DECLARE_XBDM_EXPORT1(DmIsFastCAPEnabled, kDebug, kStub);

dword_result_t DmPMCInstallAndStart_entry(dword_t group_setup) {
  // Not initialized, so let's initialize it
  if (kernel_state()->xbdm_counters_address[0] == 0) {
    kernel_state()->InitializeXbdmCpuCounters();
  }
  return XBDM_SUCCESSFUL;
}
DECLARE_XBDM_EXPORT1(DmPMCInstallAndStart, kDebug, kSketchy);

dword_result_t DmPMCGetCounterName_entry(dword_t counter_id) {
  // This returns pointer to already preallocated string with counter names.
  // We should make allocation somewhere during xbdm initialization once
  return kernel_state()->xbdm_counters_address
      [counter_id < 0x10 ? static_cast<uint32_t>(counter_id) : 0x10];
}
DECLARE_XBDM_EXPORT1(DmPMCGetCounterName, kDebug, kSketchy);

void __CAP_Start_Profiling_entry(dword_t a1, dword_t a2) {}

DECLARE_XBDM_EXPORT1(__CAP_Start_Profiling, kDebug, kStub);

void __CAP_End_Profiling_entry() {}

DECLARE_XBDM_EXPORT1(__CAP_End_Profiling, kDebug, kStub);

void __CAP_Enter_Function_entry() {}

DECLARE_XBDM_EXPORT1(__CAP_Enter_Function, kDebug, kStub);

void __CAP_Exit_Function_entry() {}

DECLARE_XBDM_EXPORT1(__CAP_Exit_Function, kDebug, kStub);

}  // namespace xbdm
}  // namespace kernel
}  // namespace xe

DECLARE_XBDM_EMPTY_REGISTER_EXPORTS(Misc);
