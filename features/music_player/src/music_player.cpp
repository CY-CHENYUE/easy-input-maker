#include "music_player/music_player.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"

#include "keyboard/board_pins.h"

namespace easy_input {

namespace {

const char* const kTag = "music_player";

// I2S pins — reuse the same pins as SpeakerOutput (I2S1, speaker path)
constexpr i2s_port_t kI2sPort = I2S_NUM_1;
constexpr std::uint32_t kI2sSampleRate = MusicPlayer::kMusicSampleRate;
// A decoder error must yield to the lower-priority application task. Without
// this backoff, repeatedly skipping malformed songs can starve the main loop
// and trigger the task watchdog.
constexpr std::uint32_t kDecodeFailureBackoffMs = 20U;

// Volume scale lookup table: 21 steps (0% to 100% in 5% increments)
// Values are Q8 fixed-point (0-256), applied as (sample * scale) >> 8
constexpr std::uint16_t kVolumeScale[21] = {
    0,    3,    6,    10,   14,   19,   25,   31,   38,   46,   54,
    63,   73,   83,   94,   106,  119,  133,  148,  164,  181,
};

std::uint16_t volume_to_scale(std::uint8_t percent) {
  std::uint8_t step = (percent + 4) / 5;  // round to nearest 5%
  if (step > 20) step = 20;
  return kVolumeScale[step];
}

}  // namespace

MusicPlayer::~MusicPlayer() {
  shutdown();
}

bool MusicPlayer::handle_i2s_on_sent(i2s_chan_handle_t /*handle*/,
                                     i2s_event_data_t* /*event*/,
                                     void* user_data) {
  // Runs in ISR context. Only bump a counter — no logging here.
  MusicPlayer* self = static_cast<MusicPlayer*>(user_data);
  self->dma_sent_count_.fetch_add(1, std::memory_order_relaxed);
  return true;  // keep the DMA buffer owned by the driver (auto_clear handles it)
}

void MusicPlayer::log_channel_info() {
  if (tx_channel_ == nullptr) return;
  i2s_chan_info_t info{};
  const esp_err_t err = i2s_channel_get_info(tx_channel_, &info);
  if (err != ESP_OK) {
    ESP_LOGW(kTag, "i2s_channel_get_info failed: %s", esp_err_to_name(err));
    return;
  }
  // bclk for 48k mono 16bit Philips: 48k*16*2 = 1,536,000; mclk = 48k*256
  ESP_LOGI(kTag,
           "I2S info: id=%d enabled=%d total_dma_buf=%lu sclk=%lu mclk=%lu "
           "bclk=%lu",
           static_cast<int>(info.id), static_cast<int>(info.is_enabled),
           static_cast<unsigned long>(info.total_dma_buf_size),
           static_cast<unsigned long>(info.sclk_hz),
           static_cast<unsigned long>(info.mclk_hz),
           static_cast<unsigned long>(info.bclk_hz));
}

esp_err_t MusicPlayer::begin() {
  if (worker_task_ != nullptr) {
    return ESP_OK;
  }

  // Create worker task only. The I2S TX channel is opened lazily by the
  // worker on the first Play command (see open_i2s()): this removes the
  // hard dependency on SpeakerOutput having released I2S1 at the exact moment
  // music mode is entered. If the channel is temporarily unavailable, the
  // worker retries open_i2s() on the next frame instead of failing the whole
  // entry and showing a red LED.
  WorkerCmd initial_cmd = WorkerCmd::Idle;
  worker_cmd_.store(initial_cmd, std::memory_order_relaxed);

  worker_exited_.store(false, std::memory_order_relaxed);
  BaseType_t result = xTaskCreateWithCaps(
      worker_entry,
      "music_worker",
      kWorkerStackBytes,
      this,
      5,  // Continuous decode/write worker priority
      &worker_task_,
      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (result != pdPASS) {
    ESP_LOGE(kTag, "xTaskCreate failed");
    worker_task_ = nullptr;
    return ESP_FAIL;
  }

  ESP_LOGI(kTag,
           "MusicPlayer initialized: worker task stack=%luKB (I2S opened lazily)",
           static_cast<unsigned long>(kWorkerStackBytes / 1024));
  return ESP_OK;
}

bool MusicPlayer::open_i2s() {
  if (tx_channel_ != nullptr) {
    return true;
  }

  // Create I2S TX channel at 48 kHz (Opus always outputs 48kHz PCM)
  i2s_chan_config_t channel_config =
      I2S_CHANNEL_DEFAULT_CONFIG(kI2sPort, I2S_ROLE_MASTER);
  channel_config.dma_desc_num = 4;
  channel_config.dma_frame_num = kMusicSamplesPerFrame;
  channel_config.auto_clear_after_cb = true;

  esp_err_t err = i2s_new_channel(&channel_config, &tx_channel_, nullptr);
  if (err != ESP_OK) {
    last_i2s_error_.store(err, std::memory_order_relaxed);
    ESP_LOGE(kTag, "i2s_new_channel failed: %s", esp_err_to_name(err));
    return false;
  }

  i2s_std_config_t std_config = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kI2sSampleRate),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
          I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
      .gpio_cfg = {
          .mclk = I2S_GPIO_UNUSED,
          .bclk = static_cast<gpio_num_t>(ai_keyboard::kSpkI2sBclkPin),
          .ws = static_cast<gpio_num_t>(ai_keyboard::kSpkI2sWsPin),
          .dout = static_cast<gpio_num_t>(ai_keyboard::kSpkI2sDataOutPin),
          .din = I2S_GPIO_UNUSED,
          .invert_flags = {
              .mclk_inv = false,
              .bclk_inv = false,
              .ws_inv = false,
          },
      },
  };
  std_config.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;

  err = i2s_channel_init_std_mode(tx_channel_, &std_config);
  if (err != ESP_OK) {
    last_i2s_error_.store(err, std::memory_order_relaxed);
    ESP_LOGE(kTag, "i2s_channel_init_std_mode failed: %s",
             esp_err_to_name(err));
    i2s_del_channel(tx_channel_);
    tx_channel_ = nullptr;
    return false;
  }

  // Register on_sent DMA callback (must be done while state is READY, i.e.
  // before enable). It counts completed DMA transfers to confirm the I2S
  // engine is actually clocking data out — the critical distinction between
  // "software silent (DMA not running)" and "hardware silent (amp/GPIO)".
  i2s_event_callbacks_t cbs{};
  cbs.on_sent = handle_i2s_on_sent;
  err = i2s_channel_register_event_callback(tx_channel_, &cbs, this);
  if (err != ESP_OK) {
    ESP_LOGW(kTag, "i2s_channel_register_event_callback failed: %s",
             esp_err_to_name(err));
  }

  log_channel_info();

  // Preload zero-filled DMA buffers BEFORE enabling the channel. This matches
  // the verified SpeakerOutput path: i2s_channel_enable() starts the DMA engine
  // immediately, and if descriptors are empty the engine may underrun on the
  // very first frame, causing the MAX98357A to auto-mute. Preloading one
  // frame of zeros ensures the DAC sees valid (silent) data from the start,
  // then the first real PCM write takes over seamlessly.
  {
    std::int16_t zero_frame[kMusicSamplesPerFrame] = {};
    std::size_t bytes_loaded = 0;
    const std::size_t expected_bytes =
        kMusicSamplesPerFrame * sizeof(std::int16_t);
    err = i2s_channel_preload_data(tx_channel_, zero_frame,
                                   expected_bytes, &bytes_loaded);
    if (err != ESP_OK) {
      ESP_LOGW(kTag, "DMA preload failed: %s (continuing)",
               esp_err_to_name(err));
    } else if (bytes_loaded != expected_bytes) {
      ESP_LOGW(kTag, "DMA preload short: %u/%u bytes",
               static_cast<unsigned>(bytes_loaded),
               static_cast<unsigned>(expected_bytes));
    }
  }

  ESP_LOGI(kTag,
           "MusicPlayer I2S1 opened lazily: 48kHz mono dma_desc=%u dma_frame=%lu "
           "write_timeout=%ums volume=%u%%",
           static_cast<unsigned>(channel_config.dma_desc_num),
           static_cast<unsigned long>(channel_config.dma_frame_num),
           static_cast<unsigned long>(kWriteTimeoutMs),
           static_cast<unsigned>(volume_.load(std::memory_order_relaxed)));
  return true;
}

void MusicPlayer::close_i2s() {
  i2s_enabled_.store(false, std::memory_order_relaxed);
  if (tx_channel_ == nullptr) {
    return;
  }
  const esp_err_t disable_err = i2s_channel_disable(tx_channel_);
  if (disable_err != ESP_OK && disable_err != ESP_ERR_INVALID_STATE) {
    ESP_LOGW(kTag, "i2s_channel_disable (close) failed: %s",
             esp_err_to_name(disable_err));
  }
  const esp_err_t del_err = i2s_del_channel(tx_channel_);
  if (del_err != ESP_OK) {
    ESP_LOGW(kTag, "i2s_del_channel (close) failed: %s",
             esp_err_to_name(del_err));
  }
  tx_channel_ = nullptr;
}

void MusicPlayer::shutdown() {
  ESP_LOGI(kTag, "shutdown: begin (playing=%d paused=%d channel=%d)",
           static_cast<int>(playing_.load(std::memory_order_relaxed)),
           static_cast<int>(paused_.load(std::memory_order_relaxed)),
           static_cast<int>(tx_channel_ != nullptr));
  stop();

  if (worker_task_ != nullptr) {
    worker_running_.store(false, std::memory_order_relaxed);
    // Wake worker so it can exit
    xTaskNotifyGive(worker_task_);
    // A task created with explicit memory capabilities must be deleted with
    // vTaskDeleteWithCaps(). Wait until the worker has closed decoder/I2S and
    // suspended itself so the stack cannot still be executing on either core.
    for (int i = 0;
         i < 100 &&
         (!worker_exited_.load(std::memory_order_acquire) ||
          eTaskGetState(worker_task_) != eSuspended);
         ++i) {
      vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (eTaskGetState(worker_task_) != eSuspended) {
      ESP_LOGW(kTag, "worker task did not quiesce in 1000ms, suspending");
      vTaskSuspend(worker_task_);
    }
    vTaskDeleteWithCaps(worker_task_);
    worker_task_ = nullptr;
    worker_exited_.store(false, std::memory_order_relaxed);
  }

  close_i2s();
  pcm_started_.store(false, std::memory_order_release);
  ESP_LOGI(kTag, "shutdown complete");
}

void MusicPlayer::set_songs(const MusicSongEntry* songs, std::size_t count) {
  songs_ = songs;
  song_count_ = count;
}

bool MusicPlayer::play(std::size_t song_index) {
  // I2S is opened lazily by the worker on the first Play command (see
  // open_i2s()), so play() only requires the song table to be set.
  if (songs_ == nullptr || song_index >= song_count_) {
    ESP_LOGW(kTag, "play(%u) rejected: songs=%p song_count=%u",
             static_cast<unsigned>(song_index),
             static_cast<const void*>(songs_),
             static_cast<unsigned>(song_count_));
    return false;
  }

  requested_song_.store(song_index, std::memory_order_relaxed);
  consecutive_decode_fails_.store(0, std::memory_order_relaxed);
  consecutive_i2s_fails_.store(0, std::memory_order_relaxed);
  last_decode_error_.store(0, std::memory_order_relaxed);
  last_i2s_error_.store(0, std::memory_order_relaxed);
  pcm_started_.store(false, std::memory_order_release);
  worker_cmd_.store(WorkerCmd::Play, std::memory_order_release);
  playing_.store(true, std::memory_order_relaxed);
  paused_.store(false, std::memory_order_relaxed);
  ESP_LOGI(kTag, "play(%u) issued, notify worker", static_cast<unsigned>(song_index));

  // Wake the worker
  if (worker_task_ != nullptr) {
    xTaskNotifyGive(worker_task_);
  }
  return true;
}

bool MusicPlayer::pause() {
  if (!playing_.load(std::memory_order_relaxed)) {
    ESP_LOGW(kTag, "pause() ignored: not playing");
    return false;
  }
  worker_cmd_.store(WorkerCmd::Pause, std::memory_order_release);
  paused_.store(true, std::memory_order_relaxed);
  ESP_LOGI(kTag, "pause() issued");
  return true;
}

bool MusicPlayer::resume() {
  if (!paused_.load(std::memory_order_relaxed)) {
    ESP_LOGW(kTag, "resume() ignored: not paused");
    return false;
  }
  worker_cmd_.store(WorkerCmd::Play, std::memory_order_release);
  paused_.store(false, std::memory_order_relaxed);
  ESP_LOGI(kTag, "resume() issued, notify worker");
  if (worker_task_ != nullptr) {
    xTaskNotifyGive(worker_task_);
  }
  return true;
}

void MusicPlayer::stop() {
  worker_cmd_.store(WorkerCmd::Stop, std::memory_order_release);
  pcm_started_.store(false, std::memory_order_release);
  playing_.store(false, std::memory_order_relaxed);
  paused_.store(false, std::memory_order_relaxed);
  ESP_LOGI(kTag, "stop() issued, notify worker");
  if (worker_task_ != nullptr) {
    xTaskNotifyGive(worker_task_);
  }
}

void MusicPlayer::set_volume(std::uint8_t percent) {
  if (percent > 100) percent = 100;
  volume_.store(percent, std::memory_order_relaxed);
}

bool MusicPlayer::poll(std::uint32_t now_ms) {
  (void)now_ms;
  return playing_.load(std::memory_order_relaxed) &&
         !paused_.load(std::memory_order_relaxed);
}

bool MusicPlayer::is_playing() const {
  return playing_.load(std::memory_order_relaxed) &&
         !paused_.load(std::memory_order_relaxed);
}

bool MusicPlayer::is_paused() const {
  return paused_.load(std::memory_order_relaxed);
}

bool MusicPlayer::is_idle() const {
  return !playing_.load(std::memory_order_relaxed);
}

std::size_t MusicPlayer::current_song() const {
  return current_song_.load(std::memory_order_relaxed);
}

std::uint8_t MusicPlayer::volume() const {
  return volume_.load(std::memory_order_relaxed);
}

std::uint16_t MusicPlayer::last_rms() const {
  return last_rms_.load(std::memory_order_relaxed);
}

// === Worker task ===

void MusicPlayer::worker_entry(void* context) {
  static_cast<MusicPlayer*>(context)->worker_loop();
}

void MusicPlayer::worker_loop() {
  worker_running_.store(true, std::memory_order_relaxed);
  bool channel_enabled = false;
  std::uint32_t last_heartbeat_ms = 0;

  while (worker_running_.load(std::memory_order_relaxed)) {
    WorkerCmd cmd = worker_cmd_.load(std::memory_order_acquire);

    if (cmd == WorkerCmd::Idle || cmd == WorkerCmd::Pause) {
      // Wait for next command
      if (cmd == WorkerCmd::Pause && channel_enabled) {
        ESP_LOGI(kTag, "worker: pause -> disabling I2S channel");
        const esp_err_t d = i2s_channel_disable(tx_channel_);
        if (d != ESP_OK && d != ESP_ERR_INVALID_STATE) {
          ESP_LOGW(kTag, "i2s_channel_disable (pause) failed: %s",
                   esp_err_to_name(d));
        }
        channel_enabled = false;
        i2s_enabled_.store(false, std::memory_order_relaxed);
        ESP_LOGI(kTag, "worker: paused");
      }
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
      continue;
    }

    if (cmd == WorkerCmd::Stop) {
      ESP_LOGI(kTag, "worker: received Stop");
      // Close (disable + delete) the I2S channel so SpeakerOutput can reclaim
      // I2S1 immediately after music mode exits.
      close_i2s();
      channel_enabled = false;
      decoder_.close();
      worker_cmd_.store(WorkerCmd::Idle, std::memory_order_release);
      playing_.store(false, std::memory_order_relaxed);
      paused_.store(false, std::memory_order_relaxed);
      last_rms_.store(0, std::memory_order_relaxed);
      ESP_LOGI(kTag, "worker: stop processed, now idle");
      continue;
    }

    // cmd == Play
    std::size_t song_idx = requested_song_.load(std::memory_order_relaxed);

    // Lazily open the I2S TX channel. This runs in the worker task, so a
    // temporary conflict with SpeakerOutput (which may still own I2S1) only
    // delays this frame — we retry on the next loop iteration instead of
    // failing music-mode entry and showing a red LED.
    if (tx_channel_ == nullptr && !open_i2s()) {
      // Channel busy or creation failed — retry shortly, don't spin.
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }

    // Check if we need to (re)open the decoder for a different song
    if (current_song_.load(std::memory_order_relaxed) != song_idx ||
        !decoder_.ready()) {
      decoder_.close();
      const auto& song = songs_[song_idx];
      esp_err_t open_result = decoder_.open(song.encoded_data, song.encoded_size);
      if (open_result != ESP_OK) {
        const auto decode_error = decoder_.last_error_code() == 0
                                      ? static_cast<std::int32_t>(open_result)
                                      : decoder_.last_error_code();
        last_decode_error_.store(decode_error, std::memory_order_relaxed);
        decode_fail_count_.fetch_add(1, std::memory_order_relaxed);
        consecutive_decode_fails_.fetch_add(1, std::memory_order_relaxed);
        ESP_LOGE(kTag, "Failed to open song %u: %s",
                 static_cast<unsigned>(song_idx), esp_err_to_name(open_result));
        close_i2s();
        channel_enabled = false;
        worker_cmd_.store(WorkerCmd::Idle, std::memory_order_release);
        playing_.store(false, std::memory_order_relaxed);
        continue;
      }
      current_song_.store(song_idx, std::memory_order_relaxed);
      ESP_LOGI(kTag, "Playing song %u: %s (%u bytes)",
               static_cast<unsigned>(song_idx),
               song.name ? song.name : "?",
               static_cast<unsigned>(song.encoded_size));
    }

    // Enable I2S channel if not yet enabled
    if (!channel_enabled) {
      ESP_LOGI(kTag, "worker: enabling I2S channel (song %u)",
               static_cast<unsigned>(song_idx));
      esp_err_t enable_result = i2s_channel_enable(tx_channel_);
      if (enable_result == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(kTag, "i2s_channel_enable returned INVALID_STATE (already enabled?)");
      }
      if (enable_result != ESP_OK && enable_result != ESP_ERR_INVALID_STATE) {
        last_i2s_error_.store(enable_result, std::memory_order_relaxed);
        ESP_LOGE(kTag, "i2s_channel_enable failed: %s",
                 esp_err_to_name(enable_result));
        // Do NOT set channel_enabled — retry on next frame. Writing to a
        // channel that failed to enable can silently succeed (data goes
        // into DMA buffers) but the I2S clock never starts, so no sound
        // is produced. Retry enables until it works or we stop.
        continue;
      }
      channel_enabled = true;
      i2s_enabled_.store(true, std::memory_order_relaxed);
      last_i2s_error_.store(0, std::memory_order_relaxed);
      ESP_LOGI(kTag, "I2S channel enabled");
    }

    // Decode and write one frame
    DecodeWriteOutcome outcome = decode_and_write_frame();
    if (outcome != DecodeWriteOutcome::Ok) {
      // End of song or error — advance to next song
      std::size_t next = (song_idx + 1) % song_count_;
      if (outcome == DecodeWriteOutcome::DecodeEnd) {
        ESP_LOGI(kTag, "song %u ended naturally", static_cast<unsigned>(song_idx));
      } else {
        ESP_LOGW(kTag, "song %u skipped due to error, advancing to %u",
                 static_cast<unsigned>(song_idx), static_cast<unsigned>(next));
      }
      if (outcome == DecodeWriteOutcome::DecodeFailed &&
          consecutive_decode_fails_.load(std::memory_order_relaxed) >=
              song_count_) {
        // Every configured song failed without one successful PCM frame.
        // Stop retrying so codec teardown/reopen cannot form a crash loop.
        close_i2s();
        channel_enabled = false;
        decoder_.close();
        worker_cmd_.store(WorkerCmd::Idle, std::memory_order_release);
        playing_.store(false, std::memory_order_relaxed);
        paused_.store(false, std::memory_order_relaxed);
        last_rms_.store(0, std::memory_order_relaxed);
        ESP_LOGE(kTag, "all configured songs failed; worker stopped");
        vTaskDelay(pdMS_TO_TICKS(kDecodeFailureBackoffMs));
        continue;
      }
      if (next == song_idx) {
        // Only one song — loop it
        const esp_err_t reset_err = decoder_.reset();
        if (reset_err != ESP_OK) {
          ESP_LOGW(kTag, "decoder reset for loop failed: %s",
                   esp_err_to_name(reset_err));
        }
      } else {
        requested_song_.store(next, std::memory_order_relaxed);
        decoder_.close();
        current_song_.store(static_cast<std::size_t>(-1),
                            std::memory_order_relaxed);
      }
      if (outcome == DecodeWriteOutcome::DecodeFailed) {
        vTaskDelay(pdMS_TO_TICKS(kDecodeFailureBackoffMs));
      }
    }

    // Periodic heartbeat so the user can confirm playback is flowing
    const std::uint32_t now_ms =
        static_cast<std::uint32_t>(esp_timer_get_time() / 1000ULL);
    if (now_ms - last_heartbeat_ms >= 5000) {
      last_heartbeat_ms = now_ms;
      ESP_LOGI(kTag,
               "heartbeat: song=%u frames=%llu dma_sent=%llu dec_fails=%lu "
               "i2s_fails=%lu rms=%u vol=%u%%",
               static_cast<unsigned>(song_idx),
               static_cast<unsigned long long>(
                   frame_count_.load(std::memory_order_relaxed)),
               static_cast<unsigned long long>(
                   dma_sent_count_.load(std::memory_order_relaxed)),
               static_cast<unsigned long>(
                   decode_fail_count_.load(std::memory_order_relaxed)),
               static_cast<unsigned long>(
                   i2s_write_fail_count_.load(std::memory_order_relaxed)),
               static_cast<unsigned>(
                   last_rms_.load(std::memory_order_relaxed)),
               static_cast<unsigned>(volume_.load(std::memory_order_relaxed)));
    }

    // Small yield to let main task check state
    taskYIELD();
  }

  // Cleanup on exit
  close_i2s();
  decoder_.close();
  ESP_LOGI(kTag, "worker_loop exiting");
  worker_exited_.store(true, std::memory_order_release);
  vTaskSuspend(nullptr);
  for (;;) {
    vTaskSuspend(nullptr);
  }
}

MusicPlayer::DecodeWriteOutcome MusicPlayer::decode_and_write_frame() {
  // The decoder returns a pointer into its own internal heap buffer (which
  // may be larger than one 20ms frame when an Ogg page packs several short
  // packets). We copy chunk-by-chunk into this fixed 960-sample scratch
  // buffer so volume scaling and the RMS meter can run on a stable buffer
  // while I2S DMA consumes it asynchronously.
  std::int16_t pcm[kMusicSamplesPerFrame];

  OpusSongPcmFrame frame{};
  OpusSongDecodeResult result = decoder_.decode_next(&frame);

  if (result == OpusSongDecodeResult::End) {
    return DecodeWriteOutcome::DecodeEnd;
  }
  if (result == OpusSongDecodeResult::Failed) {
    last_decode_error_.store(decoder_.last_error_code(),
                             std::memory_order_relaxed);
    decode_fail_count_.fetch_add(1, std::memory_order_relaxed);
    consecutive_decode_fails_.fetch_add(1, std::memory_order_relaxed);
    ESP_LOGE(kTag, "Decode failed, error=%d (count=%lu)",
             static_cast<int>(decoder_.last_error_code()),
             static_cast<unsigned long>(decode_fail_count_.load(std::memory_order_relaxed)));
    return DecodeWriteOutcome::DecodeFailed;
  }
  // Decode succeeded (or produced empty frame) — reset consecutive counter
  consecutive_decode_fails_.store(0, std::memory_order_relaxed);
  last_decode_error_.store(0, std::memory_order_relaxed);
  if (frame.samples == nullptr || frame.sample_count == 0U) {
    return DecodeWriteOutcome::Ok;  // Skip empty frames
  }

  // Consume the decoded frame in 960-sample chunks: compute RMS, scale the
  // volume into the local scratch buffer, then write it to I2S.
  std::size_t offset = 0U;
  bool write_ok = true;
  while (offset < frame.sample_count) {
    const std::size_t chunk =
        std::min<std::size_t>(kMusicSamplesPerFrame, frame.sample_count - offset);
    std::memcpy(pcm, frame.samples + offset, chunk * sizeof(std::int16_t));

    // Compute RMS before volume scaling (for LED)
    std::uint16_t rms = compute_rms(pcm, chunk);
    last_rms_.store(rms, std::memory_order_relaxed);

    // Apply volume scaling
    apply_volume(pcm, chunk);

    // Write to I2S
    std::size_t bytes_to_write = chunk * sizeof(std::int16_t);
    std::size_t bytes_written = 0;
    esp_err_t write_result = i2s_channel_write(
        tx_channel_, pcm, bytes_to_write, &bytes_written,
        pdMS_TO_TICKS(kWriteTimeoutMs));

    if (write_result != ESP_OK) {
      i2s_write_fail_count_.fetch_add(1, std::memory_order_relaxed);
      consecutive_i2s_fails_.fetch_add(1, std::memory_order_relaxed);
      ESP_LOGW(kTag, "i2s_channel_write failed: %s (wrote %u/%u, count=%lu)",
               esp_err_to_name(write_result),
               static_cast<unsigned>(bytes_written),
               static_cast<unsigned>(bytes_to_write),
               static_cast<unsigned long>(i2s_write_fail_count_.load(std::memory_order_relaxed)));
      write_ok = false;
      break;  // Non-fatal: stop this frame, continue on next
    }
    consecutive_i2s_fails_.store(0, std::memory_order_relaxed);
    offset += chunk;
  }

  if (write_ok) {
    frame_count_.fetch_add(1, std::memory_order_relaxed);
    pcm_started_.store(true, std::memory_order_release);
  }
  return DecodeWriteOutcome::Ok;
}

void MusicPlayer::apply_volume(std::int16_t* samples, std::size_t count) {
  std::uint8_t vol = volume_.load(std::memory_order_relaxed);
  std::uint16_t scale = volume_to_scale(vol);

  if (scale == 0) {
    std::memset(samples, 0, count * sizeof(std::int16_t));
    return;
  }
  if (scale == 181 && vol == 100) {
    // Near-full volume: slight attenuation for safety (181/256 ≈ 70.7%)
    // This is intentional — full 100% digital gain would clip on MAX98357A
  }

  for (std::size_t i = 0; i < count; ++i) {
    samples[i] = static_cast<std::int16_t>(
        (static_cast<std::int32_t>(samples[i]) * scale) >> 8);
  }
}

std::uint16_t MusicPlayer::compute_rms(
    const std::int16_t* samples, std::size_t count) const {
  if (count == 0) return 0;

  std::uint64_t sum_sq = 0;
  for (std::size_t i = 0; i < count; ++i) {
    std::int32_t s = samples[i];
    sum_sq += static_cast<std::uint64_t>(s * s);
  }

  // RMS = sqrt(sum_sq / count), normalized to 0-1000
  float rms = sqrtf(static_cast<float>(sum_sq) / static_cast<float>(count));
  // int16_t range is ±32768, so max RMS ≈ 32768
  // Normalize: 32768 → 1000
  std::uint32_t normalized = static_cast<std::uint32_t>(rms * 1000.0f / 32768.0f);
  if (normalized > 1000) normalized = 1000;
  return static_cast<std::uint16_t>(normalized);
}

}  // namespace easy_input
