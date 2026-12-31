#include "nage64/packet_framing.hpp"

#include <cstring>

namespace nage64 {

FrameExtractResult ExtractFrames(
    std::span<const uint8_t> buffer,
    std::span<PacketView> out_packets,
    bool preserve_legacy_gt2_quirk
) noexcept {
    FrameExtractResult res{};
    size_t consumed = 0;
    size_t remaining = buffer.size();

    while (res.packet_count < out_packets.size()) {
        if (preserve_legacy_gt2_quirk) {
            if (remaining <= 2) {
                break;
            }
        } else {
            if (remaining < 2) {
                break;
            }
        }

        const uint16_t payload_size = static_cast<uint16_t>(buffer[consumed]) |
            static_cast<uint16_t>(static_cast<uint16_t>(buffer[consumed + 1]) << 8);

        if (remaining - 2 < payload_size) {
            break;
        }

        out_packets[res.packet_count].payload_size = payload_size;
        out_packets[res.packet_count].payload = buffer.data() + consumed + 2;

        const size_t frame_bytes = static_cast<size_t>(payload_size) + 2;
        res.payload_bytes += payload_size;
        consumed += frame_bytes;
        remaining -= frame_bytes;
        ++res.packet_count;
    }

    res.consumed_bytes = consumed;
    return res;
}

bool PacketReader::ReadU8(uint8_t& out) noexcept {
    if (error_ || remaining() < 1) {
        error_ = true;
        return false;
    }
    out = data_[pos_++];
    return true;
}

bool PacketReader::ReadU16(uint16_t& out) noexcept {
    if (error_ || remaining() < 2) {
        error_ = true;
        return false;
    }
    out = static_cast<uint16_t>(data_[pos_]) |
        static_cast<uint16_t>(static_cast<uint16_t>(data_[pos_ + 1]) << 8);
    pos_ += 2;
    return true;
}

bool PacketReader::ReadU32(uint32_t& out) noexcept {
    if (error_ || remaining() < 4) {
        error_ = true;
        return false;
    }
    out = static_cast<uint32_t>(data_[pos_]) |
        (static_cast<uint32_t>(data_[pos_ + 1]) << 8) |
        (static_cast<uint32_t>(data_[pos_ + 2]) << 16) |
        (static_cast<uint32_t>(data_[pos_ + 3]) << 24);
    pos_ += 4;
    return true;
}

bool PacketReader::ReadI32(int32_t& out) noexcept {
    uint32_t tmp = 0;
    if (!ReadU32(tmp)) {
        return false;
    }
    std::memcpy(&out, &tmp, sizeof(out));
    return true;
}

bool PacketReader::ReadU64(uint64_t& out) noexcept {
    if (error_ || remaining() < 8) {
        error_ = true;
        return false;
    }
    out = 0;
    for (size_t i = 0; i < 8; ++i) {
        out |= static_cast<uint64_t>(data_[pos_ + i]) << (i * 8);
    }
    pos_ += 8;
    return true;
}

bool PacketReader::ReadFloat(float& out) noexcept {
    uint32_t tmp = 0;
    if (!ReadU32(tmp)) {
        return false;
    }
    std::memcpy(&out, &tmp, sizeof(out));
    return true;
}

bool PacketReader::ReadBytes(std::span<uint8_t> out) noexcept {
    if (error_ || remaining() < out.size()) {
        error_ = true;
        return false;
    }
    if (!out.empty()) {
        std::memcpy(out.data(), data_.data() + pos_, out.size());
        pos_ += out.size();
    }
    return true;
}

bool PacketReader::Skip(size_t count) noexcept {
    if (error_ || remaining() < count) {
        error_ = true;
        return false;
    }
    pos_ += count;
    return true;
}

PacketWriter::PacketWriter(size_t reserve_bytes) {
    buf_.reserve(reserve_bytes);
}

void PacketWriter::WriteU8(uint8_t v) {
    buf_.push_back(v);
}

void PacketWriter::WriteU16(uint16_t v) {
    buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void PacketWriter::WriteU32(uint32_t v) {
    buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf_.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf_.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void PacketWriter::WriteI32(int32_t v) {
    uint32_t tmp = 0;
    std::memcpy(&tmp, &v, sizeof(tmp));
    WriteU32(tmp);
}

void PacketWriter::WriteU64(uint64_t v) {
    for (size_t i = 0; i < 8; ++i) {
        buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
}

void PacketWriter::WriteFloat(float v) {
    uint32_t tmp = 0;
    std::memcpy(&tmp, &v, sizeof(tmp));
    WriteU32(tmp);
}

void PacketWriter::WriteBytes(std::span<const uint8_t> bytes) {
    buf_.insert(buf_.end(), bytes.begin(), bytes.end());
}

void PacketWriter::WriteFixedString(std::string_view text, size_t fixed_len) {
    const size_t copy_len = text.size() < fixed_len ? text.size() : fixed_len;
    const size_t old_size = buf_.size();
    buf_.resize(old_size + fixed_len, 0);
    if (copy_len > 0) {
        std::memcpy(buf_.data() + old_size, text.data(), copy_len);
    }
}

bool PacketWriter::BuildFrame(std::vector<uint8_t>& out_frame) const {
    if (buf_.size() > 0xFFFFu) {
        return false;
    }
    const auto len = static_cast<uint16_t>(buf_.size());
    out_frame.clear();
    out_frame.reserve(2 + buf_.size());
    out_frame.push_back(static_cast<uint8_t>(len & 0xFFu));
    out_frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
    out_frame.insert(out_frame.end(), buf_.begin(), buf_.end());
    return true;
}

} // namespace nage64
