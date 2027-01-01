#include "nage64/database_odbc.hpp"

#include <windows.h>
#include <sql.h>
#include <sqlext.h>

#include <algorithm>
#include <cstring>

namespace nage64 {
namespace {

std::string TrimSqlChar(const char* buf, SQLLEN ind) {
    if (ind <= 0 || buf == nullptr) return {};
    std::string s(buf, static_cast<size_t>(ind));
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0' || s.back() == '\r' || s.back() == '\n')) {
        s.pop_back();
    }
    return s;
}

std::string ReadOdbcError(SQLSMALLINT handle_type, SQLHANDLE handle) {
    SQLCHAR state[6]{};
    SQLINTEGER native_err = 0;
    SQLCHAR msg[512]{};
    SQLSMALLINT msg_len = 0;
    const SQLRETURN rc = ::SQLGetDiagRecA(handle_type, handle, 1, state, &native_err, msg, sizeof(msg), &msg_len);
    if (rc == SQL_SUCCESS || rc == SQL_SUCCESS_WITH_INFO) {
        return std::string(reinterpret_cast<const char*>(state)) + ": " +
            std::string(reinterpret_cast<const char*>(msg));
    }
    return "Unknown ODBC error";
}

struct ScopedOdbcConn {
    SQLHENV env = SQL_NULL_HENV;
    SQLHDBC dbc = SQL_NULL_HDBC;
    bool connected = false;

    ~ScopedOdbcConn() {
        if (dbc != SQL_NULL_HDBC) {
            if (connected) ::SQLDisconnect(dbc);
            ::SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        }
        if (env != SQL_NULL_HENV) {
            ::SQLFreeHandle(SQL_HANDLE_ENV, env);
        }
    }

    bool Connect(const std::string& conn_str, std::string& out_err) {
        if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env))) {
            out_err = "SQLAllocHandle(ENV) failed";
            return false;
        }
        ::SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
        if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc))) {
            out_err = "SQLAllocHandle(DBC) failed";
            return false;
        }
        SQLCHAR out_buf[1024]{};
        SQLSMALLINT out_len = 0;
        const SQLRETURN rc = ::SQLDriverConnectA(
            dbc, nullptr,
            reinterpret_cast<SQLCHAR*>(const_cast<char*>(conn_str.c_str())),
            SQL_NTS,
            out_buf, sizeof(out_buf), &out_len,
            SQL_DRIVER_NOPROMPT);
        if (!SQL_SUCCEEDED(rc)) {
            out_err = ReadOdbcError(SQL_HANDLE_DBC, dbc);
            return false;
        }
        connected = true;
        return true;
    }
};

} // namespace

const char* DatabaseOdbc::SqlSelectItems() noexcept {
    return "SELECT ItemID, ItemName, item_part, attack, defence, durability, maxcount, Sell_buy, "
           "upgrade_flag, add_Str, add_Dex, add_INT, wAddHp, wAddSp, bAddAp, bAddDp, "
           "need_skill, need_str, need_dex FROM dbo.iteminfo WITH (NOLOCK) ORDER BY ItemID";
}

const char* DatabaseOdbc::SqlSelectNpcs() noexcept {
    return "SELECT propid, k_name, e_name, level, ap, dp, hp, exp, item_code, "
           "response_time, npc_speed, bSelfRegen FROM dbo.npcinfo WITH (NOLOCK) ORDER BY propid";
}

const char* DatabaseOdbc::SqlSelectNpcDrops() noexcept {
    return "SELECT dropid, itemid, prob, minMoney, maxMoney, gop FROM dbo.NpcDrop WITH (NOLOCK) ORDER BY dropid, di";
}

const char* DatabaseOdbc::SqlSelectUpgradeProbs() noexcept {
    return "SELECT upgrade, rating, upgrade_Min, upgrade_Max, same_Min, same_Max, lost_min, lost_Max, cost "
           "FROM dbo.UpgradeProb WITH (NOLOCK) ORDER BY upgrade";
}

const char* DatabaseOdbc::SqlSelectMapPortals() noexcept {
    return "SELECT idx, mapno, comment, fx, fz FROM dbo.mapPortal WITH (NOLOCK) ORDER BY mapno, idx";
}

const char* DatabaseOdbc::SqlSelectCharacterById() noexcept {
    return "SELECT charPropID, charName, charNo, Lv, Exp, HP, SP, STM, Str, Dex, Esp, Spt, [Int], "
           "lvpoint, skpoint, money, bankmoney, cmap, x, y, z, layer, crime, cr_pnt, gplaytime, "
           "b_skill, b_att, b_effect, b_value, b_spd, skey, cskill, pskill, rstrAbil, item_effect, "
           "qitem, hitem_, eitem_, iitem_, titem_, quest, quest_in "
           "FROM dbo.CharInfo WITH (NOLOCK) WHERE charPropID = ? AND used = 1";
}

const char* DatabaseOdbc::SqlUpdateCharacterScalars() noexcept {
    return "UPDATE dbo.CharInfo SET Lv=?, Exp=?, HP=?, SP=?, STM=?, Str=?, Dex=?, Esp=?, Spt=?, [Int]=?, "
           "lvpoint=?, skpoint=?, money=?, bankmoney=?, cmap=?, x=?, y=?, z=?, layer=?, crime=?, cr_pnt=?, "
           "gplaytime=?, glogout=GETDATE() WHERE charPropID = ? AND used = 1";
}

const char* DatabaseOdbc::SqlUpdateCharacterBlobs() noexcept {
    return "UPDATE dbo.CharInfo SET b_skill=?, b_att=?, b_effect=?, b_value=?, b_spd=?, skey=?, "
           "cskill=?, pskill=?, rstrAbil=?, item_effect=?, qitem=?, hitem_=?, eitem_=?, iitem_=?, "
           "titem_=?, quest=?, quest_in=? WHERE charPropID = ? AND used = 1";
}

DatabaseOdbc::DatabaseOdbc(Logger& logger) : logger_(logger) {}

DatabaseOdbc::~DatabaseOdbc() {
    Stop();
}

bool DatabaseOdbc::Start(std::string conn_string, uint32_t worker_threads) {
    if (running_.load()) return false;
    conn_string_ = std::move(conn_string);
    stop_.store(false);
    running_.store(true);

    const uint32_t n = std::max(1u, std::min(16u, worker_threads));
    workers_.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        workers_.emplace_back([this]() { WorkerLoop(); });
    }
    logger_.Info("db", conn_string_.empty()
        ? "ODBC offline mode (no connection string configured)"
        : "ODBC x64 async pool started (workers=" + std::to_string(n) + ")");
    return true;
}

void DatabaseOdbc::Stop() {
    if (!running_.exchange(false)) return;
    stop_.store(true);
    queue_cv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
}

void DatabaseOdbc::Enqueue(std::function<void()> task) {
    if (!running_.load()) return;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        queue_.push(std::move(task));
    }
    queue_cv_.notify_one();
}

void DatabaseOdbc::WorkerLoop() {
    while (true) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [this]() { return stop_.load() || !queue_.empty(); });
            if (stop_.load() && queue_.empty()) break;
            job = std::move(queue_.front());
            queue_.pop();
        }
        if (job) {
            try {
                job();
            } catch (const std::exception& ex) {
                logger_.Error("db", std::string("Async DB job exception: ") + ex.what());
            }
        }
    }
}

bool DatabaseOdbc::LoadCatalog(GameDataStore& store, std::string& out_error) {
    if (conn_string_.empty()) {
        out_error = "ODBC connection string is empty";
        return false;
    }

    ScopedOdbcConn conn;
    if (!conn.Connect(conn_string_, out_error)) {
        return false;
    }

    // 1. iteminfo
    {
        SQLHSTMT stmt = SQL_NULL_HSTMT;
        if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt))) {
            out_error = "SQLAllocHandle(STMT iteminfo) failed";
            return false;
        }
        if (!SQL_SUCCEEDED(::SQLExecDirectA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(SqlSelectItems())), SQL_NTS))) {
            out_error = "iteminfo query failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
            ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            return false;
        }
        std::vector<ItemTemplate> items;
        while (SQL_SUCCEEDED(::SQLFetch(stmt))) {
            ItemTemplate it{};
            SQLINTEGER item_id = 0;
            char name[64]{};
            double fvals[17]{};
            SQLLEN ind[19]{};
            ::SQLGetData(stmt, 1, SQL_C_SLONG, &item_id, 0, &ind[0]);
            ::SQLGetData(stmt, 2, SQL_C_CHAR, name, sizeof(name), &ind[1]);
            for (SQLUSMALLINT c = 3; c <= 19; ++c) {
                ::SQLGetData(stmt, c, SQL_C_DOUBLE, &fvals[c - 3], 0, &ind[c - 1]);
            }
            it.item_id = item_id > 0 ? static_cast<uint32_t>(item_id) : 0;
            it.name = TrimSqlChar(name, ind[1]);
            it.item_part    = static_cast<uint16_t>(fvals[0]);
            it.attack       = static_cast<uint32_t>(std::max(0.0, fvals[1]));
            it.defence      = static_cast<uint32_t>(std::max(0.0, fvals[2]));
            it.durability   = static_cast<uint32_t>(std::max(0.0, fvals[3]));
            it.max_count    = static_cast<uint32_t>(std::max(1.0, fvals[4]));
            it.buy_price    = static_cast<uint32_t>(std::max(0.0, fvals[5]));
            it.upgrade_flag = static_cast<uint16_t>(std::max(0.0, fvals[6]));
            it.add_str      = static_cast<int32_t>(fvals[7]);
            it.add_dex      = static_cast<int32_t>(fvals[8]);
            it.add_int      = static_cast<int32_t>(fvals[9]);
            it.add_hp       = static_cast<int32_t>(fvals[10]);
            it.add_sp       = static_cast<int32_t>(fvals[11]);
            it.add_ap       = static_cast<int32_t>(fvals[12]);
            it.add_dp       = static_cast<int32_t>(fvals[13]);
            it.need_skill   = static_cast<int32_t>(fvals[14]);
            it.need_str     = static_cast<int32_t>(fvals[15]);
            it.need_dex     = static_cast<int32_t>(fvals[16]);
            if (it.item_id > 0) items.push_back(std::move(it));
        }
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        store.SetItems(std::move(items));
    }

    // 2. npcinfo
    {
        SQLHSTMT stmt = SQL_NULL_HSTMT;
        ::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt);
        if (!SQL_SUCCEEDED(::SQLExecDirectA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(SqlSelectNpcs())), SQL_NTS))) {
            out_error = "npcinfo query failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
            ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            return false;
        }
        std::vector<NpcTemplate> npcs;
        while (SQL_SUCCEEDED(::SQLFetch(stmt))) {
            NpcTemplate n{};
            SQLINTEGER prop_id = 0, lv = 1, ap = 0, dp = 0, hp = 0, drop_code = 0, resp = 0, spd = 0, regen = 0;
            SQLBIGINT exp = 0;
            char kname[64]{}, ename[64]{};
            SQLLEN ind[12]{};
            ::SQLGetData(stmt, 1, SQL_C_SLONG, &prop_id, 0, &ind[0]);
            ::SQLGetData(stmt, 2, SQL_C_CHAR, kname, sizeof(kname), &ind[1]);
            ::SQLGetData(stmt, 3, SQL_C_CHAR, ename, sizeof(ename), &ind[2]);
            ::SQLGetData(stmt, 4, SQL_C_SLONG, &lv, 0, &ind[3]);
            ::SQLGetData(stmt, 5, SQL_C_SLONG, &ap, 0, &ind[4]);
            ::SQLGetData(stmt, 6, SQL_C_SLONG, &dp, 0, &ind[5]);
            ::SQLGetData(stmt, 7, SQL_C_SLONG, &hp, 0, &ind[6]);
            ::SQLGetData(stmt, 8, SQL_C_SBIGINT, &exp, 0, &ind[7]);
            ::SQLGetData(stmt, 9, SQL_C_SLONG, &drop_code, 0, &ind[8]);
            ::SQLGetData(stmt, 10, SQL_C_SLONG, &resp, 0, &ind[9]);
            ::SQLGetData(stmt, 11, SQL_C_SLONG, &spd, 0, &ind[10]);
            ::SQLGetData(stmt, 12, SQL_C_SLONG, &regen, 0, &ind[11]);
            n.prop_id = prop_id > 0 ? static_cast<uint32_t>(prop_id) : 0;
            n.k_name = TrimSqlChar(kname, ind[1]);
            n.e_name = TrimSqlChar(ename, ind[2]);
            n.level = static_cast<uint16_t>(std::max<SQLINTEGER>(1, lv));
            n.ap = ap; n.dp = dp; n.hp = hp;
            n.exp = exp > 0 ? static_cast<uint64_t>(exp) : 0;
            n.drop_group_id = drop_code > 0 ? static_cast<uint32_t>(drop_code) : 0;
            n.response_time = resp; n.speed = spd;
            n.self_regen = (regen != 0);
            if (n.prop_id > 0) npcs.push_back(std::move(n));
        }
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        store.SetNpcs(std::move(npcs));
    }

    // 3. NpcDrop
    {
        SQLHSTMT stmt = SQL_NULL_HSTMT;
        ::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt);
        if (!SQL_SUCCEEDED(::SQLExecDirectA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(SqlSelectNpcDrops())), SQL_NTS))) {
            out_error = "NpcDrop query failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
            ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            return false;
        }
        std::vector<NpcDropRow> rows;
        while (SQL_SUCCEEDED(::SQLFetch(stmt))) {
            NpcDropRow r{};
            SQLINTEGER v[6]{};
            SQLLEN ind[6]{};
            for (SQLUSMALLINT c = 1; c <= 6; ++c) {
                ::SQLGetData(stmt, c, SQL_C_SLONG, &v[c - 1], 0, &ind[c - 1]);
            }
            r.drop_id   = v[0] > 0 ? static_cast<uint32_t>(v[0]) : 0;
            r.item_id   = v[1] > 0 ? static_cast<uint32_t>(v[1]) : 0;
            r.prob      = v[2] > 0 ? static_cast<uint32_t>(v[2]) : 0;
            r.min_money = v[3] > 0 ? static_cast<uint32_t>(v[3]) : 0;
            r.max_money = v[4] > 0 ? static_cast<uint32_t>(v[4]) : 0;
            r.gop       = v[5] > 0 ? static_cast<uint32_t>(v[5]) : 0;
            rows.push_back(r);
        }
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        store.SetDropRows(std::move(rows));
    }

    // 4. UpgradeProb
    {
        SQLHSTMT stmt = SQL_NULL_HSTMT;
        ::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt);
        if (!SQL_SUCCEEDED(::SQLExecDirectA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(SqlSelectUpgradeProbs())), SQL_NTS))) {
            out_error = "UpgradeProb query failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
            ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            return false;
        }
        std::vector<UpgradeProbRow> rows;
        while (SQL_SUCCEEDED(::SQLFetch(stmt))) {
            UpgradeProbRow r{};
            SQLINTEGER v[9]{};
            SQLLEN ind[9]{};
            for (SQLUSMALLINT c = 1; c <= 9; ++c) {
                ::SQLGetData(stmt, c, SQL_C_SLONG, &v[c - 1], 0, &ind[c - 1]);
            }
            r.upgrade     = v[0] >= 0 ? static_cast<uint16_t>(v[0]) : 0;
            r.rating      = v[1];
            r.upgrade_min = v[2]; r.upgrade_max = v[3];
            r.same_min    = v[4]; r.same_max    = v[5];
            r.lost_min    = v[6]; r.lost_max    = v[7];
            r.cost        = v[8] > 0 ? static_cast<uint64_t>(v[8]) : 0;
            rows.push_back(r);
        }
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        store.SetUpgradeProbs(std::move(rows));
    }

    // 5. mapPortal
    {
        SQLHSTMT stmt = SQL_NULL_HSTMT;
        ::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt);
        if (SQL_SUCCEEDED(::SQLExecDirectA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(SqlSelectMapPortals())), SQL_NTS))) {
            std::vector<MapPortalRow> rows;
            while (SQL_SUCCEEDED(::SQLFetch(stmt))) {
                MapPortalRow r{};
                SQLINTEGER idx = 0, map_no = 0;
                char comment[64]{};
                float fx = 0.0f, fz = 0.0f;
                SQLLEN ind[5]{};
                ::SQLGetData(stmt, 1, SQL_C_SLONG, &idx, 0, &ind[0]);
                ::SQLGetData(stmt, 2, SQL_C_SLONG, &map_no, 0, &ind[1]);
                ::SQLGetData(stmt, 3, SQL_C_CHAR, comment, sizeof(comment), &ind[2]);
                ::SQLGetData(stmt, 4, SQL_C_FLOAT, &fx, 0, &ind[3]);
                ::SQLGetData(stmt, 5, SQL_C_FLOAT, &fz, 0, &ind[4]);
                r.idx = idx;
                r.map_no = map_no > 0 ? static_cast<uint32_t>(map_no) : 0;
                r.comment = TrimSqlChar(comment, ind[2]);
                r.fx = fx; r.fz = fz;
                rows.push_back(std::move(r));
            }
            store.SetPortals(std::move(rows));
        }
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    }

    logger_.Info("db", "Loaded catalog from SQL: items=" + std::to_string(store.item_count()) +
        " npcs=" + std::to_string(store.npc_count()) +
        " drop_groups=" + std::to_string(store.drop_group_count()) +
        " upgrades=" + std::to_string(store.upgrade_row_count()) +
        " portals=" + std::to_string(store.portal_count()));
    return true;
}

bool DatabaseOdbc::LoadCharacter(uint32_t char_id, CharacterRecord& out_rec, std::string& out_error) {
    if (conn_string_.empty()) {
        out_error = "ODBC connection string is empty";
        return false;
    }
    if (char_id == 0) {
        out_error = "Invalid char_id (0)";
        return false;
    }

    ScopedOdbcConn conn;
    if (!conn.Connect(conn_string_, out_error)) {
        return false;
    }

    SQLHSTMT stmt = SQL_NULL_HSTMT;
    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt))) {
        out_error = "SQLAllocHandle(STMT CharInfo load) failed";
        return false;
    }
    if (!SQL_SUCCEEDED(::SQLPrepareA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(SqlSelectCharacterById())), SQL_NTS))) {
        out_error = "SQLPrepare(CharInfo load) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }

    SQLINTEGER param_id = static_cast<SQLINTEGER>(char_id);
    SQLLEN id_ind = 0;
    if (!SQL_SUCCEEDED(::SQLBindParameter(stmt, 1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &param_id, 0, &id_ind))) {
        out_error = "SQLBindParameter(charPropID) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    if (!SQL_SUCCEEDED(::SQLExecute(stmt))) {
        out_error = "CharInfo load execute failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }

    const SQLRETURN fetch_rc = ::SQLFetch(stmt);
    if (fetch_rc == SQL_NO_DATA) {
        out_error = "Character not found or inactive: " + std::to_string(char_id);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    if (!SQL_SUCCEEDED(fetch_rc)) {
        out_error = "CharInfo fetch failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }

    CharacterRecord rec{};
    SQLINTEGER cid = 0, char_no = 0, lv = 1, hp = 0, sp = 0, stm = 0;
    SQLINTEGER s_str = 0, s_dex = 0, s_esp = 0, s_spt = 0, s_int = 0;
    SQLINTEGER lv_pnt = 0, sk_pnt = 0, money = 0, bank_money = 0;
    SQLINTEGER cmap = 1, x = 0, y = 0, z = 0, layer = 0, crime = 0, cr_pnt = 0, gplaytime = 0;
    SQLBIGINT exp = 0;
    char cname[32]{};
    SQLLEN ind = 0;

    ::SQLGetData(stmt, 1, SQL_C_SLONG, &cid, 0, &ind);
    ::SQLGetData(stmt, 2, SQL_C_CHAR, cname, sizeof(cname), &ind);
    const SQLLEN cname_ind = ind;
    ::SQLGetData(stmt, 3, SQL_C_SLONG, &char_no, 0, &ind);
    ::SQLGetData(stmt, 4, SQL_C_SLONG, &lv, 0, &ind);
    ::SQLGetData(stmt, 5, SQL_C_SBIGINT, &exp, 0, &ind);
    ::SQLGetData(stmt, 6, SQL_C_SLONG, &hp, 0, &ind);
    ::SQLGetData(stmt, 7, SQL_C_SLONG, &sp, 0, &ind);
    ::SQLGetData(stmt, 8, SQL_C_SLONG, &stm, 0, &ind);
    ::SQLGetData(stmt, 9, SQL_C_SLONG, &s_str, 0, &ind);
    ::SQLGetData(stmt, 10, SQL_C_SLONG, &s_dex, 0, &ind);
    ::SQLGetData(stmt, 11, SQL_C_SLONG, &s_esp, 0, &ind);
    ::SQLGetData(stmt, 12, SQL_C_SLONG, &s_spt, 0, &ind);
    ::SQLGetData(stmt, 13, SQL_C_SLONG, &s_int, 0, &ind);
    ::SQLGetData(stmt, 14, SQL_C_SLONG, &lv_pnt, 0, &ind);
    ::SQLGetData(stmt, 15, SQL_C_SLONG, &sk_pnt, 0, &ind);
    ::SQLGetData(stmt, 16, SQL_C_SLONG, &money, 0, &ind);
    ::SQLGetData(stmt, 17, SQL_C_SLONG, &bank_money, 0, &ind);
    ::SQLGetData(stmt, 18, SQL_C_SLONG, &cmap, 0, &ind);
    ::SQLGetData(stmt, 19, SQL_C_SLONG, &x, 0, &ind);
    ::SQLGetData(stmt, 20, SQL_C_SLONG, &y, 0, &ind);
    ::SQLGetData(stmt, 21, SQL_C_SLONG, &z, 0, &ind);
    ::SQLGetData(stmt, 22, SQL_C_SLONG, &layer, 0, &ind);
    ::SQLGetData(stmt, 23, SQL_C_SLONG, &crime, 0, &ind);
    ::SQLGetData(stmt, 24, SQL_C_SLONG, &cr_pnt, 0, &ind);
    ::SQLGetData(stmt, 25, SQL_C_SLONG, &gplaytime, 0, &ind);

    auto read_blob = [&](SQLUSMALLINT col, auto& arr) {
        SQLLEN bind = 0;
        ::SQLGetData(stmt, col, SQL_C_BINARY, arr.data(), static_cast<SQLLEN>(arr.size()), &bind);
    };
    read_blob(26, rec.blobs.b_skill);
    read_blob(27, rec.blobs.b_att);
    read_blob(28, rec.blobs.b_effect);
    read_blob(29, rec.blobs.b_value);
    read_blob(30, rec.blobs.b_spd);
    read_blob(31, rec.blobs.skey);
    read_blob(32, rec.blobs.cskill);
    read_blob(33, rec.blobs.pskill);
    read_blob(34, rec.blobs.rstr_abil);
    read_blob(35, rec.blobs.item_effect);
    read_blob(36, rec.blobs.qitem);
    read_blob(37, rec.blobs.hitem);
    read_blob(38, rec.blobs.eitem);
    read_blob(39, rec.blobs.iitem);
    read_blob(40, rec.blobs.titem);
    read_blob(41, rec.blobs.quest);
    read_blob(42, rec.blobs.quest_in);
    rec.has_blobs = true;

    ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);

    rec.char_id = cid > 0 ? static_cast<uint32_t>(cid) : char_id;
    rec.char_name = TrimSqlChar(cname, cname_ind);
    rec.char_no = static_cast<uint8_t>(std::clamp<SQLINTEGER>(char_no, 0, 255));
    rec.level = static_cast<uint16_t>(std::clamp<SQLINTEGER>(lv, 1, 65535));
    rec.exp = exp > 0 ? static_cast<uint64_t>(exp) : 0;
    rec.hp = hp; rec.sp = sp; rec.stm = stm;
    rec.str = s_str; rec.dex = s_dex; rec.esp = s_esp; rec.spt = s_spt; rec.intel = s_int;
    rec.lv_point = lv_pnt;
    rec.sk_point = static_cast<uint8_t>(std::clamp<SQLINTEGER>(sk_pnt, 0, 255));
    rec.money = money > 0 ? static_cast<uint64_t>(money) : 0;
    rec.bank_money = bank_money > 0 ? static_cast<uint64_t>(bank_money) : 0;
    rec.cmap = static_cast<uint8_t>(std::clamp<SQLINTEGER>(cmap, 0, 255));
    rec.x = static_cast<int16_t>(std::clamp<SQLINTEGER>(x, -32768, 32767));
    rec.y = static_cast<int16_t>(std::clamp<SQLINTEGER>(y, -32768, 32767));
    rec.z = static_cast<int16_t>(std::clamp<SQLINTEGER>(z, -32768, 32767));
    rec.layer = static_cast<uint8_t>(std::clamp<SQLINTEGER>(layer, 0, 255));
    rec.crime = static_cast<uint8_t>(std::clamp<SQLINTEGER>(crime, 0, 255));
    rec.cr_pnt = cr_pnt;
    rec.gplaytime = gplaytime;

    out_rec = std::move(rec);
    return true;
}

bool DatabaseOdbc::SaveCharacterScalars(const CharacterRecord& rec, std::string& out_error) {
    if (!allow_writes_.load()) {
        out_error = "ODBC write blocked: odbc_allow_writes is false (read-only safety mode)";
        return false;
    }
    if (conn_string_.empty()) {
        out_error = "ODBC connection string is empty";
        return false;
    }
    if (rec.char_id == 0) {
        out_error = "Invalid char_id (0)";
        return false;
    }

    ScopedOdbcConn conn;
    if (!conn.Connect(conn_string_, out_error)) {
        return false;
    }

    SQLHSTMT stmt = SQL_NULL_HSTMT;
    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt))) {
        out_error = "SQLAllocHandle(STMT CharInfo save) failed";
        return false;
    }
    if (!SQL_SUCCEEDED(::SQLPrepareA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(SqlUpdateCharacterScalars())), SQL_NTS))) {
        out_error = "SQLPrepare(CharInfo save) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }

    SQLSMALLINT p_lv = static_cast<SQLSMALLINT>(std::clamp<uint16_t>(rec.level, 1, 32767));
    SQLBIGINT    p_exp = static_cast<SQLBIGINT>(std::min<uint64_t>(rec.exp, static_cast<uint64_t>(INT64_MAX)));
    SQLINTEGER   p_hp = rec.hp, p_sp = rec.sp, p_stm = rec.stm;
    SQLINTEGER   p_str = rec.str, p_dex = rec.dex, p_esp = rec.esp, p_spt = rec.spt, p_int = rec.intel;
    SQLINTEGER   p_lvp = rec.lv_point;
    SQLCHAR      p_skp = rec.sk_point;
    SQLINTEGER   p_money = ClampLegacyMoney(rec.money);
    SQLINTEGER   p_bank = ClampLegacyMoney(rec.bank_money);
    SQLCHAR      p_cmap = rec.cmap;
    SQLSMALLINT  p_x = rec.x, p_y = rec.y, p_z = rec.z;
    SQLCHAR      p_layer = rec.layer, p_crime = rec.crime;
    SQLINTEGER   p_crp = rec.cr_pnt, p_gplay = rec.gplaytime;
    SQLINTEGER   p_cid = static_cast<SQLINTEGER>(rec.char_id);
    SQLLEN       ind0 = 0;

    auto bind_i16 = [&](SQLUSMALLINT idx, SQLSMALLINT* v) { return SQL_SUCCEEDED(::SQLBindParameter(stmt, idx, SQL_PARAM_INPUT, SQL_C_SSHORT, SQL_SMALLINT, 0, 0, v, 0, &ind0)); };
    auto bind_u8  = [&](SQLUSMALLINT idx, SQLCHAR* v)     { return SQL_SUCCEEDED(::SQLBindParameter(stmt, idx, SQL_PARAM_INPUT, SQL_C_UTINYINT, SQL_TINYINT, 0, 0, v, 0, &ind0)); };
    auto bind_i32 = [&](SQLUSMALLINT idx, SQLINTEGER* v)  { return SQL_SUCCEEDED(::SQLBindParameter(stmt, idx, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, v, 0, &ind0)); };
    auto bind_i64 = [&](SQLUSMALLINT idx, SQLBIGINT* v)   { return SQL_SUCCEEDED(::SQLBindParameter(stmt, idx, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0, v, 0, &ind0)); };

    const bool bound =
        bind_i16(1, &p_lv) && bind_i64(2, &p_exp) &&
        bind_i32(3, &p_hp) && bind_i32(4, &p_sp) && bind_i32(5, &p_stm) &&
        bind_i32(6, &p_str) && bind_i32(7, &p_dex) && bind_i32(8, &p_esp) && bind_i32(9, &p_spt) && bind_i32(10, &p_int) &&
        bind_i32(11, &p_lvp) && bind_u8(12, &p_skp) &&
        bind_i32(13, &p_money) && bind_i32(14, &p_bank) &&
        bind_u8(15, &p_cmap) && bind_i16(16, &p_x) && bind_i16(17, &p_y) && bind_i16(18, &p_z) &&
        bind_u8(19, &p_layer) && bind_u8(20, &p_crime) &&
        bind_i32(21, &p_crp) && bind_i32(22, &p_gplay) && bind_i32(23, &p_cid);

    if (!bound) {
        out_error = "SQLBindParameter(CharInfo save) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    if (!SQL_SUCCEEDED(::SQLExecute(stmt))) {
        out_error = "CharInfo save execute failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    return true;
}

bool DatabaseOdbc::SaveCharacterBlobs(const CharacterRecord& rec, std::string& out_error) {
    if (!allow_writes_.load()) {
        out_error = "ODBC write blocked: odbc_allow_writes is false (read-only safety mode)";
        return false;
    }
    if (!rec.has_blobs) {
        out_error = "CharacterRecord has_blobs is false; refusing to overwrite legacy binary columns with zeros";
        return false;
    }
    if (conn_string_.empty() || rec.char_id == 0) {
        out_error = "ODBC connection string empty or invalid char_id";
        return false;
    }

    ScopedOdbcConn conn;
    if (!conn.Connect(conn_string_, out_error)) {
        return false;
    }

    SQLHSTMT stmt = SQL_NULL_HSTMT;
    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt))) {
        out_error = "SQLAllocHandle(STMT CharInfo blobs) failed";
        return false;
    }
    if (!SQL_SUCCEEDED(::SQLPrepareA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(SqlUpdateCharacterBlobs())), SQL_NTS))) {
        out_error = "SQLPrepare(CharInfo blobs) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }

    SQLLEN inds[18]{};
    auto bind_blob = [&](SQLUSMALLINT idx, const auto& arr) {
        inds[idx - 1] = static_cast<SQLLEN>(arr.size());
        return SQL_SUCCEEDED(::SQLBindParameter(
            stmt, idx, SQL_PARAM_INPUT, SQL_C_BINARY, SQL_BINARY,
            arr.size(), 0, const_cast<uint8_t*>(arr.data()), static_cast<SQLLEN>(arr.size()), &inds[idx - 1]));
    };

    SQLINTEGER p_cid = static_cast<SQLINTEGER>(rec.char_id);
    const bool bound =
        bind_blob(1, rec.blobs.b_skill) && bind_blob(2, rec.blobs.b_att) &&
        bind_blob(3, rec.blobs.b_effect) && bind_blob(4, rec.blobs.b_value) &&
        bind_blob(5, rec.blobs.b_spd) && bind_blob(6, rec.blobs.skey) &&
        bind_blob(7, rec.blobs.cskill) && bind_blob(8, rec.blobs.pskill) &&
        bind_blob(9, rec.blobs.rstr_abil) && bind_blob(10, rec.blobs.item_effect) &&
        bind_blob(11, rec.blobs.qitem) && bind_blob(12, rec.blobs.hitem) &&
        bind_blob(13, rec.blobs.eitem) && bind_blob(14, rec.blobs.iitem) &&
        bind_blob(15, rec.blobs.titem) && bind_blob(16, rec.blobs.quest) &&
        bind_blob(17, rec.blobs.quest_in) &&
        SQL_SUCCEEDED(::SQLBindParameter(stmt, 18, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &p_cid, 0, &inds[17]));

    if (!bound) {
        out_error = "SQLBindParameter(CharInfo blobs) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    if (!SQL_SUCCEEDED(::SQLExecute(stmt))) {
        out_error = "CharInfo blobs save execute failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    return true;
}

void DatabaseOdbc::AsyncLoadCharacter(uint32_t char_id, std::function<void(bool ok, CharacterRecord rec, std::string err)> cb) {
    Enqueue([this, char_id, cb = std::move(cb)]() mutable {
        CharacterRecord rec{};
        std::string err;
        const bool ok = LoadCharacter(char_id, rec, err);
        if (cb) cb(ok, std::move(rec), std::move(err));
    });
}

void DatabaseOdbc::AsyncSaveCharacterScalars(CharacterRecord rec, std::function<void(bool ok, std::string err)> cb) {
    Enqueue([this, rec = std::move(rec), cb = std::move(cb)]() mutable {
        std::string err;
        const bool ok = SaveCharacterScalars(rec, err);
        if (cb) cb(ok, std::move(err));
    });
}

bool DatabaseOdbc::EnsureCharExtTable(std::string& out_error) {
    if (!allow_writes_.load()) {
        out_error = "ODBC write blocked: odbc_allow_writes is false";
        return false;
    }
    if (conn_string_.empty()) {
        out_error = "ODBC connection string is empty";
        return false;
    }
    ScopedOdbcConn conn;
    if (!conn.Connect(conn_string_, out_error)) return false;

    const char* ddl =
        "IF OBJECT_ID('dbo.Nage64CharExt','U') IS NULL "
        "CREATE TABLE dbo.Nage64CharExt ("
        "  charPropID INT NOT NULL PRIMARY KEY,"
        "  version SMALLINT NOT NULL,"
        "  snapshot VARBINARY(MAX) NOT NULL,"
        "  updated_at DATETIME NOT NULL DEFAULT GETDATE()"
        ")";
    SQLHSTMT stmt = SQL_NULL_HSTMT;
    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt))) {
        out_error = "SQLAllocHandle(DDL) failed";
        return false;
    }
    const bool ok = SQL_SUCCEEDED(::SQLExecDirectA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(ddl)), SQL_NTS));
    if (!ok) out_error = "EnsureCharExtTable failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
    ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    return ok;
}

bool DatabaseOdbc::SaveCharExtSnapshot(const CharSnapshotV1& snap, std::string& out_error) {
    if (!allow_writes_.load()) {
        out_error = "ODBC write blocked: odbc_allow_writes is false";
        return false;
    }
    if (conn_string_.empty() || snap.char_id == 0) {
        out_error = "ODBC connection string empty or invalid char_id";
        return false;
    }
    const auto bytes = SerializeCharSnapshot(snap);
    ScopedOdbcConn conn;
    if (!conn.Connect(conn_string_, out_error)) return false;

    // Upsert safely without MERGE locking quirks
    const char* sql =
        "IF EXISTS (SELECT 1 FROM dbo.Nage64CharExt WHERE charPropID = ?) "
        "  UPDATE dbo.Nage64CharExt SET version = ?, snapshot = ?, updated_at = GETDATE() WHERE charPropID = ? "
        "ELSE "
        "  INSERT INTO dbo.Nage64CharExt (charPropID, version, snapshot, updated_at) VALUES (?, ?, ?, GETDATE())";
    SQLHSTMT stmt = SQL_NULL_HSTMT;
    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt))) {
        out_error = "SQLAllocHandle(SaveCharExt) failed";
        return false;
    }
    if (!SQL_SUCCEEDED(::SQLPrepareA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql)), SQL_NTS))) {
        out_error = "SQLPrepare(SaveCharExt) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    SQLINTEGER cid = static_cast<SQLINTEGER>(snap.char_id);
    SQLSMALLINT ver = static_cast<SQLSMALLINT>(kCharSnapshotVersion);
    SQLLEN ind0 = 0;
    SQLLEN blen = static_cast<SQLLEN>(bytes.size());
    const bool bound =
        SQL_SUCCEEDED(::SQLBindParameter(stmt, 1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &cid, 0, &ind0)) &&
        SQL_SUCCEEDED(::SQLBindParameter(stmt, 2, SQL_PARAM_INPUT, SQL_C_SSHORT, SQL_SMALLINT, 0, 0, &ver, 0, &ind0)) &&
        SQL_SUCCEEDED(::SQLBindParameter(stmt, 3, SQL_PARAM_INPUT, SQL_C_BINARY, SQL_LONGVARBINARY, bytes.size(), 0,
                                         const_cast<uint8_t*>(bytes.data()), blen, &blen)) &&
        SQL_SUCCEEDED(::SQLBindParameter(stmt, 4, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &cid, 0, &ind0)) &&
        SQL_SUCCEEDED(::SQLBindParameter(stmt, 5, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &cid, 0, &ind0)) &&
        SQL_SUCCEEDED(::SQLBindParameter(stmt, 6, SQL_PARAM_INPUT, SQL_C_SSHORT, SQL_SMALLINT, 0, 0, &ver, 0, &ind0)) &&
        SQL_SUCCEEDED(::SQLBindParameter(stmt, 7, SQL_PARAM_INPUT, SQL_C_BINARY, SQL_LONGVARBINARY, bytes.size(), 0,
                                         const_cast<uint8_t*>(bytes.data()), blen, &blen));
    if (!bound) {
        out_error = "SQLBindParameter(SaveCharExt) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    const bool ok = SQL_SUCCEEDED(::SQLExecute(stmt));
    if (!ok) out_error = "SaveCharExtSnapshot execute failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
    ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    return ok;
}

bool DatabaseOdbc::LoadCharExtSnapshot(uint32_t char_id, CharSnapshotV1& out_snap, std::string& out_error) {
    if (conn_string_.empty() || char_id == 0) {
        out_error = "ODBC connection string empty or invalid char_id";
        return false;
    }
    ScopedOdbcConn conn;
    if (!conn.Connect(conn_string_, out_error)) return false;

    const char* sql = "SELECT snapshot FROM dbo.Nage64CharExt WITH (NOLOCK) WHERE charPropID = ?";
    SQLHSTMT stmt = SQL_NULL_HSTMT;
    if (!SQL_SUCCEEDED(::SQLAllocHandle(SQL_HANDLE_STMT, conn.dbc, &stmt))) {
        out_error = "SQLAllocHandle(LoadCharExt) failed";
        return false;
    }
    if (!SQL_SUCCEEDED(::SQLPrepareA(stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql)), SQL_NTS))) {
        out_error = "SQLPrepare(LoadCharExt) failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    SQLINTEGER cid = static_cast<SQLINTEGER>(char_id);
    SQLLEN ind0 = 0;
    if (!SQL_SUCCEEDED(::SQLBindParameter(stmt, 1, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &cid, 0, &ind0)) ||
        !SQL_SUCCEEDED(::SQLExecute(stmt))) {
        out_error = "LoadCharExtSnapshot execute failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return false;
    }
    const SQLRETURN frc = ::SQLFetch(stmt);
    if (!SQL_SUCCEEDED(frc)) {
        ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        out_error = "CharExt snapshot not found for char_id=" + std::to_string(char_id);
        return false;
    }
    std::vector<uint8_t> bytes;
    uint8_t chunk[4096]{};
    SQLLEN got = 0;
    while (true) {
        const SQLRETURN rc = ::SQLGetData(stmt, 1, SQL_C_BINARY, chunk, sizeof(chunk), &got);
        if (rc == SQL_NO_DATA) break;
        if (!SQL_SUCCEEDED(rc)) {
            out_error = "LoadCharExtSnapshot SQLGetData failed: " + ReadOdbcError(SQL_HANDLE_STMT, stmt);
            ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            return false;
        }
        if (got == SQL_NULL_DATA || got == 0) break;
        const size_t take = (rc == SQL_SUCCESS_WITH_INFO && static_cast<size_t>(got) > sizeof(chunk))
            ? sizeof(chunk)
            : static_cast<size_t>(got);
        bytes.insert(bytes.end(), chunk, chunk + take);
        if (rc == SQL_SUCCESS) break;
    }
    ::SQLFreeHandle(SQL_HANDLE_STMT, stmt);
    return DeserializeCharSnapshot(bytes, out_snap, out_error);
}

} // namespace nage64
