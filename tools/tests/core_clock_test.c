/* libretro/core_clock.h: the host's clock, and the guest's, which no amount of
 * reading may slow down. */
#include <stdio.h>
#include <stdlib.h>

#include "libretro/core_clock.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); \
  exit(1); } } while (0)

static void hold(uint64_t ns)
{
   const uint64_t start = xe_clock_ns();
   while (xe_clock_ns() - start < ns) {}
}

int main(void)
{
   uint64_t before, last, start, host, guest, had, cycles;
   int64_t  state;
   unsigned i;

   /* The one number, on times of its own. */
   state = xe_guest_clock_running(1000, 0);
   CHECK(xe_guest_clock_at(state, 1000) == 0);
   CHECK(xe_guest_clock_at(state, 1019) == 19);
   CHECK(xe_guest_clock_at(state, 900) == 0); /* read before it started */
   state = xe_guest_clock_stopped(xe_guest_clock_at(state, 1500));
   CHECK(state < 0 && xe_guest_clock_at(state, 9000) == 500);
   state = xe_guest_clock_running(9000, xe_guest_clock_at(state, 9000));
   CHECK(state >= 0 && xe_guest_clock_at(state, 9001) == 501);
   state = xe_guest_clock_stopped(0); /* paused as it started */
   CHECK(state < 0 && xe_guest_clock_at(state, 7) == 0);
   state = xe_guest_clock_running(UINT64_C(1) << 62, 5);
   CHECK(xe_guest_clock_at(state, (UINT64_C(1) << 62) + 1) == 6);

   CHECK(xe_guest_wait_ms(0, 5) == 0);
   CHECK(xe_guest_wait_ms(-20000, 5) == 2);
   CHECK(xe_guest_wait_ms(-1, 0) == 0);
   CHECK(xe_guest_wait_ms(INT64_MIN, 0) == UINT64_C(922337203685477));
   CHECK(xe_guest_wait_ms(1000000, 1000000) == 0); /* by then it was */
   CHECK(xe_guest_wait_ms(5, 1000000) == 0);
   CHECK(xe_guest_wait_ms(1000001, 1000000) == 1);
   CHECK(xe_guest_wait_ms(1050000, 1000000) == 5);

   last = xe_clock_ns();
   for (i = 0; i < 100000; ++i)
   {
      const uint64_t now = xe_clock_ns();
      CHECK(now >= last);
      last = now;
   }
   cycles = xe_clock_cycles();
   hold(1000000);
   CHECK(xe_clock_cycles() != cycles);
   /* This was written in 2026, and is for some time. */
   CHECK(xe_clock_system_time() > UINT64_C(134000000000000000));
   CHECK(xe_clock_system_time() < UINT64_C(200000000000000000));

   xe_guest_clock_start(UINT64_C(132000000000000000));
   CHECK(xe_guest_clock_ns() < 1000000000u);
   /* Read all the time for 50 ms: as much for the guest as for the host. */
   host  = xe_clock_ns();
   guest = xe_guest_ticks();
   last  = guest;
   while (xe_clock_ns() - host < 50000000u)
   {
      const uint64_t now = xe_guest_ticks();
      CHECK(now >= last);
      last = now;
   }
   start = xe_clock_ns();
   last  = xe_guest_ticks();
   before = xe_clock_ns();
   CHECK((last - guest + 1) * XE_GUEST_TICK_NS + 1000000u >= start - host);
   CHECK((last - guest) * XE_GUEST_TICK_NS <= before - host + XE_GUEST_TICK_NS);
   CHECK(xe_guest_system_time() >= UINT64_C(132000000000500000));
   CHECK(xe_guest_uptime_ms() >= 50);

   xe_guest_clock_pause(1);
   had = xe_guest_clock_ns();
   xe_guest_clock_pause(1);
   hold(5000000);
   CHECK(xe_guest_clock_ns() == had);
   xe_guest_clock_pause(0);
   xe_guest_clock_pause(0);
   before = xe_guest_clock_ns();
   CHECK(before >= had);
   hold(1000000);
   CHECK(xe_guest_clock_ns() - before >= 1000000u);

   /* Another title starts at none. */
   xe_guest_clock_start(0);
   CHECK(xe_guest_clock_ns() < had);
   CHECK(xe_guest_system_time() < UINT64_C(100000000));
   puts("PASS host and guest clocks");
   return 0;
}
