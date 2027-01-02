#include "nage64/gm_commands.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>

#include "nage64/chat_rules.hpp"
#include "nage64/tsv.hpp"

namespace nage64 {
namespace {

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

std::vector<std::string_view> SplitWords(std::string_view s) {
    std::vector<std::string_view> out;
    while (!s.empty()) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        if (s.empty()) break;
        const size_t sp = s.find_first_of(" \t");
        out.push_back(s.substr(0, sp));
        s.remove_prefix(sp == std::string_view::npos ? s.size() : sp);
    }
    return out;
}

bool ParseU32(std::string_view s, uint32_t& out) noexcept {
    uint64_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || v > 0x7FFFFFFFu) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool ParseFloat(std::string_view s, float& out) noexcept {
    double v = 0.0;
    if (!TsvReal(s, 10000.0, v)) return false;
    out = static_cast<float>(v);
    return true;
}

} // namespace

bool IsGmSlashChat(std::span<const uint8_t> packet) noexcept {
    const auto text = ExtractSlashText(packet);
    return !text.empty() && text.front() == '/';
}

std::string_view ExtractSlashText(std::span<const uint8_t> packet) noexcept {
    if (packet.size() < 4u) return {};
    const uint16_t op = static_cast<uint16_t>(packet[0] | (static_cast<uint16_t>(packet[1]) << 8u));
    if (op != kOpLocalChat) return {};
    const uint8_t len = packet[2];
    if (len == 0 || 3u + len > packet.size()) return {};
    return {reinterpret_cast<const char*>(packet.data() + 3), len};
}

GmCommand ParseGmCommand(std::string_view line) {
    GmCommand cmd{};
    if (line.empty() || line.front() != '/') return cmd;
    line.remove_prefix(1);
    const auto w = SplitWords(line);
    if (w.empty()) {
        cmd.kind = GmCommandKind::Unknown;
        return cmd;
    }
    const std::string verb = Lower(w[0]);
    if (verb == "help") {
        cmd.kind = GmCommandKind::Help;
    } else if (verb == "who") {
        cmd.kind = GmCommandKind::Who;
    } else if (verb == "heal") {
        cmd.kind = GmCommandKind::Heal;
    } else if (verb == "reload") {
        cmd.kind = GmCommandKind::Reload;
    } else if (verb == "money" && w.size() >= 2 && ParseU32(w[1], cmd.arg1)) {
        cmd.kind = GmCommandKind::Money;
    } else if (verb == "lv" && w.size() >= 2 && ParseU32(w[1], cmd.arg1)) {
        cmd.kind = GmCommandKind::Level;
        cmd.arg1 = std::clamp<uint32_t>(cmd.arg1, 1u, 300u);
    } else if (verb == "item" && w.size() >= 2 && ParseU32(w[1], cmd.arg1)) {
        cmd.kind = GmCommandKind::Item;
        cmd.arg2 = 1u;
        if (w.size() >= 3) (void)ParseU32(w[2], cmd.arg2);
        cmd.arg2 = std::clamp<uint32_t>(cmd.arg2, 1u, 255u);
    } else if (verb == "warp" && w.size() >= 2 && ParseU32(w[1], cmd.arg1)) {
        cmd.kind = GmCommandKind::Warp;
        cmd.arg1 = std::clamp<uint32_t>(cmd.arg1, 1u, 31u);
        if (w.size() >= 4 && ParseFloat(w[2], cmd.fx) && ParseFloat(w[3], cmd.fz)) {
            cmd.has_coords = true;
        }
    } else if (verb == "notice" && w.size() >= 2) {
        cmd.kind = GmCommandKind::Notice;
        const size_t pos = line.find(w[1]);
        cmd.text = std::string(pos == std::string_view::npos ? w[1] : line.substr(pos));
        if (cmd.text.size() > 160u) cmd.text.resize(160u);
    } else {
        cmd.kind = GmCommandKind::Unknown;
        cmd.text = std::string(w[0]);
    }
    return cmd;
}

void GmAllowList::Add(std::string_view name) {
    while (!name.empty() && (name.back() == ' ' || name.back() == '\r' || name.back() == '\n')) name.remove_suffix(1);
    if (!name.empty()) names_.insert(Lower(name));
}

bool GmAllowList::ParseTsv(std::string_view tsv, std::string& error) {
    names_.clear();
    return ReadTsv(tsv, "char_name", 1, error, [&](const std::vector<std::string_view>& c) -> const char* {
        if (c[0].empty()) return "empty name";
        Add(c[0]);
        return nullptr;
    });
}

bool GmAllowList::IsGm(std::string_view name) const noexcept {
    while (!name.empty() && (name.back() == ' ' || name.back() == '\0')) name.remove_suffix(1);
    return !name.empty() && names_.find(Lower(name)) != names_.end();
}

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
) {
    dirty = false;
    switch (cmd.kind) {
    case GmCommandKind::Help:
        return "GM: /warp /item /money /lv /heal /notice /who /reload";
    case GmCommandKind::Heal:
        p.hp = max_hp;
        p.sp = max_sp;
        p.stm = max_stm;
        dirty = true;
        return "GM: healed";
    case GmCommandKind::Money:
        inv.money = std::min<uint32_t>(cmd.arg1, 0x7FFFFFFFu);
        dirty = true;
        return "GM: money=" + std::to_string(inv.money);
    case GmCommandKind::Level:
        p.level = static_cast<uint16_t>(std::clamp<uint32_t>(cmd.arg1, 1u, 300u));
        p.exp = 0;
        p.hp = max_hp;
        p.sp = max_sp;
        p.stm = max_stm;
        dirty = true;
        return "GM: lv=" + std::to_string(p.level);
    case GmCommandKind::Item: {
        if (cmd.arg1 == 0 || cmd.arg1 > 65535u) return "GM: bad item id";
        const auto* info = shops.FindItem(static_cast<uint16_t>(cmd.arg1));
        const uint8_t max_stack = info ? std::max<uint8_t>(1u, info->stack) : uint8_t{1u};
        const uint8_t cnt = static_cast<uint8_t>(std::min<uint32_t>(cmd.arg2, max_stack));
        for (auto& s : inv.bag) {
            if ((s[0] | s[1]) == 0) {
                s.fill(0);
                s[0] = static_cast<uint8_t>(cmd.arg1 & 0xFFu);
                s[1] = static_cast<uint8_t>((cmd.arg1 >> 8u) & 0xFFu);
                const uint32_t ser = next_serial++;
                std::memcpy(s.data() + 2, &ser, 4);
                s[6] = cnt;
                if (info && info->durability > 0) {
                    std::memcpy(s.data() + 8, &info->durability, 2);
                    std::memcpy(s.data() + 58, &info->durability, 2);
                }
                dirty = true;
                return "GM: gave " + std::to_string(cmd.arg1) + " x" + std::to_string(cnt);
            }
        }
        return "GM: bag full";
    }
    default:
        return "GM: unknown cmd";
    }
}

} // namespace nage64
