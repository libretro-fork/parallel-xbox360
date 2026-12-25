// The JIT itself, with the core's own objects (tools/tests/jit_smoke.mk): guest
// functions are compiled and run, each from its own address so that the
// emitter's per-function state (labels, tail code) is taken up again a few
// hundred times, and each called again once compiled. Before that, the
// emulator's fatal errors: with a handler they must not end the process, and
// two compiler passes on functions built here, whose tables live in the
// compiler's scratch arena.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <thread>

#include "libretro/core_app_messages.h"
#include "libretro/core_content_name.h"
#include "libretro/core_guest_lock.h"
#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/base/platform.h"
#include "xenia/base/string_util.h"
#include "xenia/cpu/backend/backend.h"
#include "xenia/cpu/export_resolver.h"
#if XE_ARCH_AMD64
#include "xenia/cpu/backend/x64/x64_backend.h"
#elif XE_ARCH_ARM64
#include "xenia/cpu/backend/a64/a64_backend.h"
#endif
#include "xenia/cpu/compiler/compiler.h"
#include "xenia/cpu/compiler/passes/control_flow_analysis_pass.h"
#include "xenia/cpu/compiler/passes/dead_cr_store_elimination_pass.h"
#include "xenia/cpu/compiler/passes/simplification_pass.h"
#include "xenia/cpu/function.h"
#include "xenia/cpu/hir/hir_builder.h"
#include "xenia/cpu/module.h"
#include "xenia/cpu/ppc/ppc_context.h"
#include "xenia/cpu/processor.h"
#include "xenia/cpu/raw_module.h"
#include "xenia/cpu/thread_state.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/util/object_table.h"
#include "xenia/kernel/xam/apps/xmp_app.h"
#include "xenia/kernel/xam/content_manager.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_strings.h"
#include "xenia/kernel/xenumerator.h"
#include "libretro/core_account.h"
#include "libretro/core_user_data.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/user_settings.h"
#include "xenia/kernel/xam/achievement_manager.h"
#include "xenia/kernel/xam/xdbf/gpd_info_profile.h"
#include "xenia/kernel/xam/xdbf/gpd_info_title.h"
#include "xenia/kernel/xam/xdbf/spa_info.h"
#include "xenia/kernel/xconfig.h"
#include "xenia/kernel/xevent.h"
#include "xenia/kernel/xobject.h"
#include "xenia/memory.h"

namespace {

constexpr uint32_t kCodeBase = 0x82000000;
constexpr uint32_t kCodeSize = 0x10000;
constexpr uint32_t kFunctions = 300;
// More of the same after those, which two threads race to compile.
constexpr uint32_t kRacedFunctions = 200;
constexpr uint32_t kStride = 0x80;
constexpr uint32_t kCallerOffset = 0x40;

// r3 = 1 + 2 + ... + r3, as a loop: three blocks and a backward branch.
const uint32_t kSum[] = {
    0x38800000,  // li r4, 0
    0x7C841A14,  // add r4, r4, r3
    0x3463FFFF,  // addic. r3, r3, -1
    0x4082FFF8,  // bne -8
    0x7C832378,  // mr r3, r4
    0x4E800020,  // blr
};

// r3 = sum(r3) + 1: a frame on the guest stack and a call between two
// compiled functions.
const uint32_t kCaller[] = {
    0x7C0802A6,  // mflr r0
    0x9001FFF8,  // stw r0, -8(r1)
    0x9421FFA0,  // stwu r1, -96(r1)
    0x48000001,  // bl sum (displacement filled in)
    0x38630001,  // addi r3, r3, 1
    0x38210060,  // addi r1, r1, 96
    0x8001FFF8,  // lwz r0, -8(r1)
    0x7C0803A6,  // mtlr r0
    0x4E800020,  // blr
};

// What the libretro core does with the emulator's fatal errors, in small: the
// message is taken and the process goes on.
std::atomic<int> fatal_reports{0}, fatal_parks{0}, fatal_returned{0};
char fatal_text[64];

void OnFatalError(const char* text, size_t size, int park) {
  if (park) {
    fatal_parks.fetch_add(1);
    return;
  }
  const size_t length = size < sizeof(fatal_text) - 1 ? size
                                                      : sizeof(fatal_text) - 1;
  std::memcpy(fatal_text, text, length);
  fatal_text[length] = '\0';
  fatal_reports.fetch_add(1);
}

// False if a fatal error ends the process (it does not come back to say so),
// fails to reach the handler, or lets a thread that must not go on go on.
bool FatalErrorsStayInProcess() {
  xe::SetFatalErrorHandler(OnFatalError);
  xe::FatalError("reported and returned from");
  if (fatal_reports.load() != 1 ||
      std::strcmp(fatal_text, "reported and returned from")) {
    return false;
  }
  std::thread([] {
    xe::FatalErrorNoReturn("parked");
    fatal_returned.store(1);
  }).detach();
  while (!fatal_parks.load()) {
    std::this_thread::yield();
  }
  // The thread is past its handler and stays in FatalErrorNoReturn; the
  // rest of the test, a few hundred compiles, runs with it there.
  return fatal_parks.load() == 1 && fatal_reports.load() == 1;
}

// A symbol one thread is in the middle of declaring, then of defining, is
// waited for by another that asks the module for it, and what the second
// gets is the status the first leaves.
bool SymbolWaitsEndWithItsStatus(xe::cpu::Module* module, uint32_t address) {
  using Status = xe::cpu::Symbol::Status;
  xe::cpu::Function* function = nullptr;
  if (module->DeclareFunction(address, &function) != Status::kNew ||
      !function || function->status() != Status::kDeclaring) {
    return false;
  }
  for (int phase = 0; phase < 2; ++phase) {
    if (phase && module->DefineFunction(function) != Status::kNew) {
      return false;
    }
    const Status busy = phase ? Status::kDefining : Status::kDeclaring;
    const Status done = phase ? Status::kDefined : Status::kDeclared;
    if (function->status() != busy) {
      return false;
    }
    std::atomic<int> asking{0};
    Status seen = Status::kNew;
    std::thread other([&] {
      asking.store(1);
      if (phase) {
        seen = module->DefineFunction(function);
      } else {
        xe::cpu::Function* same = nullptr;
        seen = module->DeclareFunction(address, &same);
        if (same != function) {
          seen = Status::kFailed;
        }
      }
    });
    // Let it get as far as waiting; right either way, this only makes the
    // wait the likely case.
    while (!asking.load()) {
      std::this_thread::yield();
    }
    for (int i = 0; i < 2000; ++i) {
      std::this_thread::yield();
    }
    function->set_status(done);
    other.join();
    if (seen != done) {
      return false;
    }
  }
  return true;
}

bool Commit(xe::Memory* memory, uint32_t address, uint32_t size) {
  return memory->LookupHeap(address)->AllocFixed(
      address, size, 0,
      xe::kMemoryAllocationReserve | xe::kMemoryAllocationCommit,
      xe::kMemoryProtectRead | xe::kMemoryProtectWrite);
}

// Host calls posted from records in their callers' frames, on both kinds of
// worker and from several threads at once: each runs once, and nothing reads a
// record after its call has been entered, when the frame may be gone.
std::atomic<int> late_record_use{0};
void LateRecordUse(void*) { late_record_use.store(1); }

bool HostCallRecordsStayTheCallers() {
  using xe::kernel::GuestScheduler;
  constexpr int kThreads = 4;
  constexpr int kCalls = 5000;
  GuestScheduler scheduler(nullptr);
  std::atomic<uint64_t> sum{0};
  std::atomic<uint64_t> owned_sum{0};
  std::atomic<int> owned_left{kThreads * kCalls};
  struct Frame {
    GuestScheduler::HostCall record;
    std::atomic<uint64_t>* sum;
    uint64_t value;
    std::atomic<int> done;
  };
  auto poster = [&](int thread) {
    for (int i = 0; i < kCalls; ++i) {
      Frame frame;
      frame.sum = &sum;
      frame.value = uint64_t(i) + 1;
      frame.done.store(0);
      frame.record.invoke = [](void* context) {
        Frame* posted = static_cast<Frame*>(context);
        posted->sum->fetch_add(posted->value);
        // The last touch: the poster may take the frame back from here.
        posted->done.store(1, std::memory_order_release);
      };
      frame.record.context = &frame;
      const auto call_class = ((i + thread) & 1)
                                  ? GuestScheduler::BlockingCallClass::kSerial
                                  : GuestScheduler::BlockingCallClass::kConcurrent;
      scheduler.PostHostCallRecord(&frame.record, call_class);
      while (!frame.done.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      // The frame is the poster's again. A worker still reading the record
      // would find this in it.
      frame.record.invoke = &LateRecordUse;
      frame.record.context = nullptr;
      std::memset(&frame.record.message, 0xDD, sizeof(frame.record.message));
      std::this_thread::yield();

      // And a closure the scheduler owns, with more in it than fits in place.
      uint64_t a = frame.value, b = 2, c = 3, d = 4;
      scheduler.PostHostCall(
          [&owned_sum, &owned_left, a, b, c, d]() {
            owned_sum.fetch_add(a + b + c + d - 9);
            owned_left.fetch_sub(1);
          },
          call_class);
    }
  };
  std::thread threads[kThreads];
  for (int i = 0; i < kThreads; ++i) {
    threads[i] = std::thread(poster, i);
  }
  for (auto& thread : threads) {
    thread.join();
  }
  while (owned_left.load() > 0) {
    std::this_thread::yield();
  }
  const uint64_t want = uint64_t(kThreads) * kCalls * (kCalls + 1) / 2;
  return sum.load() == want && owned_sum.load() == want &&
         !late_record_use.load();
}

// Whether a load of FPR 1 at the function's last block is proven never to be
// a denormal, for a function of this shape:
//   entry:  f1 = 1.5;  if (cr6.eq) goto join
//   middle: f1 = |middle_stores_sum| ? f2 + f3 : 2.5;  [debug break]
//   join:   load f1;  [if (cr6.eq) goto join];  return
bool JoinLoadIsProvenClean(xe::cpu::compiler::Compiler* compiler,
                           bool middle_stores_sum, bool middle_breaks,
                           bool join_loops) {
  using namespace xe::cpu::hir;
  const size_t f = offsetof(xe::cpu::ppc::PPCContext, f);
  const size_t cr6 = offsetof(xe::cpu::ppc::PPCContext, cr6);
  HIRBuilder builder;
  builder.MakeCurrent();
  Label* join = builder.NewLabel();
  Label* middle = builder.NewLabel();
  builder.StoreContext(f + 8, builder.LoadConstantFloat64(1.5));
  builder.BranchTrue(builder.LoadContext(cr6 + 2, INT8_TYPE), join);
  builder.MarkLabel(middle);
  if (middle_stores_sum) {
    builder.StoreContext(f + 8,
                         builder.Add(builder.LoadContext(f + 16, FLOAT64_TYPE),
                                     builder.LoadContext(f + 24, FLOAT64_TYPE)));
  } else {
    builder.StoreContext(f + 8, builder.LoadConstantFloat64(2.5));
  }
  if (middle_breaks) {
    builder.DebugBreak();
  }
  builder.MarkLabel(join);
  Value* loaded = builder.LoadContext(f + 8, FLOAT64_TYPE);
  // Kept alive, so no simplification drops the load.
  builder.StoreContext(f + 32, loaded);
  if (join_loops) {
    builder.BranchTrue(builder.LoadContext(cr6 + 2, INT8_TYPE), join);
  }
  builder.Return();

  xe::cpu::compiler::passes::SimplificationPass pass;
  pass.Initialize(compiler);
  compiler->scratch_arena()->Reset();
  bool changed = false;
  pass.Run(&builder, changed);
  return (loaded->flags & VALUE_NEVER_F64_DENORMAL) != 0;
}

// How many of the stores to cr0.lt are left in:
//   entry:  cr0.lt = 0;  cr0.lt = 1;  [load cr0.lt];  if (cr6.eq) goto last
//   next:   cr0.lt = 0;  goto last
//   last:   [load cr0.lt];  cr0.lt = 1;  return
size_t CRStoresKept(xe::cpu::compiler::Compiler* compiler, bool entry_reads,
                    bool last_reads) {
  using namespace xe::cpu::hir;
  const size_t cr0 = offsetof(xe::cpu::ppc::PPCContext, cr0);
  const size_t cr6 = offsetof(xe::cpu::ppc::PPCContext, cr6);
  const size_t r = offsetof(xe::cpu::ppc::PPCContext, r);
  HIRBuilder builder;
  builder.MakeCurrent();
  Label* last = builder.NewLabel();
  Label* next = builder.NewLabel();
  builder.StoreContext(cr0, builder.LoadZeroInt8());
  builder.StoreContext(cr0, builder.LoadConstantInt8(1));
  if (entry_reads) {
    builder.StoreContext(r + 8 * 5, builder.ZeroExtend(
                                        builder.LoadContext(cr0, INT8_TYPE),
                                        INT64_TYPE));
  }
  builder.BranchTrue(builder.LoadContext(cr6 + 2, INT8_TYPE), last);
  builder.MarkLabel(next);
  builder.StoreContext(cr0, builder.LoadZeroInt8());
  builder.Branch(last);
  builder.MarkLabel(last);
  if (last_reads) {
    builder.StoreContext(r + 8 * 6, builder.ZeroExtend(
                                        builder.LoadContext(cr0, INT8_TYPE),
                                        INT64_TYPE));
  }
  builder.StoreContext(cr0, builder.LoadConstantInt8(1));
  builder.Return();

  xe::cpu::compiler::passes::ControlFlowAnalysisPass edges;
  edges.Initialize(compiler);
  compiler->scratch_arena()->Reset();
  edges.Run(&builder);
  xe::cpu::compiler::passes::DeadCRStoreEliminationPass pass;
  pass.Initialize(compiler);
  compiler->scratch_arena()->Reset();
  pass.Run(&builder);
  size_t kept = 0;
  for (Block* block = builder.first_block(); block; block = block->next) {
    for (Instr* i = block->instr_head; i; i = i->next) {
      if (i->GetOpcodeNum() == OPCODE_STORE_CONTEXT &&
          static_cast<size_t>(i->src1.offset) == cr0) {
        ++kept;
      }
    }
  }
  return kept;
}

// The kernel's handle table with objects that are nothing but objects: the
// handles it gives, and what it says to handles it never gave. One past the
// last slot used to pass for a slot, so a retain or a close of such a handle
// counted in the memory after the table. The first slot is not given out: a
// socket's handle there would be 0.
bool HandleTableKeepsItsBounds() {
  using xe::X_HANDLE;
  using xe::X_STATUS;
  using xe::kernel::XObject;
  xe::kernel::util::ObjectTable table;
  constexpr uint32_t kSlots = 16 * 1024;
  XObject* guest[3];
  X_HANDLE handles[3];
  for (int i = 0; i < 3; ++i) {
    guest[i] = new XObject(XObject::Type::Event);
    if (table.AddHandle(guest[i], &handles[i]) != X_STATUS_SUCCESS ||
        handles[i] != XObject::kHandleBase + uint32_t(i + 1) * 4 ||
        guest[i]->handle() != handles[i] || !guest[i]->has_handle()) {
      std::printf("FAIL: guest handle %d is %08X\n", i, handles[i]);
      return false;
    }
  }
  struct HostObject : XObject {
    HostObject() : XObject(Type::Event) { host_object_ = true; }
  };
  XObject* host = new HostObject();
  X_HANDLE host_handle = 0;
  if (table.AddHandle(host, &host_handle) != X_STATUS_SUCCESS ||
      host_handle != XObject::kHandleHostBase + 4) {
    std::printf("FAIL: host handle is %08X\n", host_handle);
    return false;
  }
  // A second handle for the same object goes on its list after the first.
  X_HANDLE second = 0;
  if (table.DuplicateHandle(handles[1], &second) != X_STATUS_SUCCESS ||
      second != XObject::kHandleBase + 16 || guest[1]->handle() != handles[1] ||
      guest[1]->handle_list()->count != 2) {
    std::printf("FAIL: duplicate handle is %08X\n", second);
    return false;
  }
  // References taken by a count, as an inserted object's are: five more are
  // given back by five releases with the handle still there, and more than a
  // handle counts are not taken.
  if (table.RetainHandle(handles[0], 5) != X_STATUS_SUCCESS ||
      table.RetainHandle(handles[0], 0xFFFFFFFFu) == X_STATUS_SUCCESS ||
      table.RetainHandle(handles[0], 0x7FFFFFFFu) == X_STATUS_SUCCESS) {
    puts("FAIL: counted handle references");
    return false;
  }
  for (int i = 0; i < 5; ++i) {
    table.ReleaseHandle(handles[0]);
  }
  if (!table.LookupObject<XObject>(handles[0]) ||
      table.RetainHandle(0xF0000000u, 1) != X_STATUS_INVALID_HANDLE) {
    puts("FAIL: handle gone after its counted references");
    return false;
  }
  // A null object pointer from the title is no object, of any kind.
  if (XObject::GetNativeObject(nullptr, nullptr) ||
      XObject::GetNativeObject<xe::kernel::XEvent>(nullptr, nullptr)) {
    puts("FAIL: an object for a null pointer");
    return false;
  }
  for (X_HANDLE handle : {handles[0], handles[2], second, host_handle}) {
    auto found = table.LookupObject<XObject>(handle);
    if (!found) {
      std::printf("FAIL: handle %08X not found\n", handle);
      return false;
    }
  }
  // The slot after the last one, in either table, and far past it.
  for (X_HANDLE never : {XObject::kHandleBase + kSlots * 4,
                         XObject::kHandleHostBase + kSlots * 4,
                         XObject::kHandleBase + 0x00FFFFFCu}) {
    if (table.LookupObject<XObject>(never) ||
        table.RetainHandle(never) != X_STATUS_INVALID_HANDLE ||
        table.ReleaseHandle(never) != X_STATUS_INVALID_HANDLE ||
        table.RemoveHandle(never) != X_STATUS_INVALID_HANDLE) {
      std::printf("FAIL: handle %08X, never given, was taken\n", never);
      return false;
    }
  }
  // Closed, a handle is off its object's list and its slot is given again.
  if (table.ReleaseHandle(second) != X_STATUS_SUCCESS ||
      guest[1]->handle_list()->count != 1 ||
      table.LookupObject<XObject>(second) ||
      table.ReleaseHandle(handles[0]) != X_STATUS_SUCCESS ||
      guest[0]->has_handle()) {
    std::puts("FAIL: closing a handle");
    return false;
  }
  auto* again = new XObject(XObject::Type::Event);
  X_HANDLE again_handle = 0;
  if (table.AddHandle(again, &again_handle) != X_STATUS_SUCCESS ||
      again_handle != handles[0]) {
    std::printf("FAIL: the next handle is %08X\n", again_handle);
    return false;
  }
  // The table's reset lets go of what is left; these are the test's own.
  table.Reset();
  for (XObject* object : {guest[0], guest[1], guest[2], host, again}) {
    if (object->has_handle()) {
      std::puts("FAIL: a handle outlived the table's reset");
      return false;
    }
    object->Release();
  }
  return true;
}

// A guest's wide string is read to its terminator, or to the count given, and
// comes back in the host's byte order with nothing after it.
bool GuestStringsReadSwapped() {
  using xe::string_util::read_u16string_and_swap;
  // "Ab" and U+20AC as the guest stores them, then a terminator and text
  // behind it that is not the string's.
  alignas(2) static const uint8_t text[] = {0x00, 0x41, 0x00, 0x62, 0x20, 0xAC,
                                            0x00, 0x00, 0x00, 0x5A, 0x00, 0x00};
  alignas(2) static const uint8_t empty[] = {0x00, 0x00, 0x00, 0x5A};
  const char16_t* guest = reinterpret_cast<const char16_t*>(text);
  const char16_t* none = reinterpret_cast<const char16_t*>(empty);
  if (read_u16string_and_swap(guest) != u"Ab\u20AC" ||
      !read_u16string_and_swap(none).empty()) {
    return false;
  }
  // A count that ends before the terminator, at it, past it, and none.
  return read_u16string_and_swap(guest, 2) == u"Ab" &&
         read_u16string_and_swap(guest, 3) == u"Ab\u20AC" &&
         read_u16string_and_swap(guest, 6) == u"Ab\u20AC" &&
         read_u16string_and_swap(guest, 0).empty() &&
         read_u16string_and_swap(none, 2).empty();
}

// The console's settings through XConfig, with no kernel running: reads need
// none, and a write that changes nothing, or that the setting does not take,
// must not go looking for the title's config file to store it in.
bool ConsoleSettingsStoreOnlyChanges() {
  using namespace xe::kernel;
  XConfig config;
  const uint32_t language =
      config.ReadSetting<uint32_t>(XCONFIG_USER_CATEGORY, XCONFIG_USER_LANGUAGE);
  const uint8_t country =
      config.ReadSetting<uint8_t>(XCONFIG_USER_CATEGORY, XCONFIG_USER_COUNTRY);
  if (language != 1 || country != 103 ||
      config.GetSettingSize(XCONFIG_USER_CATEGORY, XCONFIG_USER_COUNTRY) != 1 ||
      config.GetSettingSize(XCONFIG_USER_CATEGORY, XCONFIG_USER_PC_HINT) !=
          0x40 ||
      config.GetSettingSize(XCONFIG_IPTV_CATEGORY, 1) != 0) {
    return false;
  }
  const uint8_t same_language[4] = {0, 0, 0, 1};
  const uint8_t no_language[4] = {0xFF, 0xFF, 0xFF, 0xFF};
  const uint8_t other_language[4] = {0, 0, 0, 2};
  const uint8_t not_a_number[4] = {0x7F, 0xC0, 0x00, 0x00};
  config.WriteSetting(XCONFIG_USER_CATEGORY, XCONFIG_USER_LANGUAGE,
                      same_language, 4);
  config.WriteSetting(XCONFIG_USER_CATEGORY, XCONFIG_USER_LANGUAGE,
                      no_language, 4);
  config.WriteSetting(XCONFIG_USER_CATEGORY, XCONFIG_USER_LANGUAGE,
                      other_language, 2);
  config.WriteSetting(XCONFIG_USER_CATEGORY, XCONFIG_USER_LANGUAGE, nullptr, 4);
  config.WriteSetting(XCONFIG_USER_CATEGORY, XCONFIG_USER_COUNTRY, &country, 1);
  config.WriteSetting(XCONFIG_USER_CATEGORY, XCONFIG_USER_MUSIC_VOLUME,
                      not_a_number, 4);
  config.WriteSetting(XCONFIG_CONSOLE_CATEGORY, XCONFIG_CONSOLE_SCREEN_SAVER,
                      other_language, 4);
  return config.ReadSetting<uint32_t>(XCONFIG_USER_CATEGORY,
                                      XCONFIG_USER_LANGUAGE) == 1 &&
         config.ReadSetting<uint8_t>(XCONFIG_USER_CATEGORY,
                                     XCONFIG_USER_COUNTRY) == 103;
}

// A string setting keeps the guest's bytes and gives them back in the host's
// order, terminator included as before; strings are measured without a copy.
bool ProfileStringsComeBackWhole() {
  using namespace xe::kernel::xam;
  namespace su = xe::string_util;
  if (su::size_in_bytes(std::string("abc")) != 4 ||
      su::size_in_bytes(std::string("abc"), false) != 3 ||
      su::size_in_bytes("") != 1 ||
      su::size_in_bytes(std::u16string(u"ab")) != 6 ||
      su::size_in_bytes(u"ab", false) != 4 ||
      su::size_in_bytes(std::u16string(), false) != 0) {
    return false;
  }
  alignas(2) static const uint8_t guest[] = {0x00, 0x41, 0x20, 0xAC,
                                             0x00, 0x62, 0x00, 0x00};
  const auto id = static_cast<UserSettingId>(
      SettingKey(X_USER_DATA_TYPE::WSTRING, 0x40, 0x40));
  const UserSetting setting(
      id, std::u16string(reinterpret_cast<const char16_t*>(guest), 3));
  const auto extended = setting.get_extended_data();
  if (extended.size() != 8 || std::memcmp(extended.data(), guest, 8) != 0) {
    return false;
  }
  const auto host = std::get<std::u16string>(setting.get_host_data());
  if (host != std::u16string(u"A\u20ACb\0", 4)) {
    return false;
  }
  const UserSetting none(id, std::u16string());
  return std::get<std::u16string>(none.get_host_data()) ==
             std::u16string(u"\0", 1) &&
         UserSetting::get_valid_data_size(static_cast<uint32_t>(id), 0x80) ==
             0x40 &&
         UserSetting::get_max_size(0x6FFF0001u) == 1000;
}

// A package's file name is the title's, and its directory is deleted with
// all it holds: a name that is not one entry of the content directory - none,
// the directory itself, its parent, a path - must delete, create and write
// nothing. Thumbnails go between the file and the caller's memory, and are no
// larger than a package's header has room for.
// One XDBF file from its entries: section, id and bytes each, the data one
// after another, and the free entry that marks its end.
struct XdbfPart {
  uint16_t section;
  uint64_t id;
  std::vector<uint8_t> bytes;
};

void Put16(std::vector<uint8_t>& out, uint32_t value) {
  out.push_back(static_cast<uint8_t>(value >> 8));
  out.push_back(static_cast<uint8_t>(value));
}

void Put32(std::vector<uint8_t>& out, uint32_t value) {
  Put16(out, value >> 16);
  Put16(out, value & 0xFFFF);
}

std::vector<uint8_t> Section(const char* magic, uint32_t size = 0) {
  std::vector<uint8_t> out(magic, magic + 4);
  Put32(out, 1);
  Put32(out, size);
  return out;
}

std::vector<uint8_t> BuildXdbf(const std::vector<XdbfPart>& parts) {
  std::vector<uint8_t> out = {'X', 'D', 'B', 'F'};
  Put32(out, 0x10000);
  Put32(out, static_cast<uint32_t>(parts.size()));
  Put32(out, static_cast<uint32_t>(parts.size()));
  Put32(out, 1);
  Put32(out, 1);
  uint32_t offset = 0;
  for (const XdbfPart& part : parts) {
    Put16(out, part.section);
    Put32(out, static_cast<uint32_t>(part.id >> 32));
    Put32(out, static_cast<uint32_t>(part.id));
    Put32(out, offset);
    Put32(out, static_cast<uint32_t>(part.bytes.size()));
    offset += static_cast<uint32_t>(part.bytes.size());
  }
  Put32(out, offset);
  Put32(out, 0xFFFFFFFFu - offset);
  for (const XdbfPart& part : parts) {
    out.insert(out.end(), part.bytes.begin(), part.bytes.end());
  }
  return out;
}

// A title's SPA and a profile's GPD files are XDBF files somebody else wrote.
// Their counts, offsets and sizes must hold only as far as the bytes go, and
// a GPD written out must be the one that is read back.
bool ProfileFilesStayInTheirBytes() {
  using namespace xe::kernel::xam;
  const uint16_t kAchievement = static_cast<uint16_t>(GpdSection::kAchievement);

  // A GPD made here, written and read back.
  GpdInfoTitle made(0x12345678);
  for (uint32_t id = 1; id <= 3; ++id) {
    AchievementDetails details(id, u"Label", u"Described", u"Not yet", 10 + id,
                               5 * id, {}, 0);
    made.AddAchievement(&details);
  }
  // A string replaced by ever longer ones leaves a gap each time, more of
  // them than the free table had rows for.
  std::u16string text;
  for (uint32_t i = 0; i < 1300; ++i) {
    text.push_back(static_cast<char16_t>(u'a' + i % 26));
    made.AddString(7, text);
  }
  const std::vector<uint8_t> written = made.Serialize();
  if (written.empty()) {
    puts("FAIL: a GPD with many gaps is not written");
    return false;
  }
  {
    GpdInfoTitle read(0x12345678, written);
    if (!read.IsValid() || read.GetAchievementCount() != 3 ||
        read.GetTotalGamerscore() != 30 || read.GetString(7) != text ||
        read.GetAchievementTitle(2) != u"Label" ||
        read.GetAchievementUnachievedDescription(3) != u"Not yet") {
      puts("FAIL: a GPD read back is not the one written");
      return false;
    }
    // And it can be changed and written again.
    read.AddString(8, u"more");
    GpdInfoTitle again(0x12345678, read.Serialize());
    if (again.GetString(8) != u"more" || again.GetString(7) != text ||
        again.GetAchievementCount() != 3) {
      puts("FAIL: a GPD read, changed and written again");
      return false;
    }
  }
  // Cut short anywhere, it loads without reading past its end.
  for (size_t size = 0; size < written.size();
       size += size < 64 ? 1 : 257) {
    GpdInfoTitle cut(0x12345678, std::vector<uint8_t>(
                                     written.begin(), written.begin() + size));
    cut.GetAchievementCount();
    cut.GetTotalGamerscore();
    cut.GetString(7);
  }

  // An entry said to be 4 GiB, one that starts past the data, and an
  // achievement shorter than its record.
  {
    std::vector<uint8_t> file = BuildXdbf({
        {kAchievement, 1, std::vector<uint8_t>(0x1C + 8, 0)},
        {kAchievement, 2, std::vector<uint8_t>(4, 0)},
        {kAchievement, 3, std::vector<uint8_t>(0x1C, 0)},
        {kAchievement, 4, std::vector<uint8_t>(0x1C, 0)},
    });
    const size_t rows = 24;
    file[rows + 2 * 18 + 14] = 0xFF;  // entry 3: size 0xFF00001C
    file[rows + 3 * 18 + 10] = 0x7F;  // entry 4: offset 0x7F......
    GpdInfoTitle hostile(1, file);
    if (!hostile.IsValid() || hostile.GetAchievementsIds().size() != 2 ||
        !hostile.GetAchievementEntry(1) || hostile.GetAchievementEntry(2) ||
        hostile.GetAchievementEntry(3) || hostile.GetAchievementEntry(4) ||
        hostile.GetTotalGamerscore() != 0 ||
        hostile.GetUnlockedAchievementCount() != 0) {
      puts("FAIL: GPD entries outside the file or shorter than a record");
      return false;
    }
    // It still takes a new entry and writes a file that reads back.
    hostile.AddString(9, u"kept");
    GpdInfoTitle back(1, hostile.Serialize());
    if (back.GetString(9) != u"kept" || !back.GetAchievementEntry(1)) {
      puts("FAIL: a repaired GPD is not written");
      return false;
    }
  }
  // Tables larger than the file, and a file that is no GPD: nothing loads,
  // and an entry can be added all the same.
  {
    std::vector<uint8_t> file = BuildXdbf({});
    file[8] = 0xFF;
    GpdInfoTitle none(1, file);
    GpdInfoTitle junk(1, std::vector<uint8_t>(100, 0x41));
    if (none.IsValid() || junk.IsValid()) {
      puts("FAIL: a file that is no GPD was taken for one");
      return false;
    }
    junk.AddString(1, u"new");
    if (junk.GetString(1) != u"new" ||
        GpdInfoTitle(1, junk.Serialize()).GetString(1) != u"new") {
      puts("FAIL: an entry added to a GPD that did not load");
      return false;
    }
  }
  // A dashboard GPD whose title record is cut short lists no such title.
  {
    GpdInfoProfile dashboard(BuildXdbf({
        {static_cast<uint16_t>(GpdSection::kTitle), 0x11,
         std::vector<uint8_t>(0x27, 0)},
        {static_cast<uint16_t>(GpdSection::kTitle), 0x22,
         std::vector<uint8_t>(0x28, 0)},
    }));
    if (dashboard.GetTitlesInfo().size() != 1 || dashboard.GetTitleInfo(0x11) ||
        !dashboard.GetTitleInfo(0x22)) {
      puts("FAIL: a title record shorter than its structure");
      return false;
    }
  }

  // An SPA: a title header, two strings, and sections whose counts ask for
  // more records than the file holds.
  const uint16_t kMeta = static_cast<uint16_t>(SpaSection::kMetadata);
  std::vector<uint8_t> xthd = Section("XTHD");
  Put32(xthd, 0x4D5307E6);
  xthd.resize(12 + 32);
  std::vector<uint8_t> xstr = Section("XSTR");
  Put16(xstr, 3);  // three strings, two there
  Put16(xstr, 0x8000);
  Put16(xstr, 4);
  xstr.insert(xstr.end(), {'G', 'a', 'm', 'e'});
  Put16(xstr, 5);
  Put16(xstr, 2);
  xstr.insert(xstr.end(), {'O', 'K'});
  Put16(xstr, 6);
  Put16(xstr, 0xFFFF);  // a string of 65535 bytes, none there
  std::vector<uint8_t> xach = Section("XACH");
  Put16(xach, 0xFFFF);  // 65535 achievements, two and a half there
  xach.resize(xach.size() + 0x24 * 2 + 0x12);
  xach[14 + 1] = 7;                // first id 7
  xach[14 + 0x24 + 1] = 9;         // second id 9
  xach[14 + 12 + 1] = 20;          // first gamerscore 20
  xach[14 + 0x24 + 12 + 1] = 30;   // second gamerscore 30
  std::vector<uint8_t> xprp = Section("XPRP");
  Put16(xprp, 0xFFFF);
  xprp.resize(xprp.size() + 8 * 3 + 5);
  std::vector<uint8_t> xcxt = Section("XCXT");
  Put32(xcxt, 0xFFFFFFFFu);
  xcxt.resize(xcxt.size() + 16 * 2 + 15);
  // Presence: a property bag whose context count is 4 billion.
  std::vector<uint8_t> xrpt = Section("XRPT");
  {
    std::vector<uint8_t> bag = Section("XPBM", 16);
    Put32(bag, 0xFFFFFFFFu);
    Put32(bag, 1);
    Put32(bag, 0x1234);
    xrpt.insert(xrpt.end(), bag.begin(), bag.end());
  }
  // Matchmaking: a well-formed bag, two contexts and one property.
  std::vector<uint8_t> xmat = Section("XMAT");
  {
    std::vector<uint8_t> bag = Section("XPBM", 8 + 8 + 12);
    Put32(bag, 2);
    Put32(bag, 1);
    Put32(bag, 0x10);
    Put32(bag, 0x11);
    Put32(bag, 0x20);
    xmat.insert(xmat.end(), bag.begin(), bag.end());
  }
  // Stats views: one shared view, well formed, then one whose 65535 columns
  // are not there, then nothing.
  std::vector<uint8_t> xvc2 = Section("XVC2");
  Put16(xvc2, 0xFFFF);
  {
    Put16(xvc2, 1);
    Put16(xvc2, 1);
    Put32(xvc2, 0);
    Put32(xvc2, 0);
    xvc2.resize(xvc2.size() + 0x20 * 2);
    std::vector<uint8_t> bag = Section("XPBM", 8 + 8);
    Put32(bag, 0);
    Put32(bag, 0);
    xvc2.insert(xvc2.end(), bag.begin(), bag.end());
    Put16(xvc2, 0xFFFF);
    Put16(xvc2, 0xFFFF);
    Put32(xvc2, 0);
    Put32(xvc2, 0);
    xvc2.resize(xvc2.size() + 0x20);
  }
  // The compressed description: said to be 4 GiB, 5 bytes there.
  std::vector<uint8_t> xsrc = Section("XSRC");
  Put32(xsrc, 3);
  xsrc.insert(xsrc.end(), {'a', 'b', 'c'});
  Put32(xsrc, 1000);
  Put32(xsrc, 0xFFFFFFFFu);
  xsrc.insert(xsrc.end(), {1, 2, 3, 4, 5});

  std::vector<uint8_t> spa_file = BuildXdbf({
      {kMeta, kXdbfIdXthd, xthd},
      {kMeta, kXdbfIdXach, xach},
      {kMeta, kXdbfIdXprp, xprp},
      {kMeta, kXdbfIdXctx, xcxt},
      {kMeta, kXdbfIdXrpt, xrpt},
      {kMeta, kXdbfIdXmat, xmat},
      {kMeta, kXdbfIdXvc2, xvc2},
      {kMeta, kXdbfIdXsrc, xsrc},
      {static_cast<uint16_t>(SpaSection::kStringTable), 1, xstr},
  });
  {
    SpaInfo spa(std::span<uint8_t>(spa_file.data(), spa_file.size()));
    spa.Load();
    uint32_t compressed = 0, decompressed = 0;
    const uint8_t* stream = spa.ReadXLast(compressed, decompressed);
    if (spa.title_id() != 0x4D5307E6 || spa.title_name() != "Game" ||
        spa.GetStringTableEntry(xe::XLanguage::kEnglish, 5) != "OK" ||
        !spa.GetStringTableEntry(xe::XLanguage::kEnglish, 6).empty() ||
        spa.achievement_count() != 2 || spa.total_gamerscore() != 50 ||
        !spa.GetAchievement(9) || spa.GetProperties().size() != 3 ||
        spa.GetContexts().size() != 2 ||
        !spa.GetPresence()->property_bag.contexts.empty() ||
        !spa.GetPresence()->presence_modes.empty() ||
        spa.GetMatchCollection()->contexts.size() != 2 ||
        spa.GetMatchCollection()->properties.size() != 1 ||
        !spa.GetStatsViews()->empty() || !stream || compressed != 5 ||
        decompressed != 1000 || stream[4] != 5) {
      puts("FAIL: an SPA whose counts pass its bytes");
      return false;
    }
  }
  // Cut short at every length, and every one of its bytes set to FF in turn:
  // the file loads without reading past its end.
  for (size_t size = 0; size <= spa_file.size(); ++size) {
    std::vector<uint8_t> cut(spa_file.begin(), spa_file.begin() + size);
    SpaInfo spa(std::span<uint8_t>(cut.data(), cut.size()));
    spa.Load();
    uint32_t compressed, decompressed;
    spa.ReadXLast(compressed, decompressed);
    spa.default_language();
  }
  for (size_t at = 0; at < spa_file.size(); ++at) {
    std::vector<uint8_t> bent = spa_file;
    bent[at] = 0xFF;
    SpaInfo spa(std::span<uint8_t>(bent.data(), bent.size()));
    spa.Load();
    uint32_t compressed, decompressed;
    spa.ReadXLast(compressed, decompressed);
    spa.total_gamerscore();
  }
  // No title header: the title is 0, not what memory held.
  {
    std::vector<uint8_t> empty = BuildXdbf({});
    SpaInfo spa(std::span<uint8_t>(empty.data(), empty.size()));
    spa.Load();
    if (spa.title_id() != 0 || spa.achievement_count() != 0) {
      puts("FAIL: an SPA with no title header");
      return false;
    }
  }
  return true;
}

// A profile's Account file keeps the bytes it always had, is refused when it
// is shorter than one, and a record from it has no text past its fields.
bool AccountFilesKeepTheirFormat() {
  using namespace xe::kernel::xam;
  static const uint8_t kHead[2][16] = {
      {0x1F, 0xF5, 0x40, 0xD4, 0x22, 0x21, 0x0A, 0xB3, 0xB6, 0x35, 0xC1, 0xFF,
       0xF7, 0xD4, 0x4A, 0x6C},
      {0xAC, 0x40, 0xD3, 0x43, 0xD7, 0x57, 0x98, 0x7F, 0x01, 0x54, 0x8E, 0x27,
       0xA6, 0xEB, 0x9E, 0x6D},
  };
  static const uint32_t kSum[2] = {0xF1593194u, 0x1B0230F1u};
  X_XAMACCOUNTINFO info;
  uint8_t* raw = reinterpret_cast<uint8_t*>(&info);
  for (size_t i = 0; i < sizeof(info); ++i) {
    raw[i] = static_cast<uint8_t>(i * 3 + 1);
  }
  for (int devkit = 0; devkit < 2; ++devkit) {
    uint8_t file[XE_ACCOUNT_FILE_BYTES];
    if (!ProfileManager::EncryptAccountFile(&info, file, devkit != 0)) {
      return false;
    }
    // The bytes the file had before this was a C module.
    uint32_t sum = 0;
    for (size_t i = 0; i < sizeof(file); ++i) {
      sum = sum * 31 + file[i];
    }
    if (std::memcmp(file, kHead[devkit], 16) != 0 || sum != kSum[devkit]) {
      return false;
    }
    X_XAMACCOUNTINFO back = {};
    if (!ProfileManager::DecryptAccountFile(file, sizeof(file), &back,
                                            devkit != 0) ||
        std::memcmp(&back, &info, sizeof(info)) != 0 ||
        ProfileManager::DecryptAccountFile(file, sizeof(file), &back,
                                           devkit == 0)) {
      return false;
    }
    // A file as long as the record alone was read 24 bytes past its end.
    auto shorter = std::make_unique<uint8_t[]>(sizeof(info));
    std::memcpy(shorter.get(), file, sizeof(info));
    if (ProfileManager::DecryptAccountFile(shorter.get(), sizeof(info), &back,
                                           devkit != 0) ||
        ProfileManager::DecryptAccountFile(file, sizeof(file) - 1, &back,
                                           devkit != 0)) {
      return false;
    }
    file[sizeof(file) - 1] ^= 1;
    if (ProfileManager::DecryptAccountFile(file, sizeof(file), &back,
                                           devkit != 0)) {
      return false;
    }
  }
  // Fields with no terminator end where the field does.
  std::memset(raw, 0x41, sizeof(info));
  for (size_t i = 0; i < XE_ACCOUNT_GAMERTAG_CHARS; ++i) {
    info.gamertag[i] = xe::byte_swap<char16_t>(u'A');
  }
  if (info.GetGamertagString().size() != XE_ACCOUNT_GAMERTAG_CHARS ||
      info.GetOnlineDomain().size() != sizeof(info.online_domain)) {
    return false;
  }
  return true;
}

// A profile file holds a setting of any type under any key. A number is read
// by the value's own type, and is 0 when the value is not that number; the
// read used to throw where the type was not the one the reader named.
bool SettingsAreReadByTheirOwnType() {
  using namespace xe::kernel::xam;
  const uint32_t key = static_cast<uint32_t>(UserSettingId::XPROFILE_TENURE_LEVEL);
  const uint8_t text[4] = {0, 'x', 0, 0};
  for (unsigned type = 0; type < 256; ++type) {
    X_XDBF_GPD_SETTING_HEADER header = {};
    header.setting_id = key;
    header.setting_type = static_cast<X_USER_DATA_TYPE>(type);
    const bool buffered = type == XE_USER_DATA_WSTRING ||
                          type == XE_USER_DATA_BINARY;
    if (buffered) {
      header.base_data.binary.size = sizeof(text);
    } else if (type == XE_USER_DATA_INT64 || type == XE_USER_DATA_DATETIME) {
      header.base_data.s64 = 0x0102030405060708ll;
    } else {
      header.base_data.s32 = 0x01020304;
    }
    UserSetting setting(
        &header, buffered ? std::span<const uint8_t>(text, sizeof(text))
                          : std::span<const uint8_t>());
    const int32_t want32 =
        type == XE_USER_DATA_INT32 || type == XE_USER_DATA_CONTEXT ? 0x01020304
                                                                   : 0;
    const int64_t want64 =
        type == XE_USER_DATA_INT64 || type == XE_USER_DATA_DATETIME
            ? 0x0102030405060708ll
            : 0;
    if (setting.get_int32() != want32 || setting.get_int64() != want64) {
      return false;
    }
  }
  return true;
}

bool ContentNamesStayInTheirDirectory() {
  using namespace xe::kernel::xam;
  using xe::X_RESULT;
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path root = fs::temp_directory_path(ec) / "xe-jit-smoke-content";
  fs::remove_all(root, ec);
  const fs::path type_dir = root / "0000000000000001" / "12345678" / "00000001";
  const fs::path kept = type_dir / "keep";
  fs::create_directories(kept, ec);
  if (FILE* file = std::fopen((kept / "save.bin").string().c_str(), "wb")) {
    std::fputs("save", file);
    std::fclose(file);
  }
  const auto intact = [&] { return fs::exists(kept / "save.bin"); };
  if (!intact()) {
    return false;
  }

  ContentManager manager(nullptr, root);
  XCONTENT_AGGREGATE_DATA data = {};
  data.device_id = 1;
  data.content_type = xe::XContentType::kSavedGame;
  data.title_id = 0x12345678;
  data.xuid = 0;
  uint8_t picture[XE_CONTENT_THUMBNAIL_MAX + 1];
  for (size_t i = 0; i < sizeof(picture); ++i) {
    picture[i] = static_cast<uint8_t>(i * 7 + 1);
  }
  uint8_t read_back[256];
  uint32_t size = 77;

  bool ok = true;
  // Nothing more is tried after the first failure, and the first name is the
  // one whose path stays inside the directory made above.
  static const char* const kBadNames[] = {
      "",     " ",        "   ",    ".",     "..",       "...",   ". .",
      "../x", "..\\x",    "a/b",    "a\\b",  "/abs",     "c:",    "c:\\x",
      "keep/..", "..\\..", "x\ty",   "keep/.", " .. ",     "\x7f",
  };
  for (const char* name : kBadNames) {
    data.set_file_name(name);
    ok = ok && !manager.ContentExists(1, data);
    ok = ok && manager.DeleteContent(1, data) == X_ERROR_INVALID_NAME;
    ok = ok && manager.SetContentThumbnail(1, data, picture, 16) ==
                   X_ERROR_INVALID_NAME;
    ok = ok && manager.GetContentThumbnail(1, data, read_back,
                                           sizeof(read_back), &size) ==
                   X_ERROR_INVALID_NAME;
    ok = ok && size == 0;
    ok = ok && manager.WriteContentHeaderFile(1, data) == X_ERROR_INVALID_NAME;
    ok = ok && manager.CreateContent("smoke", 1, data) == X_ERROR_INVALID_NAME;
    ok = ok && intact();
  }
  // Nothing was made beside the package that was there.
  size_t entries = 0;
  for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
    (void)entry;
    ++entries;
  }
  ok = ok && entries == 5;

  // A name that is one: a thumbnail written from the caller's bytes and read
  // back into the caller's buffer, by size first.
  data.set_file_name("save1");
  ok = ok && manager.GetContentThumbnail(1, data, nullptr, 0, &size) ==
                 X_ERROR_PATH_NOT_FOUND;
  // None for a package that is not there, and it makes none.
  ok = ok && manager.SetContentThumbnail(1, data, picture, 100) ==
                 X_ERROR_PATH_NOT_FOUND;
  ok = ok && !manager.ContentExists(1, data);
  ok = ok && fs::create_directory(type_dir / "save1", ec);
  ok = ok && manager.GetContentThumbnail(1, data, nullptr, 0, &size) ==
                 X_ERROR_FILE_NOT_FOUND;
  ok = ok && manager.SetContentThumbnail(1, data, picture, 100) ==
                 X_ERROR_SUCCESS;
  ok = ok && manager.ContentExists(1, data);
  ok = ok && manager.GetContentThumbnail(1, data, nullptr, 0, &size) ==
                 X_ERROR_SUCCESS &&
       size == 100;
  std::memset(read_back, 0xEE, sizeof(read_back));
  ok = ok && manager.GetContentThumbnail(1, data, read_back, 99, &size) ==
                 X_ERROR_INSUFFICIENT_BUFFER &&
       size == 100 && read_back[0] == 0xEE;
  ok = ok && manager.GetContentThumbnail(1, data, read_back, 100, &size) ==
                 X_ERROR_SUCCESS &&
       size == 100 && !std::memcmp(read_back, picture, 100) &&
       read_back[100] == 0xEE;
  // The largest there is, one byte more, and bytes that are not there.
  ok = ok && manager.SetContentThumbnail(1, data, picture,
                                         XE_CONTENT_THUMBNAIL_MAX) ==
                 X_ERROR_SUCCESS;
  ok = ok && manager.SetContentThumbnail(1, data, picture,
                                         XE_CONTENT_THUMBNAIL_MAX + 1) ==
                 X_ERROR_INVALID_PARAMETER;
  ok = ok && manager.SetContentThumbnail(1, data, picture, 0xFFFFFFFFu) ==
                 X_ERROR_INVALID_PARAMETER;
  ok = ok && manager.SetContentThumbnail(1, data, nullptr, 8) ==
                 X_ERROR_INVALID_PARAMETER;
  ok = ok && manager.GetContentThumbnail(1, data, nullptr, 0, &size) ==
                 X_ERROR_SUCCESS &&
       size == XE_CONTENT_THUMBNAIL_MAX;
  // Deleting it deletes it and nothing else.
  ok = ok && manager.DeleteContent(1, data) == X_ERROR_SUCCESS;
  ok = ok && !manager.ContentExists(1, data) && intact();
  ok = ok && manager.DeleteContent(1, data) == X_ERROR_PATH_NOT_FOUND;

  fs::remove_all(root, ec);
  return ok;
}

// An enumerator's start is the title's. One past the last item, or far
// past it, gives no items, where the count left came out of a subtraction
// below zero and the batch was read from behind the list.
bool EnumeratorsStopAtTheirLastItem() {
  using namespace xe::kernel;
  using xe::X_RESULT;
  alignas(8) static uint8_t buffer[8 * sizeof(XTitleEnumerator::XTITLE_PLAYED)];
  uint32_t written = 77;
  const auto played = [](uint32_t id) {
    xam::TitleInfo title = {};
    title.id = id;
    title.title_name = u"Title";
    return title;
  };
  for (const size_t start : {size_t(2), size_t(3), size_t(0xFFFFFFFFu),
                             ~size_t(0)}) {
    XTitleEnumerator titles(nullptr, 4, start);
    titles.AppendItem(played(0x11111111));
    titles.AppendItem(played(0x22222222));
    written = 77;
    if (titles.WriteItems(buffer, sizeof(buffer), &written) !=
        X_ERROR_NO_MORE_FILES) {
      return false;
    }
  }
  {
    // From the second of three, two at a time: two, then none.
    XTitleEnumerator titles(nullptr, 2, 1);
    titles.AppendItem(played(0x11111111));
    titles.AppendItem(played(0x22222222));
    titles.AppendItem(played(0x33333333));
    const auto* out =
        reinterpret_cast<const XTitleEnumerator::XTITLE_PLAYED*>(buffer);
    if (titles.WriteItems(buffer, sizeof(buffer), &written) !=
            X_ERROR_SUCCESS ||
        written != 2 || out[0].base.title_id != 0x22222222u ||
        out[1].base.title_id != 0x33333333u ||
        titles.WriteItems(buffer, sizeof(buffer), &written) !=
            X_ERROR_NO_MORE_FILES) {
      return false;
    }
  }
  for (const size_t start : {size_t(1), size_t(0x80000000u), ~size_t(0)}) {
    XAchievementEnumerator achievements(nullptr, 4, start, 0);
    achievements.AppendItem(xam::AchievementDetails(
        7, u"Label", u"Description", u"Unachieved", 1, 10, X_FILETIME(),
        0));
    if (achievements.WriteItems(buffer, sizeof(buffer), &written) !=
        X_ERROR_NO_MORE_FILES) {
      return false;
    }
  }
  XAchievementEnumerator achievements(nullptr, 4, 0, 0);
  achievements.AppendItem(xam::AchievementDetails(
      7, u"Label", u"Description", u"Unachieved", 1, 10, X_FILETIME(), 0));
  const auto* details =
      reinterpret_cast<const xam::X_ACHIEVEMENT_DETAILS*>(buffer);
  return achievements.WriteItems(buffer, sizeof(buffer), &written) ==
             X_ERROR_SUCCESS &&
         written == 1 && details[0].id == 7 && details[0].gamerscore == 10;
}

// The table of argument blocks says for each music player message what its
// handler's structure says.
bool MessageBlocksMatchTheirStructures() {
  using namespace xe::kernel::xam::apps;
  const auto block = [](uint32_t message) {
    return size_t(xe_app_message_block(XE_APP_XMP, message));
  };
  return block(0x00070002) == sizeof(XMP_PLAY_TITLE_PLAYLIST) &&
         block(0x00070004) == sizeof(XMP_STOP) &&
         block(0x00070008) == sizeof(XMP_SET_PLAYBACK_BEHAVIOR) &&
         block(0x00070009) == sizeof(XMP_GET_STATUS) &&
         block(0x0007000B) == sizeof(XMP_GET_VOLUME) &&
         block(0x0007000C) == sizeof(XMP_SET_VOLUME) &&
         block(0x0007000D) == sizeof(XMP_CREATE_TITLE_PLAYLIST) &&
         block(0x0007000E) == sizeof(XMP_GET_CURRENT_SONG) &&
         block(0x00070013) == sizeof(XMP_DELETE_TITLE_PLAYLIST) &&
         block(0x0007001A) == sizeof(XMP_SET_PLAYBACK_CONTROLLER) &&
         block(0x0007001B) == sizeof(XMP_GET_PLAYBACK_CONTROLLER) &&
         block(0x00070025) == sizeof(XMP_CREATE_USER_PLAYLIST_ENUMERATOR) &&
         block(0x00070029) == sizeof(XMP_GET_PLAYBACK_BEHAVIOR) &&
         block(0x0007002B) == sizeof(XMP_GET_MEDIA_SOURCES) &&
         block(0x0007002E) == sizeof(XMP_GET_TITLE_PLAYLIST_BUFFER_SIZE) &&
         block(0x0007002F) == sizeof(XMP_DASH_INIT) &&
         block(0x00070031) == sizeof(XMP_GET_NUM_SONGS_IN_TITLE_PLAYLIST) &&
         block(0x0007003D) == sizeof(XMP_CAPTURE_OUTPUT) &&
         block(0x00070044) == sizeof(XMP_SET_MEDIA_SOURCE_WORKSPACE) &&
         block(0x00070046) == sizeof(XMP_GET_MEDIA_SOURCE) &&
         block(0x00070053) == sizeof(XMP_GET_DASH_INIT_STATE) &&
         sizeof(XMP_SONGINFO::title) ==
             kMaxXmpMetadataStringLength * sizeof(char16_t);
}

// A format's widths are the title's: two billion of padding is counted, and
// written only as far as the output takes it, so that it costs the output's
// size and not the width's. Digits without end and the most negative '*'
// come to the largest width, not to an overflow.
bool FormatWidthsCostTheOutput() {
  using namespace xe::kernel::xboxkrnl;
  struct Args : ArgList {
    uint64_t values[4] = {};
    int next = 0;
    uint32_t get32() { return uint32_t(get64()); }
    uint64_t get64() { return next < 4 ? values[next++] : 0; }
  };
  const auto run = [](const char* format, Args& args, char* out,
                      uint32_t capacity) {
    GuestStringFormatData data(reinterpret_cast<const uint8_t*>(format), out,
                               capacity);
    return format_core(nullptr, data, args, false);
  };
  char out[32];
  const auto started = std::chrono::steady_clock::now();
  {
    Args args;
    args.values[0] = 7;
    std::memset(out, '#', sizeof(out));
    if (run("%5d|", args, out, 16) != 6 || std::memcmp(out, "    7|#", 7)) {
      return false;
    }
  }
  {
    // Left, zero-filled and to the right, as before.
    Args args;
    args.values[0] = 42;
    args.values[1] = 42;
    args.values[2] = 42;
    std::memset(out, '#', sizeof(out));
    if (run("%-4d|%04d|%4d", args, out, 16) != 14 ||
        std::memcmp(out, "42  |0042|  42#", 15)) {
      return false;
    }
  }
  {
    // Two fields of two billion into eight characters.
    Args args;
    args.values[0] = 1;
    args.values[1] = 2;
    std::memset(out, '#', sizeof(out));
    if (run("%2147483647d%2147483647d", args, out, 8) != 0x7FFFFFFF ||
        std::memcmp(out, "        #", 9)) {
      return false;
    }
  }
  {
    // Twenty digits of width, a precision as long, and the most negative
    // width from an argument, which puts the text at the left.
    Args args;
    args.values[0] = 3;
    std::memset(out, '#', sizeof(out));
    if (run("%99999999999999999999d", args, out, 4) != 0x7FFFFFFF ||
        std::memcmp(out, "    #", 5)) {
      return false;
    }
    Args left;
    left.values[0] = 0x80000000u;
    left.values[1] = 5;
    std::memset(out, '#', sizeof(out));
    if (run("%*d", left, out, 4) != 0x7FFFFFFF || std::memcmp(out, "5   #", 5)) {
      return false;
    }
    Args precise;
    precise.values[0] = 9;
    std::memset(out, '#', sizeof(out));
    if (run("%.99999999999999999999d|", precise, out, 4) != 510 ||
        std::memcmp(out, "0000#", 5)) {
      return false;
    }
  }
  {
    // %n with nowhere to store stores nothing; the text goes on.
    Args args;
    args.values[0] = 0;
    std::memset(out, '#', sizeof(out));
    if (run("ab%ncd", args, out, 16) != 4 || std::memcmp(out, "abcd#", 5)) {
      return false;
    }
  }
  {
    // A message for the log keeps 16 KiB of a field of two billion.
    Args args;
    args.values[0] = 1;
    StringFormatData data(
        reinterpret_cast<const uint8_t*>("%2000000000d"));
    if (format_core(nullptr, data, args, false) != 2000000000 ||
        data.str().size() != kMaxOutput) {
      return false;
    }
  }
  // All of it in well under the time two billion characters take.
  return std::chrono::steady_clock::now() - started < std::chrono::seconds(1);
}

bool PassTablesGiveTheSameAnswers() {
  xe::cpu::compiler::Compiler compiler(nullptr);
  struct {
    bool sum, breaks, loops, proven;
  } const proofs[] = {
      // Clean on both ways in.
      {false, false, false, true},
      // The same with an edge from the block to itself.
      {false, false, true, true},
      // One way in stored a sum, which may be a denormal.
      {true, false, false, false},
      {true, false, true, false},
      // One way in passed something that can write the context unseen.
      {false, true, false, false},
  };
  for (const auto& proof : proofs) {
    if (JoinLoadIsProvenClean(&compiler, proof.sum, proof.breaks,
                              proof.loops) != proof.proven) {
      std::printf("FAIL: denormal proof, sum %d break %d loop %d\n",
                  proof.sum, proof.breaks, proof.loops);
      return false;
    }
  }
  struct {
    bool entry_reads, last_reads;
    size_t kept;
  } const stores[] = {
      // Only the last store reaches the return.
      {false, false, 1},
      // The entry's second store is read there, its first never.
      {true, false, 2},
      // The last block reads what either way in stored last.
      {false, true, 3},
      {true, true, 3},
  };
  for (const auto& store : stores) {
    const size_t kept =
        CRStoresKept(&compiler, store.entry_reads, store.last_reads);
    if (kept != store.kept) {
      std::printf("FAIL: CR stores, entry read %d last read %d: %zu kept\n",
                  store.entry_reads, store.last_reads, kept);
      return false;
    }
  }
  return true;
}

// A title's critical sections, with exports in small: what they are called for
// is what generated code did not do itself.
std::atomic<uint32_t> lock_calls{0};
constexpr uint32_t kLockCode = kCodeBase + 0xFC00, kLock = 0x70000100,
                   kLockTotal = 0x70000180;

uint8_t* LockAt(xe::cpu::ppc::PPCContext* context, uint32_t offset) {
  return context->virtual_membase + uint32_t(context->r[3]) + offset;
}
uint32_t LockThread(xe::cpu::ppc::PPCContext* context) {
  return xe::load_and_swap<uint32_t>(context->virtual_membase +
                                     uint32_t(context->r[13]) +
                                     XE_GUEST_PCR_THREAD);
}
void EnterSlow(xe::cpu::ppc::PPCContext* context, xe::kernel::KernelState*) {
  ++lock_calls;
  if (!uint32_t(context->r[3])) return;
  auto* count = reinterpret_cast<std::atomic<int32_t>*>(
      LockAt(context, XE_GUEST_LOCK_COUNT));
  const uint32_t thread = LockThread(context);
  if (xe::load_and_swap<uint32_t>(LockAt(context, XE_GUEST_LOCK_OWNER)) ==
      thread) {
    ++*count;
    auto* times = LockAt(context, XE_GUEST_LOCK_RECURSION);
    xe::store_and_swap<uint32_t>(times,
                                 xe::load_and_swap<uint32_t>(times) + 1);
    return;
  }
  for (int32_t free = -1; !count->compare_exchange_weak(free, 0); free = -1) {
    std::this_thread::yield();
  }
  xe::store_and_swap<uint32_t>(LockAt(context, XE_GUEST_LOCK_RECURSION), 1);
  xe::store_and_swap<uint32_t>(LockAt(context, XE_GUEST_LOCK_OWNER), thread);
}
void LeaveSlow(xe::cpu::ppc::PPCContext* context, xe::kernel::KernelState*) {
  ++lock_calls;
  if (!uint32_t(context->r[3])) return;
  auto* times = LockAt(context, XE_GUEST_LOCK_RECURSION);
  const uint32_t left = xe::load_and_swap<uint32_t>(times) - 1;
  xe::store_and_swap<uint32_t>(times, left);
  if (!left) {
    xe::store_and_swap<uint32_t>(LockAt(context, XE_GUEST_LOCK_OWNER), 0);
  }
  --*reinterpret_cast<std::atomic<int32_t>*>(
      LockAt(context, XE_GUEST_LOCK_COUNT));
}

bool FreeLocksStayInGuestCode(xe::Memory* memory,
                              xe::cpu::Processor* processor,
                              xe::cpu::Module* module,
                              xe::cpu::ThreadState* state, uint32_t stack,
                              uint32_t pcr) {
  using xe::cpu::Export;
  using xe::cpu::ExportTag;
  static Export enter(293, Export::Type::kFunction, "Enter",
                      ExportTag::kLockEnter);
  static Export leave(304, Export::Type::kFunction, "Leave",
                      ExportTag::kLockLeave);
  // enter: sc 2, blr; leave: the same; then r4 times enter, ++*r5, leave.
  const uint32_t code[] = {
      0x44000042, 0x4E800020, 0x44000042, 0x4E800020,
      0x7C0802A6, 0x9001FFF8, 0x9421FFA0,  // mflr, stw, stwu
      0x7C7D1B78, 0x7C9E2378, 0x7CBF2B78,  // mr r29-r31, r3-r5
      0x7FA3EB78, 0x4BFFFFD5,              // mr r3, r29; bl enter
      0x80DF0000, 0x38C60001, 0x90DF0000,  // lwz, addi, stw
      0x7FA3EB78, 0x4BFFFFC9,              // mr r3, r29; bl leave
      0x37DEFFFF, 0x4082FFE0,              // addic. r30, r30, -1; bne
      0x38210060, 0x8001FFF8, 0x7C0803A6, 0x4E800020,
  };
  for (uint32_t i = 0; i < sizeof(code) / 4; ++i) {
    xe::store_and_swap<uint32_t>(memory->TranslateVirtual(kLockCode + i * 4),
                                 code[i]);
  }
  for (uint32_t i = 0; i < 2; ++i) {
    xe::cpu::Function* function = nullptr;
    module->DeclareFunction(kLockCode + i * 8, &function);
    if (!function) return false;
    static_cast<xe::cpu::GuestFunction*>(function)->SetupExtern(
        i ? LeaveSlow : EnterSlow, i ? &leave : &enter);
    function->set_status(xe::cpu::Symbol::Status::kDeclared);
  }
  auto word = [&](uint32_t offset) {
    return xe::load_and_swap<uint32_t>(
        memory->TranslateVirtual(kLock + offset));
  };
  auto count = [&]() {
    return *reinterpret_cast<int32_t*>(
        memory->TranslateVirtual(kLock + XE_GUEST_LOCK_COUNT));
  };
  auto set = [&](int32_t taken, uint32_t times, uint32_t owner) {
    *reinterpret_cast<int32_t*>(
        memory->TranslateVirtual(kLock + XE_GUEST_LOCK_COUNT)) = taken;
    xe::store_and_swap<uint32_t>(
        memory->TranslateVirtual(kLock + XE_GUEST_LOCK_RECURSION), times);
    xe::store_and_swap<uint32_t>(
        memory->TranslateVirtual(kLock + XE_GUEST_LOCK_OWNER), owner);
  };
  // Runs enter (or leave); whether the export was called as said and the
  // section is as said after it.
  auto run = [&](bool entering, bool by_export, int32_t taken, uint32_t times,
                 uint32_t owner, uint32_t address = kLock) {
    lock_calls = 0;
    state->context()->r[3] = address;
    processor->Execute(state, kLockCode + (entering ? 0 : 8));
    return (lock_calls != 0) == by_export && count() == taken &&
           word(XE_GUEST_LOCK_RECURSION) == times &&
           word(XE_GUEST_LOCK_OWNER) == owner;
  };
  const uint32_t me = 0x12345678, other = 0x11223344;
  xe::store_and_swap<uint32_t>(
      memory->TranslateVirtual(pcr + XE_GUEST_PCR_THREAD), me);
  set(-1, 0, 0);
  if (!run(true, false, 0, 1, me) || !run(true, true, 1, 2, me) ||
      !run(false, true, 0, 1, me) || !run(false, false, -1, 0, 0)) {
    return false;
  }
  set(1, 1, me);  // one waiter: the export gives it back, from what it was
  if (!run(false, true, 0, 0, 0)) return false;
  set(0, 1, other);  // not its owner
  if (!run(false, true, -1, 0, 0)) return false;
  if (!run(true, true, -1, 0, 0, 0) || !run(false, true, -1, 0, 0, 0)) {
    return false;
  }

  // Two threads, one count.
  constexpr uint32_t kTimes = 300000;
  xe::store_and_swap<uint32_t>(memory->TranslateVirtual(kLockTotal), 0);
  auto second = std::make_unique<xe::cpu::ThreadState>(
      processor, 103, stack + 0x4000, pcr + 0x4000);
  xe::store_and_swap<uint32_t>(
      memory->TranslateVirtual(pcr + 0x4000 + XE_GUEST_PCR_THREAD), other);
  auto loop = [&](xe::cpu::ThreadState* thread) {
    thread->context()->r[3] = kLock;
    thread->context()->r[4] = kTimes;
    thread->context()->r[5] = kLockTotal;
    processor->Execute(thread, kLockCode + 16);
  };
  const auto start = std::chrono::steady_clock::now();
  loop(state);
  const double alone = std::chrono::duration<double, std::nano>(
                           std::chrono::steady_clock::now() - start)
                           .count();
  std::thread thread([&]() { loop(second.get()); });
  loop(state);
  thread.join();
  printf("a free critical section: %.1f ns for both calls\n", alone / kTimes);
  return xe::load_and_swap<uint32_t>(memory->TranslateVirtual(kLockTotal)) ==
             3 * kTimes &&
         count() == -1 && !word(XE_GUEST_LOCK_OWNER);
}

constexpr uint32_t kShortCode = kCodeBase + 0xFC80, kBlock = 0x70000200;

// The functions a title calls most are a few instructions and a branch, and
// what these leave out must not show: no record of a frame nothing returns
// into, a whole block for an aligned stvlx, status bits only from the forms
// that record.
bool ShortFunctionsKeepTheirAnswers(xe::Memory* memory,
                                    xe::cpu::Processor* processor,
                                    xe::cpu::ThreadState* state) {
  // leaf: r3 += 1. tail: r3 += 2, b leaf. calls: r4 times bl tail. pointers:
  // r4 times bctrl to r5. shift: sraw r3, r3, r4 with CA in r5. left, right:
  // the block at r4 with stvlx or stvrx to r3. floats: r4 times singles that
  // end where they began. status: fadd., fadd and fadd., each with FPSCR to r3.
  // copy: r5 times the block at r4 to r3 with both stores. bares: r4 calls,
  // four to a turn, of a blr. constants: what the compiler has worked out by
  // then, doublewords and vectors, to r3.
  enum : uint32_t {
    kLeaf = 0x00,
    kTail = 0x08,
    kCalls = 0x10,
    kPointers = 0x3C,
    kShift = 0x70,
    kLeft = 0x80,
    kRight = 0x8C,
    kFloats = 0x98,
    kStatus = 0xC0,
    kCopy = 0xE8,
    kBares = 0x108,
    kConstants = 0x140,
  };
  const uint32_t code[] = {
      0x38630001, 0x4E800020, 0x38630002, 0x4BFFFFF4, 0x7C0802A6, 0x9001FFF8,
      0x9421FFA0, 0x7C9E2378, 0x4BFFFFE9, 0x37DEFFFF, 0x4082FFF8, 0x38210060,
      0x8001FFF8, 0x7C0803A6, 0x4E800020, 0x7C0802A6, 0x9001FFF8, 0x9421FFA0,
      0x7C9E2378, 0x7CBF2B78, 0x7FE903A6, 0x4E800421, 0x37DEFFFF, 0x4082FFF4,
      0x38210060, 0x8001FFF8, 0x7C0803A6, 0x4E800020, 0x7C632630, 0x38A00000,
      0x7CA52914, 0x4E800020, 0x7C0020CE, 0x7C001D0E, 0x4E800020, 0x7C0020CE,
      0x7C001D4E, 0x4E800020, 0x7C8903A6, 0xEC6100B2, 0xEC83102A, 0xFCA02018,
      0xEC25182A, 0xEC211828, 0xEC211028, 0xEC210824, 0x4200FFE4, 0x4E800020,
      0xFC61102B, 0xFC00048E, 0xD8030000, 0xFC64202A, 0xFC00048E, 0xD8030008,
      0xFC64202B, 0xFC00048E, 0xD8030010, 0x4E800020, 0x7CA903A6, 0x38C00000,
      0x7C0430CE, 0x7C03350E, 0x7C03354E, 0x4200FFF4, 0x4E800020, 0x4E800020,
      0x7C0802A6, 0x9001FFF8, 0x9421FFA0, 0x7C9E2378, 0x4BFFFFED, 0x4BFFFFE9,
      0x4BFFFFE5, 0x4BFFFFE1, 0x37DEFFFC, 0x4082FFEC, 0x38210060, 0x8001FFF8,
      0x7C0803A6, 0x4E800020, 0x38C00000, 0x64C58212, 0x60A53456, 0xF8A30000,
      0x78A7A2E4, 0x60E70789, 0xF8E30008, 0x3D008212, 0xF9030010, 0x39000003,
      0x7C00400C, 0x39200020, 0x7C0349CE, 0x39000007, 0x7C20404C, 0x39200030,
      0x7C2349CE, 0x10400080, 0x39200040, 0x7C4349CE, 0x39200050, 0x7C0349CE,
      0x4E800020,
  };
  for (uint32_t i = 0; i < sizeof(code) / 4; ++i) {
    xe::store_and_swap<uint32_t>(memory->TranslateVirtual(kShortCode + i * 4),
                                 code[i]);
  }
  auto* const context = state->context();
  const uint64_t stack_pointer = context->r[1];
  auto run = [&](uint32_t function, uint64_t r3, uint64_t r4, uint64_t r5) {
    context->r[3] = r3;
    context->r[4] = r4;
    context->r[5] = r5;
    return processor->Execute(state, kShortCode + function) &&
           context->r[1] == stack_pointer;
  };
  // Nanoseconds for each of `times`, of the best of three.
  auto timed = [&](uint32_t function, uint64_t r3, uint64_t r4, uint64_t r5,
                   uint32_t times) {
    double best = 1e30;
    for (int i = 0; i < 3; ++i) {
      const auto start = std::chrono::steady_clock::now();
      if (!run(function, r3, r4, r5)) return -1.0;
      best = std::min(best, std::chrono::duration<double, std::nano>(
                                std::chrono::steady_clock::now() - start)
                                .count());
    }
    return best / times;
  };
  constexpr uint32_t kTimes = 1000000;

  if (!run(kLeaf, 5, 0, 0) || context->r[3] != 6 || !run(kTail, 5, 0, 0) ||
      context->r[3] != 8) {
    puts("a leaf and a tail branch");
    return false;
  }
  const double calls = timed(kCalls, 0, kTimes, 0, kTimes);
  if (calls < 0 || context->r[3] != 3 * kTimes) {
    puts("calls");
    return false;
  }
  const double bares = timed(kBares, 0, kTimes, 0, kTimes);
  if (bares < 0) {
    puts("calls of nothing");
    return false;
  }
  const double pointers =
      timed(kPointers, 0, kTimes, kShortCode + kTail, kTimes);
  if (pointers < 0 || context->r[3] != 3 * kTimes) {
    puts("calls through a pointer");
    return false;
  }

  const uint32_t values[] = {0,          1,          0x7FFFFFFF,
                             0x80000000, 0x80000001, 0xC0000000,
                             0xFFFFFFFF, 0x12345678, 0xFFFF0000};
  for (const uint32_t value : values) {
    for (uint32_t shift = 0; shift < 130; ++shift) {
      const int64_t whole = int32_t(value);
      const uint32_t by = shift & 0x3F;
      const uint64_t want = uint64_t(whole >> by);
      const uint64_t carry =
          whole < 0 && (by > 31 || (value & ((uint64_t(1) << by) - 1)));
      // What the upper half holds must not matter.
      if (!run(kShift, 0xABCD000000000000ull | value, shift, 0) ||
          context->r[3] != want || context->r[5] != carry) {
        printf("sraw %08X by %u: %016llX carry %llu\n", value, shift,
               static_cast<unsigned long long>(context->r[3]),
               static_cast<unsigned long long>(context->r[5]));
        return false;
      }
    }
  }

  uint8_t* const block = memory->TranslateVirtual<uint8_t*>(kBlock);
  for (uint32_t i = 0; i < 16; ++i) block[i] = uint8_t(0xA0 + i);
  for (uint32_t right = 0; right < 2; ++right) {
    for (uint32_t offset = 0; offset < 32; ++offset) {
      uint8_t want[64];
      std::memset(want, 0x55, sizeof(want));
      std::memset(block + 0x40, 0x55, sizeof(want));
      const uint32_t in_block = offset & 15;
      for (uint32_t i = 0; i < (right ? in_block : 16 - in_block); ++i) {
        if (right) {
          want[(offset & ~15u) + i] = uint8_t(0xA0 + 16 - in_block + i);
        } else {
          want[offset + i] = uint8_t(0xA0 + i);
        }
      }
      if (!run(right ? kRight : kLeft, kBlock + 0x40 + offset, kBlock, 0) ||
          std::memcmp(block + 0x40, want, sizeof(want))) {
        printf("%s at %u\n", right ? "stvrx" : "stvlx", offset);
        return false;
      }
    }
  }
  const uint64_t doublewords[3] = {0x82123456, 0x0008212345600789,
                                   0xFFFFFFFF82120000};
  uint8_t vectors[4][16];
  for (uint32_t i = 0; i < 16; ++i) {
    vectors[0][i] = vectors[3][i] = uint8_t(3 + i);
    vectors[1][i] = uint8_t(9 + i);
    vectors[2][i] = uint8_t(2 * (3 + i));
  }
  if (!run(kConstants, kBlock + 0x40, 0, 0) ||
      std::memcmp(block + 0x60, vectors, sizeof(vectors))) {
    puts("vector constants");
    return false;
  }
  for (uint32_t i = 0; i < 3; ++i) {
    const uint64_t got = xe::load_and_swap<uint64_t>(block + 0x40 + i * 8);
    if (got != doublewords[i]) {
      printf("doubleword %u: %016llX\n", i,
             static_cast<unsigned long long>(got));
      return false;
    }
  }
  // The end of a copy: stvrx one past the last page there is.
  if (!run(kRight, 0x70010000, kBlock, 0)) {
    puts("stvrx past a page");
    return false;
  }
  const double copies = timed(kCopy, kBlock + 0x40, kBlock, kTimes, kTimes);
  if (copies < 0 || std::memcmp(block + 0x40, block, 16)) {
    puts("a copy with both stores");
    return false;
  }

  context->f[1] = 1.0;
  context->f[2] = 2.0;
  const double floats = timed(kFloats, 0, kTimes, 0, kTimes);
  if (floats < 0 || context->f[1] != 1.0 || context->f[5] != 4.0) {
    puts("singles");
    return false;
  }
  // inf - inf is invalid. The addition after it leaves that where it is, and
  // the recording one after that has nothing to report.
  context->f[1] = std::numeric_limits<double>::infinity();
  context->f[2] = -context->f[1];
  context->f[4] = 1.0;
  if (!run(kStatus, kBlock + 0x40, 0, 0)) return false;
  const uint32_t kSummary = 0xF0000000, kInvalid = 0xA0000000;
  const uint32_t want[3] = {kInvalid, kInvalid, 0};
  for (uint32_t i = 0; i < 3; ++i) {
    const uint32_t got =
        xe::load_and_swap<uint32_t>(block + 0x40 + i * 8 + 4) & kSummary;
    if (got != want[i]) {
      printf("FPSCR %u: %08X, want %08X\n", i, got, want[i]);
      return false;
    }
  }
  printf(
      "a call of a blr %.1f ns; a call and a tail branch %.1f ns, through "
      "a pointer %.1f ns; stvlx and stvrx of a block %.1f ns; seven singles "
      "and a frsp "
      "%.1f ns\n",
      bares, calls, pointers, copies, floats);
  return true;
}

constexpr uint32_t kWaitCode = kLockCode + 0x220;
constexpr uint32_t kWork = 0x30, kWorkDone = 0x34;  // from the lock
uint32_t offers = 0, offers_until_work = 0;
xe::Memory* offers_memory = nullptr;

// What the host is offered the processor through. The thread waited for gets
// its turn here, now and then.
void OfferTaken(void*) {
  if (++offers % offers_until_work == 0) {
    xe::store_and_swap<uint32_t>(offers_memory->TranslateVirtual(kLock + kWork),
                                 1);
  }
}

// Loops that only wait for another thread offer the processor, and no others.
bool WaitingLoopsOfferTheProcessor(xe::Memory* memory,
                                   xe::cpu::Processor* processor,
                                   xe::cpu::ThreadState* state) {
  // flag: until there is work at r3. worker: for the lock at r3, two pieces of
  // work, looked for with the lock taken. And no waiting: length: strlen of r3.
  // count: bdnz r4 times. beat: counts at r3 + 4 up to what is at r3. walk: a
  // list to its end.
  // And with a function called each turn: fence: as the Direct3D library waits
  // for the GPU, noting the time in its frame. iterate: a list again, with the
  // place in it only in the frame.
  enum : uint32_t {
    kFlag = 0x00,
    kWorker = 0x10,
    kLength = 0x78,
    kCount = 0x94,
    kBeat = 0xA0,
    kWalk = 0xBC,
    kFence = 0xD0,
    kIterate = 0x124,
  };
  const uint32_t code[] = {
      0x80830000, 0x2C040000, 0x4182FFF8, 0x4E800020, 0x7C0802A6, 0x9001FFF8,
      0x9421FFA0, 0x7C7D1B78, 0x3BC00002, 0x7FA3EB78, 0x4BFFFDB9, 0x809D0030,
      0x2C040000, 0x41820020, 0x38800000, 0x909D0030, 0x80BD0034, 0x38A50001,
      0x90BD0034, 0x7C05F000, 0x41820010, 0x7FA3EB78, 0x4BFFFD91, 0x4BFFFFC8,
      0x7FA3EB78, 0x4BFFFD85, 0x38210060, 0x8001FFF8, 0x7C0803A6, 0x4E800020,
      0x7C651B78, 0x88850000, 0x38A50001, 0x2C040000, 0x4082FFF4, 0x7C632850,
      0x4E800020, 0x7C8903A6, 0x42000000, 0x4E800020, 0x80A30004, 0x38A50001,
      0x90A30004, 0x80830000, 0x7C052000, 0x4180FFEC, 0x4E800020, 0x7C651B78,
      0x80A50000, 0x2C050000, 0x4082FFF8, 0x4E800020, 0x7C0802A6, 0x9001FFF8,
      0x9421FF80, 0x7C7E1B78, 0x3BE00000, 0x93E10050, 0x38610050, 0x48000029,
      0x28030000, 0x41820010, 0x817E0000, 0x2C0B0000, 0x4182FFE4, 0x38210080,
      0x8001FFF8, 0x7C0803A6, 0x4E800020, 0x81630000, 0x91630004, 0x38600001,
      0x4E800020, 0x7C0802A6, 0x9001FFF8, 0x9421FF80, 0x90610050, 0x38610050,
      0x4800001D, 0x28030000, 0x4082FFF4, 0x38210080, 0x8001FFF8, 0x7C0803A6,
      0x4E800020, 0x81630000, 0x816B0000, 0x91630000, 0x7D635B78, 0x39600000,
      0x28030000, 0x4D820020, 0x38600001, 0x4E800020,
  };
  for (uint32_t i = 0; i < sizeof(code) / 4; ++i) {
    xe::store_and_swap<uint32_t>(memory->TranslateVirtual(kWaitCode + i * 4),
                                 code[i]);
  }
  auto word = [&](uint32_t address) {
    return memory->TranslateVirtual<uint8_t*>(address);
  };
  struct Restore {
    void (*was)(void*) = xe::cpu::backend::idle_turn_handler;
    ~Restore() { xe::cpu::backend::idle_turn_handler = was; }
  } restore;
  xe::cpu::backend::idle_turn_handler = OfferTaken;
  offers_memory = memory;
  // Ends the wait of a loop that offers nothing, so that it fails here and the
  // test does not hang.
  struct Rescue {
    std::atomic<bool> done{false};
    std::thread thread;
    explicit Rescue(xe::Memory* memory)
        : thread([this, memory] {
            for (int i = 0; !done.load(); ++i) {
              std::this_thread::sleep_for(std::chrono::milliseconds(10));
              if (i > 1000) {
                xe::store_and_swap<uint32_t>(
                    memory->TranslateVirtual(kLock + kWork), 1);
              }
            }
          }) {}
    ~Rescue() {
      done.store(true);
      thread.join();
    }
  } rescue(memory);
  auto* const context = state->context();
  auto run = [&](uint32_t function, uint32_t r3, uint32_t r4,
                 uint32_t until_work) {
    offers = 0;
    offers_until_work = until_work;
    context->r[3] = r3;
    context->r[4] = r4;
    return processor->Execute(state, kWaitCode + function);
  };
  auto is = [](const char* what, bool right) {
    if (!right) printf("%s: %u offers\n", what, offers);
    return right;
  };
  xe::store_and_swap<uint32_t>(word(kLock + kWork), 0);
  xe::store_and_swap<uint32_t>(word(kLock + kWorkDone), 0);
  if (!is("a flag", run(kFlag, kLock + kWork, 0, 5) && offers == 5)) {
    return false;
  }
  xe::store_and_swap<uint32_t>(word(kLock + kWork), 0);
  lock_calls = 0;
  if (!is("a worker",
          run(kWorker, kLock, 0, 3) && offers == 6 && !lock_calls &&
              xe::load_and_swap<uint32_t>(word(kLock + kWorkDone)) == 2)) {
    return false;
  }
  // The counts start again with each piece of work, so this is 256 turns and 2
  // times 16, twice, and no offer when there is always something to do.
  xe::store_and_swap<uint32_t>(word(kLock + kWork), 1);
  xe::store_and_swap<uint32_t>(word(kLock + kWorkDone), 0);
  if (!is("a busy worker", run(kWorker, kLock, 0, 1) && offers == 1)) {
    return false;
  }
  const uint32_t memory_used = 0x70002000, kLong = 0x1000;
  std::memset(word(memory_used), 'x', kLong);
  *word(memory_used + kLong) = 0;
  if (!is("strlen", run(kLength, memory_used, 0, 1) && !offers &&
                        uint32_t(context->r[3]) == kLong + 1)) {
    return false;
  }
  if (!is("a count", run(kCount, 0, 5000, 1) && !offers)) return false;
  xe::store_and_swap<uint32_t>(word(memory_used), 5000);
  xe::store_and_swap<uint32_t>(word(memory_used + 4), 0);
  if (!is("a beat", run(kBeat, memory_used, 0, 1) && !offers)) return false;
  for (uint32_t i = 0; i < kLong; i += 4) {
    xe::store_and_swap<uint32_t>(word(memory_used + i),
                                 i + 4 < kLong ? memory_used + i + 4 : 0);
  }
  if (!is("a list", run(kWalk, memory_used, 0, 1) && !offers)) return false;
  xe::store_and_swap<uint32_t>(word(kLock + kWork), 0);
  if (!is("a fence", run(kFence, kLock + kWork, 0, 5) && offers == 5)) {
    return false;
  }
  return is("a list by calls", run(kIterate, memory_used, 0, 1) && !offers);
}

}  // namespace

int main() {
  if (!PassTablesGiveTheSameAnswers()) {
    return 1;
  }
  if (!GuestStringsReadSwapped()) {
    puts("FAIL: guest wide strings");
    return 1;
  }
  if (!ProfileStringsComeBackWhole()) {
    puts("FAIL: profile strings");
    return 1;
  }
  if (!FormatWidthsCostTheOutput()) {
    puts("FAIL: format widths");
    return 1;
  }
  if (!MessageBlocksMatchTheirStructures()) {
    puts("FAIL: app message blocks");
    return 1;
  }
  if (!EnumeratorsStopAtTheirLastItem()) {
    puts("FAIL: enumerators past their last item");
    return 1;
  }
  if (!ProfileFilesStayInTheirBytes()) {
    puts("FAIL: SPA and GPD files");
    return 1;
  }
  if (!AccountFilesKeepTheirFormat()) {
    puts("FAIL: account files");
    return 1;
  }
  if (!SettingsAreReadByTheirOwnType()) {
    puts("FAIL: settings read by another type");
    return 1;
  }
  if (!ContentNamesStayInTheirDirectory()) {
    puts("FAIL: content names and thumbnails");
    return 1;
  }
  if (!ConsoleSettingsStoreOnlyChanges()) {
    puts("FAIL: console settings");
    return 1;
  }
  if (!HandleTableKeepsItsBounds()) {
    return 1;
  }
  if (!HostCallRecordsStayTheCallers()) {
    puts("FAIL: host calls posted from their callers' frames");
    return 1;
  }
  if (!FatalErrorsStayInProcess()) {
    puts("FAIL: fatal error handling");
    return 1;
  }
  auto memory = std::make_unique<xe::Memory>();
  if (!memory->Initialize()) {
    puts("FAIL: guest memory");
    return 1;
  }
  auto processor =
      std::make_unique<xe::cpu::Processor>(memory.get(), nullptr);
#if XE_ARCH_AMD64
  auto backend = std::make_unique<xe::cpu::backend::x64::X64Backend>();
#elif XE_ARCH_ARM64
  auto backend = std::make_unique<xe::cpu::backend::a64::A64Backend>();
#endif
  if (!processor->Setup(std::move(backend))) {
    puts("FAIL: processor setup");
    return 1;
  }

  const uint32_t stack = 0x70000000, pcr = 0x7F000000;
  if (!Commit(memory.get(), kCodeBase, kCodeSize) ||
      !Commit(memory.get(), stack, 0x10000) ||
      !Commit(memory.get(), pcr, 0x10000)) {
    puts("FAIL: guest pages");
    return 1;
  }
  for (uint32_t f = 0; f < kFunctions + kRacedFunctions; ++f) {
    const uint32_t sum = kCodeBase + f * kStride;
    const uint32_t caller = sum + kCallerOffset;
    for (uint32_t i = 0; i < sizeof(kSum) / 4; ++i) {
      xe::store_and_swap<uint32_t>(memory->TranslateVirtual(sum + i * 4),
                                   kSum[i]);
    }
    for (uint32_t i = 0; i < sizeof(kCaller) / 4; ++i) {
      uint32_t code = kCaller[i];
      if (i == 3) {
        code |= (sum - (caller + i * 4)) & 0x03FFFFFC;
      }
      xe::store_and_swap<uint32_t>(memory->TranslateVirtual(caller + i * 4),
                                   code);
    }
  }
  {
    // A raw module whose file is not there is not loaded: nothing is read
    // through the handle that was not opened.
    xe::cpu::RawModule missing(processor.get());
    if (missing.LoadFile(kCodeBase, "jit-smoke-no-such-file.bin")) {
      puts("FAIL: a raw module with no file loaded");
      return 1;
    }
  }
  auto module = std::make_unique<xe::cpu::RawModule>(processor.get());
  module->set_name("jit-smoke");
  module->set_executable(true);
  module->SetAddressRange(kCodeBase, kCodeSize);
  xe::cpu::Module* const code_module = module.get();
  processor->AddModule(std::move(module));

  auto thread_state = std::make_unique<xe::cpu::ThreadState>(
      processor.get(), 100, stack + 0x8000, pcr);
  auto context = thread_state->context();
  const uint64_t stack_pointer = context->r[1];
  unsigned wrong = 0;
  // Compiled on the first pass, run from the code cache on the second.
  for (unsigned pass = 0; pass < 2; ++pass) {
    for (uint32_t f = 0; f < kFunctions; ++f) {
      const uint64_t n = 10 + f;
      const uint64_t want = n * (n + 1) / 2;
      const uint32_t sum = kCodeBase + f * kStride;
      context->r[3] = n;
      if (!processor->Execute(thread_state.get(), sum) ||
          context->r[3] != want || context->r[1] != stack_pointer) {
        if (wrong++ < 5) {
          printf("FAIL: sum %u pass %u: %llu, want %llu\n", f, pass,
                 static_cast<unsigned long long>(context->r[3]),
                 static_cast<unsigned long long>(want));
        }
      }
      context->r[3] = n;
      if (!processor->Execute(thread_state.get(), sum + kCallerOffset) ||
          context->r[3] != want + 1 || context->r[1] != stack_pointer) {
        if (wrong++ < 5) {
          printf("FAIL: caller %u pass %u: %llu, want %llu\n", f, pass,
                 static_cast<unsigned long long>(context->r[3]),
                 static_cast<unsigned long long>(want + 1));
        }
      }
    }
  }
  if (wrong) {
    return 1;
  }
  if (!FreeLocksStayInGuestCode(memory.get(), processor.get(), code_module,
                                thread_state.get(), stack, pcr)) {
    puts("FAIL: critical sections in generated code");
    return 1;
  }
  context->r[1] = stack_pointer;
  if (!ShortFunctionsKeepTheirAnswers(memory.get(), processor.get(),
                                      thread_state.get())) {
    puts("FAIL: short functions");
    return 1;
  }

  context->r[1] = stack_pointer;
  if (!WaitingLoopsOfferTheProcessor(memory.get(), processor.get(),
                                     thread_state.get())) {
    puts("FAIL: loops that wait");
    return 1;
  }

  // Two threads through functions neither has run, in the same order: each
  // is compiled by whichever gets to it first while the other waits for that
  // compile and then runs its result.
  struct Racer {
    std::unique_ptr<xe::cpu::ThreadState> state;
    unsigned wrong = 0;
  };
  Racer racers[2];
  for (uint32_t r = 0; r < 2; ++r) {
    const uint32_t racer_stack = 0x70100000 + r * 0x100000;
    const uint32_t racer_pcr = 0x7F100000 + r * 0x100000;
    if (!Commit(memory.get(), racer_stack, 0x10000) ||
        !Commit(memory.get(), racer_pcr, 0x10000)) {
      puts("FAIL: guest pages");
      return 1;
    }
    racers[r].state = std::make_unique<xe::cpu::ThreadState>(
        processor.get(), 200 + r, racer_stack + 0x8000, racer_pcr);
  }
  std::atomic<int> go{0};
  std::thread threads[2];
  for (uint32_t r = 0; r < 2; ++r) {
    threads[r] = std::thread([&, r] {
      Racer& racer = racers[r];
      auto racer_context = racer.state->context();
      while (!go.load()) {
        std::this_thread::yield();
      }
      for (uint32_t f = kFunctions; f < kFunctions + kRacedFunctions; ++f) {
        const uint64_t n = 10 + f;
        racer_context->r[3] = n;
        if (!processor->Execute(racer.state.get(),
                                kCodeBase + f * kStride + kCallerOffset) ||
            racer_context->r[3] != n * (n + 1) / 2 + 1) {
          ++racer.wrong;
        }
      }
    });
  }
  go.store(1);
  for (std::thread& thread : threads) {
    thread.join();
  }
  if (racers[0].wrong || racers[1].wrong) {
    printf("FAIL: %u and %u wrong results from two threads compiling the "
           "same functions\n",
           racers[0].wrong, racers[1].wrong);
    return 1;
  }
  racers[0].state.reset();
  racers[1].state.reset();

  // An address past every function used above.
  if (!SymbolWaitsEndWithItsStatus(
          code_module, kCodeBase + (kFunctions + kRacedFunctions) * kStride)) {
    puts("FAIL: a symbol another thread is declaring or defining");
    return 1;
  }

  if (fatal_returned.load()) {
    puts("FAIL: a thread went on after FatalErrorNoReturn");
    return 1;
  }
  printf("PASS: %u guest functions compiled and run by the JIT, loops, "
         "frames and calls between them, %u more by two threads at once, "
         "symbols waited for across threads; "
         "fatal errors reported without ending the process; "
         "20000 host calls run from records in their callers' frames\n",
         kFunctions * 2, kRacedFunctions * 2);
  fflush(stdout);
  thread_state.reset();
  processor.reset();
  memory.reset();
  return 0;
}
