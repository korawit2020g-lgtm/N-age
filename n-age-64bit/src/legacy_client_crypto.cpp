#include "nage64/legacy_client_crypto.hpp"

#include <algorithm>
#include <cstring>
#include <random>

namespace nage64 {
namespace {

inline uint32_t ReadU32Le(const uint8_t* p) noexcept {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline void WriteU32Le(uint8_t* p, uint32_t v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

inline uint8_t KeyByte(uint32_t word, size_t idx) noexcept {
    return static_cast<uint8_t>((word >> (idx * 8u)) & 0xFFu);
}

enum class AluOp { Xor, Add, Sub };

inline uint32_t ApplyDword(uint32_t value, uint32_t key, AluOp op) noexcept {
    switch (op) {
        case AluOp::Xor: return value ^ key;
        case AluOp::Add: return value + key;
        case AluOp::Sub: return value - key;
    }
    return value;
}

inline uint8_t ApplyByte(uint8_t value, uint8_t key, AluOp op) noexcept {
    switch (op) {
        case AluOp::Xor: return static_cast<uint8_t>(value ^ key);
        case AluOp::Add: return static_cast<uint8_t>(value + key);
        case AluOp::Sub: return static_cast<uint8_t>(value - key);
    }
    return value;
}

struct PassOps {
    AluOp dword_enc;
    AluOp dword_dec;
    AluOp byte_enc;
    AluOp byte_dec;
};

PassOps GetPassOps(uint32_t variant, int pass_index) noexcept {
    switch (variant & 0xF0u) {
        case 0x10u: return {AluOp::Xor, AluOp::Xor, AluOp::Xor, AluOp::Xor};
        case 0x20u: return {AluOp::Add, AluOp::Sub, AluOp::Add, AluOp::Sub};
        case 0x40u: return {AluOp::Sub, AluOp::Add, AluOp::Sub, AluOp::Add};
        case 0x80u:
            if (pass_index == 1) return {AluOp::Sub, AluOp::Add, AluOp::Xor, AluOp::Xor};
            if (pass_index == 2) return {AluOp::Add, AluOp::Sub, AluOp::Xor, AluOp::Xor};
            return {AluOp::Xor, AluOp::Xor, AluOp::Add, AluOp::Sub};
        default: return {AluOp::Xor, AluOp::Xor, AluOp::Xor, AluOp::Xor};
    }
}

void XorSwapDwords(uint8_t* base, size_t a, size_t b) noexcept {
    if (a == b) return;
    uint32_t va = ReadU32Le(base + a * 4u);
    uint32_t vb = ReadU32Le(base + b * 4u);
    va ^= vb;
    vb ^= va;
    va ^= vb;
    WriteU32Le(base + a * 4u, va);
    WriteU32Le(base + b * 4u, vb);
}

std::array<size_t, 12> ComputeShuffleIndices(const std::array<uint32_t, 4>& state, size_t mod) noexcept {
    std::array<size_t, 12> idx{};
    const uint32_t m = static_cast<uint32_t>(mod);
    for (size_t w = 0; w < 3; ++w) {
        const uint32_t s = state[w];
        idx[w * 4u + 0u] = ((s >> 0u) & 0x0Fu) % m;
        idx[w * 4u + 1u] = ((s >> 8u) & 0x0Fu) % m;
        idx[w * 4u + 2u] = ((s >> 16u) & 0x0Fu) % m;
        idx[w * 4u + 3u] = ((s >> 24u) & 0x0Fu) % m;
    }
    return idx;
}

} // namespace

bool LegacyClientCrypto::Init(
    uint32_t mode,
    uint32_t variant,
    uint32_t shuffle_flag,
    const std::array<uint32_t, 12>& key
) noexcept {
    const uint32_t m = mode & 0x0Fu;
    if (m != 1u && m != 3u) return false;
    const uint32_t v = variant & 0xF0u;
    if (v != 0x10u && v != 0x20u && v != 0x40u && v != 0x80u) return false;
    const uint32_t sh = shuffle_flag & 0xF00u;
    if (sh != 0u && sh != 0x100u) return false;

    mode_ = m;
    variant_ = v;
    shuffle_flag_ = sh;
    for (size_t i = 0; i < 4; ++i) {
        state_[i] = key[i];
        mul_[i]   = key[4u + i];
        add_[i]   = key[8u + i];
    }
    checksum_ = 0;
    initialized_ = true;
    return true;
}

bool LegacyClientCrypto::InitFromDescriptor(std::span<const uint8_t> descriptor_64b) noexcept {
    if (descriptor_64b.size() < kDescriptorBytes) return false;
    const uint32_t mode    = ReadU32Le(descriptor_64b.data() + 0u);
    const uint32_t variant = ReadU32Le(descriptor_64b.data() + 4u);
    const uint32_t shuffle = ReadU32Le(descriptor_64b.data() + 8u);
    const uint32_t keymode = ReadU32Le(descriptor_64b.data() + 12u);
    if ((keymode & 0xF000u) != kKeyModeExplicit) return false;

    std::array<uint32_t, 12> key{};
    for (size_t i = 0; i < 12; ++i) {
        key[i] = ReadU32Le(descriptor_64b.data() + 16u + i * 4u);
    }
    return Init(mode, variant, shuffle, key);
}

bool LegacyClientCrypto::InitServerRandom(uint32_t seed, uint32_t fixed_variant, bool enable_shuffle) noexcept {
    std::mt19937 rng(seed);
    uint32_t variant = fixed_variant & 0xF0u;
    if (variant == 0u) {
        static constexpr std::array<uint32_t, 4> kVariants = {0x10u, 0x20u, 0x40u, 0x80u};
        variant = kVariants[rng() & 3u];
    }
    std::array<uint32_t, 12> key{};
    // Matches login_server FUN_004081F0 key shape (odd multipliers/addends, non-zero initial states).
    for (size_t i = 0; i < 4; ++i) {
        const uint32_t a = (rng() % 34000u) + 0x2810u;
        const uint32_t b = (rng() % 30000u) + 0x2810u;
        key[i] = a * b + 5u;
    }
    for (size_t i = 0; i < 4; ++i) {
        const uint32_t a = (rng() % 15000u) + 0x200u;
        const uint32_t b = (rng() % 10000u) + 0x100u;
        key[4u + i] = a * b * 2u + 1u;
    }
    for (size_t i = 0; i < 4; ++i) {
        const uint32_t a = (rng() % 5000u) + 0x200u;
        const uint32_t b = (rng() % 1000u) + 0x100u;
        key[8u + i] = a * b * 2u + 1u;
    }
    return Init(static_cast<uint32_t>(Mode::ThreePass), variant,
                enable_shuffle ? kShuffleEnabled : kShuffleDisabled, key);
}

std::array<uint8_t, LegacyClientCrypto::kDescriptorBytes> LegacyClientCrypto::ExportDescriptor() const noexcept {
    std::array<uint8_t, kDescriptorBytes> out{};
    WriteU32Le(out.data() + 0u, mode_);
    WriteU32Le(out.data() + 4u, variant_);
    WriteU32Le(out.data() + 8u, shuffle_flag_);
    WriteU32Le(out.data() + 12u, kKeyModeExplicit);
    for (size_t i = 0; i < 4; ++i) {
        WriteU32Le(out.data() + 16u + i * 4u, state_[i]);
        WriteU32Le(out.data() + 32u + i * 4u, mul_[i]);
        WriteU32Le(out.data() + 48u + i * 4u, add_[i]);
    }
    return out;
}

std::array<uint8_t, LegacyClientCrypto::kHandshakeBytes> LegacyClientCrypto::BuildHandshakePacket() const noexcept {
    std::array<uint8_t, kHandshakeBytes> pkt{};
    pkt[0] = static_cast<uint8_t>(kHandshakeOpcode & 0xFFu);
    pkt[1] = static_cast<uint8_t>((kHandshakeOpcode >> 8u) & 0xFFu);
    const auto desc = ExportDescriptor();
    std::memcpy(pkt.data() + 2u, desc.data(), desc.size());
    return pkt;
}

void LegacyClientCrypto::AdvanceLcg() noexcept {
    // Matches login_server VA 0x00408450 (32-bit wraparound arithmetic).
    for (size_t i = 0; i < 4; ++i) {
        state_[i] = mul_[i] * state_[i] + add_[i];
    }
}

void LegacyClientCrypto::UpdateChecksumFold(std::span<const uint8_t> ciphertext) noexcept {
    // Matches login_server VA 0x004085F0 (note signed byte sign-extension on tail!).
    const size_t dwords = ciphertext.size() / 4u;
    const size_t tail = ciphertext.size() & 3u;
    const size_t tail_off = dwords * 4u;
    uint32_t acc = 0;
    for (size_t i = 0; i < dwords; ++i) {
        acc ^= ReadU32Le(ciphertext.data() + i * 4u);
    }
    for (size_t i = 0; i < tail; ++i) {
        const int8_t sb = static_cast<int8_t>(ciphertext[tail_off + i]);
        acc ^= static_cast<uint32_t>(static_cast<int32_t>(sb));
    }
    checksum_ = acc;
}

uint8_t LegacyClientCrypto::LastCrc8() const noexcept {
    // Matches login_server VA 0x00408670.
    return static_cast<uint8_t>(
        ((checksum_ >> 24u) & 0xFFu) ^
        ((checksum_ >> 16u) & 0xFFu) ^
        ((checksum_ >> 8u)  & 0xFFu) ^
        (checksum_ & 0xFFu)
    );
}

void LegacyClientCrypto::ShuffleForward(std::span<uint8_t> buf) const noexcept {
    if (shuffle_flag_ != kShuffleEnabled) return;
    const size_t dwords = buf.size() / 4u;
    if (dwords < 5u) return;
    const auto idx = ComputeShuffleIndices(state_, dwords - 1u);
    static constexpr std::array<std::pair<size_t, size_t>, 8> kPairs = {{
        {0, 4}, {4, 8}, {1, 5}, {5, 9}, {2, 6}, {6, 10}, {3, 7}, {7, 11}
    }};
    for (const auto [a, b] : kPairs) {
        XorSwapDwords(buf.data(), idx[a], idx[b]);
    }
}

void LegacyClientCrypto::ShuffleReverse(std::span<uint8_t> buf) const noexcept {
    if (shuffle_flag_ != kShuffleEnabled) return;
    const size_t dwords = buf.size() / 4u;
    if (dwords < 5u) return;
    const auto idx = ComputeShuffleIndices(state_, dwords - 1u);
    static constexpr std::array<std::pair<size_t, size_t>, 8> kPairsRev = {{
        {7, 11}, {3, 7}, {6, 10}, {2, 6}, {5, 9}, {1, 5}, {4, 8}, {0, 4}
    }};
    for (const auto [a, b] : kPairsRev) {
        XorSwapDwords(buf.data(), idx[a], idx[b]);
    }
}

void LegacyClientCrypto::ApplyPass1Encrypt(std::span<uint8_t> buf) const noexcept {
    // Matches VA 0x00408C10 / 0x00408F40 / 0x00409270 / 0x004095A0.
    const PassOps ops = GetPassOps(variant_, 1);
    const size_t dwords = buf.size() / 4u;
    const size_t tail = buf.size() & 3u;
    const size_t tail_off = dwords * 4u;
    uint32_t chain = state_[0];
    for (size_t i = 0; i < dwords; ++i) {
        const uint32_t v = ReadU32Le(buf.data() + i * 4u);
        const uint32_t out = ApplyDword(v, chain, ops.dword_enc);
        WriteU32Le(buf.data() + i * 4u, out);
        chain = out;
    }
    for (size_t j = 0; j < tail; ++j) {
        const size_t key_idx = tail - j; // VA 0x00408C69: [ecx + tail + 0x68] counting down tail..1
        buf[tail_off + j] = ApplyByte(buf[tail_off + j], KeyByte(state_[0], key_idx), ops.byte_enc);
    }
}

void LegacyClientCrypto::ApplyPass1Decrypt(std::span<uint8_t> buf) const noexcept {
    // Matches VA 0x00408C90 / 0x00408FC0 / 0x004092F0 / 0x00409620.
    const PassOps ops = GetPassOps(variant_, 1);
    const size_t dwords = buf.size() / 4u;
    const size_t tail = buf.size() & 3u;
    const size_t tail_off = dwords * 4u;
    if (dwords > 1u) {
        for (size_t i = dwords - 1u; i >= 1u; --i) {
            const uint32_t prev = ReadU32Le(buf.data() + (i - 1u) * 4u);
            const uint32_t cur = ReadU32Le(buf.data() + i * 4u);
            WriteU32Le(buf.data() + i * 4u, ApplyDword(cur, prev, ops.dword_dec));
        }
    }
    if (dwords >= 1u) {
        const uint32_t cur = ReadU32Le(buf.data());
        WriteU32Le(buf.data(), ApplyDword(cur, state_[0], ops.dword_dec));
    }
    for (size_t j = 0; j < tail; ++j) {
        const size_t key_idx = tail - j;
        buf[tail_off + j] = ApplyByte(buf[tail_off + j], KeyByte(state_[0], key_idx), ops.byte_dec);
    }
}

void LegacyClientCrypto::ApplyPass2Encrypt(std::span<uint8_t> buf) const noexcept {
    // Matches VA 0x00408D30 / 0x00409060 / 0x00409390 / 0x004096C0:
    // processes unaligned dwords backward from (buf + len - 4), then head tail bytes [tail-1..0].
    const PassOps ops = GetPassOps(variant_, 2);
    const size_t dwords = buf.size() / 4u;
    const size_t tail = buf.size() & 3u;
    uint32_t chain = state_[1];
    for (size_t i = 0; i < dwords; ++i) {
        uint8_t* p = buf.data() + buf.size() - 4u - i * 4u;
        const uint32_t v = ReadU32Le(p);
        const uint32_t out = ApplyDword(v, chain, ops.dword_enc);
        WriteU32Le(p, out);
        chain = out;
    }
    for (size_t k = tail; k > 0u; --k) {
        const size_t idx = k - 1u;
        buf[idx] = ApplyByte(buf[idx], KeyByte(state_[1], idx), ops.byte_enc);
    }
}

void LegacyClientCrypto::ApplyPass2Decrypt(std::span<uint8_t> buf) const noexcept {
    // Matches VA 0x00408DB0 / 0x004090E0 / 0x00409410 / 0x00409740.
    const PassOps ops = GetPassOps(variant_, 2);
    const size_t dwords = buf.size() / 4u;
    const size_t tail = buf.size() & 3u;
    uint8_t* p = buf.data() + tail;
    if (dwords > 1u) {
        for (size_t i = 0; i < dwords - 1u; ++i) {
            const uint32_t cur = ReadU32Le(p + i * 4u);
            const uint32_t next = ReadU32Le(p + (i + 1u) * 4u);
            WriteU32Le(p + i * 4u, ApplyDword(cur, next, ops.dword_dec));
        }
    }
    if (dwords >= 1u) {
        uint8_t* last = p + (dwords - 1u) * 4u;
        const uint32_t cur = ReadU32Le(last);
        WriteU32Le(last, ApplyDword(cur, state_[1], ops.dword_dec));
    }
    for (size_t k = tail; k > 0u; --k) {
        const size_t idx = k - 1u;
        buf[idx] = ApplyByte(buf[idx], KeyByte(state_[1], idx), ops.byte_dec);
    }
}

void LegacyClientCrypto::ApplyPass3Encrypt(std::span<uint8_t> buf) const noexcept {
    // Matches VA 0x00408E40 / 0x00409170 / 0x004094A0 / 0x004097D0.
    const PassOps ops = GetPassOps(variant_, 3);
    const size_t dwords = buf.size() / 4u;
    const size_t tail = buf.size() & 3u;
    const size_t tail_off = dwords * 4u;
    for (size_t i = 0; i < dwords; ++i) {
        const uint32_t v = ReadU32Le(buf.data() + i * 4u);
        WriteU32Le(buf.data() + i * 4u, ApplyDword(v, state_[2], ops.dword_enc));
    }
    for (size_t j = 0; j < tail; ++j) {
        const size_t key_idx = tail - j;
        buf[tail_off + j] = ApplyByte(buf[tail_off + j], KeyByte(state_[2], key_idx), ops.byte_enc);
    }
}

void LegacyClientCrypto::ApplyPass3Decrypt(std::span<uint8_t> buf) const noexcept {
    // Matches VA 0x00408EC0 / 0x004091F0 / 0x00409520 / 0x00409850.
    const PassOps ops = GetPassOps(variant_, 3);
    const size_t dwords = buf.size() / 4u;
    const size_t tail = buf.size() & 3u;
    const size_t tail_off = dwords * 4u;
    for (size_t i = 0; i < dwords; ++i) {
        const uint32_t v = ReadU32Le(buf.data() + i * 4u);
        WriteU32Le(buf.data() + i * 4u, ApplyDword(v, state_[2], ops.dword_dec));
    }
    for (size_t j = 0; j < tail; ++j) {
        const size_t key_idx = tail - j;
        buf[tail_off + j] = ApplyByte(buf[tail_off + j], KeyByte(state_[2], key_idx), ops.byte_dec);
    }
}

bool LegacyClientCrypto::Encrypt(std::span<uint8_t> buf) noexcept {
    if (!initialized_ || buf.empty()) return false;
    ShuffleForward(buf);
    if (mode_ == 1u) {
        ApplyPass1Encrypt(buf);
    } else {
        ApplyPass1Encrypt(buf);
        ApplyPass2Encrypt(buf);
        ApplyPass3Encrypt(buf);
    }
    AdvanceLcg();
    UpdateChecksumFold(buf);
    return true;
}

bool LegacyClientCrypto::Decrypt(std::span<uint8_t> buf) noexcept {
    if (!initialized_ || buf.empty()) return false;
    UpdateChecksumFold(buf);
    if (mode_ == 1u) {
        ApplyPass1Decrypt(buf);
    } else {
        ApplyPass3Decrypt(buf);
        ApplyPass2Decrypt(buf);
        ApplyPass1Decrypt(buf);
    }
    ShuffleReverse(buf);
    AdvanceLcg();
    return true;
}

bool LegacyClientCrypto::SealEnvelope(
    std::span<const uint8_t> plaintext,
    std::vector<uint8_t>& out_envelope
) noexcept {
    if (!initialized_ || plaintext.empty() || plaintext.size() > 0x2800u) return false;
    out_envelope.resize(3u + plaintext.size());
    std::memcpy(out_envelope.data() + 3u, plaintext.data(), plaintext.size());
    std::span<uint8_t> enc_span(out_envelope.data() + 3u, plaintext.size());
    if (!Encrypt(enc_span)) return false;
    out_envelope[0] = LastCrc8();
    const uint16_t len = static_cast<uint16_t>(plaintext.size());
    out_envelope[1] = static_cast<uint8_t>(len & 0xFFu);
    out_envelope[2] = static_cast<uint8_t>((len >> 8u) & 0xFFu);
    return true;
}

bool LegacyClientCrypto::OpenEnvelope(
    std::span<const uint8_t> envelope,
    std::vector<uint8_t>& out_plaintext
) noexcept {
    if (!initialized_ || envelope.size() < 4u || envelope.size() > 0x2803u) return false;
    const uint8_t wire_crc = envelope[0];
    const uint16_t wire_len = static_cast<uint16_t>(envelope[1]) |
                              (static_cast<uint16_t>(envelope[2]) << 8u);
    if (wire_len == 0u || static_cast<size_t>(wire_len) != envelope.size() - 3u) return false;
    out_plaintext.assign(envelope.begin() + 3, envelope.end());
    if (!Decrypt(out_plaintext)) return false;
    return LastCrc8() == wire_crc;
}

} // namespace nage64
