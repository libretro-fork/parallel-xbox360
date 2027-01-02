// The pipelines of render target transfers and dumps: made by workers only,
// there when a title uses them, waited for when not.
#include <rthreads/rthreads.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "xenia/gpu/edram_pipelines.h"

#define CHECK(x)                                          \
  do {                                                    \
    if (!(x)) {                                           \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); \
      std::_Exit(1);                                      \
    }                                                     \
  } while (0)

using namespace xe::gpu;

namespace {
struct Context {
  unsigned made = 0;
};
using Pipelines = EdramPipelines<uint64_t, 8, Context>;

struct Host {
  uintptr_t gpu_thread;
  retro_atomic_int_t created, destroyed, hold, begun;
  uint32_t made[4096];
  unsigned passes;
  uint32_t fail;
} host;

bool Create(void* opaque, uint32_t key, uint64_t pass, uint64_t* handles,
            Context& context) {
  Host& h = *static_cast<Host*>(opaque);
  CHECK(sthread_get_current_thread_id() != h.gpu_thread);
  CHECK(pass == (key < Pipelines::kDumpKeyBits ? uint64_t(key) * 3 + 1 : 0));
  CHECK(!handles[0] && !handles[7]);
  retro_atomic_store_release_int(&h.begun, 1);
  while (retro_atomic_load_acquire_int(&h.hold) && !context.made) {
  }
  ++context.made;
  if (key == h.fail) return false;
  const int n = retro_atomic_fetch_add_int(&h.created, 1);
  CHECK(n < 4096);
  h.made[n] = key;
  handles[0] = (uint64_t(1) << 40) | key;
  handles[7] = (uint64_t(2) << 40) | key;
  return true;
}

Pipelines::Host MakeHost(bool scaled, bool stencil_bits, bool depth_different) {
  Pipelines::Host h = {};
  h.opaque = &host;
  h.create = &Create;
  h.new_context = [](void*) { return new Context(); };
  h.pass = [](void* opaque, uint32_t key) {
    CHECK(sthread_get_current_thread_id() == host.gpu_thread);
    ++static_cast<Host*>(opaque)->passes;
    return uint64_t(key) * 3 + 1;
  };
  // As on Vulkan: all with one sample on both sides.
  h.other = [](void*, EdramTransferShaderKey key) {
    return key.dest_msaa_samples == xenos::MsaaSamples::k1X &&
           key.source_msaa_samples == xenos::MsaaSamples::k1X;
  };
  h.stencil_bits = stencil_bits;
  h.host_depth_different[1] = depth_different;
  h.scaled = scaled;
  return h;
}

void Reset() {
  retro_atomic_int_init(&host.created, 0);
  retro_atomic_int_init(&host.destroyed, 0);
  retro_atomic_int_init(&host.hold, 0);
  retro_atomic_int_init(&host.begun, 0);
  host.gpu_thread = sthread_get_current_thread_id();
  host.passes = 0;
  host.fail = 0xFFFFFFFFu;
}

void Close(Pipelines& pipelines) {
  pipelines.Shutdown(
      [](uint64_t) { retro_atomic_fetch_add_int(&host.destroyed, 1); });
  CHECK(retro_atomic_load_acquire_int(&host.destroyed) ==
        2 * retro_atomic_load_acquire_int(&host.created));
  CHECK(!pipelines.count());
}

EdramTransferShaderKey Transfer(EdramTransferMode mode, uint32_t to,
                                uint32_t from) {
  EdramTransferShaderKey key;
  key.mode = mode;
  key.dest_msaa_samples = xenos::MsaaSamples(XE_EDRAM_SHAPE_SAMPLES(to));
  key.dest_resource_format = XE_EDRAM_SHAPE_FORMAT(to);
  key.dest_scale_native = XE_EDRAM_SHAPE_NATIVE(to);
  key.source_msaa_samples = xenos::MsaaSamples(XE_EDRAM_SHAPE_SAMPLES(from));
  key.source_resource_format = XE_EDRAM_SHAPE_FORMAT(from);
  key.source_scale_native = XE_EDRAM_SHAPE_NATIVE(from);
  return key;
}

void Use(Pipelines& pipelines, EdramTransferShaderKey key) {
  const uint64_t* const p = pipelines.Get(key);
  CHECK(p && p[0] == ((uint64_t(1) << 40) | key.key) &&
        p[7] == ((uint64_t(2) << 40) | key.key));
  CHECK(pipelines.Get(key) == p);
}

// What Dead or Alive 4 used, with no more asked for when it does.
void TestTitle() {
  const uint32_t c1 = XE_EDRAM_SHAPE(0, 0, 0, 0), d1 = XE_EDRAM_SHAPE(0, 0, 1, 0),
                 c2 = XE_EDRAM_SHAPE(1, 0, 0, 0), d2 = XE_EDRAM_SHAPE(1, 0, 1, 0),
                 f1 = XE_EDRAM_SHAPE(0, 14, 0, 0);
  Pipelines pipelines;
  pipelines.Initialize("Edram test", MakeHost(false, false, true), 1);
  const uint32_t common = pipelines.count();
  // Resolves of a format that no render target had so far.
  for (uint32_t key : {0x338u, 0x31Eu, 0x1Eu}) {
    EdramDumpShaderKey dump;
    dump.key = key;
    CHECK(pipelines.Get(dump));
  }
  CHECK(pipelines.count() == common);
  CHECK(common > 100 && common < 192);
  pipelines.AddShape(c1);
  pipelines.AddShape(d1);
  pipelines.AddShape(c2);
  pipelines.AddShape(d2);
  // All of these were there from the start.
  CHECK(pipelines.count() == common);
  pipelines.AddShape(f1);
  const uint32_t all = pipelines.count();
  CHECK(all > common);
  Use(pipelines, Transfer(EdramTransferMode::kDepthToDepth, d2, d1));
  Use(pipelines, Transfer(EdramTransferMode::kDepthToColor, c2, d1));
  Use(pipelines, Transfer(EdramTransferMode::kColorToDepth, d1, c1));
  Use(pipelines, Transfer(EdramTransferMode::kDepthToColor, c1, d2));
  Use(pipelines, Transfer(EdramTransferMode::kColorToDepth, d2, c1));
  Use(pipelines, Transfer(EdramTransferMode::kDepthToColor, c1, d1));
  Use(pipelines, Transfer(EdramTransferMode::kColorToDepth, d1, c2));
  Use(pipelines, Transfer(EdramTransferMode::kDepthToDepth, d1, d2));
  Use(pipelines, Transfer(EdramTransferMode::kColorToDepth, d2, f1));
  for (uint32_t key : {0x300u, 0x1u, 0x338u, 0x341u}) {
    EdramDumpShaderKey dump;
    dump.key = key;
    CHECK(pipelines.Get(dump) ==
          ((uint64_t(1) << 40) | key | Pipelines::kDumpKeyBits));
  }
  CHECK(pipelines.count() == all);
  // And one that nobody can know of: depth of a third render target.
  EdramTransferShaderKey key =
      Transfer(EdramTransferMode::kColorAndHostDepthToDepth, d1, c1);
  key.host_depth_source_msaa_samples = xenos::MsaaSamples::k4X;
  Use(pipelines, key);
  CHECK(pipelines.count() == all + 1);
  Close(pipelines);
}

// Each pair, whichever shape is there first, and nothing twice.
void TestPairs(bool scaled, bool stencil_bits) {
  const uint32_t shapes[] = {
      XE_EDRAM_SHAPE(0, 1, 1, 0), XE_EDRAM_SHAPE(2, 3, 0, 0),
      XE_EDRAM_SHAPE(2, 0, 0, 0), XE_EDRAM_SHAPE(2, 1, 1, 0),
      XE_EDRAM_SHAPE(1, 5, 0, scaled), XE_EDRAM_SHAPE(0, 0, 1, scaled)};
  Pipelines pipelines;
  pipelines.Initialize("Edram test", MakeHost(scaled, stencil_bits, true), 1);
  for (uint32_t shape : shapes) pipelines.AddShape(shape);
  const uint32_t all = pipelines.count();
  for (uint32_t shape : shapes) pipelines.AddShape(shape);
  for (uint32_t to : shapes) {
    for (uint32_t from : shapes) {
      const bool color = !XE_EDRAM_SHAPE_DEPTH(from);
      if (!XE_EDRAM_SHAPE_DEPTH(to)) {
        Use(pipelines, Transfer(color ? EdramTransferMode::kColorToColor
                                      : EdramTransferMode::kDepthToColor,
                                to, from));
        continue;
      }
      Use(pipelines, Transfer(color ? EdramTransferMode::kColorToDepth
                                    : EdramTransferMode::kDepthToDepth,
                              to, from));
      if (stencil_bits) {
        Use(pipelines, Transfer(color ? EdramTransferMode::kColorToStencilBit
                                      : EdramTransferMode::kDepthToStencilBit,
                                to, from));
      }
      if (XE_EDRAM_SHAPE_FORMAT(to) == 1) {
        Use(pipelines,
            Transfer(color ? EdramTransferMode::kColorAndHostDepthCopyToDepth
                           : EdramTransferMode::kDepthAndHostDepthCopyToDepth,
                     to, from));
      }
    }
  }
  // 7e3 that is blended over as 8_8_8_8.
  EdramTransferShaderKey converted =
      Transfer(EdramTransferMode::kColorToColor, shapes[2], shapes[1]);
  converted.value_convert = 1;
  Use(pipelines, converted);
  for (uint32_t shape : shapes) {
    const uint32_t native = XE_EDRAM_SHAPE_NATIVE(shape);
    for (uint32_t layout = 0; layout < 2; ++layout) {
      // A scaled one is not copied to where nothing is, nor the other way.
      if (layout ? scaled && !native : !scaled) continue;
      EdramDumpShaderKey dump;
      dump.key = shape | (layout << 8) | (1u << 9);
      CHECK(pipelines.Get(dump));
      dump.key = shape | ((layout && scaled) << 8);
      CHECK(pipelines.Get(dump));
    }
  }
  CHECK(pipelines.count() == all);
  const int created = retro_atomic_load_acquire_int(&host.created);
  for (int i = 0; i < created; ++i) {
    for (int j = 0; j < i; ++j) CHECK(host.made[i] != host.made[j]);
  }
  Close(pipelines);
}

// One that is used while the worker has a long one goes past it.
void TestAwaited() {
  Pipelines pipelines;
  retro_atomic_store_release_int(&host.hold, 1);
  pipelines.Initialize("Edram test", MakeHost(false, false, false), 1);
  while (!retro_atomic_load_acquire_int(&host.begun)) {
  }
  retro_atomic_store_release_int(&host.begun, 0);
  std::thread release([] {
    // The one that is waited for has begun on the other worker.
    while (!retro_atomic_load_acquire_int(&host.begun)) {
    }
    retro_atomic_store_release_int(&host.hold, 0);
  });
  const EdramTransferShaderKey key =
      Transfer(EdramTransferMode::kDepthToDepth, XE_EDRAM_SHAPE(2, 1, 1, 0),
               XE_EDRAM_SHAPE(2, 1, 1, 0));
  Use(pipelines, key);
  release.join();
  Close(pipelines);
}

void TestFailure() {
  Pipelines pipelines;
  const EdramTransferShaderKey key =
      Transfer(EdramTransferMode::kDepthToColor, XE_EDRAM_SHAPE(1, 0, 0, 0),
               XE_EDRAM_SHAPE(2, 1, 1, 0));
  host.fail = key.key;
  pipelines.Initialize("Edram test", MakeHost(false, false, false), 1);
  CHECK(!pipelines.Get(key));
  CHECK(!pipelines.Get(key));
  Close(pipelines);
  // Once more after it was closed.
  Reset();
  pipelines.Initialize("Edram test", MakeHost(false, false, false), 1);
  Use(pipelines, key);
  Close(pipelines);
}

// Closed with most of it not begun.
void TestShutdown() {
  for (int i = 0; i < 200; ++i) {
    Reset();
    Pipelines pipelines;
    pipelines.Initialize("Edram test", MakeHost(i & 1, i & 2, i & 4), 1);
    pipelines.AddShape(uint32_t(i));
    Close(pipelines);
  }
}
}  // namespace

int main() {
  Reset();
  TestTitle();
  for (int i = 0; i < 4; ++i) {
    Reset();
    TestPairs(i & 1, i & 2);
  }
  Reset();
  TestAwaited();
  Reset();
  TestFailure();
  TestShutdown();
  std::puts("PASS: EDRAM pipelines by pair of shapes, on workers only, waited "
            "for past a long one, failures and shutdown");
}
