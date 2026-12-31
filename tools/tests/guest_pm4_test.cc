/* The GPU's command stream as a title writes it, through the packet
 * interpreter of a processor that draws nothing: packets that are cut short,
 * registers and memory there are none of, buffers that call themselves, and
 * shaders that point outside themselves. Also what is drawn of the draws that
 * go by a visibility query, and what a title reads of its occlusion queries,
 * with a host GPU that answers when it is told to. */
#include "guest_export_harness.h"
#include "xenia/gpu/command_processor.h"
#include "xenia/gpu/draw_util.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/gpu/gpu_flags.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/shader_interpreter.h"
#include "xenia/gpu/spirv_shader.h"
#include <vector>
// The interpreter is made anew for each backend, and here for this one.
namespace xe {
namespace gpu {
namespace test {

struct Load { xenos::ShaderType type; uint32_t count, first, last; };
static std::vector<Load> loads;
static unsigned swaps;

static bool past_registers;
struct Written { int kind; uint32_t first, count; };
static std::vector<Written> written;

// The host GPU's side of the queries. The samples each draw passes with, what
// became of the draws, and the segments it has not answered.
enum Drawn { kAll, kPredicated, kSurvey };
struct Segment { uint64_t report; xe_viz_handle viz; uint64_t samples; bool armed; };
static std::vector<Drawn> drawn;
static std::vector<Segment> segments;
static uint64_t samples, open_samples;
static bool predicates = true, answers, measures = true;

class TestProcessor final : public CommandProcessor {
 protected:
#define OVERRIDING_BASE_CMDPROCESSOR
#include "xenia/gpu/pm4_command_processor_declare.h"
#undef OVERRIDING_BASE_CMDPROCESSOR
 public:
  using CommandProcessor::CommandProcessor;
  void RestoreEdramSnapshot(const void*) override {}
 private:
  bool SetupContext() override { return CommandProcessor::SetupContext(); }
  void ShutdownContext() override { CommandProcessor::ShutdownContext(); }
  void IssueSwap(uint32_t, uint32_t, uint32_t) override { ++swaps; }
  Shader* LoadShader(xenos::ShaderType type, const uint32_t* words, uint32_t count) override {
    loads.push_back({type, count, count ? xe::byte_swap(words[0]) : 0,
                     count ? xe::byte_swap(words[count - 1]) : 0});
    return nullptr;
  }
  bool IsQueryPoolReady() const override { return true; }
  QueryOpenResult OpenQuery(bool) override {
    open_samples = 0;
    return QueryOpenResult::kOpened;
  }
  bool CloseQuery(uint64_t report, const xe_viz_handle& viz, uint64_t& submission) override {
    submission = 1;
    segments.push_back({report, viz, open_samples, viz.generation && xe_viz_arm(&viz_, viz, predicates)});
    return true;
  }
  void PumpQueryResolves() override {
    if (!answers) return;
    for (const Segment& segment : segments)
      OnQueryResolved(segment.report, segment.viz, xe_zpd_passed(segment.samples), 1);
    segments.clear();
  }
  void PollCompletedSubmission() override {
    PumpQueryResolves();
    PumpPendingRetire();
  }
  void PrepareForWait() override {
    CommandProcessor::PrepareForWait();
    PollCompletedSubmission();
  }
  bool IssueDraw(xenos::PrimitiveType, uint32_t, IndexBufferInfo*, bool) override {
    const bool survey = draw_util::IsVIZSurveyDraw(*register_file_);
    if (!measures) {
      OnVIZSurveyDraw(false);
      return true;
    }
    // The backends leave these out.
    if (!survey && register_file_->Get<reg::PA_SC_VIZ_QUERY>().kill_pix_post_hi_z) return true;
    UpdateQuerySegment(1, false, survey);
    OnVIZSurveyDraw(true);
    open_samples += samples;
    drawn.push_back(survey ? kSurvey : IsVIZPredicated() ? kPredicated : kAll);
    return true;
  }
  // Those of many registers look at none of their numbers.
  static void Watch(uint32_t index, uint32_t count) {
    if (index > RegisterFile::kRegisterCount || count > RegisterFile::kRegisterCount - index)
      past_registers = true;
  }
  void WriteRegister(uint32_t index, uint32_t value) override {
    Watch(index, 1);
    CommandProcessor::WriteRegister(index, value);
  }
  void WriteRegistersFromMem(uint32_t index, const void* words, uint32_t count) {
    Watch(index, count);
    CommandProcessor::WriteRegistersFromMem(index, words, count);
  }
  void OnRegistersWritten(int kind, uint32_t first, uint32_t count) override {
    written.push_back({kind, first, count});
  }
  void WriteRegisterRangeFromRing(xe::RingBuffer* from, uint32_t index, uint32_t count) override {
    Watch(index, count);
    CommandProcessor::WriteRegisterRangeFromRing(from, index, count);
  }
};
using namespace xe::gpu::xenos;
#define COMMAND_PROCESSOR TestProcessor
#include "xenia/gpu/pm4_command_processor_implement.h"
#undef COMMAND_PROCESSOR

class TestGraphics final : public GraphicsSystem {
 public:
  std::string name() const override { return "test"; }
  // CP_RB_WPTR, as the title's store to the GPU's registers does it.
  void Kick(uint32_t words) { WriteRegister(0x01C5 * 4, words); }
 private:
  std::unique_ptr<CommandProcessor> CreateCommandProcessor() override {
    return std::make_unique<TestProcessor>(this, kernel_state_);
  }
};

}  // namespace test
}  // namespace gpu
}  // namespace xe
using namespace xe::gpu;
using namespace xe::gpu::test;

static TestGraphics* gpu;
static const uint32_t kRingWords = 256;
static uint32_t ring, memory, position;  // physical

static uint8_t* Physical(uint32_t address) { return emulator->memory()->TranslatePhysical(address); }
static uint32_t Read(uint32_t address) { return xe::load_and_swap<uint32_t>(Physical(address)); }
static void Write(uint32_t address, uint32_t value) { xe::store_and_swap<uint32_t>(Physical(address), value); }

static uint32_t Packet3(uint32_t opcode, uint32_t count) { return 3u << 30 | (count - 1) << 16 | opcode << 8; }

static bool Reaches(uint32_t to) {
  for (unsigned i = 0; i < 5000; ++i) {
    if (Read(memory) == to) return true;
    xe::threading::SleepMs(1);
  }
  return false;
}
// Writes the packets to the ring and waits for the GPU to be past them.
static bool Run(std::initializer_list<uint32_t> words) {
  for (uint32_t word : words) {
    Write(ring + position * 4, word);
    position = (position + 1) % kRingWords;
  }
  gpu->Kick(position);
  return Reaches(position);
}
static uint32_t marker = 0x1000;
// Packets, and one more that has to be found after them. MEM_WRITE's address
// has the byte order in its low bits.
static bool RunMarked(std::vector<uint32_t> words) {
  ++marker;
  words.insert(words.end(), {Packet3(0x3D, 2), (memory + 0x40) | 2, marker});
  for (uint32_t word : words) {
    Write(ring + position * 4, word);
    position = (position + 1) % kRingWords;
  }
  gpu->Kick(position);
  return Reaches(position) && Read(memory + 0x40) == marker;
}

static bool Group(const char* name) {
  const char* only = std::getenv("GROUP");
  return !only || !std::strcmp(only, name);
}

static void TestLengths() {
  // Each packet that reads more than one word, with one word.
  for (uint32_t opcode : {0x22u, 0x27u, 0x2Bu, 0x37u, 0x3Eu, 0x3Fu, 0x50u, 0x51u, 0x5Au, 0x21u, 0x2Fu,
                          0x58u, 0x64u, 0x3Cu, 0x45u})
    CHECK(RunMarked({Packet3(opcode, 1), 0}));
  CHECK(!swaps && loads.empty());
  // One with words to spare is still only as long as it says.
  Write(memory + 0x44, 0);
  CHECK(RunMarked({Packet3(0x3E, 4), 0x2000, (memory + 0x44) | 2, 0xFFFFFFFF, 0xFFFFFFFF}));
  // The last packet of a burst without its last word.
  CHECK(Run({1u << 30 | 0x578, 0}));
  CHECK(RunMarked({}));
}

static void TestRegisters() {
  // One there is none of is zero, and nothing is written past the last one.
  Write(memory + 0x44, 1);
  CHECK(RunMarked({Packet3(0x3E, 2), 0x40000000, (memory + 0x44) | 2}));
  CHECK(!Read(memory + 0x44));
  CHECK(RunMarked({Packet3(0x3C, 5), 3, 0x40000000, 0, 0xFFFFFFFF, 0}));
  Write(memory + 0x44, 1);
  CHECK(RunMarked({Packet3(0x45, 6), 3 | 0x100, 0x40000000, 0, 0xFFFFFFFF, (memory + 0x44) | 2, 7}));
  CHECK(Read(memory + 0x44) == 7);
  CHECK(RunMarked({Packet3(0x45, 6), 3, 0x40000000, 0, 0xFFFFFFFF, 0x40000000, 7}));
  // The first of these are registers.
  CHECK(RunMarked({Packet3(0x55, 5), 0x5001, 11, 12, 13, 14}));
  CHECK(gpu->register_file()->values[0x5001] == 11 && gpu->register_file()->values[0x5002] == 12);
  CHECK(RunMarked({Packet3(0x55, 3), 0xFFFF, 1, 2}));
  CHECK(RunMarked({(2u << 16) | 0x7FF0, 1, 2, 3}));
  CHECK(RunMarked({Packet3(0x2D, 3), 0xFFu << 16, 1, 2}));
  CHECK(!past_registers);
  // And one that is all there.
  CHECK(RunMarked({Packet3(0x2D, 3), 0x10, 21, 22}));
  CHECK(gpu->register_file()->values[0x4010] == 21 && gpu->register_file()->values[0x4011] == 22);
}

// Many at once, over the bounds of what is told of them.
static void TestRegisterRuns() {
  // The numbers in core_register_writes.h.
  CHECK(xe_register_ranges[0].first == XE_GPU_REG_SCRATCH_REG0 && xe_register_ranges[0].last == XE_GPU_REG_SCRATCH_REG7);
  for (const uint32_t index : {XE_GPU_REG_COHER_STATUS_HOST, XE_GPU_REG_DC_LUT_RW_INDEX, XE_GPU_REG_DC_LUT_SEQ_COLOR,
                               XE_GPU_REG_DC_LUT_PWL_DATA, XE_GPU_REG_DC_LUT_30_COLOR})
    CHECK(xe_register_kind(index) == XE_REGISTER_ACTS);
  for (const uint32_t index : {XE_GPU_REG_VGT_MAX_VTX_INDX, XE_GPU_REG_VGT_MIN_VTX_INDX, XE_GPU_REG_VGT_INDX_OFFSET,
                               XE_GPU_REG_VGT_DMA_SIZE, XE_GPU_REG_VGT_HOS_MAX_TESS_LEVEL, XE_GPU_REG_PA_CL_CLIP_CNTL,
                               XE_GPU_REG_VGT_HOS_MIN_TESS_LEVEL, XE_GPU_REG_PA_CL_UCP_0_X, XE_GPU_REG_PA_CL_UCP_5_W})
    CHECK(xe_register_kind(index) == XE_REGISTER_SYSTEM);
  CHECK(XE_GPU_REG_SHADER_CONSTANT_000_X == XE_REGISTER_FLOATS_FIRST &&
        xe_register_kind(XE_GPU_REG_SHADER_CONSTANT_511_W) == XE_REGISTER_FLOATS);
  CHECK(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 == XE_REGISTER_FETCH_FIRST &&
        xe_register_kind(XE_GPU_REG_SHADER_CONSTANT_FETCH_31_5) == XE_REGISTER_FETCH);
  CHECK(xe_register_kind(XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031) == XE_REGISTER_FLAGS &&
        xe_register_kind(XE_GPU_REG_SHADER_CONSTANT_LOOP_31) == XE_REGISTER_FLAGS);

  uint32_t* const values = gpu->register_file()->values;
  // The scratch registers with one on each side, the first of them written on
  // to memory. What is after them stays.
  std::memset(Physical(memory + 0x80), 0, 0x20);
  CHECK(RunMarked({Packet3(0x55, 2), XE_GPU_REG_SCRATCH_ADDR, memory + 0x80}));
  CHECK(RunMarked({Packet3(0x55, 2), XE_GPU_REG_SCRATCH_UMSK, 1}));
  values[0x580] = values[0x581] = 77;
  CHECK(RunMarked({8u << 16 | 0x577, 1, 2, 3, 4, 5, 6, 7, 8, 9}));
  for (uint32_t i = 0; i < 9; ++i) CHECK(values[0x577 + i] == i + 1);
  CHECK(Read(memory + 0x80) == 2 && !Read(memory + 0x84));
  CHECK(values[0x580] == 77 && values[0x581] == 77);
  CHECK(RunMarked({9u << 16 | 0x577, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}) && values[0x580] == 10 && values[0x581] == 77);
  CHECK(RunMarked({Packet3(0x55, 2), XE_GPU_REG_SCRATCH_UMSK, 0}));

  // Two float constants' last registers and two fetch constants' first, in the
  // ring and over its end, and out of memory.
  for (int way = 0; way < 2; ++way) {
    while (way && position != kRingWords - 5) CHECK(Run({0x80000000}));
    values[0x4803] = 77;
    written.clear();
    CHECK(RunMarked({Packet3(0x55, 6), 0x47FE, 11, 12, 13, 14, 15}));
    for (uint32_t i = 0; i < 5; ++i) CHECK(values[0x47FE + i] == 11 + i);
    CHECK(values[0x4803] == 77);
    uint32_t next = 0x47FE;
    for (const Written& run : written) {
      CHECK(run.first == next && run.kind == (next < 0x4800 ? XE_REGISTER_FLOATS : XE_REGISTER_FETCH));
      next += run.count;
    }
    CHECK(next == 0x4803);
  }
  for (uint32_t i = 0; i < 12; ++i) Write(memory + 0x80 + i * 4, 100 + i);
  written.clear();
  CHECK(RunMarked({Packet3(0x2F, 3), memory + 0x80, 0x20, 12}));
  CHECK(written.size() == 1 && written[0].first == 0x4020 && written[0].count == 12);
  for (uint32_t i = 0; i < 12; ++i) CHECK(values[0x4020 + i] == 100 + i);
  CHECK(!past_registers);
}

static void TestShaders() {
  loads.clear();
  CHECK(RunMarked({Packet3(0x2B, 5), 1, 3, 101, 102, 103}));
  CHECK(loads.size() == 1 && loads[0].type == xenos::ShaderType::kPixel && loads[0].count == 3 &&
        loads[0].first == 101 && loads[0].last == 103);
  // Over the end of the ring.
  while (position != kRingWords - 5) CHECK(Run({0x80000000}));
  loads.clear();
  CHECK(RunMarked({Packet3(0x2B, 8), 0, 6, 201, 202, 203, 204, 205, 206}));
  CHECK(loads.size() == 1 && loads[0].count == 6 && loads[0].first == 201 && loads[0].last == 206);
  loads.clear();
  CHECK(RunMarked({Packet3(0x2B, 3), 0, 0xFFFF, 1}));     // longer than its packet
  CHECK(RunMarked({Packet3(0x2B, 3), 2, 1, 1}));          // of no kind there is
  CHECK(RunMarked({Packet3(0x2B, 3), 0, 0, 1}));          // of nothing
  CHECK(RunMarked({Packet3(0x27, 2), 0x1FFFFFF0, 0x100}));  // past the end of memory
  CHECK(loads.empty());
}

static void TestIndirect() {
  // Eight deep and no more.
  const uint32_t list = memory + 0x100;
  Write(list, Packet3(0x21, 3)); Write(list + 4, 0x578); Write(list + 8, 0xFFFFFFFF); Write(list + 12, 0);
  Write(list + 16, Packet3(0x3F, 2)); Write(list + 20, list); Write(list + 24, 7);
  CHECK(RunMarked({Packet3(0x3F, 2), list, 7}));
  // One that goes on past the end of memory.
  CHECK(RunMarked({Packet3(0x3F, 2), 0x1FFFFFF0, 0xFFFFF}));
}

static void TestRing() {
  // By a whole turn: what is there is old.
  CHECK(RunMarked({}));
  const uint32_t before = position;
  Write(memory + 0x40, 0);
  gpu->Kick(position + kRingWords);
  CHECK(Reaches(before + kRingWords) && !Read(memory + 0x40));
  gpu->Kick(position);
  CHECK(Reaches(position) && RunMarked({}));
}

static uint32_t Packet0(uint32_t index) { return index; }
static const uint32_t kAuto = 4 | 2 << 6 | 3 << 16;  // a triangle, not indexed
// A box drawn for a query only, and then a draw that goes by it.
static bool Survey(uint32_t id, uint64_t passed) {
  samples = passed;
  return RunMarked({Packet3(0x23, 1), id,
                    Packet0(XE_GPU_REG_PA_SC_VIZ_QUERY), 1 | id << 1 | 1 << 7,
                    Packet3(0x36, 1), kAuto,
                    Packet0(XE_GPU_REG_PA_SC_VIZ_QUERY), 0,
                    Packet3(0x23, 1), 0x100 | id});
}
static bool Consumer(uint32_t id) {
  samples = 1;
  return RunMarked({Packet3(0x22, 2), 0x100 | id, kAuto});
}
static bool Drew(std::vector<Drawn> expected) {
  const bool same = drawn == expected;
  drawn.clear();
  return same;
}
static void TestVisibility() {
  const uint32_t mode[] = {Packet0(XE_GPU_REG_RB_MODECONTROL), uint32_t(xenos::EdramMode::kColorDepth)};
  CHECK(RunMarked({mode[0], mode[1]}));
  // Not switched on: the box is for nothing, and the rest is drawn.
  cvars::occlusion_query_viz = false;
  answers = false;
  CHECK(Survey(3, 0) && Consumer(3) && Drew({kAll}) && segments.empty());
  // While the answer is out, the GPU decides.
  cvars::occlusion_query_viz = true;
  CHECK(Survey(3, 0) && Consumer(3) && Drew({kSurvey, kPredicated}));
  CHECK(segments.size() == 1 && segments[0].armed && segments[0].viz.id == 3 && !segments[0].samples);
  CHECK(Consumer(4) && Drew({kAll}));
  answers = true;
  CHECK(Consumer(3) && Drew({}));
  CHECK(Survey(3, 9) && Consumer(3) && Drew({kSurvey, kAll}));
  CHECK(Survey(63, 0) && Consumer(63) && Consumer(3) && Drew({kSurvey, kAll}));
  // A host that cannot decide draws. It does not wait for the answer.
  answers = predicates = false;
  CHECK(Survey(3, 0) && Consumer(3) && Drew({kSurvey, kAll}));
  answers = predicates = true;
  CHECK(Consumer(3) && Drew({}));
  // A box that was not drawn, for a pipeline still being made or such.
  measures = false;
  CHECK(Survey(3, 0));
  measures = true;
  CHECK(Consumer(3) && Drew({kAll}));
  // No box at all is nothing to see.
  CHECK(RunMarked({Packet3(0x23, 1), 3, Packet3(0x23, 1), 0x103}) && Consumer(3) && Drew({}));
  // Resolves are made even so.
  CHECK(RunMarked({mode[0], uint32_t(xenos::EdramMode::kCopy)}) && Consumer(3) && Drew({kAll}));
  CHECK(RunMarked({mode[0], mode[1]}));
  // Off in a game, and on again: nothing is hidden by what was.
  cvars::occlusion_query_viz = false;
  CHECK(Consumer(3) && Drew({kAll}));
  cvars::occlusion_query_viz = true;
  CHECK(Consumer(3) && Drew({kAll}));
  // Also in the middle of one, with its segment open.
  CHECK(RunMarked({Packet3(0x23, 1), 3, Packet0(XE_GPU_REG_PA_SC_VIZ_QUERY), 1 | 3 << 1 | 1 << 7,
                   Packet3(0x36, 1), kAuto}));
  cvars::occlusion_query_viz = false;
  CHECK(RunMarked({Packet3(0x36, 1), kAuto, Packet0(XE_GPU_REG_PA_SC_VIZ_QUERY), 0,
                   Packet3(0x23, 1), 0x103}));
  CHECK(Consumer(3) && Drew({kSurvey, kAll}));
}

// What the Direct3D library makes of two reports.
static uint32_t Passed(uint32_t begin, uint32_t end) {
  auto* reports = reinterpret_cast<xenos::xe_gpu_depth_sample_counts*>(Physical(memory + 0x100));
  return reports[end].ZPass_A + reports[end].ZPass_B - reports[begin].ZPass_A - reports[begin].ZPass_B;
}
static bool Report(uint32_t index) {
  return RunMarked({Packet0(XE_GPU_REG_RB_SAMPLE_COUNT_ADDR), memory + 0x100 + index * 32,
                    Packet3(0x5B, 1), 0x15});
}
static bool Draw(uint64_t passed) {
  samples = passed;
  return RunMarked({Packet3(0x36, 1), kAuto});
}
static void TestReports() {
  segments.clear();
  answers = false;
  CHECK(Report(0) && Draw(40) && Draw(2) && Report(1) && Draw(7) && Report(2) && Report(3));
  // Seen, until it is known.
  CHECK(Passed(0, 1) == 1 && Passed(1, 2) == 1 && Passed(2, 3) == 1);
  CHECK(segments.size() == 2 && segments[0].samples == 42);
  answers = true;
  CHECK(RunMarked({}));
  for (unsigned i = 0; i < 1000 && (Passed(0, 1) != 42 || Passed(2, 3)); ++i)
    xe::threading::SleepMs(1);
  CHECK(Passed(0, 1) == 42 && Passed(1, 2) == 7 && Passed(2, 3) == 0);
  drawn.clear();
}

// A pair of control flow instructions in three words.
static void Pair(std::vector<uint32_t>& code, uint64_t a, uint64_t b) {
  code.push_back(uint32_t(a));
  code.push_back(uint32_t(a >> 32 & 0xFFFF) | uint32_t(b << 16));
  code.push_back(uint32_t(b >> 16));
}
static uint64_t Flow(uint32_t opcode, uint32_t low, uint32_t high = 0) {
  return uint64_t(opcode << 12 | high) << 32 | low;
}
static void TestPrograms() {
  xe::StringBuffer text;
  {
    // Instructions far past the end.
    std::vector<uint32_t> code;
    Pair(code, Flow(2, 0xFFF | 7 << 12), Flow(0, 0));
    SpirvShader shader(xenos::ShaderType::kVertex, 1, code.data(), code.size(), std::endian::native);
    shader.AnalyzeUcode(text);
    CHECK(shader.is_ucode_analyzed());
    ShaderInterpreter interpreter(*gpu->register_file(), *emulator->memory());
    interpreter.SetShader(shader);
    interpreter.Execute();
  }
  {
    // No end, and one that never comes to it.
    const uint32_t none[3] = {};
    ShaderInterpreter interpreter(*gpu->register_file(), *emulator->memory());
    interpreter.SetShader(xenos::ShaderType::kVertex, none, 3);
    interpreter.Execute();
    std::vector<uint32_t> code;
    Pair(code, Flow(11, 0 | 1 << 13), Flow(0, 0));
    interpreter.SetShader(xenos::ShaderType::kVertex, code.data(), code.size());
    interpreter.Execute();
  }
  {
    // Memory is exported in a loop, one way out of which is a jump:
    //   0 alloc export   1 exec, writes eM0   2 if (b0) jump to 6
    //   3 jump to 1      4, 5 nothing         6 exec   7 end, jumps out
    std::vector<uint32_t> code;
    Pair(code, Flow(12, 1, 3 << 9), Flow(1, 4 | 1 << 12));
    Pair(code, Flow(11, 6), Flow(11, 1 | 1 << 13));
    Pair(code, Flow(0, 0), Flow(0, 0));
    Pair(code, Flow(1, 4), Flow(11, 0x1FFF | 1 << 13));
    ucode::AluInstruction alu;
    uint32_t words[3] = {33u | 1u << 15 | 15u << 16 | 50u << 26, 0, 7u << 29};
    std::memcpy(&alu, words, sizeof(words));
    CHECK(alu.is_export() && alu.vector_dest() == 33);
    code.insert(code.end(), words, words + 3);
    SpirvShader shader(xenos::ShaderType::kVertex, 2, code.data(), code.size(), std::endian::native);
    shader.AnalyzeUcode(text);
    CHECK(shader.cf_pair_index_bound() == 4 && shader.memexport_eM_potentially_written_by_exec(1) == 1);
    for (uint32_t cf = 0; cf < 8; ++cf)
      CHECK(shader.memexport_eM_potentially_written_before(cf) == (cf == 1 || cf == 2 || cf == 3 || cf == 6 || cf == 7));
    CHECK(shader.memexport_eM_potentially_written_before_end() == 1);
  }
}

static void Test(const fs::path&) {
  TestGraphics graphics;
  gpu = &graphics;
  CHECK(graphics.Setup(emulator->processor(), emulator->kernel_state(), false) == X_STATUS_SUCCESS);
  auto* guest = emulator->memory();
  memory = guest->GetPhysicalAddress(guest->SystemHeapAlloc(0x1000, 0x1000, xe::kSystemHeapPhysical));
  ring = guest->GetPhysicalAddress(guest->SystemHeapAlloc(kRingWords * 4, 0x1000, xe::kSystemHeapPhysical));
  std::memset(Physical(memory), 0, 0x1000);
  graphics.EnableReadPointerWriteBack(memory, 6);
  if (Group("unmade")) {
    // Kicked before it is made.
    gpu->Kick(16);
    CHECK(Reaches(16));
    gpu->Kick(0);
    CHECK(Reaches(0));
  }
  graphics.InitializeRingBuffer(ring, 7);  // 2^7 quadwords
  if (Group("lengths")) TestLengths();
  if (Group("registers")) TestRegisters();
  if (Group("runs")) TestRegisterRuns();
  if (Group("shaders")) TestShaders();
  if (Group("indirect")) TestIndirect();
  if (Group("ring")) TestRing();
  if (Group("programs")) TestPrograms();
  if (Group("visibility")) TestVisibility();
  if (Group("reports")) TestReports();
  if (Group("wait")) {
    // A wait for what never comes, with no time between its looks, ends when
    // the GPU does.
    Write(memory + 0x44, 0);
    for (uint32_t word : {Packet3(0x3C, 5), 3u | 0x10, (memory + 0x44) | 2, 1u, 0xFFFFFFFFu, 0x10u}) {
      Write(ring + position * 4, word);
      position = (position + 1) % kRingWords;
    }
    gpu->Kick(position);
    xe::threading::SleepMs(20);
  }
  graphics.Shutdown();
}

int main() { return RunGuestTest("guest_pm4", "box:", "box", Test, "guest GPU packets: PASS"); }
