#include "keyboard/encoder_press_gesture.h"

namespace ai_keyboard {

void EncoderPressGesture::press(std::uint32_t now_ms) {
  if (phase_ == EncoderPressGesturePhase::DoubleClickWindow) {
    // Second press within the window upgrades to a pending double-click.
    phase_ = EncoderPressGesturePhase::DoubleClickPending;
    down_ms_ = now_ms;
    return;
  }
  phase_ = EncoderPressGesturePhase::Pending;
  down_ms_ = now_ms;
}

bool EncoderPressGesture::trigger_config_if_due(
    std::uint32_t now_ms,
    std::uint32_t hold_ms,
    bool physically_pressed) {
  if (!physically_pressed) {
    return false;
  }
  // Apply the hold deadline to both Pending (first press) and
  // DoubleClickPending (second press) so a long hold always wins over a
  // double-click classification.
  if (phase_ != EncoderPressGesturePhase::Pending &&
      phase_ != EncoderPressGesturePhase::DoubleClickPending) {
    return false;
  }
  if (static_cast<std::uint32_t>(now_ms - down_ms_) < hold_ms) {
    return false;
  }
  phase_ = EncoderPressGesturePhase::ConfigTriggered;
  return true;
}

bool EncoderPressGesture::click_timeout_if_due(
    std::uint32_t now_ms,
    std::uint32_t double_click_window_ms) {
  if (phase_ != EncoderPressGesturePhase::DoubleClickWindow) {
    return false;
  }
  if (static_cast<std::uint32_t>(now_ms - release_ms_) < double_click_window_ms) {
    return false;
  }
  // Window expired without a second press — downgrade to a plain click.
  reset();
  return true;
}

EncoderPressReleaseResult EncoderPressGesture::release(std::uint32_t now_ms) {
  EncoderPressReleaseResult result;
  switch (phase_) {
    case EncoderPressGesturePhase::Pending:
      // First release — enter the double-click window. The actual click
      // is deferred until either the window expires (click_timeout_if_due
      // returns true) or a second press upgrades the gesture.
      phase_ = EncoderPressGesturePhase::DoubleClickWindow;
      release_ms_ = now_ms;
      break;
    case EncoderPressGesturePhase::DoubleClickPending:
      result.dispatch_double_click = true;
      reset();
      break;
    case EncoderPressGesturePhase::ConfigTriggered:
      result.ignored_after_config = true;
      reset();
      break;
    case EncoderPressGesturePhase::Idle:
      break;
    case EncoderPressGesturePhase::DoubleClickWindow:
      // Spurious release without a preceding press in this state.
      break;
  }
  return result;
}

void EncoderPressGesture::reset() {
  phase_ = EncoderPressGesturePhase::Idle;
  down_ms_ = 0;
  release_ms_ = 0;
}

EncoderPressGesturePhase EncoderPressGesture::phase() const {
  return phase_;
}

bool EncoderPressGesture::pending() const {
  return phase_ == EncoderPressGesturePhase::Pending ||
         phase_ == EncoderPressGesturePhase::DoubleClickPending;
}

bool EncoderPressGesture::config_triggered() const {
  return phase_ == EncoderPressGesturePhase::ConfigTriggered;
}

bool EncoderPressGesture::double_click_window_active() const {
  return phase_ == EncoderPressGesturePhase::DoubleClickWindow;
}

bool EncoderPressGesture::config_deadline(
    std::uint32_t hold_ms,
    std::uint32_t* deadline_ms) const {
  if (phase_ != EncoderPressGesturePhase::Pending &&
      phase_ != EncoderPressGesturePhase::DoubleClickPending) {
    return false;
  }
  if (deadline_ms == nullptr) {
    return false;
  }
  *deadline_ms = down_ms_ + hold_ms;
  return true;
}

bool EncoderPressGesture::double_click_timeout_deadline(
    std::uint32_t double_click_window_ms,
    std::uint32_t* deadline_ms) const {
  if (phase_ != EncoderPressGesturePhase::DoubleClickWindow) {
    return false;
  }
  if (deadline_ms == nullptr) {
    return false;
  }
  *deadline_ms = release_ms_ + double_click_window_ms;
  return true;
}

}  // namespace ai_keyboard
