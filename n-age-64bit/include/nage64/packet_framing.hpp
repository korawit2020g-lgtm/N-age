#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace nage64 {

struct PacketView {
    uint16_t payload_size = 0;
    const uint8_t* payload = nullptr;
};

struct FrameExtractResult {
    size_t consumed_bytes = 0;
    size_t payload_bytes = 0;
    size_t packet_count = 0;
};

// Matches N-Age 9.0 INetwork.dll VA 0x60001495..0x6000152C:
// - Little-endian uint16 payload length prefix followed by payload bytes.
// - Preserves original strict `remaining > 2` quirk (lone `00 00` waits for 1 more byte)
//   so framing matches the live 9.0 protocol byte-for-byte.
// - Returned views borrow `buffer`; zero heap allocations or mutations.
FrameExtractResult ExtractFrames(
    std::span<const uint8_t> buffer,
    std::span<PacketView> out_packets,
    bool preserve_legacy_gt2_quirk = true
) noexcept;

// Bounds-checked little-endian binary reader for incoming packet payloads.
class PacketReader {
public:
    explicit PacketReader(std::span<const uint8_t> data) noexcept : data_(data) {}

    [[nodiscard]] size_t size() const noexcept { return data_.size(); }
    [[nodiscard]] size_t pos() const noexcept { return pos_; }
    [[nodiscard]] size_t remaining() const noexcept { return data_.size() - pos_; }
    [[nodiscard]] bool ok() const noexcept { return !error_; }

    bool ReadU8(uint8_t& out) noexcept;
    bool ReadU16(uint16_t& out) noexcept;
    bool ReadU32(uint32_t& out) noexcept;
    bool ReadI32(int32_t& out) noexcept;
    bool ReadU64(uint64_t& out) noexcept;
    bool ReadFloat(float& out) noexcept;
    bool ReadBytes(std::span<uint8_t> out) noexcept;
    bool Skip(size_t count) noexcept;

private:
    std::span<const uint8_t> data_;
    size_t pos_ = 0;
    bool error_ = false;
};

// Bounds-safe little-endian binary builder that produces complete length-prefixed wire frames.
class PacketWriter {
public:
    explicit PacketWriter(size_t reserve_bytes = 64);

    void WriteU8(uint8_t v);
    void WriteU16(uint16_t v);
    void WriteU32(uint32_t v);
    void WriteI32(int32_t v);
    void WriteU64(uint64_t v);
    void WriteFloat(float v);
    void WriteBytes(std::span<const uint8_t> bytes);
    void WriteFixedString(std::string_view text, size_t fixed_len);

    // Payload bytes without the 2-byte length prefix.
    [[nodiscard]] std::span<const uint8_t> payload() const noexcept { return buf_; }

    // Wraps payload with LE uint16 length prefix. Returns false if payload > 65535 bytes.
    bool BuildFrame(std::vector<uint8_t>& out_frame) const;

    void Clear() noexcept { buf_.clear(); }

private:
    std::vector<uint8_t> buf_;
};

} // namespace nage64
