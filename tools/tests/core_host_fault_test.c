/* Loads and stores taken apart, of both processors on either, and faults of
 * this one: repaired, done in place of the instruction, left to others and led
 * away. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <signal.h>
#endif

#include "libretro/core_host_fault.h"
#include "libretro/core_host_memory.h"
#include "libretro/core_load_store.h"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
  } while (0)

static void test_x64(void) {
  static const struct {
    uint8_t code[12];
    uint8_t length, loads, size, swaps, value, index;
    uint32_t constant;
  } known[] = {
      {{0x89, 0x0C, 0x02}, 3, 0, 4, 0, 0, 1, 0},
      {{0x44, 0x89, 0x24, 0x02}, 4, 0, 4, 0, 0, 12, 0},
      {{0x42, 0x8B, 0x0C, 0x22}, 4, 1, 4, 0, 0, 1, 0},
      {{0x8B, 0x07}, 2, 1, 4, 0, 0, 0, 0},
      {{0x8B, 0x47, 0x10}, 3, 1, 4, 0, 0, 0, 0},
      {{0x8B, 0x87, 1, 2, 3, 4}, 6, 1, 4, 0, 0, 0, 0},
      {{0x8B, 0x3D, 1, 2, 3, 4}, 6, 1, 4, 0, 0, 7, 0}, /* rip */
      {{0x8B, 0x34, 0x25, 1, 2, 3, 4}, 7, 1, 4, 0, 0, 6, 0}, /* no base */
      {{0x8B, 0x74, 0x24, 8}, 4, 1, 4, 0, 0, 6, 0}, /* rsp */
      {{0x8B, 0x44, 0xC5, 8}, 4, 1, 4, 0, 0, 0, 0}, /* rbp + rax * 8 */
      {{0x4C, 0x89, 0x2C, 0x02}, 4, 0, 8, 0, 0, 13, 0},
      {{0x48, 0x8B, 0x1C, 0x02}, 4, 1, 8, 0, 0, 3, 0},
      {{0x44, 0x0F, 0x38, 0xF1, 0xA4, 0x02, 0, 0, 0, 0}, 10, 0, 4, 1, 0, 12, 0},
      {{0x0F, 0x38, 0xF0, 0x1C, 0x02}, 5, 1, 4, 1, 0, 3, 0},
      {{0x48, 0x0F, 0x38, 0xF1, 0x07}, 5, 0, 8, 1, 0, 0, 0},
      {{0xC7, 0x04, 0x02, 2, 0, 0, 0x80}, 7, 0, 4, 0, 2, 0, 0x80000002u},
      {{0xC7, 0x44, 0x02, 9, 2, 0, 0, 0}, 8, 0, 4, 0, 2, 0, 2},
      {{0x41, 0xC7, 0x00, 1, 2, 3, 4}, 7, 0, 4, 0, 2, 0, 0x04030201}
  };
  static const uint8_t others[][8] = {
      {0x89, 0xC8}, /* a register to a register */
      {0x0F, 0x38, 0xF2, 0x07}, {0x90}, {0xF3, 0x0F, 0x10, 0x07},
      {0xC7, 0xF8, 0, 0, 0, 0}, {0x66, 0x89, 0x07}
  };
  xe_load_store out;
  size_t i;
  for (i = 0; i < sizeof(known) / sizeof(*known); ++i) {
    CHECK(xe_decode_x64(known[i].code, &out));
    if (out.length != known[i].length || out.loads != known[i].loads ||
        out.size != known[i].size || out.swaps != known[i].swaps ||
        out.value != known[i].value || out.advance ||
        (out.value == XE_VALUE_REGISTER ? out.index != known[i].index :
            out.constant != known[i].constant)) {
      printf("FAIL x86-64 instruction %u\n", (unsigned)i);
      exit(1);
    }
  }
  for (i = 0; i < sizeof(others) / sizeof(*others); ++i)
    CHECK(!xe_decode_x64(others[i], &out));
  /* mov qword [rax], -2 */
  {
    static const uint8_t code[] = {0x48, 0xC7, 0x00, 0xFE, 0xFF, 0xFF, 0xFF};
    CHECK(xe_decode_x64(code, &out) && out.size == 8 && out.length == 7);
    CHECK(out.constant == (uint64_t)0 - 2);
  }
}

static void test_arm64(void) {
  static const struct {
    uint32_t code;
    uint8_t loads, size, value, index, base;
    int16_t advance;
  } known[] = {
      {0xB9400041, 1, 4, 0, 1, 2, 0}, /* ldr w1, [x2] */
      {0xB90FFC5E, 0, 4, 0, 30, 2, 0}, /* str w30, [x2, #4092] */
      {0xF9400041, 1, 8, 0, 1, 2, 0}, /* ldr x1, [x2] */
      {0xB900005F, 0, 4, 2, 31, 2, 0}, /* str wzr, [x2] */
      {0xB940005F, 1, 4, 2, 31, 2, 0}, /* ldr wzr, [x2] */
      {0xBD000041, 0, 4, 1, 1, 2, 0}, /* str s1, [x2] */
      {0xFD400041, 1, 8, 1, 1, 2, 0}, /* ldr d1, [x2] */
      {0xB8627801, 1, 4, 0, 1, 0, 0}, /* ldr w1, [x0, x2, lsl #2] */
      {0xB8224801, 0, 4, 0, 1, 0, 0}, /* str w1, [x0, w2, uxtw] */
      {0xB81FC041, 0, 4, 0, 1, 2, 0}, /* stur w1, [x2, #-4] */
      {0xB8404441, 1, 4, 0, 1, 2, 4}, /* ldr w1, [x2], #4 */
      {0xB81FCFE1, 0, 4, 0, 1, 31, -4}, /* str w1, [sp, #-4]! */
      {0xB8500C41, 1, 4, 0, 1, 2, -256} /* ldr w1, [x2, #-256]! */
  };
  static const uint32_t others[] = {
      0x39400041, /* ldrb */ 0x79000041, /* strh */ 0xB9800041, /* ldrsw */
      0x29400041, /* ldp */ 0x18000001, /* a literal */ 0xB8404841, /* ldtr */
      0x885F7C41, /* ldxr */ 0xB8210002, /* ldadd */ 0x3DC00041, /* ldr q */
      0xF9800040, /* prfm */ 0x8B020020, /* add */ 0xD503201F /* nop */
  };
  static const struct {
    uint32_t code;
    int writes;
  } ways[] = {
      {0xB9400041, 0}, {0xB9000041, 1}, {0xB9800041, 0}, {0x39C00041, 0},
      {0x29400041, 0}, {0x29000041, 1}, {0xAD000041, 1}, {0xAD400041, 0},
      {0x3DC00041, 0}, {0x3D800041, 1}, {0x18000001, 0}, {0xF9800040, 0},
      {0x885F7C41, 0}, {0x88037C41, 1}, {0x88DFFC41, 0}, {0x889FFC41, 1},
      {0x88A17C42, 1}, /* cas */ {0xB8210002, 1}, /* ldadd */
      {0xB8218002, 1}, /* swp */ {0xB8BFC041, 0}, /* ldapr */
      {0x99400041, 0}, /* ldapur */ {0x99000041, 1}, /* stlur */
      {0x4C002041, 1}, /* st1 */ {0x4C402041, 0}, /* ld1 */
      {0x4CDF2041, 0}, {0xD50B7420, 1}, /* dc zva */ {0x8B020020, -1},
      {0xD65F03C0, -1}, {0xD503201F, -1}
  };
  xe_load_store out;
  size_t i;
  for (i = 0; i < sizeof(known) / sizeof(*known); ++i) {
    CHECK(xe_decode_arm64(known[i].code, &out));
    if (out.loads != known[i].loads || out.size != known[i].size ||
        out.value != known[i].value || out.index != known[i].index ||
        out.base != known[i].base || out.advance != known[i].advance ||
        out.length != 4 || out.swaps || out.constant) {
      printf("FAIL AArch64 instruction %08x\n", known[i].code);
      exit(1);
    }
  }
  for (i = 0; i < sizeof(others) / sizeof(*others); ++i)
    CHECK(!xe_decode_arm64(others[i], &out));
  for (i = 0; i < sizeof(ways) / sizeof(*ways); ++i) {
    if (xe_arm64_writes(ways[i].code) != ways[i].writes) {
      printf("FAIL AArch64 direction of %08x\n", ways[i].code);
      exit(1);
    }
  }
}

static void test_words(void) {
  uint32_t words[2];
  CHECK(xe_value_from_words(0x01020304, 5, 4, 0) == 0x04030201);
  CHECK(xe_value_from_words(0x01020304, 5, 4, 1) == 0x01020304);
  CHECK(xe_value_from_words(0x01020304, 0x05060708, 8, 0) ==
      ((uint64_t)0x08070605 << 32 | 0x04030201));
  CHECK(xe_value_from_words(0x01020304, 0x05060708, 8, 1) ==
      ((uint64_t)0x01020304 << 32 | 0x05060708));
  xe_words_from_value((uint64_t)0x08070605 << 32 | 0x04030201, 8, 0, words);
  CHECK(words[0] == 0x01020304 && words[1] == 0x05060708);
  xe_words_from_value((uint64_t)0x01020304 << 32 | 0x05060708, 8, 1, words);
  CHECK(words[0] == 0x01020304 && words[1] == 0x05060708);
  xe_words_from_value(((uint64_t)0x99 << 32) | 0x04030201, 4, 0, words);
  CHECK(words[0] == 0x01020304);
  xe_words_from_value(((uint64_t)0x99 << 32) | 0x04030201, 4, 1, words);
  CHECK(words[0] == 0x04030201);
}

static char *pages;
static size_t page;
/* The compiler does not see that a load can change these. */
static volatile int seen, last_access, nested;

/* Lets the access through, and reads another closed page on the way. */
static int repair(xe_host_fault *fault, void *data) {
  char *const at = (char *)(uintptr_t)fault->address;
  if (fault->kind != XE_FAULT_ACCESS || at < pages || at >= pages + page * 4)
    return 0;
  ++*(volatile int *)data;
  last_access = fault->access;
  if (nested) {
    nested = 0;
    if (((volatile char *)pages)[page * 3]) return 0;
    last_access = fault->access;
  }
  return xe_host_memory_protect((char *)(uintptr_t)
      (fault->address & ~(uint64_t)(page - 1)), page, XE_HOST_PAGE_WRITE);
}

static void test_repair(void) {
  volatile char *const at = pages;
  CHECK(xe_fault_install(repair, (void *)&seen));
  CHECK(at[5] == 0 && seen == 1 && last_access == XE_FAULT_READS);
  at[page + 5] = 3;
  CHECK(seen == 2 && last_access == XE_FAULT_WRITES && at[page + 5] == 3);
  nested = 1;
  at[page * 2] = 4;
  CHECK(seen == 4 && last_access == XE_FAULT_WRITES && at[page * 2] == 4);
  xe_fault_uninstall(repair, (void *)&seen);
  CHECK(xe_host_memory_protect(pages, page * 4, XE_HOST_PAGE_NONE));
}

/* Puts registers where the instruction would have. */
static uint64_t given[2];
static int emulate(xe_host_fault *fault, void *data) {
  const uint64_t pc = xe_fault_pc(fault);
  xe_load_store access;
  (void)data;
  if (fault->address - (uint64_t)(uintptr_t)pages >= page * 4) return 0;
#if defined(__aarch64__) || defined(_M_ARM64)
  if (!xe_decode_arm64(*(const uint32_t *)(uintptr_t)pc, &access)) return 0;
#else
  if (!xe_decode_x64((const uint8_t *)(uintptr_t)pc, &access)) return 0;
#endif
  if ((fault->access == XE_FAULT_READS) != access.loads) return 0;
  given[0] = fault->address - (uint64_t)(uintptr_t)pages;
  if (access.loads) xe_fault_set_register(fault, access.index, 0x1234);
  else given[1] = xe_fault_register(fault, access.index);
  xe_fault_set_pc(fault, pc + access.length);
  return 1;
}

static void test_emulate(void) {
#if !defined(__APPLE__)
#if defined(__aarch64__) || defined(_M_ARM64)
  /* ldr w9, [x0, #8]; str w1, [x0, #12]; mov w0, w9; ret */
  static const uint32_t code[] = {0xB9400809, 0xB9000C01, 0x2A0903E0,
      0xD65F03C0};
#elif defined(_WIN32)
  /* mov r9d, [rcx + 8]; mov [rcx + 12], edx; mov eax, r9d; ret */
  static const unsigned char code[] = {0x44, 0x8B, 0x49, 8, 0x89, 0x51, 12,
      0x44, 0x89, 0xC8, 0xC3};
#else
  /* mov r9d, [rdi + 8]; mov [rdi + 12], esi; mov eax, r9d; ret */
  static const unsigned char code[] = {0x44, 0x8B, 0x4F, 8, 0x89, 0x77, 12,
      0x44, 0x89, 0xC8, 0xC3};
#endif
  void *const base = xe_host_memory_allocate(NULL, page,
      XE_HOST_PAGE_WRITE_RUN);
  int (*run)(char *at, int value);
  CHECK(base);
  memcpy(base, code, sizeof(code));
#if defined(__aarch64__)
  __builtin___clear_cache((char *)base, (char *)base + sizeof(code));
#endif
  *(void **)&run = base;
  CHECK(xe_fault_install(emulate, NULL));
  CHECK(run(pages, 77) == 0x1234);
  CHECK(given[0] == 12 && (uint32_t)given[1] == 77);
  xe_fault_uninstall(emulate, NULL);
  CHECK(xe_host_memory_release(base, page));
#endif
}

static jmp_buf back;
static volatile int stack_right;
static void away(void) {
  /* On an even stack, as a function has it. */
#if defined(__GNUC__)
  double aligned __attribute__((aligned(16)));
  stack_right = !((uintptr_t)&aligned & 15);
#else
  stack_right = 1;
#endif
#if defined(__GNUC__) && defined(_WIN32)
  __builtin_longjmp((void **)(void *)&back, 1);
#else
  longjmp(back, 1);
#endif
}
static int divert(xe_host_fault *fault, void *data) {
  (void)data;
  xe_fault_divert(fault, away);
  return 1;
}

static void test_divert(void) {
  CHECK(xe_fault_install(divert, NULL));
#if defined(__GNUC__) && defined(_WIN32)
  /* The other one walks the stack, which ends in the fault. */
  if (!__builtin_setjmp((void **)(void *)&back)) {
#else
  if (!setjmp(back)) {
#endif
    pages[page] = 1;
    CHECK(0);
  }
  CHECK(stack_right);
  xe_fault_uninstall(divert, NULL);
}

static int refuse(xe_host_fault *fault, void *data) {
  (void)fault;
  ++*(volatile int *)data;
  return 0;
}

static void test_order(void) {
  static volatile int count;
  int i;
  volatile char *const at = pages;
  seen = 0;
  for (i = 0; i < 7; ++i) CHECK(xe_fault_install(refuse, (void *)&count));
  CHECK(xe_fault_install(repair, (void *)&seen));
  CHECK(!xe_fault_install(repair, (void *)&seen)); /* there are eight */
  at[0] = 1;
  CHECK(count == 7 && seen == 1);
  /* One of them goes, and the last still comes last. */
  xe_fault_uninstall(refuse, (void *)&count);
  at[page] = 1;
  CHECK(count == 13 && seen == 2);
  for (i = 0; i < 6; ++i) xe_fault_uninstall(refuse, (void *)&count);
  xe_fault_uninstall(refuse, (void *)&count); /* none is there any more */
  at[page * 2] = 1;
  CHECK(count == 13 && seen == 3);
  xe_fault_uninstall(repair, (void *)&seen);
  CHECK(xe_host_memory_protect(pages, page * 4, XE_HOST_PAGE_NONE));
}

#ifndef _WIN32
static sigjmp_buf outside;
static volatile int others, sent;
static void frontend(int number, siginfo_t *info, void *context) {
  (void)number;
  (void)context;
  if (info->si_code <= 0) {
    ++sent;
    return;
  }
  ++others;
  siglongjmp(outside, 1);
}

/* What the core does not take goes to whoever was there, and what comes after
 * that is the core's again. */
static void test_others(void) {
  struct sigaction action, before, now;
  volatile char *const at = pages;
  volatile int round;
  memset(&action, 0, sizeof(action));
  action.sa_sigaction = frontend;
  action.sa_flags = SA_SIGINFO | SA_NODEFER;
  sigemptyset(&action.sa_mask);
  CHECK(!sigaction(SIGSEGV, &action, &before));
  CHECK(!sigaction(SIGBUS, &action, NULL));
  seen = 0;
  CHECK(xe_fault_install(repair, (void *)&seen));
  CHECK(xe_host_memory_protect(pages, page * 4, XE_HOST_PAGE_WRITE));
  for (round = 0; round < 3; ++round) {
    char *const outer = (char *)xe_host_memory_reserve(NULL, page);
    CHECK(outer);
    if (!sigsetjmp(outside, 1)) {
      *(volatile char *)outer = 1;
      CHECK(0);
    }
    CHECK(others == round + 1);
    CHECK(xe_host_memory_release(outer, page));
    raise(SIGSEGV);
    CHECK(sent == round + 1);
    CHECK(xe_host_memory_protect(pages, page, XE_HOST_PAGE_NONE));
    at[0] = 1;
    CHECK(seen == round + 1);
  }
  xe_fault_uninstall(repair, (void *)&seen);
  CHECK(!sigaction(SIGSEGV, NULL, &now));
  CHECK(now.sa_sigaction == frontend);
  CHECK(!sigaction(SIGSEGV, &before, NULL));
}
#endif

int main(void) {
  test_x64();
  test_arm64();
  test_words();
  page = xe_host_page_size();
  pages = (char *)xe_host_memory_allocate(NULL, page * 4, XE_HOST_PAGE_NONE);
  CHECK(pages);
  test_repair();
  test_emulate();
  test_divert();
  test_order();
#ifndef _WIN32
  test_others();
#endif
  puts("PASS host faults");
  return 0;
}
