#pragma once

#include <cstddef>
#include <cstdint>

#include "keyboard/keymap.h"

namespace easy_input {

enum class MusicModeState : std::uint8_t {
  Inactive,  // Not in music mode; normal keyboard/encoder operation
  Playing,   // Music mode active, currently playing
  Paused,    // Music mode active, playback paused
};

// Top-level mode controller for the music playback feature.
// Manages mode entry/exit, song selection, volume, and pause/resume.
//
// The controller is a pure state machine — it does not directly touch I2S,
// the Opus decoder, or LED hardware. The caller (app_main) is responsible
// for translating state changes into hardware actions.
class MusicModeController {
 public:
  static constexpr std::uint8_t kDefaultVolumePercent = 70;
  static constexpr std::uint8_t kVolumeStepPercent = 5;
  static constexpr std::uint8_t kMinVolumePercent = 0;
  static constexpr std::uint8_t kMaxVolumePercent = 100;

  // Called when the encoder is double-clicked. Toggles music mode on/off.
  // Returns true if the mode transitioned (caller should act on it).
  bool handle_encoder_double_click(std::uint32_t now_ms);

  // Called when the encoder is single-clicked while in music mode.
  // Toggles between Playing and Paused.
  // Returns true if playback state changed.
  bool handle_encoder_click(std::uint32_t now_ms);

  // Called for each encoder rotation step while in music mode.
  // direction: -1 for left (volume down), +1 for right (volume up).
  // Returns the new volume percentage.
  std::uint8_t handle_encoder_step(std::int8_t direction);

  // Called when S1-S8 is pressed while in music mode.
  // First press starts playing from song 0. Subsequent presses advance
  // to the next song. Wraps around after the last song.
  // Returns the new song index (or -1 if not active).
  std::size_t handle_key_press(ai_keyboard::InputId key);

  bool active() const { return state_ != MusicModeState::Inactive; }
  MusicModeState state() const { return state_; }
  bool is_playing() const { return state_ == MusicModeState::Playing; }
  bool is_paused() const { return state_ == MusicModeState::Paused; }
  std::uint8_t volume_percent() const { return volume_; }
  std::size_t current_song_index() const { return song_index_; }

  void set_song_count(std::size_t count) { song_count_ = count; }
  std::size_t song_count() const { return song_count_; }

 private:
  MusicModeState state_ = MusicModeState::Inactive;
  std::uint8_t volume_ = kDefaultVolumePercent;
  std::size_t song_index_ = 0;
  std::size_t song_count_ = 0;
};

}  // namespace easy_input
