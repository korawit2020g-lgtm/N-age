#include "nage64c/net_client.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_map>

namespace nage64c {
namespace {

inline uint16_t ReadU16Le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8u);
}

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
    for (size_t w = 0; w < 3u; ++w) {
        const uint32_t s = state[w];
        idx[w * 4u + 0u] = ((s >> 0u) & 0x0Fu) % m;
        idx[w * 4u + 1u] = ((s >> 8u) & 0x0Fu) % m;
        idx[w * 4u + 2u] = ((s >> 16u) & 0x0Fu) % m;
        idx[w * 4u + 3u] = ((s >> 24u) & 0x0Fu) % m;
    }
    return idx;
}

class WsaScope {
public:
    WsaScope() noexcept {
        WSADATA wsa{};
        ok_ = (::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    }
    ~WsaScope() {
        if (ok_) ::WSACleanup();
    }
    WsaScope(const WsaScope&) = delete;
    WsaScope& operator=(const WsaScope&) = delete;
    [[nodiscard]] bool ok() const noexcept { return ok_; }
private:
    bool ok_ = false;
};

class SocketHandle {
public:
    SocketHandle() = default;
    explicit SocketHandle(SOCKET s) noexcept : s_(s) {}
    ~SocketHandle() { Reset(); }
    SocketHandle(const SocketHandle&) = delete;
    SocketHandle& operator=(const SocketHandle&) = delete;

    void Reset(SOCKET s = INVALID_SOCKET) noexcept {
        if (s_ != INVALID_SOCKET) {
            ::closesocket(s_);
        }
        s_ = s;
    }
    [[nodiscard]] SOCKET get() const noexcept { return s_; }
    [[nodiscard]] bool valid() const noexcept { return s_ != INVALID_SOCKET; }

private:
    SOCKET s_ = INVALID_SOCKET;
};

bool ConnectTcp(const std::string& host, uint16_t port, SocketHandle& out_sock, std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* res = nullptr;
    const std::string port_str = std::to_string(port);
    if (::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0 || res == nullptr) {
        error = "failed to resolve host " + host;
        return false;
    }

    SOCKET s = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) {
        ::freeaddrinfo(res);
        error = "socket() failed";
        return false;
    }
    if (::connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) != 0) {
        const int wsa_err = ::WSAGetLastError();
        ::closesocket(s);
        ::freeaddrinfo(res);
        error = "connect(" + host + ":" + port_str + ") failed WSA=" + std::to_string(wsa_err);
        return false;
    }
    ::freeaddrinfo(res);
    out_sock.Reset(s);
    return true;
}

bool SendAll(SOCKET s, std::span<const uint8_t> bytes) noexcept {
    size_t sent = 0;
    while (sent < bytes.size()) {
        const int n = ::send(
            s,
            reinterpret_cast<const char*>(bytes.data() + sent),
            static_cast<int>(bytes.size() - sent),
            0
        );
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool SendFramedPayload(SOCKET s, std::span<const uint8_t> payload) {
    if (payload.size() > 0xFFFFu) return false;
    std::vector<uint8_t> frame;
    frame.reserve(2u + payload.size());
    const uint16_t len = static_cast<uint16_t>(payload.size());
    frame.push_back(static_cast<uint8_t>(len & 0xFFu));
    frame.push_back(static_cast<uint8_t>((len >> 8u) & 0xFFu));
    frame.insert(frame.end(), payload.begin(), payload.end());
    return SendAll(s, frame);
}

bool RecvOneFrame(SOCKET s, std::vector<uint8_t>& rx, std::vector<uint8_t>& out_payload, int timeout_ms) {
    uint8_t tmp[4096]{};
    PacketView views[1]{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);

    for (;;) {
        if (!rx.empty()) {
            const auto ex = ExtractFrames(rx, views, true);
            if (ex.packet_count > 0u) {
                out_payload.assign(views[0].payload, views[0].payload + views[0].payload_size);
                rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(ex.consumed_bytes));
                return true;
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return false;

        const auto rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const long wait_ms = static_cast<long>(std::min<long long>(rem_ms, 100LL));

        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(s, &fds);
        timeval tv{wait_ms / 1000L, (wait_ms % 1000L) * 1000L};
        const int sel = ::select(0, &fds, nullptr, nullptr, &tv);
        if (sel < 0) return false;
        if (sel == 0) continue;

        const int n = ::recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
        if (n <= 0) return false;
        rx.insert(rx.end(), tmp, tmp + n);
    }
}

bool SealAndSend(SOCKET s, LegacyClientCrypto& crypto, std::span<const uint8_t> plaintext) {
    std::vector<uint8_t> env;
    if (!crypto.SealEnvelope(plaintext, env)) return false;
    return SendFramedPayload(s, env);
}

} // namespace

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
            if (remaining <= 2u) break;
        } else {
            if (remaining < 2u) break;
        }

        const uint16_t payload_size = static_cast<uint16_t>(buffer[consumed]) |
            static_cast<uint16_t>(static_cast<uint16_t>(buffer[consumed + 1u]) << 8u);
        if (remaining - 2u < payload_size) break;

        out_packets[res.packet_count].payload_size = payload_size;
        out_packets[res.packet_count].payload = buffer.data() + consumed + 2u;

        const size_t frame_bytes = static_cast<size_t>(payload_size) + 2u;
        res.payload_bytes += payload_size;
        consumed += frame_bytes;
        remaining -= frame_bytes;
        ++res.packet_count;
    }

    res.consumed_bytes = consumed;
    return res;
}

PacketWriter::PacketWriter(size_t reserve_bytes) {
    buf_.reserve(reserve_bytes);
}

void PacketWriter::WriteU8(uint8_t v) {
    buf_.push_back(v);
}

void PacketWriter::WriteU16(uint16_t v) {
    buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf_.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void PacketWriter::WriteU32(uint32_t v) {
    buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf_.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    buf_.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    buf_.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
}

void PacketWriter::WriteBytes(std::span<const uint8_t> bytes) {
    buf_.insert(buf_.end(), bytes.begin(), bytes.end());
}

void PacketWriter::WriteFixedString(const std::string& text, size_t fixed_len) {
    const size_t copy_len = std::min(text.size(), fixed_len);
    const size_t old_size = buf_.size();
    buf_.resize(old_size + fixed_len, 0u);
    if (copy_len > 0u) {
        std::memcpy(buf_.data() + old_size, text.data(), copy_len);
    }
}

bool PacketWriter::BuildFrame(std::vector<uint8_t>& out_frame) const {
    if (buf_.size() > 0xFFFFu) return false;
    const uint16_t len = static_cast<uint16_t>(buf_.size());
    out_frame.clear();
    out_frame.reserve(2u + buf_.size());
    out_frame.push_back(static_cast<uint8_t>(len & 0xFFu));
    out_frame.push_back(static_cast<uint8_t>((len >> 8u) & 0xFFu));
    out_frame.insert(out_frame.end(), buf_.begin(), buf_.end());
    return true;
}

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
    for (size_t i = 0; i < 4u; ++i) {
        state_[i] = key[i];
        mul_[i] = key[4u + i];
        add_[i] = key[8u + i];
    }
    checksum_ = 0;
    initialized_ = true;
    return true;
}

bool LegacyClientCrypto::InitFromDescriptor(std::span<const uint8_t> descriptor_64b) noexcept {
    if (descriptor_64b.size() < kDescriptorBytes) return false;
    const uint32_t mode = ReadU32Le(descriptor_64b.data() + 0u);
    const uint32_t variant = ReadU32Le(descriptor_64b.data() + 4u);
    const uint32_t shuffle = ReadU32Le(descriptor_64b.data() + 8u);
    const uint32_t keymode = ReadU32Le(descriptor_64b.data() + 12u);
    if ((keymode & 0xF000u) != kKeyModeExplicit) return false;

    std::array<uint32_t, 12> key{};
    for (size_t i = 0; i < 12u; ++i) {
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
    for (size_t i = 0; i < 4u; ++i) {
        const uint32_t a = (rng() % 34000u) + 0x2810u;
        const uint32_t b = (rng() % 30000u) + 0x2810u;
        key[i] = a * b + 5u;
    }
    for (size_t i = 0; i < 4u; ++i) {
        const uint32_t a = (rng() % 15000u) + 0x200u;
        const uint32_t b = (rng() % 10000u) + 0x100u;
        key[4u + i] = a * b * 2u + 1u;
    }
    for (size_t i = 0; i < 4u; ++i) {
        const uint32_t a = (rng() % 5000u) + 0x200u;
        const uint32_t b = (rng() % 1000u) + 0x100u;
        key[8u + i] = a * b * 2u + 1u;
    }
    return Init(3u, variant, enable_shuffle ? kShuffleEnabled : kShuffleDisabled, key);
}

std::array<uint8_t, LegacyClientCrypto::kDescriptorBytes> LegacyClientCrypto::ExportDescriptor() const noexcept {
    std::array<uint8_t, kDescriptorBytes> out{};
    WriteU32Le(out.data() + 0u, mode_);
    WriteU32Le(out.data() + 4u, variant_);
    WriteU32Le(out.data() + 8u, shuffle_flag_);
    WriteU32Le(out.data() + 12u, kKeyModeExplicit);
    for (size_t i = 0; i < 4u; ++i) {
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
    for (size_t i = 0; i < 4u; ++i) {
        state_[i] = mul_[i] * state_[i] + add_[i];
    }
}

void LegacyClientCrypto::UpdateChecksumFold(std::span<const uint8_t> ciphertext) noexcept {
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
    return static_cast<uint8_t>(
        ((checksum_ >> 24u) & 0xFFu) ^
        ((checksum_ >> 16u) & 0xFFu) ^
        ((checksum_ >> 8u) & 0xFFu) ^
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
        const size_t key_idx = tail - j;
        buf[tail_off + j] = ApplyByte(buf[tail_off + j], KeyByte(state_[0], key_idx), ops.byte_enc);
    }
}

void LegacyClientCrypto::ApplyPass1Decrypt(std::span<uint8_t> buf) const noexcept {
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

bool RunConnectTest(ConnectConfig& cfg, ConnectResult& out) {
    out = ConnectResult{};
    auto scrub_password = [&]() {
        if (!cfg.password.empty()) {
            ::SecureZeroMemory(cfg.password.data(), cfg.password.size());
            cfg.password.clear();
        }
    };

    if (cfg.user.empty() || cfg.user.size() > 16u || cfg.password.empty() || cfg.password.size() > 16u) {
        scrub_password();
        out.error = "username and password must be 1..16 bytes";
        return false;
    }

    WsaScope wsa;
    if (!wsa.ok()) {
        scrub_password();
        out.error = "WSAStartup failed";
        return false;
    }

    // --- Phase 1: Login Server ---
    SocketHandle login_sock;
    if (!ConnectTcp(cfg.host, cfg.login_port, login_sock, out.error)) {
        scrub_password();
        return false;
    }

    std::vector<uint8_t> rx, pkt;
    if (!RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) ||
        pkt.size() != LegacyClientCrypto::kHandshakeBytes ||
        ReadU16Le(pkt.data()) != 0x292Bu) {
        scrub_password();
        out.error = "expected 66B 0x292B login handshake";
        return false;
    }

    LegacyClientCrypto login_crypto;
    if (!login_crypto.InitFromDescriptor(std::span<const uint8_t>(pkt.data() + 2u, 64u))) {
        scrub_password();
        out.error = "failed to initialize login crypto from 0x292B";
        return false;
    }
    out.login_variant = login_crypto.variant();

    // Build and seal 0x2711 LOGIN_REQ, then immediately wipe both plaintext and cfg.password.
    std::array<uint8_t, 36> login_req{};
    login_req[0] = 0x11u;
    login_req[1] = 0x27u;
    login_req[2] = static_cast<uint8_t>(cfg.user.size());
    login_req[3] = static_cast<uint8_t>(cfg.password.size());
    std::memcpy(login_req.data() + 4u, cfg.user.data(), cfg.user.size());
    std::memcpy(login_req.data() + 20u, cfg.password.data(), cfg.password.size());

    const bool sent_login = SealAndSend(login_sock.get(), login_crypto, login_req);
    ::SecureZeroMemory(login_req.data(), login_req.size());
    scrub_password();
    if (!sent_login) {
        out.error = "failed to send encrypted 0x2711 login request";
        return false;
    }

    if (!RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() < 2u) {
        out.error = "timeout waiting for 0x2712 login reply";
        return false;
    }
    const uint16_t login_op = ReadU16Le(pkt.data());
    if (login_op == 0x2713u) {
        const uint16_t code = pkt.size() >= 4u ? ReadU16Le(pkt.data() + 2u) : 0u;
        out.error = "login rejected (0x2713) code=" + std::to_string(code);
        return false;
    }
    if (login_op != 0x2712u || pkt.size() < 8u) {
        out.error = "expected 0x2712 login ok packet";
        return false;
    }
    out.prop_id = ReadU32Le(pkt.data() + 3u);
    out.char_count = pkt[7];

    // Expect 0x0009 version check
    if (!RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) ||
        pkt.size() != 6u || ReadU16Le(pkt.data()) != 0x0009u) {
        out.error = "expected 6B 0x0009 version check";
        return false;
    }
    out.server_version = ReadU32Le(pkt.data() + 2u);

    // Send encrypted 0x000A (version OK) + encrypted 0x2717 (select slot)
    const std::array<uint8_t, 2> ver_ok{0x0Au, 0x00u};
    const std::array<uint8_t, 3> sel_req{0x17u, 0x27u, cfg.slot};
    if (!SealAndSend(login_sock.get(), login_crypto, ver_ok) ||
        !SealAndSend(login_sock.get(), login_crypto, sel_req)) {
        out.error = "failed to send 0x000A / 0x2717";
        return false;
    }

    if (!RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() < 2u) {
        out.error = "timeout waiting for 0x271A map selection";
        return false;
    }
    if (ReadU16Le(pkt.data()) == 0x2719u) {
        const uint16_t code = pkt.size() >= 4u ? ReadU16Le(pkt.data() + 2u) : 0u;
        out.error = "character select rejected (0x2719) code=" + std::to_string(code);
        return false;
    }
    if (ReadU16Le(pkt.data()) != 0x271Au || pkt.size() != 3u) {
        out.error = "expected 3B 0x271A map packet";
        return false;
    }
    out.selected_map = pkt[2];

    // Send encrypted 0x0BBC (enter game request) -> receive 0x0BBD (37B agent ticket)
    const std::array<uint8_t, 3> enter_req{0xBCu, 0x0Bu, 0x02u};
    if (!SealAndSend(login_sock.get(), login_crypto, enter_req)) {
        out.error = "failed to send 0x0BBC enter-game request";
        return false;
    }
    if (!RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() < 2u) {
        out.error = "timeout waiting for 0x0BBD agent ticket";
        return false;
    }
    if (ReadU16Le(pkt.data()) == 0x0BBEu) {
        const uint16_t code = pkt.size() >= 4u ? ReadU16Le(pkt.data() + 2u) : 0u;
        out.error = "enter-game rejected (0x0BBE) code=" + std::to_string(code);
        return false;
    }
    if (ReadU16Le(pkt.data()) != 0x0BBDu || pkt.size() != 37u) {
        out.error = "expected 37B 0x0BBD agent ticket";
        return false;
    }

    out.char_id = ReadU32Le(pkt.data() + 2u);
    std::array<uint32_t, 4> handoff_keys{};
    for (size_t i = 0; i < 4u; ++i) {
        handoff_keys[i] = ReadU32Le(pkt.data() + 6u + i * 4u);
    }
    out.agent_ip.assign(reinterpret_cast<const char*>(pkt.data() + 22u), 15u);
    while (!out.agent_ip.empty() && out.agent_ip.back() == '\0') {
        out.agent_ip.pop_back();
    }
    login_sock.Reset();

    // --- Phase 2: Agent / Peer Hub -> Map Server ---
    const std::string& target_agent_host = out.agent_ip.empty() ? cfg.host : out.agent_ip;
    SocketHandle agent_sock;
    if (!ConnectTcp(target_agent_host, cfg.agent_port, agent_sock, out.error)) {
        return false;
    }

    PacketWriter bc2(22);
    bc2.WriteU16(0x0BC2u);
    bc2.WriteU32(out.char_id);
    for (uint32_t k : handoff_keys) {
        bc2.WriteU32(k);
    }
    if (!SendFramedPayload(agent_sock.get(), bc2.payload())) {
        out.error = "failed to send 0x0BC2 agent handoff";
        return false;
    }

    std::vector<uint8_t> arx;
    if (!RecvOneFrame(agent_sock.get(), arx, pkt, cfg.timeout_ms) ||
        pkt.size() != LegacyClientCrypto::kHandshakeBytes ||
        ReadU16Le(pkt.data()) != 0x0BC3u) {
        out.error = "expected 66B 0x0BC3 agent crypto handshake";
        return false;
    }

    LegacyClientCrypto agent_crypto;
    if (!agent_crypto.InitFromDescriptor(std::span<const uint8_t>(pkt.data() + 2u, 64u))) {
        out.error = "failed to initialize agent crypto from 0x0BC3";
        return false;
    }
    out.agent_variant = agent_crypto.variant();

    // Expect 0x0C32 (2760B) Enter World
    constexpr size_t kEnterWorldSize = 2760u;
    if (!RecvOneFrame(agent_sock.get(), arx, pkt, cfg.timeout_ms) ||
        pkt.size() != kEnterWorldSize ||
        ReadU16Le(pkt.data()) != 0x0C32u) {
        out.error = "expected 2760B 0x0C32 enter-world packet";
        return false;
    }

    out.enter_x = static_cast<float>(ReadU16Le(pkt.data() + 7u)) / 20.0f;
    out.enter_z = static_cast<float>(ReadU16Le(pkt.data() + 9u)) / 20.0f;
    out.enter_map = pkt[0x0Du];
    out.enter_money = ReadU32Le(pkt.data() + 0x16u);
    out.char_level = ReadU16Le(pkt.data() + 0x1Au);
    out.enter_hp = ReadU32Le(pkt.data() + 0x2Eu);
    const uint8_t name_len = std::min<uint8_t>(pkt[0x6Fu], 16u);
    out.char_name.assign(reinterpret_cast<const char*>(pkt.data() + 0x70u), name_len);

    // Send encrypted 0x0C20 keepalive ping and observe ack + initial AOI/presence packets
    PacketWriter ping(6);
    ping.WriteU16(0x0C20u);
    ping.WriteU32(0u);
    if (!SealAndSend(agent_sock.get(), agent_crypto, ping.payload())) {
        out.error = "failed to send encrypted 0x0C20 ping";
        return false;
    }

    const auto wait_end = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::min(cfg.timeout_ms, 3000));
    while (std::chrono::steady_clock::now() < wait_end) {
        if (!RecvOneFrame(agent_sock.get(), arx, pkt, 300)) {
            if (out.ping_acked) break;
            continue;
        }
        ++out.world_frames_seen;
        if (pkt.size() >= 2u && ReadU16Le(pkt.data()) == 0x0C20u) {
            out.ping_acked = (pkt.size() == 4u && pkt[2] == 0x01u && pkt[3] == 0x00u);
            break;
        }
    }

    agent_sock.Reset();
    out.ok = true;
    return true;
}

struct LiveWorldClient::Impl {
    struct PendingStat { uint8_t which = 0; };
    struct PendingBuy { uint16_t item_id = 0; uint8_t slot = 0; uint8_t count = 0; };
    struct PendingSell { uint8_t slot = 0; uint8_t count = 0; };
    struct PendingUse { uint8_t slot = 0; };
    struct PendingLoot { bool is_money = false; uint32_t money = 0; uint8_t slot = 0; };

    std::atomic<bool> stop{false};
    std::thread worker;
    mutable std::mutex mu;
    LiveSnapshot snap;
    std::unordered_map<uint32_t, LiveEntity> by_id;
    std::unordered_map<uint32_t, GroundDropView> drops_by_handle;
    std::vector<PendingStat> pending_stats;
    std::vector<PendingBuy> pending_buys;
    std::vector<PendingSell> pending_sells;
    std::vector<PendingUse> pending_uses;
    std::vector<PendingLoot> pending_loots;
    std::vector<std::vector<uint8_t>> tx_queue;

    void Publish() {
        snap.entities.clear();
        snap.entities.reserve(by_id.size());
        for (const auto& [_, e] : by_id) snap.entities.push_back(e);
    }

    void PublishDrops() {
        snap.ground_drops.clear();
        snap.ground_drops.reserve(drops_by_handle.size());
        for (const auto& [_, d] : drops_by_handle) snap.ground_drops.push_back(d);
    }

    void PushChat(std::string line) {
        snap.recent_chat.push_back(std::move(line));
        if (snap.recent_chat.size() > 8u) {
            snap.recent_chat.erase(snap.recent_chat.begin());
        }
    }

    void PushFloat(float x, float z, std::string text, uint32_t rgb) {
        snap.floats.push_back(FloatingText{x, z, std::move(text), rgb, 0.0f, 1.5f});
        if (snap.floats.size() > 16u) snap.floats.erase(snap.floats.begin());
    }
};

LiveWorldClient::~LiveWorldClient() {
    Stop();
}

void LiveWorldClient::Stop() {
    if (!impl_) return;
    impl_->stop.store(true);
    if (impl_->worker.joinable()) impl_->worker.join();
    delete impl_;
    impl_ = nullptr;
}

void LiveWorldClient::SendWalk(float tx, float tz) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    auto coord = [](float v) -> uint16_t {
        const float c = std::clamp(v * 20.0f, 0.0f, 65535.0f);
        return static_cast<uint16_t>(c);
    };
    PacketWriter w(14);
    w.WriteU16(0x28C2u);
    w.WriteU16(0u);
    w.WriteU16(coord(impl_->snap.self_x));
    w.WriteU16(coord(impl_->snap.self_z));
    w.WriteU16(coord(tx));
    w.WriteU16(coord(tz));
    w.WriteU16(0u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    const float dx = tx - impl_->snap.self_x;
    const float dz = tz - impl_->snap.self_z;
    if (dx * dx + dz * dz > 0.01f) {
        const float ang = std::atan2(dx, dz);
        const int d = static_cast<int>(std::lround(ang * (32.0f / 6.2831853f)));
        impl_->snap.self_dir = static_cast<uint8_t>((d % 32 + 32) % 32);
    }
    impl_->snap.self_tx = tx;
    impl_->snap.self_tz = tz;
    impl_->snap.self_moving = true;
    ++impl_->snap.walk_sent;
}

void LiveWorldClient::SendAddStat(uint8_t which) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.lv_points == 0u) return;
    static constexpr uint16_t kOps[4] = {0x2790u, 0x2793u, 0x2A24u, 0x2A2Au}; // STR, DEX, ESP, SPT
    if (which >= 4u) return;
    PacketWriter w(2);
    w.WriteU16(kOps[which]);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->pending_stats.push_back({which});
    --impl_->snap.lv_points;
    if (which == 0) ++impl_->snap.stat_str;
    else if (which == 1) ++impl_->snap.stat_dex;
    else if (which == 2) ++impl_->snap.stat_esp;
    else ++impl_->snap.stat_spt;
}

void LiveWorldClient::SendOpenShop(uint32_t npc_id) {
    if (!impl_ || npc_id == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    impl_->snap.shop_npc_id = npc_id;
    impl_->snap.shop_items.clear();
    impl_->snap.shop_selected = 0;
    if (auto it = impl_->by_id.find(npc_id); it != impl_->by_id.end()) {
        impl_->snap.shop_npc_name = it->second.name;
    } else {
        impl_->snap.shop_npc_name = "NPC #" + std::to_string(npc_id);
    }
    PacketWriter w(6);
    w.WriteU16(0x27DDu);
    w.WriteU32(npc_id);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendBuyItem(size_t shop_idx, uint8_t count) {
    if (!impl_ || count == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.shop_npc_id == 0u || shop_idx >= impl_->snap.shop_items.size()) return;
    const uint16_t item_id = impl_->snap.shop_items[shop_idx].id;
    // Prefer stacking into matching slot, otherwise first empty bag slot.
    int chosen = -1;
    for (int i = 0; i < 18; ++i) {
        if (impl_->snap.bag[static_cast<size_t>(i)].id == item_id &&
            impl_->snap.bag[static_cast<size_t>(i)].count + count <= 9u) {
            chosen = i;
            break;
        }
    }
    if (chosen < 0) {
        for (int i = 0; i < 18; ++i) {
            if (impl_->snap.bag[static_cast<size_t>(i)].id == 0u) { chosen = i; break; }
        }
    }
    if (chosen < 0) {
        impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "BAG FULL", 0xFF8060u);
        return;
    }
    PacketWriter w(11);
    w.WriteU16(0x274Du);
    w.WriteU32(impl_->snap.shop_npc_id);
    w.WriteU16(item_id);
    w.WriteU8(count);
    w.WriteU8(0u);
    w.WriteU8(static_cast<uint8_t>(chosen));
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->pending_buys.push_back({item_id, static_cast<uint8_t>(chosen), count});
}

void LiveWorldClient::SendSellBagSlot(uint8_t bag_slot, uint8_t count) {
    if (!impl_ || bag_slot >= 18u || count == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.shop_npc_id == 0u) return;
    const auto& sl = impl_->snap.bag[bag_slot];
    if (sl.id == 0u) return;
    const uint8_t qty = static_cast<uint8_t>(std::min<uint16_t>(count, std::max<uint16_t>(sl.count, 1u)));
    PacketWriter w(15);
    w.WriteU16(0x274Eu);
    w.WriteU32(impl_->snap.shop_npc_id);
    w.WriteU16(sl.id);
    w.WriteU32(sl.serial);
    w.WriteU8(qty);
    w.WriteU8(0u);
    w.WriteU8(bag_slot);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->pending_sells.push_back({bag_slot, qty});
}

void LiveWorldClient::SendUseBagSlot(uint8_t bag_slot) {
    if (!impl_ || bag_slot >= 18u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.bag[bag_slot].id == 0u) return;
    PacketWriter w(4);
    w.WriteU16(0x2722u);
    w.WriteU8(bag_slot);
    w.WriteU8(0u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->pending_uses.push_back({bag_slot});
}

void LiveWorldClient::SendPickUpNearest() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->drops_by_handle.empty()) return;
    const GroundDropView* best = nullptr;
    float best_d2 = 100.0f; // 10m server pickup range
    for (const auto& [_, d] : impl_->drops_by_handle) {
        const float dx = d.x - impl_->snap.self_x, dz = d.z - impl_->snap.self_z;
        const float d2 = dx * dx + dz * dz;
        if (d2 <= best_d2) { best_d2 = d2; best = &d; }
    }
    if (!best) return;
    if (best->item_id == 0u) {
        PacketWriter w(10);
        w.WriteU16(0x2747u);
        w.WriteU32(best->handle);
        w.WriteU32(best->money);
        impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
        impl_->pending_loots.push_back({true, best->money, 0u});
    } else {
        int empty = -1;
        for (int i = 0; i < 18; ++i) {
            if (impl_->snap.bag[static_cast<size_t>(i)].id == 0u) { empty = i; break; }
        }
        if (empty < 0) {
            impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "BAG FULL", 0xFF8060u);
            return;
        }
        PacketWriter w(13);
        w.WriteU16(0x2753u);
        w.WriteU16(best->item_id);
        w.WriteU32(best->serial);
        w.WriteU8(static_cast<uint8_t>(empty));
        w.WriteU32(best->handle);
        impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
        impl_->pending_loots.push_back({false, 0u, static_cast<uint8_t>(empty)});
    }
}

void LiveWorldClient::SelectShopIndex(int delta, bool absolute) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    const int n = static_cast<int>(impl_->snap.shop_items.size());
    if (n <= 0) { impl_->snap.shop_selected = 0; return; }
    const int next = absolute ? delta : (impl_->snap.shop_selected + delta);
    impl_->snap.shop_selected = std::clamp(next, 0, n - 1);
}

void LiveWorldClient::SelectBagIndex(int delta, bool absolute) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    const int next = absolute ? delta : (impl_->snap.bag_selected + delta);
    impl_->snap.bag_selected = std::clamp(next, 0, 17);
}

void LiveWorldClient::SendHospitalHeal() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(2);
    w.WriteU16(0x292Cu);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::CloseShop() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (impl_->snap.shop_npc_id != 0u) {
        PacketWriter w(6);
        w.WriteU16(0x27E0u);
        w.WriteU32(impl_->snap.shop_npc_id);
        impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    }
    impl_->snap.shop_npc_id = 0u;
    impl_->snap.shop_items.clear();
}

void LiveWorldClient::SelectTarget(uint32_t target_id) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->snap.target_id = target_id;
}

void LiveWorldClient::CastSkillSlot(int slot_1to5) {
    if (!impl_ || slot_1to5 < 1 || slot_1to5 > 5) return;
    uint32_t target = 0;
    uint16_t sk = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        if (!impl_->snap.connected) return;
        sk = impl_->snap.skill_keys[static_cast<size_t>(slot_1to5 - 1)];
        target = impl_->snap.target_id ? impl_->snap.target_id : impl_->snap.self_id;
    }
    if (sk != 0u && target != 0u) SendAttack(target, sk);
}

void LiveWorldClient::TickMovement(float dt_sec) {
    if (!impl_ || dt_sec <= 0.0f) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    auto step_toward = [dt_sec](float& x, float& z, float tx, float tz, float spd, bool& moving) {
        if (!moving) return;
        const float dx = tx - x, dz = tz - z;
        const float dist = std::sqrt(dx * dx + dz * dz);
        const float step = std::max(0.5f, spd) * dt_sec;
        if (dist <= step) { x = tx; z = tz; moving = false; }
        else { x += (dx / dist) * step; z += (dz / dist) * step; }
    };
    step_toward(impl_->snap.self_x, impl_->snap.self_z, impl_->snap.self_tx, impl_->snap.self_tz,
                6.5f, impl_->snap.self_moving);
    for (auto it = impl_->snap.floats.begin(); it != impl_->snap.floats.end();) {
        it->age += dt_sec;
        if (it->age >= it->duration) it = impl_->snap.floats.erase(it);
        else ++it;
    }
    bool any = false;
    for (auto& [_, e] : impl_->by_id) {
        if (!e.moving) continue;
        step_toward(e.x, e.z, e.tx, e.tz, e.speed, e.moving);
        any = true;
    }
    if (any) impl_->Publish();
}

void LiveWorldClient::SendStop(uint8_t dir) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    auto coord = [](float v) -> uint16_t {
        const float c = std::clamp(v * 20.0f, 0.0f, 65535.0f);
        return static_cast<uint16_t>(c);
    };
    PacketWriter w(7);
    w.WriteU16(0x0BF5u);
    w.WriteU8(dir & 31u);
    w.WriteU16(coord(impl_->snap.self_x));
    w.WriteU16(coord(impl_->snap.self_z));
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendChat(const std::string& text) {
    if (!impl_ || text.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    const size_t n = std::min<size_t>(text.size(), 120u);
    PacketWriter w(3u + n);
    w.WriteU16(0x0BF9u);
    w.WriteU8(static_cast<uint8_t>(n));
    w.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), n));
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    ++impl_->snap.chat_sent;
    impl_->PushChat("[you] " + text.substr(0, n));
}

void LiveWorldClient::SendAttack(uint32_t target_id, uint16_t act_no) {
    if (!impl_ || target_id == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(19);
    w.WriteU16(0x291Bu);
    w.WriteU32(target_id);
    w.WriteU16(act_no);
    w.WriteU32(0u);
    w.WriteU32(0u);
    w.WriteU16(0u);
    w.WriteU8(0u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    ++impl_->snap.hit_sent;
}

LiveSnapshot LiveWorldClient::Snapshot() const {
    if (!impl_) return {};
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->snap;
}

bool LiveWorldClient::Start(ConnectConfig cfg, std::string& error) {
    Stop();
    impl_ = new Impl();
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->snap.status = "connecting...";
    }
    impl_->worker = std::thread([this, cfg = std::move(cfg)]() mutable {
        auto scrub_password = [&]() {
            if (!cfg.password.empty()) {
                ::SecureZeroMemory(cfg.password.data(), cfg.password.size());
                cfg.password.clear();
            }
        };
        if (cfg.user.empty() || cfg.user.size() > 16u || cfg.password.empty() || cfg.password.size() > 16u) {
            scrub_password();
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "invalid credentials length";
            return;
        }
        WsaScope wsa;
        if (!wsa.ok()) {
            scrub_password();
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "WSAStartup failed";
            return;
        }
        std::string err;
        SocketHandle login_sock;
        if (!ConnectTcp(cfg.host, cfg.login_port, login_sock, err)) {
            scrub_password();
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "login connect failed: " + err;
            return;
        }
        std::vector<uint8_t> rx, pkt;
        LegacyClientCrypto lcrypto;
        if (!RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) ||
            pkt.size() != LegacyClientCrypto::kHandshakeBytes ||
            ReadU16Le(pkt.data()) != 0x292Bu ||
            !lcrypto.InitFromDescriptor(std::span<const uint8_t>(pkt.data() + 2u, 64u))) {
            scrub_password();
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "login handshake failed";
            return;
        }
        std::array<uint8_t, 36> login_req{};
        login_req[0] = 0x11u;
        login_req[1] = 0x27u;
        login_req[2] = static_cast<uint8_t>(cfg.user.size());
        login_req[3] = static_cast<uint8_t>(cfg.password.size());
        std::memcpy(login_req.data() + 4u, cfg.user.data(), cfg.user.size());
        std::memcpy(login_req.data() + 20u, cfg.password.data(), cfg.password.size());
        const bool sent_login = SealAndSend(login_sock.get(), lcrypto, login_req);
        ::SecureZeroMemory(login_req.data(), login_req.size());
        scrub_password();
        if (!sent_login ||
            !RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() < 8u ||
            ReadU16Le(pkt.data()) != 0x2712u) {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "login auth failed";
            return;
        }
        // Expect 6B 0x0009 version check before sending 0x000A + 0x2717.
        if (!RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) ||
            pkt.size() != 6u || ReadU16Le(pkt.data()) != 0x0009u) {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "version check 0x0009 failed";
            return;
        }
        const std::array<uint8_t, 2> ver_ok{0x0Au, 0x00u};
        const std::array<uint8_t, 3> sel_req{0x17u, 0x27u, cfg.slot};
        if (!SealAndSend(login_sock.get(), lcrypto, ver_ok) ||
            !SealAndSend(login_sock.get(), lcrypto, sel_req) ||
            !RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) ||
            pkt.size() != 3u || ReadU16Le(pkt.data()) != 0x271Au) {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "char select failed";
            return;
        }
        const std::array<uint8_t, 3> enter_req{0xBCu, 0x0Bu, 0x02u};
        if (!SealAndSend(login_sock.get(), lcrypto, enter_req) ||
            !RecvOneFrame(login_sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() != 37u ||
            ReadU16Le(pkt.data()) != 0x0BBDu) {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "enter ticket failed";
            return;
        }
        const uint32_t char_id = ReadU32Le(pkt.data() + 2u);
        std::array<uint32_t, 4> hkeys{};
        for (size_t i = 0; i < 4u; ++i) hkeys[i] = ReadU32Le(pkt.data() + 6u + i * 4u);
        std::string aip(reinterpret_cast<const char*>(pkt.data() + 22u), 15u);
        while (!aip.empty() && aip.back() == '\0') aip.pop_back();
        login_sock.Reset();

        SocketHandle agent_sock;
        if (!ConnectTcp(aip.empty() ? cfg.host : aip, cfg.agent_port, agent_sock, err)) {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "agent connect failed: " + err;
            return;
        }
        PacketWriter bc2(22);
        bc2.WriteU16(0x0BC2u);
        bc2.WriteU32(char_id);
        for (uint32_t k : hkeys) bc2.WriteU32(k);
        std::vector<uint8_t> arx;
        if (!SendFramedPayload(agent_sock.get(), bc2.payload()) ||
            !RecvOneFrame(agent_sock.get(), arx, pkt, cfg.timeout_ms) || pkt.size() != 66u ||
            ReadU16Le(pkt.data()) != 0x0BC3u) {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "agent handshake failed";
            return;
        }
        LegacyClientCrypto acrypto;
        if (!acrypto.InitFromDescriptor(std::span<const uint8_t>(pkt.data() + 2u, 64u)) ||
            !RecvOneFrame(agent_sock.get(), arx, pkt, cfg.timeout_ms) || pkt.size() != 2760u ||
            ReadU16Le(pkt.data()) != 0x0C32u) {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.status = "enter-world 0x0C32 failed";
            return;
        }
        {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->snap.connected = true;
            impl_->snap.self_id = char_id;
            impl_->snap.self_dir = pkt[0x06u] & 0x1Fu;
            impl_->snap.self_x = static_cast<float>(ReadU16Le(pkt.data() + 7u)) / 20.0f;
            impl_->snap.self_z = static_cast<float>(ReadU16Le(pkt.data() + 9u)) / 20.0f;
            impl_->snap.self_tx = impl_->snap.self_x;
            impl_->snap.self_tz = impl_->snap.self_z;
            impl_->snap.self_map = pkt[0x0Du];
            impl_->snap.self_money = ReadU32Le(pkt.data() + 0x16u);
            impl_->snap.self_lv = ReadU16Le(pkt.data() + 0x1Au);
            std::memcpy(&impl_->snap.self_exp, pkt.data() + 0x1Cu, 8u);
            impl_->snap.stat_str = ReadU16Le(pkt.data() + 0x24u);
            impl_->snap.stat_dex = ReadU16Le(pkt.data() + 0x26u);
            impl_->snap.stat_int = ReadU16Le(pkt.data() + 0x28u);
            impl_->snap.stat_esp = ReadU16Le(pkt.data() + 0x2Au);
            impl_->snap.stat_spt = ReadU16Le(pkt.data() + 0x2Cu);
            impl_->snap.self_hp = ReadU32Le(pkt.data() + 0x2Eu);
            impl_->snap.self_max_hp = std::max<uint32_t>(impl_->snap.self_hp, 1u);
            impl_->snap.self_sp = ReadU16Le(pkt.data() + 0x32u);
            impl_->snap.self_stm = ReadU16Le(pkt.data() + 0x34u);
            impl_->snap.lv_points = ReadU16Le(pkt.data() + 0x3Eu);
            impl_->snap.license = pkt[0x83u];
            impl_->snap.ec_level = pkt[0x84u];
            impl_->snap.base_skill = pkt[0x8Fu];
            impl_->snap.sk_points = ReadU16Le(pkt.data() + 0x90u);
            std::memcpy(impl_->snap.skill_keys.data(), pkt.data() + 0xAFu, impl_->snap.skill_keys.size());
            auto parse_slot = [&](size_t off) -> ItemSlotView {
                ItemSlotView it{};
                it.id = ReadU16Le(pkt.data() + off);
                it.serial = ReadU32Le(pkt.data() + off + 2u);
                it.count = it.id == 0u ? 0u : std::max<uint16_t>(ReadU16Le(pkt.data() + off + 56u), 1u);
                return it;
            };
            for (size_t i = 0; i < 9u; ++i) impl_->snap.equip[i] = parse_slot(0xBBu + i * 60u);
            for (size_t i = 0; i < 18u; ++i) impl_->snap.bag[i] = parse_slot(0x2E7u + i * 60u);
            const uint8_t nlen = std::min<uint8_t>(pkt[0x6Fu], 16u);
            impl_->snap.self_name.assign(reinterpret_cast<const char*>(pkt.data() + 0x70u), nlen);
            impl_->snap.status = "LIVE";
        }
        auto last_ping = std::chrono::steady_clock::now();
        while (!impl_->stop.load()) {
            // Flush queued C2S walk / stop / chat / attack commands.
            std::vector<std::vector<uint8_t>> pending;
            {
                std::lock_guard<std::mutex> lock(impl_->mu);
                if (!impl_->tx_queue.empty()) pending.swap(impl_->tx_queue);
            }
            bool send_ok = true;
            for (const auto& payload : pending) {
                if (!SealAndSend(agent_sock.get(), acrypto, payload)) { send_ok = false; break; }
            }
            if (!send_ok) break;

            if (std::chrono::steady_clock::now() - last_ping > std::chrono::seconds(5)) {
                PacketWriter ping(6);
                ping.WriteU16(0x0C20u);
                ping.WriteU32(0u);
                if (!SealAndSend(agent_sock.get(), acrypto, ping.payload())) break;
                last_ping = std::chrono::steady_clock::now();
            }
            if (!RecvOneFrame(agent_sock.get(), arx, pkt, 100)) continue;
            if (pkt.size() < 2u) continue;
            const uint16_t op = ReadU16Le(pkt.data());
            std::lock_guard<std::mutex> lock(impl_->mu);
            if (op == 0x0BE5u && pkt.size() == 135u) {
                LiveEntity e{};
                e.moving = (ReadU16Le(pkt.data() + 2u) == 0x0D7Eu);
                e.id = ReadU32Le(pkt.data() + 4u);
                e.model = pkt[12u];
                const uint8_t attr = pkt[13u];
                e.kind = ((attr & 0xF0u) == 0u) ? LiveEntityKind::Player
                       : (attr == 0x1Fu)        ? LiveEntityKind::Npc
                                                : LiveEntityKind::Monster;
                e.dir = pkt[14u] & 0x1Fu;
                e.speed = std::max(0.5f, static_cast<float>(ReadU16Le(pkt.data() + 16u)) * 0.1f);
                e.x = static_cast<float>(ReadU16Le(pkt.data() + 18u)) / 20.0f;
                e.z = static_cast<float>(ReadU16Le(pkt.data() + 20u)) / 20.0f;
                e.tx = static_cast<float>(ReadU16Le(pkt.data() + 22u)) / 20.0f;
                e.tz = static_cast<float>(ReadU16Le(pkt.data() + 24u)) / 20.0f;
                e.hp = ReadU32Le(pkt.data() + 26u);
                e.max_hp = std::max(e.hp, ReadU32Le(pkt.data() + 30u));
                const uint8_t nlen = std::min<uint8_t>(pkt[0x42u], 16u);
                e.name.assign(reinterpret_cast<const char*>(pkt.data() + 0x43u), nlen);
                impl_->by_id[e.id] = std::move(e);
                impl_->Publish();
            } else if (op == 0x0BE6u && pkt.size() >= 6u) {
                impl_->by_id.erase(ReadU32Le(pkt.data() + 2u));
                impl_->Publish();
            } else if (op == 0x0D7Eu && pkt.size() >= 16u) {
                // Exact EncodeEntityWalk offsets: +6 speed*10, +8 x*20, +10 z*20, +12 tx*20, +14 tz*20
                const uint32_t eid = ReadU32Le(pkt.data() + 2u);
                auto it = impl_->by_id.find(eid);
                if (it != impl_->by_id.end()) {
                    it->second.speed = std::max(0.5f, static_cast<float>(ReadU16Le(pkt.data() + 6u)) * 0.1f);
                    it->second.x = static_cast<float>(ReadU16Le(pkt.data() + 8u)) / 20.0f;
                    it->second.z = static_cast<float>(ReadU16Le(pkt.data() + 10u)) / 20.0f;
                    it->second.tx = static_cast<float>(ReadU16Le(pkt.data() + 12u)) / 20.0f;
                    it->second.tz = static_cast<float>(ReadU16Le(pkt.data() + 14u)) / 20.0f;
                    it->second.moving = true;
                    const float dx = it->second.tx - it->second.x, dz = it->second.tz - it->second.z;
                    if (dx * dx + dz * dz > 0.01f) {
                        const int d = static_cast<int>(std::lround(std::atan2(dx, dz) * (32.0f / 6.2831853f)));
                        it->second.dir = static_cast<uint8_t>((d % 32 + 32) % 32);
                    }
                    impl_->Publish();
                }
            } else if (op == 0x0BF5u && pkt.size() >= 11u) {
                // Exact EncodeEntityStop offsets: +6 dir, +7 x*20, +9 z*20
                const uint32_t eid = ReadU32Le(pkt.data() + 2u);
                auto it = impl_->by_id.find(eid);
                if (it != impl_->by_id.end()) {
                    it->second.dir = pkt[6u] & 0x1Fu;
                    it->second.x = static_cast<float>(ReadU16Le(pkt.data() + 7u)) / 20.0f;
                    it->second.z = static_cast<float>(ReadU16Le(pkt.data() + 9u)) / 20.0f;
                    it->second.tx = it->second.x;
                    it->second.tz = it->second.z;
                    it->second.moving = false;
                    impl_->Publish();
                }
            } else if (op == 0x0BF9u && pkt.size() >= 7u) {
                const uint32_t sid = ReadU32Le(pkt.data() + 2u);
                const uint8_t mlen = pkt[6u];
                if (7u + mlen <= pkt.size()) {
                    std::string msg(reinterpret_cast<const char*>(pkt.data() + 7u), mlen);
                    std::string who = std::to_string(sid);
                    if (sid == impl_->snap.self_id) who = impl_->snap.self_name;
                    else if (auto it = impl_->by_id.find(sid); it != impl_->by_id.end() && !it->second.name.empty()) who = it->second.name;
                    impl_->PushChat(who + ": " + msg);
                }
            } else if (op == 0x291Cu && pkt.size() >= 26u) {
                const uint32_t tid = ReadU32Le(pkt.data() + 2u);
                const uint32_t rem_hp = ReadU32Le(pkt.data() + 17u);
                const bool crit = (pkt[25u] != 0u);
                float fx = impl_->snap.self_x, fz = impl_->snap.self_z;
                uint32_t dmg = 0;
                if (auto it = impl_->by_id.find(tid); it != impl_->by_id.end()) {
                    if (it->second.hp > rem_hp) dmg = it->second.hp - rem_hp;
                    it->second.hp = rem_hp;
                    fx = it->second.x; fz = it->second.z;
                    impl_->Publish();
                }
                ++impl_->snap.hit_events;
                std::string msg = dmg > 0 ? ("-" + std::to_string(dmg) + (crit ? " CRIT!" : "")) : ("HP " + std::to_string(rem_hp));
                impl_->PushFloat(fx, fz, msg, crit ? 0xFFE040u : 0xFF6040u);
                impl_->snap.last_combat = (dmg > 0 ? ("HIT -" + std::to_string(dmg)) : ("HIT hp=" + std::to_string(rem_hp))) +
                                          (crit ? " CRIT!" : "");
            } else if (op == 0x291Du) {
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "MISS", 0xC8C8C8u);
                impl_->snap.last_combat = "MISS";
            } else if (op == 0x291Fu && pkt.size() >= 12u) {
                const uint32_t hp_left = ReadU32Le(pkt.data() + 8u);
                if (hp_left < impl_->snap.self_hp) {
                    impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z,
                                     "-" + std::to_string(impl_->snap.self_hp - hp_left), 0xFF4040u);
                }
                impl_->snap.self_hp = hp_left;
            } else if (op == 0x28A3u && pkt.size() >= 10u) {
                uint64_t gain = 0;
                std::memcpy(&gain, pkt.data() + 2u, 8u);
                impl_->snap.self_exp += gain;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "EXP +" + std::to_string(gain), 0x80E0FFu);
            } else if (op == 0x0BFDu) {
                ++impl_->snap.self_lv;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "LEVEL UP!", 0xFFE840u);
            } else if (op == 0x0C05u && pkt.size() >= 17u) {
                GroundDropView d{};
                d.item_id = ReadU16Le(pkt.data() + 2u);
                d.serial = ReadU32Le(pkt.data() + 4u);
                d.handle = ReadU32Le(pkt.data() + 8u);
                d.x = static_cast<float>(ReadU16Le(pkt.data() + 13u)) / 20.0f;
                d.z = static_cast<float>(ReadU16Le(pkt.data() + 15u)) / 20.0f;
                impl_->drops_by_handle[d.handle] = d;
                impl_->PublishDrops();
            } else if (op == 0x0C07u && pkt.size() >= 12u) {
                impl_->drops_by_handle.erase(ReadU32Le(pkt.data() + 8u));
                impl_->PublishDrops();
            } else if (op == 0x0C37u && pkt.size() >= 14u) {
                GroundDropView d{};
                d.item_id = 0u;
                d.money = ReadU32Le(pkt.data() + 2u);
                d.handle = ReadU32Le(pkt.data() + 6u);
                d.x = static_cast<float>(ReadU16Le(pkt.data() + 10u)) / 20.0f;
                d.z = static_cast<float>(ReadU16Le(pkt.data() + 12u)) / 20.0f;
                impl_->drops_by_handle[d.handle] = d;
                impl_->PublishDrops();
            } else if (op == 0x0C38u && pkt.size() >= 10u) {
                // Server EncodeItemTaken for money (disappeared from ground).
                impl_->drops_by_handle.erase(ReadU32Le(pkt.data() + 6u));
                impl_->PublishDrops();
            } else if (op == 0x2749u) {
                if (!impl_->pending_loots.empty()) {
                    const auto pl = impl_->pending_loots.front();
                    impl_->pending_loots.erase(impl_->pending_loots.begin());
                    if (pl.is_money) {
                        impl_->snap.self_money += pl.money;
                        impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "+$" + std::to_string(pl.money), 0xFFD840u);
                    }
                }
            } else if (op == 0x2754u && pkt.size() >= 62u) {
                if (!impl_->pending_loots.empty()) {
                    const auto pl = impl_->pending_loots.front();
                    impl_->pending_loots.erase(impl_->pending_loots.begin());
                    if (!pl.is_money && pl.slot < 18u) {
                        ItemSlotView it{};
                        it.id = ReadU16Le(pkt.data() + 2u);
                        it.serial = ReadU32Le(pkt.data() + 4u);
                        it.count = it.id == 0u ? 0u : std::max<uint16_t>(ReadU16Le(pkt.data() + 58u), 1u);
                        impl_->snap.bag[pl.slot] = it;
                        impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "LOOT!", 0x80F0FFu);
                    }
                }
            } else if (op == 0x274Bu || op == 0x2755u || op == 0x2758u) {
                if (!impl_->pending_loots.empty()) impl_->pending_loots.erase(impl_->pending_loots.begin());
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "CAN'T LOOT", 0xFF9060u);
            } else if (op == 0x292Du) {
                const uint32_t cost = impl_->snap.self_lv <= 5u ? 0u : impl_->snap.self_max_hp * 2u;
                impl_->snap.self_money = (impl_->snap.self_money > cost) ? (impl_->snap.self_money - cost) : 0u;
                impl_->snap.self_hp = impl_->snap.self_max_hp;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "FULL HP!", 0x60FF90u);
            } else if (op == 0x292Eu) {
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "HEAL FAIL", 0xFF8060u);
            } else if (op == 0x2791u || op == 0x2794u || op == 0x2A25u || op == 0x2A2Bu) {
                static const char* kStatNames[4] = {"+1 STR", "+1 DEX", "+1 ESP", "+1 SPT"};
                uint8_t which = 0;
                if (!impl_->pending_stats.empty()) {
                    which = impl_->pending_stats.front().which;
                    impl_->pending_stats.erase(impl_->pending_stats.begin());
                }
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, kStatNames[which & 3u], 0x60FF80u);
            } else if (op == 0x2792u || op == 0x2795u || op == 0x2A26u || op == 0x2A2Cu) {
                if (!impl_->pending_stats.empty()) {
                    const uint8_t which = impl_->pending_stats.front().which;
                    impl_->pending_stats.erase(impl_->pending_stats.begin());
                    ++impl_->snap.lv_points;
                    if (which == 0 && impl_->snap.stat_str > 0) --impl_->snap.stat_str;
                    else if (which == 1 && impl_->snap.stat_dex > 0) --impl_->snap.stat_dex;
                    else if (which == 2 && impl_->snap.stat_esp > 0) --impl_->snap.stat_esp;
                    else if (which == 3 && impl_->snap.stat_spt > 0) --impl_->snap.stat_spt;
                }
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "STAT FAIL", 0xFF8060u);
            } else if (op == 0x274Fu && pkt.size() >= 10u) {
                const uint32_t serial = ReadU32Le(pkt.data() + 2u);
                impl_->snap.self_money = ReadU32Le(pkt.data() + 6u);
                if (!impl_->pending_buys.empty()) {
                    const auto pb = impl_->pending_buys.front();
                    impl_->pending_buys.erase(impl_->pending_buys.begin());
                    if (pb.slot < 18u) {
                        auto& sl = impl_->snap.bag[pb.slot];
                        if (sl.id == 0u) {
                            sl.id = pb.item_id;
                            sl.serial = serial;
                            sl.count = pb.count;
                        } else {
                            sl.count = static_cast<uint16_t>(sl.count + pb.count);
                        }
                    }
                    impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "BOUGHT!", 0x80FF90u);
                }
            } else if (op == 0x2750u) {
                if (!impl_->pending_buys.empty()) impl_->pending_buys.erase(impl_->pending_buys.begin());
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "BUY FAIL", 0xFF8060u);
            } else if (op == 0x2751u && pkt.size() >= 6u) {
                impl_->snap.self_money = ReadU32Le(pkt.data() + 2u);
                if (!impl_->pending_sells.empty()) {
                    const auto ps = impl_->pending_sells.front();
                    impl_->pending_sells.erase(impl_->pending_sells.begin());
                    if (ps.slot < 18u) {
                        auto& sl = impl_->snap.bag[ps.slot];
                        if (sl.count <= ps.count) sl = {};
                        else sl.count = static_cast<uint16_t>(sl.count - ps.count);
                    }
                    impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "SOLD!", 0xFFD840u);
                }
            } else if (op == 0x2752u) {
                if (!impl_->pending_sells.empty()) impl_->pending_sells.erase(impl_->pending_sells.begin());
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "SELL FAIL", 0xFF8060u);
            } else if (op == 0x2736u) {
                if (!impl_->pending_uses.empty()) {
                    const auto pu = impl_->pending_uses.front();
                    impl_->pending_uses.erase(impl_->pending_uses.begin());
                    if (pu.slot < 18u) {
                        auto& sl = impl_->snap.bag[pu.slot];
                        if (sl.count <= 1u) sl = {};
                        else --sl.count;
                    }
                    impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "USED!", 0x60F0FFu);
                }
            } else if (op == 0x272Cu) {
                if (!impl_->pending_uses.empty()) impl_->pending_uses.erase(impl_->pending_uses.begin());
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "CAN'T USE", 0xFF8060u);
            } else if (op == 0x27DEu && impl_->snap.shop_npc_id != 0u) {
                PacketWriter lr(8);
                lr.WriteU16(0x28EBu);
                lr.WriteU32(impl_->snap.shop_npc_id);
                lr.WriteU16(0u);
                impl_->tx_queue.emplace_back(lr.payload().begin(), lr.payload().end());
            } else if (op == 0x28ECu && pkt.size() >= 3u) {
                // Exact StorePage layout: u16 id @+0, u8 sell_pct @+2, u8 buy_pct @+3, u16 stock @+4, u16 full_stock @+6
                const uint8_t cnt = pkt[2u];
                for (uint8_t i = 0; i < cnt && 3u + static_cast<size_t>(i + 1u) * 9u <= pkt.size(); ++i) {
                    const size_t o = 3u + static_cast<size_t>(i) * 9u;
                    ShopItemView si{};
                    si.id = ReadU16Le(pkt.data() + o);
                    si.sell_pct = pkt[o + 2u];
                    si.buy_pct = pkt[o + 3u];
                    si.stock = ReadU16Le(pkt.data() + o + 4u);
                    si.full_stock = ReadU16Le(pkt.data() + o + 6u);
                    impl_->snap.shop_items.push_back(si);
                }
                if (cnt == 7u && impl_->snap.shop_npc_id != 0u && impl_->snap.shop_items.size() < 28u) {
                    PacketWriter lr(8);
                    lr.WriteU16(0x28EBu);
                    lr.WriteU32(impl_->snap.shop_npc_id);
                    lr.WriteU16(static_cast<uint16_t>(impl_->snap.shop_items.size()));
                    impl_->tx_queue.emplace_back(lr.payload().begin(), lr.payload().end());
                }
            }
        }
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->snap.connected = false;
        impl_->snap.status = "disconnected";
    });
    (void)error;
    return true;
}

} // namespace nage64c
