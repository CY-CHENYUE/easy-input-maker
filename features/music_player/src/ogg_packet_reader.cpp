#include "music_player/ogg_packet_reader.h"

#include <cstring>

namespace easy_input {
namespace {

constexpr std::size_t kOggPageHeaderBytes = 27U;
constexpr std::uint8_t kContinuationFlag = 0x01U;

bool has_capture_pattern(const std::uint8_t* data) {
  return data[0] == 'O' && data[1] == 'g' && data[2] == 'g' &&
         data[3] == 'S';
}

}  // namespace

bool OggPacketReader::open(const std::uint8_t* data, std::size_t size,
                           std::uint8_t* packet_buffer,
                           std::size_t packet_buffer_size) {
  if (data == nullptr || size == 0U || packet_buffer == nullptr ||
      packet_buffer_size == 0U) {
    return false;
  }
  data_ = data;
  size_ = size;
  packet_buffer_ = packet_buffer;
  packet_buffer_size_ = packet_buffer_size;
  reset();
  return true;
}

void OggPacketReader::reset() {
  next_page_offset_ = 0U;
  segment_table_offset_ = 0U;
  segment_count_ = 0U;
  segment_index_ = 0U;
  body_offset_ = 0U;
  body_end_ = 0U;
  page_loaded_ = false;
}

OggPacketReader::PageLoadResult OggPacketReader::load_next_page(
    bool packet_continues) {
  if (next_page_offset_ == size_) {
    return PageLoadResult::End;
  }
  if (next_page_offset_ > size_ ||
      size_ - next_page_offset_ < kOggPageHeaderBytes) {
    return PageLoadResult::Invalid;
  }

  const std::size_t page_offset = next_page_offset_;
  const std::uint8_t* header = data_ + page_offset;
  if (!has_capture_pattern(header) || header[4] != 0U) {
    return PageLoadResult::Invalid;
  }
  const bool page_continues = (header[5] & kContinuationFlag) != 0U;
  if (page_continues != packet_continues) {
    return PageLoadResult::Invalid;
  }

  segment_count_ = header[26];
  segment_table_offset_ = page_offset + kOggPageHeaderBytes;
  if (segment_count_ > size_ - segment_table_offset_) {
    return PageLoadResult::Invalid;
  }

  const std::size_t body_start = segment_table_offset_ + segment_count_;
  std::size_t body_size = 0U;
  for (std::size_t i = 0U; i < segment_count_; ++i) {
    body_size += data_[segment_table_offset_ + i];
  }
  if (body_size > size_ - body_start) {
    return PageLoadResult::Invalid;
  }

  segment_index_ = 0U;
  body_offset_ = body_start;
  body_end_ = body_start + body_size;
  next_page_offset_ = body_end_;
  page_loaded_ = true;
  return PageLoadResult::Ok;
}

OggPacketReadResult OggPacketReader::next(const std::uint8_t** packet,
                                          std::size_t* packet_size) {
  if (packet == nullptr || packet_size == nullptr || data_ == nullptr ||
      packet_buffer_ == nullptr) {
    return OggPacketReadResult::Invalid;
  }
  *packet = nullptr;
  *packet_size = 0U;

  std::size_t copied = 0U;
  while (true) {
    if (!page_loaded_ || segment_index_ == segment_count_) {
      const PageLoadResult page_result = load_next_page(copied != 0U);
      if (page_result == PageLoadResult::End) {
        return copied == 0U ? OggPacketReadResult::End
                            : OggPacketReadResult::Invalid;
      }
      if (page_result == PageLoadResult::Invalid) {
        return OggPacketReadResult::Invalid;
      }
      if (segment_count_ == 0U) {
        page_loaded_ = false;
        continue;
      }
    }

    const std::size_t lace = data_[segment_table_offset_ + segment_index_];
    ++segment_index_;
    if (lace > body_end_ - body_offset_ ||
        lace > packet_buffer_size_ - copied) {
      return OggPacketReadResult::Invalid;
    }
    if (lace != 0U) {
      std::memcpy(packet_buffer_ + copied, data_ + body_offset_, lace);
    }
    copied += lace;
    body_offset_ += lace;

    if (lace < 255U) {
      *packet = packet_buffer_;
      *packet_size = copied;
      return OggPacketReadResult::Packet;
    }
  }
}

}  // namespace easy_input
