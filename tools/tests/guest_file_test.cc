/* The kernel's file exports as a title calls them, on a real folder. No GPU,
 * guest code or frontend. */
#include "xenia/emulator.h"
#include "xenia/base/clock.h"
#include "xenia/base/logging.h"
#include "xenia/base/profiling.h"
#include "xenia/cpu/export_resolver.h"
#include "xenia/cpu/ppc/ppc_context.h"
#include "xenia/cpu/thread_state.h"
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
#include <iterator>
#include <string>
namespace fs = std::filesystem;
using xe::X_STATUS;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %u: %s\n", unsigned(__LINE__), #x); std::abort(); } } while (0)

static xe::Emulator* emulator;
static uint32_t scratch;  // guest memory for arguments
static bool finished;     // an exception ends the guest thread and no more

static uint32_t Call(const char* name, std::initializer_list<uint32_t> args) {
  auto* context = xe::kernel::XThread::GetCurrentThread()->thread_state()->context();
  const xe::cpu::Export* target = nullptr;
  for (auto* e : emulator->export_resolver()->all_exports_by_name())
    if (!std::strcmp(e->name, name)) target = e;
  CHECK(target && args.size() <= 10);
  // Past eight, arguments are on the stack.
  const uint64_t stack = context->r[1];
  context->r[1] = scratch + 0x8000;
  unsigned i = 0;
  for (uint32_t arg : args) {
    if (i < 8) context->r[3 + i] = arg;
    else xe::store_and_swap<uint32_t>(context->virtual_membase + scratch + 0x8000 + 0x54 + (i - 8) * 8, arg);
    ++i;
  }
  target->function_data.trampoline(context);
  context->r[1] = stack;
  return uint32_t(context->r[3]);
}

static uint8_t* At(uint32_t address) { return emulator->memory()->TranslateVirtual(address); }
static void Put32(uint32_t address, uint32_t value) { xe::store_and_swap<uint32_t>(At(address), value); }
static void Put64(uint32_t address, uint64_t value) { xe::store_and_swap<uint64_t>(At(address), value); }
static uint32_t Get32(uint32_t address) { return xe::load_and_swap<uint32_t>(At(address)); }

// An OBJECT_ATTRIBUTES at scratch, with its string.
static uint32_t Attributes(const char* path, uint32_t root = 0) {
  const uint32_t length = uint32_t(std::strlen(path));
  std::memcpy(At(scratch + 0x100), path, length + 1);
  Put32(scratch + 0x20, length << 16 | (length + 1));
  Put32(scratch + 0x24, scratch + 0x100);
  Put32(scratch, root); Put32(scratch + 4, scratch + 0x20); Put32(scratch + 8, 64);
  return scratch;
}
// FILE_SYNCHRONOUS_IO_NONALERT, opened or created, for reading and writing.
static uint32_t Open(const char* path, uint32_t* status = nullptr, uint32_t root = 0) {
  const uint32_t result = Call("NtCreateFile", {scratch + 0x40, 0xC0000000, Attributes(path, root),
      scratch + 0x48, 0, 0x80, 0, 3, 0x20});
  if (status) *status = result;
  return result ? 0 : Get32(scratch + 0x40);
}
static uint32_t Write(uint32_t file, const char* text, int64_t offset, bool given = true) {
  std::memcpy(At(scratch + 0x1000), text, std::strlen(text));
  Put64(scratch + 0x50, uint64_t(offset));
  return Call("NtWriteFile", {file, 0, 0, 0, scratch + 0x48, scratch + 0x1000,
      uint32_t(std::strlen(text)), given ? scratch + 0x50 : 0});
}
static std::string Read(uint32_t file, uint32_t length, int64_t offset, bool given = true) {
  Put64(scratch + 0x50, uint64_t(offset));
  const uint32_t result = Call("NtReadFile", {file, 0, 0, 0, scratch + 0x48, scratch + 0x2000, length,
      given ? scratch + 0x50 : 0});
  if (result) return "error";
  return std::string(reinterpret_cast<char*>(At(scratch + 0x2000)), Get32(scratch + 0x4C));
}
static uint32_t Rename(uint32_t file, const char* path, bool replace = false) {
  const uint32_t length = uint32_t(std::strlen(path));
  std::memcpy(At(scratch + 0x100), path, length + 1);
  Put32(scratch + 0x60, replace); Put32(scratch + 0x64, 0);
  Put32(scratch + 0x68, length << 16 | (length + 1)); Put32(scratch + 0x6C, scratch + 0x100);
  return Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 16, 10});
}
static std::string Host(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

static void Test(const fs::path& box) {
  scratch = emulator->memory()->SystemHeapAlloc(0x10000);
  CHECK(scratch);
  uint32_t status, file, other;

  // The position follows a request with an offset, as it does one without.
  file = Open("cache:\\a");
  CHECK(file);
  CHECK(!Write(file, "0123456789", 0) && !Write(file, "AB", 2) && !Write(file, "CD", 0, false));
  CHECK(Host(box / "a") == "01ABCD6789");
  CHECK(Read(file, 3, 0) == "01A" && Read(file, 3, 0, false) == "BCD");
  CHECK(Read(file, 2, -2) == "67");
  // The end of the file, and the position by its other name.
  CHECK(!Write(file, "end", -1) && !Write(file, "!", -2));
  CHECK(Host(box / "a") == "01ABCD6789end!");
  // No offset of a file.
  CHECK(Write(file, "x", 0x100000000ll) == 0xC000007F && Host(box / "a").size() == 14);

  // A scattered read from the start, over the end of the file.
  Put32(scratch + 0x70, scratch + 0x2000); Put32(scratch + 0x74, scratch + 0x3000);
  Put64(scratch + 0x50, 0);
  CHECK(!Call("NtReadFileScatter", {file, 0, 0, 0, scratch + 0x48, scratch + 0x70, 8192, scratch + 0x50}));
  CHECK(Get32(scratch + 0x4C) == 14 && !std::memcmp(At(scratch + 0x2000), "01ABCD6789end!", 14));

  // An allocation does not lengthen the file, and an end no file has fails.
  Put64(scratch + 0x60, 4096);
  CHECK(!Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 8, 19}));
  CHECK(fs::file_size(box / "a") == 14);
  Put64(scratch + 0x60, 4);
  CHECK(!Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 8, 19}));
  CHECK(fs::file_size(box / "a") == 4);
  Put64(scratch + 0x60, 1ull << 40);
  CHECK(Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 8, 20}) == 0xC000007F);

  // A length is not a promise that the buffer has it: only the class is written.
  std::memset(At(scratch + 0x2000), 0x5A, 256);
  CHECK(!Call("NtQueryInformationFile", {file, scratch + 0x48, scratch + 0x2000, 0xFFFFFFFF, 34}));
  CHECK(xe::load_and_swap<uint64_t>(At(scratch + 0x2028)) == 4 && At(scratch + 0x2038)[0] == 0x5A);
  CHECK(!Call("NtQueryInformationFile", {file, scratch + 0x48, scratch + 0x2000, 40, 4}));
  CHECK(Call("NtQueryInformationFile", {file, scratch + 0x48, 0, 40, 4}) == 0xC000000D);

  // Handles and pointers that are none.
  Open("a", &status, 0xF8001234);
  CHECK(status == 0xC0000008);
  CHECK(Call("NtCreateFile", {0, 0xC0000000, Attributes("cache:\\a"), scratch + 0x48, 0, 0x80, 0, 3, 0x20}) == 0xC000000D);
  CHECK(Call("NtQueryFullAttributesFile", {0, scratch + 0x60}) == 0xC000000D);
  CHECK(Call("NtRemoveIoCompletion", {0x1234, 0, 0, 0, 0}) == 0xC0000008);
  CHECK(Call("IoCreateDevice", {0, 0xFFFFFFFF, 0, 7, 0, scratch + 0x40}) == 0xC000000D);

  // Renaming stays in the device, in the entries as on the host.
  CHECK(!Rename(file, "cache:\\b") && fs::exists(box / "b") && !fs::exists(box / "a"));
  CHECK(!Rename(file, "c") && fs::exists(box / "c"));
  CHECK(Rename(file, "cache:\\..\\..\\escaped") != 0 || fs::exists(box / "escaped"));
  CHECK(!fs::exists(box.parent_path() / "escaped") && !fs::exists(box.parent_path().parent_path() / "escaped"));
  CHECK(!Rename(file, "cache:\\c"));
  CHECK(Rename(file, "cache:\\none\\c") == 0xC000003A && Rename(file, "game:\\c") != 0);
  CHECK(fs::exists(box / "c"));
  other = Open("cache:\\kept");
  CHECK(other && !Write(other, "kept", 0));
  CHECK(Rename(file, "cache:\\kept") == 0xC0000035 && Rename(file, "cache:\\kept", true) == 0xC0000022);
  CHECK(Host(box / "kept") == "kept");
  CHECK(!Call("NtClose", {other}) && !Rename(file, "cache:\\kept", true) && fs::file_size(box / "kept") == 4);
  CHECK(Host(box / "kept") == "01AB" && !fs::exists(box / "c"));
  CHECK(!Call("NtClose", {file}));
  file = Open("cache:\\kept");
  CHECK(file && Read(file, 10, 0) == "01AB");

  // A folder with what is in it.
  auto* file_system = emulator->file_system();
  CHECK(file_system->CreatePath("cache:\\dir\\in", xe::vfs::kFileAttributeDirectory));
  CHECK(!Rename(file, "cache:\\dir\\in\\deep"));
  auto* directory = file_system->ResolvePath("cache:\\dir");
  CHECK(directory);
  CHECK(file_system->RenameEntry(directory, nullptr, "cache:\\dir\\in\\dir", false) == 0xC000000D);
  CHECK(!file_system->RenameEntry(directory, nullptr, "cache:\\moved", false));
  CHECK(fs::exists(box / "moved" / "in" / "deep") && !file_system->ResolvePath("cache:\\dir"));
  auto* deep = file_system->ResolvePath("cache:\\moved\\in\\deep");
  CHECK(deep && deep->name() == "deep" && deep->path() == "moved\\in\\deep");
  CHECK(!Call("NtClose", {file}));
  file = Open("cache:\\moved\\in\\deep");
  CHECK(file && Read(file, 10, 0) == "01AB" && !Call("NtClose", {file}));

  // A wait of 20 ms on a port nothing comes to. It took 49 days.
  CHECK(!Call("NtCreateIoCompletion", {scratch + 0x40, 0, 0, 0}));
  const uint32_t port = Get32(scratch + 0x40);
  Put64(scratch + 0x50, uint64_t(-200000ll));
  const uint64_t start = xe::Clock::QueryHostUptimeMillis();
  CHECK(Call("NtRemoveIoCompletion", {port, scratch + 0x60, scratch + 0x64, scratch + 0x48, scratch + 0x50}) == 0x102);
  CHECK(xe::Clock::QueryHostUptimeMillis() - start < 5000);
  // More packets than the port's semaphore once had room for.
  for (uint32_t i = 0; i < 1500; ++i) CHECK(!Call("NtSetIoCompletion", {port, i, 0, 0, 0}));
  for (uint32_t i = 0; i < 1500; ++i) {
    CHECK(!Call("NtRemoveIoCompletion", {port, scratch + 0x60, scratch + 0x64, scratch + 0x48, scratch + 0x50}));
    CHECK(Get32(scratch + 0x60) == i);
  }
  finished = true;
}

int main() {
  xe::InitializeLogging("guest_file_test");
  xe::Profiler::Initialize();
  const fs::path root = fs::absolute("build/tests/guest-file-run");
  fs::remove_all(root);
  fs::create_directories(root / "outer" / "box");
  xe::Emulator instance({}, root, root, root);
  emulator = &instance;
  CHECK(instance.Setup(true, {}, {}, {}) == X_STATUS_SUCCESS);
  auto device = std::make_unique<xe::vfs::HostPathDevice>("\\Device\\TestCache", root / "outer" / "box", false);
  CHECK(device->Initialize());
  instance.file_system()->RegisterDevice(std::move(device));
  instance.file_system()->RegisterSymbolicLink("cache:", "\\Device\\TestCache");
  {
    auto thread = xe::kernel::object_ref<xe::kernel::XHostThread>(new xe::kernel::XHostThread(
        instance.kernel_state(), 128 * 1024, 0, [&]() { Test(root / "outer" / "box"); return 0; },
        instance.kernel_state()->GetSystemProcess()));
    CHECK(thread->Create() == X_STATUS_SUCCESS);
    xe::threading::Wait(thread->thread(), false);
  }
  CHECK(finished);
  instance.Shutdown();
  std::puts("PASS: file positions, offsets, lengths, renames, completion waits and handles that are none");
  return 0;
}
