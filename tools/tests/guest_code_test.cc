/* Code that is written while it runs, under one name of its memory or another,
 * and what a user mode page table shows of physical memory. */
#include "guest_export_harness.h"
#include "xenia/cpu/processor.h"
#include <vector>

static uint32_t Random(uint32_t limit) {
  static uint32_t state = 1;
  state = state * 1664525u + 1013904223u;
  return (state >> 8) % limit;
}

static uint32_t Physical(uint32_t size) {
  const uint32_t at = Call("MmAllocatePhysicalMemoryEx", {0, size, 4, 0, 0xFFFFFFFF, 0x10000});
  CHECK(at);
  return at;
}

// li r3, value; blr
static void PutFunction(uint32_t at, uint32_t value) {
  Put32(at, 0x38600000 | value);
  Put32(at + 4, 0x4E800020);
}

static void Written() {
  auto* processor = emulator->processor();
  processor->EnableDynamicCode();
  auto* thread = xe::kernel::XThread::GetCurrentThread()->thread_state();
  constexpr uint32_t kFunctions = 600, kStride = 16;
  const uint32_t code = Physical(kFunctions * kStride);
  // The same memory, and nothing is compiled under this name.
  const uint32_t alias = 0xA0000000 | emulator->memory()->GetPhysicalAddress(code);
  CHECK((code >> 29) != (alias >> 29));
  CHECK(!std::memcmp(At(code), At(alias), 16));
  uint32_t values[kFunctions];
  auto check = [&](uint32_t i) {
    uint64_t none[1] = {0};
    CHECK(processor->Execute(thread, code + i * kStride, none, 1) == values[i]);
  };
  for (uint32_t i = 0; i < kFunctions; ++i) PutFunction(code + i * kStride, values[i] = i);
  processor->InvalidateCodeRange(code, kFunctions * kStride);
  for (uint32_t i = 0; i < kFunctions; ++i) check(i);
  for (uint32_t round = 1; round < 40; ++round) {
    const uint32_t name = round & 1 ? alias : code;
    uint32_t first = Random(kFunctions), count = 1 + Random(round % 5 ? 8 : 400);
    if (count > kFunctions - first) count = kFunctions - first;
    for (uint32_t i = first; i < first + count; ++i)
      PutFunction(code + i * kStride, values[i] = 1000 * (round % 30) + i);
    processor->InvalidateCodeRange(name + first * kStride, count * kStride);
    // One instruction inside a function, by its own.
    const uint32_t patched = Random(kFunctions);
    values[patched] = round;
    Put32(code + patched * kStride, 0x60000000);
    Put32(code + patched * kStride + 4, 0x38600000 | round);
    Put32(code + patched * kStride + 8, 0x4E800020);
    processor->InvalidateCodeRange(name + patched * kStride, 4);
    processor->InvalidateCodeRange(name + patched * kStride + 4, 4);
    processor->InvalidateCodeRange(name + patched * kStride + 8, 4);
    for (uint32_t i = 0; i < kFunctions; ++i) check(i);
  }
}

static std::vector<uint32_t> reported;  // by physical 4 KB page

static std::pair<uint32_t, uint32_t> Report(void*, uint32_t start, uint32_t length, bool) {
  for (uint32_t page = start >> 12; page <= (start + length - 1) >> 12; ++page) ++reported[page];
  return {0, UINT32_MAX};
}

static void Shown() {
  auto* memory = emulator->memory();
  reported.resize(0x20000);
  void* callback = memory->RegisterPhysicalMemoryInvalidationCallback(Report, nullptr);
  constexpr uint32_t kPages = 64;
  const uint32_t data = Physical(kPages * 0x1000), tables = Physical(0x4000);
  const uint32_t frame = memory->GetPhysicalAddress(data), small = memory->GetPhysicalAddress(tables), medium = small + 0x2000;
  CHECK(!(frame & 0xFFFF) && !(small & 0x1FFF));
  auto entry = [&](uint32_t table, uint32_t index, uint32_t value) {
    xe::store_and_swap<uint32_t>(memory->TranslatePhysical(table) + index * 4, value);
  };
  auto word = [&](uint32_t page) -> uint8_t* { return memory->TranslatePhysical(frame) + page * 0x1000; };
  const uint32_t descriptor = scratch;
  std::memset(At(descriptor), 0, 0x850);
  std::memset(memory->TranslatePhysical(small), 0, 0x4000);
  At(descriptor)[0x841] = 2;  // the second segment is of 64 KB pages
  xe::store_and_swap<uint16_t>(At(descriptor), uint16_t(small >> 13));
  xe::store_and_swap<uint16_t>(At(descriptor + 0x800 + 2 * 2), uint16_t(medium >> 13));
  memory->SetUserPageTable(descriptor);
  memory->FlushUserPageTable();  // with no views yet
  CHECK(memory->EnableUserModeViews());
  uint8_t* user = memory->user_virtual_membase();
  CHECK(user);
  auto put = [&](uint32_t address, uint32_t value) {
    *reinterpret_cast<volatile uint32_t*>(user + address) = value;
  };
  auto get = [&](uint32_t address) { return *reinterpret_cast<volatile uint32_t*>(user + address); };
  for (uint32_t i = 0; i < kPages / 16; ++i) entry(medium, i, (frame + i * 0x10000) | 2);
  uint32_t shows[kPages];
  uint32_t value = 1;
  for (uint32_t round = 0; round < 20; ++round) {
    // 4 KB entries in no order, some twice and some that only read.
    for (uint32_t i = 0; i < kPages; ++i) {
      shows[i] = round % 4 == 3 ? i : Random(kPages);
      entry(small, 16 + i, (frame + shows[i] * 0x1000) | (round % 4 == 2 && i % 5 == 0 ? 1 : 2));
    }
    memory->FlushUserPageTable();
    memory->EnablePhysicalMemoryAccessCallbacks(frame, kPages * 0x1000, true, false);
    std::fill(reported.begin(), reported.end(), 0);
    std::vector<bool> written(kPages);
    for (uint32_t n = 0; n < 300; ++n) {
      const uint32_t i = Random(kPages), at = Random(1024) * 4;
      const bool whole = Random(2) != 0;
      const uint32_t page = whole ? i : shows[i];
      const uint32_t address = (whole ? 0x10000000 : 0x10000) + i * 0x1000 + at;
      if (whole || (round % 4 != 2 || i % 5)) {
        if (Random(2)) {
          put(address, ++value);
          written[page] = true;
        } else {
          std::memcpy(word(page) + at, &++value, 4);
        }
        uint32_t there;
        std::memcpy(&there, word(page) + at, 4);
        CHECK(there == value);
      }
      uint32_t there;
      std::memcpy(&there, word(page) + at, 4);
      CHECK(get(address) == there);
      // The first write is reported, by whichever name, and no other.
      CHECK(reported[(frame >> 12) + page] == (written[page] ? 1u : 0u));
    }
  }
  memory->SetUserPageTable(0);
  memory->UnregisterPhysicalMemoryInvalidationCallback(callback);
}

static void Test(const fs::path&) {
  Written();
  Shown();
}

int main() {
  return RunGuestTest("guest_code_test", "box:", "box", Test, "PASS: written code and user mode pages", {"data"});
}
