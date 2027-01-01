#include "nage64/boss_rules.hpp"

#include <algorithm>

#include "nage64/tsv.hpp"

namespace nage64 {
namespace {

// What the client shows each text as.
constexpr std::array<uint8_t, 5> kNoticeKind = {0, 3, 2, 3, 4};

void Say(const BossQuest& q, BossText which, int64_t left_ms, std::string_view killer, std::vector<Announcement>& out) {
    const BossNotice& n = q.notices[which];
    if (n.text.empty()) return;
    std::string text = ToClientText(n.text); // the marks are plain ASCII
    const auto fill = [&](std::string_view mark, std::string_view with) {
        if (const size_t at = text.find(mark); at != std::string::npos) text.replace(at, mark.size(), with);
    };
    fill("<T>", std::to_string((left_ms + 59'999) / 60'000));
    fill("<UN>", killer);
    out.push_back({n.all_maps, q.map_id, EncodeAnnounce(kNoticeKind[which], text)});
}

} // namespace

bool ParseBossQuests(std::string_view text, std::vector<BossQuest>& out, std::string& error) {
    std::vector<BossQuest> rows;
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        BossQuest q{};
        q.name = std::string(f[0]);
        if (!TsvNumber(f[1], 0, 255, q.model) || !TsvNumber(f[2], 1, 2'000'000'000, q.hp) || !TsvNumber(f[3], 1, 31, q.map_id) ||
            !TsvNumber(f[4], 0, 604'800, q.restart_s) || !TsvNumber(f[5], 0, 86'400, q.soon_s) || !TsvNumber(f[6], 0, 86'400, q.last_call_s)) return "bad boss";
        for (size_t i = 0; i < q.notices.size(); ++i) {
            auto& n = q.notices[i];
            int all = 0;
            if (!TsvNumber(f[7 + 3 * i], 0, 1, all) || !TsvNumber(f[8 + 3 * i], 0, 65535, n.repeat_s)) return "bad notice";
            n.all_maps = all != 0;
            n.text = std::string(f[9 + 3 * i]);
        }
        rows.push_back(std::move(q));
        return nullptr;
    };
    if (!ReadTsv(text, "name\tmodel\thp\tmap\trestart_s\tsoon_s\tlast_call_s\tnear_all\tnear_repeat\tnear\tsoon_all\tsoon_repeat\tsoon\t"
                       "last_all\tlast_repeat\tlast\there_all\there_repeat\there\tfallen_all\tfallen_repeat\tfallen", 22, error, row)) return false;
    out = std::move(rows);
    return true;
}

bool BossDrops::Parse(std::string_view text, std::string& error) {
    std::unordered_map<uint8_t, std::vector<Row>> groups;
    const auto row = [&](const std::vector<std::string_view>& f) -> const char* {
        uint8_t group = 0;
        Row r{};
        if (!TsvNumber(f[0], 1, 255, group) || !TsvNumber(f[1], 1, 65535, r.rule.item) || !TsvNumber(f[2], 1, 255, r.rule.term) ||
            !TsvNumber(f[3], 0, 2'000'000'000, r.rule.min_money) || !TsvNumber(f[4], 0, 2'000'000'000, r.rule.max_money)) return "bad boss drop";
        r.falls_at = r.rule.term; // not drawn yet
        groups[group].push_back(r);
        return nullptr;
    };
    if (!ReadTsv(text, "group\titem\tterm\tmin\tmax", 5, error, row)) return false;
    groups_ = std::move(groups);
    return true;
}

std::vector<Drop> BossDrops::Roll(uint8_t group, Rng& rng) {
    std::vector<Drop> out;
    const auto it = groups_.find(group);
    if (it == groups_.end()) return out;
    for (Row& r : it->second) {
        const uint32_t term = r.rule.term;
        if (r.falls_at >= term) r.falls_at = rng() % term;
        r.kills = (r.kills + 1) % term;
        if (r.kills != r.falls_at) continue;
        if (r.kills == 0) r.falls_at = rng() % term;
        Drop d{r.rule.item, 0};
        if (d.item == kMoneyItem) {
            const auto [lo, hi] = std::minmax(r.rule.min_money, r.rule.max_money);
            d.money = std::uniform_int_distribution<uint32_t>(lo, hi)(rng);
            if (d.money == 0) continue;
        }
        out.push_back(d);
    }
    return out;
}

std::vector<uint8_t> EncodeAnnounce(uint8_t kind, std::string_view text) {
    text = text.substr(0, kMaxAnnounce);
    std::vector<uint8_t> b{static_cast<uint8_t>(kOpAnnounce & 0xFFu), static_cast<uint8_t>(kOpAnnounce >> 8u), kind,
                           static_cast<uint8_t>(text.size() & 0xFFu), static_cast<uint8_t>(text.size() >> 8u)};
    b.insert(b.end(), text.begin(), text.end());
    return b;
}

void BossSchedule::Reset(std::vector<BossQuest> quests, int64_t now_ms) {
    bosses_.clear();
    for (auto& q : quests) {
        Boss b{};
        b.until_ms = now_ms + int64_t{q.restart_s} * 1000;
        b.quest = std::move(q);
        bosses_.push_back(std::move(b));
    }
}

void BossSchedule::Attach(SpawnWorld& world) const {
    for (const Boss& b : bosses_) world.Schedule(b.quest.name, b.quest.model, b.quest.hp, b.quest.map_id, b.phase == Phase::Here);
}

void BossSchedule::Tick(SpawnWorld& world, int64_t now_ms, std::vector<Announcement>& out) {
    for (Boss& b : bosses_) {
        const BossQuest& q = b.quest;
        // A phase starts with its text and repeats it.
        const auto enter = [&](Phase next, int64_t length_ms, BossText text) {
            b.phase = next;
            b.until_ms = now_ms + length_ms;
            b.notice_ms = now_ms + int64_t{q.notices[text].repeat_s} * 1000;
            Say(q, text, next == Phase::Soon ? length_ms + int64_t{q.last_call_s} * 1000 : length_ms, {}, out);
        };
        if (b.phase == Phase::Waiting && now_ms >= b.until_ms) {
            Say(q, kBossNear, 0, {}, out);
            b.near_ms = now_ms + int64_t{q.notices[kBossNear].repeat_s} * 1000;
            enter(Phase::Soon, int64_t{q.soon_s} * 1000, kBossSoon);
        } else if (b.phase == Phase::Soon && now_ms >= b.until_ms) {
            enter(Phase::LastCall, int64_t{q.last_call_s} * 1000, kBossLastCall);
        } else if (b.phase == Phase::LastCall && now_ms >= b.until_ms) {
            b.phase = Phase::Here;
            world.Call(q.name, q.model, q.hp, q.map_id, now_ms);
            Say(q, kBossHere, 0, {}, out);
        } else if ((b.phase == Phase::Soon || b.phase == Phase::LastCall) && now_ms >= b.notice_ms) {
            const BossText text = b.phase == Phase::Soon ? kBossSoon : kBossLastCall;
            if (q.notices[text].repeat_s == 0) b.notice_ms = b.until_ms;
            else {
                b.notice_ms = now_ms + int64_t{q.notices[text].repeat_s} * 1000;
                Say(q, text, b.until_ms - now_ms + (b.phase == Phase::Soon ? int64_t{q.last_call_s} * 1000 : 0), {}, out);
            }
        }
        if (b.phase != Phase::Waiting && q.notices[kBossNear].repeat_s != 0 && now_ms >= b.near_ms) {
            b.near_ms = now_ms + int64_t{q.notices[kBossNear].repeat_s} * 1000;
            Say(q, kBossNear, 0, {}, out);
        }
    }
}

bool BossSchedule::Killed(const WorldEntity& e, std::string_view killer, int64_t now_ms, std::vector<Announcement>& out) {
    if (!e.scheduled) return false;
    for (Boss& b : bosses_) {
        if (b.phase != Phase::Here || b.quest.map_id != e.map_id || b.quest.name != e.stats.name || b.quest.hp != e.max_hp) continue;
        b.phase = Phase::Waiting;
        b.until_ms = now_ms + int64_t{b.quest.restart_s} * 1000;
        Say(b.quest, kBossFallen, 0, killer, out);
        return true;
    }
    return false;
}

} // namespace nage64
