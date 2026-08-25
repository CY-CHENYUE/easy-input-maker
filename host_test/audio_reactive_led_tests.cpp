#include <cassert>
#include <cstdint>
#include <cmath>

#include "music_player/audio_reactive_led.h"

namespace {

void activate_sets_active_flag() {
  easy_input::AudioReactiveLED led;
  assert(!led.active());

  led.activate(0);
  assert(led.active());
}

void deactivate_clears_active_flag() {
  easy_input::AudioReactiveLED led;
  led.activate(0);
  assert(led.active());

  led.deactivate();
  assert(!led.active());
}

void update_returns_false_before_frame_interval() {
  easy_input::AudioReactiveLED led;
  led.activate(0);

  // First update at time 0 should return false (last_frame_ms_ = 0, but
  // now - last = 0 < kFrameIntervalMs). Actually, with last_frame_ms_ = 0
  // and now_ms = 0, elapsed = 0 < 50, so false.
  bool ready = led.update(0, 0, 50);
  assert(!ready);
}

void update_returns_true_after_frame_interval() {
  easy_input::AudioReactiveLED led;
  led.activate(0);

  // Wait >50ms
  bool ready = led.update(51, 100, 50);
  assert(ready);
}

void update_returns_false_when_inactive() {
  easy_input::AudioReactiveLED led;
  // Not activated
  bool ready = led.update(100, 500, 50);
  assert(!ready);
}

void render_produces_nonzero_output() {
  easy_input::AudioReactiveLED led;
  led.activate(0);

  // Advance enough frames to build up RMS
  std::uint32_t t = 51;
  for (int i = 0; i < 10; ++i) {
    led.update(t, 800, 50);
    t += 51;
  }

  std::array<easy_input::MusicRgb, easy_input::AudioReactiveLED::kLedCount> leds{};
  led.render(leds);

  // At least some LEDs should be non-zero (volume=50%, high RMS, breathing > 0)
  bool any_nonzero = false;
  for (const auto& rgb : leds) {
    if (rgb.red > 0 || rgb.green > 0 || rgb.blue > 0) {
      any_nonzero = true;
      break;
    }
  }
  assert(any_nonzero);
}

void render_all_black_at_zero_volume() {
  easy_input::AudioReactiveLED led;
  led.activate(0);

  // Advance with zero volume
  led.update(51, 0, 0);

  std::array<easy_input::MusicRgb, easy_input::AudioReactiveLED::kLedCount> leds{
      {{255, 255, 255}, {255, 255, 255}, {255, 255, 255},
       {255, 255, 255}, {255, 255, 255}}};
  led.render(leds);

  // With volume=0, brightness factor is 0, so all LEDs should be black
  // (unless beat_detected_ fires, but RMS=0 won't trigger a beat)
  for (const auto& rgb : leds) {
    assert(rgb.red == 0);
    assert(rgb.green == 0);
    assert(rgb.blue == 0);
  }
}

void beat_detected_on_rms_spike() {
  easy_input::AudioReactiveLED led;
  led.activate(0);

  // Feed low RMS to establish baseline
  std::uint32_t t = 51;
  for (int i = 0; i < 20; ++i) {
    led.update(t, 50, 50);
    t += 51;
  }
  assert(!led.beat_detected());

  // Sudden spike: RMS > 2x smoothed average
  led.update(t, 500, 50);
  assert(led.beat_detected());
}

void beat_not_detected_within_min_interval() {
  easy_input::AudioReactiveLED led;
  led.activate(0);

  // Establish baseline and trigger first beat
  std::uint32_t t = 51;
  for (int i = 0; i < 20; ++i) {
    led.update(t, 50, 50);
    t += 51;
  }
  led.update(t, 500, 50);
  assert(led.beat_detected());

  // Immediately spike again — should not trigger (min interval 200ms)
  t += 51;  // Only 51ms later
  led.update(t, 500, 50);
  // beat_detected_ is set by the update call, but the min interval should
  // prevent a new beat. However, beat_detected_ from previous frame may
  // still be true — check that update doesn't re-trigger.
  // Note: beat_detected_ is set per-frame by update(), so the previous
  // frame's beat should still be visible.
  // The key point: update should NOT set a new beat. So if we check
  // after the second update, beat_detected_ should reflect only the
  // current frame's result.
  assert(!led.beat_detected());  // No new beat within 200ms
}

void hue_rotates_over_frames() {
  easy_input::AudioReactiveLED led;
  led.activate(0);

  // Render frame 1
  led.update(51, 0, 50);
  std::array<easy_input::MusicRgb, easy_input::AudioReactiveLED::kLedCount> leds1{};
  led.render(leds1);

  // Render frame 2 (hue should have advanced by 1)
  led.update(102, 0, 50);
  std::array<easy_input::MusicRgb, easy_input::AudioReactiveLED::kLedCount> leds2{};
  led.render(leds2);

  // With zero volume, all will be black. Test with volume > 0.
  led.activate(0);
  led.update(51, 200, 50);
  std::array<easy_input::MusicRgb, easy_input::AudioReactiveLED::kLedCount> leds_a{};
  led.render(leds_a);

  led.update(102, 200, 50);
  std::array<easy_input::MusicRgb, easy_input::AudioReactiveLED::kLedCount> leds_b{};
  led.render(leds_b);

  // The hue should differ between frames (at least one LED color changes)
  bool any_change = false;
  for (std::size_t i = 0; i < easy_input::AudioReactiveLED::kLedCount; ++i) {
    if (leds_a[i].red != leds_b[i].red ||
        leds_a[i].green != leds_b[i].green ||
        leds_a[i].blue != leds_b[i].blue) {
      any_change = true;
      break;
    }
  }
  assert(any_change);
}

void five_leds_output() {
  easy_input::AudioReactiveLED led;
  led.activate(0);
  led.update(51, 300, 50);

  std::array<easy_input::MusicRgb, easy_input::AudioReactiveLED::kLedCount> leds{};
  led.render(leds);

  // Verify we got exactly kLedCount entries
  assert(leds.size() == easy_input::AudioReactiveLED::kLedCount);
  assert(easy_input::AudioReactiveLED::kLedCount == 5);
}

}  // namespace

int main() {
  activate_sets_active_flag();
  deactivate_clears_active_flag();
  update_returns_false_before_frame_interval();
  update_returns_true_after_frame_interval();
  update_returns_false_when_inactive();
  render_produces_nonzero_output();
  render_all_black_at_zero_volume();
  beat_detected_on_rms_spike();
  beat_not_detected_within_min_interval();
  hue_rotates_over_frames();
  five_leds_output();
  return 0;
}
