/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_KERNEL_STATE_H_
#define XENIA_KERNEL_KERNEL_STATE_H_

#include <atomic>
#include <bitset>
#include <functional>
#include <optional>
#include <mutex>
#include <vector>

#include "libretro/core_dpc_queue.h"
#include "libretro/core_pointer_pool.h"
#include "xenia/base/bit_map.h"
#include "xenia/base/fifo.h"
#include "xenia/base/key_table.h"
#include "xenia/cpu/backend/backend.h"
#include "xenia/cpu/export_resolver.h"
#include "xenia/kernel/blocking_io_call.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/host_signal.h"
#include "xenia/kernel/kernel.h"
#include "xenia/kernel/smc.h"
#include "xenia/kernel/util/kernel_fwd.h"
#include "xenia/kernel/util/native_list.h"
#include "xenia/kernel/util/object_table.h"
#include "xenia/kernel/util/xmp_volume_patch.h"
#include "xenia/kernel/xam/app_manager.h"
#include "xenia/kernel/xam/content_manager.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xconfig.h"
#include "xenia/kernel/xevent.h"
#include "xenia/vfs/virtual_file_system.h"

typedef struct xe_net_watcher xe_net_watcher;

namespace xe {
class ByteStream;
class Emulator;
namespace cpu {
class Processor;
}  // namespace cpu
}  // namespace xe

namespace xe {
namespace kernel {


constexpr fourcc_t kKernelSaveSignature = make_fourcc("KR02");

static constexpr const uint16_t kBaseKernelBuildVersion = 1888;

// (?), used by KeGetCurrentProcessType
constexpr uint32_t X_PROCTYPE_IDLE = 0;
constexpr uint32_t X_PROCTYPE_TITLE = 1;
constexpr uint32_t X_PROCTYPE_SYSTEM = 2;

struct X_KPROCESS {
  X_KSPINLOCK thread_list_spinlock;
  // list of threads in this process, guarded by the spinlock above
  X_LIST_ENTRY thread_list;

  // quantum value assigned to each thread of the process
  xe::be<int32_t> quantum;
  // kernel sets this to point to a section of size 0x2F700 called CLRDATAA,
  // except it clears bit 31 of the pointer. in 17559 the address is 0x801C0000,
  // so it sets this ptr to 0x1C0000
  xe::be<uint32_t> clrdataa_masked_ptr;
  xe::be<uint32_t> thread_count;
  uint8_t process_priority_class;
  uint8_t default_thread_priority;
  uint8_t max_dynamic_priority;
  uint8_t disable_quantum_decay;
  xe::be<uint32_t> kernel_stack_size;
  xe::be<uint32_t> tls_static_data_address;
  xe::be<uint32_t> tls_data_size;
  xe::be<uint32_t> tls_raw_data_size;
  xe::be<uint16_t> tls_slot_size;
  // ExCreateThread calls a subfunc references this field, returns
  // X_STATUS_PROCESS_IS_TERMINATING if true
  uint8_t is_terminating;
  // one of X_PROCTYPE_
  uint8_t process_type;
  xe::be<uint32_t> tls_slot_bitmap[8];
  xe::be<uint32_t> unk_50;
  X_LIST_ENTRY unk_54;
  xe::be<uint32_t> unk_5C;
};
static_assert_size(X_KPROCESS, 0x60);

// structure for KeTimeStampBuindle
// a bit like the timers on KUSER_SHARED on normal win32
// https://www.geoffchappell.com/studies/windows/km/ntoskrnl/inc/api/ntexapi_x/kuser_shared_data/index.htm
struct X_TIME_STAMP_BUNDLE {
  // according to Nukernl these are BE
  uint64_t interrupt_time;
  // i assume system_time is in 100 ns intervals like on win32
  uint64_t system_time;
  uint32_t tick_count;
  uint32_t padding;
};

struct KernelGuestGlobals {
  X_OBJECT_TYPE ExThreadObjectType;
  X_OBJECT_TYPE ExEventObjectType;
  X_OBJECT_TYPE ExMutantObjectType;
  X_OBJECT_TYPE ExSemaphoreObjectType;
  X_OBJECT_TYPE ExTimerObjectType;
  X_OBJECT_TYPE IoCompletionObjectType;
  X_OBJECT_TYPE IoDeviceObjectType;
  X_OBJECT_TYPE IoFileObjectType;
  X_OBJECT_TYPE ObDirectoryObjectType;
  X_OBJECT_TYPE ObSymbolicLinkObjectType;
  // a constant buffer that some object types' "unknown_size_or_object" field
  // points to
  X_DISPATCH_HEADER XboxKernelDefaultObject;
  X_KPROCESS idle_process;    // X_PROCTYPE_IDLE. runs in interrupt contexts. is
                              // also the context the kernel starts in?
  X_KPROCESS title_process;   // X_PROCTYPE_TITLE
  X_KPROCESS system_process;  // X_PROCTYPE_SYSTEM. no idea when this runs. can
                              // create threads in this process with
                              // ExCreateThread and the thread flag 0x2

  // locks.
  X_KSPINLOCK dispatcher_lock;  // called the "dispatcher lock" in nt 3.5 ppc
                                // .dbg file. Used basically everywhere that
                                // DISPATCHER_HEADER'd objects appear
  // this lock is only used in some Ob functions. It's odd that it is used at
  // all, as each table already has its own spinlock.
  X_KSPINLOCK ob_lock;
  X_KSPINLOCK tls_lock;  // protects per-process TLS bitmap allocations

  // if LLE emulating Xam, this is needed or you get an immediate freeze
  X_KEVENT UsbdBootEnumerationDoneEvent;
  // CPUs that take a background-scheduling window, read by
  // KeQueryBackgroundProcessors and written by KeSetBackgroundProcessors.
  // 0x3C (CPUs 2-5) is the console's boot value.
  xe::be<uint32_t> background_processors;
};
struct DPCImpersonationScope {
  uint8_t previous_irql_;
};

struct KernelVersion {
  xe::be<uint16_t> major;
  xe::be<uint16_t> minor;
  xe::be<uint16_t> build;
  xe::be<uint16_t> qfe;

  KernelVersion(uint16_t build_ver = kBaseKernelBuildVersion) {
    major = 2;
    minor = 0;
    build = std::max(kBaseKernelBuildVersion, build_ver);
    qfe = 0;
  }
};

// Called with a title module's title ID and hash right before its patches are
// applied: the libretro core lists that game's patches as core options there
// and selects those that are on, so a change made in the options applies on
// this boot
extern void (*before_title_patches)(uint32_t title_id,
                                    std::optional<uint64_t> hash);

class KernelState {
  // A request and what it runs, in one block.
  struct DeferredOverlapped {
    virtual ~DeferredOverlapped() = default;
    virtual X_RESULT RunRequest(uint32_t& extended_error, uint32_t& length) = 0;
    virtual void AfterRequest() = 0;
    uint32_t overlapped_ptr = 0;
    struct Link : xe_later {
      DeferredOverlapped* request;
    } link;
  };

 public:
  explicit KernelState(Emulator* emulator);
  ~KernelState();

  static KernelState* shared();

  Emulator* emulator() const { return emulator_; }
  Memory* memory() const { return memory_; }
  cpu::Processor* processor() const { return processor_; }
  vfs::VirtualFileSystem* file_system() const { return file_system_; }

  uint32_t title_id() const;
  bool is_title_open() const;
  // The SPA a module carries, in guest memory, or nothing.
  std::span<const uint8_t> module_spa(
      const object_ref<UserModule>& module) const;

  xam::XamState* xam_state() const { return xam_state_.get(); }

  GuestScheduler* guest_scheduler() const { return guest_scheduler_.get(); }
  // Signals the events that titles select for their sockets.
  xe_net_watcher* socket_watcher() const { return socket_watcher_; }

  // Wake boost for a completed file request, NT's IO_DISK_INCREMENT.
  static constexpr uint32_t kIoDiskIncrement = 1;
  // Runs |fn|, a blocking host call such as a file read or open, on an I/O
  // worker while the calling fiber waits on an event its completion signals.
  // Off a fiber or under the global lock it runs inline. With |alertable| a
  // user APC ends one poll of the wait, which still lasts until |fn| is done.
  // |fn| is borrowed, not copied: the caller is here until it has run.
  template <typename Fn>
  void RunBlockingIo(Fn&& fn, GuestScheduler::BlockingCallClass call_class,
                     bool alertable = false) {
    RunBlockingIoCall(BlockingIoCall::Borrow(fn), call_class, alertable);
  }
  // In |lane|, if there is one, after what was there before.
  void RunBlockingIoCall(BlockingIoCall call,
                         GuestScheduler::BlockingCallClass call_class,
                         bool alertable = false,
                         GuestScheduler::CallLane* lane = nullptr);

  SystemManagementController* smc() const { return smc_.get(); }

  xam::AppManager* app_manager() const { return xam_state()->app_manager(); }
  xam::ContentManager* content_manager() const {
    return xam_state()->content_manager();
  }

  XmpVolumePatch* xmp_volume_patch() const { return xmp_volume_patch_.get(); }
  void InitXmpVolumePatch();

  XConfig* xconfig() const { return xconfig_.get(); }

  // Access must be guarded by the global critical region.
  util::ObjectTable* object_table() { return &object_table_; }

  const KernelVersion* GetKernelVersion() const { return &kernel_version_; }

  uint32_t GetSystemProcess() const {
    return kernel_guest_globals_ + offsetof(KernelGuestGlobals, system_process);
  }

  uint32_t GetTitleProcess() const {
    return kernel_guest_globals_ + offsetof(KernelGuestGlobals, title_process);
  }
  // also the "interrupt" process
  uint32_t GetIdleProcess() const {
    return kernel_guest_globals_ + offsetof(KernelGuestGlobals, idle_process);
  }

  uint32_t AllocateTLS(cpu::ppc::PPCContext* context);
  void FreeTLS(cpu::ppc::PPCContext* context, uint32_t slot);

  void RegisterModule(XModule* module);
  void UnregisterModule(XModule* module);
  bool RegisterUserModule(object_ref<UserModule> module);
  bool IsKernelModule(const std::string_view name);
  bool IsModuleLoaded(const std::string_view name);
  object_ref<XModule> GetModule(const std::string_view name,
                                bool user_only = false);

  object_ref<XThread> LaunchModule(object_ref<UserModule> module);
  object_ref<UserModule> GetExecutableModule();
  void SetExecutableModule(object_ref<UserModule> module);
  object_ref<UserModule> LoadUserModule(const std::string_view name,
                                        bool call_entry = true);
  object_ref<UserModule> LoadUserModuleFromMemory(const std::string_view name,
                                                  const void* addr,
                                                  const size_t length);
  X_RESULT FinishLoadingUserModule(const object_ref<UserModule> module,
                                   bool call_entry = true);
  void UnloadUserModule(const object_ref<UserModule>& module,
                        bool call_entry = true);

  object_ref<KernelModule> GetKernelModule(const std::string_view name);
  template <typename T>
  object_ref<KernelModule> LoadKernelModule() {
    auto kernel_module = object_ref<KernelModule>(new T(emulator_, this));
    LoadKernelModule(kernel_module);
    return kernel_module;
  }
  template <typename T>
  object_ref<T> GetKernelModule(const std::string_view name) {
    auto module = GetKernelModule(name);
    return object_ref<T>(reinterpret_cast<T*>(module.release()));
  }

  X_RESULT ApplyTitleUpdate(const object_ref<UserModule> title_module);
  // Terminates a title: Unloads all modules, and kills all guest threads.
  // This DOES NOT RETURN if called from a guest thread!
  void TerminateTitle();

  // Handles a game-requested exit to the dashboard: hands off to the host UI
  // when it registered a handler, otherwise terminates the title.
  // This DOES NOT RETURN.
  void ExitToDashboard();

  // Gracefully stops the dispatch thread. Call before force-terminating
  // threads to avoid corrupting the CV it's blocked on.
  // Once a title is there. What is queued before that waits for it.
  void StartDispatchThread();
  void ShutdownDispatchThread();

  void RegisterThread(XThread* thread);
  void UnregisterThread(XThread* thread);
  void OnThreadExecute(XThread* thread);
  void OnThreadExit(XThread* thread);
  object_ref<XThread> GetThreadByID(uint32_t thread_id);
  // Returns how many there are, of which |ids| has the first |capacity|.
  uint32_t GetThreadIDs(xe::be<uint32_t>* ids, uint32_t capacity);

  void RegisterNotifyListener(XNotifyListener* listener);
  void UnregisterNotifyListener(XNotifyListener* listener);
  void BroadcastNotification(XNotificationID id, uint32_t data);

  util::NativeList* dpc_list() { return &dpc_list_; }

  void CompleteOverlappedEx(uint32_t overlapped_ptr, X_RESULT result,
                            uint32_t extended_error, uint32_t length);

  void CompleteOverlappedImmediate(uint32_t overlapped_ptr, X_RESULT result);
  void CompleteOverlappedImmediateEx(uint32_t overlapped_ptr, X_RESULT result,
                                     uint32_t extended_error, uint32_t length);

  // Runs |run|, an X_RESULT(uint32_t& extended_error, uint32_t& length), on
  // the dispatch thread some time from now, and completes the request with what
  // it says. |after| runs when the title can see that.
  template <typename Run, typename After = void (*)()>
  void CompleteOverlappedDeferredEx(
      Run run, uint32_t overlapped_ptr, After after = [] {}) {
    struct Request : DeferredOverlapped {
      Request(Run&& run, After&& after)
          : run_(std::move(run)), after_(std::move(after)) {}
      X_RESULT RunRequest(uint32_t& extended_error, uint32_t& length) override {
        return run_(extended_error, length);
      }
      void AfterRequest() override { after_(); }
      Run run_;
      After after_;
    };
    DeferOverlapped(std::make_unique<Request>(std::move(run), std::move(after)),
                    overlapped_ptr);
  }

  bool Save(ByteStream* stream);
  bool Restore(ByteStream* stream);

  uint32_t notification_position_ = 2;
  XDeploymentType deployment_type_ = XDeploymentType::kOther;
  // Launch media mount path, titles can repoint GAME: and D: but not this.
  std::string title_mount_path_;

  // CPUs that take a background-scheduling window. Boots to 0x3C like the
  // console, and KeSetBackgroundProcessors moves it.
  uint32_t GetBackgroundProcessors();
  void SetBackgroundProcessors(uint32_t processors);

  uint32_t GetKeTimestampBundle();

  XE_NOINLINE
  XE_COLD
  uint32_t CreateKeTimestampBundle();
  void UpdateKeTimestampBundle();

  void BeginDPCImpersonation(cpu::ppc::PPCContext* context,
                             DPCImpersonationScope& scope);
  void EndDPCImpersonation(cpu::ppc::PPCContext* context,
                           DPCImpersonationScope& end_scope);

  // Queues a KDPC with |arg1| and |arg2| as its system arguments, for an expiry
  // that fires on a host thread: on its target processor's DPC thread if that
  // has started, else on the dispatch thread. A KDPC already queued there is
  // left as it is.
  void QueueDpc(uint32_t dpc_ptr, uint32_t arg1, uint32_t arg2);
  // Dequeues a KDPC QueueDpc queued if it hasn't started.
  bool RemoveDpc(uint32_t dpc_ptr);

  // Starts the scheduler thread that runs DPCs on guest processor |cpu|, if
  // the guest scheduler runs and it hasn't started. Called from guest code,
  // never from a host timer thread.
  void StartProcessorDpcThread(uint8_t cpu);
  // Queues a KDPC to run at DISPATCH_LEVEL on guest processor |cpu|, whose DPC
  // thread has started. The scheduler runs that thread on the processor ahead
  // of lower priority threads, standing in for the console's DPC interrupt.
  // Returns false, leaving its arguments, if the DPC is already queued.
  bool QueueProcessorDpc(uint8_t cpu, uint32_t dpc_ptr, uint32_t arg1,
                         uint32_t arg2);
  // Whether a KDPC waits in guest processor |cpu|'s DPC queue.
  bool IsProcessorDpcQueued(uint8_t cpu, uint32_t dpc_ptr);
  // Dequeues a KDPC QueueProcessorDpc queued if it hasn't run yet.
  bool RemoveProcessorDpc(uint32_t dpc_ptr);

  void EmulateCPInterruptDPC(uint32_t interrupt_callback,
                             uint32_t interrupt_callback_data, uint32_t source,
                             uint32_t cpu);

  void InitializeXbdmCpuCounters();
  std::array<uint32_t, 0x11> xbdm_counters_address = {};

 private:
  void LoadKernelModule(object_ref<KernelModule> kernel_module);
  object_ref<HostSignal> AcquireIoEvent();
  void ReleaseIoEvent(object_ref<HostSignal> event);
  void InitializeProcess(X_KPROCESS* process, uint32_t type,
                         char priority_class, char default_priority,
                         char max_dynamic_priority);
  void SetProcessTLSVars(X_KPROCESS* process, int num_slots, int tls_data_size,
                         int tls_static_data_address);
  void InitializeKernelGuestGlobals();

  std::vector<xam::XCONTENT_AGGREGATE_DATA> FindTitleUpdate(
      const uint32_t title_id) const;
  // Mounts one, which nothing else is as an update, and loads what it has for
  // the module. Null if it has nothing.
  object_ref<UserModule> LoadTitleUpdate(
      const xam::XCONTENT_AGGREGATE_DATA& title_update,
      const object_ref<UserModule>& module);
  // What the mounted one has for the module, or null.
  object_ref<UserModule> LoadUpdateModule(const object_ref<UserModule>& module);
  // The version it makes of the module, or nothing if it is for another build.
  std::optional<uint32_t> UpdateVersion(
      const object_ref<UserModule>& title_module,
      const object_ref<UserModule>& patch_module) const;
  Emulator* emulator_;
  Memory* memory_;
  cpu::Processor* processor_;
  vfs::VirtualFileSystem* file_system_;
  std::unique_ptr<xam::XamState> xam_state_;
  std::unique_ptr<GuestScheduler> guest_scheduler_;
  // Bounded idle ownership cache. Overflow events release their handles; the
  // two-party completion handshake must finish before publication here.
  xe_pointer_pool idle_io_events_;
  std::unique_ptr<SystemManagementController> smc_;
  std::unique_ptr<XmpVolumePatch> xmp_volume_patch_;
  std::unique_ptr<XConfig> xconfig_;

  KernelVersion kernel_version_;

  xe::global_critical_region global_critical_region_;

  // Must be guarded by the global critical region.
  util::ObjectTable object_table_;
  xe::KeyTable<uint32_t, XThread*> threads_by_id_;
  // Not kept alive by it: each takes itself off as it goes.
  xe::Fifo<XNotifyListener*> notify_listeners_;
  bool has_notified_startup_ = false;
  bool has_notified_live_startup_ = false;
  bool has_notified_xmp_startup_ = false;

  object_ref<UserModule> executable_module_;
  std::vector<object_ref<KernelModule>> kernel_modules_;
  std::vector<object_ref<UserModule>> user_modules_;
  uint32_t kernel_guest_globals_ = 0;

  std::atomic<bool> dispatch_thread_running_;
  object_ref<XHostThread> dispatch_thread_;
  // Must be guarded by the global critical region.
  util::NativeList dpc_list_;
  // What the dispatch thread runs: KDPCs at once, and overlapped requests when
  // each is due. A timer expiry queues to it on the host's timer thread.
  xe::threading::Event dispatch_event_{false, false};
  xe_dpc_queue dispatch_dpcs_;
  xe_later_queue dispatch_requests_;
  void RunDispatchThread();
  void RunDispatchDpc(uint32_t dpc_ptr, uint32_t arg1, uint32_t arg2);
  void RunOverlapped(std::unique_ptr<DeferredOverlapped> request);
  void DeferOverlapped(std::unique_ptr<DeferredOverlapped> request,
                       uint32_t overlapped_ptr);

  // DPCs queued to each guest processor and the thread that runs them there.
  struct ProcessorDpcs {
    xe_dpc_queue queue;
    object_ref<HostSignal> event;
    object_ref<XHostThread> thread;
    std::atomic<bool> started{false};
  };
  ProcessorDpcs processor_dpcs_[6];
  void RunProcessorDpcs(uint8_t cpu);

  uint32_t ke_timestamp_bundle_ptr_ = 0;
  xe::threading::TimerRef timestamp_timer_;
  uint32_t quantum_timer_counter_ = 0;
  cpu::backend::GuestTrampolineGroup kernel_trampoline_group_;
  // fixed address referenced by dashboards. Data is currently unknown
  uint32_t strange_hardcoded_page_ = 0x8E038634 & (~0xFFFF);
  uint32_t strange_hardcoded_location_ = 0x8E038634;

  friend class XObject;

 public:
  uint32_t dash_context_ = 0;
  // The guest's object type of a host object's, or 0 for one it has none for.
  uint32_t GuestObjectType(XObject::Type type) const;
  uint32_t GetKernelGuestGlobals() const { return kernel_guest_globals_; }
 private:
  xe_net_watcher* socket_watcher_ = nullptr;
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_KERNEL_STATE_H_
