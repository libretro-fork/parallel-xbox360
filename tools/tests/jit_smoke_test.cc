// The JIT itself, with the core's own objects (tools/tests/jit_smoke.mk): guest
// functions are compiled and run, each from its own address so that the
// emitter's per-function state (labels, tail code) is taken up again a few
// hundred times, and each called again once compiled. Before that, the
// emulator's fatal errors: with a handler they must not end the process.
#include <cstdint>
#include <cstdio>
#include <memory>

#include <atomic>
#include <cstring>
#include <thread>

#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/base/platform.h"
#if XE_ARCH_AMD64
#include "xenia/cpu/backend/x64/x64_backend.h"
#elif XE_ARCH_ARM64
#include "xenia/cpu/backend/a64/a64_backend.h"
#endif
#include "xenia/cpu/function.h"
#include "xenia/cpu/module.h"
#include "xenia/cpu/ppc/ppc_context.h"
#include "xenia/cpu/processor.h"
#include "xenia/cpu/raw_module.h"
#include "xenia/cpu/thread_state.h"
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

}  // namespace

int main() {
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
         "fatal errors reported without ending the process\n",
         kFunctions * 2, kRacedFunctions * 2);
  fflush(stdout);
  thread_state.reset();
  processor.reset();
  memory.reset();
  return 0;
}
