#include "music_player/audio_reactive_led.h"

#include <algorithm>
#include <cmath>

namespace easy_input {

namespace {

constexpr float kPi = 3.14159265358979323846f;

}  // namespace

void AudioReactiveLED::activate(std::uint32_t now_ms) {
  active_ = true;
  phase_ms_ = 0;
  last_frame_ms_ = now_ms;
  smoothed_rms_ = 0;
  hue_ = 0;
  last_beat_ms_ = 0;
  beat_detected_ = false;
}

void AudioReactiveLED::deactivate() {
  active_ = false;
  beat_detected_ = false;
}

bool AudioReactiveLED::update(std::uint32_t now_ms,
                               std::uint16_t rms,
                               std::uint8_t volume_percent) {
  if (!active_) {
    return false;
  }

  // Frame rate limiting
  if (now_ms - last_frame_ms_ < kFrameIntervalMs) {
    return false;
  }
  const auto elapsed = now_ms - last_frame_ms_;
  last_frame_ms_ = now_ms;

  // Advance breathing phase
  phase_ms_ = (phase_ms_ + elapsed) % kBreathPeriodMs;

  // Smooth RMS with exponential moving average (alpha = 1/8)
  smoothed_rms_ = static_cast<std::uint16_t>(
    (smoothed_rms_ * 7U + rms) / 8U);

  volume_percent_ = volume_percent;

  // Rotate hue slowly (full cycle in ~8 seconds at 20fps)
  // Each frame: hue advances by 1 (0-255 wraps, ≈ 360°/256 per frame)
  hue_ = static_cast<std::uint8_t>(hue_ + 1U);

  // Beat detection: RMS spike above 2x moving average, min interval 200ms
  beat_detected_ = false;
  if (rms > (smoothed_rms_ * 2U) &&
      (now_ms - last_beat_ms_) > kMinBeatIntervalMs) {
    last_beat_ms_ = now_ms;
    beat_detected_ = true;
  }

  return true;
}

void AudioReactiveLED::render(std::array<MusicRgb, kLedCount>& leds) const {
  // Breathing: 0.0-1.0 sine wave
  const float breath =
    0.5f + 0.5f * sinf(2.0f * kPi *
                       static_cast<float>(phase_ms_) /
                       static_cast<float>(kBreathPeriodMs));

  // RMS factor: 0.0-1.0
  const float rms_factor =
    static_cast<float>(smoothed_rms_) / static_cast<float>(kMaxRms);

  // Volume factor: 0.0-1.0
  const float vol_factor =
    static_cast<float>(volume_percent_) / 100.0f;

  // Combined brightness: floor from volume, amplitude from breath*rms
  // Clamp max to keep LED current reasonable
  float brightness = (0.3f + 0.7f * breath) * (0.3f + 0.7f * rms_factor) * vol_factor;
  brightness = std::min(brightness, 0.25f);  // Hardware safety cap

  for (std::size_t i = 0; i < kLedCount; ++i) {
    // Each LED is offset 30° on the hue wheel (30/360 * 256 ≈ 21)
    const std::uint8_t pixel_hue =
      static_cast<std::uint8_t>(hue_ + i * 21U);
    const float h = static_cast<float>(pixel_hue) / 255.0f;
    leds[i] = hsv_to_rgb(h, 0.7f, brightness);
  }

  // Beat flash: center LED (index 2) goes white briefly
  if (beat_detected_) {
    leds[2] = {60, 60, 60};
  }
}

MusicRgb AudioReactiveLED::hsv_to_rgb(float h, float s, float v) {
  // Standard HSV to RGB conversion
  // h: 0.0-1.0, s: 0.0-1.0, v: 0.0-1.0
  if (s <= 0.0f) {
    const auto gray = static_cast<std::uint8_t>(v * 255.0f);
    return {gray, gray, gray};
  }

  h = h - std::floor(h);  // Wrap to [0, 1)
  const float c = v * s;
  const float x = c * (1.0f - std::fabs(std::fmod(h * 6.0f, 2.0f) - 1.0f));
  const float m = v - c;

  float r = 0, g = 0, b = 0;
  const int sector = static_cast<int>(h * 6.0f);
  switch (sector) {
    case 0: r = c; g = x; b = 0; break;
    case 1: r = x; g = c; b = 0; break;
    case 2: r = 0; g = c; b = x; break;
    case 3: r = 0; g = x; b = c; break;
    case 4: r = x; g = 0; b = c; break;
    default: r = c; g = 0; b = x; break;
  }

  return {
    static_cast<std::uint8_t>((r + m) * 255.0f),
    static_cast<std::uint8_t>((g + m) * 255.0f),
    static_cast<std::uint8_t>((b + m) * 255.0f),
  };
}

}  // namespace easy_input
