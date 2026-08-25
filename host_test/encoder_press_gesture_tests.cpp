#include <cassert>
#include <cstdint>

#include "keyboard/encoder_press_gesture.h"

namespace {

constexpr std::uint32_t kDoubleClickWindowMs = 350;
constexpr std::uint32_t kConfigHoldMs = 3000;

// --- Existing tests (updated for release(now_ms) API) ---

void short_press_remains_a_click() {
  ai_keyboard::EncoderPressGesture gesture;
  gesture.press(10U);
  // First release enters DoubleClickWindow (deferred click).
  const auto released = gesture.release(20U);
  assert(!released.dispatch_click);
  assert(!released.dispatch_double_click);
  assert(gesture.double_click_window_active());
  // Window expires → deferred click.
  assert(gesture.click_timeout_if_due(400U, kDoubleClickWindowMs));
  assert(!gesture.double_click_window_active());
}

void no_rotation_preserves_the_three_second_config_entry() {
  ai_keyboard::EncoderPressGesture gesture;
  gesture.press(0xFFFFFF00U);
  assert(!gesture.trigger_config_if_due(0x00000050U, 1000U, true));
  assert(gesture.trigger_config_if_due(0x00000320U, 1000U, true));
  assert(gesture.config_triggered());

  const auto released = gesture.release(0x00000330U);
  assert(!released.dispatch_click);
  assert(released.ignored_after_config);
}

void sampled_time_has_an_exact_three_second_boundary() {
  ai_keyboard::EncoderPressGesture before_deadline;
  before_deadline.press(100U);
  assert(!before_deadline.trigger_config_if_due(3099U, kConfigHoldMs, true));
  // Before deadline: release enters double-click window, then timeout fires.
  const auto before_release = before_deadline.release(3050U);
  assert(!before_release.dispatch_click);
  assert(before_deadline.double_click_window_active());
  assert(before_deadline.click_timeout_if_due(3500U, kDoubleClickWindowMs));
  assert(!before_deadline.double_click_window_active());

  ai_keyboard::EncoderPressGesture at_deadline;
  at_deadline.press(100U);
  assert(at_deadline.trigger_config_if_due(3100U, kConfigHoldMs, true));

  ai_keyboard::EncoderPressGesture after_deadline;
  after_deadline.press(100U);
  assert(after_deadline.trigger_config_if_due(3101U, kConfigHoldMs, true));
}

// --- New double-click tests ---

void double_click_within_window() {
  ai_keyboard::EncoderPressGesture gesture;
  // First press
  gesture.press(100U);
  // First release — enters double-click window
  const auto first_release = gesture.release(150U);
  assert(!first_release.dispatch_click);
  assert(!first_release.dispatch_double_click);
  assert(gesture.double_click_window_active());
  // Second press within window
  gesture.press(300U);
  assert(gesture.pending());
  assert(!gesture.double_click_window_active());
  // Second release — produces double-click
  const auto second_release = gesture.release(350U);
  assert(!second_release.dispatch_click);
  assert(second_release.dispatch_double_click);
  assert(!gesture.double_click_window_active());
}

void double_click_at_window_boundary() {
  ai_keyboard::EncoderPressGesture gesture;
  gesture.press(0U);
  const auto first_release = gesture.release(10U);
  assert(!first_release.dispatch_click);
  assert(gesture.double_click_window_active());

  // Just before window expires — second press still counts
  gesture.press(359U);
  const auto second_release = gesture.release(365U);
  assert(second_release.dispatch_double_click);
}

void single_click_when_window_expires() {
  ai_keyboard::EncoderPressGesture gesture;
  gesture.press(100U);
  const auto first_release = gesture.release(150U);
  assert(!first_release.dispatch_click);
  assert(gesture.double_click_window_active());

  // Window not yet expired
  assert(!gesture.click_timeout_if_due(499U, kDoubleClickWindowMs));
  assert(gesture.double_click_window_active());

  // Window expires exactly at boundary
  assert(gesture.click_timeout_if_due(500U, kDoubleClickWindowMs));
  assert(!gesture.double_click_window_active());
}

void long_hold_during_second_press_still_triggers_config() {
  ai_keyboard::EncoderPressGesture gesture;
  // First press and release (fast click)
  gesture.press(0U);
  gesture.release(50U);
  assert(gesture.double_click_window_active());

  // Second press
  gesture.press(100U);
  assert(!gesture.double_click_window_active());

  // Hold past config deadline
  assert(!gesture.trigger_config_if_due(3099U, kConfigHoldMs, true));
  assert(gesture.trigger_config_if_due(3100U, kConfigHoldMs, true));
  assert(gesture.config_triggered());

  // Release after config
  const auto release = gesture.release(3150U);
  assert(!release.dispatch_double_click);
  assert(release.ignored_after_config);
}

void reset_clears_double_click_window() {
  ai_keyboard::EncoderPressGesture gesture;
  gesture.press(0U);
  gesture.release(50U);
  assert(gesture.double_click_window_active());

  gesture.reset();
  assert(!gesture.double_click_window_active());
  assert(!gesture.pending());
}

void double_click_timeout_deadline_correct() {
  ai_keyboard::EncoderPressGesture gesture;
  gesture.press(100U);
  gesture.release(150U);

  std::uint32_t deadline = 0;
  assert(gesture.double_click_timeout_deadline(kDoubleClickWindowMs, &deadline));
  assert(deadline == 150U + kDoubleClickWindowMs);  // 500

  // No deadline when not in window
  gesture.reset();
  assert(!gesture.double_click_timeout_deadline(kDoubleClickWindowMs, &deadline));
}

void config_deadline_works_in_double_click_pending() {
  ai_keyboard::EncoderPressGesture gesture;
  gesture.press(0U);
  gesture.release(50U);  // Enter DoubleClickWindow
  gesture.press(100U);   // Enter DoubleClickPending

  std::uint32_t deadline = 0;
  assert(gesture.config_deadline(kConfigHoldMs, &deadline));
  assert(deadline == 100U + kConfigHoldMs);  // 3100
}

void idle_release_is_noop() {
  ai_keyboard::EncoderPressGesture gesture;
  const auto result = gesture.release(100U);
  assert(!result.dispatch_click);
  assert(!result.dispatch_double_click);
  assert(!result.ignored_after_config);
}

void pending_includes_double_click_pending() {
  ai_keyboard::EncoderPressGesture gesture;
  gesture.press(0U);
  gesture.release(50U);
  gesture.press(100U);
  assert(gesture.pending());
}

}  // namespace

int main() {
  short_press_remains_a_click();
  no_rotation_preserves_the_three_second_config_entry();
  sampled_time_has_an_exact_three_second_boundary();
  double_click_within_window();
  double_click_at_window_boundary();
  single_click_when_window_expires();
  long_hold_during_second_press_still_triggers_config();
  reset_clears_double_click_window();
  double_click_timeout_deadline_correct();
  config_deadline_works_in_double_click_pending();
  idle_release_is_noop();
  pending_includes_double_click_pending();
  return 0;
}
