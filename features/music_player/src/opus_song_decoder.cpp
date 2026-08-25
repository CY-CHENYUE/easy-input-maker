#include "music_player/opus_song_decoder.h"

#include <cstring>

#include "decoder/esp_audio_dec.h"
#include "decoder/impl/esp_opus_dec.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

namespace easy_input {
namespace {

const char* const kTag = "opus_song_dec";

constexpr std::uint32_t kExpectedSampleRate = 48000U;
constexpr std::uint8_t kExpectedChannels = 1U;
constexpr std::uint8_t kExpectedBitsPerSample = 16U;
constexpr std::uint32_t kExpectedFrameMs = 20U;
constexpr std::uint32_t kMaximumOpusPacketMs = 120U;
constexpr std::size_t kMaximumOggPacketBytes = 4096U;
constexpr std::size_t kInitialDecodedFrameBytes =
    kExpectedSampleRate * kExpectedFrameMs / 1000U * sizeof(std::int16_t);
constexpr std::size_t kMaximumDecodedFrameBytes =
    kExpectedSampleRate * kMaximumOpusPacketMs / 1000U *
    sizeof(std::int16_t);
constexpr std::uint32_t kInternalHeapCaps =
    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
constexpr std::uint32_t kExternalHeapCaps =
    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

static_assert(kInitialDecodedFrameBytes == 1920U);
static_assert(kMaximumDecodedFrameBytes == 11520U);

bool packet_starts_with(const std::uint8_t* packet, std::size_t packet_size,
                        const char* signature, std::size_t signature_size) {
  return packet != nullptr && packet_size >= signature_size &&
         std::memcmp(packet, signature, signature_size) == 0;
}

}  // namespace

OpusSongDecoder::~OpusSongDecoder() {
  close();
}

esp_err_t OpusSongDecoder::open(const std::uint8_t* encoded,
                                std::size_t encoded_size) {
  if (encoded == nullptr || encoded_size == 0U) {
    return ESP_ERR_INVALID_ARG;
  }
  if (ready_) {
    return ESP_OK;
  }

  encoded_data_ = encoded;
  encoded_size_ = encoded_size;
  decoded_samples_ = 0U;
  samples_to_skip_ = 0U;
  last_error_code_ = 0;

  if (packet_buffer_ == nullptr) {
    packet_buffer_ = static_cast<std::uint8_t*>(
        heap_caps_malloc(kMaximumOggPacketBytes, kExternalHeapCaps));
    if (packet_buffer_ == nullptr) {
      packet_buffer_ = static_cast<std::uint8_t*>(
          heap_caps_malloc(kMaximumOggPacketBytes, kInternalHeapCaps));
    }
    if (packet_buffer_ == nullptr) {
      last_error_code_ = ESP_ERR_NO_MEM;
      close();
      return ESP_ERR_NO_MEM;
    }
    packet_buffer_size_ = kMaximumOggPacketBytes;
  }

  if (pcm_buffer_ == nullptr) {
    pcm_buffer_ = static_cast<std::uint8_t*>(
        heap_caps_malloc(kInitialDecodedFrameBytes, kExternalHeapCaps));
    if (pcm_buffer_ == nullptr) {
      pcm_buffer_ = static_cast<std::uint8_t*>(
          heap_caps_malloc(kInitialDecodedFrameBytes, kInternalHeapCaps));
    }
    if (pcm_buffer_ == nullptr) {
      last_error_code_ = ESP_ERR_NO_MEM;
      close();
      return ESP_ERR_NO_MEM;
    }
    pcm_buffer_size_ = kInitialDecodedFrameBytes;
  }

  if (!packet_reader_.open(encoded_data_, encoded_size_, packet_buffer_,
                           packet_buffer_size_) ||
      !prime_stream()) {
    last_error_code_ = ESP_ERR_INVALID_RESPONSE;
    ESP_LOGE(kTag, "input is not a supported mono Ogg Opus stream");
    close();
    return ESP_ERR_INVALID_RESPONSE;
  }

  esp_opus_dec_cfg_t config = ESP_OPUS_DEC_CONFIG_DEFAULT();
  config.sample_rate = kExpectedSampleRate;
  config.channel = kExpectedChannels;
  config.frame_duration = ESP_OPUS_DEC_FRAME_DURATION_20_MS;
  config.self_delimited = false;
  void* decoder = nullptr;
  const auto open_result =
      esp_opus_dec_open(&config, sizeof(config), &decoder);
  if (open_result != ESP_AUDIO_ERR_OK || decoder == nullptr) {
    last_error_code_ = static_cast<std::int32_t>(open_result);
    ESP_LOGE(kTag, "direct Opus decoder open failed: %d",
             static_cast<int>(open_result));
    close();
    return open_result == ESP_AUDIO_ERR_MEM_LACK ? ESP_ERR_NO_MEM : ESP_FAIL;
  }

  decoder_ = decoder;
  ready_ = true;
  format_validated_ = false;
  ESP_LOGI(kTag, "opened direct Opus decoder for %u encoded bytes",
           static_cast<unsigned>(encoded_size_));
  return ESP_OK;
}

esp_err_t OpusSongDecoder::reset() {
  if (!ready_ || decoder_ == nullptr || pcm_buffer_ == nullptr ||
      packet_buffer_ == nullptr) {
    return ESP_ERR_INVALID_STATE;
  }
  const auto reset_result = esp_opus_dec_reset(decoder_);
  if (reset_result != ESP_AUDIO_ERR_OK) {
    last_error_code_ = static_cast<std::int32_t>(reset_result);
    ESP_LOGE(kTag, "direct Opus decoder reset failed: %d",
             static_cast<int>(reset_result));
    return ESP_FAIL;
  }

  decoded_samples_ = 0U;
  format_validated_ = false;
  last_error_code_ = 0;
  if (!prime_stream()) {
    last_error_code_ = ESP_ERR_INVALID_RESPONSE;
    return ESP_ERR_INVALID_RESPONSE;
  }
  return ESP_OK;
}

void OpusSongDecoder::close() {
  ready_ = false;
  format_validated_ = false;
  decoded_samples_ = 0U;
  samples_to_skip_ = 0U;

  if (decoder_ != nullptr) {
    esp_opus_dec_close(decoder_);
    decoder_ = nullptr;
  }
  if (pcm_buffer_ != nullptr) {
    heap_caps_free(pcm_buffer_);
    pcm_buffer_ = nullptr;
    pcm_buffer_size_ = 0U;
  }
  if (packet_buffer_ != nullptr) {
    heap_caps_free(packet_buffer_);
    packet_buffer_ = nullptr;
    packet_buffer_size_ = 0U;
  }

  encoded_data_ = nullptr;
  encoded_size_ = 0U;
}

OpusSongDecodeResult OpusSongDecoder::decode_next(OpusSongPcmFrame* frame) {
  if (frame == nullptr || !ready_ || decoder_ == nullptr ||
      pcm_buffer_ == nullptr || packet_buffer_ == nullptr) {
    last_error_code_ = frame == nullptr ? ESP_ERR_INVALID_ARG
                                        : ESP_ERR_INVALID_STATE;
    return OpusSongDecodeResult::Failed;
  }
  *frame = {};

  const std::uint8_t* packet = nullptr;
  std::size_t packet_size = 0U;
  const OggPacketReadResult read_result =
      packet_reader_.next(&packet, &packet_size);
  if (read_result == OggPacketReadResult::End) {
    last_error_code_ = 0;
    return OpusSongDecodeResult::End;
  }
  if (read_result != OggPacketReadResult::Packet || packet_size == 0U) {
    last_error_code_ = ESP_ERR_INVALID_RESPONSE;
    ESP_LOGE(kTag, "invalid Ogg packet while decoding");
    return OpusSongDecodeResult::Failed;
  }

  esp_audio_dec_info_t info{};
  for (int attempt = 0; attempt < 2; ++attempt) {
    esp_audio_dec_in_raw_t input{};
    input.buffer = const_cast<std::uint8_t*>(packet);
    input.len = static_cast<std::uint32_t>(packet_size);
    input.frame_recover = ESP_AUDIO_DEC_RECOVERY_NONE;

    esp_audio_dec_out_frame_t output{};
    output.buffer = pcm_buffer_;
    output.len = static_cast<std::uint32_t>(pcm_buffer_size_);

    const auto decode_result =
        esp_opus_dec_decode(decoder_, &input, &output, &info);
    if (decode_result == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
      if (attempt != 0 || !grow_pcm_buffer(output.needed_size)) {
        return OpusSongDecodeResult::Failed;
      }
      continue;
    }
    if (decode_result != ESP_AUDIO_ERR_OK) {
      last_error_code_ = static_cast<std::int32_t>(decode_result);
      ESP_LOGE(kTag, "direct Opus decode failed: %d",
               static_cast<int>(decode_result));
      return OpusSongDecodeResult::Failed;
    }
    if (input.consumed != packet_size ||
        output.decoded_size > pcm_buffer_size_ ||
        (output.decoded_size % sizeof(std::int16_t)) != 0U) {
      last_error_code_ = ESP_ERR_INVALID_RESPONSE;
      return OpusSongDecodeResult::Failed;
    }

    if (!format_validated_) {
      if (info.sample_rate != kExpectedSampleRate ||
          info.channel != kExpectedChannels ||
          info.bits_per_sample != kExpectedBitsPerSample) {
        last_error_code_ = ESP_ERR_INVALID_RESPONSE;
        ESP_LOGE(kTag, "unexpected Opus format rate=%u ch=%u bits=%u",
                 static_cast<unsigned>(info.sample_rate),
                 static_cast<unsigned>(info.channel),
                 static_cast<unsigned>(info.bits_per_sample));
        return OpusSongDecodeResult::Failed;
      }
      format_validated_ = true;
    }

    const std::size_t decoded_count =
        output.decoded_size / sizeof(std::int16_t);
    const std::size_t skipped =
        samples_to_skip_ < decoded_count ? samples_to_skip_ : decoded_count;
    samples_to_skip_ -= skipped;
    frame->samples = reinterpret_cast<const std::int16_t*>(pcm_buffer_) +
                     skipped;
    frame->sample_count = decoded_count - skipped;
    decoded_samples_ += frame->sample_count;
    last_error_code_ = 0;
    return OpusSongDecodeResult::Ok;
  }

  last_error_code_ = ESP_ERR_INVALID_RESPONSE;
  return OpusSongDecodeResult::Failed;
}

bool OpusSongDecoder::ready() const {
  return ready_;
}

std::int32_t OpusSongDecoder::last_error_code() const {
  return last_error_code_;
}

bool OpusSongDecoder::prime_stream() {
  packet_reader_.reset();
  const std::uint8_t* packet = nullptr;
  std::size_t packet_size = 0U;

  if (packet_reader_.next(&packet, &packet_size) !=
          OggPacketReadResult::Packet ||
      !packet_starts_with(packet, packet_size, "OpusHead", 8U) ||
      packet_size < 19U || (packet[8] & 0xF0U) != 0U ||
      packet[9] != kExpectedChannels || packet[18] != 0U) {
    return false;
  }
  samples_to_skip_ = static_cast<std::size_t>(packet[10]) |
                     (static_cast<std::size_t>(packet[11]) << 8U);

  if (packet_reader_.next(&packet, &packet_size) !=
          OggPacketReadResult::Packet ||
      !packet_starts_with(packet, packet_size, "OpusTags", 8U)) {
    return false;
  }
  return true;
}

bool OpusSongDecoder::grow_pcm_buffer(std::size_t needed_size) {
  if (needed_size <= pcm_buffer_size_) {
    last_error_code_ = ESP_ERR_INVALID_RESPONSE;
    return false;
  }
  if (needed_size > kMaximumDecodedFrameBytes) {
    last_error_code_ = ESP_ERR_INVALID_SIZE;
    ESP_LOGE(kTag, "Opus frame needs %u bytes; max is %u",
             static_cast<unsigned>(needed_size),
             static_cast<unsigned>(kMaximumDecodedFrameBytes));
    return false;
  }

  auto* replacement = static_cast<std::uint8_t*>(
      heap_caps_malloc(needed_size, kExternalHeapCaps));
  if (replacement == nullptr) {
    replacement = static_cast<std::uint8_t*>(
        heap_caps_malloc(needed_size, kInternalHeapCaps));
  }
  if (replacement == nullptr) {
    last_error_code_ = ESP_ERR_NO_MEM;
    return false;
  }
  heap_caps_free(pcm_buffer_);
  pcm_buffer_ = replacement;
  pcm_buffer_size_ = needed_size;
  return true;
}

}  // namespace easy_input
