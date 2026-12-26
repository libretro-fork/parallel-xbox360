/* Exercise the real common EDRAM collection policy without a GPU. */
#include "xenia/gpu/render_target_cache.h"
#include "xenia/gpu/register_file.h"
#include "xenia/memory.h"
#include "libretro/core_gpu_retire.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <cstdlib>
#include <new>
static bool count_query_allocations;
static size_t query_allocations;
void* operator new(size_t size) {
  void* allocation = std::malloc(size ? size : 1);
  if (!allocation) throw std::bad_alloc();
  if (count_query_allocations) ++query_allocations;
  return allocation;
}
void operator delete(void* allocation) noexcept { std::free(allocation); }
void operator delete(void* allocation, size_t) noexcept { std::free(allocation); }
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
namespace xe { namespace gpu {
class RenderTargetCollectionTest final : public RenderTargetCache {
  struct Target final : RenderTarget {
    unsigned* destroyed;
    xe_gpu_retire_node retirement = {};
    Target(RenderTargetKey key, unsigned* count) : RenderTarget(key), destroyed(count) {}
    ~Target() { ++*destroyed; }
  };
  unsigned destroyed_ = 0, retired_ = 0, created_ = 0;
  bool encoding_different_ = false;
  xe_gpu_retire_queue retirement_ = {};
  RenderTarget* AnyTarget() const {
    uint32_t cursor = 0;
    return *render_targets_.Next(cursor);
  }
  void OwnTilesInTurn(const RenderTargetKey* keys) {
    SetOwnerOfAll(keys[0]);
    for (uint32_t tile = 1; tile < xenos::kEdramTileCount; ++tile) {
      xe_edram_split(&edram_owners_,tile);
      edram_owners_.runs[tile].owner = {keys[tile&1].key,keys[tile&1].key,0,0};
    }
  }
  static void Release(void* target) { delete static_cast<Target*>(target); }
  void CollectReference(uint32_t base,uint32_t width,uint32_t rows,uint32_t pitch,
                        std::vector<ResolveCopyDumpRectangle>& output) {
    output.clear();
    VisitResolveCopyRectangles(base,width,rows,pitch,
        [](void* context,const ResolveCopyDumpRectangle* rectangle) -> bool {
          static_cast<std::vector<ResolveCopyDumpRectangle>*>(context)->push_back(*rectangle);
          return true;
        },&output);
  }
 public:
  RenderTargetCollectionTest(const RegisterFile& registers, const Memory& memory)
      : RenderTargetCache(registers,memory,2,2) { CHECK(InitializeCommon()); }
  Path GetPath() const override { return Path::kHostRenderTargets; }
  uint32_t GetMaxRenderTargetWidth() const override { return 16384; }
  uint32_t GetMaxRenderTargetHeight() const override { return 16384; }
  bool IsGammaFormatHostStorageSeparate() const override { return false; }
  bool IsHostDepthEncodingDifferent(xenos::DepthRenderTargetFormat) const override { return encoding_different_; }
  RenderTarget* CreateRenderTarget(RenderTargetKey key) override {
    ++created_;
    return new Target(key,&destroyed_);
  }
  void RetireCachedRenderTarget(RenderTarget* target) override {
    Target* item = static_cast<Target*>(target);
    CHECK(xe_gpu_retire_append(&retirement_,&item->retirement,42,Release,item));
    ++retired_;
  }
  void Run() {
    RenderTargetKey keys[6];
    RenderTarget* owner;
    unsigned i;
    CHECK(!PrepareRenderTargetCollection());
    for(i=0;i<5;++i) {
      keys[i].key=i+1;
      render_targets_.Add(keys[i],CreateRenderTarget(keys[i]));
    }
    keys[5].key=6;
    render_targets_.Add(keys[5],nullptr);
    edram_owners_.runs[0].owner={keys[0].key,keys[1].key,keys[2].key,keys[3].key};
    owner=FindRenderTarget(keys[0]);
    last_update_accumulated_render_targets_[0]=FindRenderTarget(keys[4]);
    last_update_used_render_targets_[0]=last_update_accumulated_render_targets_[0];
    are_accumulated_render_targets_valid_=true;
    CHECK(PrepareRenderTargetCollection());
    CHECK(are_accumulated_render_targets_valid_ && last_update_used_render_targets_[0]);
    CHECK(retired_==0 && destroyed_==0 && render_targets_.count()==6);
    CollectPreparedRenderTargets();
    CHECK(retired_==1 && destroyed_==0 && render_targets_.count()==4);
    CHECK(!are_accumulated_render_targets_valid_ && !last_update_used_render_targets_[0]);
    CHECK(!last_update_accumulated_render_targets_[0]);
    CHECK(!xe_gpu_retire_collect(&retirement_,41) && destroyed_==0);
    CHECK(xe_gpu_retire_collect(&retirement_,42)==1 && destroyed_==1);
    /* No orphan: inspection/clear must not discard the current CPU binding,
     * change ownership or retire any of the four forms. */
    last_update_accumulated_render_targets_[0]=owner;
    last_update_used_render_targets_[0]=owner;
    are_accumulated_render_targets_valid_=true;
    for(i=0;i<10000;++i) {
      CHECK(!PrepareRenderTargetCollection());
      ClearCache();
      CHECK(are_accumulated_render_targets_valid_);
      CHECK(last_update_accumulated_render_targets_[0]==owner);
      CHECK(last_update_used_render_targets_[0]==owner);
      CHECK(retired_==1 && destroyed_==1 && render_targets_.count()==4);
    }
    SetOwnerOfAll(RenderTargetKey());
    ClearCache();
    CHECK(retired_==5 && destroyed_==1 && !render_targets_.count());
    CHECK(xe_gpu_retire_collect(&retirement_,42)==4 && destroyed_==5);
  }
  void RunReuse() {
    RenderTargetKey key;
    /* A reuse search must preserve every authoritative ownership encoding,
     * not only the ordinary color/depth owner. */
    RenderTargetKey owners[4];
    for (unsigned i = 0; i < 4; ++i) {
      key.key = 0;
      key.base_tiles = i;
      key.pitch_tiles_at_32bpp = 16;
      SetResourceFrame(i);
      CHECK(GetOrCreateRenderTarget(key));
      owners[i] = key;
    }
    edram_owners_.runs[0].owner = {owners[0].key, owners[1].key, owners[2].key, owners[3].key};
    unsigned all_owned = created_;
    SetResourceFrame(100);
    key.base_tiles = 800;
    CHECK(GetOrCreateRenderTarget(key));
    CHECK(created_ == all_owned + 1);
    SetOwnerOfAll(RenderTargetKey());
    ClearCache();
    xe_gpu_retire_collect(&retirement_,42);
    unsigned initial = created_;
    uint64_t identity = 0;
    for (unsigned frame = 0; frame < 20000; ++frame) {
      SetResourceFrame(frame);
      key.key = 0;
      key.base_tiles = frame % 2048;
      key.pitch_tiles_at_32bpp = 16;
      RenderTarget* target = GetOrCreateRenderTarget(key);
      CHECK(target && target->key() == key && target->identity());
      if (frame == 4) {
        identity = target->identity();
      }
      if (frame == 8) CHECK(target->identity() == identity);
      CHECK(created_ - initial <= 4);
      /* The just-used image owns guest data; each subsequent request must
       * preserve it until this new owner is published. */
      edram_owners_.runs[0].owner.latest = key.key;
    }
    CHECK(render_targets_.count() == 4 && created_ - initial == 4);
    /* An older orphan in a CPU binding snapshot cannot be borrowed. */
    RenderTarget* protected_target = AnyTarget();
    last_update_used_render_targets_[0] = protected_target;
    last_update_accumulated_render_targets_[0] = protected_target;
    SetResourceFrame(30000);
    key.base_tiles = 2000;
    RenderTarget* replacement = GetOrCreateRenderTarget(key);
    CHECK(replacement != protected_target);
    /* Equal dimensions alone do not permit depth/format/MSAA/scale aliasing. */
    unsigned before = created_;
    key.is_depth = 1;
    CHECK(GetOrCreateRenderTarget(key));
    CHECK(created_ == before + 1);
    key.is_depth = 0;
    key.msaa_samples = xenos::MsaaSamples::k4X;
    CHECK(GetOrCreateRenderTarget(key));
    CHECK(created_ == before + 2);
    key.msaa_samples = xenos::MsaaSamples::k1X;
    key.scale_native = 1;
    CHECK(GetOrCreateRenderTarget(key));
    CHECK(created_ == before + 3);
    key.scale_native = 0;
    key.resource_format = 1;
    CHECK(GetOrCreateRenderTarget(key));
    CHECK(created_ == before + 4);
    /* Automatic collection retains recent orphans; explicit clear does not. */
    CHECK(PrepareRenderTargetCollection(8));
    CollectPreparedRenderTargets();
    CHECK(render_targets_.Find(key));
    SetOwnerOfAll(RenderTargetKey());
    ClearCache();
    xe_gpu_retire_collect(&retirement_,42);
    CHECK(!render_targets_.count() && destroyed_ == created_);
  }
  void RunTransferBounds() {
    RenderTargetKey sources[2], dest;
    xe_gpu_worklist transfers = {};
    CHECK(xe_gpu_worklist_init(&transfers, xenos::kEdramTileCount,
                               sizeof(Transfer)));
    void* stable = transfers.data;
    unsigned total = 0, maximum = 0;
    for (unsigned i = 0; i < 2; ++i) {
      sources[i].key = 0;
      sources[i].pitch_tiles_at_32bpp = 64;
      sources[i].base_tiles = i;
      CHECK(GetOrCreateRenderTarget(sources[i]));
    }
    for (unsigned round = 0; round < 512; ++round) {
      dest = sources[0];
      dest.pitch_tiles_at_32bpp = 32;
      dest.base_tiles = (round * 37) & (xenos::kEdramTileCount - 1);
      CHECK(GetOrCreateRenderTarget(dest));
      OwnTilesInTurn(sources);
      uint32_t start = (round * 13) & (xenos::kEdramTileCount - 1);
      uint32_t length = round & 1 ? (round * 17) % xenos::kEdramTileCount + 1
                                 : xenos::kEdramTileCount;
      xe_gpu_worklist_reset(&transfers);
      CHECK(ChangeOwnership(dest, start, length, &transfers, nullptr));
      CHECK(transfers.count <= xenos::kEdramTileCount);
      CHECK(transfers.data == stable);
      bool seen[xenos::kEdramTileCount] = {};
      unsigned covered = 0;
      for (const Transfer& transfer : Transfers(transfers)) {
        CHECK(transfer.start_tiles < transfer.end_tiles);
        CHECK(transfer.end_tiles <= xenos::kEdramTileCount);
        for (unsigned tile = transfer.start_tiles; tile < transfer.end_tiles;
             ++tile) {
          CHECK(!seen[tile]);
          seen[tile] = true;
          CHECK(transfer.source->key() == sources[tile & 1]);
          ++covered;
        }
      }
      CHECK(covered == length);
      if (transfers.count > maximum) maximum = unsigned(transfers.count);
      total += unsigned(transfers.count);
    }
    CHECK(maximum == xenos::kEdramTileCount);
    // Equal source records coalesce even when other ownership fields split
    // the map. Wrapping preserves the two physical extents' original order.
    dest.base_tiles = 0;
    CHECK(GetOrCreateRenderTarget(dest));
    for (unsigned wrapped = 0; wrapped < 2; ++wrapped) {
      OwnTilesInTurn(sources);
      for (unsigned tile = 0; tile < xenos::kEdramTileCount; ++tile)
        edram_owners_.runs[tile].owner.latest = sources[0].key;
      xe_gpu_worklist_reset(&transfers);
      CHECK(ChangeOwnership(dest, wrapped ? 123 : 0,
                            xenos::kEdramTileCount, &transfers));
      auto records = Transfers(transfers);
      uint32_t begin = (dest.base_tiles + (wrapped ? 123 : 0)) &
                       (xenos::kEdramTileCount - 1);
      CHECK(records.size() == (begin ? 2 : 1));
      CHECK(records[0].start_tiles == begin);
      CHECK(records[0].end_tiles == xenos::kEdramTileCount);
      if (begin) {
        CHECK(records[1].start_tiles == 0);
        CHECK(records[1].end_tiles == begin);
      }
    }
    // Refuse undersized/uninitialized output before changing any ownership.
    xe_gpu_worklist_reset(&transfers);
    transfers.capacity = 1;
    static xe_edram_owners before;
    before = edram_owners_;
    CHECK(!ChangeOwnership(dest, 0, 2, &transfers, nullptr));
    CHECK(!std::memcmp(&before, &edram_owners_, sizeof(before)));
    xe_gpu_worklist_close(&transfers);
    SetOwnerOfAll(RenderTargetKey());
    ClearCache();
    xe_gpu_retire_collect(&retirement_,42);
    CHECK(!render_targets_.count() && destroyed_ == created_);
    std::printf("PASS: %u real ownership transfers across 512 fragmented/wrapped extents; disjoint tile bound attained\n", total);
  }
  /* Against the owners of every single tile. */
  void RunOwnershipModel() {
    static xe_edram_owner model[xenos::kEdramTileCount];
    RenderTargetKey keys[8];
    uint32_t random = 1, claims = 0, records = 0;
    xe_gpu_worklist transfers = {};
    auto next = [&](uint32_t limit) {
      random = random * 1664525u + 1013904223u;
      return (random >> 8) % limit;
    };
    CHECK(xe_gpu_worklist_init(&transfers,xenos::kEdramTileCount,sizeof(Transfer)));
    std::memset(model,0,sizeof(model));
    SetOwnerOfAll(RenderTargetKey());
    for (unsigned i = 0; i < 8; ++i) {
      keys[i].key = 0;
      keys[i].pitch_tiles_at_32bpp = 16;
      keys[i].base_tiles = i * 300;
      keys[i].is_depth = i & 1;
      if (i & 1)
        keys[i].resource_format = uint32_t((i & 2)
            ? xenos::DepthRenderTargetFormat::kD24FS8
            : xenos::DepthRenderTargetFormat::kD24S8);
      CHECK(GetOrCreateRenderTarget(keys[i]));
    }
    for (unsigned round = 0; round < 40000; ++round) {
      const RenderTargetKey dest = keys[next(8)];
      const uint32_t relative = next(xenos::kEdramTileCount);
      const uint32_t length = next(16) ? next(200) : next(xenos::kEdramTileCount + 1);
      const bool keep = !next(4);
      static uint32_t wanted[xenos::kEdramTileCount][2];
      static bool got[xenos::kEdramTileCount];
      bool any = false;
      encoding_different_ = (round >> 8) & 1;
      if (!next(500)) {
        SetOwnerOfAll(RenderTargetKey());
        std::memset(model,0,sizeof(model));
      }
      std::memset(wanted,0,sizeof(wanted));
      std::memset(got,0,sizeof(got));
      bool current = true;
      for (uint32_t i = 0; i < length; ++i) {
        const uint32_t tile = (dest.base_tiles + relative + i) & (xenos::kEdramTileCount - 1);
        xe_edram_owner& owner = model[tile];
        const bool host = dest.is_depth && encoding_different_;
        uint32_t& host_owner = dest.is_depth && dest.GetDepthFormat() ==
            xenos::DepthRenderTargetFormat::kD24FS8 ? owner.host_float24 : owner.host_unorm24;
        current &= owner.depth_bits == dest.key;
        if (owner.latest && owner.latest != dest.key) {
          any = true;
          wanted[tile][0] = owner.latest;
          if (host && host_owner != owner.latest) wanted[tile][1] = host_owner;
        }
        const bool writes = dest.is_depth || !keep;
        if (owner.latest != dest.key || (writes && owner.depth_bits != dest.key)) {
          owner.latest = dest.key;
          if (writes) owner.depth_bits = dest.key;
          if (host) host_owner = dest.key;
        }
      }
      CHECK(WouldOwnershipChangeRequireTransfers(dest,relative,length) == any);
      if (dest.is_depth) CHECK(IsHostDepthCurrent(dest,relative,length) == current);
      xe_gpu_worklist_reset(&transfers);
      CHECK(ChangeOwnership(dest,relative,length,&transfers,nullptr,keep));
      for (const Transfer& transfer : Transfers(transfers)) {
        ++records;
        for (uint32_t tile = transfer.start_tiles; tile < transfer.end_tiles; ++tile) {
          CHECK(!got[tile] && transfer.source->key().key == wanted[tile][0]);
          CHECK((transfer.host_depth_source ? transfer.host_depth_source->key().key : 0)
                == wanted[tile][1]);
          got[tile] = true;
        }
      }
      for (uint32_t tile = 0; tile < xenos::kEdramTileCount; ++tile)
        CHECK(got[tile] == (wanted[tile][0] != 0));
      for (uint32_t run = 0, end; run < xenos::kEdramTileCount; run = end) {
        end = edram_owners_.runs[run].end;
        CHECK(end > run && end <= xenos::kEdramTileCount);
        for (uint32_t tile = run; tile < end; ++tile)
          CHECK(!std::memcmp(&edram_owners_.runs[run].owner,&model[tile],sizeof(model[0])));
        CHECK(end == xenos::kEdramTileCount ||
              std::memcmp(&model[run],&model[end],sizeof(model[0])));
      }
      ++claims;
    }
    CHECK(records > claims);
    encoding_different_ = false;
    xe_gpu_worklist_close(&transfers);
    SetOwnerOfAll(RenderTargetKey());
    ClearCache();
    xe_gpu_retire_collect(&retirement_,42);
    CHECK(destroyed_ == created_);
    std::printf("PASS: %u claims and %u transfers as with an owner for each tile\n",claims,records);
  }
  void RunResolveQueries() {
    RenderTargetKey native, scaled;
    native.key = 0;
    native.pitch_tiles_at_32bpp = 32;
    native.scale_native = 1;
    scaled = native;
    scaled.scale_native = 0;
    scaled.base_tiles = 16;
    CHECK(GetOrCreateRenderTarget(native));
    CHECK(GetOrCreateRenderTarget(scaled));
    SetOwnerOfAll(native);
    for (uint32_t tile = 8; tile <= 32; tile += 8) {
      const uint32_t owner = tile == 32 ? native.key : tile == 16 ? scaled.key : 0;
      xe_edram_split(&edram_owners_,tile);
      edram_owners_.runs[tile].owner = {owner,owner,0,0};
    }
    std::vector<ResolveCopyDumpRectangle> rectangles;
    unsigned results = 0;
    xe_gpu_worklist prepared = {};
    CHECK(xe_gpu_worklist_init(&prepared,kResolveWorkCapacity,sizeof(ResolveCopyDumpRectangle)));
    for (unsigned i = 0; i < 10000; ++i) {
      draw_util::ResolveInfo info = {};
      info.rb_copy_control.copy_src_select = (i & 8) ? 4 : 0;
      draw_util::ResolveEdramInfo& edram = info.IsCopyingDepth()
          ? info.depth_edram_info : info.color_edram_info;
      edram.base_tiles = i % xenos::kEdramTileCount;
      edram.pitch_tiles = 32;
      edram.msaa_samples = xenos::MsaaSamples((i >> 4) % 3);
      edram.format_is_64bpp = (i >> 6) & 1;
      info.coordinate_info.width_div_8 = ((i >> 2) % 8 + 1) * 10;
      info.height_div_8 = (i % 4 + 1) * 2;
      uint32_t base, width, rows, pitch;
      info.GetCopyEdramTileSpan(base,width,rows,pitch);
      CollectReference(base,width,rows,pitch,rectangles);
      bool expected_native = !rectangles.empty();
      uint64_t tiles = 0;
      DirectResolveEligibility expected = rectangles.empty()
          ? DirectResolveEligibility::kNoOwnership
          : DirectResolveEligibility::kEligible;
      for (const auto& rectangle : rectangles) {
        RenderTargetKey key = rectangle.render_target->key();
        expected_native &= key.scale_native != 0;
        if (key.is_depth != uint32_t(info.IsCopyingDepth()) ||
            key.msaa_samples != edram.msaa_samples ||
            uint32_t(key.Is64bpp()) != edram.format_is_64bpp)
          expected = DirectResolveEligibility::kSourceLayoutMismatch;
        tiles += rectangle.GetTileCount(width);
      }
      if (expected == DirectResolveEligibility::kEligible &&
          tiles != uint64_t(width)*rows)
        expected = DirectResolveEligibility::kPartialOwnership;
      count_query_allocations = true;
      xe_gpu_resolve_scan scan = {};
      CHECK(PrepareResolveCopyRectangles(info,&prepared,scan));
      bool actual_native = IsResolveSourceNativeOnly(scan);
      DirectResolveEligibility actual = GetDirectResolveEligibility(info,
          draw_util::ResolveCopyShaderIndex::kFast32bpp1x2xMSAA,scan);
      CHECK(GetDirectResolveEligibility(info,
          draw_util::ResolveCopyShaderIndex::kFull32bpp,scan) ==
          DirectResolveEligibility::kConvertingCopyShader);
      count_query_allocations = false;
      CHECK(actual_native == expected_native && actual == expected);
      CHECK(query_allocations == 0);
      CHECK(prepared.count == rectangles.size());
      CHECK(scan.tiles == tiles);
      results |= 1u << unsigned(actual);
    }
    xe_gpu_worklist_close(&prepared);
    CHECK(results & (1u << unsigned(DirectResolveEligibility::kEligible)));
    CHECK(results & (1u << unsigned(DirectResolveEligibility::kNoOwnership)));
    CHECK(results & (1u << unsigned(DirectResolveEligibility::kSourceLayoutMismatch)));
    CHECK(results & (1u << unsigned(DirectResolveEligibility::kPartialOwnership)));
    SetOwnerOfAll(RenderTargetKey());
    ClearCache();
    xe_gpu_retire_collect(&retirement_,42);
    CHECK(destroyed_ == created_);
  }
  void RunFixedResolveStorage() {
    xe_gpu_worklist fixed = {}, tiny = {};
    CHECK(xe_gpu_worklist_init(&fixed,kResolveWorkCapacity,
                              sizeof(ResolveCopyDumpRectangle)));
    CHECK(xe_gpu_worklist_init(&tiny,1,sizeof(ResolveCopyDumpRectangle)));
    void* storage = fixed.data;
    RenderTargetKey keys[2];
    for (unsigned i=0;i<2;++i) {
      keys[i].key = 0;
      keys[i].pitch_tiles_at_32bpp = 32;
      keys[i].base_tiles = i;
      keys[i].scale_native = i;
      CHECK(GetOrCreateRenderTarget(keys[i]));
    }
    OwnTilesInTurn(keys);
    std::vector<ResolveCopyDumpRectangle> reference;
    reference.reserve(kResolveWorkCapacity);
    for (unsigned pass=0;pass<10000;++pass) {
      uint32_t base = pass % xenos::kEdramTileCount;
      uint32_t width = (pass/11)%32+1;
      uint32_t rows = (pass/17)%32+1;
      if (pass < 2) { base = pass ? xenos::kEdramTileCount-1 : 0; width=32; rows=64; }
      CollectReference(base,width,rows,32,reference);
      count_query_allocations = true;
      xe_gpu_resolve_scan scan = {}; scan.row_length = width;
      bool ok = GetResolveCopyRectanglesToDump(base,width,rows,32,&fixed,&scan);
      count_query_allocations = false;
      CHECK(ok && !query_allocations && fixed.data == storage);
      CHECK(fixed.count == reference.size() && fixed.count <= kResolveWorkCapacity);
      CHECK(scan.found && scan.tiles == uint64_t(width)*rows);
      if (pass < 2) CHECK(scan.invalid & XE_GPU_RESOLVE_REQUIRE_NATIVE);
      if (pass < 2) CHECK(fixed.count == xenos::kEdramTileCount);
      const auto* records = static_cast<const ResolveCopyDumpRectangle*>(fixed.data);
      for (size_t i=0;i<fixed.count;++i) {
        CHECK(records[i].render_target == reference[i].render_target);
        CHECK(records[i].row_first == reference[i].row_first);
        CHECK(records[i].rows == reference[i].rows);
        CHECK(records[i].row_first_start == reference[i].row_first_start);
        CHECK(records[i].row_last_end == reference[i].row_last_end);
      }
    }
    CHECK(!GetResolveCopyRectanglesToDump(0,32,64,32,&tiny));
    CHECK(tiny.failed && tiny.count == 1);
    CHECK(GetResolveCopyRectanglesToDump(0,0,0,32,&tiny));
    CHECK(!tiny.failed && !tiny.count);
    xe_gpu_worklist_close(&tiny);
    xe_gpu_worklist_close(&fixed);
    SetOwnerOfAll(RenderTargetKey());
    ClearCache();
    xe_gpu_retire_collect(&retirement_,42);
    CHECK(destroyed_ == created_);
  }
};
} }
int main() {
  xe::Memory memory;
  xe::gpu::RegisterFile registers;
  xe::gpu::RenderTargetCollectionTest test(registers,memory);
  test.Run();
  test.RunReuse();
  test.RunResolveQueries();
  test.RunFixedResolveStorage();
  test.RunTransferBounds();
  test.RunOwnershipModel();
  std::puts("PASS: ownership/fence lifetime; 20000 moving EDRAM bases reuse four images without another; incompatible shapes remain distinct");
  std::puts("PASS: 10000 resolve cases match collected-rectangle semantics with zero query allocations");
  std::puts("PASS: 10000 fixed-storage resolves match vector output; maximum EDRAM fragmentation/wrap, stable storage and overflow rejection");
  return 0;
}
