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

#include <filesystem>
#include <fstream>
#include <sstream>

namespace nage64c {

bool LoadClientIni(const std::string& path, ClientIniConfig& out) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1u);
        while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
        if (k == "server_host" && !v.empty()) out.host = v;
        else if (k == "login_port") out.login_port = static_cast<uint16_t>(std::clamp(std::atoi(v.c_str()), 1, 65535));
        else if (k == "agent_port") out.agent_port = static_cast<uint16_t>(std::clamp(std::atoi(v.c_str()), 1, 65535));
        else if (k == "asset_dir" && !v.empty()) out.asset_dir = v;
        else if (k == "last_user") out.last_user = v;
        else if (k == "save_id") out.save_id = (v != "0");
        else if (k == "bgm_on") out.bgm_on = (v != "0");
        else if (k == "lang" && (v == "en" || v == "th")) out.lang = v;
        else if (k == "cam_dist") out.cam_dist = std::clamp(static_cast<float>(std::atof(v.c_str())), 11.0f, 92.0f);
        else if (k == "time_mode") out.time_mode = std::clamp(std::atoi(v.c_str()), 0, 3);
        else if (k == "shadows_on") out.shadows_on = (v != "0");
        else if (k == "bloom_on") out.bloom_on = (v != "0");
        else if (k == "sfx_on") out.sfx_on = (v != "0");
        else if (k == "bgm_volume") out.bgm_volume = std::clamp(std::atoi(v.c_str()), 0, 1000);
        else if (k == "weather_mode") out.weather_mode = std::clamp(std::atoi(v.c_str()), 0, 2);
        else if (k.size() == 6u && k.rfind("quick", 0) == 0 && k[5] >= '1' && k[5] <= '5') {
            out.quick_items[static_cast<size_t>(k[5] - '1')] =
                static_cast<uint16_t>(std::clamp(std::atoi(v.c_str()), 0, 65535));
        }
    }
    return true;
}

bool SaveClientIni(const std::string& path, const ClientIniConfig& cfg) {
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "[nage64]\n"
      << "server_host=" << cfg.host << "\n"
      << "login_port=" << cfg.login_port << "\n"
      << "agent_port=" << cfg.agent_port << "\n"
      << "asset_dir=" << cfg.asset_dir << "\n"
      << "last_user=" << (cfg.save_id ? cfg.last_user : std::string("")) << "\n"
      << "save_id=" << (cfg.save_id ? 1 : 0) << "\n"
      << "bgm_on=" << (cfg.bgm_on ? 1 : 0) << "\n"
      << "lang=" << cfg.lang << "\n"
      << "cam_dist=" << cfg.cam_dist << "\n"
      << "time_mode=" << cfg.time_mode << "\n"
      << "shadows_on=" << (cfg.shadows_on ? 1 : 0) << "\n"
      << "bloom_on=" << (cfg.bloom_on ? 1 : 0) << "\n"
      << "sfx_on=" << (cfg.sfx_on ? 1 : 0) << "\n"
      << "bgm_volume=" << cfg.bgm_volume << "\n"
      << "weather_mode=" << cfg.weather_mode << "\n"
      << "quick1=" << cfg.quick_items[0] << "\n"
      << "quick2=" << cfg.quick_items[1] << "\n"
      << "quick3=" << cfg.quick_items[2] << "\n"
      << "quick4=" << cfg.quick_items[3] << "\n"
      << "quick5=" << cfg.quick_items[4] << "\n";
    return true;
}

} // namespace nage64c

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
    struct HandStep {
        std::vector<uint8_t> pkt;
        uint16_t ok_op = 0;
        uint16_t rej_op = 0;
        uint8_t kind = 0; // 1=detach_bag,2=attach_body,3=detach_body,4=attach_bag,5=swap_body,6=wh_put,7=wh_take
        uint8_t a = 0;
        uint8_t b = 0;
    };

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
    std::vector<HandStep> hand_queue;
    bool hand_inflight = false;
    ItemSlotView hand_item{};
    uint32_t pending_bank_delta = 0;
    int8_t pending_bank_sign = 0;
    uint32_t pending_trade_target = 0;
    std::vector<std::vector<uint8_t>> tx_queue;

    void KickHandQueue() {
        if (hand_inflight || hand_queue.empty()) return;
        tx_queue.push_back(hand_queue.front().pkt);
        hand_inflight = true;
    }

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
    w.WriteU16(impl_->snap.self_run_mode ? 20u : 10u); // Exact original N-Age wire speed (1.0*20=20 Run, 0.5*20=10 Walk)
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

void LiveWorldClient::ToggleRunMode() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->snap.self_run_mode = !impl_->snap.self_run_mode;
    impl_->Publish();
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

void LiveWorldClient::SendEquipBagSlot(uint8_t bag_slot, uint8_t body_slot_1to9) {
    if (!impl_ || bag_slot >= 18u || body_slot_1to9 < 1u || body_slot_1to9 > 9u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.bag[bag_slot].id == 0u || impl_->hand_inflight) return;
    const bool occupied = (impl_->snap.equip[body_slot_1to9 - 1u].id != 0u);
    {
        PacketWriter w(3); w.WriteU16(0x2727u); w.WriteU8(bag_slot);
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x273Bu, 0x2731u, 1, bag_slot, 0});
    }
    if (occupied) {
        PacketWriter w(4); w.WriteU16(0x2914u); w.WriteU8(0u); w.WriteU8(body_slot_1to9);
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x2915u, 0x2916u, 5, body_slot_1to9, 0});
        PacketWriter w2(3); w2.WriteU16(0x2726u); w2.WriteU8(bag_slot);
        impl_->hand_queue.push_back({{w2.payload().begin(), w2.payload().end()}, 0x273Au, 0x2730u, 4, bag_slot, 0});
    } else {
        PacketWriter w(3); w.WriteU16(0x2728u); w.WriteU8(body_slot_1to9);
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x273Cu, 0x2732u, 2, body_slot_1to9, 0});
    }
    impl_->KickHandQueue();
}

void LiveWorldClient::SendUnequipBodySlot(uint8_t body_slot_1to9) {
    if (!impl_ || body_slot_1to9 < 1u || body_slot_1to9 > 9u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.equip[body_slot_1to9 - 1u].id == 0u || impl_->hand_inflight) return;
    int empty = -1;
    for (int i = 0; i < 18; ++i) {
        if (impl_->snap.bag[static_cast<size_t>(i)].id == 0u) { empty = i; break; }
    }
    if (empty < 0) {
        impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "BAG FULL", 0xFF8060u);
        return;
    }
    {
        PacketWriter w(3); w.WriteU16(0x2729u); w.WriteU8(body_slot_1to9);
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x273Du, 0x2733u, 3, body_slot_1to9, 0});
    }
    {
        PacketWriter w(3); w.WriteU16(0x2726u); w.WriteU8(static_cast<uint8_t>(empty));
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x273Au, 0x2730u, 4, static_cast<uint8_t>(empty), 0});
    }
    impl_->KickHandQueue();
}

void LiveWorldClient::SendRevive() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(2); w.WriteU16(0x2740u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendUsePortal(uint8_t box_no) {
    if (!impl_ || box_no == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.is_dead) return;
    auto c = [](float v) -> uint16_t { return static_cast<uint16_t>(std::clamp(v * 20.0f, 0.0f, 65535.0f)); };
    PacketWriter w(7);
    w.WriteU16(0x2825u);
    w.WriteU8(box_no);
    w.WriteU16(c(impl_->snap.self_x));
    w.WriteU16(c(impl_->snap.self_z));
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendMapReady() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.pending_travel_ready_op == 0u) return;
    uint16_t op = (impl_->snap.pending_travel_ready_op == 1u) ? 0x2828u
                : (impl_->snap.pending_travel_ready_op == 2u) ? 0x2938u : 0x29C0u;
    impl_->snap.pending_travel_ready_op = 0u;
    PacketWriter w(2); w.WriteU16(op);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendOpenStation(uint32_t npc_id) {
    if (!impl_ || npc_id == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    impl_->snap.station_npc_id = npc_id;
    impl_->snap.station_dests.clear();
    impl_->snap.station_selected = 0;
    if (auto it = impl_->by_id.find(npc_id); it != impl_->by_id.end()) impl_->snap.station_npc_name = it->second.name;
    else impl_->snap.station_npc_name = "Station";
    PacketWriter w(6); w.WriteU16(0x2931u); w.WriteU32(npc_id);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendStationTravel(uint8_t row) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.station_npc_id == 0u) return;
    PacketWriter w(7); w.WriteU16(0x2934u); w.WriteU32(impl_->snap.station_npc_id); w.WriteU8(row);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::CloseStation() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->snap.station_npc_id = 0u;
    impl_->snap.station_dests.clear();
}

void LiveWorldClient::SendLearnSpecial(uint8_t special_no) {
    if (!impl_ || special_no == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(3); w.WriteU16(0x295Eu); w.WriteU8(special_no);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendSetSkillKey(uint8_t special_no, uint8_t key_1to5) {
    if (!impl_ || key_1to5 < 1u || key_1to5 > 10u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(4); w.WriteU16(0x2976u); w.WriteU8(special_no); w.WriteU8(key_1to5);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->snap.skill_keys[static_cast<size_t>(key_1to5 - 1u)] = special_no;
}

void LiveWorldClient::SendStopAura() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(2); w.WriteU16(0x2A1Eu);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendPartyInvite(uint32_t target_id) {
    if (!impl_ || target_id == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(6); w.WriteU16(0x27A5u); w.WriteU32(target_id);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->PushChat("[party] invited #" + std::to_string(target_id));
}

void LiveWorldClient::SendPartyAccept() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.party_invite_from == 0u) return;
    PacketWriter w(6); w.WriteU16(0x27A8u); w.WriteU32(impl_->snap.party_invite_from);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->snap.party_invite_from = 0u;
}

void LiveWorldClient::SendPartyReject() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.party_invite_from == 0u) return;
    PacketWriter w(6); w.WriteU16(0x27ACu); w.WriteU32(impl_->snap.party_invite_from);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->snap.party_invite_from = 0u;
}

void LiveWorldClient::SendPartyLeave() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(2); w.WriteU16(0x27AFu);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendBankRefresh() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(2); w.WriteU16(0x2832u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendBankDeposit(uint32_t amount) {
    if (!impl_ || amount == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.self_money < amount) return;
    PacketWriter w(6); w.WriteU16(0x2838u); w.WriteU32(amount);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->pending_bank_delta = amount;
    impl_->pending_bank_sign = 1;
}

void LiveWorldClient::SendBankWithdraw(uint32_t amount) {
    if (!impl_ || amount == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.bank_money < amount) return;
    PacketWriter w(6); w.WriteU16(0x2835u); w.WriteU32(amount);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->pending_bank_delta = amount;
    impl_->pending_bank_sign = -1;
}

void LiveWorldClient::SendWarehousePut(uint8_t bag_slot, uint8_t storage_slot) {
    if (!impl_ || bag_slot >= 18u || storage_slot >= 12u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.bag[bag_slot].id == 0u ||
        impl_->snap.storage[storage_slot].id != 0u || impl_->hand_inflight) return;
    {
        PacketWriter w(3); w.WriteU16(0x2727u); w.WriteU8(bag_slot);
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x273Bu, 0x2731u, 1, bag_slot, 0});
    }
    {
        PacketWriter w(3); w.WriteU16(0x2872u); w.WriteU8(storage_slot);
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x2873u, 0x2874u, 6, storage_slot, 0});
    }
    impl_->KickHandQueue();
}

void LiveWorldClient::SendWarehouseTake(uint8_t storage_slot, uint8_t bag_slot) {
    if (!impl_ || storage_slot >= 12u || bag_slot >= 18u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.storage[storage_slot].id == 0u ||
        impl_->snap.bag[bag_slot].id != 0u || impl_->hand_inflight) return;
    {
        PacketWriter w(3); w.WriteU16(0x2875u); w.WriteU8(storage_slot);
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x2876u, 0x2877u, 7, storage_slot, 0});
    }
    {
        PacketWriter w(3); w.WriteU16(0x2726u); w.WriteU8(bag_slot);
        impl_->hand_queue.push_back({{w.payload().begin(), w.payload().end()}, 0x273Au, 0x2730u, 4, bag_slot, 0});
    }
    impl_->KickHandQueue();
}

void LiveWorldClient::SendUpgradeItem(uint32_t npc_id, uint8_t target_bag_slot, uint8_t stone_bag_slot) {
    if (!impl_ || npc_id == 0u || target_bag_slot >= 18u || stone_bag_slot >= 18u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(8); w.WriteU16(0x29B2u); w.WriteU32(npc_id); w.WriteU8(target_bag_slot); w.WriteU8(stone_bag_slot);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendTradeStart(uint32_t target_id) {
    if (!impl_ || target_id == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    impl_->pending_trade_target = target_id;
    PacketWriter w(6); w.WriteU16(0x2771u); w.WriteU32(target_id);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendTradeAddItem(uint8_t bag_slot) {
    if (!impl_ || bag_slot >= 18u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.trade_peer_id == 0u) return;
    PacketWriter w(5); w.WriteU16(0x2780u); w.WriteU8(bag_slot); w.WriteU8(0u); w.WriteU8(0u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendTradeSetMoney(uint32_t amount) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.trade_peer_id == 0u) return;
    PacketWriter w(6); w.WriteU16(0x278Au); w.WriteU32(amount);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendTradeReady(bool on) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.trade_peer_id == 0u) return;
    PacketWriter w(2); w.WriteU16(on ? 0x2779u : 0x277Cu);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->snap.trade_my_ready = on;
}

void LiveWorldClient::SendTradeCancel() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(2); w.WriteU16(0x2774u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    impl_->snap.trade_peer_id = 0u;
    impl_->snap.trade_peer_items.clear();
    impl_->snap.trade_peer_money = 0u;
    impl_->snap.trade_my_ready = impl_->snap.trade_peer_ready = false;
}

void LiveWorldClient::SendPShopOpen(const std::string& title, uint8_t bag_slot, uint32_t price) {
    if (!impl_ || title.empty() || bag_slot >= 18u || price == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.bag[bag_slot].id == 0u) return;
    const size_t tlen = std::min<size_t>(title.size(), 40u);
    PacketWriter w(104);
    w.WriteU16(0x2A7Du);
    w.WriteU8(static_cast<uint8_t>(tlen));
    w.WriteFixedString(title.substr(0, tlen), 40u);
    w.WriteU8(1u); // item count
    w.WriteU8(2u); // bag container
    w.WriteU8(bag_slot);
    w.WriteU32(price);
    for (size_t i = 1; i < 10u; ++i) { w.WriteU8(0u); w.WriteU8(0u); w.WriteU32(0u); }
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendPShopClose() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(2); w.WriteU16(0x2A81u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendPShopInspect(uint32_t seller_id) {
    if (!impl_ || seller_id == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    impl_->snap.pshop_view_seller = seller_id;
    impl_->snap.pshop_view_items.clear();
    PacketWriter w(6); w.WriteU16(0x2A84u); w.WriteU32(seller_id);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendPShopBuy(uint8_t shop_slot) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected || impl_->snap.pshop_view_seller == 0u) return;
    int empty = -1;
    for (int i = 0; i < 18; ++i) {
        if (impl_->snap.bag[static_cast<size_t>(i)].id == 0u) { empty = i; break; }
    }
    if (empty < 0) { impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "BAG FULL", 0xFF8060u); return; }
    PacketWriter w(9);
    w.WriteU16(0x2A8Au);
    w.WriteU32(impl_->snap.pshop_view_seller);
    w.WriteU8(shop_slot);
    w.WriteU8(2u); // bag container
    w.WriteU8(static_cast<uint8_t>(empty));
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::ClosePShopView() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (impl_->snap.pshop_view_seller != 0u) {
        PacketWriter w(6); w.WriteU16(0x2A87u); w.WriteU32(impl_->snap.pshop_view_seller);
        impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
    }
    impl_->snap.pshop_view_seller = 0u;
    impl_->snap.pshop_view_items.clear();
}

void LiveWorldClient::SendUnionRefresh() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    { PacketWriter w(2); w.WriteU16(0x27E9u); impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end()); }
    { PacketWriter w(3); w.WriteU16(0x27ECu); w.WriteU8(0u); impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end()); }
}

void LiveWorldClient::SendUnionCreate(const std::string& name) {
    if (!impl_ || name.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    const size_t n = std::min<size_t>(name.size(), 16u);
    PacketWriter w(3u + n); w.WriteU16(0x2809u); w.WriteU8(static_cast<uint8_t>(n));
    w.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(name.data()), n));
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendUnionApply(const std::string& name) {
    if (!impl_ || name.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    const size_t n = std::min<size_t>(name.size(), 16u);
    PacketWriter w(21); w.WriteU16(0x27F0u); w.WriteU8(static_cast<uint8_t>(n)); w.WriteU8(0u); w.WriteU8(4u);
    w.WriteFixedString(name.substr(0, n), 16u);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendUnionLeave() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(2); w.WriteU16(0x27FDu);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendUnionKick(uint32_t target_id) {
    if (!impl_ || target_id == 0u) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    PacketWriter w(6); w.WriteU16(0x2801u); w.WriteU32(target_id);
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SendUnionNotice(const std::string& msg) {
    if (!impl_ || msg.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->snap.connected) return;
    const size_t n = std::min<size_t>(msg.size(), 100u);
    PacketWriter w(3u + n); w.WriteU16(0x2810u); w.WriteU8(static_cast<uint8_t>(n));
    w.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(msg.data()), n));
    impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
}

void LiveWorldClient::SelectShopIndex(int delta, bool absolute) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    const int n = static_cast<int>(impl_->snap.shop_items.size());
    if (n <= 0) { impl_->snap.shop_selected = 0; return; }
    impl_->snap.shop_selected = std::clamp(absolute ? delta : (impl_->snap.shop_selected + delta), 0, n - 1);
}

void LiveWorldClient::SelectStationIndex(int delta, bool absolute) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    const int n = static_cast<int>(impl_->snap.station_dests.size());
    if (n <= 0) { impl_->snap.station_selected = 0; return; }
    impl_->snap.station_selected = std::clamp(absolute ? delta : (impl_->snap.station_selected + delta), 0, n - 1);
}

void LiveWorldClient::SelectBagIndex(int delta, bool absolute) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->snap.bag_selected = std::clamp(absolute ? delta : (impl_->snap.bag_selected + delta), 0, 17);
}

void LiveWorldClient::SelectStorageIndex(int delta, bool absolute) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->snap.storage_selected = std::clamp(absolute ? delta : (impl_->snap.storage_selected + delta), 0, 11);
}

void LiveWorldClient::SelectSkillIndex(int delta, bool absolute) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->snap.skill_selected = std::clamp(absolute ? delta : (impl_->snap.skill_selected + delta), 0, 29);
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
    // Exact stride-locked speeds matching N-Age character scale (2.36x): Run=7.8 u/s, Walk=4.2 u/s!
    const float self_spd = impl_->snap.self_run_mode ? 7.8f : 4.2f;
    step_toward(impl_->snap.self_x, impl_->snap.self_z, impl_->snap.self_tx, impl_->snap.self_tz,
                self_spd, impl_->snap.self_moving);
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
    if (text.size() > 3u && text.compare(0, 3, "/p ") == 0) {
        const std::string msg = text.substr(3);
        const size_t n = std::min<size_t>(msg.size(), 120u);
        PacketWriter w(3u + n); w.WriteU16(0x0CB5u); w.WriteU8(static_cast<uint8_t>(n));
        w.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(msg.data()), n));
        impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
        impl_->PushChat("[P][you] " + msg.substr(0, n));
    } else if (text.size() > 3u && text.compare(0, 3, "/g ") == 0) {
        const std::string msg = text.substr(3);
        const size_t n = std::min<size_t>(msg.size(), 120u);
        PacketWriter w(3u + n); w.WriteU16(0x2A0Au); w.WriteU8(static_cast<uint8_t>(n));
        w.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(msg.data()), n));
        impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
        impl_->PushChat("[G][you] " + msg.substr(0, n));
    } else if (text.size() > 3u && text.compare(0, 3, "/w ") == 0) {
        const size_t sp = text.find(' ', 3);
        if (sp == std::string::npos || sp <= 3u || sp + 1u >= text.size()) return;
        const std::string target = text.substr(3, std::min<size_t>(sp - 3u, 16u));
        const std::string msg = text.substr(sp + 1u, 120u);
        PacketWriter w(20u + msg.size()); w.WriteU16(0x2744u);
        w.WriteU8(static_cast<uint8_t>(target.size()));
        w.WriteU8(static_cast<uint8_t>(msg.size()));
        w.WriteFixedString(target, 16);
        w.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(msg.data()), msg.size()));
        impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
        impl_->PushChat("[W->" + target + "] " + msg);
    } else {
        const size_t n = std::min<size_t>(text.size(), 120u);
        PacketWriter w(3u + n);
        w.WriteU16(0x0BF9u);
        w.WriteU8(static_cast<uint8_t>(n));
        w.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), n));
        impl_->tx_queue.emplace_back(w.payload().begin(), w.payload().end());
        impl_->PushChat("[you] " + text.substr(0, n));
    }
    ++impl_->snap.chat_sent;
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
            impl_->snap.self_char_no = pkt[0x0Fu];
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
            for (size_t i = 0; i < 12u; ++i) impl_->snap.storage[i] = parse_slot(0x71Fu + i * 60u);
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
            } else if (op == 0x291Fu && pkt.size() >= 13u) {
                const uint32_t hp_left = ReadU32Le(pkt.data() + 9u);
                if (hp_left < impl_->snap.self_hp) {
                    impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z,
                                     "-" + std::to_string(impl_->snap.self_hp - hp_left), 0xFF4040u);
                }
                impl_->snap.self_hp = hp_left;
            } else if (op == 0x0C04u && pkt.size() >= 14u) {
                impl_->snap.is_dead = true;
                impl_->snap.self_hp = 0u;
                std::memcpy(&impl_->snap.death_exp_lost, pkt.data() + 6u, 8u);
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "YOU DIED", 0xFF3030u);
            } else if (op == 0x0C03u && pkt.size() >= 6u) {
                if (auto it = impl_->by_id.find(ReadU32Le(pkt.data() + 2u)); it != impl_->by_id.end()) {
                    it->second.hp = 0u; impl_->Publish();
                }
            } else if (op == 0x0BE1u && pkt.size() >= 14u) {
                impl_->snap.is_dead = false;
                impl_->snap.self_x = static_cast<float>(ReadU16Le(pkt.data() + 2u)) / 20.0f;
                impl_->snap.self_z = static_cast<float>(ReadU16Le(pkt.data() + 4u)) / 20.0f;
                impl_->snap.self_tx = impl_->snap.self_x; impl_->snap.self_tz = impl_->snap.self_z;
                impl_->snap.self_moving = false;
                impl_->snap.self_hp = ReadU32Le(pkt.data() + 6u);
                const uint32_t lost = ReadU32Le(pkt.data() + 10u);
                impl_->snap.self_money = (impl_->snap.self_money > lost) ? (impl_->snap.self_money - lost) : 0u;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "REVIVED!", 0x80FF90u);
            } else if (op == 0x0003u && pkt.size() >= 7u) {
                impl_->snap.self_dir = pkt[2u] & 0x1Fu;
                impl_->snap.self_x = static_cast<float>(ReadU16Le(pkt.data() + 3u)) / 20.0f;
                impl_->snap.self_z = static_cast<float>(ReadU16Le(pkt.data() + 5u)) / 20.0f;
                impl_->snap.self_tx = impl_->snap.self_x; impl_->snap.self_tz = impl_->snap.self_z;
                impl_->snap.self_moving = false;
            } else if (op == 0x29BCu && pkt.size() >= 11u) {
                impl_->snap.is_dead = false;
                impl_->snap.self_map = pkt[2u];
                impl_->snap.self_x = static_cast<float>(ReadU16Le(pkt.data() + 3u)) / 20.0f;
                impl_->snap.self_z = static_cast<float>(ReadU16Le(pkt.data() + 5u)) / 20.0f;
                impl_->snap.self_tx = impl_->snap.self_x; impl_->snap.self_tz = impl_->snap.self_z;
                impl_->snap.self_moving = false;
                impl_->snap.self_hp = std::max<uint32_t>(1u, impl_->snap.self_max_hp / 10u);
                const uint32_t lost = ReadU32Le(pkt.data() + 7u);
                impl_->snap.self_money = (impl_->snap.self_money > lost) ? (impl_->snap.self_money - lost) : 0u;
                impl_->by_id.clear(); impl_->Publish();
                impl_->drops_by_handle.clear(); impl_->PublishDrops();
                impl_->snap.pending_travel_ready_op = 3u;
            } else if (op == 0x282Cu && pkt.size() >= 4u) {
                impl_->snap.self_map = pkt[2u];
                impl_->by_id.clear(); impl_->Publish();
                impl_->drops_by_handle.clear(); impl_->PublishDrops();
                impl_->snap.pending_travel_ready_op = 1u;
                impl_->PushChat("[map] warping to map " + std::to_string(pkt[2u]));
            } else if (op == 0x2824u) {
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "WARP BLOCKED", 0xFF9060u);
            } else if (op == 0x2932u && pkt.size() >= 3u) {
                impl_->snap.station_dests.clear();
                const uint8_t cnt = pkt[2u];
                for (uint8_t i = 0; i < cnt && 3u + static_cast<size_t>(i + 1u) * 12u <= pkt.size(); ++i) {
                    const size_t o = 3u + static_cast<size_t>(i) * 12u;
                    StationDestView st{};
                    st.target_map = pkt[o];
                    st.x = static_cast<float>(ReadU16Le(pkt.data() + o + 1u)) / 20.0f;
                    st.z = static_cast<float>(ReadU16Le(pkt.data() + o + 3u)) / 20.0f;
                    st.cost = ReadU32Le(pkt.data() + o + 5u);
                    st.need_trade = pkt[o + 9u];
                    st.need_level = ReadU16Le(pkt.data() + o + 10u);
                    impl_->snap.station_dests.push_back(st);
                }
            } else if (op == 0x2937u && pkt.size() >= 7u) {
                impl_->snap.station_npc_id = 0u;
                impl_->snap.station_dests.clear();
                impl_->snap.self_map = pkt[2u];
                impl_->snap.self_x = static_cast<float>(ReadU16Le(pkt.data() + 3u)) / 20.0f;
                impl_->snap.self_z = static_cast<float>(ReadU16Le(pkt.data() + 5u)) / 20.0f;
                impl_->snap.self_tx = impl_->snap.self_x; impl_->snap.self_tz = impl_->snap.self_z;
                impl_->snap.self_moving = false;
                impl_->by_id.clear(); impl_->Publish();
                impl_->drops_by_handle.clear(); impl_->PublishDrops();
                impl_->snap.pending_travel_ready_op = 2u;
            } else if (op == 0x2933u || op == 0x2935u) {
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "STATION FAIL", 0xFF9060u);
            } else if (op == 0x2985u && pkt.size() >= 8u) {
                impl_->snap.self_hp = ReadU32Le(pkt.data() + 2u);
                impl_->snap.self_sp = ReadU16Le(pkt.data() + 6u);
            } else if (op == 0x2898u && pkt.size() >= 26u) {
                const uint32_t target = ReadU32Le(pkt.data() + 6u);
                if (target == impl_->snap.self_id) {
                    BuffView bv{};
                    bv.kind = pkt[10u];
                    bv.skill = pkt[11u];
                    bv.no = pkt[12u];
                    std::memcpy(&bv.value, pkt.data() + 13u, 4u);
                    std::memcpy(&bv.left_ms, pkt.data() + 17u, 4u);
                    bv.level = pkt[25u];
                    auto& bs = impl_->snap.active_buffs;
                    auto it = std::find_if(bs.begin(), bs.end(), [&](const BuffView& x) { return x.kind == bv.kind && x.no == bv.no; });
                    if (it != bs.end()) *it = bv;
                    else bs.push_back(bv);
                }
            } else if (op == 0x2888u && pkt.size() >= 10u) {
                const uint32_t target = ReadU32Le(pkt.data() + 2u);
                if (target == impl_->snap.self_id) {
                    const uint8_t kind = pkt[6u], no = pkt[8u];
                    auto& bs = impl_->snap.active_buffs;
                    std::erase_if(bs, [&](const BuffView& x) { return x.kind == kind && x.no == no; });
                }
            } else if (op == 0x295Fu && pkt.size() >= 4u) {
                if (impl_->snap.sk_points > 0u) --impl_->snap.sk_points;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "SKILL #" + std::to_string(pkt[2u]) + " Lv" + std::to_string(pkt[3u]), 0x80F0FFu);
            } else if (op == 0x2960u) {
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "LEARN FAIL", 0xFF9060u);
            } else if (op == 0x0CB5u && pkt.size() >= 7u) {
                const uint32_t sid = ReadU32Le(pkt.data() + 2u);
                const uint8_t mlen = pkt[6u];
                if (7u + mlen <= pkt.size()) {
                    std::string who = (sid == impl_->snap.self_id) ? impl_->snap.self_name : std::to_string(sid);
                    if (auto it = impl_->by_id.find(sid); it != impl_->by_id.end() && !it->second.name.empty()) who = it->second.name;
                    impl_->PushChat("[P] " + who + ": " + std::string(reinterpret_cast<const char*>(pkt.data() + 7u), mlen));
                }
            } else if (op == 0x2743u && pkt.size() >= 24u) {
                const uint8_t nlen = std::min<uint8_t>(pkt[6u], 16u), mlen = pkt[7u];
                if (24u + mlen <= pkt.size()) {
                    std::string who(reinterpret_cast<const char*>(pkt.data() + 8u), nlen);
                    impl_->PushChat("[W] " + who + ": " + std::string(reinterpret_cast<const char*>(pkt.data() + 24u), mlen));
                }
            } else if (op == 0x2A0Du && pkt.size() >= 20u) {
                const uint8_t nlen = std::min<uint8_t>(pkt[2u], 16u), mlen = pkt[19u];
                if (20u + mlen <= pkt.size()) {
                    std::string who(reinterpret_cast<const char*>(pkt.data() + 3u), nlen);
                    impl_->PushChat("[G] " + who + ": " + std::string(reinterpret_cast<const char*>(pkt.data() + 20u), mlen));
                }
            } else if (op == 0x27A7u && pkt.size() >= 6u) {
                impl_->snap.party_invite_from = ReadU32Le(pkt.data() + 2u);
                impl_->PushChat("[party] invite from #" + std::to_string(impl_->snap.party_invite_from) + " (press P)");
            } else if ((op == 0x27A4u || op == 0x27A9u) && pkt.size() >= 31u) {
                PartyMemberView m{};
                m.char_id = ReadU32Le(pkt.data() + 2u);
                m.level = ReadU16Le(pkt.data() + 7u);
                const uint8_t nlen = std::min<uint8_t>(pkt[9u], 16u);
                m.name.assign(reinterpret_cast<const char*>(pkt.data() + 10u), nlen);
                m.map_id = pkt[30u];
                auto& pm = impl_->snap.party_members;
                if (std::none_of(pm.begin(), pm.end(), [&](const PartyMemberView& x) { return x.char_id == m.char_id; })) pm.push_back(std::move(m));
            } else if (op == 0x27AAu && pkt.size() >= 7u) {
                impl_->snap.party_leader_id = ReadU32Le(pkt.data() + 2u);
                const uint8_t cnt = pkt[6u];
                impl_->snap.party_members.clear();
                for (uint8_t i = 0; i < cnt && 7u + static_cast<size_t>(i + 1u) * 35u <= pkt.size(); ++i) {
                    const size_t o = 7u + static_cast<size_t>(i) * 35u;
                    PartyMemberView m{};
                    m.char_id = ReadU32Le(pkt.data() + o);
                    m.level = ReadU16Le(pkt.data() + o + 5u);
                    const uint8_t nlen = std::min<uint8_t>(pkt[o + 7u], 16u);
                    m.name.assign(reinterpret_cast<const char*>(pkt.data() + o + 8u), nlen);
                    m.map_id = pkt[o + 28u];
                    impl_->snap.party_members.push_back(std::move(m));
                }
            } else if (op == 0x27AEu && pkt.size() >= 6u) {
                const uint32_t lid = ReadU32Le(pkt.data() + 2u);
                std::erase_if(impl_->snap.party_members, [&](const PartyMemberView& x) { return x.char_id == lid; });
            } else if (op == 0x27B0u) {
                impl_->snap.party_members.clear();
                impl_->snap.party_leader_id = 0u;
                impl_->PushChat("[party] left party");
            } else if (op == 0x27BEu && pkt.size() >= 38u) {
                const uint8_t st = pkt[2u];
                const uint32_t cid = ReadU32Le(pkt.data() + 3u);
                for (auto& m : impl_->snap.party_members) {
                    if (m.char_id == cid) { m.dead = (st == 1u); m.map_id = pkt[31u]; }
                }
            } else if (op == 0x2833u && pkt.size() >= 6u) {
                impl_->snap.bank_money = ReadU32Le(pkt.data() + 2u);
            } else if (op == 0x2839u || op == 0x2836u) {
                if (impl_->pending_bank_sign > 0) {
                    impl_->snap.self_money -= impl_->pending_bank_delta;
                    impl_->snap.bank_money += impl_->pending_bank_delta;
                    impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "DEPOSITED!", 0x80FF90u);
                } else if (impl_->pending_bank_sign < 0) {
                    impl_->snap.bank_money -= impl_->pending_bank_delta;
                    impl_->snap.self_money += impl_->pending_bank_delta;
                    impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "WITHDRAWN!", 0xFFD840u);
                }
                impl_->pending_bank_sign = 0;
            } else if (op == 0x283Au || op == 0x2837u) {
                impl_->pending_bank_sign = 0;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "BANK FAIL", 0xFF9060u);
            } else if (op == 0x29B3u && pkt.size() >= 68u) {
                const uint8_t res = pkt[2u], slot = pkt[3u];
                impl_->snap.self_money = ReadU32Le(pkt.data() + 64u);
                if (slot < 18u) {
                    impl_->snap.bag[slot].id = ReadU16Le(pkt.data() + 4u);
                    impl_->snap.bag[slot].serial = ReadU32Le(pkt.data() + 6u);
                    impl_->snap.bag[slot].count = 1u;
                }
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, res == 0u ? "UPGRADE +1!" : "UPGRADE SAME", res == 0u ? 0xFFE840u : 0xC8C8C8u);
            } else if (op == 0x29B4u && pkt.size() >= 8u) {
                impl_->snap.self_money = ReadU32Le(pkt.data() + 4u);
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "UPGRADE FAIL", 0xFF6040u);
            } else if (op == 0x2772u) {
                impl_->snap.trade_peer_id = impl_->pending_trade_target;
                impl_->pending_trade_target = 0u;
                impl_->snap.trade_peer_items.clear();
                impl_->snap.trade_peer_money = 0u;
                impl_->snap.trade_my_ready = impl_->snap.trade_peer_ready = false;
                impl_->PushChat("[trade] session opened");
            } else if (op == 0x2773u) {
                impl_->pending_trade_target = 0u;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "TRADE FAIL", 0xFF9060u);
            } else if (op == 0x276Eu && pkt.size() >= 6u) {
                impl_->snap.trade_peer_id = ReadU32Le(pkt.data() + 2u);
                impl_->snap.trade_peer_items.clear();
                impl_->snap.trade_peer_money = 0u;
                impl_->snap.trade_my_ready = impl_->snap.trade_peer_ready = false;
                impl_->PushChat("[trade] opened with #" + std::to_string(impl_->snap.trade_peer_id));
            } else if (op == 0x276Fu || op == 0x2775u) {
                impl_->snap.trade_peer_id = 0u;
                impl_->snap.trade_peer_items.clear();
                impl_->snap.trade_peer_money = 0u;
                impl_->snap.trade_my_ready = impl_->snap.trade_peer_ready = false;
            } else if (op == 0x2770u) {
                impl_->snap.trade_peer_id = 0u;
                impl_->snap.trade_peer_items.clear();
                impl_->snap.trade_peer_money = 0u;
                impl_->snap.trade_my_ready = impl_->snap.trade_peer_ready = false;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "TRADE DONE!", 0x80FF90u);
            } else if (op == 0x2777u) {
                impl_->snap.trade_peer_ready = true;
            } else if (op == 0x2778u) {
                impl_->snap.trade_peer_ready = false;
            } else if (op == 0x277Fu && pkt.size() >= 64u) {
                TradeItemView ti{};
                ti.id = ReadU16Le(pkt.data() + 2u);
                ti.count = std::max<uint16_t>(ReadU16Le(pkt.data() + 58u), 1u);
                if (ti.id != 0u) impl_->snap.trade_peer_items.push_back(ti);
            } else if (op == 0x2789u && pkt.size() >= 6u) {
                impl_->snap.trade_peer_money = ReadU32Le(pkt.data() + 2u);
            } else if (op == 0x2A7Cu && pkt.size() >= 7u) {
                const uint32_t sid = ReadU32Le(pkt.data() + 2u);
                const uint8_t tlen = std::min<uint8_t>(pkt[6u], 40u);
                if (7u + tlen <= pkt.size()) {
                    std::string title(reinterpret_cast<const char*>(pkt.data() + 7u), tlen);
                    auto& bs = impl_->snap.pshop_banners;
                    auto it = std::find_if(bs.begin(), bs.end(), [&](const PShopBannerView& x) { return x.seller_id == sid; });
                    if (it != bs.end()) it->title = std::move(title);
                    else bs.push_back({sid, std::move(title)});
                }
            } else if (op == 0x2A80u && pkt.size() >= 6u) {
                const uint32_t sid = ReadU32Le(pkt.data() + 2u);
                std::erase_if(impl_->snap.pshop_banners, [&](const PShopBannerView& x) { return x.seller_id == sid; });
            } else if (op == 0x2A7Eu) {
                impl_->snap.pshop_self_open = true;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "SHOP OPEN!", 0x80F0FFu);
            } else if (op == 0x2A82u) {
                impl_->snap.pshop_self_open = false;
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "SHOP CLOSED", 0xC8C8C8u);
            } else if (op == 0x2A85u && pkt.size() >= 653u) {
                impl_->snap.pshop_view_items.clear();
                const uint8_t n = std::min<uint8_t>(pkt[2u], 10u);
                for (uint8_t i = 0; i < n; ++i) {
                    const size_t o = 3u + static_cast<size_t>(i) * 65u;
                    PShopItemView pi{};
                    pi.id = ReadU16Le(pkt.data() + o);
                    pi.count = std::max<uint16_t>(ReadU16Le(pkt.data() + o + 56u), 1u);
                    pi.price = ReadU32Le(pkt.data() + o + 60u);
                    pi.sold = (pkt[o + 64u] != 0u);
                    impl_->snap.pshop_view_items.push_back(pi);
                }
            } else if (op == 0x2A8Bu && pkt.size() >= 68u) {
                const uint8_t dest = pkt[3u];
                impl_->snap.self_money = ReadU32Le(pkt.data() + 64u);
                if (dest < 18u) {
                    impl_->snap.bag[dest].id = ReadU16Le(pkt.data() + 4u);
                    impl_->snap.bag[dest].serial = ReadU32Le(pkt.data() + 6u);
                    impl_->snap.bag[dest].count = std::max<uint16_t>(ReadU16Le(pkt.data() + 60u), 1u);
                }
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "BOUGHT!", 0x80FF90u);
            } else if (op == 0x2A8Du && pkt.size() >= 15u) {
                const uint32_t seller = ReadU32Le(pkt.data() + 6u);
                const uint8_t slot = pkt[10u];
                if (seller == impl_->snap.self_id) impl_->snap.self_money = ReadU32Le(pkt.data() + 11u);
                if (slot < impl_->snap.pshop_view_items.size()) impl_->snap.pshop_view_items[slot].sold = true;
            } else if (op == 0x27EAu && pkt.size() >= 73u) {
                auto read_fx = [&](size_t l_off, size_t s_off) -> std::string {
                    const uint8_t l = std::min<uint8_t>(pkt[l_off], 16u);
                    return std::string(reinterpret_cast<const char*>(pkt.data() + s_off), l);
                };
                impl_->snap.union_name = read_fx(3u, 4u);
                impl_->snap.union_leader = read_fx(20u, 21u);
                impl_->snap.union_vice = read_fx(37u, 38u);
            } else if (op == 0x27EDu && pkt.size() >= 3u) {
                impl_->snap.union_members.clear();
                const uint8_t cnt = pkt[2u];
                for (uint8_t i = 0; i < cnt && 3u + static_cast<size_t>(i + 1u) * 44u <= pkt.size(); ++i) {
                    const size_t o = 3u + static_cast<size_t>(i) * 44u;
                    UnionMemberView um{};
                    um.char_id = ReadU32Le(pkt.data() + o);
                    um.grade = pkt[o + 4u];
                    um.level = ReadU16Le(pkt.data() + o + 5u);
                    um.online = (pkt[o + 7u] != 0u);
                    const uint8_t nl = std::min<uint8_t>(pkt[o + 8u], 16u);
                    um.name.assign(reinterpret_cast<const char*>(pkt.data() + o + 9u), nl);
                    impl_->snap.union_members.push_back(std::move(um));
                }
            } else if (op == 0x280Au) {
                impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "UNION CREATED!", 0x80F0FFu);
            } else if (op == 0x27FFu) {
                impl_->snap.union_name.clear();
                impl_->snap.union_members.clear();
                impl_->PushChat("[G] left union");
            } else if (op == 0x2813u && pkt.size() >= 4u) {
                const uint8_t ml = pkt[3u];
                if (4u + ml <= pkt.size()) impl_->PushChat("[G-NOTICE] " + std::string(reinterpret_cast<const char*>(pkt.data() + 4u), ml));
            } else if (impl_->hand_inflight && !impl_->hand_queue.empty() &&
                       (op == impl_->hand_queue.front().ok_op || op == impl_->hand_queue.front().rej_op)) {
                const auto st = impl_->hand_queue.front();
                impl_->hand_queue.erase(impl_->hand_queue.begin());
                impl_->hand_inflight = false;
                if (op == st.ok_op) {
                    if (st.kind == 1 && st.a < 18u) { impl_->hand_item = impl_->snap.bag[st.a]; impl_->snap.bag[st.a] = {}; }
                    else if (st.kind == 2 && st.a >= 1u && st.a <= 9u) { impl_->snap.equip[st.a - 1u] = impl_->hand_item; impl_->hand_item = {}; impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "EQUIPPED!", 0x80FF90u); }
                    else if (st.kind == 3 && st.a >= 1u && st.a <= 9u) { impl_->hand_item = impl_->snap.equip[st.a - 1u]; impl_->snap.equip[st.a - 1u] = {}; }
                    else if (st.kind == 4 && st.a < 18u) { impl_->snap.bag[st.a] = impl_->hand_item; impl_->hand_item = {}; }
                    else if (st.kind == 5 && st.a >= 1u && st.a <= 9u) { std::swap(impl_->hand_item, impl_->snap.equip[st.a - 1u]); impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "SWAPPED!", 0x80FF90u); }
                    else if (st.kind == 6 && st.a < 12u) { impl_->snap.storage[st.a] = impl_->hand_item; impl_->hand_item = {}; impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "STORED!", 0x80F0FFu); }
                    else if (st.kind == 7 && st.a < 12u) { impl_->hand_item = impl_->snap.storage[st.a]; impl_->snap.storage[st.a] = {}; }
                    impl_->KickHandQueue();
                } else {
                    impl_->hand_queue.clear();
                    impl_->PushFloat(impl_->snap.self_x, impl_->snap.self_z, "MOVE FAIL", 0xFF9060u);
                }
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

namespace {

bool LoginSessionAuth(const ConnectConfig& cfg, SocketHandle& sock, LegacyClientCrypto& lcrypto,
                      std::vector<uint8_t>& rx, std::vector<CharSlotSummary>& out_chars, std::string& out_error) {
    out_chars.clear();
    if (cfg.user.empty() || cfg.user.size() > 16u || cfg.password.empty() || cfg.password.size() > 16u) {
        out_error = "invalid username/password length (1..16)";
        return false;
    }
    if (!ConnectTcp(cfg.host, cfg.login_port, sock, out_error)) return false;
    std::vector<uint8_t> pkt;
    if (!RecvOneFrame(sock.get(), rx, pkt, cfg.timeout_ms) ||
        pkt.size() != LegacyClientCrypto::kHandshakeBytes ||
        ReadU16Le(pkt.data()) != 0x292Bu ||
        !lcrypto.InitFromDescriptor(std::span<const uint8_t>(pkt.data() + 2u, 64u))) {
        out_error = "login handshake failed (check server host/port)";
        return false;
    }
    std::array<uint8_t, 36> req{};
    req[0] = 0x11u; req[1] = 0x27u;
    req[2] = static_cast<uint8_t>(cfg.user.size());
    req[3] = static_cast<uint8_t>(cfg.password.size());
    std::memcpy(req.data() + 4u, cfg.user.data(), cfg.user.size());
    std::memcpy(req.data() + 20u, cfg.password.data(), cfg.password.size());
    const bool sent = SealAndSend(sock.get(), lcrypto, req);
    ::SecureZeroMemory(req.data(), req.size());
    if (!sent || !RecvOneFrame(sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() < 8u) {
        out_error = "login response failed";
        return false;
    }
    if (ReadU16Le(pkt.data()) != 0x2712u) {
        out_error = "wrong username or password";
        return false;
    }
    const uint8_t cnt = std::min<uint8_t>(pkt[7u], 4u);
    for (uint8_t i = 0; i < cnt && 8u + static_cast<size_t>(i + 1u) * 45u <= pkt.size(); ++i) {
        const uint8_t* e = pkt.data() + 8u + static_cast<size_t>(i) * 45u;
        CharSlotSummary cs{};
        cs.map_id = e[0];
        cs.char_no = e[1];
        cs.slot = e[6];
        cs.level = ReadU16Le(e + 0x19u);
        const uint8_t nl = std::min<uint8_t>(e[0x1Cu], 16u);
        cs.name.assign(reinterpret_cast<const char*>(e + 0x1Du), nl);
        out_chars.push_back(std::move(cs));
    }
    if (!RecvOneFrame(sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() != 6u || ReadU16Le(pkt.data()) != 0x0009u) {
        out_error = "version check 0x0009 failed";
        return false;
    }
    const std::array<uint8_t, 2> ver_ok{0x0Au, 0x00u};
    if (!SealAndSend(sock.get(), lcrypto, ver_ok)) {
        out_error = "failed sending version ack";
        return false;
    }
    return true;
}

} // namespace

bool LoginFetchChars(const ConnectConfig& cfg, std::vector<CharSlotSummary>& out_chars, std::string& out_error) {
    WsaScope wsa;
    if (!wsa.ok()) { out_error = "WSAStartup failed"; return false; }
    SocketHandle sock; LegacyClientCrypto lcrypto; std::vector<uint8_t> rx;
    return LoginSessionAuth(cfg, sock, lcrypto, rx, out_chars, out_error);
}

bool LoginCreateChar(const ConnectConfig& cfg, uint8_t slot, const std::string& name,
                     uint8_t char_no, uint8_t base_skill, std::string& out_error) {
    if (slot < 1u || slot > 4u || name.empty() || name.size() > 16u) {
        out_error = "invalid slot (1-4) or name length (1-16)";
        return false;
    }
    WsaScope wsa;
    if (!wsa.ok()) { out_error = "WSAStartup failed"; return false; }
    SocketHandle sock; LegacyClientCrypto lcrypto; std::vector<uint8_t> rx, pkt;
    std::vector<CharSlotSummary> chars;
    if (!LoginSessionAuth(cfg, sock, lcrypto, rx, chars, out_error)) return false;
    const bool mind = (base_skill == 6u || base_skill == 7u);
    PacketWriter w(16u + name.size());
    w.WriteU16(0x2714u);
    w.WriteU8(slot);
    w.WriteU8(1u); // borbon base map
    w.WriteU8(std::min<uint8_t>(char_no, 4u));
    w.WriteU32(0u); // appearance[4]
    w.WriteU8(mind ? 0u : 15u);
    w.WriteU8(mind ? 0u : 15u);
    w.WriteU8(15u);
    w.WriteU8(mind ? 15u : 0u);
    w.WriteU8(mind ? 15u : 0u);
    w.WriteU8(std::min<uint8_t>(base_skill, 7u));
    w.WriteU8(static_cast<uint8_t>(name.size()));
    w.WriteBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(name.data()), name.size()));
    if (!SealAndSend(sock.get(), lcrypto, w.payload()) ||
        !RecvOneFrame(sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() < 2u) {
        out_error = "create character response failed";
        return false;
    }
    if (ReadU16Le(pkt.data()) != 0x2715u) {
        const uint16_t code = (pkt.size() >= 4u) ? ReadU16Le(pkt.data() + 2u) : 0u;
        out_error = "create rejected (code=" + std::to_string(code) + ")";
        return false;
    }
    return true;
}

bool LoginDeleteChar(const ConnectConfig& cfg, uint8_t slot, std::string& out_error) {
    if (slot < 1u || slot > 4u) { out_error = "invalid slot (1-4)"; return false; }
    WsaScope wsa;
    if (!wsa.ok()) { out_error = "WSAStartup failed"; return false; }
    SocketHandle sock; LegacyClientCrypto lcrypto; std::vector<uint8_t> rx, pkt;
    std::vector<CharSlotSummary> chars;
    if (!LoginSessionAuth(cfg, sock, lcrypto, rx, chars, out_error)) return false;
    const std::array<uint8_t, 3> req{0x1Bu, 0x27u, slot};
    if (!SealAndSend(sock.get(), lcrypto, req) ||
        !RecvOneFrame(sock.get(), rx, pkt, cfg.timeout_ms) || pkt.size() < 2u) {
        out_error = "delete character response failed";
        return false;
    }
    if (ReadU16Le(pkt.data()) != 0x271Du) {
        const uint16_t code = (pkt.size() >= 4u) ? ReadU16Le(pkt.data() + 2u) : 0u;
        out_error = "delete rejected (code=" + std::to_string(code) + ")";
        return false;
    }
    return true;
}

} // namespace nage64c
