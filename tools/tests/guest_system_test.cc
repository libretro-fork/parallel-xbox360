/* The kernel's module, object, video, info and debug exports as a title calls
 * them, with what a title should not give them. No GPU, guest code or
 * frontend. */
#include "xenia/emulator.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/profiling.h"
#include "xenia/cpu/export_resolver.h"
#include "xenia/cpu/ppc/ppc_context.h"
#include "xenia/cpu/thread_state.h"
#include "xenia/cpu/xex_module.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xthread.h"
#include "xenia/memory.h"
#include "xenia/vfs/devices/host_path_device.h"
#include "xenia/vfs/virtual_file_system.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
DECLARE_int32(console_type);
namespace fs = std::filesystem;
using xe::X_STATUS;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %u: %s\n", unsigned(__LINE__), #x); std::abort(); } } while (0)

static xe::Emulator* emulator;
static uint32_t scratch;  // guest memory for arguments
static bool finished;     // an exception ends the guest thread and no more

static uint64_t Call64(const char* name, std::initializer_list<uint64_t> args) {
  auto* context = xe::kernel::XThread::GetCurrentThread()->thread_state()->context();
  const xe::cpu::Export* target = nullptr;
  for (auto* e : emulator->export_resolver()->all_exports_by_name())
    if (!std::strcmp(e->name, name)) target = e;
  if (!target) std::fprintf(stderr, "no export %s\n", name);
  CHECK(target && args.size() <= 10);
  // Past eight, arguments are on the stack.
  const uint64_t stack = context->r[1];
  context->r[1] = scratch + 0x8000;
  unsigned i = 0;
  for (uint64_t arg : args) {
    if (i < 8) context->r[3 + i] = arg;
    else xe::store_and_swap<uint32_t>(context->virtual_membase + scratch + 0x8000 + 0x54 + (i - 8) * 8, uint32_t(arg));
    ++i;
  }
  target->function_data.trampoline(context);
  context->r[1] = stack;
  return context->r[3];
}
static uint32_t Call(const char* name, std::initializer_list<uint64_t> args) {
  return uint32_t(Call64(name, args));
}

static uint8_t* At(uint32_t address) { return emulator->memory()->TranslateVirtual(address); }
static void Put32(uint32_t address, uint32_t value) { xe::store_and_swap<uint32_t>(At(address), value); }
static uint32_t Get32(uint32_t address) { return xe::load_and_swap<uint32_t>(At(address)); }

// An ANSI_STRING at @slot of scratch.
static uint32_t String(unsigned slot, const char* text) {
  const uint32_t at = scratch + 0x100 + slot * 0x100, length = uint32_t(std::strlen(text));
  std::memcpy(At(at + 8), text, length + 1);
  Put32(at, length << 16 | (length + 1));
  Put32(at + 4, at + 8);
  return at;
}
static uint32_t Text(unsigned slot, const char* text) { return String(slot, text) + 8; }

static void TestLinks() {
  // A link that leads to itself, by one more. Resolving it never came back.
  CHECK(!Call("ObCreateSymbolicLink", {String(0, "\\??\\loopa:"), String(1, "loopb:")}));
  CHECK(!Call("ObCreateSymbolicLink", {String(0, "\\??\\loopb:"), String(1, "loopa:")}));
  auto* files = emulator->file_system();
  CHECK(!files->ResolvePath("loopa:\\x"));
  CHECK(!Call("ObDeleteSymbolicLink", {String(0, "\\??\\loopa:")}));
  CHECK(!Call("ObDeleteSymbolicLink", {String(0, "\\??\\loopb:")}));
  // A link of no name is at the start of every path.
  CHECK(Call("ObCreateSymbolicLink", {String(0, ""), String(1, "nowhere:")}));
  CHECK(files->ResolvePath("box:\\header.xex"));
  // Links to links still work.
  CHECK(!Call("ObCreateSymbolicLink", {String(0, "\\??\\again:"), String(1, "box:")}));
  CHECK(files->ResolvePath("again:\\header.xex"));
}

static void TestObjects() {
  // Closing the source, with the same access asked for as well.
  CHECK(!Call("NtCreateEvent", {scratch + 0x40, 0, 0, 0}));
  const uint32_t event = Get32(scratch + 0x40);
  CHECK(!Call("NtDuplicateObject", {event, scratch + 0x44, 3}));
  const uint32_t copy = Get32(scratch + 0x44);
  CHECK(copy != event && Call("NtSetEvent", {event, 0}) == 0xC0000008 && !Call("NtSetEvent", {copy, 0}));
  CHECK(!Call("NtClose", {copy}));
  // The current thread's name is not a handle to close.
  CHECK(!Call("NtDuplicateObject", {0xFFFFFFFE, scratch + 0x44, 1}));
  CHECK(!Call("NtDuplicateObject", {0xFFFFFFFE, scratch + 0x48, 1}));
  CHECK(!Call("NtClose", {Get32(scratch + 0x44)}) && !Call("NtClose", {Get32(scratch + 0x48)}));
  // An object whose size and header came to a few bytes.
  std::memset(At(scratch + 0x60), 0, 0x40);
  CHECK(Call("ObCreateObject", {scratch + 0x60, 0, 0xFFFFFFF8, scratch + 0x40}) == 0xC000009A);
}

static void TestVideo() {
  Call("VdGetCurrentDisplayGamma", {0, 0});
  Call("VdGetCurrentDisplayInformation", {0});
  Call("VdQueryVideoMode", {0});
  Call("VdQueryRealVideoMode", {0});
  Call("VdGetSystemCommandBuffer", {0, 0});
  Call("VdSwap", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
}

static void TestModules(const fs::path& box) {
  CHECK(Call("XexCheckExecutablePrivilege", {40}) == 0);
  CHECK(Call("XexGetModuleHandle", {Text(0, "xboxkrnl.exe"), 0}));
  CHECK(!Call("XexGetModuleHandle", {Text(0, "xboxkrnl.exe"), scratch + 0x40}));
  const uint32_t kernel = Get32(scratch + 0x40);
  CHECK(kernel);
  CHECK(Call("XexGetModuleSection", {kernel, 0, scratch + 0x40, scratch + 0x44}));
  CHECK(Call("XexGetModuleSection", {0, Text(0, "x"), scratch + 0x40, scratch + 0x44}));
  CHECK(Call("XexGetProcedureAddress", {kernel, 1, 0}));
  CHECK(Call("XexLoadImage", {0, 8, 0, scratch + 0x40}));
  CHECK(Call("XexUnloadImage", {0}) == 0xC0000008);
  Call("ExRegisterTitleTerminateNotification", {0, 1});

  // Headers: all there, cut short, and of a file of nothing. The buffer's old
  // bytes were taken for the header of the last two.
  std::vector<char> image(0x1000);
  std::memcpy(image.data(), "XEX2", 4);
  xe::store_and_swap<uint32_t>(image.data() + 8, 0x1000);
  image[0xFFF] = 0x77;
  std::ofstream(box / "header.xex", std::ios::binary).write(image.data(), 0x1000);
  std::ofstream(box / "cut.xex", std::ios::binary).write(image.data(), 0xC00);
  std::ofstream(box / "small.xex", std::ios::binary).write(image.data(), 16);
  CHECK(!Call("XexLoadImageHeaders", {String(0, "box:\\header.xex"), scratch + 0x2000, 0x1000}));
  CHECK(At(scratch + 0x2FFF)[0] == 0x77);
  CHECK(Call("XexLoadImageHeaders", {String(0, "box:\\cut.xex"), scratch + 0x2000, 0x1000}) == 0xC000007B);
  CHECK(Call("XexLoadImageHeaders", {String(0, "box:\\small.xex"), scratch + 0x2000, 0x1000}) == 0xC000007B);
  CHECK(Call("XexLoadImageHeaders", {0, scratch + 0x2000, 0x1000}) == 0xC000000D);
}

// A XEX of one 64 KB page at @base, as it is: neither encrypted nor packed.
static std::vector<uint8_t> Image(uint32_t base, bool executable) {
  constexpr uint32_t kHeader = 0x400, kSecurity = 0x40;
  std::vector<uint8_t> xex(kHeader + 0x10000);
  auto put = [&](uint32_t at, uint32_t value) { xe::store_and_swap<uint32_t>(&xex[at], value); };
  std::memcpy(xex.data(), "XEX2", 4);
  put(8, kHeader); put(0x10, kSecurity); put(0x14, 1);
  put(0x18, 0x3FF); put(0x1C, 0x300);
  put(0x300, 8);
  put(kSecurity, 0x184 + 24); put(kSecurity + 4, 0x10000);
  put(kSecurity + 0x110, base);
  put(kSecurity + 0x180, 1); put(kSecurity + 0x184, 1 << 4 | 1);
  if (executable) std::memcpy(&xex[kHeader], "MZ\x90", 4);
  xex[kHeader + 0x8000] = 0x42;
  return xex;
}

static void TestImages() {
  auto* memory = emulator->memory();
  auto* heap = memory->LookupHeap(0x88000000);
  auto alloc = [&](uint32_t address) {
    return heap->AllocFixed(address, 0x10000, 0, xe::kMemoryAllocationReserve | xe::kMemoryAllocationCommit,
        xe::kMemoryProtectRead | xe::kMemoryProtectWrite);
  };
  auto taken = [&](uint32_t address) {
    xe::HeapAllocationInfo info;
    CHECK(heap->QueryRegionInfo(address, &info));
    return info.state && info.allocation_base == address && info.allocation_size == 0x10000;
  };
  // Next to where the image goes, and in its place.
  CHECK(alloc(0x88010000) && alloc(0x88000000));
  xe::cpu::XexModule first(emulator->processor(), emulator->kernel_state());
  auto xex = Image(0x88000000, true);
  CHECK(first.Load("first", "first", xex.data(), xex.size()));
  CHECK(At(0x88008000)[0] == 0x42);
  // Loading forgot every allocation of the heap: this page was free.
  CHECK(taken(0x88000000) && taken(0x88010000));
  // A second image does not take the first one's pages from it.
  xe::cpu::XexModule second(emulator->processor(), emulator->kernel_state());
  xex = Image(0x88020000, true);
  CHECK(second.Load("second", "second", xex.data(), xex.size()));
  CHECK(taken(0x88000000) && taken(0x88010000) && taken(0x88020000));
  // Nor does one that no key makes an image keep any.
  xe::cpu::XexModule none(emulator->processor(), emulator->kernel_state());
  xex = Image(0x88030000, false);
  CHECK(!none.Load("none", "none", xex.data(), xex.size()) && !none.loaded());
  CHECK(!taken(0x88030000) && taken(0x88020000));
  CHECK(second.Unload() && !taken(0x88020000) && taken(0x88000000));
  CHECK(first.Unload() && !taken(0x88000000) && heap->Release(0x88010000));
}

static void TestDebug() {
  auto* memory = emulator->memory();
  const uint32_t page = memory->SystemHeapAlloc(0x1000);
  std::memcpy(At(page), "0123456789", 10);
  // All the way to the end of the memory there is, over itself, and of
  // memory that is none.
  CHECK(int32_t(Call("DmSetMemory", {page + 2, 8, page, scratch + 0x40})) >= 0 && Get32(scratch + 0x40) == 8);
  CHECK(!std::memcmp(At(page), "0101234567", 10));
  CHECK(int32_t(Call("DmGetMemory", {page, 0x800, page + 0x800, scratch + 0x40})) >= 0);
  CHECK(int32_t(Call("DmGetMemory", {0x5F000000, 16, page, scratch + 0x40})) < 0 && !Get32(scratch + 0x40));
  CHECK(int32_t(Call("DmGetMemory", {page, 0xFFFFFFF0, page + 0x20, scratch + 0x40})) < 0);
  CHECK(int32_t(Call("DmSetMemory", {0x5F000000, 16, page, 0})) < 0);
  CHECK(int32_t(Call("DmCaptureStackBackTrace", {4, 0})) < 0);
  CHECK(int32_t(Call("DmQueryTitleMemoryStatistics", {0})) < 0);
  Put32(scratch + 0x40, 0xFFFFFFFF);
  CHECK(int32_t(Call("DmGetThreadList", {scratch + 0x2000, scratch + 0x40})) < 0);
  Put32(scratch + 0x40, 64);
  CHECK(int32_t(Call("DmGetThreadList", {scratch + 0x2000, scratch + 0x40})) >= 0 && Get32(scratch + 0x40));

  // Asking about a thread over and over takes no more memory.
  const uint32_t id = xe::kernel::XThread::GetCurrentThreadId();
  uint32_t name = 0;
  for (unsigned i = 0; i < 100; ++i) {
    CHECK(int32_t(Call("DmGetThreadInfoEx", {id, scratch + 0x2000})) >= 0);
    const uint32_t at = Get32(scratch + 0x2000 + 40);
    CHECK(at && (!name || at == name));
    name = at;
  }
  CHECK(std::strlen(reinterpret_cast<char*>(At(name))) + 1 == Get32(scratch + 0x2000 + 44));
  CHECK(Get32(Get32(scratch + 0x2000 + 20)) == xe::kernel::XThread::GetCurrentThread()->stack_base());
  memory->SystemHeapFree(page);
}

static void TestInfo() {
  CHECK(Call64("XamFeatureEnabled", {0}) == 1 && !Call64("XamFeatureEnabled", {33}));
  CHECK(!Call64("XamFeatureEnabled", {36}) && !Call64("XamFeatureEnabled", {~0ull}));
  CHECK(Call("XamGetOnlineSchema", {}) && Call("XamGetOnlineSchema", {}) == Call("XamGetOnlineSchema", {}));
  CHECK(Call("XamAlloc", {0, 0xFFFFFF00, scratch + 0x40}) == 0x8007000E && !Get32(scratch + 0x40));
  CHECK(Call("XamAlloc", {0, 16, 0}) == 0x80070057);
  CHECK(!Call("XamAlloc", {0, 16, scratch + 0x40}) && Get32(scratch + 0x40));
  CHECK(!Call("XamFree", {Get32(scratch + 0x40)}));
  CHECK(Call("XamBuildResourceLocator", {0, 0, 0, scratch + 0x2000, 16}));
  CHECK(Call("XamBuildXamResourceLocator", {0, scratch + 0x2000, 16}));
  CHECK(Call("XamGetCachedTitleName", {0, 0, 0}));
  CHECK(Call("XamGetExecutionId", {0}));
  CHECK(Call("RtlRandom", {0}) == 0);
  CHECK(!Call("GetModuleHandleA", {Text(0, "none.xex")}));
  CHECK(!Call("QueryPerformanceFrequency", {0}));
  // The number of a hardware thread there is none of.
  CHECK(!Call("XapipCreateThread", {0, 0x10000, scratch, 0, 4, 9, 0}));
  // The timeout's address is the guest's.
  CHECK(Call64("XapiFormatTimeOut", {scratch + 0x50, 20}) == scratch + 0x50);
  CHECK(xe::load_and_swap<int64_t>(At(scratch + 0x50)) == -200000);
  // A wait says how it ended. Every one failed, the finished ones too.
  CHECK(!Call("NtCreateEvent", {scratch + 0x40, 0, 0, 1}));
  const uint32_t event = Get32(scratch + 0x40);
  CHECK(Call("WaitForSingleObject", {event, 20}) == 0);
  CHECK(!Call("NtClearEvent", {event}) && Call("WaitForSingleObject", {event, 20}) == 0x102);
  CHECK(!Call("NtClose", {event}) && Call("WaitForSingleObject", {event, 20}) == 0xFFFFFFFF);
}

static void Test(const fs::path& box) {
  scratch = emulator->memory()->SystemHeapAlloc(0x10000);
  CHECK(scratch);
  TestModules(box);
  TestLinks();
  TestObjects();
  TestVideo();
  TestImages();
  TestDebug();
  TestInfo();
  finished = true;
}

int main() {
  xe::InitializeLogging("guest_system_test");
  xe::Profiler::Initialize();
  const fs::path root = fs::absolute("build/tests/guest-system-run");
  fs::remove_all(root);
  fs::create_directories(root / "box");
  cvars::console_type = 1;  // a test kit, which has the debug module
  xe::Emulator instance({}, root, root, root);
  emulator = &instance;
  CHECK(instance.Setup(true, {}, {}, {}) == X_STATUS_SUCCESS);
  auto device = std::make_unique<xe::vfs::HostPathDevice>("\\Device\\TestBox", root / "box", false);
  for (const char* name : {"header.xex", "cut.xex", "small.xex"}) std::ofstream(root / "box" / name) << "x";
  CHECK(device->Initialize());
  instance.file_system()->RegisterDevice(std::move(device));
  instance.file_system()->RegisterSymbolicLink("box:", "\\Device\\TestBox");
  {
    auto thread = xe::kernel::object_ref<xe::kernel::XHostThread>(new xe::kernel::XHostThread(
        instance.kernel_state(), 128 * 1024, 0, [&]() { Test(root / "box"); return 0; },
        instance.kernel_state()->GetSystemProcess()));
    CHECK(thread->Create() == X_STATUS_SUCCESS);
    xe::threading::Wait(thread->thread(), false);
  }
  CHECK(finished);
  instance.Shutdown();
  std::puts("PASS: images, links, objects, debug memory, waits and arguments that are none");
  return 0;
}
