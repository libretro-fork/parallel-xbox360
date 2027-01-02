/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_EDRAM_PIPELINES_H_
#define XENIA_GPU_EDRAM_PIPELINES_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "libretro/core_edram_shapes.h"
#include "libretro/core_pipeline_publication.h"
#include "xenia/base/key_table.h"
#include "xenia/gpu/edram_dump_shader.h"
#include "xenia/gpu/edram_transfer_shader.h"
#include "xenia/gpu/pipeline_creation_queue.h"
#include "xenia/gpu/xenos.h"

namespace xe {
namespace gpu {

// The pipelines that move render targets to each other's and that copy them out
// in resolves. Worker threads make them, and no thread but theirs does. Most
// are there when they are used: those that render targets of a title can need
// are made when it has render targets like these, and those that most titles
// need from the start. The GPU thread waits for one that is not.
//
// Each is for a key, and up to kHandles pipelines. All but the creator is for
// the GPU thread only.
template <typename Handle, size_t kHandles, typename Context>
class EdramPipelines {
 public:
  // The key of a transfer as it is, or that of a dump with this, a transfer
  // mode that there is not.
  static constexpr uint32_t kDumpKeyBits = UINT32_C(0xF0000000);
  static_assert(uint32_t(EdramTransferMode::kCount) < 15);

  struct Host {
    void* opaque;
    // On a worker: false if it cannot be made, with no pipelines left behind.
    bool (*create)(void* opaque, uint32_t key, uint64_t pass, Handle* handles,
                   Context& context);
    Context* (*new_context)(void* opaque);
    // What of the GPU thread's the creator needs for a transfer. May be null.
    uint64_t (*pass)(void* opaque, uint32_t key);
    // Whether a transfer from color to color is done without these.
    bool (*other)(void* opaque, EdramTransferShaderKey key);
    // Stencil is written one bit at a time.
    bool stencil_bits;
    // By the guest's format, whether the host's depth is another one.
    bool host_depth_different[2];
    bool scaled;
  };

  ~EdramPipelines() {
    Shutdown([](Handle) {});
  }

  void Initialize(const char* thread_name, const Host& host,
                  size_t thread_count) {
    host_ = host;
    shapes_ = {};
    queue_.Initialize(
        thread_name, this,
        [](void* opaque, const Request& request, Context* context) {
          auto& self = *static_cast<EdramPipelines*>(opaque);
          Entry& entry = *request.entry;
          return self.host_.create(self.host_.opaque,
                                   self.entries_.KeyOf(request.entry),
                                   entry.pass, entry.handles, *context);
        },
        [](void*, const Request& request, bool created) {
          if (created) {
            xe_pipeline_publish(&request.entry->state, 1);
          } else {
            xe_pipeline_publish_failure(&request.entry->state);
          }
        },
        [](void* opaque) {
          auto& self = *static_cast<EdramPipelines*>(opaque);
          return self.host_.new_context(self.host_.opaque);
        },
        [](void*, const Request& request) {
          return xe_pipeline_claim(&request.entry->state) != 0;
        },
        64, 1024);
    queue_.SetThreadCount(thread_count);
    // What nearly every title has: 32-bit color, both kinds of depth.
    constexpr uint32_t kCommon[] = {XE_EDRAM_SHAPE(0, 0, 0, 0),
                                    XE_EDRAM_SHAPE(0, 0, 1, 0),
                                    XE_EDRAM_SHAPE(0, 1, 1, 0)};
    for (uint32_t samples = 0; samples < 3; ++samples) {
      for (uint32_t shape : kCommon) {
        PrepareDumps(shape | samples);
        for (uint32_t from_samples = 0; from_samples < 3; ++from_samples) {
          for (uint32_t from : kCommon) {
            PrepareTransfers(shape | samples, from | from_samples, false);
          }
        }
      }
    }
    // A new one is often resolved at once, and there are not many of these.
    for (uint32_t samples = 0; samples < 3; ++samples) {
      for (uint32_t format = 1; format < 16; ++format) {
        // The others are kept as one of these.
        if (format < 8 || format >= 14) {
          PrepareDumps(XE_EDRAM_SHAPE(samples, format, 0, 0));
        }
      }
    }
  }

  // Joins the workers. destroy gets each pipeline there is.
  template <typename Destroy>
  void Shutdown(Destroy destroy) {
    queue_.Shutdown();
    uint32_t cursor = 0;
    while (Entry* const entry = entries_.Next(cursor)) {
      if (!xe_pipeline_handle_load(&entry->state)) continue;
      for (Handle handle : entry->handles) {
        if (handle) destroy(handle);
      }
    }
    entries_.Clear();
  }

  // The title has a render target like this.
  void AddShape(uint32_t shape) {
    if (xe_edram_shapes_add(
            &shapes_, shape,
            [](void* opaque, uint32_t to, uint32_t from) {
              static_cast<EdramPipelines*>(opaque)->PrepareTransfers(to, from,
                                                                     true);
            },
            this)) {
      PrepareDumps(shape);
    }
  }

  const Handle* Get(EdramTransferShaderKey key) { return Get(key.key); }
  Handle Get(EdramDumpShaderKey key) {
    const Handle* const handles = Get(key.key | kDumpKeyBits);
    return handles ? handles[0] : Handle{};
  }

  uint32_t count() const { return entries_.count(); }

 private:
  struct Entry {
    xe_pipeline_publication state;
    uint64_t pass;
    // The creator's until the state has a handle.
    Handle handles[kHandles];
  };
  struct Request {
    Entry* entry;
  };

  Entry* Add(uint32_t key, bool push) {
    if (!entries_.Reserve()) return nullptr;
    Entry* const entry = entries_.Emplace(key);
    xe_pipeline_publication_init(&entry->state);
    entry->pass =
        host_.pass && key < kDumpKeyBits ? host_.pass(host_.opaque, key) : 0;
    std::fill(std::begin(entry->handles), std::end(entry->handles), Handle{});
    xe_pipeline_queue(&entry->state, XE_PIPELINE_WARMUP);
    if (push) Push(entry, XE_PIPELINE_WARMUP);
    return entry;
  }
  bool Push(Entry* entry, int who) {
    if (queue_.TryPush(Request{entry}, who)) return true;
    // Asked for again when it is used.
    xe_pipeline_promote_failed(&entry->state);
    return false;
  }
  const Handle* Get(uint32_t key) {
    Entry* entry = entries_.Find(key);
    if (!entry) {
      entry = Add(key, false);
      if (!entry) return nullptr;
    }
    // Only one is waited for at a time, so there is room.
    if (xe_pipeline_promote(&entry->state, XE_PIPELINE_AWAITED) &&
        !Push(entry, XE_PIPELINE_AWAITED)) {
      return nullptr;
    }
    if (xe_pipeline_is_pending(&entry->state)) {
      queue_.AwaitPending(&xe_pipeline_is_pending, &entry->state);
    }
    return xe_pipeline_handle_load(&entry->state) ? entry->handles : nullptr;
  }
  void Prepare(uint32_t key) {
    if (!entries_.Find(key)) Add(key, true);
  }

  // all: also what only some titles do between the two.
  void PrepareTransfers(uint32_t to, uint32_t from, bool all) {
    const bool to_depth = XE_EDRAM_SHAPE_DEPTH(to) != 0;
    const bool from_depth = XE_EDRAM_SHAPE_DEPTH(from) != 0;
    EdramTransferShaderKey key;
    key.dest_msaa_samples = xenos::MsaaSamples(XE_EDRAM_SHAPE_SAMPLES(to));
    key.dest_resource_format = XE_EDRAM_SHAPE_FORMAT(to);
    key.dest_scale_native = XE_EDRAM_SHAPE_NATIVE(to);
    key.source_msaa_samples = xenos::MsaaSamples(XE_EDRAM_SHAPE_SAMPLES(from));
    key.source_resource_format = XE_EDRAM_SHAPE_FORMAT(from);
    key.source_scale_native = XE_EDRAM_SHAPE_NATIVE(from);
    if (to_depth) {
      key.mode = from_depth ? EdramTransferMode::kDepthToDepth
                            : EdramTransferMode::kColorToDepth;
      Prepare(key.key);
      if (!all) return;
      if (host_.host_depth_different[XE_EDRAM_SHAPE_FORMAT(to) & 1]) {
        // What is under it was its own before.
        key.mode = from_depth
                       ? EdramTransferMode::kDepthAndHostDepthCopyToDepth
                       : EdramTransferMode::kColorAndHostDepthCopyToDepth;
        Prepare(key.key);
      }
      if (host_.stencil_bits) {
        key.mode = from_depth ? EdramTransferMode::kDepthToStencilBit
                              : EdramTransferMode::kColorToStencilBit;
        Prepare(key.key);
      }
      return;
    }
    if (from_depth) {
      key.mode = EdramTransferMode::kDepthToColor;
      Prepare(key.key);
      return;
    }
    key.mode = EdramTransferMode::kColorToColor;
    if (!host_.other || !host_.other(host_.opaque, key)) Prepare(key.key);
    // See RenderTargetCache::IsTransferValueConverted7e3And8888.
    if (all && ((to ^ from) & XE_EDRAM_SHAPE(3, 0, 1, 1)) == 0 &&
        xenos::GetStorageColorFormat(
            xenos::ColorRenderTargetFormat(XE_EDRAM_SHAPE_FORMAT(from))) ==
            xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT &&
        xenos::ColorRenderTargetFormat(XE_EDRAM_SHAPE_FORMAT(to)) ==
            xenos::ColorRenderTargetFormat::k_8_8_8_8) {
      key.value_convert = 1;
      Prepare(key.key);
    }
  }

  void PrepareDumps(uint32_t shape) {
    EdramDumpShaderKey key;
    key.msaa_samples = xenos::MsaaSamples(XE_EDRAM_SHAPE_SAMPLES(shape));
    key.resource_format = XE_EDRAM_SHAPE_FORMAT(shape);
    key.is_depth = XE_EDRAM_SHAPE_DEPTH(shape);
    key.source_scale_native = XE_EDRAM_SHAPE_NATIVE(shape);
    // To a texture that is scaled, and to one that is not.
    const bool to_scaled = host_.scaled;
    const bool to_native = !host_.scaled || XE_EDRAM_SHAPE_NATIVE(shape);
    for (uint32_t native = 0; native < 2; ++native) {
      if (!(native ? to_native : to_scaled)) continue;
      key.native_layout = native;
      key.direct_resolve = 1;
      Prepare(key.key | kDumpKeyBits);
      // Through the EDRAM buffer, where nothing is scaled without scaling.
      key.native_layout = native && host_.scaled;
      key.direct_resolve = 0;
      Prepare(key.key | kDumpKeyBits);
    }
  }

  Host host_ = {};
  xe_edram_shapes shapes_ = {};
  // Entries stay where they are, for the workers.
  xe::KeyTable<uint32_t, Entry> entries_;
  PipelineCreationQueue<Request, bool, Context> queue_;
};

}  // namespace gpu
}  // namespace xe
#endif  // XENIA_GPU_EDRAM_PIPELINES_H_
