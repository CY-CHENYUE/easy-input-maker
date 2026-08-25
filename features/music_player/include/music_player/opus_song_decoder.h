#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "music_player/ogg_packet_reader.h"

namespace easy_input {

// Result of decoding one frame.
enum class OpusSongDecodeResult : std::uint8_t {
  Ok,    // A PCM frame was decoded
  End,   // End of stream reached
  Failed,// Decoding error
};

// A decoded PCM frame. samples points into the decoder's internal buffer and
// stays valid until the next decode_next()/reset()/close() call.
struct OpusSongPcmFrame {
  const std::int16_t* samples = nullptr;
  std::size_t sample_count = 0U;
};

// Generic Ogg Opus stream decoder for embedded song resources. Ogg packet
// boundaries are parsed locally and each packet is sent directly to the Opus
// decoder, avoiding the optional global simple-decoder registry.
//
// Usage:
//   OpusSongDecoder decoder;
//   decoder.open(song_data, song_size);
//   OpusSongPcmFrame frame{};
//   while (decoder.decode_next(&frame) == OpusSongDecodeResult::Ok) {
//     // play frame.samples[0 .. frame.sample_count)
//   }
//   decoder.close();
//
// For repeated playback, call reset() instead of close()+open().
class OpusSongDecoder {
 public:
  OpusSongDecoder() = default;
  ~OpusSongDecoder();

  OpusSongDecoder(const OpusSongDecoder&) = delete;
  OpusSongDecoder& operator=(const OpusSongDecoder&) = delete;

  // Opens the decoder for the given embedded Ogg Opus data.
  // The data must remain valid for the lifetime of the decoder.
  // Allocates an Ogg packet scratch buffer and the initial PCM output buffer
  // (48kHz x 20ms x 2 bytes).
  [[nodiscard]] esp_err_t open(const std::uint8_t* encoded,
                               std::size_t encoded_size);

  // Resets the decoder to the beginning of the stream for repeat playback.
  // Does not release/realloc the PCM buffer or decoder handle.
  [[nodiscard]] esp_err_t reset();

  // Decodes the next PCM frame into *frame. frame->samples points into the
  // decoder's internal heap buffer and is valid until the next decode_next()/
  // reset()/close() call. On BUFFER_NOT_ENOUGH the internal buffer is grown
  // up to the maximum Opus packet duration and decoding is retried.
  [[nodiscard]] OpusSongDecodeResult decode_next(OpusSongPcmFrame* frame);

  // Closes the decoder and releases all resources.
  void close();

  [[nodiscard]] bool ready() const;
  [[nodiscard]] std::int32_t last_error_code() const;

 private:
  [[nodiscard]] bool prime_stream();
  [[nodiscard]] bool grow_pcm_buffer(std::size_t needed_size);

  const std::uint8_t* encoded_data_ = nullptr;
  std::size_t encoded_size_ = 0U;
  std::size_t decoded_samples_ = 0U;
  std::size_t samples_to_skip_ = 0U;
  OggPacketReader packet_reader_{};
  std::uint8_t* packet_buffer_ = nullptr;
  std::size_t packet_buffer_size_ = 0U;
  void* decoder_ = nullptr;
  std::uint8_t* pcm_buffer_ = nullptr;
  std::size_t pcm_buffer_size_ = 0U;
  bool ready_ = false;
  bool format_validated_ = false;
  std::int32_t last_error_code_ = 0;
};

}  // namespace easy_input
