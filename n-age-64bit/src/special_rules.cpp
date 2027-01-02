#include "nage64/special_rules.hpp"

#include <algorithm>
#include <cstring>

namespace nage64 {
namespace {

using Bytes = std::vector<uint8_t>;

template <class T>
void Put(Bytes& b, T v) {
    const size_t at = b.size();
    b.resize(at + sizeof(T));
    std::memcpy(b.data() + at, &v, sizeof(T));
}

uint16_t Coord(float v) { return static_cast<uint16_t>(std::clamp(v * 20.0f, 0.0f, 65535.0f)); }
bool Mind(uint8_t skill) noexcept { return skill == kSkillChakra || skill == kSkillPrana; }

} // namespace

Bytes EncodeBuffOn(uint32_t target, const Buff& b, float x, float z) {
    Bytes p;
    Put(p, kOpBuffOn); Put(p, b.caster); Put(p, target); Put(p, b.kind); Put(p, b.skill); Put(p, b.no); Put(p, b.value);
    Put(p, static_cast<int32_t>(b.left_ms)); Put(p, Coord(x)); Put(p, Coord(z)); Put(p, b.level);
    return p;
}

Bytes EncodeBuffOff(uint32_t target, const Buff& b) {
    Bytes p;
    Put(p, kOpBuffOff); Put(p, target); Put(p, b.kind); Put(p, b.skill); Put(p, b.no); Put(p, b.value);
    return p;
}

Bytes EncodeWord(uint16_t op, uint16_t value) {
    Bytes p;
    Put(p, op); Put(p, value);
    return p;
}

Bytes EncodeGauges(int32_t hp, int32_t sp) {
    Bytes p;
    Put(p, kOpGauges); Put(p, hp); Put(p, static_cast<uint16_t>(std::clamp(sp, 0, 65535)));
    return p;
}

BuffSums SumBuffs(std::span<const Buff> buffs) noexcept {
    BuffSums s{};
    for (const Buff& b : buffs) {
        size_t kind = b.kind;
        if (b.Timed()) kind = kind == kTimedDp ? kBuffDpUp : kind == kTimedAp ? kBuffApUp : kind == kTimedSpeed ? kBuffSpeedUp : 0;
        if (kind != 0 && kind < s.size()) s[kind] += b.value;
    }
    return s;
}

bool IsHeld(std::span<const Buff> buffs) noexcept {
    return std::any_of(buffs.begin(), buffs.end(), [](const Buff& b) {
        return b.Timed() ? b.kind == kTimedHeld || b.kind == kTimedStunned : b.kind == kBuffHeld || b.kind == kTimedStunned;
    });
}

std::vector<Buff> TickBuffs(std::vector<Buff>& buffs, int64_t passed_ms) {
    return TakeBuffs(buffs, [passed_ms](Buff& b) { return !b.aura && (b.left_ms -= passed_ms) <= 0; });
}

int SpecialPointTotal(const Progress& p) noexcept {
    int total = p.hero ? 20 : 0;
    const int skill = p.job < p.skill_exp.size() ? p.skill_exp[p.job] / kSkillLevelExp : 0;
    for (int i = 20; i <= skill; ++i) total += i >= 40 && i <= 100 && i % 2 == 0 ? 2 : 1;
    if (p.level > 100) total += p.level - 100;
    return std::min(total, kMaxSpecialPoints);
}

bool GrantSpecialPoints(Progress& p) noexcept {
    int have = p.sk_points;
    for (const uint8_t v : p.specials) have += v;
    const int missing = SpecialPointTotal(p) - have;
    if (missing <= 0) return false;
    p.sk_points = static_cast<uint16_t>(p.sk_points + missing);
    return true;
}

void CheckSpecialPoints(Progress& p) noexcept {
    int have = p.sk_points;
    for (const uint8_t v : p.specials) have += v;
    const int total = SpecialPointTotal(p);
    if (have == total) return;
    p.specials.fill(0);
    p.sk_points = static_cast<uint16_t>(total);
}

std::optional<Bytes> HandleLearnSpecial(Progress& p, const CombatTables& t, std::span<const uint8_t> packet) {
    if (packet.size() < 3 || (packet[0] | packet[1] << 8) != kOpLearnSpecial) return std::nullopt;
    const uint8_t no = packet[2];
    const auto reject = [](uint16_t why) { return EncodeWord(kOpLearnReject, why); };
    const Special* s = no == 0 || no > p.specials.size() ? nullptr : t.FindSpecial(p.job, no);
    if (s == nullptr) return reject(1);
    if (p.sk_points == 0) return reject(3);
    uint8_t& level = p.specials[no - 1u];
    if (s->need_blv > p.level) return reject(8);
    if (s->need_blv > 0 && (p.level - s->need_blv + s->blv_step) / s->blv_step <= level) return reject(4);
    const int skill = p.skill_exp[p.job] / kSkillLevelExp;
    if (s->need_level > skill) return reject(6);
    if (level >= s->max_level) return reject(4);
    for (const auto& [other, at_least] : s->needs) {
        if (other == 0 || other > p.specials.size() || p.specials[other - 1u] < at_least) return reject(7);
    }
    ++level;
    --p.sk_points;
    return Bytes{static_cast<uint8_t>(kOpSpecialLearned & 0xFFu), static_cast<uint8_t>(kOpSpecialLearned >> 8u), no, level};
}

std::optional<Bytes> HandleSpecialKey(Progress& p, std::span<const uint8_t> packet) {
    const int op = packet.size() < 4 ? 0 : packet[0] | packet[1] << 8;
    const bool move = op == kOpMoveKey && packet.size() >= 5;
    if (op != kOpSetKey && !move) return std::nullopt;
    const int most = p.job == 0 ? 9 : p.job == 2 ? 10 : p.job == 6 || p.job == 7 ? 29 : 0;
    const uint8_t no = packet[2];
    const size_t from = packet[3] - size_t{1}, to = move ? packet[4] - size_t{1} : from;
    // The original lets key 11 through, which is past the end of its table.
    if (no > most || from >= p.keys.size() || to >= p.keys.size()) return EncodeWord(move ? kOpMoveKeyReject : kOpSetKeyReject, 3);
    p.keys[from] = 0;
    p.keys[to] = no;
    const uint16_t done = move ? kOpKeyMoved : kOpKeySet;
    return Bytes{static_cast<uint8_t>(done & 0xFFu), static_cast<uint8_t>(done >> 8u)};
}

int SpecialLevel(const Fighter& f, uint8_t no) noexcept {
    if (no == 0 || no > f.p.specials.size() || f.p.specials[no - 1u] == 0) return 0;
    return std::max(0, static_cast<int>(f.p.specials[no - 1u] + (f.buffs[kBuffSpecialUp] - f.buffs[kBuffSpecialDown])));
}

int SpecialCost(const Special& s, int level) noexcept { return static_cast<int>(s.sp + level * s.sp_up); }

int64_t SpecialCooldown(const Special& s, int level, const BuffSums& own) noexcept {
    if (!Mind(s.skill)) return 0; // only the mind classes have to wait
    const auto ms = static_cast<int>(s.cool + level * s.cool_up);
    return std::max(0, ms + static_cast<int>(ms * (own[kBuffSlower] - own[kBuffFaster]) / 100.0));
}

float SpecialReach(const Special& s, int level) noexcept {
    const int scope = static_cast<int>(s.scope + static_cast<int>(level * s.scope_up));
    return static_cast<float>(static_cast<int>(s.length) + static_cast<int>(level * s.length_up) + (s.scope > 0 ? scope + 5 : 4));
}

int SpecialHitChance(const Fighter& f, const Special& s, int level, const BuffSums& target, int target_level) noexcept {
    int chance = static_cast<int>(level * s.dice_up) + static_cast<int>(s.dice);
    if (s.skill == kSkillChakra && s.no == 21) chance = static_cast<int>(level * s.ap_up) - (target_level - f.p.level);
    chance += static_cast<int>(f.buffs[kBuffSpecialHitUp] - f.buffs[kBuffSpecialHitDown]);
    chance -= static_cast<int>(target[kBuffEvadeUp] - target[kBuffEvadeDown]);
    return static_cast<int>(chance + chance * LevelPenalty(f.p.job, static_cast<int>(f.p.level) - target_level));
}

int SpecialAp(const Fighter& f, const CombatTables& t, const Special& s, int level, const ActRule& act, int target_bulk) noexcept {
    const int gear = f.gear.attack + f.gear.ap, base = f.BaseAp();
    int total = 0;
    if (!Mind(s.skill)) {
        total = static_cast<int>(base * s.ap + base * level * s.ap_up);
        if (f.gear.weapon_ratio > 0) {
            total += (base + act.add_ap + (s.skill == kSkillBrandish ? 5 : 0)) * f.gear.weapon_ratio / 10 + f.p.level;
        }
        total += gear;
    } else {
        double passive = 0; // the passive at the end of each chakra tree
        if (s.skill == kSkillChakra) {
            for (const uint8_t no : {uint8_t{6}, uint8_t{12}, uint8_t{18}}) {
                const Special* q = t.FindSpecial(kSkillChakra, no);
                if (q == nullptr || q->tree != s.tree || SpecialLevel(f, no) == 0) continue;
                passive = SpecialLevel(f, no) * q->ap_up;
                break;
            }
        }
        total = static_cast<int>(level * (passive + s.ap_up) + s.ap);
        if (s.skill == kSkillPrana) {
            if (s.no <= 6) total += gear + base;
        } else if (s.no == 13) {
            total *= static_cast<int>(gear * 0.8);
        } else if (s.no == 14 || s.no == 15) {
            total *= static_cast<int>(gear * 0.45);
        } else if (s.no == 16 || s.no == 17) {
            total *= gear + gear;
        } else if (s.no == 21) {
            total = static_cast<int>(target_bulk / 100.0 * 80.0);
        } else if (s.no != 6 && s.no != 12 && s.no <= 20 && s.no != 18) {
            total += gear;
        }
    }
    total = std::max(0, total);
    return total + total * f.gear.ap_pct / 100;
}

int NormalAp(const Fighter& f, const CombatTables& t, const ActRule& act) noexcept {
    int v = f.ApRange(act).second;
    if (act.skill != kSkillPrana || f.p.job != kSkillPrana) return v;
    for (const uint8_t no : {uint8_t{8}, uint8_t{7}}) {
        const Special* s = t.FindSpecial(kSkillPrana, no);
        const int level = SpecialLevel(f, no);
        if (s == nullptr || level == 0) continue;
        v += static_cast<int>(level * s->ap_up) + static_cast<int>(s->ap);
        break;
    }
    if (const Special* s = t.FindSpecial(kSkillPrana, 9); s != nullptr && SpecialLevel(f, 9) > 0) {
        v += static_cast<int>(v * (SpecialLevel(f, 9) * s->ap_up + 0.2) + s->ap);
    }
    return v;
}

Buff TimedBuff(const Special& s, int level, uint32_t caster, uint16_t caster_level) noexcept {
    Buff b{caster, s.skill, s.no, s.effect, static_cast<uint8_t>(std::min(level, 255)), 0.0f, 0, false};
    if (s.effect == kTimedAp) b.value = static_cast<float>(static_cast<int>(level * s.ap_up));
    if (s.effect == kTimedDp) b.value = static_cast<float>(static_cast<int>(level * s.dp_up));
    if (s.effect == kTimedSpeed) b.value = static_cast<float>(static_cast<int>(level * s.speed_up));
    if (s.effect == 0 || s.cool <= 0) return b;
    b.left_ms = static_cast<int64_t>(s.cool) + static_cast<int>(level * s.cool_up);
    if (s.effect != kTimedHeld && s.effect != kTimedStunned) b.left_ms += caster_level * 1000;
    return b;
}

bool AddTimedBuff(std::vector<Buff>& buffs, Buff& b, const Special& s) {
    if (b.kind == 0 || b.left_ms <= 0) return false;
    const auto it = std::find_if(buffs.begin(), buffs.end(), [&](const Buff& x) { return x.skill == b.skill && x.no == b.no; });
    if (it != buffs.end()) {
        if (b.kind == kTimedHeld || b.kind == kTimedStunned) return false;
        b.left_ms = it->left_ms = std::min<int64_t>(it->left_ms + b.left_ms, s.max_delay);
        b.value = it->value; // a longer buff keeps the strength it started with
        return true;
    }
    const auto timed = std::count_if(buffs.begin(), buffs.end(), [](const Buff& x) { return x.Timed(); });
    if (static_cast<size_t>(timed) >= kMaxTimedBuffs) return false;
    b.left_ms = std::min<int64_t>(b.left_ms, s.max_delay);
    buffs.push_back(b);
    return true;
}

Buff EffectBuff(const Special& s, const SpecialEffect& e, int level, uint32_t caster) noexcept {
    Buff b{caster, s.skill, s.no, e.kind, static_cast<uint8_t>(std::min(level, 255)), 0.0f, 0, s.kind == kSpecialAura};
    const double grown = level * e.value_up + e.value;
    b.left_ms = static_cast<int64_t>(e.ms) + static_cast<int64_t>(e.ms_up) * level;
    switch (e.kind) {
    case 13: case 29: case 30: case 33: case kBuffRevive: case kBuffPushed: case kBuffDrainSp: case kBuffDrainHp: case kBuffTeleport:
        b.left_ms = e.kind == kBuffTeleport ? b.left_ms : 0;
        b.value = static_cast<float>(e.kind == kBuffPushed ? level * e.value_up : e.kind == kBuffRevive ? grown
                                     : e.kind == kBuffDrainSp || e.kind == kBuffDrainHp ? e.value : 0.0);
        break;
    case 15: case 16: case 31: case kBuffHeld: b.value = 1.0f; break;
    case kBuffCleared: break;
    default:
        b.value = static_cast<float>(e.kind >= kBuffStrUp && e.kind <= kBuffSptDown ? (e.value_up > 0 ? level / e.value_up : 0.0) : grown);
    }
    return b;
}

bool EffectTakes(const SpecialEffect& e, int level, const BuffSums& target, Rng& rng) {
    int chance = static_cast<int>(level * e.prob_up + e.prob);
    if (chance == 0) return true;
    chance -= static_cast<int>(target[kBuffResistUp] - target[kBuffResistDown]);
    return chance >= static_cast<int>(rng() % 100u);
}

} // namespace nage64
