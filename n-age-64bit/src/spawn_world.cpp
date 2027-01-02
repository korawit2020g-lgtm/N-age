#include "nage64/spawn_world.hpp"
#include "nage64/map_rules.hpp"

#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>

namespace nage64 {
namespace {

// Rows of the client's CharacterInfobyMap.tbl, maps 1..31.
const std::vector<uint8_t> kMapModels[] = {
    {5, 6, 7, 10, 11, 12, 13, 14, 15, 22, 30, 32, 40, 41, 43, 44, 45, 48, 177, 211},
    {8, 9, 23, 24, 25, 29, 35, 42, 55, 179},
    {5, 6, 7, 10, 11, 12, 13, 14, 15, 21, 22, 30, 32, 40, 41, 43, 44, 45, 48, 177, 211},
    {6, 13, 20, 21, 31, 33, 34, 38, 42, 47, 178, 194, 195},
    {19, 26, 27, 28, 36, 37, 42, 180},
    {39, 42, 46, 181},
    {11, 41},
    {13, 14, 15, 20, 21, 22, 30, 31, 33, 34, 38, 40, 41, 43, 44, 45, 87, 178, 211},
    {9, 20, 21, 31, 33, 34, 38, 42, 49, 50, 178},
    {51, 52, 53, 71, 179},
    {53, 54, 70, 71, 179},
    {56, 57, 59, 60, 182},
    {57, 60, 61, 62, 182},
    {58, 63, 64, 65, 72, 183},
    {42, 73, 74, 184},
    {75, 76, 184},
    {77, 79, 81, 185},
    {42},
    {78, 80, 82, 186},
    {81, 83},
    {84, 85, 86, 187},
    {152, 153, 154, 188},
    {174, 175, 176, 189, 190},
    {42, 88, 93, 94, 95, 104, 105, 106, 107, 108, 109, 110, 111, 150, 151},
    {42, 89, 93, 96, 97, 112, 113, 114, 115, 116, 117, 118, 119, 120, 150, 151},
    {42, 90, 93, 98, 99, 121, 122, 123, 124, 125, 126, 127, 128, 129, 150, 151},
    {42, 91, 93, 100, 101, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 150, 151},
    {42, 92, 93, 102, 103, 140, 141, 142, 143, 144, 145, 146, 147, 148, 149, 150, 151, 196},
    {22, 165, 166, 167, 168, 169, 170, 171, 211},
    {155, 156, 157, 158, 173, 178},
    {159, 160, 161, 162, 163, 164, 184, 185, 196},
};
constexpr float kPi = 3.14159265358979f;

uint16_t Coord(float v) noexcept {
    return static_cast<uint16_t>(std::clamp(std::lround(v * 20.0f), 0L, 65535L));
}

void Put16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFFu);
    b[off + 1] = static_cast<uint8_t>(v >> 8u);
}

void Put32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    Put16(b, off, static_cast<uint16_t>(v & 0xFFFFu));
    Put16(b, off + 2, static_cast<uint16_t>(v >> 16u));
}

template <typename T>
bool ParseNumber(std::string_view s, T lo, T hi, T& out) {
    T v{};
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) return false;
    if (!(v >= lo && v <= hi)) return false; // also rejects NaN
    out = v;
    return true;
}

} // namespace

std::span<const uint8_t> AllowedNpcModels(uint8_t map_id) noexcept {
    if (map_id < 1 || map_id > std::size(kMapModels)) return {};
    return kMapModels[map_id - 1u];
}

std::string ToClientName(std::string_view utf8) {
    std::string out = ToClientText(utf8);
    if (out.size() > 16) out.resize(16);
    return out;
}

std::string ToClientText(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int wn = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wn <= 0) return {};
    std::wstring w(static_cast<size_t>(wn), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), wn);
    const int n = ::WideCharToMultiByte(874, 0, w.data(), wn, nullptr, 0, "?", nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    ::WideCharToMultiByte(874, 0, w.data(), wn, out.data(), n, "?", nullptr);
    return out;
}

bool ParseSpawnTable(std::string_view text, std::vector<SpawnDef>& out, std::string& error) {
    constexpr std::string_view kHeader = "kind\tmap\tmodel\tname\thp\tx\tz\tdir\tcount\tradius\tspeed";
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    std::vector<SpawnDef> defs;
    size_t total = 0;
    size_t line_no = 0;
    bool header_seen = false;
    while (!text.empty()) {
        ++line_no;
        const size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line.front() == '#') continue;
        auto fail = [&](const char* why) {
            error = "line " + std::to_string(line_no) + ": " + why;
            return false;
        };
        if (!header_seen) {
            if (line != kHeader) return fail("unexpected header");
            header_seen = true;
            continue;
        }
        std::array<std::string_view, 11> f{};
        size_t n = 0;
        for (std::string_view rest = line;;) {
            const size_t tab = rest.find('\t');
            if (n == f.size()) return fail("too many columns");
            f[n++] = rest.substr(0, tab);
            if (tab == std::string_view::npos) break;
            rest.remove_prefix(tab + 1);
        }
        if (n != f.size()) return fail("expected 11 columns");

        SpawnDef d{};
        if (f[0] == "monster") d.monster = true;
        else if (f[0] != "npc") return fail("kind must be npc or monster");
        if (!ParseNumber<uint8_t>(f[1], 1, 31, d.map_id)) return fail("bad map");
        if (!ParseNumber<uint8_t>(f[2], 0, 255, d.model)) return fail("bad model");
        const auto allowed = AllowedNpcModels(d.map_id);
        if (std::find(allowed.begin(), allowed.end(), d.model) == allowed.end()) {
            return fail("this map's client data does not load that model");
        }
        d.name = std::string(f[3]);
        if (d.name.empty() || d.name.size() > 64) return fail("bad name");
        if (!ParseNumber<uint32_t>(f[4], 1u, 2'000'000'000u, d.hp)) return fail("bad hp");
        if (!ParseNumber<float>(f[5], 0.0f, 3276.0f, d.x)) return fail("bad x");
        if (!ParseNumber<float>(f[6], 0.0f, 3276.0f, d.z)) return fail("bad z");
        if (!ParseNumber<uint8_t>(f[7], 0, 31, d.direction)) return fail("bad dir");
        if (!ParseNumber<uint8_t>(f[8], 1, 50, d.count)) return fail("count must be 1..50");
        if (!ParseNumber<float>(f[9], 0.0f, 50.0f, d.radius)) return fail("radius must be 0..50");
        if (!ParseNumber<float>(f[10], 0.1f, 20.0f, d.speed)) return fail("speed must be 0.1..20");
        total += d.count;
        if (total > kMaxSpawnEntities) return fail("too many entities in total");
        defs.push_back(std::move(d));
    }
    if (!header_seen) {
        error = "missing header line";
        return false;
    }
    out = std::move(defs);
    error.clear();
    return true;
}

uint8_t DirectionTo(float dx, float dz) noexcept {
    const long d = std::lround(std::atan2(dx, dz) / (2.0f * kPi) * 32.0f);
    return static_cast<uint8_t>(d & 31);
}

std::vector<uint8_t> EncodeEntityAppear(const WorldEntity& e) {
    std::vector<uint8_t> b(kEntityAppearSize, 0);
    Put16(b, 0, kOpEntityAppear);
    Put16(b, 2, e.moving ? kOpEntityWalk : kOpEntityStop);
    Put32(b, 4, e.id);
    Put16(b, 12, e.type);
    b[14] = static_cast<uint8_t>(e.direction & 31u);
    Put16(b, 16, e.moving ? static_cast<uint16_t>(std::lround(e.speed * 10.0f)) : uint16_t{0});
    Put16(b, 18, Coord(e.x));
    Put16(b, 20, Coord(e.z));
    Put16(b, 22, Coord(e.moving ? e.tx : e.x));
    Put16(b, 24, Coord(e.moving ? e.tz : e.z));
    Put32(b, 26, e.hp);
    Put32(b, 30, std::max(e.hp, e.max_hp));
    if (e.player) {
        b[0x22] = 1;
        b[0x23] = e.body;
        std::copy(e.appearance.begin(), e.appearance.end(), b.begin() + 0x24);
        Put16(b, 0x2E, e.weapon);
    } else {
        b[0x23] = static_cast<uint8_t>(e.type & 0xFFu); // same as the live server
    }
    b[0x41] = e.role;
    const size_t n = std::min<size_t>(e.client_name.size(), 16);
    b[0x42] = static_cast<uint8_t>(n);
    std::memcpy(b.data() + 0x43, e.client_name.data(), n);
    return b;
}

std::vector<uint8_t> EncodeEntityRemove(uint32_t id) {
    std::vector<uint8_t> b(6, 0);
    Put16(b, 0, kOpEntityRemove);
    Put32(b, 2, id);
    return b;
}

std::vector<uint8_t> EncodeEntityWalk(const WorldEntity& e) {
    std::vector<uint8_t> b(18, 0);
    Put16(b, 0, kOpEntityWalk);
    Put32(b, 2, e.id);
    Put16(b, 6, static_cast<uint16_t>(std::lround(e.speed * 10.0f)));
    Put16(b, 8, Coord(e.x));
    Put16(b, 10, Coord(e.z));
    Put16(b, 12, Coord(e.tx));
    Put16(b, 14, Coord(e.tz));
    return b;
}

std::vector<uint8_t> EncodeEntityStop(const WorldEntity& e) {
    std::vector<uint8_t> b(11, 0);
    Put16(b, 0, kOpEntityStop);
    Put32(b, 2, e.id);
    b[6] = static_cast<uint8_t>(e.direction & 31u);
    Put16(b, 7, Coord(e.x));
    Put16(b, 9, Coord(e.z));
    return b;
}

std::vector<uint8_t> EncodeEntityAnim(uint32_t id, uint16_t anim, uint8_t direction) {
    std::vector<uint8_t> b(13, 0);
    Put16(b, 0, kOpEntityAnim);
    Put32(b, 2, id);
    Put16(b, 10, anim);
    b[12] = static_cast<uint8_t>(direction & 31u);
    return b;
}

// EXP (+9, 8 bytes) stays 0 until the server tracks it. The client stores the durability as sent.
std::vector<uint8_t> EncodeHitResult(const HitTarget& t, uint16_t skill, uint16_t sp, uint16_t durability) {
    std::vector<uint8_t> b(26, 0);
    Put16(b, 0, kOpHitResult);
    Put32(b, 2, t.id);
    Put16(b, 6, skill);
    Put32(b, 17, t.hp);
    Put16(b, 21, durability);
    Put16(b, 23, sp);
    b[25] = t.critical ? 1 : 0;
    return b;
}

std::vector<uint8_t> EncodeMissResult(uint32_t target, uint16_t skill, uint16_t sp) {
    std::vector<uint8_t> b(11, 0);
    Put16(b, 0, kOpMissResult);
    Put32(b, 2, target);
    Put16(b, 6, sp);
    Put16(b, 9, skill);
    return b;
}

std::vector<uint8_t> EncodeHitSeen(uint32_t attacker, const HitTarget& t, uint16_t skill) {
    std::vector<uint8_t> b(18, 0);
    Put16(b, 0, kOpHitSeen);
    Put32(b, 2, attacker);
    Put32(b, 6, t.id);
    Put16(b, 10, skill);
    Put32(b, 13, t.hp);
    return b;
}

std::vector<uint8_t> EncodeAreaResult(std::span<const HitTarget> targets, uint16_t skill, uint16_t sp,
                                      uint16_t durability) {
    const size_t n = std::min(targets.size(), kMaxAreaTargets);
    std::vector<uint8_t> b(17 + 12 * n, 0);
    Put16(b, 0, kOpAreaResult);
    Put16(b, 2, skill);
    b[4] = static_cast<uint8_t>(n);
    Put16(b, 13, durability);
    Put16(b, 15, sp);
    for (size_t i = 0; i < n; ++i) {
        Put32(b, 17 + 12 * i, targets[i].id);
        Put32(b, 21 + 12 * i, targets[i].hp);
    }
    return b;
}

std::vector<uint8_t> EncodeAreaSeen(uint32_t attacker, std::span<const HitTarget> targets, uint16_t skill) {
    const size_t n = std::min(targets.size(), kMaxAreaTargets);
    std::vector<uint8_t> b(10 + 12 * n, 0);
    Put16(b, 0, kOpAreaSeen);
    Put32(b, 2, attacker);
    Put16(b, 6, skill);
    b[9] = static_cast<uint8_t>(n);
    for (size_t i = 0; i < n; ++i) {
        Put32(b, 10 + 12 * i, targets[i].id);
        Put32(b, 14 + 12 * i, targets[i].hp);
    }
    return b;
}

bool AdvanceEntity(WorldEntity& e, float dt_sec) noexcept {
    if (!e.moving) return false;
    const float dx = e.tx - e.x, dz = e.tz - e.z;
    const float dist = std::hypot(dx, dz);
    const float step = e.speed * dt_sec;
    if (dist <= step || dist < 0.01f) {
        e.x = e.tx;
        e.z = e.tz;
        e.moving = false;
        return true;
    }
    e.x += dx / dist * step;
    e.z += dz / dist * step;
    return false;
}

void SpawnWorld::Reset(const std::vector<SpawnDef>& defs, int64_t now_ms, const ShopTable* shops,
                       const CombatTables* tables, const MapTable* maps) {
    entities_.clear();
    last_ms_ = now_ms;
    uint32_t npc_id = kTownNpcIdBase, roamer_id = kRoamerIdBase;
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    for (const SpawnDef& d : defs) {
        const std::string name = ToClientName(d.name);
        const Shop* shop = (shops && !d.monster) ? shops->FindForSpawn(d.name, d.map_id) : nullptr;
        const MonsterStats* stats = (tables && d.monster) ? tables->FindMonster(d.name, d.model, d.hp) : nullptr;
        for (uint32_t i = 0; i < d.count; ++i) {
            WorldEntity e{};
            e.id = (d.monster || d.radius > 0.0f) ? roamer_id++ : npc_id++;
            e.map_id = d.map_id;
            e.type = static_cast<uint16_t>((d.monster ? 0x1200u : 0x1F00u) | d.model);
            e.role = d.monster ? uint8_t{0} : shop ? shop->role : uint8_t{0x0B};
            if (shop) e.shop = shop->npc;
            if (maps && !d.monster && maps->IsStation(d.name, d.map_id)) e.role = kStationRole;
            e.client_name = name;
            e.hp = e.max_hp = d.hp;
            e.monster = d.monster;
            if (stats) e.stats = *stats;
            e.skill_ready_ms.resize(e.stats.skills.size());
            e.x = d.x;
            e.z = d.z;
            if (d.count > 1) { // spread a group over its area
                const float r = std::max(d.radius, 2.0f) * std::sqrt(unit(rng_));
                const float a = unit(rng_) * 2.0f * kPi;
                e.x = std::max(0.0f, d.x + r * std::sin(a));
                e.z = std::max(0.0f, d.z + r * std::cos(a));
            }
            e.home_x = d.x;
            e.home_z = d.z;
            e.radius = d.radius;
            e.speed = d.speed;
            e.direction = d.direction;
            e.next_move_ms = now_ms + 1000 + static_cast<int64_t>(unit(rng_) * 5000.0f);
            entities_.push_back(std::move(e));
        }
    }
}

void SpawnWorld::Revive(WorldEntity& e, int64_t now_ms) {
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const float r = e.radius * std::sqrt(unit(rng_));
    const float a = unit(rng_) * 2.0f * kPi;
    e.x = std::max(0.0f, e.home_x + r * std::sin(a));
    e.z = std::max(0.0f, e.home_z + r * std::cos(a));
    e.hp = e.max_hp;
    e.gone = false;
    e.next_move_ms = now_ms + 3000;
    e.target = 0;
    e.returning = e.moving = e.casting = false;
    e.dealt.clear();
    e.buffs.clear();
}

WorldEntity* SpawnWorld::Find(uint32_t id) noexcept {
    const auto it = std::find_if(entities_.begin(), entities_.end(), [&](const WorldEntity& e) { return e.id == id; });
    return it == entities_.end() ? nullptr : &*it;
}

void SpawnWorld::Schedule(std::string_view name, uint8_t model, uint32_t hp, uint8_t map_id, bool here) {
    for (WorldEntity& e : entities_) {
        if (!e.monster || e.map_id != map_id || (e.type & 0xFFu) != model || e.max_hp != hp || e.stats.name != name) continue;
        e.scheduled = true;
        if (here) continue;
        e.hp = 0;
        e.gone = true;
    }
}

void SpawnWorld::Call(std::string_view name, uint8_t model, uint32_t hp, uint8_t map_id, int64_t now_ms) {
    for (WorldEntity& e : entities_) {
        if (e.scheduled && e.hp == 0 && e.map_id == map_id && (e.type & 0xFFu) == model && e.max_hp == hp && e.stats.name == name) Revive(e, now_ms);
    }
}

// The original looks for a buff for itself first, then takes the first skill that reaches.
const MonsterSkill* SpawnWorld::PickSkill(WorldEntity& e, float dx, float dz, int64_t now_ms) {
    const auto& all = e.stats.skills;
    std::vector<size_t> own;
    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind == MonsterSkill::Itself && now_ms >= e.skill_ready_ms[i]) own.push_back(i);
    }
    size_t pick = all.size();
    if (!own.empty()) pick = own[rng_() % own.size()];
    const float ax = std::abs(dx), az = std::abs(dz);
    for (size_t i = 0; i < all.size() && pick == all.size(); ++i) {
        const MonsterSkill& k = all[i];
        if (k.kind == MonsterSkill::Itself || now_ms < e.skill_ready_ms[i] || (k.keep_off != 0 && ax <= k.keep_off && az <= k.keep_off) ||
            ax > k.range + kMonsterReach || az > k.range + kMonsterReach) continue;
        pick = i;
    }
    if (pick == all.size()) return nullptr;
    e.skill_ready_ms[pick] = now_ms + all[pick].cool_ms;
    return &all[pick];
}

// Chasing, hitting and giving up. Returns false when the monster has nothing to do with anyone.
bool SpawnWorld::Fight(WorldEntity& e, int64_t now_ms, std::span<const PlayerPos> players, std::vector<Update>& out,
                       std::vector<Swing>* swings) {
    const auto walk_to = [&](float x, float z) {
        e.tx = std::max(0.0f, x);
        e.tz = std::max(0.0f, z);
        e.direction = DirectionTo(e.tx - e.x, e.tz - e.z);
        e.moving = true;
        e.next_think_ms = now_ms + 600;
        out.push_back({e.id, EncodeEntityWalk(e)});
    };
    if (e.target == 0 && !e.returning && e.stats.find > 0 && now_ms >= e.next_think_ms) {
        e.next_think_ms = now_ms + 1000;
        float best = 1e9f;
        for (const PlayerPos& p : players) {
            const float dx = std::abs(p.x - e.x), dz = std::abs(p.z - e.z);
            if (p.map_id != e.map_id || dx > e.stats.find || dz > e.stats.find || p.level - e.stats.level >= 10) continue;
            if (dx + dz < best) {
                best = dx + dz;
                e.target = p.id;
            }
        }
        if (e.target != 0) e.chase_since_ms = now_ms;
    }
    if (e.target == 0) {
        if (!e.returning) return false;
        if (!e.moving) e.returning = false;
        return e.returning;
    }

    const auto p = std::find_if(players.begin(), players.end(), [&](const PlayerPos& q) { return q.id == e.target; });
    const float leash = e.stats.run > 0 ? 2.0f * e.stats.run : kDefaultLeash;
    if (p == players.end() || p->map_id != e.map_id || std::hypot(p->x - e.x, p->z - e.z) > leash ||
        now_ms - e.chase_since_ms > kChaseLimitMs) {
        e.target = 0;
        e.returning = true;
        walk_to(e.home_x, e.home_z);
        return true;
    }
    const float dx = p->x - e.x, dz = p->z - e.z, dist = std::hypot(dx, dz);
    if (static_cast<uint64_t>(e.hp) * 100 < static_cast<uint64_t>(e.stats.flee) * e.max_hp) {
        if (!e.moving || now_ms >= e.next_think_ms) {
            const float k = dist < 0.1f ? 0.0f : 8.0f / dist;
            walk_to(e.x - dx * k, e.z - dz * k);
        }
        return true;
    }
    const bool ready = now_ms >= e.next_attack_ms && swings != nullptr;
    const MonsterSkill* skill = ready ? PickSkill(e, dx, dz, now_ms) : nullptr;
    if (!ready && e.casting) return true;
    e.casting = skill != nullptr;
    if (skill != nullptr || (std::abs(dx) <= kMonsterReach && std::abs(dz) <= kMonsterReach)) {
        if (e.moving) {
            e.moving = false;
            e.direction = DirectionTo(dx, dz);
            out.push_back({e.id, EncodeEntityStop(e)});
        }
        if (ready) {
            const BuffSums sums = SumBuffs(e.buffs);
            const double slower = std::max(-90.0, sums[kBuffSlower] - sums[kBuffFaster]);
            e.next_attack_ms = now_ms + e.stats.attack_ms + static_cast<int64_t>(e.stats.attack_ms * slower / 100.0);
            e.direction = DirectionTo(dx, dz);
            swings->push_back({e.id, e.target, skill});
        }
        return true;
    }
    // Stop one step short, so the two do not stand inside each other.
    const float gx = p->x - dx / dist, gz = p->z - dz / dist;
    if (!e.moving || (now_ms >= e.next_think_ms && std::hypot(gx - e.tx, gz - e.tz) > 0.5f)) walk_to(gx, gz);
    return true;
}

std::vector<SpawnWorld::Update> SpawnWorld::Tick(int64_t now_ms, std::span<const PlayerPos> players, std::vector<Swing>* swings) {
    std::vector<Update> out;
    const float dt = static_cast<float>(std::clamp<int64_t>(now_ms - last_ms_, 0, 1000)) / 1000.0f;
    last_ms_ = now_ms;
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    for (WorldEntity& e : entities_) {
        if (e.hp == 0) {
            if (now_ms - e.died_ms >= kCorpseMs) e.gone = true;
            if (e.scheduled || now_ms - e.died_ms < std::max<int64_t>(kRespawnMs, e.stats.respawn_ms)) continue;
            Revive(e, now_ms);
            continue;
        }
        const bool held = !e.buffs.empty() && IsHeld(e.buffs);
        const float normal_speed = e.speed;
        if (held) {
            if (e.moving) {
                e.moving = false;
                out.push_back({e.id, EncodeEntityStop(e)});
            }
            continue;
        }
        if (!e.buffs.empty()) { // the values are in tenths of a unit per second
            const BuffSums sums = SumBuffs(e.buffs);
            e.speed = std::max(0.3f, e.speed + static_cast<float>(sums[kBuffSpeedUp] - sums[kBuffSpeedDown]) * 0.1f);
        }
        struct Restore {
            float& to;
            float value;
            ~Restore() { to = value; }
        } const restore{e.speed, normal_speed};
        if (e.monster && (e.target != 0 || e.returning || e.stats.find > 0)) {
            if (e.target != 0 || e.returning) {
                if (AdvanceEntity(e, dt)) out.push_back({e.id, EncodeEntityStop(e)});
                e.next_move_ms = now_ms + 2000;
            }
            if (Fight(e, now_ms, players, out, swings)) continue;
        }
        if (e.radius <= 0.0f) continue;
        if (e.moving) {
            if (AdvanceEntity(e, dt)) {
                e.next_move_ms = now_ms + 2000 + static_cast<int64_t>(unit(rng_) * 5000.0f);
                out.push_back({e.id, EncodeEntityStop(e)});
            }
        } else if (now_ms >= e.next_move_ms) {
            const float r = e.radius * std::sqrt(unit(rng_));
            const float a = unit(rng_) * 2.0f * kPi;
            e.tx = std::max(0.0f, e.home_x + r * std::sin(a));
            e.tz = std::max(0.0f, e.home_z + r * std::cos(a));
            e.direction = DirectionTo(e.tx - e.x, e.tz - e.z);
            e.moving = true;
            out.push_back({e.id, EncodeEntityWalk(e)});
        }
    }
    return out;
}

SpawnWorld::HitOutcome SpawnWorld::Aim(uint32_t target, uint8_t map_id, float x, float z, WorldEntity*& monster, float reach) {
    const auto it = std::find_if(entities_.begin(), entities_.end(), [&](const WorldEntity& e) { return e.id == target; });
    if (it == entities_.end() || !it->monster || it->hp == 0 || it->map_id != map_id) return HitOutcome::Ignored;
    if (!(std::hypot(it->x - x, it->z - z) <= std::min(reach, kMaxHitRange))) return HitOutcome::OutOfRange;
    monster = &*it;
    return HitOutcome::Hit;
}

std::vector<SpawnWorld::Faded> SpawnWorld::TickBuffs(int64_t passed_ms) {
    std::vector<Faded> out;
    for (WorldEntity& e : entities_) {
        if (e.buffs.empty()) continue;
        for (const Buff& b : nage64::TickBuffs(e.buffs, passed_ms)) out.push_back({e.id, b});
    }
    return out;
}

void SpawnWorld::Damage(WorldEntity& e, uint32_t player, uint32_t damage, int64_t now_ms) {
    damage = std::min(damage, e.hp);
    e.hp -= damage;
    if (damage > 0) {
        const auto it = std::find_if(e.dealt.begin(), e.dealt.end(), [&](const auto& d) { return d.first == player; });
        if (it == e.dealt.end()) e.dealt.emplace_back(player, damage);
        else it->second += damage;
    }
    if (e.hp == 0) {
        e.died_ms = now_ms;
        e.moving = false;
        e.target = 0;
        return;
    }
    if (e.target == 0) {
        e.target = player;
        e.returning = false;
        e.chase_since_ms = now_ms;
        e.next_attack_ms = std::max(e.next_attack_ms, now_ms + 500);
    }
}

std::vector<std::vector<uint8_t>> RefreshView(EntityView& view, uint32_t self_id, uint8_t map_id, float x, float z,
                                              std::span<const WorldEntity* const> all) {
    std::vector<std::pair<float, const WorldEntity*>> near_by;
    for (const WorldEntity* e : all) {
        if (e->id == self_id || e->map_id != map_id || e->gone) continue;
        if (e->hp == 0 && !view.known.contains(e->id)) continue; // never show a new corpse
        const float d = std::hypot(e->x - x, e->z - z);
        // Hysteresis: something already on screen stays a little longer, so the edge does not flicker.
        if (d <= (view.known.contains(e->id) ? kViewRange * 1.15f : kViewRange)) near_by.emplace_back(d, e);
    }
    std::sort(near_by.begin(), near_by.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if (near_by.size() > kMaxVisibleEntities) near_by.resize(kMaxVisibleEntities);

    std::unordered_set<uint32_t> now;
    for (const auto& [d, e] : near_by) now.insert(e->id);
    std::vector<std::vector<uint8_t>> out;
    for (const uint32_t id : view.known) {
        if (!now.contains(id)) out.push_back(EncodeEntityRemove(id));
    }
    for (const auto& [d, e] : near_by) {
        if (!view.known.contains(e->id)) out.push_back(EncodeEntityAppear(*e));
    }
    view.known = std::move(now);
    return out;
}

} // namespace nage64
