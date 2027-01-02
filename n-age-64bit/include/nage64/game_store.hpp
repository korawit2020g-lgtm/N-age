#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "nage64/combat_rules.hpp"
#include "nage64/legacy_enter_world.hpp"
#include "nage64/npc_shop.hpp"
#include "nage64/union_rules.hpp"
#include "nage64/special_rules.hpp"

namespace nage64 {

// Character ids are not stored with the account; the original server derives them.
// Returns 0 when the account or slot (1..4) has no character id.
uint32_t CharIdFor(uint32_t account_id, uint8_t slot_1based) noexcept;

// BASE_LOGIN_POS of a map in the legacy mapinfo.txt, world units. false = no such map.
bool BaseLoginPos(uint8_t map_id, float& x, float& z) noexcept;

// Client request 0x2714, byte for byte after the opcode.
struct NewCharRequest {
    uint8_t slot = 0; // 1..4
    uint8_t base_map = 1;
    uint8_t char_no = 0;
    std::array<uint8_t, 4> appearance{}; // head, chest, leg, foot
    uint8_t str = 0, dex = 0, intel = 0, esp = 0, spt = 0;
    uint8_t base_skill = 0;
    std::string name; // client bytes (cp874), at most 16
};
inline constexpr uint16_t kCharOk          = 0;
inline constexpr uint16_t kCharBadRequest  = 3;
inline constexpr uint16_t kCharBadStats    = 1000;
inline constexpr uint16_t kCharDbError     = 1001;
inline constexpr uint16_t kCharNameTaken   = 2004;
inline constexpr uint16_t kCharBadSlot     = 2010;
inline constexpr uint16_t kCharInUnion     = 6103;

bool ParseNewChar(std::span<const uint8_t> packet, NewCharRequest& out) noexcept;
uint16_t CheckNewChar(const NewCharRequest& r) noexcept; // kCharOk or the refusal code
// Starting values of the original server. Exp is left 0; the store reads it from ExpInfo.
EnterWorldSnapshot BuildNewCharacter(uint32_t char_id, const NewCharRequest& r, uint32_t weapon_serial);

// What changes while playing. Always written together, in one statement.
struct CharSave {
    uint32_t char_id = 0;
    std::string name; // guards against a character deleted and made again under the same id
    Progress progress{};
    std::vector<Buff> buffs; // only those of martial and weapon specials are kept
    uint8_t map_id = 1;
    float x = 0.0f, z = 0.0f;
    PlayerInventory inventory;
    uint8_t trade_level = 1, license = 0; // read only
};

enum class StoreResult { Ok, NotFound, Error };

// Reads and writes characters in the isolated NAGE_TEST database. Refuses every other database:
// the connection string is checked first and DB_NAME() again after connecting.
// Thread safe; calls run one at a time on one connection that reconnects by itself.
class GameStore {
public:
    explicit GameStore(std::string conn_str);
    ~GameStore();
    GameStore(const GameStore&) = delete;
    GameStore& operator=(const GameStore&) = delete;

    // Creates the store's own serial counter table when it is missing.
    bool Prepare(std::string& error);
    StoreResult Load(uint32_t char_id, EnterWorldSnapshot& out, std::string& error);
    StoreResult Save(const CharSave& c, std::string& error);
    // First of `count` item serials that were never handed out before, also after a crash. 0 = failed.
    uint32_t ReserveSerials(uint32_t count, std::string& error);

    bool List(uint32_t account_id, std::vector<CharSummary45>& out, std::string& error);
    uint16_t Create(uint32_t account_id, const NewCharRequest& r, std::string& error);
    uint16_t Delete(uint32_t account_id, uint8_t slot_1based, std::string& error);

    bool LoadUnions(std::vector<UnionRecord>& out, std::string& error);
    bool SaveUnion(const UnionRecord& u, std::string& error);
    bool DeleteUnionMember(uint16_t union_id, uint32_t char_id, std::string& error);
    bool DeleteUnion(uint16_t union_id, std::string& error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace nage64
