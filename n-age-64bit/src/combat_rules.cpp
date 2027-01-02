#include "nage64/combat_rules.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "nage64/tsv.hpp"

namespace nage64 {
namespace {

int Roll(Rng& rng, int n) { return n <= 1 ? 0 : std::uniform_int_distribution<int>(0, n - 1)(rng); }

// Share of a skill's experience by how far it is above the target's dodge.
double SkillFactor(int diff) noexcept {
    if (diff <= -21) return 1.2;
    if (diff <= 10) return 1.0;
    if (diff <= 20) return 0.8;
    if (diff <= 30) return 0.6;
    if (diff <= 40) return 0.4;
    return diff <= 50 ? 0.2 : 0.1;
}

void AddSkill(Progress& p, uint8_t skill, int64_t amount, SkillChanges& out) {
    int32_t& exp = p.skill_exp[skill];
    const int before = exp / kSkillLevelExp;
    exp = static_cast<int32_t>(std::clamp<int64_t>(exp + amount, 0, kSkillExpCap));
    if (const int now = exp / kSkillLevelExp; now != before) out.emplace_back(skill, static_cast<uint8_t>(now));
}

void GainTactic(Progress& p, const Fighter& f, const CombatTables& t, double factor, Rng& rng, SkillChanges& out) {
    const int level = f.SkillLevel(kSkillTactic);
    if (level >= 100 || Roll(rng, 15) < 10) return;
    AddSkill(p, kSkillTactic, static_cast<int64_t>(t.SkillGain(kSkillTactic, level) * factor), out);
}

} // namespace

double LevelPenalty(uint8_t job, int diff) noexcept {
    switch (job) {
    case kSkillMartial:  return diff >= -1 ? 0.0 : diff <= -10 ? -0.8 : (diff + 1) / 10.0;
    case kSkillBrandish: return diff >= 0 ? 0.0 : diff <= -8 ? -0.9 : diff * 0.05 - 0.5;
    case kSkillChakra:   return diff >= 0 ? 0.0 : diff <= -5 ? -0.9 : diff * 0.1 - 0.4;
    case kSkillPrana:    return diff >= 0 ? 0.0 : diff <= -6 ? -0.9 : diff * 0.05 - 0.6;
    default:             return 0.0;
    }
}

Progress Progress::From(const EnterWorldSnapshot& s) {
    Progress p{};
    p.level = s.level;
    p.exp = s.exp;
    p.hp = s.hp;
    p.sp = s.sp;
    p.stm = s.stm;
    p.str = s.stat_str;
    p.dex = s.stat_dex;
    p.esp = s.stat_esp;
    p.spt = s.stat_spt;
    p.intel = s.stat_int;
    p.lv_points = s.lv_points;
    p.sk_points = s.sk_points;
    p.job = s.base_skill;
    p.hero = s.hero != 0;
    p.skill_exp = s.skill_exp;
    p.specials = s.passive_skills;
    p.keys = s.skill_keys;
    return p;
}

void Progress::ApplyTo(EnterWorldSnapshot& s) const {
    s.level = level;
    s.exp = exp;
    s.hp = hp;
    s.sp = sp;
    s.stm = stm;
    s.stat_str = str;
    s.stat_dex = dex;
    s.stat_esp = esp;
    s.stat_spt = spt;
    s.stat_int = intel;
    s.lv_points = lv_points;
    s.sk_points = sk_points;
    s.skill_exp = skill_exp;
    s.passive_skills = specials;
    s.skill_keys = keys;
}

bool CombatTables::ParseMonsters(std::string_view text, std::string& error) {
    std::vector<MonsterStats> rows;
    // act:kind:keep_off:range:ap_max:ap_min:cool_s:no_counter, separated by commas
    const auto skills = [](std::string_view s, std::vector<MonsterSkill>& to) {
        while (!s.empty() && s != "-") {
            const size_t comma = s.find(',');
            std::string_view g = s.substr(0, comma);
            s.remove_prefix(comma == std::string_view::npos ? s.size() : comma + 1);
            std::array<std::string_view, 8> f{};
            for (size_t i = 0; i < f.size(); ++i) {
                const size_t colon = g.find(':');
                if ((colon == std::string_view::npos) != (i + 1 == f.size())) return false;
                f[i] = g.substr(0, colon);
                g.remove_prefix(colon == std::string_view::npos ? g.size() : colon + 1);
            }
            MonsterSkill k{};
            int cool_s = 0, no_counter = 0;
            if (!TsvNumber(f[0], 1, 65535, k.act) || !TsvNumber(f[1], 0, 2, k.kind) || !TsvNumber(f[2], 0, 255, k.keep_off) ||
                !TsvNumber(f[3], 0, 255, k.range) || !TsvNumber(f[4], 0, 255, k.ap_max) || !TsvNumber(f[5], 0, 255, k.ap_min) ||
                !TsvNumber(f[6], 0, 255, cool_s) || !TsvNumber(f[7], 0, 1, no_counter)) return false;
            k.cool_ms = static_cast<uint32_t>(cool_s) * 1000u;
            k.no_counter = no_counter != 0;
            to.push_back(k);
        }
        return to.size() <= 5;
    };
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        MonsterStats m{};
        m.name = std::string(f[0]);
        const bool ok = TsvNumber(f[1], 0, 255, m.model) && TsvNumber(f[2], 1, 2'000'000'000, m.hp) &&
            TsvNumber(f[3], 0, 1000, m.level) && TsvNumber(f[4], 0, 1'000'000'000'000, m.exp) &&
            TsvNumber(f[5], 0, 10'000'000, m.ap) && TsvNumber(f[6], 0, 10'000'000, m.max_addap) &&
            TsvNumber(f[7], 0, 10'000'000, m.dp) && TsvNumber(f[8], 0, 255, m.dodge) && TsvNumber(f[9], 0, 255, m.martial) &&
            TsvNumber(f[10], 0, 255, m.find) && TsvNumber(f[11], 0, 255, m.run) && TsvNumber(f[12], 0, 3'600'000, m.attack_ms) &&
            TsvNumber(f[13], 0, 604'800'000, m.respawn_ms) && TsvNumber(f[14], 0, 100, m.flee) && TsvNumber(f[15], 0, 65535, m.drops) &&
            TsvNumber(f[16], 0, 255, m.boss_drops);
        if (!ok) return "bad monster";
        m.no_counter = f[17] == "1";
        if (!skills(f[18], m.skills)) return "bad skills";
        m.attack_ms = std::max<uint32_t>(m.attack_ms, 500);
        m.respawn_ms = std::max<uint32_t>(m.respawn_ms, 10'000);
        rows.push_back(std::move(m));
        return nullptr;
    };
    if (!ReadTsv(text, "name\tmodel\thp\tlevel\texp\tap\tmax_addap\tdp\tdodge\tmartial\tfind\trun\tattack_ms\trespawn_ms\tflee\tdrops\t"
                       "boss_drops\tno_counter\tskills", 19, error, row)) return false;
    monsters_ = std::move(rows);
    return true;
}

bool CombatTables::ParseLevels(std::string_view text, std::string& error) {
    std::vector<uint64_t> rows(1, 0);
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        uint64_t next = 0;
        size_t level = 0;
        if (!TsvNumber(f[0], 1, kMaxLevel, level) || level != rows.size()) return "levels must count up from 1";
        if (!TsvNumber(f[1], 1, 1'000'000'000'000'000, next)) return "bad next_exp";
        rows.push_back(next);
        return nullptr;
    };
    if (!ReadTsv(text, "level\tnext_exp", 2, error, row)) return false;
    levels_ = std::move(rows);
    return true;
}

bool CombatTables::ParseSkills(std::string_view text, std::string& error) {
    std::vector<SkillRow> rows;
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        constexpr uint8_t gains[] = {kSkillMartial, kSkillDodge, kSkillBrandish, kSkillTactic, kSkillChakra, kSkillPrana, kSkillLuck};
        constexpr uint8_t probs[] = {kSkillMartial, kSkillBrandish, kSkillChakra, kSkillPrana, kSkillTactic};
        SkillRow r{};
        size_t level = 0;
        if (!TsvNumber(f[0], 0, 100, level) || level != rows.size()) return "levels must count up from 0";
        for (size_t i = 0; i < 7; ++i) if (!TsvNumber(f[1 + i], 0, kSkillExpCap, r.gain[gains[i]])) return "bad gain";
        for (size_t i = 0; i < 5; ++i) if (!TsvNumber(f[8 + i], 0, 100'000, r.prob[probs[i]])) return "bad prob";
        rows.push_back(r);
        return nullptr;
    };
    if (!ReadTsv(text, "level\tgain_martial\tgain_dodge\tgain_brandish\tgain_tactic\tgain_chakra\tgain_prana\tgain_luck\t"
                       "prob_martial\tprob_brandish\tprob_chakra\tprob_prana\tprob_tactic", 13, error, row)) return false;
    skills_ = std::move(rows);
    return true;
}

bool CombatTables::ParseActs(std::string_view text, std::string& error) {
    std::unordered_map<uint16_t, ActRule> rows;
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        uint16_t act = 0;
        ActRule r{};
        const bool ok = TsvNumber(f[0], 0, 65535, act) && TsvNumber(f[1], 0, 255, r.special) && TsvNumber(f[2], 0, 7, r.skill) &&
            TsvNumber(f[3], 0, 255, r.need_level) && TsvNumber(f[4], -100'000, 100'000, r.add_ap) && TsvNumber(f[5], 0, 100, r.min_ap) &&
            TsvNumber(f[6], 0, 255, r.crit_bonus) && TsvNumber(f[7], 0, 255, r.crit_chance);
        if (!ok) return "bad act";
        return rows.emplace(act, r).second ? nullptr : "act listed twice";
    };
    if (!ReadTsv(text, "act\tspecial\tskill\tneed_level\tadd_ap\tmin_ap\tcrit_bonus\tcrit_chance", 8, error, row)) return false;
    acts_ = std::move(rows);
    return true;
}

bool CombatTables::ParseItemStats(std::string_view text, std::string& error) {
    std::unordered_map<uint16_t, GearStats> rows;
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        uint16_t item = 0;
        GearStats g{};
        if (!TsvNumber(f[0], 1, 65535, item)) return "bad item";
        int32_t* const to[] = {&g.attack, &g.defence, &g.str, &g.dex, &g.intel, &g.esp, &g.spt, &g.hp, &g.sp, &g.stm, &g.ap, &g.dp,
                               &g.skill[kSkillMartial], &g.skill[kSkillBrandish], &g.skill[kSkillDodge], &g.skill[kSkillTactic],
                               &g.skill[kSkillChakra], &g.skill[kSkillPrana], &g.hit_pct, &g.def_pct, &g.ap_pct, &g.weapon_ratio,
                               &g.use_hp, &g.use_sp, &g.use_stm};
        static_assert(std::size(to) == 25);
        for (size_t i = 0; i < std::size(to); ++i) if (!TsvNumber(f[1 + i], -1'000'000, 1'000'000, *to[i])) return "bad number";
        return rows.emplace(item, g).second ? nullptr : "item listed twice";
    };
    if (!ReadTsv(text, "item\tattack\tdefence\tstr\tdex\tint\tesp\tspt\thp\tsp\tstm\tap\tdp\tmartial\tbrandish\tdodge\ttactic\tchakra\tprana\t"
                       "hit_pct\tdef_pct\tap_pct\tratio\tuse_hp\tuse_sp\tuse_stm", 26, error, row)) return false;
    items_ = std::move(rows);
    return true;
}

bool CombatTables::ParseDrops(std::string_view text, std::string& error) {
    std::unordered_map<uint16_t, std::vector<DropRow>> rows;
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        uint16_t group = 0;
        DropRow d{};
        if (!TsvNumber(f[0], 1, 65535, group) || !TsvNumber(f[1], 0, 65535, d.item) || !TsvNumber(f[2], 0, 10'000'000, d.prob) ||
            !TsvNumber(f[3], 0, 2'000'000'000, d.min_money) || !TsvNumber(f[4], 0, 2'000'000'000, d.max_money)) return "bad drop";
        rows[group].push_back(d);
        return nullptr;
    };
    if (!ReadTsv(text, "group\titem\tprob\tmin\tmax", 5, error, row)) return false;
    drops_ = std::move(rows);
    return true;
}

bool CombatTables::ParseSpecials(std::string_view text, std::string& error) {
    std::vector<Special> rows;
    // "a:b:c,d:e:f" -> calls each({a, b, c}) for every group
    const auto groups = [](std::string_view s, auto each) {
        while (!s.empty() && s != "-") {
            const size_t comma = s.find(',');
            std::string_view g = s.substr(0, comma);
            s.remove_prefix(comma == std::string_view::npos ? s.size() : comma + 1);
            std::vector<double> v;
            while (true) {
                const size_t colon = g.find(':');
                double d = 0;
                if (!TsvReal(g.substr(0, colon), 1e7, d)) return false;
                v.push_back(d);
                if (colon == std::string_view::npos) break;
                g.remove_prefix(colon + 1);
            }
            if (!each(v)) return false;
        }
        return true;
    };
    const auto byte = [](double v) { return static_cast<uint8_t>(std::clamp(v, 0.0, 255.0)); };
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        Special s{};
        int passive = 0;
        if (!TsvNumber(f[0], 0, 7, s.skill) || !TsvNumber(f[1], 1, 29, s.no) || !TsvNumber(f[2], 0, 4, s.kind) ||
            !TsvNumber(f[3], 0, 1, passive) || !TsvNumber(f[4], 0, 255, s.tree) || !TsvNumber(f[5], 0, 255, s.target) ||
            !TsvNumber(f[6], 0, 255, s.need_level) || !TsvNumber(f[7], 0, 300, s.need_blv) || !TsvNumber(f[8], 1, 300, s.blv_step) ||
            !TsvNumber(f[9], 0, 255, s.max_level) || !TsvNumber(f[10], 0, 46, s.effect) || !TsvNumber(f[11], 0, 86'400'000, s.max_delay)) return "bad special";
        s.passive = passive != 0;
        double* const to[] = {&s.ap, &s.ap_up, &s.dp_up, &s.speed_up, &s.sp, &s.sp_up, &s.cool, &s.cool_up, &s.length, &s.length_up,
                              &s.scope, &s.scope_up, &s.dice, &s.dice_up};
        for (size_t i = 0; i < std::size(to); ++i) if (!TsvReal(f[12 + i], 1e7, *to[i])) return "bad number";
        if (!groups(f[26], [&](const std::vector<double>& v) {
                if (v.size() != 2) return false;
                s.needs.emplace_back(byte(v[0]), byte(v[1]));
                return true;
            })) return "bad needs";
        if (!groups(f[27], [&](const std::vector<double>& v) { // kind, need level, prob, up, value, up, ms, up, cleared kinds
                if (v.size() < 8 || v[0] < 1 || v[0] > 46) return false;
                SpecialEffect e{byte(v[0]), byte(v[1]), v[2], v[3], v[4], v[5], static_cast<int32_t>(v[6]), static_cast<int32_t>(v[7]), {}};
                for (size_t i = 8; i < v.size(); ++i) e.clears.push_back(byte(v[i]));
                s.effects.push_back(std::move(e));
                return true;
            })) return "bad effects";
        for (const Special& o : rows) if (o.skill == s.skill && o.no == s.no) return "special listed twice";
        rows.push_back(std::move(s));
        return nullptr;
    };
    if (!ReadTsv(text, "skill\tno\tkind\tpassive\ttree\ttarget\tneed_level\tneed_blv\tblv_step\tmax_level\teffect\tmax_delay\t"
                       "ap\tap_up\tdp_up\tspeed_up\tsp\tsp_up\tcool\tcool_up\tlength\tlength_up\tscope\tscope_up\tdice\tdice_up\t"
                       "needs\teffects", 28, error, row)) return false;
    specials_ = std::move(rows);
    return true;
}

const Special* CombatTables::FindSpecial(uint8_t skill, uint8_t no) const noexcept {
    const auto it = std::find_if(specials_.begin(), specials_.end(), [&](const Special& s) { return s.skill == skill && s.no == no; });
    return it == specials_.end() ? nullptr : &*it;
}

const MonsterStats* CombatTables::FindMonster(std::string_view name, uint8_t model, uint32_t hp) const noexcept {
    const MonsterStats* best = nullptr;
    const auto off = [hp](const MonsterStats& m) { return m.hp > hp ? m.hp - hp : hp - m.hp; };
    for (const auto& m : monsters_) {
        if (m.model == model && m.name == name && (best == nullptr || off(m) < off(*best))) best = &m;
    }
    return best;
}

const ActRule* CombatTables::FindAct(uint16_t act) const noexcept {
    const auto it = acts_.find(act);
    return it == acts_.end() ? nullptr : &it->second;
}

const GearStats* CombatTables::FindItem(uint16_t item) const noexcept {
    const auto it = items_.find(item);
    return it == items_.end() ? nullptr : &it->second;
}

uint64_t CombatTables::NextExp(uint16_t level) const noexcept { return level < levels_.size() ? levels_[level] : 0; }

int32_t CombatTables::SkillGain(uint8_t skill, int level) const noexcept {
    return skill < 8 && level >= 0 && static_cast<size_t>(level) < skills_.size() ? skills_[static_cast<size_t>(level)].gain[skill] : 0;
}

int32_t CombatTables::SkillProb(uint8_t skill, int level) const noexcept {
    return skill < 8 && level >= 0 && static_cast<size_t>(level) < skills_.size() ? skills_[static_cast<size_t>(level)].prob[skill] : 0;
}

bool CombatTables::RollDrop(uint16_t group, Rng& rng, Drop& out) const {
    const auto it = drops_.find(group);
    if (it == drops_.end()) return false;
    const uint32_t r = std::uniform_int_distribution<uint32_t>(0, 9'999'999)(rng);
    uint64_t sum = 0;
    for (const DropRow& d : it->second) {
        sum += d.prob;
        if (r >= sum) continue;
        out = {d.item, 0};
        if (d.item == kMoneyItem) out.money = std::uniform_int_distribution<uint32_t>(std::min(d.min_money, d.max_money), std::max(d.min_money, d.max_money))(rng);
        return d.item != 0 && (d.item != kMoneyItem || out.money != 0);
    }
    return false;
}

GearStats SumGear(const PlayerInventory& inv, const CombatTables& t, uint8_t job) {
    GearStats sum{};
    for (size_t slot = 0; slot < inv.equipment.size(); ++slot) {
        uint16_t id = 0;
        std::memcpy(&id, inv.equipment[slot].data(), 2);
        const GearStats* g = id == 0 ? nullptr : t.FindItem(id);
        if (g == nullptr) continue;
        const bool second_hand = slot == 3; // counts for three tenths
        sum.attack += second_hand ? static_cast<int>(g->attack * 0.3) : g->attack;
        sum.ap += second_hand ? static_cast<int>(g->ap * 0.3) : g->ap;
        sum.defence += job == kSkillPrana ? static_cast<int>(g->defence * 0.8) : g->defence;
        sum.str += g->str;
        sum.dex += g->dex;
        sum.intel += g->intel;
        sum.esp += g->esp;
        sum.spt += g->spt;
        sum.hp += g->hp;
        sum.sp += g->sp;
        sum.stm += g->stm;
        sum.dp += g->dp;
        for (size_t i = 0; i < sum.skill.size(); ++i) sum.skill[i] += g->skill[i];
        sum.hit_pct += g->hit_pct;
        sum.def_pct += g->def_pct;
        sum.ap_pct += g->ap_pct;
        if (slot == kLegacyWeaponSlot) sum.weapon_ratio = g->weapon_ratio;
    }
    return sum;
}

int Fighter::SkillLevel(uint8_t skill) const noexcept {
    if (skill >= p.skill_exp.size()) return 0;
    const int bonus = skill <= kSkillTactic ? gear.skill[skill] : 0; // the original adds gear to these four only
    return std::clamp(p.skill_exp[skill] / kSkillLevelExp + bonus, 0, 100);
}

int Fighter::MaxHp() const noexcept {
    double v = 0;
    if (p.job == kSkillChakra) v = Spt() * (p.hero ? 2.5 : 1.5);
    else if (p.job == kSkillPrana) v = Spt() * (p.hero ? 2.5 : 2.0);
    else if (p.hero) v = Str() * (p.job == kSkillBrandish ? 3.5 : 4.5);
    else v = std::max(Int(), Str()) * 3;
    return std::max(1, static_cast<int>(v) + gear.hp);
}

int Fighter::MaxSp() const noexcept {
    double v = 0;
    if (p.job == kSkillChakra) v = Spt() * 4;
    else if (p.job == kSkillPrana) v = Spt() * 2;
    else v = Dex() * (p.hero ? 2.5 : 2.0);
    return std::max(0, static_cast<int>(v) + gear.sp + Buffed(19));
}

int Fighter::MaxStm() const noexcept {
    const double v = Mind() ? Spt() * 1.5 : p.level * 7 + std::max(Int(), Dex()) * 2;
    return std::max(0, static_cast<int>(v) + gear.stm + Buffed(17));
}

int Fighter::BaseAp() const noexcept {
    if (Mind()) return Esp() / 10 + SkillLevel(p.job) / 10 + SkillLevel(kSkillTactic) / 10 + 5 + (p.hero ? 30 : 0) + Buffed(1);
    return Str() / 5 + SkillLevel(kSkillTactic) / 20 + SkillLevel(kSkillMartial) / 20 + 3 + Buffed(1);
}

int Fighter::Defence() const noexcept {
    int v = gear.defence + gear.dp + Buffed(3);
    if (p.job == kSkillChakra) v += Spt() / 10 + SkillLevel(kSkillChakra) / 10 + 3;
    else if (p.job == kSkillPrana) v += Spt() / 10 + SkillLevel(kSkillPrana) / 10 + 5;
    else v += Dex() / 10 + 7 + (p.hero ? 30 : 0);
    if (p.job == kSkillMartial) v += SkillLevel(kSkillMartial) / 10 + 3;
    return v;
}

std::pair<int, int> Fighter::ApRange(const ActRule& act) const noexcept {
    int total = BaseAp() + act.add_ap;
    if (gear.weapon_ratio > 0) total = total * gear.weapon_ratio / 10 + p.level;
    total += gear.attack + gear.ap;
    if (act.skill == kSkillBrandish) total += 5;
    total = std::max(1, total + total * gear.ap_pct / 100);
    return {total * act.min_ap / 100, total};
}

int HitChance(const Fighter& f, const ActRule& act, const MonsterStats& m, const BuffSums& target) noexcept {
    const double own = f.SkillLevel(act.skill);
    double chance = act.skill == kSkillMartial ? (own + 100) / (m.dodge * 2 + 150) * 100 : (own + 20) / (m.dodge * 2 + 50) * 100;
    chance = static_cast<int>(chance) + f.SkillLevel(kSkillLuck) / 10 + (act.skill == kSkillPrana ? 25 : 0) + f.gear.hit_pct +
             f.Buffed(23) - static_cast<int>(target[11] - target[12]);
    return static_cast<int>(chance + static_cast<int>(chance * LevelPenalty(f.p.job, static_cast<int>(f.p.level) - m.level)));
}

int MonsterHitChance(const MonsterStats& m, const Fighter& f, const BuffSums& own, bool special) noexcept {
    constexpr int kSpecialDice = 200; // of every special a monster has
    return (special ? kSpecialDice : static_cast<int>((m.martial + 100.0) / (f.SkillLevel(kSkillDodge) * 2 + 150) * 100)) + static_cast<int>(own[23] - own[24]) -
           f.Buffed(11);
}

int MonsterDefence(const MonsterStats& m, const BuffSums& own) noexcept { return std::max(0, m.dp + static_cast<int>(own[3] - own[4])); }

Damage RollDamage(int highest, const ActRule& act, int defence, Rng& rng) {
    const int lo = highest * act.min_ap / 100;
    int v = lo + Roll(rng, highest - lo + 1);
    const bool critical = Roll(rng, 100) < act.crit_chance;
    if (critical) v += v * act.crit_bonus / 100;
    return {static_cast<uint32_t>(std::max(1, v - defence)), critical};
}

Damage RollDamage(const Fighter& f, const ActRule& act, const MonsterStats& m, Rng& rng) {
    return RollDamage(f.ApRange(act).second, act, m.dp, rng);
}

uint32_t RollMonsterDamage(const MonsterStats& m, const Fighter& f, Rng& rng, const BuffSums& own, const MonsterSkill* skill) {
    int ap = m.ap + static_cast<int>(own[1] - own[2]);
    if (skill == nullptr) ap += Roll(rng, m.max_addap);
    else if (skill->ap_max > skill->ap_min) // equal ones add nothing, as in the original
        ap += static_cast<int>(static_cast<int64_t>(ap) * (skill->ap_min + Roll(rng, skill->ap_max - skill->ap_min)) / 100);
    return static_cast<uint32_t>(std::max(1, ap - f.Defence()));
}

uint64_t KillExp(const MonsterStats& m, uint32_t max_hp, uint32_t dealt, uint16_t level) noexcept {
    const int diff = static_cast<int>(level) - m.level;
    const double factor = diff > 7 ? 0.0 : diff == 7 ? 0.05 : diff == 6 ? 0.1 : diff == 5 ? 0.3 : diff == 4 ? 0.7 : 1.0;
    const double share = static_cast<double>(std::min(dealt, max_hp)) / std::max<uint32_t>(max_hp, 1);
    return std::max<uint64_t>(1, static_cast<uint64_t>(static_cast<double>(m.exp) * share * factor + 0.5));
}

uint64_t LastHitBonus(const MonsterStats& m, uint16_t level) noexcept {
    const int diff = static_cast<int>(m.level) - (level + 4);
    return diff > 0 ? static_cast<uint64_t>(static_cast<double>(m.exp) * diff * 0.05) : 0;
}

SkillChanges GainOnHit(Progress& p, const Fighter& f, const CombatTables& t, uint8_t skill, int target_dodge, Rng& rng) {
    SkillChanges out;
    const int level = f.SkillLevel(skill), tactic = f.SkillLevel(kSkillTactic);
    const double factor = SkillFactor(level - target_dodge);
    const int sides = t.SkillProb(skill, level) + std::max(0, f.Dex() - 50) / 5 + t.SkillProb(kSkillTactic, tactic);
    const bool learns = level < 100 && Roll(rng, sides) >= 10;
    GainTactic(p, f, t, factor, rng, out);
    if (learns) AddSkill(p, skill, static_cast<int64_t>(t.SkillGain(skill, level) * factor), out);
    return out;
}

SkillChanges GainOnDodge(Progress& p, const Fighter& f, const CombatTables& t, const MonsterStats& m, Rng& rng) {
    SkillChanges out;
    if (static_cast<int>(p.level) - m.level > 10) return out;
    const int level = f.SkillLevel(kSkillDodge);
    const double factor = SkillFactor(level - m.martial);
    GainTactic(p, f, t, factor, rng, out);
    if (level < 100) AddSkill(p, kSkillDodge, static_cast<int64_t>(t.SkillGain(kSkillDodge, level) * factor), out);
    return out;
}

SkillChanges GainOnKill(Progress& p, const CombatTables& t) {
    SkillChanges out;
    AddSkill(p, kSkillLuck, t.SkillGain(kSkillLuck, std::min(p.skill_exp[kSkillLuck] / kSkillLevelExp, 100)), out);
    return out;
}

SkillChanges LoseOnDeath(Progress& p, const CombatTables& t, Rng& rng) {
    SkillChanges out;
    if (p.level > 3) p.exp += static_cast<uint64_t>(static_cast<double>(t.NextExp(p.level)) * 0.02);
    AddSkill(p, kSkillLuck, -static_cast<int64_t>(p.level) * 3 * (6 - (Roll(rng, 6) + 1)), out);
    return out;
}

bool GainExp(Progress& p, const CombatTables& t, uint64_t gain) {
    if (gain < p.exp) {
        p.exp -= gain;
        return false;
    }
    const uint64_t next = t.NextExp(static_cast<uint16_t>(p.level + 1));
    if (p.level >= kMaxLevel || next == 0) return false; // experience stays where it is, as in the original
    ++p.level;
    p.exp = next;
    p.lv_points = static_cast<uint16_t>(std::min(p.lv_points + 3, 65535));
    return true;
}

} // namespace nage64
