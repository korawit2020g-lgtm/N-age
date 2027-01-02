#include "nage64/game_store.hpp"

#include <windows.h>
#include <sql.h>
#include <sqlext.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <cstring>
#include <mutex>
#include <type_traits>
#include <utility>
#include <variant>

namespace nage64 {
namespace {

using Bytes = std::vector<uint8_t>;
using Value = std::variant<int64_t, Bytes>; // binary parameters go in as raw bytes, never converted

struct LoginPos { uint16_t x, z; };
constexpr LoginPos kLoginPos[] = { // mapinfo.txt, maps 1..31
    {278, 500}, {91, 454}, {465, 412}, {432, 475}, {112, 847}, {474, 860}, {100, 100}, {414, 452},
    {403, 365}, {255, 247}, {42, 222}, {80, 32}, {195, 62}, {172, 47}, {295, 153}, {75, 55},
    {54, 276}, {159, 150}, {84, 33}, {102, 159}, {187, 162}, {187, 162}, {187, 162}, {290, 149},
    {290, 149}, {290, 149}, {290, 149}, {290, 149}, {252, 148}, {270, 284}, {63, 256}};

int16_t ToDbCoord(float v) noexcept {
    return static_cast<int16_t>(std::clamp(std::lround(v * 20.0f), 0L, 32767L));
}

Bytes NameBytes(const std::string& name) { // char(16), padded the way SQL Server stores it
    Bytes b(16, static_cast<uint8_t>(' '));
    std::memcpy(b.data(), name.data(), std::min<size_t>(name.size(), 16));
    return b;
}

std::string TrimName(const Bytes& b) {
    std::string s(b.begin(), b.end());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
    return s;
}

template <class A>
Bytes Raw(const A& a) {
    Bytes b(sizeof(a));
    std::memcpy(b.data(), &a, sizeof(a));
    return b;
}

class Connection {
public:
    ~Connection() { Close(); }

    bool Open(const std::string& conn_str, std::string& error) {
        if (dbc_ != SQL_NULL_HDBC) return true;
        if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env_))) {
            error = "cannot start ODBC";
            return false;
        }
        ::SQLSetEnvAttr(env_, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
        SQLHDBC dbc = SQL_NULL_HDBC;
        ::SQLAllocHandle(SQL_HANDLE_DBC, env_, &dbc);
        ::SQLSetConnectAttrA(dbc, SQL_ATTR_LOGIN_TIMEOUT, reinterpret_cast<SQLPOINTER>(static_cast<uintptr_t>(5)), 0);
        SQLSMALLINT len = 0;
        const SQLRETURN rc = ::SQLDriverConnectA(dbc, nullptr, reinterpret_cast<SQLCHAR*>(const_cast<char*>(conn_str.c_str())),
                                                 SQL_NTS, nullptr, 0, &len, SQL_DRIVER_NOPROMPT);
        if (!SQL_SUCCEEDED(rc)) {
            error = Diag(SQL_HANDLE_DBC, dbc);
            ::SQLFreeHandle(SQL_HANDLE_DBC, dbc);
            Close();
            return false;
        }
        dbc_ = dbc;
        std::vector<std::vector<Value>> rows;
        if (!Run("SELECT CASE WHEN DB_NAME() = 'NAGE_TEST' THEN 1 ELSE 0 END", {}, "i", &rows, nullptr, error) ||
            rows.empty() || std::get<int64_t>(rows[0][0]) != 1) {
            if (error.empty()) error = "connected to a database other than NAGE_TEST";
            Close();
            return false;
        }
        return true;
    }

    void Close() {
        if (dbc_ != SQL_NULL_HDBC) {
            ::SQLDisconnect(dbc_);
            ::SQLFreeHandle(SQL_HANDLE_DBC, dbc_);
        }
        if (env_ != SQL_NULL_HENV) ::SQLFreeHandle(SQL_HANDLE_ENV, env_);
        dbc_ = SQL_NULL_HDBC;
        env_ = SQL_NULL_HENV;
    }

    // types: one letter per result column, 'i' number or 'b' bytes.
    bool Run(const std::string& sql, const std::vector<Value>& params, std::string_view types,
             std::vector<std::vector<Value>>* rows, int64_t* changed, std::string& error) {
        SQLHSTMT st = SQL_NULL_HSTMT;
        if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, dbc_, &st))) {
            error = Diag(SQL_HANDLE_DBC, dbc_);
            return false;
        }
        ::SQLSetStmtAttr(st, SQL_ATTR_QUERY_TIMEOUT, reinterpret_cast<SQLPOINTER>(static_cast<uintptr_t>(5)), 0);
        std::vector<SQLLEN> ind(params.size());
        bool ok = true;
        for (size_t i = 0; i < params.size() && ok; ++i) {
            const auto n = static_cast<SQLUSMALLINT>(i + 1);
            if (const auto* v = std::get_if<int64_t>(&params[i])) {
                ok = SQL_SUCCEEDED(::SQLBindParameter(st, n, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0,
                                                      const_cast<int64_t*>(v), 0, &ind[i]));
            } else {
                const auto& b = std::get<Bytes>(params[i]);
                ind[i] = static_cast<SQLLEN>(b.size());
                ok = SQL_SUCCEEDED(::SQLBindParameter(st, n, SQL_PARAM_INPUT, SQL_C_BINARY, SQL_VARBINARY, b.size(), 0,
                                                      const_cast<uint8_t*>(b.data()), ind[i], &ind[i]));
            }
        }
        if (ok) {
            const SQLRETURN rc = ::SQLExecDirectA(st, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql.c_str())), SQL_NTS);
            ok = SQL_SUCCEEDED(rc) || rc == SQL_NO_DATA; // an UPDATE that matched nothing
        }
        if (ok && changed != nullptr) {
            SQLLEN n = 0;
            ::SQLRowCount(st, &n);
            *changed = n;
        }
        while (ok && rows != nullptr) {
            const SQLRETURN rc = ::SQLFetch(st);
            if (rc == SQL_NO_DATA) break;
            ok = SQL_SUCCEEDED(rc);
            std::vector<Value> row;
            for (size_t c = 0; c < types.size() && ok; ++c) {
                const auto n = static_cast<SQLUSMALLINT>(c + 1);
                SQLLEN len = 0;
                if (types[c] == 'i') {
                    int64_t v = 0;
                    ok = SQL_SUCCEEDED(::SQLGetData(st, n, SQL_C_SBIGINT, &v, 0, &len));
                    row.emplace_back(len == SQL_NULL_DATA ? int64_t{0} : v);
                } else {
                    Bytes b(2048);
                    ok = SQL_SUCCEEDED(::SQLGetData(st, n, SQL_C_BINARY, b.data(), static_cast<SQLLEN>(b.size()), &len));
                    b.resize(static_cast<size_t>(std::clamp<SQLLEN>(len, 0, 2048)));
                    row.emplace_back(std::move(b));
                }
            }
            if (ok) rows->push_back(std::move(row));
        }
        if (!ok) error = Diag(SQL_HANDLE_STMT, st);
        ::SQLFreeHandle(SQL_HANDLE_STMT, st);
        return ok;
    }

private:
    static std::string Diag(SQLSMALLINT type, SQLHANDLE h) {
        SQLCHAR state[6]{}, msg[512]{};
        SQLINTEGER native = 0;
        SQLSMALLINT len = 0;
        if (!SQL_SUCCEEDED(::SQLGetDiagRecA(type, h, 1, state, &native, msg, sizeof(msg), &len))) return "unknown ODBC error";
        return std::string(reinterpret_cast<char*>(state)) + ": " + reinterpret_cast<char*>(msg);
    }

    SQLHENV env_ = SQL_NULL_HENV;
    SQLHDBC dbc_ = SQL_NULL_HDBC;
};

// Reads result columns in order, clamped to the target type.
struct RowReader {
    const std::vector<Value>& row;
    size_t at = 0;
    template <class T>
    void operator()(T& out) {
        const auto& v = row.at(at++);
        if constexpr (std::is_integral_v<T>) {
            const int64_t n = std::get<int64_t>(v);
            if constexpr (sizeof(T) == 8) out = static_cast<T>(std::max<int64_t>(n, 0));
            else out = static_cast<T>(std::clamp<int64_t>(n, std::numeric_limits<T>::min(), std::numeric_limits<T>::max()));
        } else {
            const auto& b = std::get<Bytes>(v);
            std::memcpy(out.data(), b.data(), std::min(b.size(), sizeof(out)));
        }
    }
};

} // namespace

uint32_t CharIdFor(uint32_t account_id, uint8_t slot) noexcept {
    if (slot < 1 || slot > 4 || account_id == 0) return 0;
    if (account_id < 80'000u) return account_id * 5u + slot - 1u;
    if (account_id > 100'000u && account_id < 500'000'000u) return account_id * 4u + slot - 1u;
    return 0;
}

bool BaseLoginPos(uint8_t map_id, float& x, float& z) noexcept {
    if (map_id < 1 || map_id > std::size(kLoginPos)) return false;
    x = kLoginPos[map_id - 1u].x;
    z = kLoginPos[map_id - 1u].z;
    return true;
}

bool ParseNewChar(std::span<const uint8_t> p, NewCharRequest& r) noexcept {
    if (p.size() < 17) return false;
    const size_t n = p[15];
    if (n == 0 || n > 16 || p.size() < 16 + n) return false;
    r.slot = p[2];
    r.base_map = p[3];
    r.char_no = p[4];
    std::copy_n(p.begin() + 5, 4, r.appearance.begin());
    r.str = p[9];
    r.dex = p[10];
    r.intel = p[11];
    r.esp = p[12];
    r.spt = p[13];
    r.base_skill = p[14];
    r.name.assign(p.begin() + 16, p.begin() + 16 + static_cast<std::ptrdiff_t>(n));
    while (!r.name.empty() && r.name.back() == '\0') r.name.pop_back();
    return !r.name.empty();
}

uint16_t CheckNewChar(const NewCharRequest& r) noexcept {
    if (r.slot < 1 || r.slot > 4) return kCharBadSlot;
    const bool mind = r.base_skill == 6 || r.base_skill == 7;
    const unsigned a = mind ? r.intel : r.str, b = mind ? r.esp : r.dex, c = mind ? r.spt : r.intel;
    if (a < 10 || b < 10 || c < 10 || a + b + c > 55) return kCharBadStats;
    // Body models and maps come from the client, and a bad one would crash everyone who sees it.
    if (r.char_no > 4 || r.base_skill > 7 || r.base_map != kLegacyMapBorbon) return kCharBadRequest;
    for (const char ch : r.name) {
        const auto u = static_cast<uint8_t>(ch);
        const bool thai = (u >= 0xA1 && u <= 0xDA) || (u >= 0xDF && u <= 0xFB);
        if (!thai && (u <= 0x20 || u >= 0x7F || std::strchr("'\"%\\;,", u) != nullptr)) return kCharBadRequest;
    }
    return r.name.empty() ? kCharBadRequest : kCharOk;
}

EnterWorldSnapshot BuildNewCharacter(uint32_t char_id, const NewCharRequest& r, uint32_t weapon_serial) {
    EnterWorldSnapshot s{};
    s.char_id = char_id;
    s.char_name = r.name;
    s.char_no = r.char_no;
    s.appearance = r.appearance;
    s.base_map = s.map_id = r.base_map;
    BaseLoginPos(r.base_map, s.x, s.z);
    s.stat_str = r.str;
    s.stat_dex = r.dex;
    s.stat_int = r.intel;
    s.stat_esp = r.esp;
    s.stat_spt = r.spt;
    s.level = 1;
    s.ec_level = 1;
    s.ec_exp = 32;
    s.free_level = 9;
    s.base_skill = r.base_skill;
    s.sk_points = 1;
    s.hp = r.str * 2;
    s.sp = r.dex * 3 / 2;
    s.stm = 7 + r.dex * 2;
    s.skill_exp[r.base_skill] = 20'000'000;
    s.skill_exp[3] = 10'000'000;
    uint16_t weapon = 0, durability = 10000;
    switch (r.base_skill) {
    case 2: weapon = 21001; durability = 7770; break;
    case 0: weapon = 21502; durability = 9780; break;
    case 4:
        weapon = 21502;
        durability = 9780;
        s.sk_points = 0;
        s.base_skill = 0;
        break;
    case 6:
        weapon = 22001;
        s.hp = s.stm = r.spt * 3 / 2;
        s.sp = r.spt * 4;
        break;
    case 7:
        weapon = 22501;
        s.hp = s.sp = r.spt * 2;
        s.stm = r.spt * 3 / 2;
        break;
    default: break;
    }
    if (weapon != 0) {
        ItemInstance it{};
        it.item_id = weapon;
        it.serial = weapon_serial;
        it.count = 1;
        it.durability = it.max_durability = durability;
        EncodeLegacyItemSlot(it, std::span(s.bag).first(kLegacyItemSlotBytes));
        s.bag_count = 1;
    }
    return s;
}

struct GameStore::Impl {
    std::string conn_str;
    bool allowed = false;
    std::mutex mu;
    Connection db;

    // One retry on a fresh connection, for when SQL Server restarted under us.
    bool Run(const std::string& sql, const std::vector<Value>& params, std::string_view types,
             std::vector<std::vector<Value>>* rows, int64_t* changed, std::string& error) {
        if (!allowed) {
            error = "only the NAGE_TEST database may be used";
            return false;
        }
        for (int attempt = 0; attempt < 2; ++attempt) {
            error.clear();
            if (rows != nullptr) rows->clear();
            if (!db.Open(conn_str, error)) continue;
            if (db.Run(sql, params, types, rows, changed, error)) return true;
            if (error.starts_with("23")) return false; // a duplicate key stays one
            db.Close();
        }
        return false;
    }
};

GameStore::GameStore(std::string conn_str) : impl_(std::make_unique<Impl>()) {
    impl_->allowed = IsSafeNageTestConnStr(conn_str);
    impl_->conn_str = std::move(conn_str);
}
GameStore::~GameStore() = default;

bool GameStore::Prepare(std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    // The original hands out serials up to 65535 * 30000, so the upper half is free.
    return impl_->Run("IF OBJECT_ID('dbo.Nage64Serial') IS NULL "
                      "CREATE TABLE dbo.Nage64Serial (id tinyint NOT NULL PRIMARY KEY CHECK (id = 1), next_serial bigint NOT NULL)",
                      {}, "", nullptr, nullptr, error) &&
           impl_->Run("INSERT INTO dbo.Nage64Serial (id, next_serial) SELECT 1, 2147483648 "
                      "WHERE NOT EXISTS (SELECT 1 FROM dbo.Nage64Serial WITH (UPDLOCK, HOLDLOCK))",
                      {}, "", nullptr, nullptr, error);
}

uint32_t GameStore::ReserveSerials(uint32_t count, std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<std::vector<Value>> rows;
    if (!impl_->Run("UPDATE dbo.Nage64Serial SET next_serial = next_serial + ? OUTPUT CAST(deleted.next_serial AS bigint) WHERE id = 1",
                    {static_cast<int64_t>(count)}, "i", &rows, nullptr, error)) return 0;
    const int64_t first = rows.empty() ? 0 : std::get<int64_t>(rows[0][0]);
    if (first < 0x80000000LL || first + count > 0xFFFFFFFFLL) {
        error = "item serials ran out";
        return 0;
    }
    return static_cast<uint32_t>(first);
}

StoreResult GameStore::Load(uint32_t char_id, EnterWorldSnapshot& out, std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<std::vector<Value>> rows;
    const std::string sql =
        "SELECT CAST(charName AS varbinary(16)), charNo, head, chest, leg, foot, basemap, baseskill, hero, Lv, Exp, ecLv, ecExp, "
        "HP, SP, STM, Str, Dex, Esp, Spt, [Int], flv, lic, lvpoint, skpoint, money, bankmoney, tradestr, omap, otype, pk, "
        "cmap, x, z, struct, layer, mission_gage, chat_flag, exch_flag, hide_flag, bPrivate, bFriend, "
        "skey, cskill, pskill, rstrAbil, qitem, item_effect, hitem_, eitem_, iitem_, titem_, b_skill, b_att, b_effect, b_value, b_spd, natt "
        "FROM dbo.CharInfo WHERE charPropID = ? AND used = 1";
    const std::string types = "b" + std::string(41, 'i') + std::string(15, 'b') + "i";
    if (!impl_->Run(sql, {static_cast<int64_t>(char_id)}, types, &rows, nullptr, error)) return StoreResult::Error;
    if (rows.empty()) return StoreResult::NotFound;

    EnterWorldSnapshot s{};
    s.from_database = true;
    s.char_id = char_id;
    s.char_name = TrimName(std::get<Bytes>(rows[0][0]));
    RowReader r{rows[0], 1};
    r(s.char_no);
    for (auto& a : s.appearance) r(a);
    r(s.base_map); r(s.base_skill); r(s.hero); r(s.level); r(s.exp); r(s.ec_level); r(s.ec_exp);
    r(s.hp); r(s.sp); r(s.stm); r(s.stat_str); r(s.stat_dex); r(s.stat_esp); r(s.stat_spt); r(s.stat_int);
    r(s.free_level); r(s.license); r(s.lv_points); r(s.sk_points); r(s.money); r(s.bank_money); r(s.trade_str);
    r(s.omap); r(s.otype); r(s.pk); r(s.map_id);
    int16_t x = 0, z = 0;
    r(x); r(z); r(s.struct_id); r(s.layer); r(s.mission_gage);
    s.x = static_cast<float>(x) / 20.0f;
    s.z = static_cast<float>(z) / 20.0f;
    for (auto& f : s.flags) r(f);
    std::array<int32_t, 9> restricted{};
    r(s.skill_keys); r(s.skill_exp); r(s.passive_skills); r(restricted); r(s.quick_items); r(s.item_effect);
    for (size_t i = 0; i < restricted.size(); ++i) s.restricted[i] = restricted[i] != 0 ? 1 : 0;
    r(s.hand); r(s.equipment); r(s.bag); r(s.storage);
    LegacyCharBlobs blobs{};
    r(blobs.b_skill); r(blobs.b_att); r(blobs.b_effect); r(blobs.b_value); r(blobs.b_spd);
    size_t timed = 0;
    r(timed);
    std::array<ActiveBuff, kMaxBuffSlots> buffs{};
    DecodeLegacyBuffs(blobs, buffs);
    for (size_t i = 0; i < std::min<size_t>(timed, kMaxBuffSlots); ++i) { // what follows natt is left over
        s.buffs[i] = {buffs[i].skill_no, buffs[i].skill_type, buffs[i].effect, buffs[i].value, buffs[i].remain_ms};
    }
    const auto count = [](std::span<const uint8_t> raw, size_t n) {
        return static_cast<uint8_t>(DecodeLegacyItemArray(raw, n).size());
    };
    s.hand_count = count(s.hand, kLegacyHandSlots);
    s.equip_count = count(s.equipment, kLegacyEquipSlots);
    s.bag_count = count(s.bag, kLegacyInventorySlots);
    s.warehouse_count = count(s.storage, kLegacyWarehouseSlots);
    if (s.map_id < 1 || s.map_id > kLegacyMapCount) {
        error = "the character is on map " + std::to_string(s.map_id) + ", which the client does not have";
        return StoreResult::Error;
    }
    out = std::move(s);
    return StoreResult::Ok;
}

StoreResult GameStore::Save(const CharSave& c, std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    const Progress& p = c.progress;
    const auto small = [](int32_t v) { return static_cast<int64_t>(std::clamp(v, 0, 32767)); }; // smallint columns
    std::array<ActiveBuff, kMaxBuffSlots> buffs{}; // the first byte column holds the skill, the second the special
    int64_t timed = 0;
    for (const Buff& x : c.buffs) {
        if (!x.Timed() || timed >= static_cast<int64_t>(kMaxTimedBuffs)) continue;
        ActiveBuff& to = buffs[static_cast<size_t>(timed++)];
        to.skill_no = x.skill;
        to.skill_type = x.no;
        to.effect = x.kind;
        to.value = x.value;
        to.remain_ms = static_cast<int32_t>(x.left_ms);
    }
    LegacyCharBlobs b{};
    EncodeLegacyBuffs(buffs, b);
    int64_t changed = 0;
    if (!impl_->Run("UPDATE dbo.CharInfo SET Lv = ?, Exp = ?, HP = ?, SP = ?, STM = ?, Str = ?, Dex = ?, Esp = ?, Spt = ?, [Int] = ?, "
                    "lvpoint = ?, skpoint = ?, cskill = ?, pskill = CAST(? AS binary(29)) + SUBSTRING(pskill, 30, 3), "
                    "skey = CAST(? AS binary(10)) + SUBSTRING(skey, 11, 6), "
                    "natt = ?, b_skill = ?, b_att = ?, b_effect = ?, b_value = ?, b_spd = ?, money = ?, bankmoney = ?, cmap = ?, x = ?, z = ?, hitem_ = ?, eitem_ = ?, iitem_ = ?, titem_ = ?, "
                    "glogout = GETDATE() WHERE charPropID = ? AND used = 1 AND CAST(charName AS varbinary(16)) = ?",
                    {static_cast<int64_t>(std::min<uint16_t>(p.level, 32767)),
                     static_cast<int64_t>(std::min<uint64_t>(p.exp, INT64_MAX)), static_cast<int64_t>(std::max(p.hp, 0)),
                     small(p.sp), small(p.stm), small(p.str), small(p.dex), small(p.esp), small(p.spt), small(p.intel),
                     small(p.lv_points), small(p.sk_points), Raw(p.skill_exp), Raw(p.specials), Raw(p.keys),
                     timed, Raw(b.b_skill), Raw(b.b_att), Raw(b.b_effect), Raw(b.b_value), Raw(b.b_spd),
                     static_cast<int64_t>(std::min<uint32_t>(c.inventory.money, INT32_MAX)),
                     static_cast<int64_t>(std::min<uint32_t>(c.inventory.bank_money, INT32_MAX)), static_cast<int64_t>(c.map_id),
                     static_cast<int64_t>(ToDbCoord(c.x)), static_cast<int64_t>(ToDbCoord(c.z)), Raw(c.inventory.hand),
                     Raw(c.inventory.equipment), Raw(c.inventory.bag), Raw(c.inventory.storage),
                     static_cast<int64_t>(c.char_id), NameBytes(c.name)},
                    "", nullptr, &changed, error)) return StoreResult::Error;
    return changed == 1 ? StoreResult::Ok : StoreResult::NotFound;
}

bool GameStore::LoadUnions(std::vector<UnionRecord>& out, std::string& error) {
    out.clear();
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<std::vector<Value>> urows;
    if (!impl_->Run("SELECT upropid, uflagid, ownerid, CAST(name AS varbinary(16)) FROM dbo.UnionInfo WHERE used = 1 ORDER BY upropid",
                    {}, "iiib", &urows, nullptr, error)) return false;
    std::unordered_map<uint16_t, size_t> idx;
    for (const auto& row : urows) {
        UnionRecord u{};
        RowReader r{row};
        r(u.union_id);
        r(u.flag_id);
        r(u.owner_id);
        u.name = TrimName(std::get<Bytes>(row[3]));
        if (u.union_id == 0) continue;
        idx[u.union_id] = out.size();
        out.push_back(std::move(u));
    }
    std::vector<std::vector<Value>> mrows;
    if (!impl_->Run("SELECT upropid, charpropid, lv, ugrade, CAST(charname AS varbinary(16)), CAST(nickname AS varbinary(16)) FROM dbo.UnionMember ORDER BY ui",
                    {}, "iiiibb", &mrows, nullptr, error)) return false;
    for (const auto& row : mrows) {
        UnionMemberRecord m{};
        RowReader r{row};
        r(m.union_id);
        r(m.char_id);
        r(m.level);
        r(m.grade);
        m.name = TrimName(std::get<Bytes>(row[4]));
        m.nickname = TrimName(std::get<Bytes>(row[5]));
        const auto it = idx.find(m.union_id);
        if (it != idx.end()) out[it->second].members.push_back(std::move(m));
    }
    return true;
}

bool GameStore::SaveUnion(const UnionRecord& u, std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    int64_t changed = 0;
    const Bytes name_b = NameBytes(u.name);
    if (!impl_->Run("IF EXISTS (SELECT 1 FROM dbo.UnionInfo WHERE upropid = ?) "
                    "UPDATE dbo.UnionInfo SET used = 1, uflagid = ?, name = CAST(? AS char(16)), ownerid = ?, mc = ? WHERE upropid = ? "
                    "ELSE INSERT INTO dbo.UnionInfo (used, upropid, uflagid, name, ownerid, mc) VALUES (1, ?, ?, CAST(? AS char(16)), ?, ?)",
                    {static_cast<int64_t>(u.union_id), static_cast<int64_t>(u.flag_id), name_b,
                     static_cast<int64_t>(u.owner_id), static_cast<int64_t>(u.members.size()), static_cast<int64_t>(u.union_id),
                     static_cast<int64_t>(u.union_id), static_cast<int64_t>(u.flag_id), name_b,
                     static_cast<int64_t>(u.owner_id), static_cast<int64_t>(u.members.size())},
                    "", nullptr, &changed, error)) return false;
    for (const auto& m : u.members) {
        const Bytes cn = NameBytes(m.name);
        const Bytes nk = NameBytes(m.nickname);
        if (!impl_->Run("IF EXISTS (SELECT 1 FROM dbo.UnionMember WHERE upropid = ? AND charpropid = ?) "
                        "UPDATE dbo.UnionMember SET lv = ?, ugrade = ?, charname = CAST(? AS char(16)), nickname = CAST(? AS char(16)) WHERE upropid = ? AND charpropid = ? "
                        "ELSE INSERT INTO dbo.UnionMember (upropid, lv, fame, ugrade, charpropid, charname, nickname) VALUES (?, ?, 0, ?, ?, CAST(? AS char(16)), CAST(? AS char(16)))",
                        {static_cast<int64_t>(u.union_id), static_cast<int64_t>(m.char_id),
                         static_cast<int64_t>(m.level), static_cast<int64_t>(m.grade), cn, nk,
                         static_cast<int64_t>(u.union_id), static_cast<int64_t>(m.char_id),
                         static_cast<int64_t>(u.union_id), static_cast<int64_t>(m.level), static_cast<int64_t>(m.grade),
                         static_cast<int64_t>(m.char_id), cn, nk},
                        "", nullptr, &changed, error)) return false;
    }
    return true;
}

bool GameStore::DeleteUnionMember(uint16_t union_id, uint32_t char_id, std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    int64_t changed = 0;
    return impl_->Run("DELETE FROM dbo.UnionMember WHERE upropid = ? AND charpropid = ?",
                      {static_cast<int64_t>(union_id), static_cast<int64_t>(char_id)},
                      "", nullptr, &changed, error);
}

bool GameStore::DeleteUnion(uint16_t union_id, std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    int64_t changed = 0;
    if (!impl_->Run("DELETE FROM dbo.UnionMember WHERE upropid = ?", {static_cast<int64_t>(union_id)}, "", nullptr, &changed, error)) return false;
    return impl_->Run("DELETE FROM dbo.UnionInfo WHERE upropid = ?", {static_cast<int64_t>(union_id)}, "", nullptr, &changed, error);
}

bool GameStore::List(uint32_t account_id, std::vector<CharSummary45>& out, std::string& error) {
    out.clear();
    const uint32_t first = CharIdFor(account_id, 1);
    if (first == 0) {
        error = "this account number has no character ids";
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<std::vector<Value>> rows;
    if (!impl_->Run("SELECT charPropID, basemap, charNo, head, chest, leg, foot, Lv, ecLv, cmap, CAST(charName AS varbinary(16)), eitem_ "
                    "FROM dbo.CharInfo WHERE charPropID BETWEEN ? AND ? AND used = 1 ORDER BY charPropID",
                    {static_cast<int64_t>(first), static_cast<int64_t>(first + 3)}, "iiiiiiiiiibb", &rows, nullptr, error)) return false;
    for (const auto& row : rows) { // layout: system_server.exe VA 0x00487882
        CharSummary45 e{};
        RowReader r{row};
        r(e.char_id);
        for (size_t i = 0; i < 6; ++i) r(e.raw[i]);
        e.raw[6] = static_cast<uint8_t>(e.char_id - first + 1);
        uint16_t level = 0;
        r(level);
        std::memcpy(e.raw.data() + 0x19, &level, 2);
        r(e.raw[0x1B]);
        r(e.map_number);
        const std::string name = TrimName(std::get<Bytes>(row[10]));
        e.raw[0x1C] = static_cast<uint8_t>(name.size());
        std::memcpy(e.raw.data() + 0x1D, name.data(), name.size());
        const auto& worn = std::get<Bytes>(row[11]);
        for (size_t i = 0; i < kLegacyEquipSlots && (i + 1) * kLegacyItemSlotBytes <= worn.size(); ++i) {
            std::memcpy(e.raw.data() + 7 + 2 * i, worn.data() + i * kLegacyItemSlotBytes, 2);
        }
        out.push_back(e);
    }
    return true;
}

uint16_t GameStore::Create(uint32_t account_id, const NewCharRequest& req, std::string& error) {
    if (const uint16_t bad = CheckNewChar(req); bad != kCharOk) return bad;
    const uint32_t id = CharIdFor(account_id, req.slot);
    if (id == 0) return kCharBadSlot;
    const uint32_t serial = ReserveSerials(1, error);
    if (serial == 0) return kCharDbError;
    const auto s = BuildNewCharacter(id, req, serial);

    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<std::vector<Value>> rows;
    if (!impl_->Run("SELECT (SELECT COUNT(*) FROM dbo.CharInfo WHERE charPropID = ?), "
                    "(SELECT COUNT(*) FROM dbo.CharInfo WHERE charName = CAST(CAST(? AS varbinary(16)) AS char(16)))",
                    {static_cast<int64_t>(id), NameBytes(req.name)}, "ii", &rows, nullptr, error)) return kCharDbError;
    if (std::get<int64_t>(rows.at(0)[0]) != 0) return kCharBadSlot;
    if (std::get<int64_t>(rows[0][1]) != 0) return kCharNameTaken;

    const auto i = [](auto v) { return Value{static_cast<int64_t>(v)}; };
    int64_t changed = 0;
    const bool ok = impl_->Run(
        "INSERT INTO dbo.CharInfo (charPropID, used, charName, charNo, head, chest, leg, foot, basemap, baseskill, Lv, Exp, ecLv, ecExp, "
        "HP, SP, STM, Str, Dex, Esp, Spt, [Int], flv, fexp, skpoint, cmap, x, z, cskill, iitem_) "
        "SELECT ?, 1, CAST(CAST(? AS varbinary(16)) AS char(16)), ?, ?, ?, ?, ?, ?, ?, 1, "
        "ISNULL((SELECT TOP 1 nexp FROM dbo.ExpInfo WHERE lv = 1), 0), ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 110000, ?, ?, ?, ?, ?, ? "
        "WHERE NOT EXISTS (SELECT 1 FROM dbo.CharInfo WITH (UPDLOCK, HOLDLOCK) WHERE charName = CAST(CAST(? AS varbinary(16)) AS char(16)))",
        {i(id), NameBytes(req.name), i(s.char_no), i(s.appearance[0]), i(s.appearance[1]), i(s.appearance[2]), i(s.appearance[3]),
         i(s.base_map), i(s.base_skill), i(s.ec_level), i(s.ec_exp), i(s.hp), i(s.sp), i(s.stm), i(s.stat_str), i(s.stat_dex),
         i(s.stat_esp), i(s.stat_spt), i(s.stat_int), i(s.free_level), i(s.sk_points), i(s.map_id), i(ToDbCoord(s.x)),
         i(ToDbCoord(s.z)), Raw(s.skill_exp), Raw(s.bag), NameBytes(req.name)},
        "", nullptr, &changed, error);
    if (!ok) return error.starts_with("23") ? kCharBadSlot : kCharDbError;
    return changed == 1 ? kCharOk : kCharNameTaken;
}

uint16_t GameStore::Delete(uint32_t account_id, uint8_t slot, std::string& error) {
    const uint32_t id = CharIdFor(account_id, slot);
    if (id == 0) return kCharBadSlot;
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<std::vector<Value>> rows;
    if (!impl_->Run("SELECT uid FROM dbo.CharInfo WHERE charPropID = ? AND used = 1", {static_cast<int64_t>(id)}, "i", &rows, nullptr, error))
        return kCharDbError;
    if (rows.empty()) return kCharBadSlot;
    if (std::get<int64_t>(rows[0][0]) != 0) return kCharInUnion; // must leave the union first
    int64_t changed = 0;
    if (!impl_->Run("DELETE FROM dbo.CharInfo WHERE charPropID = ? AND used = 1 AND uid = 0", {static_cast<int64_t>(id)}, "", nullptr, &changed, error))
        return kCharDbError;
    return changed == 1 ? kCharOk : kCharBadSlot;
}

} // namespace nage64
