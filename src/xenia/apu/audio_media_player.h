/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2024 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_APU_AUDIO_MEDIA_PLAYER_H_
#define XENIA_APU_AUDIO_MEDIA_PLAYER_H_

#include "libretro/core_atomic_float.h"
#include "libretro/core_xmp_player.h"
#include "xenia/apu/audio_driver.h"
#include "xenia/apu/audio_system.h"
#include "xenia/apu/xmp_state.h"
#include "xenia/kernel/xam/apps/xmp_app.h"

namespace xe {
namespace apu {

using XmpApp = kernel::xam::apps::XmpApp;

// The title's background music. Any of its threads may ask for something; one
// worker owns the file, the decoder and the driver, and looks at what was
// asked between blocks (libretro/core_xmp_player.h).
class AudioMediaPlayer {
 public:
  AudioMediaPlayer(apu::AudioSystem* audio_system,
                   kernel::KernelState* kernel_state);
  ~AudioMediaPlayer();

  void Setup();

  X_STATUS Play(uint32_t playlist_handle, uint32_t song_handle);
  X_STATUS Next() { return Skip(1); }
  X_STATUS Previous() { return Skip(-1); }

  // Returns with the song's file closed.
  void Stop();
  void Pause();
  void Continue();

  XmpApp::State GetState() {
    return static_cast<XmpApp::State>(xe_xmp_state(&control_));
  }

  void SetVolume(float volume);
  float GetVolume() const;

  void SetPlaybackMode(XmpApp::PlaybackMode playback_mode) {
    retro_atomic_store_release_int(&playback_mode_, int(playback_mode));
  }
  XmpApp::PlaybackMode GetPlaybackMode() const {
    return static_cast<XmpApp::PlaybackMode>(
        retro_atomic_load_acquire_int(&playback_mode_));
  }

  void SetRepeatMode(XmpApp::RepeatMode repeat_mode) {
    retro_atomic_store_release_int(&repeat_mode_, int(repeat_mode));
  }
  XmpApp::RepeatMode GetRepeatMode() const {
    return static_cast<XmpApp::RepeatMode>(
        retro_atomic_load_acquire_int(&repeat_mode_));
  }

  void SetPlaybackFlags(XmpApp::PlaybackFlags playback_flags) {
    playback_flags_ = playback_flags;
  }
  XmpApp::PlaybackFlags GetPlaybackFlags() const { return playback_flags_; }

  void SetXMPOverride(bool xmp_override) { xmp_override_ = xmp_override; }
  bool IsXMPOverrideEnabled() const { return xmp_override_; }

  uint32_t GetDashInitState() const { return dash_init_state; }

  void SetXMPClient(XmpClient xmp_client) { xmp_client_ = xmp_client; }

  void SetPlaybackController(PlaybackController playback_controller) {
    playback_controller_ = playback_controller;
  }

  PlaybackController GetPlaybackController() const {
    return playback_controller_;
  }

  XmpClient GetXMPClient() const { return xmp_client_; }

  bool IsTitleInPlaybackControl() const {
    if (IsXMPOverrideEnabled()) {
      return false;
    }

    const bool game_control = xmp_client_ == XmpClient::kGame &&
                              playback_controller_ == PlaybackController::kGame;

    return game_control || is_title_rendering_enabled_;
  }

  void SetCaptureCallback(uint32_t callback, uint32_t context,
                          bool title_render);

  // Takes the playlist and gives its handle, or 0 and leaves it. Its songs'
  // handles follow each other from |out_first_song| on.
  uint32_t AddPlaylist(xe_xmp_playlist* playlist, uint32_t* out_first_song);
  void RemovePlaylist(uint32_t handle);
  uint32_t GetSongCount(uint32_t handle);

  // The song that is on or about to be, and its handle, or 0.
  uint32_t GetCurrentSong(xe_xmp_song* out);

 private:
  void OnStateChanged(XmpApp::State state);

  void WorkerThreadMain();
  // Whether the song came to its end by itself.
  bool PlaySong(uint32_t song, uint32_t turn, bool* heard);
  vfs::File* OpenSong(uint32_t song);
  uint32_t Step(uint32_t song, int step, int* wrapped);

  void Start(uint32_t song);
  X_STATUS Skip(int step);
  void WaitForFile();
  void Wake() {
    if (wake_) {
      wake_->Set();
    }
  }

  bool xmp_override_ = false;
  retro_atomic_int_t playback_mode_{int(XmpApp::PlaybackMode::kInOrder)};
  retro_atomic_int_t repeat_mode_{int(XmpApp::RepeatMode::kPlaylist)};
  XmpApp::PlaybackFlags playback_flags_ = XmpApp::PlaybackFlags::kDefault;
  PlaybackController playback_controller_ = PlaybackController::kGame;
  XmpClient xmp_client_ = XmpClient::kGame;
  // Below zero when the title has set none.
  retro_atomic_int_t volume_{0};
  uint32_t dash_init_state = 0;

  xe_xmp_library library_;
  xe_xmp_control control_;

  uint32_t callback_ = 0;
  uint32_t callback_context_ = 0;
  bool is_title_rendering_enabled_ = false;

  AudioSystem* audio_system_ = nullptr;
  kernel::KernelState* kernel_state_ = nullptr;

  retro_atomic_int_t worker_running_{0};
  std::unique_ptr<threading::Thread> worker_thread_;
  std::unique_ptr<threading::Event> wake_;  // something was asked for
  xe::threading::Fence closed_fence_;       // the worker has closed its file

  // The worker's.
  std::unique_ptr<threading::Semaphore> driver_semaphore_;
  std::unique_ptr<AudioDriver> driver_;
  uint32_t driver_rate_ = 0;
  uint32_t driver_channels_ = 0;

  bool SetupDriver(uint32_t sample_rate, uint32_t channels);
  void DeleteDriver();
};

}  // namespace apu
}  // namespace xe

#endif
