/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/apu/audio_media_player.h"
#include "xenia/apu/audio_driver.h"
#include "xenia/apu/audio_system.h"
#include "xenia/apu/xma_context.h"
#include "xenia/base/clock.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/guest_scheduler.h"

#include "libretro/core_media_audio.h"

DEFINE_bool(enable_xmp, true, "Enables Music Player playback.", "APU");

namespace xe {
namespace apu {

static int64_t ReadSong(void* owner, uint64_t offset, uint8_t* dst, size_t bytes) {
  vfs::File* file = static_cast<vfs::File*>(owner);
  size_t read = 0;
  if (offset > SIZE_MAX) return -1;
  X_STATUS status = file->ReadSync({dst,bytes}, static_cast<size_t>(offset), &read);
  return (status == X_STATUS_SUCCESS || status == X_STATUS_END_OF_FILE) && read <= bytes
      ? static_cast<int64_t>(read) : -1;
}

AudioMediaPlayer::AudioMediaPlayer(apu::AudioSystem* audio_system,
                                   kernel::KernelState* kernel_state)
    : audio_system_(audio_system), kernel_state_(kernel_state) {
  xe_xmp_library_init(&library_);
  xe_xmp_control_init(&control_);
  xe_atomic_float_store(&volume_, -1.0f);
}

AudioMediaPlayer::~AudioMediaPlayer() {
  xe_xmp_stop(&control_, 0, 0);
  // Thread::reset() only closes the handle; must wait for the worker to exit.
  retro_atomic_store_release_int(&worker_running_, 0);
  if (worker_thread_) {
    wake_->Set();
    xe::threading::Wait(worker_thread_.get(), false);
    worker_thread_.reset();
  }
  xe_xmp_library_free(&library_);
}

void AudioMediaPlayer::Setup() {
  if (!cvars::enable_xmp) {
    return;
  }
  wake_ = xe::threading::Event::CreateAutoResetEvent(false);
  if (!wake_) {
    return;
  }
  retro_atomic_store_release_int(&worker_running_, 1);
  worker_thread_ = threading::Thread::Create({}, [&] { WorkerThreadMain(); });
  if (worker_thread_) {
    worker_thread_->set_name("Audio Media Player");
  }
}

void AudioMediaPlayer::WorkerThreadMain() {
  while (retro_atomic_load_acquire_int(&worker_running_)) {
    uint32_t turn;
    const uint32_t song = xe_xmp_take(&control_, &turn);
    if (!song) {
      xe::threading::Wait(wake_.get(), false);
      continue;
    }
    bool heard = false;
    const bool ended = PlaySong(song, turn, &heard);
    // Going round a list nothing can be heard of would never end.
    uint32_t next = 0;
    if (ended && heard) {
      int wrapped = 0;
      next = Step(song, 1, &wrapped);
      if (wrapped && GetRepeatMode() != XmpApp::RepeatMode::kPlaylist) {
        next = 0;
      }
    }
    bool paused = false;
    int finished;
    while ((finished = xe_xmp_finish(&control_, turn, next, !ended)) < 0) {
      // Paused in its last block.
      if (!paused) {
        driver_->Pause();
        paused = true;
      }
      xe::threading::Wait(wake_.get(), false);
    }
    if (ended && finished) {
      // Its last samples play on, and the next song follows them on the same
      // driver.
      if (paused) {
        driver_->Resume();
      }
    } else {
      // Replaced or stopped, and what is queued of it is not to be heard.
      DeleteDriver();
    }
    xe_xmp_done(&control_);
    closed_fence_.Signal();
    if (finished) {
      OnStateChanged(XmpApp::State::kIdle);
    }
  }
  DeleteDriver();
}

bool AudioMediaPlayer::PlaySong(uint32_t song, uint32_t turn, bool* heard) {
  struct FileCloser {
    void operator()(vfs::File* file) const { file->Destroy(); }
  };
  // Closed in the opposite order.
  std::unique_ptr<vfs::File, FileCloser> file(OpenSong(song));
  std::unique_ptr<MappedMemory> mapping;
  if (!file) {
    return false;
  }
  if (file->entry()->can_map()) {
    mapping = file->entry()->OpenMapped(MappedMemory::Mode::kRead);
    if (mapping && mapping->size() < file->entry()->size()) {
      mapping.reset();
    }
  }
  std::unique_ptr<xe_media_audio, decltype(&xe_media_audio_close)> audio(
      xe_media_audio_open(mapping ? mapping->data() : nullptr,
                          file->entry()->size(), ReadSong, file.get()),
      &xe_media_audio_close);
  unsigned rate = 0, channels = 0;
  if (!audio || !xe_media_audio_info(audio.get(), &rate, &channels) ||
      !SetupDriver(rate, channels)) {
    return false;
  }
  const unsigned begun = xe_xmp_begin(&control_, turn);
  if (begun == XE_XMP_IDLE) {
    return false;
  }
  OnStateChanged(static_cast<XmpApp::State>(begun));

  // Asked of the console's settings once, not at every block.
  const int none_set = retro_atomic_load_acquire_int(&volume_);
  if (xe_atomic_float_load(&volume_) < 0.0f) {
    retro_atomic_int_t default_volume;
    xe_atomic_float_store(&default_volume, GetVolume());
    retro_atomic_cas_int(&volume_, none_set,
                         retro_atomic_load_acquire_int(&default_volume));
  }

  float volume = -1.0f;
  bool paused = false;
  const float* pcm = nullptr;
  size_t frames = 0;
  xe::threading::WaitHandle* const handles[] = {wake_.get(),
                                                driver_semaphore_.get()};
  // The driver is this thread's alone: what the title asks for is seen here
  // before each block, and a wait for the driver ends for it.
  for (;;) {
    const unsigned state = xe_xmp_turn_state(&control_, turn);
    if (state == XE_XMP_IDLE) {
      return false;
    }
    if (paused != (state == XE_XMP_PAUSED)) {
      paused = !paused;
      paused ? driver_->Pause() : driver_->Resume();
    }
    const float wanted = GetVolume();
    if (wanted != volume) {
      volume = wanted;
      driver_->SetVolume(volume);
    }
    if (paused) {
      xe::threading::Wait(wake_.get(), false);
      continue;
    }
    if (!pcm) {
      const int result = xe_media_audio_read(audio.get(), &pcm, &frames);
      if (result <= 0) {
        return true;
      }
    }
    const auto wait = xe::threading::WaitAny(
        const_cast<xe::threading::WaitHandle**>(handles), 2, false);
    if (wait.first != xe::threading::WaitResult::kSuccess) {
      return false;
    }
    if (wait.second == 0) {
      continue;
    }
    if (!driver_->SubmitInterleavedFrames(pcm, static_cast<uint32_t>(frames))) {
      return false;
    }
    *heard = true;
    pcm = nullptr;
  }
}

vfs::File* AudioMediaPlayer::OpenSong(uint32_t song) {
  std::u16string path;
  xe_xmp_slot* slot = xe_xmp_library_find(&library_, 0, song);
  if (!slot) {
    return nullptr;
  }
  path = xe::load_and_swap<std::u16string>(
      slot->list->songs[song - slot->list->first_song].path);
  xe_xmp_release(slot);
  vfs::File* file = nullptr;
  vfs::FileAction action;
  const X_STATUS result = kernel_state_->file_system()->OpenFile(
      nullptr, xe::to_utf8(path), vfs::FileDisposition::kOpen,
      vfs::FileAccess::kGenericRead, false, true, &file, &action);
  return result == X_STATUS_SUCCESS ? file : nullptr;
}

uint32_t AudioMediaPlayer::Step(uint32_t song, int step, int* wrapped) {
  xe_xmp_slot* slot = xe_xmp_library_find(&library_, 0, song);
  if (!slot) {
    return 0;
  }
  const uint32_t next = xe_xmp_playlist_step(
      slot->list, song, step,
      GetPlaybackMode() == XmpApp::PlaybackMode::kShuffle, wrapped);
  xe_xmp_release(slot);
  return next;
}

void AudioMediaPlayer::Start(uint32_t song) {
  xe_xmp_start(&control_, song);
  Wake();
}

X_STATUS AudioMediaPlayer::Play(uint32_t playlist_handle,
                                uint32_t song_handle) {
  xe_xmp_slot* slot =
      playlist_handle ? xe_xmp_library_find(&library_, playlist_handle, 0)
                      : nullptr;
  if (!slot) {
    return X_STATUS_UNSUCCESSFUL;
  }
  int wrapped;
  uint32_t song = song_handle;
  if (!song) {
    song = xe_xmp_playlist_step(
        slot->list, 0, 1, GetPlaybackMode() == XmpApp::PlaybackMode::kShuffle,
        &wrapped);
  } else if (song - slot->list->first_song >= slot->list->count) {
    song = 0;
  }
  xe_xmp_release(slot);
  if (!song) {
    return X_STATUS_UNSUCCESSFUL;
  }
  Start(song);
  return X_STATUS_SUCCESS;
}

X_STATUS AudioMediaPlayer::Skip(int step) {
  int wrapped;
  const uint32_t last = xe_xmp_last(&control_);
  const uint32_t song = last ? Step(last, step, &wrapped) : 0;
  if (!song) {
    return X_STATUS_UNSUCCESSFUL;
  }
  Start(song);
  return X_STATUS_SUCCESS;
}

void AudioMediaPlayer::Pause() {
  if (xe_xmp_pause(&control_, 1)) {
    Wake();
    OnStateChanged(XmpApp::State::kPaused);
  }
}

void AudioMediaPlayer::Continue() {
  if (xe_xmp_pause(&control_, 0)) {
    Wake();
    OnStateChanged(XmpApp::State::kPlaying);
  }
}

void AudioMediaPlayer::Stop() {
  const unsigned state = xe_xmp_stop(&control_, 0, 0);
  WaitForFile();
  if (state == XE_XMP_PLAYING || state == XE_XMP_PAUSED) {
    OnStateChanged(XmpApp::State::kIdle);
  }
}

// The title may take away what the file is on once its music has stopped.
void AudioMediaPlayer::WaitForFile() {
  uint32_t turn, now;
  Wake();
  if (!xe_xmp_open(&control_, &turn)) {
    return;
  }
  while (xe_xmp_open(&control_, &now) && now == turn) {
    // On a fiber this parks: a plain wait would stall the whole dispatch CPU.
    kernel::GuestScheduler::WaitOnFence(closed_fence_);
  }
  // For another that waits for the same.
  closed_fence_.Signal();
}

uint32_t AudioMediaPlayer::AddPlaylist(xe_xmp_playlist* playlist,
                                       uint32_t* out_first_song) {
  xe_xmp_playlist_shuffle(playlist, uint32_t(Clock::QueryHostTickCount()));
  return xe_xmp_library_add(&library_, playlist, out_first_song);
}

void AudioMediaPlayer::RemovePlaylist(uint32_t handle) {
  xe_xmp_slot* slot =
      handle ? xe_xmp_library_find(&library_, handle, 0) : nullptr;
  if (!slot) {
    return;
  }
  const uint32_t first = slot->list->first_song;
  const uint32_t count = slot->list->count;
  xe_xmp_library_remove(slot);
  xe_xmp_release(slot);
  if (count && xe_xmp_stop(&control_, first, count) != XE_XMP_IDLE) {
    WaitForFile();
  }
}

uint32_t AudioMediaPlayer::GetSongCount(uint32_t handle) {
  xe_xmp_slot* slot =
      handle ? xe_xmp_library_find(&library_, handle, 0) : nullptr;
  if (!slot) {
    return 0;
  }
  const uint32_t count = slot->list->count;
  xe_xmp_release(slot);
  return count;
}

uint32_t AudioMediaPlayer::GetCurrentSong(xe_xmp_song* out) {
  const uint32_t song = xe_xmp_current(&control_);
  xe_xmp_slot* slot = song ? xe_xmp_library_find(&library_, 0, song) : nullptr;
  if (!slot) {
    return 0;
  }
  *out = slot->list->songs[song - slot->list->first_song];
  xe_xmp_release(slot);
  return song;
}

void AudioMediaPlayer::SetVolume(float volume) {
  // Also nothing for no number.
  xe_atomic_float_store(&volume_, volume > 0.0f ? std::min(volume, 1.0f) : 0.0f);
  Wake();
}

float AudioMediaPlayer::GetVolume() const {
  float volume = xe_atomic_float_load(&volume_);
  if (volume < 0.0f) {
    // None set by the title: the console's.
    volume = kernel_state_->xconfig()->ReadSetting<float>(
        kernel::XCONFIG_USER_CATEGORY, kernel::XCONFIG_USER_MUSIC_VOLUME);
    volume = volume > 0.0f ? std::min(volume, 1.0f) : 0.0f;
  }
  return volume;
}

void AudioMediaPlayer::SetCaptureCallback(uint32_t callback, uint32_t context,
                                          bool title_render) {
  // TODO: Something is incorrect with callback and causes audio to be muted!
  callback_ = 0;
  callback_context_ = context;
  is_title_rendering_enabled_ = false;  // title_render;
}

void AudioMediaPlayer::OnStateChanged(XmpApp::State state) {
  kernel_state_->BroadcastNotification(kXNotificationXmpStateChanged,
                                       static_cast<uint32_t>(state));
}

bool AudioMediaPlayer::SetupDriver(uint32_t sample_rate, uint32_t channels) {
  if (driver_ && driver_rate_ == sample_rate && driver_channels_ == channels) {
    return true;
  }
  DeleteDriver();

  driver_semaphore_ = xe::threading::Semaphore::Create(
      AudioSystem::kMaximumQueuedFrames, AudioSystem::kMaximumQueuedFrames);
  if (!driver_semaphore_) {
    return false;
  }
  driver_ = std::unique_ptr<AudioDriver>(audio_system_->CreateDriver(
      driver_semaphore_.get(), sample_rate, channels, false));
  if (!driver_ || !driver_->Initialize()) {
    DeleteDriver();
    return false;
  }
  driver_rate_ = sample_rate;
  driver_channels_ = channels;
  return true;
}

void AudioMediaPlayer::DeleteDriver() {
  if (driver_) {
    driver_->Shutdown();
    driver_.reset();
  }
  // The driver's until it is gone.
  driver_semaphore_.reset();
}

}  // namespace apu
}  // namespace xe
