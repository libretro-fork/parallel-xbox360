/* A kernel with no GPU, frontend or title, and its exports called as a title
 * calls them: on a guest thread, with arguments in guest memory. */
#ifndef XENIA_TOOLS_TESTS_GUEST_EXPORT_HARNESS_H_
#define XENIA_TOOLS_TESTS_GUEST_EXPORT_HARNESS_H_

#include "xenia/emulator.h"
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
#include <functional>
#include <string>
namespace fs = std::filesystem;

// As the core takes them.
inline xe::HostPath HostPathOf(const fs::path& path) {
  const auto text = path.generic_u8string();
  return xe::HostPath(std::string(text.begin(), text.end()));
}
using xe::X_STATUS;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %u: %s\n", unsigned(__LINE__), #x); std::abort(); } } while (0)

inline xe::Emulator* emulator;
inline uint32_t scratch;  // guest memory for arguments
inline xe::Emulator::AudioSystemFactory guest_audio;  // none unless a test has one
inline void (*prepare_files)(const fs::path& box);    // what is more than an "x"
inline void (*after_test)(const fs::path& root);      // off the guest thread, last

inline uint64_t Call64(const char* name, std::initializer_list<uint64_t> args) {
  auto* context = xe::kernel::XThread::GetCurrentThread()->thread_state()->context();
  const xe::cpu::Export* target = emulator->export_resolver()->FindExport(name);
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
inline uint32_t Call(const char* name, std::initializer_list<uint64_t> args) {
  return uint32_t(Call64(name, args));
}

inline uint8_t* At(uint32_t address) { return emulator->memory()->TranslateVirtual(address); }
inline void Put32(uint32_t address, uint32_t value) { xe::store_and_swap<uint32_t>(At(address), value); }
inline uint32_t Get32(uint32_t address) { return xe::load_and_swap<uint32_t>(At(address)); }
inline void Put64(uint32_t address, uint64_t value) { xe::store_and_swap<uint64_t>(At(address), value); }

// Runs @test on a guest thread, with the folder @box as the device @link. The
// device lists what is in it when it is made, so @files are there by then.
inline int RunGuestTest(const char* name, const char* link, const fs::path& box,
                        const std::function<void(const fs::path&)>& test, const char* pass,
                        std::initializer_list<const char*> files = {}) {
  xe::InitializeLogging(name);
  xe::Profiler::Initialize();
  const fs::path root = fs::absolute("build/tests") / (std::string(name) + "-run");
  fs::remove_all(root);
  fs::create_directories(root / box);
  const xe::HostPath folder = HostPathOf(root);
  xe::Emulator instance({}, folder, folder, folder);
  emulator = &instance;
  CHECK(instance.Setup(true, guest_audio, {}, {}) == X_STATUS_SUCCESS);
  if (guest_audio) CHECK(instance.SetupSubsystems() == X_STATUS_SUCCESS);
  for (const char* file : files) std::ofstream(root / box / file) << "x";
  if (prepare_files) prepare_files(root / box);
  auto device = std::make_unique<xe::vfs::HostPathDevice>("\\Device\\TestBox", HostPathOf(root / box), false);
  CHECK(device->Initialize());
  instance.file_system()->RegisterDevice(std::move(device));
  instance.file_system()->RegisterSymbolicLink(link, "\\Device\\TestBox");
  bool finished = false;  // an exception ends the guest thread and no more
  {
    auto thread = xe::kernel::object_ref<xe::kernel::XHostThread>(new xe::kernel::XHostThread(
        instance.kernel_state(), 128 * 1024, 0,
        [&]() {
          scratch = emulator->memory()->SystemHeapAlloc(0x10000);
          CHECK(scratch);
          test(root / box);
          finished = true;
          return 0;
        },
        instance.kernel_state()->GetSystemProcess()));
    CHECK(thread->Create() == X_STATUS_SUCCESS);
    xe::threading::Wait(thread->thread(), false);
  }
  CHECK(finished);
  if (after_test) after_test(root);
  instance.Shutdown();
  std::puts(pass);
  return 0;
}

#endif
