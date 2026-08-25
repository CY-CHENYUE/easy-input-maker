#pragma once

#include <cstdint>

namespace ai_keyboard {

enum class EncoderPressGesturePhase : std::uint8_t {
  Idle,
  Pending,
  ConfigTriggered,
  // First release within the double-click window; waiting for a second
  // press to classify the sequence as a double-click instead of a click.
  DoubleClickWindow,
  // Second press detected within the window; release will produce a
  // double-click instead of a plain click.
  DoubleClickPending,
};

struct EncoderPressReleaseResult {
  bool dispatch_click = false;
  bool dispatch_double_click = false;
  bool ignored_after_config = false;
};

// Classifies one physical encoder-press lifetime without knowing anything
// about USB, BLE or the target application. A normal release remains a click;
// only the existing three-second hold consumes it for system configuration.
// A second press within double_click_window_ms of the first release upgrades
// the sequence to a double-click.
class EncoderPressGesture {
 public:
  void press(std::uint32_t now_ms);

  // Transitions Pending -> ConfigTriggered exactly once when the physical
  // switch remains pressed through the hold deadline. Also enforces the
  // hold deadline while in DoubleClickPending so a long second press still
  // enters configuration mode instead of producing a double-click.
  bool trigger_config_if_due(std::uint32_t now_ms,
                             std::uint32_t hold_ms,
                             bool physically_pressed);

  // Transitions DoubleClickWindow -> Idle when the window expires without a
  // second press, producing a plain click. Returns true if a terminal event
  // was produced (caller should dispatch it). Must be called every poll cycle
  // while the gesture is in DoubleClickWindow.
  bool click_timeout_if_due(std::uint32_t now_ms,
                            std::uint32_t double_click_window_ms);

  // Records the release timestamp and classifies the gesture. A first
  // release enters DoubleClickWindow (deferred click). A second release
  // produces dispatch_double_click. ConfigTriggered produces ignored.
  EncoderPressReleaseResult release(std::uint32_t now_ms);
  void reset();

  EncoderPressGesturePhase phase() const;
  bool pending() const;
  bool config_triggered() const;
  bool double_click_window_active() const;
  bool config_deadline(std::uint32_t hold_ms,
                        std::uint32_t* deadline_ms) const;
  // Returns the deadline at which the double-click window expires and a
  // deferred click should be dispatched. Only valid while
  // double_click_window_active() is true.
  bool double_click_timeout_deadline(std::uint32_t double_click_window_ms,
                                      std::uint32_t* deadline_ms) const;

 private:
  EncoderPressGesturePhase phase_ = EncoderPressGesturePhase::Idle;
  std::uint32_t down_ms_ = 0;
  std::uint32_t release_ms_ = 0;
};

}  // namespace ai_keyboard
