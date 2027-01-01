#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace nage64 {

// Exact N-Age 9.0 legacy client packet cipher reverse-engineered from
// login_server.exe (VA 0x00407E80..0x004098DB):
//
// Handshake packet (unencrypted, server -> client, 66 bytes):
//   [0..1]  uint16 LE  0x292B
//   [2..65] 64-byte crypto descriptor:
//             [0..3]   mode        (1 = single pass, 3 = three-pass)
//             [4..7]   variant     (0x10 XOR, 0x20 ADD/SUB, 0x40 SUB/ADD, 0x80 MIXED)
//             [8..11]  shuffle     (0x000 = enabled, 0x100 = disabled)
//             [12..15] key_mode    (0x1000 = explicit 12-dword key follows)
//             [16..63] 12 x uint32 LE: state[0..3], mul[0..3], add[0..3]
//
// Encrypted client -> server inner packet layout (login_server VA 0x004045E0):
//   [0]      uint8      crc  (b0 ^ b1 ^ b2 ^ b3 of 32-bit XOR fold over ciphertext)
//   [1..2]   uint16 LE  enc_len (= total_inner_bytes - 3)
//   [3..]    bytes      encrypted payload
class LegacyClientCrypto {
public:
    static constexpr uint16_t kHandshakeOpcode = 0x292Bu;
    static constexpr size_t   kDescriptorBytes = 64;
    static constexpr size_t   kHandshakeBytes  = 2 + kDescriptorBytes; // 66
    static constexpr uint32_t kKeyModeExplicit = 0x1000u;
    static constexpr uint32_t kShuffleEnabled  = 0x0000u;
    static constexpr uint32_t kShuffleDisabled = 0x0100u;

    enum class Mode : uint32_t {
        SinglePass = 1,
        ThreePass  = 3,
    };

    enum class Variant : uint32_t {
        Xor   = 0x10,
        Add   = 0x20,
        Sub   = 0x40,
        Mixed = 0x80,
    };

    // Initializes cipher with explicit descriptor (mode, variant, shuffle, 12-dword key).
    bool Init(
        uint32_t mode,
        uint32_t variant,
        uint32_t shuffle_flag,
        const std::array<uint32_t, 12>& key
    ) noexcept;

    // Initializes cipher from a 64-byte wire descriptor (as received in 0x292B).
    bool InitFromDescriptor(std::span<const uint8_t> descriptor_64b) noexcept;

    // Generates a random 3-pass descriptor matching login_server FUN_00407CC0/FUN_004081F0.
    // If fixed_variant != 0, uses that variant (0x10/0x20/0x40/0x80).
    bool InitServerRandom(uint32_t seed, uint32_t fixed_variant = 0, bool enable_shuffle = true) noexcept;

    // Exports the 64-byte descriptor suitable for packet 0x292B.
    [[nodiscard]] std::array<uint8_t, kDescriptorBytes> ExportDescriptor() const noexcept;

    // Builds the 66-byte 0x292B handshake payload.
    [[nodiscard]] std::array<uint8_t, kHandshakeBytes> BuildHandshakePacket() const noexcept;

    // Encrypts payload in place, updates XOR-fold CRC state (over ciphertext), and advances LCG.
    bool Encrypt(std::span<uint8_t> buf) noexcept;

    // Computes XOR-fold CRC state (over ciphertext), decrypts in place, and advances LCG.
    bool Decrypt(std::span<uint8_t> buf) noexcept;

    // Returns 1-byte folded CRC of the last Encrypt/Decrypt call (VA 0x00408670).
    [[nodiscard]] uint8_t LastCrc8() const noexcept;

    // Wraps a plaintext payload into [crc:1][len:2][encrypted_payload:len].
    bool SealEnvelope(std::span<const uint8_t> plaintext, std::vector<uint8_t>& out_envelope) noexcept;

    // Verifies length + CRC and decrypts [crc:1][len:2][encrypted_payload:len] into out_plaintext.
    bool OpenEnvelope(std::span<const uint8_t> envelope, std::vector<uint8_t>& out_plaintext) noexcept;

    [[nodiscard]] bool initialized() const noexcept { return initialized_; }
    [[nodiscard]] uint32_t mode() const noexcept { return mode_; }
    [[nodiscard]] uint32_t variant() const noexcept { return variant_; }
    [[nodiscard]] uint32_t shuffle_flag() const noexcept { return shuffle_flag_; }

private:
    void AdvanceLcg() noexcept;
    void UpdateChecksumFold(std::span<const uint8_t> ciphertext) noexcept;
    void ShuffleForward(std::span<uint8_t> buf) const noexcept;
    void ShuffleReverse(std::span<uint8_t> buf) const noexcept;
    void ApplyPass1Encrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass1Decrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass2Encrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass2Decrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass3Encrypt(std::span<uint8_t> buf) const noexcept;
    void ApplyPass3Decrypt(std::span<uint8_t> buf) const noexcept;

    bool initialized_ = false;
    uint32_t mode_ = 0;
    uint32_t variant_ = 0;
    uint32_t shuffle_flag_ = 0;
    std::array<uint32_t, 4> state_{};
    std::array<uint32_t, 4> mul_{};
    std::array<uint32_t, 4> add_{};
    uint32_t checksum_ = 0;
};

} // namespace nage64
