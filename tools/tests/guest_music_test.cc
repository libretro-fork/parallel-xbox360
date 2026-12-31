/* A title's background music through the messages it sends, on songs of
 * silence and a sound device that takes blocks when it is let. */
#include "guest_export_harness.h"
#include "xenia/apu/audio_driver.h"
#include "xenia/apu/audio_media_player.h"
#include "xenia/apu/audio_system.h"
#include <atomic>
#include <ctime>
#include <vector>
#ifdef _WIN32
#include "xenia/base/platform_win.h"
#endif

static std::atomic<unsigned> frames_heard, frames_paused, drivers_made, drivers_there;
static std::atomic<float> volume_heard;
static std::atomic<bool> device_runs, device_paused;

// What the process used of the processors, which clock() is not on Windows.
static double ProcessorSeconds() {
#ifdef _WIN32
  FILETIME made, ended, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user);
  return (double(kernel.dwLowDateTime) + double(user.dwLowDateTime)) / 1e7;
#else
  return double(std::clock()) / CLOCKS_PER_SEC;
#endif
}

class TestDriver final : public xe::apu::AudioDriver {
 public:
  explicit TestDriver(xe::threading::Semaphore* blocks) : blocks_(blocks) { ++drivers_made; ++drivers_there; device_paused = false; }
  ~TestDriver() override { --drivers_there; }
  bool Initialize() override { return true; }
  void Shutdown() override {}
  void SubmitFrame(float*) override {}
  bool SubmitInterleavedFrames(const float*, uint32_t frames) override {
    frames_heard += frames;
    if (device_paused) frames_paused += frames;
    if (device_runs) blocks_->Release(1, nullptr);
    return true;
  }
  void Pause() override { device_paused = true; }
  void Resume() override { device_paused = false; }
  void SetVolume(float volume) override { volume_heard = volume; }
 private:
  xe::threading::Semaphore* blocks_;
};
class TestAudio final : public xe::apu::AudioSystem {
 public:
  explicit TestAudio(xe::cpu::Processor* processor) : AudioSystem(processor) {}
  std::string name() const override { return "test"; }
  xe::apu::AudioDriver* CreateDriver(xe::threading::Semaphore* blocks, uint32_t, uint32_t, bool) override {
    return new TestDriver(blocks);
  }
  X_STATUS CreateDriver(size_t, const xe_apu_credit_sink*, xe::apu::AudioDriver**) override {
    return X_STATUS_UNSUCCESSFUL;
  }
  void DestroyDriver(xe::apu::AudioDriver* driver) override { delete driver; }
};

// An MP3 of so many frames of 1152 samples of nothing.
static void WriteSong(const fs::path& path, unsigned frames) {
  std::ofstream file(path, std::ios::binary);
  std::vector<char> frame(417, 0);
  frame[0] = '\xFF'; frame[1] = '\xFB'; frame[2] = '\x90';
  for (unsigned i = 0; i < frames; ++i) file.write(frame.data(), frame.size());
}
static void Prepare(const fs::path& box) {
  WriteSong(box / "one.mp3", 100);
  WriteSong(box / "two.mp3", 60);
}

static uint32_t Send(uint32_t message, std::initializer_list<uint32_t> block) {
  uint32_t at = scratch;
  for (uint32_t word : block) { Put32(at, word); at += 4; }
  return Call("XMsgInProcessCall", {0xFA, message, scratch, 0});
}
static const uint32_t kGame = 2;
static uint32_t State() {
  CHECK(!Send(0x00070009, {kGame, scratch + 0x80}));
  return Get32(scratch + 0x80);
}
template <typename T>
static bool Soon(T condition) {
  for (unsigned i = 0; i < 5000; ++i) {
    if (condition()) return true;
    xe::threading::SleepMs(1);
  }
  return false;
}
static uint32_t Text(uint32_t at, const std::string& text) {
  for (size_t i = 0; i <= text.size(); ++i) {
    At(at)[i * 2] = 0;
    At(at)[i * 2 + 1] = i < text.size() ? uint8_t(text[i]) : 0;
  }
  return at;
}

// The storage of a playlist is where its handle is kept.
static uint32_t Make(uint32_t storage, std::initializer_list<const char*> files) {
  const uint32_t songs = scratch + 0x1000;
  uint32_t i = 0;
  std::memset(At(songs), 0, 0x400);
  for (const char* file : files) {
    const uint32_t song = songs + i * 36, texts = scratch + 0x2000 + i * 0x400;
    Put32(song, Text(texts, std::string("box:\\") + file));
    Put32(song + 4, Text(texts + 0x100, std::string(60, 'T')));
    Put32(song + 8, Text(texts + 0x200, "artist"));
    Put32(song + 24, 7 + i);
    Put32(song + 28, 1000);
    Put32(song + 32, 1);
    ++i;
  }
  CHECK(!Send(0x0007000D, {kGame, storage, 0x1000, songs, i, 0, 0, scratch + 0x100, scratch + 0x180}));
  CHECK(Get32(scratch + 0x180) == storage && Get32(storage));
  return Get32(scratch + 0x100);
}
static uint32_t Current() {
  const uint32_t info = scratch + 0x400;
  return Send(0x0007000E, {kGame, 0, info}) ? 0 : Get32(info);
}
static void Repeat(bool repeat) { CHECK(!Send(0x00070008, {kGame, 0, repeat ? 0u : 1u, 0})); }

static bool Group(const char* name) {
  const char* only = std::getenv("GROUP");
  return !only || !std::strcmp(only, name);
}

static void TestLists(uint32_t a, uint32_t b) {
  const uint32_t info = scratch + 0x400;
  const uint32_t song = Make(a, {"one.mp3", "two.mp3"});
  CHECK(song && Get32(scratch + 0x104) == song + 1);
  CHECK(!Send(0x00070031, {kGame, a, scratch + 0x80}) && Get32(scratch + 0x80) == 2);
  CHECK(!Current());
  CHECK(!Send(0x00070002, {kGame, a, song + 1}));
  CHECK(Current() == song + 1);
  CHECK(Get32(info + 0x240) == 0x00540054 && Get32(info + 0x240 + 76) == 0x00540000);  // 39 and the end
  CHECK(At(info + 0x290)[1] == 'a' && Get32(info + 0x3D0) == 8 && Get32(info + 0x3D8) == 1);
  CHECK(Soon([] { return State() == 1; }));
  // A list that is not the one that plays may go, and that one stops it.
  Make(b, {"one.mp3"});
  CHECK(!Send(0x00070013, {kGame, b}));
  CHECK(State() == 1 && Current() == song + 1);
  CHECK(!Send(0x00070013, {kGame, a}));
  CHECK(!State() && !Current());
  CHECK(!Send(0x00070031, {kGame, a, scratch + 0x80}) && !Get32(scratch + 0x80));
  Send(0x00070006, {kGame});  // there is no next one
  CHECK(!Current());
}

static void TestNothing(uint32_t a) {
  // A list with no songs, and songs that are not there or are no music.
  Make(a, {});
  Send(0x00070002, {kGame, a, 0});
  Send(0x00070006, {kGame});
  Send(0x00070007, {kGame});
  CHECK(!Current());
  CHECK(!Send(0x00070013, {kGame, a}));
  Make(a, {"none.mp3", "noise"});
  for (unsigned i = 0; i < 2; ++i) {
    CHECK(!Send(0x00070002, {kGame, a, Get32(scratch + 0x100) + i}));
    xe::threading::SleepMs(50);
    const double before = ProcessorSeconds();
    xe::threading::SleepMs(300);
    CHECK(ProcessorSeconds() - before < 0.1);  // it was tried once
    CHECK(!State());
  }
  CHECK(!Send(0x00070013, {kGame, a}));
}

static void TestStops(uint32_t a) {
  device_runs = false;
  const uint32_t song = Make(a, {"one.mp3", "two.mp3"});
  // Silence is a volume.
  CHECK(!Send(0x0007000C, {kGame, 0}));
  volume_heard = 5;
  CHECK(!Send(0x00070002, {kGame, a, 0}));
  CHECK(Soon([] { return State() == 1 && frames_heard; }));
  CHECK(volume_heard == 0.0f);
  Put32(scratch + 0x80, 1);
  CHECK(!Send(0x0007000B, {kGame, scratch + 0x80}) && !Get32(scratch + 0x80));
  CHECK(!Send(0x0007000C, {kGame, 0x3F000000}));
  CHECK(Soon([] { return volume_heard == 0.5f; }));
  // The device takes no more, and what is asked for is still done.
  CHECK(!Send(0x00070006, {kGame}));
  CHECK(Current() == song + 1 && Soon([] { return State() == 1; }));
  CHECK(!Send(0x00070006, {kGame}));
  CHECK(Current() == song && Soon([] { return State() == 1; }));
  CHECK(!Send(0x00070007, {kGame}));
  CHECK(Current() == song + 1 && Soon([] { return State() == 1; }));
  CHECK(!Send(0x00070004, {kGame, 0}));
  CHECK(!State() && !Current() && !drivers_there);
  for (unsigned i = 0; i < 200; ++i) {
    CHECK(!Send(0x00070002, {kGame, a, song + i % 2}));
    if (i % 3) CHECK(!Send(0x00070004, {kGame, 0}) && !State() && !drivers_there);
  }
  CHECK(!Send(0x00070013, {kGame, a}));
}

static void TestPause(uint32_t a) {
  device_runs = true;
  Repeat(true);
  Make(a, {"one.mp3"});
  frames_paused = 0;
  CHECK(!Send(0x00070002, {kGame, a, 0}));
  CHECK(Soon([] { return State() == 1; }));
  // It goes round at once with this device, so some of these are between two
  // songs or in the last block of one.
  for (unsigned i = 0; i < 20; ++i) {
    CHECK(!Send(0x00070005, {kGame}) && Soon([] { return State() == 2; }));
    CHECK(Soon([] { return device_paused.load(); }));
    const unsigned heard = frames_heard;
    xe::threading::SleepMs(20);
    CHECK(State() == 2 && frames_heard == heard);
    CHECK(!Send(0x00070003, {kGame}));
    CHECK(Soon([heard] { return frames_heard != heard; }));
  }
  CHECK(!frames_paused);
  CHECK(!Send(0x00070013, {kGame, a}));
}

static void TestEnd(uint32_t a) {
  // To the end of the list, all of it on one device.
  device_runs = true;
  Repeat(false);
  Make(a, {"one.mp3", "two.mp3"});
  frames_heard = 0;
  const unsigned made = drivers_made;
  CHECK(!Send(0x00070002, {kGame, a, 0}));
  CHECK(Soon([] { return frames_heard >= 155 * 1152 && !State() && !Current(); }));
  xe::threading::SleepMs(50);
  CHECK(!State() && frames_heard <= 160 * 1152 && drivers_made == made + 1);
  CHECK(!Send(0x00070013, {kGame, a}));
  Repeat(true);
}

static void Test(const fs::path&) {
  const uint32_t lists = emulator->memory()->SystemHeapAlloc(0x2000);
  if (Group("lists")) TestLists(lists, lists + 0x1000);
  if (Group("nothing")) TestNothing(lists);
  if (Group("stops")) TestStops(lists);
  if (Group("pause")) TestPause(lists);
  if (Group("end")) TestEnd(lists);
  // One is on when the console is turned off.
  device_runs = false;
  Make(lists, {"one.mp3"});
  Send(0x00070002, {kGame, lists, 0});
}

int main() {
  guest_audio = [](xe::cpu::Processor* processor) -> std::unique_ptr<xe::apu::AudioSystem> {
    return std::make_unique<TestAudio>(processor);
  };
  prepare_files = Prepare;
  return RunGuestTest("guest_music", "box:", "box", Test, "guest music: PASS", {"noise"});
}
