/* Time on the host, and the guest's own. The host's is nanoseconds that only go
 * up. The guest's is kept as one number: when it started on the host's clock,
 * or how much of it there was when it was paused. So reading it takes no lock,
 * and as each reading is worked out from the start none adds to what the last
 * one rounded off. MSVC C89. */
#ifndef XE_CORE_CLOCK_H
#define XE_CORE_CLOCK_H
#include <stdint.h>
#include <retro_inline.h>
#if defined(__aarch64__) || defined(_M_ARM64)
#include "../src/xenia/base/arm64_sysreg.h"
#elif defined(_MSC_VER)
#include <intrin.h>
#endif

/* The guest's time base, 50 MHz. */
#define XE_GUEST_TICKS_PER_SECOND 50000000u
#define XE_GUEST_TICK_NS          20u

#ifdef __cplusplus
extern "C" {
#endif

/* Since some moment before the core was loaded. */
uint64_t xe_clock_ns(void);
/* 100 ns since 1601, as the user has set it. */
uint64_t xe_clock_system_time(void);

/* The guest starts now, at |system_time|. Not while others read it. */
void xe_guest_clock_start(uint64_t system_time);
/* It stands still until it goes on from there. For one thread at a time. */
void xe_guest_clock_pause(int paused);
/* What there was of it, in nanoseconds. */
uint64_t xe_guest_clock_ns(void);
/* 100 ns since 1601. */
uint64_t xe_guest_system_time(void);

#ifdef __cplusplus
}
#endif

static INLINE uint64_t xe_clock_us(void) { return xe_clock_ns() / 1000u; }
static INLINE uint64_t xe_clock_ms(void) { return xe_clock_ns() / 1000000u; }

static INLINE uint64_t xe_guest_ticks(void)
{
   return xe_guest_clock_ns() / XE_GUEST_TICK_NS;
}
/* Since it started, in 100 ns. */
static INLINE uint64_t xe_guest_interrupt_time(void)
{
   return xe_guest_clock_ns() / 100u;
}
/* Starts again after 49 days, as the console's does. */
static INLINE uint32_t xe_guest_uptime_ms(void)
{
   return (uint32_t)(xe_guest_clock_ns() / 1000000u);
}

/* How long a wait until |due| takes, as the kernel's waits are given it: below
 * 0 it is so many 100 ns from now, else a time since 1601, which |now| is too. */
static INLINE uint64_t xe_guest_wait_ms(int64_t due, uint64_t now)
{
   if (due < 0) return (0 - (uint64_t)due) / 10000u;
   if ((uint64_t)due <= now) return 0;
   return ((uint64_t)due - now + 9999u) / 10000u;
}

/* The one number. */
static INLINE int64_t xe_guest_clock_running(uint64_t now, uint64_t had)
{
   return now > had ? (int64_t)(now - had) : 0;
}
static INLINE int64_t xe_guest_clock_stopped(uint64_t had)
{
   return ~(int64_t)had;
}
static INLINE uint64_t xe_guest_clock_at(int64_t state, uint64_t now)
{
   if (state < 0) return (uint64_t)~state;
   return now > (uint64_t)state ? now - (uint64_t)state : 0;
}

/* The processor's own counter, at a rate of its own: next to nothing to read. */
static INLINE uint64_t xe_clock_cycles(void)
{
#if defined(__aarch64__) || defined(_M_ARM64)
   return xe_arm64_read_cntvct_el0();
#elif defined(_MSC_VER)
   return __rdtsc();
#elif defined(__x86_64__) || defined(__i386__)
   return __builtin_ia32_rdtsc();
#else
   return xe_clock_ns();
#endif
}

#endif
