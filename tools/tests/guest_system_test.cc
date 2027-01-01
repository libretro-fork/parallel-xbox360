/* The kernel's module, object, video, info and debug exports as a title calls
 * them, with what a title should not give them. No GPU, guest code or
 * frontend. */
#include <fstream>
#include <thread>
#include <vector>

#include "guest_export_harness.h"
#include "xenia/patcher/patcher.h"
#include "libretro/libretro_gamedb.h"
#include "xenia/base/cvar.h"
#include "xenia/cpu/xex_module.h"
#include "xenia/kernel/xconfig.h"
#include "xenia/kernel/xevent.h"
DECLARE_int32(console_type);
DECLARE_uint32(audio_flag);
DECLARE_bool(allow_nui_initialization);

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

// Whether another thread can take the global lock while the last handle of an
// object is closed.
static bool closed_free;
struct Closed : xe::kernel::XEvent {
  using XEvent::XEvent;
  ~Closed() override {
    std::thread([] {
      auto& mutex = xe::global_critical_region::mutex();
      closed_free = mutex.try_lock();
      if (closed_free) mutex.unlock();
    }).join();
  }
};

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
  // What goes with an object can take long, which others do not wait for.
  for (int way = 0; way < 2; ++way) {
    auto* closed = new Closed(xe::kernel::KernelState::shared());
    closed->Initialize(true, false);
    const uint32_t handle = closed->handle();
    closed_free = false;
    closed->Release();
    CHECK(!closed_free);
    if (way) CHECK(!xe::kernel::KernelState::shared()->object_table()->RemoveHandle(handle));
    else CHECK(!Call("NtClose", {handle}));
    CHECK(closed_free && Call("NtSetEvent", {handle, 0}) == 0xC0000008);
  }
  // An object whose size and header came to a few bytes.
  std::memset(At(scratch + 0x60), 0, 0x40);
  CHECK(Call("ObCreateObject", {scratch + 0x60, 0, 0xFFFFFFF8, scratch + 0x40}) == 0xC000009A);
}

// What a title is told a page was, so that it can make it that again.
static void TestProtect() {
  const uint32_t base = scratch + 0x40, size = scratch + 0x44, old = scratch + 0x48;
  Put32(base, 0);
  Put32(size, 0x3000);
  CHECK(!Call("NtAllocateVirtualMemory", {base, size, 0x3000, 4, 0}));
  const uint32_t pages = Get32(base);
  // Read and write is 4, and to read alone 2.
  const auto protect = [&](uint32_t at, uint32_t length, uint32_t access) {
    Put32(base, at);
    Put32(size, length);
    CHECK(!Call("NtProtectVirtualMemory", {base, size, access, old, 0}));
    return Get32(old);
  };
  CHECK(protect(pages, 0x1000, 2) == 4 && Get32(base) == pages && Get32(size) == 0x1000);
  CHECK(protect(pages, 0x1000, 0x204) == 2 && Call("MmQueryAddressProtect", {pages}) == 0x204);
  CHECK(protect(pages, 0x1000, 1) == 0x204);
  CHECK(protect(pages, 0x1000, 4) == 1);
  Put32(pages, 5);
  // A few bytes on both sides of a bound are two pages.
  CHECK(protect(pages + 0xFFC, 8, 2) == 4 && Get32(base) == pages && Get32(size) == 0x2000);
  CHECK(Call("MmQueryAddressProtect", {pages + 0x1000}) == 2 && Call("MmQueryAddressProtect", {pages + 0x2000}) == 4);
  CHECK(protect(pages, 0x2000, 4) == 2);
  Put32(pages + 0x1000, 6);
  Put32(base, pages);
  Put32(size, 0);
  CHECK(!Call("NtFreeVirtualMemory", {base, size, 0x8000, 0}));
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

// The exports of an image whose tables name more than it has. A name in the
// text of the last page's end has no end itself.
static void TestExports() {
  auto xex = Image(0x88040000, true);
  auto le = [&](uint32_t at, uint32_t value) { std::memcpy(&xex[0x400 + at], &value, 4); };
  auto header = [&](uint32_t at, uint32_t value) { xe::store_and_swap<uint32_t>(&xex[at], value); };
  // Exports by name, at 0x1000 of the image.
  header(0x14, 2);
  header(0x20, 0x00E10402); header(0x24, 0x310);
  header(0x310, 0x1000); header(0x314, 0x100);
  le(0x1000 + 20, 0xFFFFFFFF); le(0x1000 + 24, 0xFFFFFFFF);
  le(0x1000 + 28, 0x40); le(0x1000 + 32, 0xEFF4); le(0x1000 + 36, 0x60);
  le(0x1040, 0x8000);
  le(0xFFF4, 0x80); le(0xFFF8, 0xEFFC); le(0xFFFC, 0x41414141);
  std::memcpy(&xex[0x400 + 0x1080], "Entry", 6);
  auto load = [&](xe::cpu::XexModule& module) { CHECK(module.Load("exports", "exports", xex.data(), xex.size())); };
  {
    xe::cpu::XexModule named(emulator->processor(), emulator->kernel_state());
    load(named);
    CHECK(named.GetProcAddress("Entry") == 0x88048000 && named.GetProcAddress(uint16_t(0)) == 0x88048000);
    CHECK(!named.GetProcAddress("Entr") && !named.GetProcAddress("AAAA") && !named.GetProcAddress(uint16_t(0xFFFF)));
    CHECK(named.Unload());
  }
  // A table by ordinal at the end of the image, with one entry in it.
  header(0x40 + 0x160, 0x8804FFD0);
  uint8_t* table = &xex[0x400 + 0xFFD0];
  xe::store_and_swap<uint32_t>(table + 0x20, 0x8804); xe::store_and_swap<uint32_t>(table + 0x24, 0xFFFF);
  xe::store_and_swap<uint32_t>(table + 0x28, 1); xe::store_and_swap<uint32_t>(table + 0x2C, 0x8000);
  xe::cpu::XexModule by_ordinal(emulator->processor(), emulator->kernel_state());
  load(by_ordinal);
  CHECK(by_ordinal.GetProcAddress(uint16_t(1)) == 0x88048000 && !by_ordinal.GetProcAddress(uint16_t(2)));
  CHECK(!by_ordinal.GetProcAddress(uint16_t(0)) && by_ordinal.Unload());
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

// What a game changed of the console's settings is in the core's folder for its
// next run, is no other game's, and leaves the rest of its file alone. A folder
// that cannot be written to is no reason to end anything.
static void TestTitleSettings(const fs::path& box) {
  using xe::kernel::XConfig;
  gamedb::install_files(HostPathOf(box / "root"));
  const fs::path file = box / "root" / "config" / "12345678.config.toml";
  fs::create_directories(file.parent_path());
  std::ofstream(file) << "[Console]\naudio_flag = 2\n[GPU]\nx = 1\n";
  XConfig::LoadTitleSettings(0x12345678);
  CHECK(cvars::audio_flag == 2 && !cvars::allow_nui_initialization);
  XConfig::LoadTitleSettings(0x12345679);
  CHECK(cvars::audio_flag == 0x00010001);
  std::ofstream(file) << "[Console\naudio_flag = = 1";
  XConfig::LoadTitleSettings(0x12345678);
  CHECK(cvars::audio_flag == 0x00010001);
  XConfig::SetTitleFolder(HostPathOf(box / "header.xex"));  // no folder
  XConfig::LoadTitleSettings(0x12345678);
  CHECK(cvars::audio_flag == 0x00010001);
  gamedb::install_files(HostPathOf(box / "root"));
}

// Blocks of 16 bytes, and none of what a length that is no number of them has
// after the last.
static void TestCbc() {
  const uint32_t state = scratch + 0x2000, text = scratch + 0x3000, out = scratch + 0x3100, feed = scratch + 0x3200;
  for (uint32_t i = 0; i < 64; ++i) At(text)[i] = uint8_t(i * 5);
  Call("XeCryptAesKey", {state, text});
  std::memset(At(feed), 0, 16);
  std::memset(At(out), 0xA5, 64);
  Call("XeCryptAesCbc", {state, text, 20, out, feed, 1});
  CHECK(At(out)[15] != 0xA5 || At(out)[14] != 0xA5);
  for (uint32_t i = 16; i < 64; ++i) CHECK(At(out)[i] == 0xA5);
  std::memset(At(feed), 0, 16);
  Call("XeCryptAesCbc", {state, out, 31, out, feed, 0});
  CHECK(!std::memcmp(At(out), At(text), 16) && At(out)[16] == 0xA5);
}

// The patches of a title: what the core has of them as they are selected, and
// what the user has beside those. Only of this title and this executable.
static void TestPatches(const fs::path& box) {
  using xe::patcher::PatchFile;
  const fs::path folder = box / "patches";
  fs::create_directories(folder);
  const uint32_t at = scratch + 0x4000;
  const auto text = [&](const char* hash, uint32_t offset, const char* enabled, const char* more = "") {
    char out[512];
    std::snprintf(out, sizeof(out),
        "title_name = \"T\"\ntitle_id = \"4D5307E6\"\nhash = \"%s\"\n[[patch]]\nname = \"P\"\nis_enabled = %s\n%s\n"
        "[[patch.be32]]\naddress = 0x%08X\nvalue = 0x12345678\n[[patch.u16string]]\naddress = 0x%08X\nvalue = \"AB\"\n",
        hash, enabled, more, at + offset, at + offset + 4);
    return std::string(out);
  };
  const auto has = [&](uint32_t offset) {
    const bool patched = Get32(at + offset) == 0x12345678 && Get32(at + offset + 4) == 0x00410042;
    CHECK(patched || (!Get32(at + offset) && !Get32(at + offset + 4)));
    return patched;
  };
  const auto put = [&](const char* name, const std::string& content) { std::ofstream(folder / name) << content; };
  put("4D5307E6 - on.patch.toml", text("AB", 0x00, "true"));
  put("4D5307E6 - off.patch.toml", text("AB", 0x10, "false"));
  put("4D5307E6 - other.patch.toml", text("AC", 0x20, "true"));
  put("4D5307E6 - bad.patch.toml", text("AB", 0x30, "true") + "[[patch");
  put("4D5307E6 - nowhere.patch.toml", text("AB", 0x40, "true") + "[[patch.be32]]\naddress = 0x10\nvalue = 1\n");
  put("4D5307E6 - mine.patch.toml", text("AB", 0x50, "true"));
  put("notes.toml", text("AB", 0x60, "true"));
  std::memset(At(at), 0, 0x100);
  xe::patcher::Patcher patcher(HostPathOf(folder));
  // The core's own is not read from the folder, whatever is there.
  patcher.SetSelected({{"4D5307E6 - mine.patch.toml", text("AB", 0x70, "false"), {true}},
                       {"4D5307E6 - his.patch.toml", text("AB", 0x80, "true"), {false}},
                       {"4D5307E6 - its.patch.toml", text("AB", 0x90, "true"), {}}});
  CHECK(!patcher.ApplyPatchesForTitle(emulator->memory(), 0x4D5307E6, std::nullopt));
  CHECK(!patcher.ApplyPatchesForTitle(emulator->memory(), 0x4D5307E7, 0xAB));
  for (uint32_t offset = 0; offset < 0x100; offset += 0x10) CHECK(!has(offset));
  CHECK(!patcher.ApplyPatchesForTitle(emulator->memory(), 0x4D5307E6, 0xAB));
  for (uint32_t offset = 0; offset < 0x100; offset += 0x10)
    CHECK(has(offset) == (offset == 0 || offset == 0x40 || offset == 0x70 || offset == 0x90));
  put("4D5307E6 - mod.patch.toml", text("AB", 0xA0, "true", "writable_code = true"));
  CHECK(patcher.ApplyPatchesForTitle(emulator->memory(), 0x4D5307E6, 0xAB) && has(0xA0));
}

static void Test(const fs::path& box) {
  TestModules(box);
  TestLinks();
  TestObjects();
  TestProtect();
  TestVideo();
  TestImages();
  TestExports();
  TestDebug();
  TestInfo();
  TestTitleSettings(box);
  TestCbc();
  TestPatches(box);
}

// What is there for the next title once one has ended, and what a file is.
static void AfterTitle(const fs::path& root) {
  auto drives = []() {
    auto* files = emulator->file_system();
    return files->ResolvePath("cache:\\") && files->ResolvePath("cache0:\\") &&
           files->ResolvePath("cache1:\\") && !files->ResolvePath("scratch:\\");
  };
  CHECK(!drives());
  emulator->MountStandardDrives();
  CHECK(drives());
  emulator->ResetTitle();
  CHECK(drives());

  using Type = xe::Emulator::FileSignatureType;
  std::string disc(0x10000 + 2048, '\0');
  disc.replace(0x10000, 20, "MICROSOFT*XBOX*MEDIA");
  disc[0x10000 + 20] = 33;  // its directory's sector, which is not there
  const auto type = [&]() {
    std::ofstream(root / "disc.iso", std::ios::binary) << disc;
    return xe::Emulator::GetFileSignature(HostPathOf(root / "disc.iso"));
  };
  CHECK(type() == Type::Unknown);
  disc[0x10000 + 25] = 8;
  CHECK(type() == Type::XISO);
  CHECK(emulator->MountPath(HostPathOf(root / "disc.iso"), "\\Device\\Cdrom0"));
  disc[0x10000] = 'm';
  CHECK(type() == Type::Unknown);
}

int main() {
  after_test = AfterTitle;
  cvars::console_type = 1;  // a test kit, which has the debug module
  return RunGuestTest("guest_system_test", "box:", "box", Test,
      "PASS: images, links, objects, debug memory, patches, waits, drives and arguments that are none",
      {"header.xex", "cut.xex", "small.xex"});
}
