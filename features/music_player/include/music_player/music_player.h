#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "driver/i2s_std.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "music_player/opus_song_decoder.h"

namespace easy_input {

// Embedded song entry — points to flash-embedded Ogg Opus data.
struct MusicSongEntry {
  const std::uint8_t* encoded_data;
  std::size_t encoded_size;
  const char* name;
};

// MusicPlayer is a continuous-playback engine for the music mode feature.
//
// Unlike SpeakerOutput's single-shot fire-and-forget model, MusicPlayer owns
// a dedicated worker task that continuously decodes Opus frames and writes
// them to I2S. It supports pause/resume, volume scaling, and song switching.
//
// The worker task runs independently of the main loop. The main loop calls
// poll() to check state transitions and feed RMS data to AudioReactiveLED.
//
// Thread-safety: state changes (play/pause/resume/stop/set_volume) are posted
// through atomic flags and consumed by the worker on its next frame boundary.
// The worker never blocks indefinitely — it checks the pause flag between
// frames and sleeps with a notification timeout.
//
// I2S: MusicPlayer creates its own I2S TX channel on I2S_NUM_1 at 48 kHz.
// This is separate from SpeakerOutput's 48 kHz channel. The two never run
// simultaneously because the AudioIoArbiter and app_main's event interception
// prevent concurrent speaker use.
class MusicPlayer {
 public:
  // Opus internally decodes at 48 kHz regardless of OpusHead input_rate.
  // This matches the verified speaker_opus_probe path.
  static constexpr std::uint32_t kMusicSampleRate = 48000;
  static constexpr std::uint32_t kMusicFrameMs = 20;
  static constexpr std::size_t kMusicSamplesPerFrame =
      kMusicSampleRate * kMusicFrameMs / 1000;  // 960
  static constexpr std::size_t kPcmBufferSize =
      kMusicSamplesPerFrame * sizeof(std::int16_t);  // 1920 bytes
  static constexpr std::uint8_t kDefaultVolumePercent = 70;
  static constexpr std::uint32_t kWorkerStackBytes = 20 * 1024;
  static constexpr std::uint32_t kWriteTimeoutMs = 100;

  // Worker command flags (atomic, set by main task, read by worker)
  enum class WorkerCmd : std::uint8_t {
    Idle = 0,
    Play = 1,
    Pause = 2,
    Stop = 3,
  };

  // Outcome of decoding+writing one frame (used to distinguish natural song
  // end from a decode error that forces skipping to the next song).
  enum class DecodeWriteOutcome : std::uint8_t {
    Ok = 0,
    DecodeEnd = 1,
    DecodeFailed = 2,
  };

  MusicPlayer() = default;
  ~MusicPlayer();

  MusicPlayer(const MusicPlayer&) = delete;
  MusicPlayer& operator=(const MusicPlayer&) = delete;

  // Creates the worker task. The I2S TX channel is NOT opened here — it is
  // opened lazily by the worker on the first Play command (see open_i2s()),
  // so calling begin() never blocks waiting for SpeakerOutput to release I2S1.
  // Must be called once before any play/pause/resume/stop.
  esp_err_t begin();

  // Releases all resources (I2S channel, worker task).
  void shutdown();

  // Starts playing the song at the given index.
  // If already playing, switches to the new song immediately.
  bool play(std::size_t song_index);

  // Pauses playback. The worker enters a wait state and does not write I2S.
  bool pause();

  // Resumes playback from where it was paused.
  bool resume();

  // Stops playback and resets the decoder. Called when exiting music mode.
  void stop();

  // Sets the volume (0-100%). Applied on the next decoded frame.
  void set_volume(std::uint8_t percent);

  // Called from the main loop to update state and retrieve RMS.
  // Returns true if the player is actively playing.
  bool poll(std::uint32_t now_ms);

  // State queries
  bool is_playing() const;
  bool is_paused() const;
  bool is_idle() const;
  std::size_t current_song() const;
  std::uint8_t volume() const;

  // RMS of the last decoded frame (0-1000), for AudioReactiveLED
  std::uint16_t last_rms() const;

  // Diagnostic error counters (for LED error indication since no CDC serial)
  // cumulative_* are lifetime totals for logging; consecutive_* reset on
  // success and are used by the LED diagnostic so a single transient failure
  // at song start doesn't lock the LED red forever.
  std::uint32_t decode_fail_count() const {
    return decode_fail_count_.load(std::memory_order_relaxed);
  }
  std::uint32_t i2s_write_fail_count() const {
    return i2s_write_fail_count_.load(std::memory_order_relaxed);
  }
  std::uint32_t consecutive_decode_fails() const {
    return consecutive_decode_fails_.load(std::memory_order_relaxed);
  }
  std::uint32_t consecutive_i2s_fails() const {
    return consecutive_i2s_fails_.load(std::memory_order_relaxed);
  }
  std::int32_t last_decode_error() const {
    return last_decode_error_.load(std::memory_order_relaxed);
  }
  bool i2s_enabled() const {
    return i2s_enabled_.load(std::memory_order_relaxed);
  }
  bool pcm_started() const {
    return pcm_started_.load(std::memory_order_acquire);
  }
  std::int32_t last_i2s_error() const {
    return last_i2s_error_.load(std::memory_order_relaxed);
  }

  // Sets the song table. Must be called before play().
  void set_songs(const MusicSongEntry* songs, std::size_t count);

 private:
  static void worker_entry(void* context);
  void worker_loop();
  DecodeWriteOutcome decode_and_write_frame();
  void apply_volume(std::int16_t* samples, std::size_t count);
  std::uint16_t compute_rms(const std::int16_t* samples, std::size_t count) const;

  // I2S channel lifecycle — owned by the worker task. The channel is opened
  // lazily (on the first Play command) and closed when playback stops or the
  // worker exits, so it never conflicts with SpeakerOutput's I2S1 ownership:
  // if SpeakerOutput still holds I2S1, open_i2s() fails and is retried later
  // without blocking the main loop or lighting a failure LED.
  bool open_i2s();
  void close_i2s();

  // I2S
  i2s_chan_handle_t tx_channel_ = nullptr;
  std::atomic<bool> i2s_enabled_{false};
  std::atomic<std::int32_t> last_i2s_error_{0};

  // Worker
  TaskHandle_t worker_task_ = nullptr;
  std::atomic<WorkerCmd> worker_cmd_{WorkerCmd::Idle};
  std::atomic<bool> worker_running_{false};
  std::atomic<bool> worker_exited_{false};
  std::atomic<std::size_t> requested_song_{0};
  std::atomic<std::uint8_t> volume_{kDefaultVolumePercent};

  // State (read by main task via poll)
  std::atomic<bool> playing_{false};
  std::atomic<bool> paused_{false};
  std::atomic<bool> pcm_started_{false};
  std::atomic<std::size_t> current_song_{0};
  std::atomic<std::uint16_t> last_rms_{0};

  // Diagnostic counters — cumulative for logging, consecutive for LED
  std::atomic<std::uint32_t> decode_fail_count_{0};
  std::atomic<std::uint32_t> i2s_write_fail_count_{0};
  std::atomic<std::uint32_t> consecutive_decode_fails_{0};
  std::atomic<std::uint32_t> consecutive_i2s_fails_{0};
  std::atomic<std::int32_t> last_decode_error_{0};
  std::atomic<std::uint64_t> frame_count_{0};  // cumulative decoded frames written
  std::atomic<std::uint64_t> dma_sent_count_{0};  // cumulative on_sent DMA callbacks

  // I2S event callback (on_sent). Runs in ISR context.
  static bool handle_i2s_on_sent(i2s_chan_handle_t handle,
                                 i2s_event_data_t* event, void* user_data);
  // Logs channel info (is_enabled, clocks, dma buf size) — for diagnosis.
  void log_channel_info();

  // Song table (set once, before playback)
  const MusicSongEntry* songs_ = nullptr;
  std::size_t song_count_ = 0;

  // Decoder (owned by worker task)
  OpusSongDecoder decoder_;
};

}  // namespace easy_input
