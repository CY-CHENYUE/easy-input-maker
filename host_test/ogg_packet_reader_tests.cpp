#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "music_player/ogg_packet_reader.h"

#ifndef EASY_INPUT_REPO_ROOT
#error "EASY_INPUT_REPO_ROOT must point to the repository root"
#endif

namespace {

using easy_input::OggPacketReadResult;
using easy_input::OggPacketReader;

std::vector<std::uint8_t> read_binary(const std::string& relative_path) {
  const std::string path =
      std::string(EASY_INPUT_REPO_ROOT) + "/" + relative_path;
  std::ifstream input(path, std::ios::binary);
  assert(input.good());
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

bool starts_with(const std::uint8_t* packet, std::size_t packet_size,
                 const char* signature) {
  const std::size_t signature_size = std::strlen(signature);
  return packet_size >= signature_size &&
         std::memcmp(packet, signature, signature_size) == 0;
}

std::uint32_t opus_packet_duration_us(const std::uint8_t* packet,
                                      std::size_t packet_size) {
  assert(packet != nullptr && packet_size != 0U);
  const std::uint8_t config = packet[0] >> 3U;
  std::uint32_t frame_duration_us = 0U;
  if (config < 12U) {
    constexpr std::array<std::uint32_t, 4> kSilkDurations{
        10000U, 20000U, 40000U, 60000U};
    frame_duration_us = kSilkDurations[config & 0x03U];
  } else if (config < 16U) {
    frame_duration_us = (config & 0x01U) == 0U ? 10000U : 20000U;
  } else {
    frame_duration_us = 2500U << (config & 0x03U);
  }

  std::uint32_t frame_count = 1U;
  switch (packet[0] & 0x03U) {
    case 0U:
      break;
    case 1U:
    case 2U:
      frame_count = 2U;
      break;
    case 3U:
      assert(packet_size >= 2U);
      frame_count = packet[1] & 0x3FU;
      assert(frame_count != 0U);
      break;
  }
  return frame_duration_us * frame_count;
}

void actual_song_packets_are_complete_20ms_opus_frames() {
  constexpr std::array<const char*, 3> kSongs{
      "features/music_player/music_songs/song1.ogg",
      "features/music_player/music_songs/song2.ogg",
      "features/music_player/music_songs/song3.ogg",
  };

  for (const char* song_path : kSongs) {
    const auto bytes = read_binary(song_path);
    std::array<std::uint8_t, 4096> scratch{};
    OggPacketReader reader;
    assert(reader.open(bytes.data(), bytes.size(), scratch.data(),
                       scratch.size()));

    const std::uint8_t* packet = nullptr;
    std::size_t packet_size = 0U;
    assert(reader.next(&packet, &packet_size) ==
           OggPacketReadResult::Packet);
    assert(starts_with(packet, packet_size, "OpusHead"));
    assert(packet_size >= 19U);
    assert(packet[9] == 1U);
    assert(packet[18] == 0U);

    assert(reader.next(&packet, &packet_size) ==
           OggPacketReadResult::Packet);
    assert(starts_with(packet, packet_size, "OpusTags"));

    std::size_t audio_packet_count = 0U;
    while (true) {
      const auto result = reader.next(&packet, &packet_size);
      if (result == OggPacketReadResult::End) {
        break;
      }
      assert(result == OggPacketReadResult::Packet);
      assert(packet_size != 0U);
      assert(opus_packet_duration_us(packet, packet_size) == 20000U);
      ++audio_packet_count;
    }
    assert(audio_packet_count > 100U);

    reader.reset();
    assert(reader.next(&packet, &packet_size) ==
           OggPacketReadResult::Packet);
    assert(starts_with(packet, packet_size, "OpusHead"));
  }
}

void append_page(std::vector<std::uint8_t>* stream, std::uint8_t flags,
                 const std::vector<std::uint8_t>& laces,
                 const std::vector<std::uint8_t>& body) {
  assert(stream != nullptr);
  std::size_t body_size = 0U;
  for (const std::uint8_t lace : laces) {
    body_size += lace;
  }
  assert(body_size == body.size());
  assert(laces.size() <= 255U);

  const std::size_t header_offset = stream->size();
  stream->resize(header_offset + 27U, 0U);
  (*stream)[header_offset + 0U] = 'O';
  (*stream)[header_offset + 1U] = 'g';
  (*stream)[header_offset + 2U] = 'g';
  (*stream)[header_offset + 3U] = 'S';
  (*stream)[header_offset + 4U] = 0U;
  (*stream)[header_offset + 5U] = flags;
  (*stream)[header_offset + 26U] =
      static_cast<std::uint8_t>(laces.size());
  stream->insert(stream->end(), laces.begin(), laces.end());
  stream->insert(stream->end(), body.begin(), body.end());
}

void packets_can_continue_across_pages() {
  std::vector<std::uint8_t> stream;
  std::vector<std::uint8_t> first_body(255U, 0x41U);
  std::vector<std::uint8_t> second_body(3U, 0x42U);
  append_page(&stream, 0U, {255U}, first_body);
  append_page(&stream, 1U, {3U}, second_body);

  std::array<std::uint8_t, 512> scratch{};
  OggPacketReader reader;
  assert(reader.open(stream.data(), stream.size(), scratch.data(),
                     scratch.size()));
  const std::uint8_t* packet = nullptr;
  std::size_t packet_size = 0U;
  assert(reader.next(&packet, &packet_size) ==
         OggPacketReadResult::Packet);
  assert(packet_size == 258U);
  assert(packet[0] == 0x41U);
  assert(packet[254] == 0x41U);
  assert(packet[255] == 0x42U);
  assert(reader.next(&packet, &packet_size) == OggPacketReadResult::End);
}

void invalid_continuation_and_small_scratch_are_rejected() {
  std::vector<std::uint8_t> stream;
  append_page(&stream, 0U, {255U}, std::vector<std::uint8_t>(255U, 0x11U));
  append_page(&stream, 0U, {1U}, std::vector<std::uint8_t>(1U, 0x22U));

  std::array<std::uint8_t, 512> scratch{};
  OggPacketReader reader;
  assert(reader.open(stream.data(), stream.size(), scratch.data(),
                     scratch.size()));
  const std::uint8_t* packet = nullptr;
  std::size_t packet_size = 0U;
  assert(reader.next(&packet, &packet_size) ==
         OggPacketReadResult::Invalid);

  std::vector<std::uint8_t> single_page;
  append_page(&single_page, 0U, {4U}, {1U, 2U, 3U, 4U});
  std::array<std::uint8_t, 3> too_small{};
  assert(reader.open(single_page.data(), single_page.size(), too_small.data(),
                     too_small.size()));
  assert(reader.next(&packet, &packet_size) ==
         OggPacketReadResult::Invalid);
}

}  // namespace

int main() {
  actual_song_packets_are_complete_20ms_opus_frames();
  packets_can_continue_across_pages();
  invalid_continuation_and_small_scratch_are_rejected();
  return 0;
}
