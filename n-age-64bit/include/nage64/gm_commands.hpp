#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "nage64/combat_rules.hpp"
#include "nage64/npc_shop.hpp"

namespace nage64 {

// Parsed result of an in-game GM slash command sent via local chat (0x0BF9).
enum class GmCommandKind : uint8_t {
    None = 0,
    Help,
    Who,
    Heal,
    Money,
    Level,
    Item,
    Warp,
    Notice,
    Reload,
    Unknown,
};

struct GmCommand {
    GmCommandKind kind = GmCommandKind::None;
    uint32_t arg1 = 0;
    uint32_t arg2 = 0;
    float fx = 0.0f;
    float fz = 0.0f;
    bool has_coords = false;
    std::string text;
};

// Returns true when packet is a local chat (0x0BF9) whose message begins with '/'.
bool IsGmSlashChat(std::span<const uint8_t> packet) noexcept;

// Extracts the command string from a 0x0BF9 local chat packet (empty if not slash chat).
std::string_view ExtractSlashText(std::span<const uint8_t> packet) noexcept;

// Parses a slash command string (e.g. "/item 21001 1", "/warp 1 200 200", "/notice hi").
GmCommand ParseGmCommand(std::string_view line);

// Case-insensitive GM allowlist (empty = no player is authorized).
class GmAllowList {
public:
    void Clear() noexcept { names_.clear(); }
    void Add(std::string_view name);
    bool ParseTsv(std::string_view tsv, std::string& error);
    bool IsGm(std::string_view name) const noexcept;
    size_t size() const noexcept { return names_.size(); }

private:
    std::unordered_set<std::string> names_;
};

// Applies a local GM inventory/progress mutation (Money, Level, Item, Heal).
// Returns a short reply text for the GM.
std::string ApplyGmSelfCommand(
    const GmCommand& cmd,
    Progress& p,
    PlayerInventory& inv,
    int max_hp,
    int max_sp,
    int max_stm,
    uint32_t& next_serial,
    const ShopTable& shops,
    bool& dirty
);

} // namespace nage64
