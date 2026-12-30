#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* clock_gettime */
#endif
#include "core_clock.h"

#include <retro_atomic.h>

#include "core_file_time.h"

#ifdef _WIN32
#include <windows.h>

uint64_t xe_clock_ns(void)
{
   static retro_atomic_64_t kept;
   LARGE_INTEGER count;
   uint64_t ticks, rate = (uint64_t)retro_atomic_load_acquire_64(&kept);
   if (!rate)
   {
      LARGE_INTEGER frequency;
      QueryPerformanceFrequency(&frequency);
      rate = (uint64_t)frequency.QuadPart;
      retro_atomic_store_release_64(&kept, (int64_t)rate);
   }
   QueryPerformanceCounter(&count);
   ticks = (uint64_t)count.QuadPart;
   if (rate == 10000000u) return ticks * 100u;
   return ticks / rate * 1000000000u + ticks % rate * 1000000000u / rate;
}

uint64_t xe_clock_system_time(void)
{
   FILETIME time;
   GetSystemTimeAsFileTime(&time);
   return (uint64_t)time.dwHighDateTime << 32 | time.dwLowDateTime;
}
#else
#include <time.h>

uint64_t xe_clock_ns(void)
{
#ifdef __APPLE__
   return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
   struct timespec time;
   clock_gettime(CLOCK_MONOTONIC, &time);
   return (uint64_t)time.tv_sec * 1000000000u + (uint64_t)time.tv_nsec;
#endif
}

uint64_t xe_clock_system_time(void)
{
   struct timespec time;
   clock_gettime(CLOCK_REALTIME, &time);
   return (uint64_t)XE_FILE_TIME_1970 +
         (uint64_t)((int64_t)time.tv_sec * XE_FILE_TIME_SECOND) +
         (uint64_t)time.tv_nsec / 100u;
}
#endif

static retro_atomic_64_t guest_state;
static retro_atomic_64_t guest_system_start;

void xe_guest_clock_start(uint64_t system_time)
{
   retro_atomic_store_release_64(&guest_system_start, (int64_t)system_time);
   retro_atomic_store_release_64(&guest_state,
         xe_guest_clock_running(xe_clock_ns(), 0));
}

uint64_t xe_guest_clock_ns(void)
{
   /* The state first: one from after the time was read would start later. */
   const int64_t state = retro_atomic_load_acquire_64(&guest_state);
   return xe_guest_clock_at(state, xe_clock_ns());
}

void xe_guest_clock_pause(int paused)
{
   const int64_t  state = retro_atomic_load_acquire_64(&guest_state);
   const uint64_t now   = xe_clock_ns();
   const uint64_t had   = xe_guest_clock_at(state, now);
   if ((state < 0) == (paused != 0)) return;
   retro_atomic_store_release_64(&guest_state, paused ?
         xe_guest_clock_stopped(had) : xe_guest_clock_running(now, had));
}

uint64_t xe_guest_system_time(void)
{
   return (uint64_t)retro_atomic_load_acquire_64(&guest_system_start) +
         xe_guest_interrupt_time();
}
