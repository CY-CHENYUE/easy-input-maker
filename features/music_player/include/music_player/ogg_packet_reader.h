#pragma once

#include <cstddef>
#include <cstdint>

namespace easy_input {

enum class OggPacketReadResult : std::uint8_t {
  Packet,
  End,
  Invalid,
};

// Minimal allocation-free Ogg packet reader. The caller owns the encoded
// bytes and packet scratch buffer for the lifetime of the reader.
class OggPacketReader {
 public:
  [[nodiscard]] bool open(const std::uint8_t* data, std::size_t size,
                          std::uint8_t* packet_buffer,
                          std::size_t packet_buffer_size);
  void reset();

  [[nodiscard]] OggPacketReadResult next(const std::uint8_t** packet,
                                         std::size_t* packet_size);

 private:
  enum class PageLoadResult : std::uint8_t {
    Ok,
    End,
    Invalid,
  };

  [[nodiscard]] PageLoadResult load_next_page(bool packet_continues);

  const std::uint8_t* data_ = nullptr;
  std::size_t size_ = 0U;
  std::uint8_t* packet_buffer_ = nullptr;
  std::size_t packet_buffer_size_ = 0U;

  std::size_t next_page_offset_ = 0U;
  std::size_t segment_table_offset_ = 0U;
  std::size_t segment_count_ = 0U;
  std::size_t segment_index_ = 0U;
  std::size_t body_offset_ = 0U;
  std::size_t body_end_ = 0U;
  bool page_loaded_ = false;
};

}  // namespace easy_input
