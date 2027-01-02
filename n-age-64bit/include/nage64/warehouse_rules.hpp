#pragma once

#include "nage64/npc_shop.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nage64 {

// Exact N-Age 9.0 warehouse (TINV) and bank/ATM opcodes verified from N-Age-Play.exe
// (FUN_004cd430 / FUN_004cd6f0 / FUN_004866d0 / FUN_00486970 / FUN_0060a290..0060a5b0)
// and map_server.exe (functions-0015.c:710..1555).
inline constexpr uint16_t kOpBankBalanceReq    = 0x2832u; // C2S: 2B [op]
inline constexpr uint16_t kOpBankBalanceOk     = 0x2833u; // S2C: 6B [op][bank_money u32]
inline constexpr uint16_t kOpBankBalanceRej    = 0x2834u; // S2C: 4B [op][reason u16]
inline constexpr uint16_t kOpBankWithdrawReq   = 0x2835u; // C2S: 6B [op][amount u32]
inline constexpr uint16_t kOpBankWithdrawOk    = 0x2836u; // S2C: 2B [op]
inline constexpr uint16_t kOpBankWithdrawRej   = 0x2837u; // S2C: 4B [op][reason u16]
inline constexpr uint16_t kOpBankDepositReq    = 0x2838u; // C2S: 6B [op][amount u32]
inline constexpr uint16_t kOpBankDepositOk     = 0x2839u; // S2C: 2B [op]
inline constexpr uint16_t kOpBankDepositRej    = 0x283Au; // S2C: 4B [op][reason u16]

inline constexpr uint16_t kOpAtmBalanceReq     = 0x2844u; // C2S: 2B [op]
inline constexpr uint16_t kOpAtmBalanceOk      = 0x2845u; // S2C: 6B [op][bank_money u32]
inline constexpr uint16_t kOpAtmBalanceRej     = 0x2846u; // S2C: 4B [op][reason u16]
inline constexpr uint16_t kOpAtmWithdrawReq    = 0x2847u; // C2S: 6B [op][amount u32]
inline constexpr uint16_t kOpAtmWithdrawOk     = 0x2848u; // S2C: 2B [op]
inline constexpr uint16_t kOpAtmWithdrawRej    = 0x2849u; // S2C: 4B [op][reason u16]
inline constexpr uint16_t kOpAtmDepositReq     = 0x284Au; // C2S: 6B [op][amount u32]
inline constexpr uint16_t kOpAtmDepositOk      = 0x284Bu; // S2C: 2B [op]
inline constexpr uint16_t kOpAtmDepositRej     = 0x284Cu; // S2C: 4B [op][reason u16]

inline constexpr uint16_t kOpWarehousePutReq   = 0x2872u; // C2S: 3B [op][slot u8 (0..11)]
inline constexpr uint16_t kOpWarehousePutOk    = 0x2873u; // S2C: 2B [op]
inline constexpr uint16_t kOpWarehousePutRej   = 0x2874u; // S2C: 4B [op][reason u16]
inline constexpr uint16_t kOpWarehouseTakeReq  = 0x2875u; // C2S: 3B [op][slot u8 (0..11)]
inline constexpr uint16_t kOpWarehouseTakeOk   = 0x2876u; // S2C: 2B [op]
inline constexpr uint16_t kOpWarehouseTakeRej  = 0x2877u; // S2C: 4B [op][reason u16]

// Client-verified error codes from FUN_004866d0 / FUN_00486970.
inline constexpr uint16_t kBankErrBadAmount    = 0x17E8u;
inline constexpr uint16_t kBankErrNoFunds      = 0x17EAu;
inline constexpr uint16_t kBankErrOverflow     = 0x17EBu;
inline constexpr uint16_t kWarehouseErrInvalid = 1u;
inline constexpr uint32_t kMaxSafeMoney        = 0x7FFFFFFFu; // fits CharInfo INT column cleanly

bool IsWarehouseOpcode(std::span<const uint8_t> packet) noexcept;

// Applies one warehouse (TINV) or bank/ATM packet against inv.
// Returns std::nullopt when packet is not a warehouse/bank/ATM opcode.
std::optional<std::vector<uint8_t>> HandleWarehousePacket(
    PlayerInventory& inv,
    std::span<const uint8_t> packet
);

} // namespace nage64
