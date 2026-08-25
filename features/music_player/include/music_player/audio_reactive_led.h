#pragma once

#include <array>
#include <cstdint>

namespace easy_input {

struct MusicRgb {
  std::uint8_t red = 0;
  std::uint8_t green = 0;
  std::uint8_t blue = 0;
};

// Audio-reactive LED effect controller for music mode.
// Computes per-frame LED colors based on RMS level and volume percentage.
// The caller is responsible for flushing the colors to the physical LED strip.
//
// Effect: 5 LEDs (D1-D5) show a multi-color breathing pattern where:
// - Base brightness follows a 2-second sine wave (breathing)
// - Amplitude is modulated by smoothed RMS (audio loudness)
// - Base brightness floor is proportional to volume
// - Hue rotates slowly around the color wheel, with adjacent LEDs offset 30°
// - On detected beats, center LED (D3) briefly flashes white
class AudioReactiveLED {
 public:
  static constexpr std::size_t kLedCount = 5;
  static constexpr std::uint32_t kFrameIntervalMs = 50;  // 20 fps
  static constexpr std::uint32_t kBreathPeriodMs = 2000;
  static constexpr std::uint16_t kMaxRms = 1000;
  static constexpr std::uint32_t kMinBeatIntervalMs = 200;

  void activate(std::uint32_t now_ms);
  void deactivate();

  // Advance the effect by one frame. Returns true if a new frame is ready
  // (based on frame interval). Caller should call render() when true.
  bool update(std::uint32_t now_ms,
              std::uint16_t rms,
              std::uint8_t volume_percent);

  // Render current state into the output LED array.
  void render(std::array<MusicRgb, kLedCount>& leds) const;

  bool active() const { return active_; }
  bool beat_detected() const { return beat_detected_; }

 private:
  static MusicRgb hsv_to_rgb(float h, float s, float v);

  bool active_ = false;
  std::uint32_t phase_ms_ = 0;       // Accumulated time for breathing phase
  std::uint32_t last_frame_ms_ = 0;  // Last frame timestamp
  std::uint16_t smoothed_rms_ = 0;    // Exponential moving average RMS
  std::uint8_t volume_percent_ = 0;  // Current volume (for brightness floor)
  std::uint8_t hue_ = 0;             // Rotating hue base (0-255 ≈ 0-360°)
  std::uint32_t last_beat_ms_ = 0;   // Last beat detection timestamp
  bool beat_detected_ = false;        // Beat flag for current frame
};

}  // namespace easy_input
