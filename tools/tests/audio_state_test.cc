#include "xenia/emulator.h"
#include "xenia/apu/nop/nop_audio_system.h"
#include "xenia/apu/xma_context_new.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/profiling.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
DECLARE_bool(use_dedicated_xma_thread);
using xe::X_STATUS;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %u\n", unsigned(__LINE__)); std::abort(); } } while (0)

namespace xe { namespace apu {
struct XmaContextWritebackTest {
  static bool run() {
    XmaContextNew decoder;
    uint8_t storage[sizeof(XMA_CONTEXT_DATA)] = {};
    unsigned cursor;
    XMA_CONTEXT_DATA initial(storage), decoded(storage), guest(storage);
    initial.output_buffer_read_offset=0;
    initial.output_buffer_write_offset=1;
    initial.input_buffer_0_valid=1;
    initial.output_buffer_valid=1;
    decoded=initial;
    decoded.output_buffer_write_offset=7;
    decoded.input_buffer_0_valid=0;
    for (cursor=0;cursor<32;++cursor) {
      XMA_CONTEXT_DATA actual(storage);
      guest=initial;
      guest.output_buffer_read_offset=cursor;
      guest.input_buffer_1_packet_count=123;
      guest.Store(storage);
      decoder.StoreContextMerged(decoded,initial,storage);
      actual=XMA_CONTEXT_DATA(storage);
      if (actual.output_buffer_read_offset!=cursor ||
          actual.input_buffer_1_packet_count!=123 ||
          actual.output_buffer_write_offset!=7 || actual.input_buffer_0_valid)
        return false;
    }
    return true;
  }
};
}}

int main() {
  if (!xe::apu::XmaContextWritebackTest::run()) {
    std::puts("FAIL: XMA writeback lost guest PCM read cursor"); return 1;
  }
  std::puts("PASS: XMA writeback preserves all 32 guest read cursors and fresh input metadata");
  xe::InitializeLogging("audio_state_test");
  xe::Profiler::Initialize();
  for (unsigned mode = 0; mode < 2; ++mode) {
    cvars::use_dedicated_xma_thread = mode != 0;
    xe::Emulator emulator({}, xe::HostPath("build/tests/state-runtime"), xe::HostPath("build/tests/state-runtime"), xe::HostPath("build/tests/state-runtime"));
    CHECK(emulator.Setup(true, {}, {}, {}) == X_STATUS_SUCCESS);
    {
      xe::apu::nop::NopAudioSystem audio(emulator.processor());
      CHECK(audio.Setup(emulator.kernel_state()) == X_STATUS_SUCCESS);
      for (unsigned generation = 0; generation < 200; ++generation) {
        CHECK(audio.PauseForState(2000000));
        CHECK(audio.is_paused());
        audio.Resume();
      }
      CHECK(audio.PauseForState(2000000));
      audio.Shutdown();
    }
    emulator.Shutdown();
  }
  std::puts("PASS: audio/XMA idle workers pause/resume and close while paused");
  return 0;
}
