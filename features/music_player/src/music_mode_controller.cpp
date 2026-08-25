#include "music_player/music_mode_controller.h"

#include <algorithm>

namespace easy_input {

bool MusicModeController::handle_encoder_double_click(std::uint32_t now_ms) {
  if (state_ == MusicModeState::Inactive) {
    // Enter music mode
    state_ = MusicModeState::Playing;
    volume_ = kDefaultVolumePercent;
    song_index_ = 0;
    return true;
  }
  // Exit music mode
  state_ = MusicModeState::Inactive;
  return true;
}

bool MusicModeController::handle_encoder_click(std::uint32_t now_ms) {
  if (state_ == MusicModeState::Playing) {
    state_ = MusicModeState::Paused;
    return true;
  }
  if (state_ == MusicModeState::Paused) {
    state_ = MusicModeState::Playing;
    return true;
  }
  return false;  // Inactive — no-op
}

std::uint8_t MusicModeController::handle_encoder_step(std::int8_t direction) {
  if (!active()) {
    return volume_;
  }
  if (direction < 0) {
    if (volume_ >= kVolumeStepPercent) {
      volume_ -= kVolumeStepPercent;
    } else {
      volume_ = kMinVolumePercent;
    }
  } else if (direction > 0) {
    if (volume_ <= kMaxVolumePercent - kVolumeStepPercent) {
      volume_ += kVolumeStepPercent;
    } else {
      volume_ = kMaxVolumePercent;
    }
  }
  return volume_;
}

std::size_t MusicModeController::handle_key_press(ai_keyboard::InputId key) {
  if (!active()) {
    return static_cast<std::size_t>(-1);
  }
  // Any S1-S8 key advances to the next song.
  // If not yet playing (e.g. was paused), resume playing.
  if (song_count_ > 0) {
    song_index_ = (song_index_ + 1) % song_count_;
  }
  state_ = MusicModeState::Playing;
  return song_index_;
}

}  // namespace easy_input
