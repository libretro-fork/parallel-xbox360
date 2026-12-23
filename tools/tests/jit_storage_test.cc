// The storage the JIT's emitter leans on while it compiles a function:
// xe::InlineFunction, and the assembler's label tables on pooled nodes
// (xenia/base/xbyak.h on x64, xenia/base/xbyak_aarch64.h on ARM64).
#include <cstdio>
#include <cstdlib>
#include <new>

#include "xenia/base/inline_function.h"

static unsigned long allocations;
void* operator new(std::size_t size) {
  ++allocations;
  void* block = std::malloc(size ? size : 1);
  if (!block) std::abort();
  return block;
}
void operator delete(void* block) noexcept { std::free(block); }
void operator delete(void* block, std::size_t) noexcept { std::free(block); }

#if defined(__x86_64__) || defined(_M_X64)
#define XE_TEST_XBYAK 1
#include "xenia/base/xbyak.h"
#elif defined(__aarch64__)
#define XE_TEST_XBYAK_AARCH64 1
// The assembler's own source, as the core builds it.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wdeprecated"
#endif
#include "xenia/cpu/backend/a64/xbyak/xbyak_aarch64_impl.cc"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#endif

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      std::printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

namespace {

int live_counters;
struct Counter {
  int* runs;
  explicit Counter(int* runs) : runs(runs) { ++live_counters; }
  Counter(Counter&& other) noexcept : runs(other.runs) { ++live_counters; }
  ~Counter() { --live_counters; }
  int operator()(int add) {
    *runs += add;
    return *runs;
  }
};

void TestInlineFunction() {
  using Function = xe::InlineFunction<int(int), 64>;
  const unsigned long before = allocations;
  {
    // More captured than a std::function keeps in place.
    long a = 1, b = 2, c = 3, d = 4;
    Function sum = [a, b, c, d](int x) { return int(a + b + c + d) + x; };
    CHECK(sum && sum(5) == 15);

    Function empty;
    CHECK(!empty);

    // Moved, the closure goes with it and the source holds nothing.
    Function moved = std::move(sum);
    CHECK(moved && !sum && moved(0) == 10);
    empty = std::move(moved);
    CHECK(empty && !moved && empty(1) == 11);

    // A closure with a destructor is ended once, wherever it ends up.
    int runs = 0;
    {
      Function counted = Counter(&runs);
      CHECK(live_counters == 1 && counted(2) == 2);
      Function other = std::move(counted);
      CHECK(live_counters == 1 && other(3) == 5);
      // Assigning over one that holds something ends what it held.
      other = [](int x) { return x * 2; };
      CHECK(live_counters == 0 && other(4) == 8);
    }
    CHECK(live_counters == 0 && runs == 5);

    // Plain closures can be copied with their holder.
    using Plain = xe::InlinePlainFunction<int(int), 32>;
    Plain none;
    CHECK(!none);
    Plain scaled = [a, b, c](int x) { return int(a + b + c) * x; };
    Plain copy = scaled;
    none = copy;
    CHECK(scaled(2) == 12 && copy(3) == 18 && none && none(1) == 6);
  }
  CHECK(allocations == before);
}

#ifdef XE_TEST_XBYAK
// A function's worth of labels: forward jumps to labels defined later, which
// leave an entry to patch, backward jumps to ones already there, and a
// generator in the growing mode the emitter uses, which notes each address
// to fix up.
void EmitRound(Xbyak::CodeGenerator& gen, Xbyak::Label* ahead, int labels) {
  using namespace Xbyak;
  Label top;
  gen.L(top);
  for (int i = 0; i < labels; ++i) {
    gen.test(gen.eax, gen.eax);
    gen.jz(ahead[i], CodeGenerator::T_NEAR);
    gen.add(gen.eax, i);
    gen.jmp(top, CodeGenerator::T_NEAR);
  }
  for (int i = 0; i < labels; ++i) {
    gen.L(ahead[i]);
    gen.nop();
  }
  gen.ret();
  gen.ready();
}

void TestPooledLabelTables() {
  Xbyak::CodeGenerator gen(1 << 16, Xbyak::AutoGrow);
  // The labels are taken again after every reset, as the emitter takes its
  // own.
  static Xbyak::Label ahead[400];
  // The largest function first: it fills the pool.
  EmitRound(gen, ahead, 400);
  CHECK(gen.getSize() > 400 * 10);
  gen.reset();
  // From here the tables take their nodes from the pool.
  for (int round = 0; round < 50; ++round) {
    const unsigned long before = allocations;
    EmitRound(gen, ahead, 1 + (round * 37) % 400);
    gen.reset();
    if (allocations != before) {
      std::printf("FAIL: round %d made %lu allocations\n", round,
                  allocations - before);
      ++failures;
      break;
    }
  }
}
#endif

#ifdef XE_TEST_XBYAK_AARCH64
// As above for the ARM64 assembler: branches to labels bound later, which
// wait in its table of pending jumps, and labels bound and then branched to.
void EmitRound(Xbyak_aarch64::CodeGenerator& gen, Xbyak_aarch64::Label* ahead,
               int labels) {
  using namespace Xbyak_aarch64;
  Label top;
  gen.L(top);
  for (int i = 0; i < labels; ++i) {
    gen.cbz(gen.w0, ahead[i]);
    gen.add(gen.w0, gen.w0, 1);
    gen.b(top);
  }
  for (int i = 0; i < labels; ++i) {
    gen.L(ahead[i]);
    gen.nop();
  }
  gen.ret();
  gen.ready();
}

void TestPooledLabelTables() {
  Xbyak_aarch64::CodeGenerator gen(1 << 16, Xbyak_aarch64::AutoGrow);
  static Xbyak_aarch64::Label ahead[400];
  EmitRound(gen, ahead, 400);
  CHECK(gen.getSize() > 400 * 4);
  gen.reset();
  for (int round = 0; round < 50; ++round) {
    const unsigned long before = allocations;
    EmitRound(gen, ahead, 1 + (round * 37) % 400);
    gen.reset();
    if (allocations != before) {
      std::printf("FAIL: round %d made %lu allocations\n", round,
                  allocations - before);
      ++failures;
      break;
    }
  }
}
#endif

}  // namespace

int main() {
  TestInlineFunction();
#if defined(XE_TEST_XBYAK) || defined(XE_TEST_XBYAK_AARCH64)
  TestPooledLabelTables();
  if (failures) return 1;
  std::printf("PASS: inline closures, and assembler label tables that "
              "allocate nothing after the first function\n");
#else
  if (failures) return 1;
  std::printf("PASS: inline closures (no assembler for this host)\n");
#endif
  return 0;
}
