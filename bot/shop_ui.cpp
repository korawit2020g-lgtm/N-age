#include "shop_ui.h"
#include "bot_engine.h"
#include "bot_ui.h"
#include "client_i18n.h"
#include "restart_notice.h"
#include "shop_i18n_data.h"
#include "game_api.h"
#include <shellapi.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace nage {

namespace {

constexpr UINT WM_SHOP_DATA_READY = WM_APP + 0x61;

constexpr int SHOP_W = 720;
constexpr int SHOP_H = 596;
constexpr int RAIL_X = 12;
constexpr int RAIL_W = 140;
constexpr int SIDEBAR_W = 68;
constexpr int SIDEBAR_H_OPEN = 304;
constexpr int SIDEBAR_H_CLOSED = 26;
constexpr int INV_TAB_W  = 24;

constexpr int TAB_COUNT       = 15;
constexpr int TAB_ONLINE_SHOP = 6;
constexpr int TAB_CRAFT       = 7;
constexpr int TAB_VIP         = 8;
constexpr int TAB_MISSIONS    = 9;
constexpr int TAB_REWARDS     = 10;
constexpr int TAB_BOSS        = 11;
constexpr int TAB_OFFICE      = 12;
constexpr int TAB_INBOX       = 13;
constexpr int TAB_TOPUP_QR    = 14;

// 90s Classic N-Age 9.0 Upgraded Palette (brushed khaki-olive, champagne brass, 3D bevels)
constexpr COLORREF COL_FRAME_OUTER  = RGB(24, 20, 12);
constexpr COLORREF COL_FRAME_HI     = RGB(226, 206, 144);  // Champagne-gold 3D bevel highlight
constexpr COLORREF COL_FRAME_TOP    = RGB(144, 128, 82);   // Brushed khaki-olive metallic top
constexpr COLORREF COL_FRAME_BOT    = RGB(102, 90, 56);    // Brushed khaki-olive metallic bottom
constexpr COLORREF COL_FRAME_SHAD   = RGB(58, 49, 28);     // Deep bronze 3D bevel shadow
constexpr COLORREF COL_BG_DEEP      = RGB(32, 27, 18);     // Recessed dark espresso-olive cavity
constexpr COLORREF COL_BG_CARD      = RGB(46, 44, 32);     // Dark olive-charcoal card
constexpr COLORREF COL_BG_CARD_HI   = RGB(64, 60, 44);     // Hover warm olive card
constexpr COLORREF COL_BG_EDIT      = RGB(22, 20, 15);     // Sunken CRT-dark olive well
constexpr COLORREF COL_HDR_TOP      = RGB(60, 68, 50);     // Classic N-Age dark olive-green header
constexpr COLORREF COL_HDR_BOT      = RGB(36, 42, 30);
constexpr COLORREF COL_BORDER_GOLD  = RGB(214, 188, 108);  // Warm champagne-gold accent
constexpr COLORREF COL_BORDER_DIM   = RGB(116, 104, 68);
constexpr COLORREF COL_BORDER_DARK  = RGB(16, 14, 10);
constexpr COLORREF COL_TEXT_MAIN    = RGB(250, 244, 224);  // Warm ivory primary text
constexpr COLORREF COL_TEXT_GOLD    = RGB(252, 220, 118);  // Warm gold accent text
constexpr COLORREF COL_TEXT_CYAN    = RGB(132, 214, 212);  // Vintage 90s muted teal for OP
constexpr COLORREF COL_TEXT_MUTED   = RGB(196, 186, 150);  // Warm khaki-cream muted text
constexpr COLORREF COL_TEXT_OK      = RGB(84, 238, 122);
constexpr COLORREF COL_TEXT_ERR     = RGB(248, 86, 78);
constexpr COLORREF COL_BTN_GOLD_T   = RGB(218, 158, 44);
constexpr COLORREF COL_BTN_GOLD_B   = RGB(148, 92, 18);
constexpr COLORREF COL_BTN_CYAN_T   = RGB(168, 138, 66);   // Warm antique-gold primary/active button
constexpr COLORREF COL_BTN_CYAN_B   = RGB(114, 90, 38);
constexpr COLORREF COL_BTN_OLIVE_T  = RGB(124, 114, 74);
constexpr COLORREF COL_BTN_OLIVE_B  = RGB(78, 72, 46);
constexpr COLORREF COL_BTN_GREEN_T  = RGB(88, 136, 68);
constexpr COLORREF COL_BTN_GREEN_B  = RGB(52, 86, 40);
constexpr COLORREF COL_BTN_RED_T    = RGB(192, 54, 46);
constexpr COLORREF COL_BTN_RED_B    = RGB(118, 26, 22);

enum ShopCtrlId {
    ID_SHOP_EDT_LOGIN   = 2101,
    ID_SHOP_EDT_PASS    = 2102,
    ID_SHOP_BTN_LOGIN   = 2103,
    ID_SHOP_BTN_CANCEL  = 2104,
    ID_SHOP_CMB_CHAR    = 2105,
    ID_SHOP_EDT_REDEEM  = 2106,
    ID_SHOP_BTN_REDEEM  = 2107,
    ID_SHOP_BTN_RCANCEL = 2108,
    ID_SHOP_EDT_GIFT    = 2109,
    ID_SHOP_BTN_GIFT    = 2110,
    ID_SHOP_BTN_GCANCEL = 2111,
    ID_SHOP_EDT_RECOVER = 2112,
    ID_SHOP_BTN_RECOVER = 2113,
    ID_SHOP_BTN_RECCANC = 2114,
};

struct ShopBundleEntry {
    int itemId = 0;
    int count = 1;
    std::wstring label;
};

struct ShopMallItem {
    int mallId = 0;
    std::string category;
    std::string currencyType = "points"; // "points", "online", "event"
    std::wstring title;
    std::wstring description;
    std::wstring badge;
    int pricePoints = 0;
    int stockLimit = -1;
    int soldCount = 0;
    int remaining = -1;
    int primaryItemId = 0;
    std::vector<ShopBundleEntry> items;
};

struct ShopCraftRecipe {
    int recipeId = 0;
    std::string category; // weapon, costume, vehicle, rare, etc
    std::wstring title;
    std::wstring description;
    int resultItemId = 0;
    int resultCount = 1;
    std::vector<ShopBundleEntry> materials;
    int costPoints = 0;
    int costOnlinePoints = 0;
    int costEventPoints = 0;
    int successRatePct = 100;
    bool keepMaterialsOnFail = false;
};

struct ShopVipPackage {
    int packageId = 0;
    std::wstring title;
    std::wstring description;
    int durationDays = 7;
    int pricePoints = 0;
    int mallDiscountPct = 10;
    int onlineMultiplier = 2;
    int checkinBonusOp = 20;
    int checkinBonusEp = 5;
};

struct ShopMissionEntry {
    int missionId = 0;
    std::string periodType; // daily, weekly
    std::string missionType; // online_minutes, checkin_streak, boss_kill
    int targetValue = 1;
    int progress = 0;
    std::wstring title;
    std::wstring description;
    int rewardPoints = 0;
    int rewardOnlinePoints = 0;
    int rewardEventPoints = 0;
    bool claimed = false;
    bool eligible = false;
};

struct ShopOfficeSlot {
    int slot = 0;
    int itemId = 0;
    std::wstring name;
    uint32_t serial = 0;
    int durability = 0;
    int count = 0;
    int maxCount = 0;
    bool empty = true;
};

struct ShopRecoverCandidate {
    std::string backupId;
    std::wstring createdUtc;
    int itemId = 0;
    std::wstring name;
    int count = 1;
};

struct ShopRecoverRequest {
    long long requestId = 0;
    int itemId = 0;
    std::wstring itemName;
    int itemCount = 1;
    std::string status;
    std::wstring reason;
    std::wstring adminNote;
    std::wstring createdUtc;
};

struct ShopUpgradeBreak {
    long long breakId = 0;
    int charPropId = 0;
    std::wstring charName;
    int itemId = 0;
    std::wstring itemName;
    int upgradeGrade = 0;
    std::wstring brokenUtc;
    std::wstring expiresUtc;
    int remainingHours = 0;
    std::string status;
    int feeAmount = 0;
    std::string feeCurrency;
    bool canRecover = false;
    std::string deliveryMode;
};

struct ShopLevelRewardEntry {
    int rewardId = 0;
    int requiredLevel = 1;
    std::wstring title;
    std::wstring description;
    int bonusPoints = 0;
    int bonusOnlinePoints = 0;
    bool claimed = false;
    bool eligible = false;
    int primaryItemId = 0;
};

struct ShopTopupTierEntry {
    int tierId = 0;
    std::wstring title;
    std::wstring description;
    int thresholdBaht = 0;
    int bonusPoints = 0;
    bool claimed = false;
    bool eligible = false;
    int primaryItemId = 0;
};

struct ShopBossEntry {
    int bossId = 0;
    std::wstring bossName;
    std::wstring mapName;
    std::wstring spawnTimesCsv;
    std::wstring note;
    std::wstring nextSpawnThai;
    int secondsUntilNext = -1;
};

struct ShopCharEntry {
    int charPropId = 0;
    std::wstring charName;
    int lv = 1;
    int hero = 0;
    bool pendingSHero = false;
    std::wstring sheroNote;
};

struct ShopInboxEntry {
    long long inboxId = 0;
    std::wstring title;
    std::string status;
    std::wstring targetCharName;
    int primaryItemId = 0;
};

constexpr wchar_t kEmbeddedShopHost[] = L"140.99.98.179";
constexpr INTERNET_PORT kEmbeddedShopPort = 8443;
constexpr char kEmbeddedCertSha256[] = "7a62befb7096f8145a5fe279f0ec3cfabcb8271e55c867beeb750cb51e476f29";

struct ShopSharedState {
    std::mutex mtx;
    std::wstring scheme = L"https";
    std::wstring host = kEmbeddedShopHost;
    INTERNET_PORT port = kEmbeddedShopPort;
    std::string expectedCertSha256 = kEmbeddedCertSha256;
    bool configRejected = false;
    std::wstring configError;

    bool loading = false;
    std::wstring statusText;
    bool statusIsError = false;

    std::string sessionToken;
    std::wstring loginId;
    int pointsBalance = 0;
    int onlinePoints = 0;
    int eventPoints = 0;
    bool isVip = false;
    std::wstring vipExpiresUtc;
    int vipDaysRemaining = 0;
    int vipDiscountPct = 0;
    int vipOnlineMultiplier = 1;
    int vipCheckinBonusOp = 0;
    int vipCheckinBonusEp = 0;

    int dailyCheckinStreak = 0;
    bool checkedInToday = false;
    int dailyCheckinOnlinePoints = 20;
    int onlinePointsPerPulse = 5;
    int onlinePulseMinutes = 15;
    std::wstring discordUrl;
    int totalTopupBaht = 0;
    int seasonTopupBaht = 0;
    int pointsPerBaht = 10;
    int minTopupBaht = 50;
    bool tmwEnabled = true;
    bool tmwDummyMode = false;
    std::wstring promptPayName;
    std::wstring promptPayNo;

    bool tmwBusy = false;
    std::string tmwIdPay;
    int tmwAmountBaht = 0;
    std::wstring tmwExactAmount;
    int tmwTimeOutSec = 0;
    ULONGLONG tmwExpireTickMs = 0;
    std::unique_ptr<Gdiplus::Bitmap> qrBitmap;

    std::vector<ShopMallItem> catalog;
    std::vector<ShopCraftRecipe> craftRecipes;
    std::vector<ShopVipPackage> vipPackages;
    std::vector<ShopMissionEntry> missions;
    std::vector<ShopOfficeSlot> officeSlots;
    bool officeGameRunning = false;
    std::wstring officeCharName;
    std::vector<ShopRecoverCandidate> recoverCandidates;
    std::vector<ShopRecoverRequest> recoverRequests;
    std::vector<ShopUpgradeBreak> upgradeBreaks;
    bool upgradeRecoveryEnabled = true;
    int upgradeRetentionDays = 7;
    int upgradeMinGrade = 1;
    std::vector<ShopCharEntry> characters;
    std::vector<ShopInboxEntry> inbox;
    std::vector<ShopLevelRewardEntry> levelRewards;
    std::vector<ShopTopupTierEntry> tiers;
    std::vector<ShopBossEntry> bosses;

    std::unordered_map<int, std::unique_ptr<Gdiplus::Bitmap>> iconBitmaps;
    std::set<int> iconRequested;
    std::atomic<bool> shuttingDown{ false };
};

ShopSharedState g_shop;

void SecureWipeString(std::string& s) {
    if (!s.empty()) {
        SecureZeroMemory(&s[0], s.size());
    }
    s.clear();
    s.shrink_to_fit();
}

void SecureWipeWideString(std::wstring& s) {
    if (!s.empty()) {
        SecureZeroMemory(&s[0], s.size() * sizeof(wchar_t));
    }
    s.clear();
    s.shrink_to_fit();
}

std::string SanitizeHeaderValue(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c == '\r' || c == '\n' || c < 0x20 || c == 0x7F) continue;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

bool NormalizeCertSha256(const std::string& raw, std::string& outNorm) {
    outNorm.clear();
    std::string cleaned;
    cleaned.reserve(64);
    for (unsigned char c : raw) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ':') continue;
        if (c >= 'A' && c <= 'F') {
            cleaned.push_back(static_cast<char>(c - 'A' + 'a'));
        } else if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) {
            cleaned.push_back(static_cast<char>(c));
        } else {
            return false;
        }
    }
    if (cleaned.empty()) return true;
    if (cleaned.size() != 64) return false;
    outNorm = std::move(cleaned);
    return true;
}

bool ConstantTimeEqualsHex64(const std::string& a, const std::string& b) {
    if (a.size() != 64 || b.size() != 64) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < 64; ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool IsIpLiteralHost(const std::wstring& host) {
    if (host.empty()) return false;
    int parts = 0;
    size_t i = 0;
    bool validV4 = true;
    while (i < host.size() && parts < 4) {
        int val = 0;
        int digits = 0;
        while (i < host.size() && host[i] >= L'0' && host[i] <= L'9') {
            val = val * 10 + (host[i] - L'0');
            if (val > 255) { validV4 = false; break; }
            ++digits;
            ++i;
        }
        if (!validV4 || digits == 0 || digits > 3) { validV4 = false; break; }
        ++parts;
        if (parts < 4) {
            if (i >= host.size() || host[i] != L'.') { validV4 = false; break; }
            ++i;
        }
    }
    if (validV4 && parts == 4 && i == host.size()) return true;

    bool hasColon = false;
    for (wchar_t c : host) {
        if (c == L':') { hasColon = true; continue; }
        if ((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F') ||
            c == L'.' || c == L'[' || c == L']') {
            continue;
        }
        return false;
    }
    return hasColon;
}

bool ComputeSha256Hex(const uint8_t* data, size_t len, std::string& outHex) {
    outHex.clear();
    if (!data || len == 0) return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        return false;
    }

    bool ok = false;
    DWORD objLen = 0, cbData = 0;
    if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbData, 0) == 0 && objLen > 0) {
        std::vector<uint8_t> hashObj(objLen);
        if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), objLen, nullptr, 0, 0) == 0) {
            if (BCryptHashData(hHash, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0) == 0) {
                uint8_t digest[32] = {};
                if (BCryptFinishHash(hHash, digest, sizeof(digest), 0) == 0) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    outHex.resize(64);
                    for (int i = 0; i < 32; ++i) {
                        outHex[i * 2]     = kHex[(digest[i] >> 4) & 0x0F];
                        outHex[i * 2 + 1] = kHex[digest[i] & 0x0F];
                    }
                    ok = true;
                }
            }
            BCryptDestroyHash(hHash);
        }
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return ok;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n, nullptr, nullptr);
    return out;
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

std::wstring FormatNumber(int v) {
    wchar_t raw[32];
    std::swprintf(raw, 32, L"%d", v);
    std::wstring s(raw);
    bool neg = (!s.empty() && s[0] == L'-');
    if (neg) s.erase(0, 1);
    std::wstring out;
    int len = static_cast<int>(s.size());
    for (int i = 0; i < len; ++i) {
        if (i > 0 && (len - i) % 3 == 0) out.push_back(L',');
        out.push_back(s[i]);
    }
    return neg ? (L"-" + out) : out;
}

// --- Minimal Self-Contained JSON Parser ---
struct JVal {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0.0;
    long long i64 = 0;
    std::string str;
    std::vector<JVal> arr;
    std::unordered_map<std::string, JVal> obj;

    const JVal* get(const std::string& k) const {
        if (type != Object) return nullptr;
        auto it = obj.find(k);
        return it == obj.end() ? nullptr : &it->second;
    }
    const JVal* getCI(const char* k) const {
        if (type != Object || !k) return nullptr;
        auto exact = obj.find(k);
        if (exact != obj.end()) return &exact->second;
        for (const auto& kv : obj) {
            if (_stricmp(kv.first.c_str(), k) == 0) return &kv.second;
        }
        return nullptr;
    }
    std::string getStr(const std::string& k, const std::string& def = "") const {
        const JVal* v = get(k);
        return (v && v->type == String) ? v->str : def;
    }
    std::string getStrCI(const char* k, const std::string& def = "") const {
        const JVal* v = getCI(k);
        return (v && v->type == String) ? v->str : def;
    }
    int getInt(const std::string& k, int def = 0) const {
        const JVal* v = get(k);
        return (v && v->type == Number) ? static_cast<int>(v->i64) : def;
    }
    int getIntCI(const char* k, int def = 0) const {
        const JVal* v = getCI(k);
        return (v && v->type == Number) ? static_cast<int>(v->i64) : def;
    }
    long long getI64(const std::string& k, long long def = 0) const {
        const JVal* v = get(k);
        return (v && v->type == Number) ? v->i64 : def;
    }
    long long getI64FlexCI(const char* k, long long def = 0) const {
        const JVal* v = getCI(k);
        if (!v) return def;
        if (v->type == Number) return v->i64;
        if (v->type == String && !v->str.empty()) {
            char* end = nullptr;
            long long parsed = std::strtoll(v->str.c_str(), &end, 10);
            if (end != v->str.c_str() && *end == '\0') return parsed;
        }
        return def;
    }
    uint32_t getU32(const std::string& k, uint32_t def = 0) const {
        const JVal* v = get(k);
        return (v && v->type == Number) ? static_cast<uint32_t>(v->i64) : def;
    }
    bool getBool(const std::string& k, bool def = false) const {
        const JVal* v = get(k);
        return (v && v->type == Bool) ? v->b : def;
    }
    bool isNullOrMissing(const std::string& k) const {
        const JVal* v = get(k);
        return !v || v->type == Null;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}
    bool Parse(JVal& out) {
        SkipWs();
        return ParseVal(out, 0);
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void SkipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) ++pos_;
    }

    static void AppendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseHex4(uint32_t& out) {
        if (pos_ + 4 > s_.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= (c - '0');
            else if (c >= 'a' && c <= 'f') out |= (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= (c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool ParseString(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char e = s_[pos_++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t u1 = 0;
                    if (!ParseHex4(u1)) return false;
                    if (u1 >= 0xD800 && u1 <= 0xDBFF && pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                        pos_ += 2;
                        uint32_t u2 = 0;
                        if (!ParseHex4(u2)) return false;
                        uint32_t cp = 0x10000 + (((u1 - 0xD800) << 10) | (u2 - 0xDC00));
                        AppendUtf8(out, cp);
                    } else {
                        AppendUtf8(out, u1);
                    }
                    break;
                }
                default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    static constexpr int kMaxDepth = 16;

    bool ParseVal(JVal& out, int depth = 0) {
        if (depth > kMaxDepth) return false;
        SkipWs();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '"') {
            out.type = JVal::String;
            return ParseString(out.str);
        }
        if (c == '{') {
            ++pos_;
            out.type = JVal::Object;
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
            while (pos_ < s_.size()) {
                SkipWs();
                std::string key;
                if (!ParseString(key)) return false;
                SkipWs();
                if (pos_ >= s_.size() || s_[pos_] != ':') return false;
                ++pos_;
                JVal val;
                if (!ParseVal(val, depth + 1)) return false;
                out.obj[std::move(key)] = std::move(val);
                SkipWs();
                if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos_;
            out.type = JVal::Array;
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
            while (pos_ < s_.size()) {
                JVal val;
                if (!ParseVal(val, depth + 1)) return false;
                out.arr.push_back(std::move(val));
                SkipWs();
                if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
                return false;
            }
            return false;
        }
        if (s_.compare(pos_, 4, "true") == 0) { pos_ += 4; out.type = JVal::Bool; out.b = true; return true; }
        if (s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out.type = JVal::Bool; out.b = false; return true; }
        if (s_.compare(pos_, 4, "null") == 0) { pos_ += 4; out.type = JVal::Null; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = pos_;
            if (s_[pos_] == '-') ++pos_;
            while (pos_ < s_.size() && (s_[pos_] >= '0' && s_[pos_] <= '9')) ++pos_;
            bool isFloat = false;
            if (pos_ < s_.size() && s_[pos_] == '.') {
                isFloat = true;
                ++pos_;
                while (pos_ < s_.size() && (s_[pos_] >= '0' && s_[pos_] <= '9')) ++pos_;
            }
            if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
                isFloat = true;
                ++pos_;
                if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
                while (pos_ < s_.size() && (s_[pos_] >= '0' && s_[pos_] <= '9')) ++pos_;
            }
            std::string tok = s_.substr(start, pos_ - start);
            out.type = JVal::Number;
            out.num = std::strtod(tok.c_str(), nullptr);
            out.i64 = isFloat ? static_cast<long long>(out.num) : std::strtoll(tok.c_str(), nullptr, 10);
            return true;
        }
        return false;
    }
};

// --- WinHTTP helper with TLS SHA-256 Certificate Pinning ---
struct HttpResp {
    DWORD status = 0;
    std::vector<uint8_t> body;
    std::wstring err;
    bool truncated = false;
};

struct WinHttpPinContext {
    std::string expectedSha256;
    bool pinChecked = false;
    bool pinVerified = false;
    bool pinFailed = false;
    bool expiredCert = false;
    bool handleClosedInCallback = false;
    DWORD secureFailureFlags = 0;
    std::string actualSha256;
};

void CALLBACK WinHttpPinCallback(
    HINTERNET hInternet,
    DWORD_PTR dwContext,
    DWORD dwInternetStatus,
    LPVOID lpvStatusInformation,
    DWORD dwStatusInformationLength)
{
    auto* ctx = reinterpret_cast<WinHttpPinContext*>(dwContext);
    if (!ctx) return;

    if (dwInternetStatus == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE) {
        if (lpvStatusInformation && dwStatusInformationLength >= sizeof(DWORD)) {
            ctx->secureFailureFlags |= *reinterpret_cast<const DWORD*>(lpvStatusInformation);
        }
        return;
    }

    if (dwInternetStatus == WINHTTP_CALLBACK_STATUS_SENDING_REQUEST) {
        if (ctx->expectedSha256.empty() || ctx->pinChecked) {
            return;
        }
        ctx->pinChecked = true;

        PCCERT_CONTEXT pCert = nullptr;
        DWORD certSz = sizeof(pCert);
        bool matched = false;
        if (WinHttpQueryOption(hInternet, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &pCert, &certSz) && pCert) {
            bool timeValid = (pCert->pCertInfo && CertVerifyTimeValidity(nullptr, pCert->pCertInfo) == 0);
            if (!timeValid) {
                ctx->expiredCert = true;
            } else if (pCert->pbCertEncoded && pCert->cbCertEncoded > 0) {
                std::string actualHex;
                if (ComputeSha256Hex(pCert->pbCertEncoded, pCert->cbCertEncoded, actualHex)) {
                    ctx->actualSha256 = actualHex;
                    matched = ConstantTimeEqualsHex64(actualHex, ctx->expectedSha256);
                }
            }
            CertFreeCertificateContext(pCert);
        }

        if (matched) {
            ctx->pinVerified = true;
        } else {
            ctx->pinFailed = true;
            ctx->pinVerified = false;
            WinHttpSetStatusCallback(hInternet, nullptr, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0);
            ctx->handleClosedInCallback = true;
            WinHttpCloseHandle(hInternet);
        }
    }
}

HttpResp HttpRequest(
    const wchar_t* method,
    const std::wstring& path,
    const std::string& jsonBody,
    const std::string& shopToken,
    size_t maxRespBytes = 2 * 1024 * 1024,
    int connectTimeoutMs = 6000,
    int recvTimeoutMs = 10000)
{
    HttpResp res;
    std::wstring scheme, host, cfgErr;
    std::string expectedPin;
    INTERNET_PORT port = 8443;
    bool cfgRejected = false;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        scheme = g_shop.scheme;
        host = g_shop.host;
        port = g_shop.port;
        expectedPin = g_shop.expectedCertSha256;
        cfgRejected = g_shop.configRejected;
        cfgErr = g_shop.configError;
    }

    if (cfgRejected) {
        res.err = cfgErr.empty() ? nage::Tr(L"การตั้งค่าเซิร์ฟเวอร์ร้านค้าไม่ปลอดภัย", L"Insecure shop server configuration", L"商城服务器配置不安全") : cfgErr;
        return res;
    }
    if (_wcsicmp(scheme.c_str(), L"https") != 0 || host.empty()) {
        res.err = nage::Tr(L"ระบบรองรับเฉพาะการเชื่อมต่อแบบ HTTPS ที่ปลอดภัยเท่านั้น", L"Only secure HTTPS connections are supported", L"仅支持安全的 HTTPS 连接");
        return res;
    }

    HINTERNET hSess = WinHttpOpen(L"Nage9-InGameShop/3.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) { res.err = nage::Tr(L"เปิด WinHTTP ไม่สำเร็จ", L"Failed to initialize WinHTTP", L"初始化 WinHTTP 失败"); return res; }
    WinHttpSetTimeouts(hSess, 5000, connectTimeoutMs, 8000, recvTimeoutMs);

    DWORD tlsProtos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    DWORD tls12_13 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(hSess, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls12_13, sizeof(tls12_13))) {
        WinHttpSetOption(hSess, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsProtos, sizeof(tlsProtos));
    }
#else
    WinHttpSetOption(hSess, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsProtos, sizeof(tlsProtos));
#endif

    HINTERNET hConn = WinHttpConnect(hSess, host.c_str(), port, 0);
    if (!hConn) {
        WinHttpCloseHandle(hSess);
        res.err = nage::Tr(L"เชื่อมต่อเซิร์ฟเวอร์ร้านค้าไม่ได้", L"Cannot connect to shop server", L"无法连接商城服务器");
        return res;
    }

    HINTERNET hReq = WinHttpOpenRequest(hConn, method, path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hReq) {
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        res.err = nage::Tr(L"สร้างคำขอร้านค้าไม่ได้", L"Failed to create shop request", L"创建商城请求失败");
        return res;
    }

    DWORD redirPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirPolicy, sizeof(redirPolicy));

    WinHttpPinContext pinCtx;
    pinCtx.expectedSha256 = expectedPin;
    DWORD_PTR ctxVal = reinterpret_cast<DWORD_PTR>(&pinCtx);
    WinHttpSetOption(hReq, WINHTTP_OPTION_CONTEXT_VALUE, &ctxVal, sizeof(ctxVal));

    WINHTTP_STATUS_CALLBACK prevCb = WinHttpSetStatusCallback(
        hReq,
        WinHttpPinCallback,
        WINHTTP_CALLBACK_FLAG_SEND_REQUEST | WINHTTP_CALLBACK_FLAG_SECURE_FAILURE,
        0);
    if (prevCb == WINHTTP_INVALID_STATUS_CALLBACK) {
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        res.err = nage::Tr(L"ตั้งค่าการตรวจสอบใบรับรอง TLS ไม่สำเร็จ", L"Failed to configure TLS certificate check", L"配置 TLS 证书校验失败");
        return res;
    }

    if (!expectedPin.empty()) {
        DWORD secFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA;
        if (IsIpLiteralHost(host)) {
            secFlags |= SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
        }
        WinHttpSetOption(hReq, WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));
    }

    std::wstring hdrs;
    if (!jsonBody.empty()) hdrs += L"Content-Type: application/json; charset=utf-8\r\n";
    if (!shopToken.empty()) {
        std::string cleanTok = SanitizeHeaderValue(shopToken);
        if (!cleanTok.empty()) {
            hdrs += L"X-Shop-Token: " + Utf8ToWide(cleanTok) + L"\r\n";
        }
        SecureWipeString(cleanTok);
    }

    BOOL ok = WinHttpSendRequest(
        hReq,
        hdrs.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdrs.c_str(),
        hdrs.empty() ? 0 : static_cast<DWORD>(hdrs.size()),
        jsonBody.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(jsonBody.data()),
        static_cast<DWORD>(jsonBody.size()),
        static_cast<DWORD>(jsonBody.size()),
        ctxVal);
    DWORD sendErr = ok ? 0 : GetLastError();

    if (ok && !expectedPin.empty() && !pinCtx.pinVerified) {
        ok = FALSE;
        pinCtx.pinFailed = true;
    }

    if (ok && !pinCtx.handleClosedInCallback && WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD st = 0, stSz = sizeof(st);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &st, &stSz, WINHTTP_NO_HEADER_INDEX);
        res.status = st;

        constexpr size_t kMaxRespBytes = 2 * 1024 * 1024;
        const size_t capBytes = (maxRespBytes > 0 && maxRespBytes <= kMaxRespBytes) ? maxRespBytes : kMaxRespBytes;

        for (;;) {
            if (g_shop.shuttingDown.load()) break;
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
            if (res.body.size() >= capBytes || avail > capBytes - res.body.size()) {
                res.truncated = true;
                break;
            }
            size_t oldSz = res.body.size();
            res.body.resize(oldSz + avail);
            DWORD read = 0;
            if (!WinHttpReadData(hReq, res.body.data() + oldSz, avail, &read) || read == 0) {
                res.body.resize(oldSz);
                break;
            }
            res.body.resize(oldSz + read);
        }
    } else if (pinCtx.pinFailed) {
        if (pinCtx.expiredCert) {
            BotLog("SECURITY: TLS server certificate expired or not yet valid; connection aborted.");
            res.err = nage::Tr(L"ใบรับรองความปลอดภัยของเซิร์ฟเวอร์หมดอายุ ปฏิเสธการเชื่อมต่อ", L"Server SSL certificate expired; connection refused", L"服务器安全证书已过期，拒绝连接");
        } else {
            BotLog("SECURITY: TLS certificate SHA-256 pin mismatch! expected=%.12s... actual=%.12s...",
                pinCtx.expectedSha256.c_str(),
                pinCtx.actualSha256.empty() ? "(none)" : pinCtx.actualSha256.c_str());
            res.err = nage::Tr(L"ใบรับรองความปลอดภัย (TLS Pin) ของเซิร์ฟเวอร์ไม่ตรงกับที่กำหนด ปฏิเสธการเชื่อมต่อ", L"Server TLS certificate pin mismatch; connection refused", L"服务器 TLS 证书指纹不匹配，拒绝连接");
        }
    } else if (expectedPin.empty() && (sendErr == ERROR_WINHTTP_SECURE_FAILURE || pinCtx.secureFailureFlags != 0)) {
        res.err = nage::Tr(L"ไม่พบ CertificateSha256 ที่ฝังในระบบสำหรับใบรับรองเซิร์ฟเวอร์แบบ Self-Signed", L"Missing embedded CertificateSha256 for self-signed server", L"未找到用于自签名服务器证书的内置 CertificateSha256");
    } else if (sendErr == ERROR_WINHTTP_SECURE_FAILURE || pinCtx.secureFailureFlags != 0) {
        res.err = nage::Tr(L"การตรวจสอบใบรับรองความปลอดภัย HTTPS/TLS ไม่ผ่าน", L"HTTPS/TLS certificate verification failed", L"HTTPS/TLS 安全证书校验失败");
    } else {
        res.err = nage::Tr(L"ไม่สามารถติดต่อเซิร์ฟเวอร์ร้านค้า (ตรวจสอบว่าเปิดเว็บเซิร์ฟเวอร์แล้ว)", L"Cannot reach shop server (ensure web server is running)", L"无法联系商城服务器（请确认网页服务器已启动）");
    }

    SecureWipeWideString(hdrs);

    if (!pinCtx.handleClosedInCallback) {
        WinHttpSetStatusCallback(hReq, nullptr, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0);
        WinHttpCloseHandle(hReq);
    }
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);
    return res;
}

// --- GDI helpers ---
void FillVertGrad(HDC hdc, const RECT& rc, COLORREF c1, COLORREF c2) {
    int h = rc.bottom - rc.top;
    if (h <= 0) return;
    int r1 = GetRValue(c1), g1 = GetGValue(c1), b1 = GetBValue(c1);
    int r2 = GetRValue(c2), g2 = GetGValue(c2), b2 = GetBValue(c2);
    for (int y = 0; y < h; ++y) {
        HBRUSH br = CreateSolidBrush(RGB(
            r1 + (r2 - r1) * y / h,
            g1 + (g2 - g1) * y / h,
            b1 + (b2 - b1) * y / h));
        RECT line = { rc.left, rc.top + y, rc.right, rc.top + y + 1 };
        FillRect(hdc, &line, br);
        DeleteObject(br);
    }
}

void DrawBorderRect(HDC hdc, const RECT& rc, COLORREF col) {
    HBRUSH br = CreateSolidBrush(col);
    FrameRect(hdc, &rc, br);
    DeleteObject(br);
}

void Draw3DBevel(HDC hdc, const RECT& rc, COLORREF tl, COLORREF br) {
    HPEN p1 = CreatePen(PS_SOLID, 1, tl);
    HPEN p2 = CreatePen(PS_SOLID, 1, br);
    HPEN old = static_cast<HPEN>(SelectObject(hdc, p1));
    MoveToEx(hdc, rc.left, rc.bottom - 1, nullptr);
    LineTo(hdc, rc.left, rc.top);
    LineTo(hdc, rc.right, rc.top);
    SelectObject(hdc, p2);
    MoveToEx(hdc, rc.right - 1, rc.top + 1, nullptr);
    LineTo(hdc, rc.right - 1, rc.bottom - 1);
    LineTo(hdc, rc.left, rc.bottom - 1);
    SelectObject(hdc, old);
    DeleteObject(p1);
    DeleteObject(p2);
}

void DrawBrassRivet(HDC hdc, int cx, int cy) {
    // 90s Classic 3D metallic brass corner rivet
    HBRUSH body = CreateSolidBrush(RGB(184, 156, 86));
    HPEN ring = CreatePen(PS_SOLID, 1, RGB(42, 34, 18));
    HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, body));
    HPEN oldPen = static_cast<HPEN>(SelectObject(hdc, ring));
    Ellipse(hdc, cx - 3, cy - 3, cx + 3, cy + 3);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(body);
    DeleteObject(ring);
    SetPixelV(hdc, cx - 1, cy - 1, RGB(246, 228, 168));
}

void DrawButton(HDC hdc, const RECT& rc, const wchar_t* txt, HFONT font, COLORREF t, COLORREF b, COLORREF rim, COLORREF fg, bool pressed = false) {
    FillVertGrad(hdc, rc, pressed ? b : t, pressed ? t : b);
    RECT inner = { rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1 };
    COLORREF hiCol = RGB(
        std::min(255, GetRValue(t) + 28),
        std::min(255, GetGValue(t) + 28),
        std::min(255, GetBValue(t) + 24));
    COLORREF shCol = RGB(
        std::max(0, GetRValue(b) - 24),
        std::max(0, GetGValue(b) - 24),
        std::max(0, GetBValue(b) - 20));
    Draw3DBevel(hdc, inner, pressed ? shCol : hiCol, pressed ? hiCol : shCol);
    DrawBorderRect(hdc, rc, COL_BORDER_DARK);
    if (rim != COL_BORDER_DARK) {
        DrawBorderRect(hdc, inner, rim);
    }
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, font));
    RECT tr = rc;
    if (pressed) OffsetRect(&tr, 1, 1);
    DrawTextW(hdc, txt, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldF);
}

struct LocalizedLabel {
    const wchar_t* th;
    const wchar_t* en;
    const wchar_t* zh;
};

const LocalizedLabel kCatLabels[TAB_COUNT] = {
    { L"ทั้งหมด", L"All", L"全部" },
    { L"แฟชั่นเซ็ต", L"Fashion Set", L"时装套装" },
    { L"เครื่องประดับ", L"Accessories", L"饰品" },
    { L"พาหนะ", L"Vehicles", L"载具" },
    { L"ช่วยเล่น", L"Utility", L"辅助" },
    { L"ของแรร์", L"Rare", L"稀有" },
    { L"แลก OP", L"OP Shop", L"OP 兑换" },
    { L"CRAFT", L"CRAFT", L"合成" },
    { L"VIP", L"VIP", L"VIP" },
    { L"ภารกิจ", L"Missions", L"任务" },
    { L"รางวัล", L"Rewards", L"奖励" },
    { L"บอส", L"Bosses", L"Boss" },
    { L"OFFICE / กู้ของ", L"OFFICE / Recover", L"仓库 / 找回" },
    { L"MAIL", L"MAIL", L"邮件" },
    { L"เติมเงิน QR", L"Top-up QR", L"扫码充值" }
};
const char* kCatKeys[TAB_COUNT] = {
    "all", "fashion_set", "fashion_head", "vehicle", "utility",
    "rare", "online_shop", "craft", "vip", "missions",
    "rewards", "boss", "office", "inbox", "topup_qr"
};
const LocalizedLabel kCraftCatLabels[6] = {
    { L"ทั้งหมด", L"All", L"全部" },
    { L"Weapon", L"Weapon", L"武器" },
    { L"Costume", L"Costume", L"时装" },
    { L"Vehicle", L"Vehicle", L"载具" },
    { L"Rare", L"Rare", L"稀有" },
    { L"Etc", L"Etc", L"其他" }
};
const char* kCraftCatKeys[6] = {
    "all", "weapon", "costume", "vehicle", "rare", "etc"
};
const int kTopupPresets[9] = { 50, 100, 150, 300, 500, 1000, 3000, 4000, 6000 };

RECT GetTabRect(int idx) {
    int gap = (idx >= 12) ? 20 : ((idx >= 7) ? 10 : 0);
    int y = 74 + idx * 29 + gap;
    return { RAIL_X + 4, y, RAIL_X + RAIL_W - 4, y + 26 };
}

RECT GetContentArea() {
    return { RAIL_X + RAIL_W + 6, 70, SHOP_W - 14, SHOP_H - 34 };
}

RECT GetSidebarItemRect(int idx) {
    // idx 0 = collapse toggle, 1..8 = AUTO..RECOVER
    if (idx == 0) return { 4, 4, SIDEBAR_W - 4, 22 };
    int y = 26 + (idx - 1) * 34;
    return { 4, y, SIDEBAR_W - 4, y + 31 };
}

RECT GetHeaderSHeroRect()   { return { SHOP_W - 360, 37, SHOP_W - 276, 62 }; }
RECT GetHeaderTopupRect()   { return { SHOP_W - 270, 37, SHOP_W - 194, 62 }; }
RECT GetHeaderRefreshRect() { return { SHOP_W - 188, 37, SHOP_W - 122, 62 }; }
RECT GetHeaderAuthRect()    { return { SHOP_W - 116, 37, SHOP_W - 18, 62 }; }
RECT GetCloseBtnRect()      { return { SHOP_W - 36, 9, SHOP_W - 14, 27 }; }

RECT GetInboxPullBtnRect() {
    RECT area = GetContentArea();
    return { area.right - 162, area.top + 6, area.right - 16, area.top + 34 };
}
RECT GetRewardsCheckinBtnRect() {
    RECT area = GetContentArea();
    return { area.right - 174, area.top + 50, area.right - 24, area.top + 82 };
}

// Topup QR rects relative to ContentArea (548px wide)
RECT GetTopupPresetRect(int idx) {
    RECT area = GetContentArea();
    int col = idx % 3;
    int row = idx / 3;
    int x = area.left + 16 + col * 82;
    int y = area.top + 78 + row * 40;
    return { x, y, x + 76, y + 34 };
}
RECT GetTopupCreateBtnRect() {
    RECT area = GetContentArea();
    return { area.left + 16, area.top + 264, area.left + 256, area.top + 298 };
}
RECT GetTopupRefreshBtnRect() {
    RECT area = GetContentArea();
    return { area.left + 16, area.top + 304, area.left + 256, area.top + 330 };
}
RECT GetTopupConfirmBtnRect() {
    RECT area = GetContentArea();
    return { area.left + 286, area.top + 304, area.right - 18, area.top + 338 };
}
RECT GetTopupCancelBtnRect() {
    RECT area = GetContentArea();
    return { area.left + 286, area.top + 344, area.right - 18, area.top + 370 };
}
RECT GetTopupLoginBtnRect() {
    RECT area = GetContentArea();
    int cx = (area.left + area.right) / 2;
    return { cx - 90, area.top + 220, cx + 90, area.top + 256 };
}

std::wstring FormatCountdownHMS(int sec) {
    if (sec < 0) return L"--:--:--";
    int h = sec / 3600;
    int m = (sec % 3600) / 60;
    int s = sec % 60;
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%02d:%02d:%02d", h, m, s);
    return buf;
}

std::wstring FormatCountdownMMSS(int sec) {
    if (sec <= 0) return L"00:00";
    int m = sec / 60;
    int s = sec % 60;
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%02d:%02d", m, s);
    return buf;
}

std::unique_ptr<Gdiplus::Bitmap> DecodeBase64ImageToBitmap(const std::string& rawB64) {
    if (rawB64.empty()) return nullptr;
    std::string b64 = rawB64;
    auto comma = b64.find(',');
    if (comma != std::string::npos && b64.rfind("data:", 0) == 0) {
        b64.erase(0, comma + 1);
    }
    if (b64.empty() || b64.size() > 700 * 1024) return nullptr;

    DWORD outLen = 0;
    if (!CryptStringToBinaryA(b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, nullptr, &outLen, nullptr, nullptr)) {
        return nullptr;
    }
    if (outLen < 16 || outLen > 512 * 1024) return nullptr;

    std::vector<uint8_t> bytes(outLen);
    if (!CryptStringToBinaryA(b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, bytes.data(), &outLen, nullptr, nullptr)) {
        return nullptr;
    }
    bytes.resize(outLen);

    bool isPng = (bytes.size() >= 8 && bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47);
    bool isJpg = (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF);
    bool isGif = (bytes.size() >= 6 && bytes[0] == 0x47 && bytes[1] == 0x49 && bytes[2] == 0x46);
    if (!isPng && !isJpg && !isGif) return nullptr;

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!hMem) return nullptr;
    void* ptr = GlobalLock(hMem);
    if (!ptr) { GlobalFree(hMem); return nullptr; }
    std::memcpy(ptr, bytes.data(), bytes.size());
    GlobalUnlock(hMem);

    IStream* strm = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hMem, TRUE, &strm)) || !strm) {
        GlobalFree(hMem);
        return nullptr;
    }
    std::unique_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromStream(strm));
    strm->Release();
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;

    UINT bw = bmp->GetWidth();
    UINT bh = bmp->GetHeight();
    if (bw == 0 || bw > 1024 || bh == 0 || bh > 1024) return nullptr;

    std::unique_ptr<Gdiplus::Bitmap> copy(bmp->Clone(0, 0, bw, bh, PixelFormat32bppPARGB));
    if (!copy || copy->GetLastStatus() != Gdiplus::Ok) return nullptr;
    return copy;
}

std::vector<MileageClaimItem> ParseMileageRows(const JVal* arr) {
    std::vector<MileageClaimItem> out;
    if (!arr || arr->type != JVal::Array) return out;
    for (const auto& r : arr->arr) {
        MileageClaimItem it;
        it.idx = static_cast<uint32_t>(r.getInt("idx", 0));
        it.itemId = static_cast<uint16_t>(r.getInt("itemId", 0));
        const JVal* bx = r.get("isBox");
        it.isBox = (bx && bx->type == JVal::Bool) ? bx->b : (it.itemId >= 42501 && it.itemId <= 42507);
        if (it.idx > 0 && it.itemId > 0) out.push_back(it);
    }
    return out;
}

void ParseBossesInto(const JVal* arr) {
    if (!arr || arr->type != JVal::Array) return;
    g_shop.bosses.clear();
    for (const auto& b : arr->arr) {
        ShopBossEntry be;
        be.bossId = b.getInt("bossId", 0);
        be.bossName = Utf8ToWide(b.getStr("bossName"));
        be.mapName = Utf8ToWide(b.getStr("mapName"));
        be.spawnTimesCsv = Utf8ToWide(b.getStr("spawnTimesCsv"));
        be.note = Utf8ToWide(b.getStr("note"));
        be.nextSpawnThai = Utf8ToWide(b.getStr("nextSpawnThai", "-"));
        be.secondsUntilNext = b.getInt("secondsUntilNext", -1);
        shop_i18n::TranslateBossSchedule(be.bossId, be.bossName, be.mapName, be.note);
        if (be.bossId > 0) g_shop.bosses.push_back(std::move(be));
    }
}

void ParseCraftRecipesInto(const JVal* arr, std::vector<int>& iconsOut) {
    if (!arr || arr->type != JVal::Array) return;
    g_shop.craftRecipes.clear();
    for (const auto& it : arr->arr) {
        ShopCraftRecipe cr;
        cr.recipeId = it.getInt("recipeId", 0);
        cr.category = it.getStr("category", "etc");
        cr.title = Utf8ToWide(it.getStr("title"));
        cr.description = Utf8ToWide(it.getStr("description"));
        shop_i18n::TranslateCraftRecipe(cr.recipeId, cr.title, cr.description);
        cr.resultItemId = it.getInt("resultItemId", 0);
        cr.resultCount = std::max(1, it.getInt("resultCount", 1));
        cr.costPoints = it.getInt("costPoints", 0);
        cr.costOnlinePoints = it.getInt("costOnlinePoints", 0);
        cr.costEventPoints = it.getInt("costEventPoints", 0);
        cr.successRatePct = std::max(1, std::min(100, it.getInt("successRatePct", 100)));
        cr.keepMaterialsOnFail = it.getBool("keepMaterialsOnFail", false);
        if (const JVal* mats = it.get("materials"); mats && mats->type == JVal::Array) {
            for (const auto& m : mats->arr) {
                ShopBundleEntry be;
                be.itemId = m.getInt("itemId", 0);
                be.count = std::max(1, m.getInt("count", 1));
                be.label = Utf8ToWide(m.getStr("label"));
                if (be.label.empty()) be.label = Utf8ToWide(m.getStr("name"));
                shop_i18n::TranslateMaterialLabel(be.label);
                if (be.itemId > 0) cr.materials.push_back(std::move(be));
            }
        }
        if (cr.resultItemId > 0) iconsOut.push_back(cr.resultItemId);
        if (cr.recipeId > 0) g_shop.craftRecipes.push_back(std::move(cr));
    }
}

void ParseVipPackagesInto(const JVal* arr) {
    if (!arr || arr->type != JVal::Array) return;
    g_shop.vipPackages.clear();
    for (const auto& it : arr->arr) {
        ShopVipPackage vp;
        vp.packageId = it.getInt("packageId", 0);
        vp.title = Utf8ToWide(it.getStr("title"));
        vp.description = Utf8ToWide(it.getStr("description"));
        shop_i18n::TranslateVipPackage(vp.packageId, vp.title, vp.description);
        vp.durationDays = it.getInt("durationDays", 7);
        vp.pricePoints = it.getInt("pricePoints", 0);
        vp.mallDiscountPct = it.getInt("mallDiscountPct", 0);
        vp.onlineMultiplier = std::max(1, it.getInt("onlineMultiplier", 1));
        vp.checkinBonusOp = it.getInt("checkinBonusOp", 0);
        vp.checkinBonusEp = it.getInt("checkinBonusEp", 0);
        if (vp.packageId > 0) g_shop.vipPackages.push_back(std::move(vp));
    }
}

void ParseMissionsInto(const JVal* arr) {
    if (!arr || arr->type != JVal::Array) return;
    g_shop.missions.clear();
    for (const auto& it : arr->arr) {
        ShopMissionEntry me;
        me.missionId = it.getInt("missionId", 0);
        me.periodType = it.getStr("periodType", "daily");
        me.missionType = it.getStr("missionType", "online_minutes");
        me.targetValue = std::max(1, it.getInt("targetValue", 1));
        me.progress = it.getInt("progress", 0);
        me.title = Utf8ToWide(it.getStr("title"));
        me.description = Utf8ToWide(it.getStr("description"));
        shop_i18n::TranslateMission(me.missionId, me.title, me.description);
        me.rewardPoints = it.getInt("rewardPoints", 0);
        me.rewardOnlinePoints = it.getInt("rewardOnlinePoints", 0);
        me.rewardEventPoints = it.getInt("rewardEventPoints", 0);
        me.claimed = it.getBool("claimed", false);
        me.eligible = it.getBool("eligible", false);
        if (me.missionId > 0) g_shop.missions.push_back(std::move(me));
    }
}

void ParsePlayerStateInto(const JVal& st, std::vector<int>& iconsOut) {
    g_shop.loginId = Utf8ToWide(st.getStr("loginId"));
    g_shop.pointsBalance = st.getInt("pointsBalance", 0);
    g_shop.onlinePoints = st.getInt("onlinePoints", g_shop.onlinePoints);
    g_shop.eventPoints = st.getInt("eventPoints", g_shop.eventPoints);
    g_shop.isVip = st.getBool("isVip", false);
    g_shop.vipExpiresUtc = Utf8ToWide(st.getStr("vipExpiresUtc"));
    g_shop.vipDaysRemaining = st.getInt("vipDaysRemaining", 0);
    g_shop.vipDiscountPct = st.getInt("vipDiscountPct", 0);
    g_shop.vipOnlineMultiplier = std::max(1, st.getInt("vipOnlineMultiplier", 1));
    g_shop.vipCheckinBonusOp = st.getInt("vipCheckinBonusOp", 0);
    g_shop.vipCheckinBonusEp = st.getInt("vipCheckinBonusEp", 0);

    g_shop.dailyCheckinStreak = st.getInt("dailyCheckinStreak", g_shop.dailyCheckinStreak);
    g_shop.checkedInToday = st.getBool("checkedInToday", g_shop.checkedInToday);
    g_shop.dailyCheckinOnlinePoints = st.getInt("dailyCheckinOnlinePoints", g_shop.dailyCheckinOnlinePoints);
    g_shop.onlinePointsPerPulse = std::max(1, st.getInt("onlinePointsPerPulse", g_shop.onlinePointsPerPulse));
    g_shop.onlinePulseMinutes = std::max(1, st.getInt("onlinePulseMinutes", g_shop.onlinePulseMinutes));
    std::wstring disc = Utf8ToWide(st.getStr("discordUrl"));
    if (!disc.empty()) g_shop.discordUrl = std::move(disc);
    g_shop.totalTopupBaht = st.getInt("totalTopupBaht", 0);
    g_shop.seasonTopupBaht = st.getInt("seasonTopupBaht", g_shop.seasonTopupBaht);
    g_shop.pointsPerBaht = std::max(1, st.getInt("pointsPerBaht", g_shop.pointsPerBaht > 0 ? g_shop.pointsPerBaht : 10));
    g_shop.minTopupBaht = std::max(1, st.getInt("minTopupBaht", g_shop.minTopupBaht > 0 ? g_shop.minTopupBaht : 50));
    g_shop.tmwEnabled = st.getBool("tmwEnabled", true);
    g_shop.tmwDummyMode = st.getBool("tmwDummyMode", false);
    std::wstring ppName = Utf8ToWide(st.getStr("promptPayName"));
    std::wstring ppNo = Utf8ToWide(st.getStr("promptPayNo"));
    if (!ppName.empty()) g_shop.promptPayName = std::move(ppName);
    if (!ppNo.empty()) g_shop.promptPayNo = std::move(ppNo);

    g_shop.characters.clear();
    if (const JVal* chars = st.get("characters"); chars && chars->type == JVal::Array) {
        for (const auto& c : chars->arr) {
            ShopCharEntry ce;
            ce.charPropId = c.getInt("charPropId", 0);
            ce.charName = Utf8ToWide(c.getStr("charName"));
            ce.lv = c.getInt("lv", 1);
            ce.hero = c.getInt("hero", 0);
            ce.pendingSHero = c.getBool("pendingSHero", false);
            ce.sheroNote = Utf8ToWide(c.getStr("sheroNote"));
            if (ce.charPropId > 0) g_shop.characters.push_back(std::move(ce));
        }
    }

    g_shop.inbox.clear();
    if (const JVal* inb = st.get("inbox"); inb && inb->type == JVal::Array) {
        for (const auto& it : inb->arr) {
            ShopInboxEntry ie;
            ie.inboxId = it.getI64("inboxId", 0);
            ie.title = Utf8ToWide(it.getStr("title"));
            shop_i18n::TranslateInboxTitle(ie.title);
            ie.status = it.getStr("status", "pending");
            ie.targetCharName = Utf8ToWide(it.getStr("targetCharName"));
            ie.primaryItemId = it.getInt("primaryItemId", 0);
            if (ie.primaryItemId > 0) iconsOut.push_back(ie.primaryItemId);
            if (ie.inboxId > 0) g_shop.inbox.push_back(std::move(ie));
        }
    }

    if (const JVal* lrs = st.get("levelRewards"); lrs && lrs->type == JVal::Array) {
        g_shop.levelRewards.clear();
        for (const auto& it : lrs->arr) {
            ShopLevelRewardEntry e;
            e.rewardId = it.getInt("rewardId", 0);
            e.requiredLevel = it.getInt("requiredLevel", 1);
            e.title = Utf8ToWide(it.getStr("title"));
            e.description = Utf8ToWide(it.getStr("description"));
            shop_i18n::TranslateLevelReward(e.rewardId, e.title, e.description);
            e.bonusPoints = it.getInt("bonusPoints", 0);
            e.bonusOnlinePoints = it.getInt("bonusOnlinePoints", 0);
            e.claimed = it.getBool("claimed", false);
            e.eligible = it.getBool("eligible", false);
            e.primaryItemId = it.getInt("primaryItemId", 0);
            if (e.rewardId > 0) g_shop.levelRewards.push_back(std::move(e));
        }
    }

    if (const JVal* trs = st.get("tiers"); trs && trs->type == JVal::Array) {
        g_shop.tiers.clear();
        for (const auto& it : trs->arr) {
            ShopTopupTierEntry e;
            e.tierId = it.getInt("tierId", 0);
            e.title = Utf8ToWide(it.getStr("title"));
            e.description = Utf8ToWide(it.getStr("description"));
            shop_i18n::TranslateTopupTier(e.tierId, e.title, e.description);
            e.thresholdBaht = it.getInt("thresholdBaht", 0);
            e.bonusPoints = it.getInt("bonusPoints", 0);
            e.claimed = it.getBool("claimed", false);
            e.eligible = it.getBool("eligible", false);
            e.primaryItemId = it.getInt("primaryItemId", 0);
            if (e.tierId > 0) g_shop.tiers.push_back(std::move(e));
        }
    }

    ParseVipPackagesInto(st.get("vipPackages"));
    ParseCraftRecipesInto(st.get("craftRecipes"), iconsOut);
    ParseMissionsInto(st.get("missions"));
    ParseBossesInto(st.get("bosses"));
}

int ComputeEffectiveMallPrice(const ShopMallItem& m, bool isVip, int vipDiscountPct) {
    if (isVip && m.currencyType == "points" && vipDiscountPct > 0 && m.pricePoints > 0) {
        int disc = static_cast<int>(std::floor(static_cast<double>(m.pricePoints) * (100 - vipDiscountPct) / 100.0));
        return std::max(1, disc);
    }
    return m.pricePoints;
}

void PostShopRefresh(HWND hwnd) {
    if (hwnd && IsWindow(hwnd) && !g_shop.shuttingDown.load()) {
        PostMessageW(hwnd, WM_SHOP_DATA_READY, 0, 0);
    }
}

} // namespace

ShopUI& GetShopUI() {
    static ShopUI instance;
    return instance;
}

bool ShopUI::Init(HWND gameHwnd) {
    if (initialized_) return true;
    gameHwnd_ = gameHwnd;
    g_shop.shuttingDown.store(false);

    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&gdipToken_, &gsi, nullptr);

    const ClientLang lang = GetClientLang();
    const DWORD uiCharset = (lang == ClientLang::Zh) ? GB2312_CHARSET : (lang == ClientLang::En ? ANSI_CHARSET : THAI_CHARSET);
    const wchar_t* uiFace = (lang == ClientLang::Zh) ? L"Microsoft YaHei UI" : L"Tahoma";
    fontMain_  = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, uiCharset, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, uiFace);
    fontBold_  = CreateFontW(-13, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, uiCharset, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, uiFace);
    fontSmall_ = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, uiCharset, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, uiFace);
    fontTitle_ = CreateFontW(-14, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, uiCharset, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, uiFace);
    brushEdit_ = CreateSolidBrush(COL_BG_EDIT);

    LoadServerBaseUrl();
    CreateShopWindow();
    CreateShopBtnWindow();
    CreateInvTabWindow();
    CreateLoginControls();

    {
        std::lock_guard<std::mutex> lk(iconQueueMtx_);
        iconQueue_.clear();
        iconWorkerStop_ = false;
    }
    iconWorker_ = std::thread(&ShopUI::IconWorkerLoop, this);

    StartFetchMaps();

    initialized_ = true;
    return true;
}

void ShopUI::RequestShutdown() {
    g_shop.shuttingDown.store(true, std::memory_order_release);
}

void ShopUI::Shutdown() {
    if (!initialized_) return;
    g_shop.shuttingDown.store(true);

    {
        std::lock_guard<std::mutex> lk(iconQueueMtx_);
        iconWorkerStop_ = true;
        iconQueue_.clear();
    }
    iconQueueCv_.notify_all();
    if (iconWorker_.joinable()) {
        iconWorker_.join();
    }

    RestoreCursor();
    if (invTabHwnd_ && IsWindow(invTabHwnd_)) {
        DestroyWindow(invTabHwnd_);
        invTabHwnd_ = nullptr;
    }
    if (shopBtnHwnd_ && IsWindow(shopBtnHwnd_)) {
        DestroyWindow(shopBtnHwnd_);
        shopBtnHwnd_ = nullptr;
    }
    if (shopHwnd_ && IsWindow(shopHwnd_)) {
        DestroyWindow(shopHwnd_);
        shopHwnd_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.iconBitmaps.clear();
        g_shop.iconRequested.clear();
        g_shop.qrBitmap.reset();
        SecureWipeString(g_shop.sessionToken);
    }
    if (fontMain_) { DeleteObject(fontMain_); fontMain_ = nullptr; }
    if (fontBold_) { DeleteObject(fontBold_); fontBold_ = nullptr; }
    if (fontSmall_) { DeleteObject(fontSmall_); fontSmall_ = nullptr; }
    if (fontTitle_) { DeleteObject(fontTitle_); fontTitle_ = nullptr; }
    if (brushEdit_) { DeleteObject(brushEdit_); brushEdit_ = nullptr; }
    if (gdipToken_) { Gdiplus::GdiplusShutdown(gdipToken_); gdipToken_ = 0; }
    initialized_ = false;
}

void ShopUI::LoadServerBaseUrl() {
    // Production config is compiled directly into ijl11.dll (zero external .json files).
    std::string normPin;
    bool pinValid = NormalizeCertSha256(kEmbeddedCertSha256, normPin);

    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.scheme = L"https";
        g_shop.host = kEmbeddedShopHost;
        g_shop.port = kEmbeddedShopPort;
        g_shop.configRejected = false;
        g_shop.configError.clear();
        if (!pinValid) {
            g_shop.expectedCertSha256.clear();
            g_shop.configRejected = true;
            g_shop.configError = nage::Tr(L"ค่า CertificateSha256 ที่ฝังในระบบไม่ถูกต้อง", L"Invalid embedded CertificateSha256 value", L"内置的 CertificateSha256 值无效");
            BotLog("SECURITY: Invalid embedded CertificateSha256");
        } else {
            g_shop.expectedCertSha256 = normPin;
        }
    }
}

void ShopUI::CreateShopWindow() {
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ShopWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"Nage9InGameShopWnd";
        RegisterClassExW(&wc);
        reg = true;
    }

    int px = 160, py = 90;
    if (gameHwnd_ && IsWindow(gameHwnd_)) {
        auto& cfg = GetBotEngine().config;
        RECT gr = {};
        GetWindowRect(gameHwnd_, &gr);
        if (cfg.shopPosSaved) {
            px = gr.left + cfg.shopOffsetX;
            py = gr.top + cfg.shopOffsetY;
        } else {
            px = gr.left + ((gr.right - gr.left) - SHOP_W) / 2;
            py = gr.top + ((gr.bottom - gr.top) - SHOP_H) / 2;
        }
    }
    ClampToVirtualScreen(px, py);

    shopHwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        L"Nage9InGameShopWnd",
        L"N-Station • N-age 9.0 Shop",
        WS_POPUP | WS_CLIPCHILDREN,
        px, py, SHOP_W, SHOP_H,
        gameHwnd_, nullptr, GetModuleHandleW(nullptr), this);
}

void ShopUI::CreateShopBtnWindow() {
    static bool regBtn = false;
    if (!regBtn) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = ShopBtnWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
        wc.lpszClassName = L"Nage9ShopHudBtnWnd";
        RegisterClassExW(&wc);
        regBtn = true;
    }
    shopBtnHwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        L"Nage9ShopHudBtnWnd",
        L"N-Age Quick Sidebar",
        WS_POPUP,
        0, 0, SIDEBAR_W, SIDEBAR_H_OPEN,
        gameHwnd_, nullptr, GetModuleHandleW(nullptr), this);
    if (shopBtnHwnd_) {
        SetLayeredWindowAttributes(shopBtnHwnd_, 0, 226, LWA_ALPHA);
    }
}

void ShopUI::CreateInvTabWindow() {
    static bool regTab = false;
    if (!regTab) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = InvTabWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
        wc.lpszClassName = L"Nage9InvShopTabWnd";
        RegisterClassExW(&wc);
        regTab = true;
    }
    invTabHwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"Nage9InvShopTabWnd",
        L"N-Age Inv Shop Tab",
        WS_POPUP,
        0, 0, INV_TAB_W, invTabHeight_,
        gameHwnd_, nullptr, GetModuleHandleW(nullptr), this);
}

void ShopUI::UpdateShopBtnPosition() {
    if (!initialized_ || !shopBtnHwnd_ || !gameHwnd_ || !IsWindow(gameHwnd_)) return;
    bool show = IsInWorld() && IsWindowVisible(gameHwnd_) && !IsIconic(gameHwnd_);
    if (!show) {
        if (IsWindowVisible(shopBtnHwnd_)) ShowWindow(shopBtnHwnd_, SW_HIDE);
        return;
    }
    auto& cfg = GetBotEngine().config;
    if (!sidebarLoadedCfg_) {
        sidebarCollapsed_ = cfg.sidebarCollapsed;
        if (cfg.sidebarPosSaved && cfg.sidebarOffsetX >= 0 && cfg.sidebarOffsetY >= 0) {
            btnHasCustomOffset_ = true;
            btnOffsetX_ = cfg.sidebarOffsetX;
            btnOffsetY_ = cfg.sidebarOffsetY;
        }
        sidebarLoadedCfg_ = true;
    }
    RECT cli = {};
    GetClientRect(gameHwnd_, &cli);
    POINT tl = { 0, 0 };
    ClientToScreen(gameHwnd_, &tl);
    int cliW = cli.right - cli.left;
    int cliH = cli.bottom - cli.top;
    if (cliW < 200 || cliH < 150) return;

    int sbH = sidebarCollapsed_ ? SIDEBAR_H_CLOSED : SIDEBAR_H_OPEN;
    int ox = btnHasCustomOffset_ ? btnOffsetX_ : (cliW - SIDEBAR_W - 6);
    int oy = btnHasCustomOffset_ ? btnOffsetY_ : std::max(180, (cliH - sbH) / 2);
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;
    if (ox > cliW - SIDEBAR_W) ox = cliW - SIDEBAR_W;
    if (oy > cliH - sbH) oy = cliH - sbH;

    SetWindowPos(shopBtnHwnd_, HWND_TOP, tl.x + ox, tl.y + oy, SIDEBAR_W, sbH, SWP_NOACTIVATE);
    if (!IsWindowVisible(shopBtnHwnd_)) {
        ShowWindow(shopBtnHwnd_, SW_SHOWNOACTIVATE);
    }
    InvalidateRect(shopBtnHwnd_, nullptr, FALSE);
}

void ShopUI::UpdateInvTabPosition() {
    if (!initialized_ || !invTabHwnd_ || !gameHwnd_ || !IsWindow(gameHwnd_)) return;
    int bx = 0, by = 0, bh = 0;
    bool invOpen = !visible_ && IsWindowVisible(gameHwnd_) && !IsIconic(gameHwnd_) && ReadInventoryBoxAnchor(bx, by, bh);
    if (!invOpen) {
        if (IsWindowVisible(invTabHwnd_)) ShowWindow(invTabHwnd_, SW_HIDE);
        return;
    }

    POINT tl = { 0, 0 };
    ClientToScreen(gameHwnd_, &tl);
    int tabH = std::max(84, std::min(112, bh * 2 + 6));
    invTabHeight_ = tabH;
    int sx = tl.x + bx - 36;
    int sy = tl.y + by - 4;
    SetWindowPos(invTabHwnd_, HWND_TOP, sx, sy, INV_TAB_W, tabH, SWP_NOACTIVATE);
    if (!IsWindowVisible(invTabHwnd_)) {
        ShowWindow(invTabHwnd_, SW_SHOWNOACTIVATE);
    }
    InvalidateRect(invTabHwnd_, nullptr, FALSE);
}

void ShopUI::PaintShopBtn(HDC hdcScreen, const RECT& rc) {
    HDC hdc = CreateCompatibleDC(hdcScreen);
    HBITMAP bmp = CreateCompatibleBitmap(hdcScreen, rc.right, rc.bottom);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(hdc, bmp));

    // 90s Classic N-Age Upgraded Right-Edge Quick-Button Sidebar
    FillVertGrad(hdc, rc, COL_FRAME_TOP, COL_FRAME_BOT);
    RECT sbev = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevel(hdc, sbev, COL_FRAME_HI, COL_FRAME_SHAD);
    DrawBorderRect(hdc, rc, COL_FRAME_OUTER);
    DrawBrassRivet(hdc, 5, 5);
    DrawBrassRivet(hdc, rc.right - 6, 5);
    if (!sidebarCollapsed_) {
        DrawBrassRivet(hdc, 5, rc.bottom - 6);
        DrawBrassRivet(hdc, rc.right - 6, rc.bottom - 6);
    }

    RECT togRc = GetSidebarItemRect(0);
    DrawButton(hdc, togRc, sidebarCollapsed_ ? nage::Tr(L"« เปิด", L"« Open", L"« 展开") : nage::Tr(L"» ย่อ", L"» Hide", L"» 收起"), fontSmall_,
        sidebarHoverIdx_ == 0 ? RGB(132, 118, 74) : COL_HDR_TOP,
        sidebarHoverIdx_ == 0 ? RGB(92, 82, 48)   : COL_HDR_BOT,
        COL_BORDER_DIM, COL_TEXT_GOLD);

    if (!sidebarCollapsed_) {
        bool botOn = GetBotEngine().IsRunning();
        int pendingCnt = 0;
        int availBreakCnt = 0;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            for (const auto& ie : g_shop.inbox) {
                if (ie.status == "pending") ++pendingCnt;
            }
            for (const auto& ub : g_shop.upgradeBreaks) {
                if (ub.canRecover) ++availBreakCnt;
            }
        }

        const wchar_t* labels[8] = { L"AUTO", L"MAIL", L"SHOP", L"CRAFT", L"REWARD", L"REDEEM", L"BOSS", nage::Tr(L"กู้ของ", L"RECOVER", L"找回") };
        const COLORREF stripes[8] = {
            botOn ? COL_TEXT_OK : COL_TEXT_ERR, // AUTO
            COL_BORDER_GOLD,                    // MAIL
            COL_FRAME_HI,                       // SHOP
            RGB(196, 156, 224),                 // CRAFT
            COL_TEXT_OK,                        // REWARD
            COL_BORDER_GOLD,                    // REDEEM
            COL_TEXT_ERR,                       // BOSS
            RGB(238, 188, 74)                   // กู้ของ
        };
        for (int i = 0; i < 8; ++i) {
            RECT r = GetSidebarItemRect(i + 1);
            bool hov = (sidebarHoverIdx_ == i + 1);
            bool active = false;
            if (i == 0) active = botOn;
            else if (i == 1) active = (visible_ && activeCat_ == TAB_INBOX);
            else if (i == 2) active = (visible_ && activeCat_ <= TAB_ONLINE_SHOP);
            else if (i == 3) active = (visible_ && activeCat_ == TAB_CRAFT);
            else if (i == 4) active = (visible_ && activeCat_ == TAB_REWARDS);
            else if (i == 5) active = (visible_ && redeemOverlayOpen_);
            else if (i == 6) active = (visible_ && activeCat_ == TAB_BOSS);
            else active = (visible_ && activeCat_ == TAB_OFFICE && officeSubTab_ == 1);

            COLORREF ct = active ? RGB(132, 118, 74) : (hov ? COL_BG_CARD_HI : COL_BG_CARD);
            COLORREF cb = active ? RGB(92, 82, 48)   : (hov ? RGB(50, 46, 32) : COL_BG_DEEP);
            COLORREF rim = active ? stripes[i] : (hov ? COL_BORDER_GOLD : COL_BORDER_DIM);
            DrawButton(hdc, r, labels[i], active ? fontBold_ : fontSmall_, ct, cb, rim, active ? RGB(255, 252, 240) : COL_TEXT_MAIN, active);

            RECT stripeRc = { r.left + 1, r.top + 2, r.left + 4, r.bottom - 2 };
            HBRUSH sb = CreateSolidBrush(stripes[i]);
            FillRect(hdc, &stripeRc, sb);
            DeleteObject(sb);

            int badge = (i == 1) ? pendingCnt : ((i == 7) ? availBreakCnt : 0);
            if (badge > 0) {
                RECT bRc = { r.right - 16, r.top + 1, r.right - 1, r.top + 14 };
                HBRUSH bBr = CreateSolidBrush(i == 1 ? COL_BTN_RED_T : COL_BTN_GOLD_T);
                FillRect(hdc, &bRc, bBr);
                DeleteObject(bBr);
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, RGB(255, 255, 255));
                HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontSmall_));
                wchar_t btxt[8];
                std::swprintf(btxt, 8, L"%d", badge > 99 ? 99 : badge);
                DrawTextW(hdc, btxt, -1, &bRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(hdc, oldF);
            }
        }
    }

    BitBlt(hdcScreen, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(hdc);
}

void ShopUI::PaintInvTab(HDC hdcScreen, const RECT& rc) {
    HDC hdc = CreateCompatibleDC(hdcScreen);
    HBITMAP bmp = CreateCompatibleBitmap(hdcScreen, rc.right, rc.bottom);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(hdc, bmp));

    bool active = (visible_ && activeCat_ == TAB_INBOX);
    COLORREF tCol = (invTabHover_ || active) ? COL_BTN_CYAN_T : COL_BTN_GOLD_T;
    COLORREF bCol = (invTabHover_ || active) ? COL_BTN_CYAN_B : COL_BTN_GOLD_B;
    FillVertGrad(hdc, rc, tCol, bCol);
    DrawBorderRect(hdc, rc, COL_FRAME_HI);

    int pendingCnt = 0;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        for (const auto& ie : g_shop.inbox) {
            if (ie.status == "pending") ++pendingCnt;
        }
    }

    SetBkMode(hdc, TRANSPARENT);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontSmall_));
    if (pendingCnt > 0) {
        RECT bRc = { 3, 4, rc.right - 3, 20 };
        HBRUSH redBr = CreateSolidBrush(COL_BTN_RED_T);
        FillRect(hdc, &bRc, redBr);
        DeleteObject(redBr);
        DrawBorderRect(hdc, bRc, COL_TEXT_MAIN);
        SetTextColor(hdc, COL_TEXT_MAIN);
        wchar_t buf[16];
        std::swprintf(buf, 16, L"%d", pendingCnt > 99 ? 99 : pendingCnt);
        DrawTextW(hdc, buf, -1, &bRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        RECT sRc = { 2, 4, rc.right - 2, 18 };
        SetTextColor(hdc, COL_TEXT_MAIN);
        DrawTextW(hdc, L"★", -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(hdc, oldF);

    const ClientLang vLang = GetClientLang();
    const DWORD vCharset = (vLang == ClientLang::Zh) ? GB2312_CHARSET : (vLang == ClientLang::En ? ANSI_CHARSET : THAI_CHARSET);
    const wchar_t* vFace = (vLang == ClientLang::Zh) ? L"Microsoft YaHei UI" : L"Tahoma";
    HFONT vFont = CreateFontW(-12, 0, 900, 900, FW_BOLD, FALSE, FALSE, FALSE,
        vCharset, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, vFace);
    oldF = static_cast<HFONT>(SelectObject(hdc, vFont));
    const wchar_t* label = nage::Tr(L"คลัง Shop", L"Shop Box", L"商城仓库");
    SIZE sz = {};
    GetTextExtentPoint32W(hdc, label, static_cast<int>(wcslen(label)), &sz);
    int tx = (rc.right - sz.cy) / 2;
    int ty = 22 + ((rc.bottom - 26) + sz.cx) / 2;
    if (ty > rc.bottom - 6) ty = rc.bottom - 6;
    SetTextColor(hdc, COL_BG_DEEP);
    TextOutW(hdc, tx + 1, ty + 1, label, static_cast<int>(wcslen(label)));
    SetTextColor(hdc, COL_TEXT_MAIN);
    TextOutW(hdc, tx, ty, label, static_cast<int>(wcslen(label)));
    SelectObject(hdc, oldF);
    DeleteObject(vFont);

    BitBlt(hdcScreen, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(hdc);
}

LRESULT CALLBACK ShopUI::ShopBtnWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ShopUI* self = reinterpret_cast<ShopUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<ShopUI*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return 0;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        self->PaintShopBtn(hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR: {
        bool dragCursor = self->btnDragging_ || self->btnLeftDidDrag_;
        if (!dragCursor && !self->btnLeftPendingDrag_) {
            POINT pt = {}; GetCursorPos(&pt); ScreenToClient(hwnd, &pt);
            RECT hdr = GetSidebarItemRect(0);
            if (PtInRect(&hdr, pt)) {
                self->EnsureCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
                return TRUE;
            }
        }
        self->EnsureCursorVisible(LoadCursorW(nullptr, dragCursor ? IDC_SIZEALL : IDC_HAND));
        return TRUE;
    }
    case WM_MOUSEMOVE: {
        if (self->btnLeftPendingDrag_) {
            POINT pt; GetCursorPos(&pt);
            int dx = static_cast<int>(pt.x - self->btnDragStartScreen_.x);
            int dy = static_cast<int>(pt.y - self->btnDragStartScreen_.y);
            if (!self->btnLeftDidDrag_ && (abs(dx) >= 5 || abs(dy) >= 5)) {
                self->btnLeftDidDrag_ = true;
                self->EnsureCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
            }
            if (self->btnLeftDidDrag_) {
                self->btnHasCustomOffset_ = true;
                self->btnOffsetX_ = std::max<int>(0, self->btnDragStartOffX_ + dx);
                self->btnOffsetY_ = std::max<int>(0, self->btnDragStartOffY_ + dy);
                self->UpdateShopBtnPosition();
                return 0;
            }
            return 0;
        }
        if (self->btnDragging_) {
            POINT pt; GetCursorPos(&pt);
            self->btnHasCustomOffset_ = true;
            self->btnOffsetX_ = std::max<int>(0, self->btnDragStartOffX_ + static_cast<int>(pt.x - self->btnDragStartScreen_.x));
            self->btnOffsetY_ = std::max<int>(0, self->btnDragStartOffY_ + static_cast<int>(pt.y - self->btnDragStartScreen_.y));
            self->UpdateShopBtnPosition();
            return 0;
        }
        POINT mp = { static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
        int hit = -1;
        int maxIdx = self->sidebarCollapsed_ ? 0 : 8;
        for (int i = 0; i <= maxIdx; ++i) {
            RECT ir = GetSidebarItemRect(i);
            if (PtInRect(&ir, mp)) { hit = i; break; }
        }
        if (hit != self->sidebarHoverIdx_ || !self->btnHover_) {
            self->sidebarHoverIdx_ = hit;
            self->btnHover_ = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->btnHover_ = false;
        self->sidebarHoverIdx_ = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        self->SyncCursorVisibility();
        return 0;
    case WM_LBUTTONDOWN: {
        POINT mp = { static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) };
        int hit = -1;
        int maxIdx = self->sidebarCollapsed_ ? 0 : 8;
        for (int i = 0; i <= maxIdx; ++i) {
            RECT ir = GetSidebarItemRect(i);
            if (PtInRect(&ir, mp)) { hit = i; break; }
        }
        if (hit == 0) {
            self->btnLeftPendingDrag_ = true;
            self->btnLeftDidDrag_ = false;
            SetCapture(hwnd);
            GetCursorPos(&self->btnDragStartScreen_);
            RECT wr = {}; GetWindowRect(hwnd, &wr);
            POINT tl = { 0, 0 }; ClientToScreen(self->gameHwnd_, &tl);
            self->btnDragStartOffX_ = wr.left - tl.x;
            self->btnDragStartOffY_ = wr.top - tl.y;
            return 0;
        } else if (hit == 1) { // AUTO
            if (GetKeyState(VK_SHIFT) & 0x8000) GetBotEngine().Toggle();
            else GetBotUI().TogglePanel();
        } else if (hit == 2) { // MAIL
            self->OpenInboxTab();
        } else if (hit == 3) { // SHOP
            self->OpenTab(0);
        } else if (hit == 4) { // CRAFT
            self->OpenTab(TAB_CRAFT);
        } else if (hit == 5) { // REWARD
            self->OpenTab(TAB_REWARDS);
        } else if (hit == 6) { // REDEEM
            self->OpenRedeemOverlay();
        } else if (hit == 7) { // BOSS
            self->OpenTab(TAB_BOSS);
        } else if (hit == 8) { // กู้ของตีแตก
            self->OpenUpgradeRecoveryTab();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (self->btnLeftPendingDrag_) {
            bool didDrag = self->btnLeftDidDrag_;
            self->btnLeftPendingDrag_ = false;
            self->btnLeftDidDrag_ = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            auto& cfg = GetBotEngine().config;
            if (didDrag) {
                cfg.sidebarPosSaved = true;
                cfg.sidebarOffsetX = self->btnOffsetX_;
                cfg.sidebarOffsetY = self->btnOffsetY_;
                cfg.Save(ReadPlayerState().name);
            } else {
                self->sidebarCollapsed_ = !self->sidebarCollapsed_;
                cfg.sidebarCollapsed = self->sidebarCollapsed_;
                cfg.Save(ReadPlayerState().name);
                self->UpdateShopBtnPosition();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            self->SyncCursorVisibility();
        }
        return 0;
    }
    case WM_RBUTTONDBLCLK: {
        auto& cfg = GetBotEngine().config;
        self->btnHasCustomOffset_ = false;
        self->btnOffsetX_ = -1;
        self->btnOffsetY_ = -1;
        cfg.sidebarPosSaved = false;
        cfg.sidebarOffsetX = -1;
        cfg.sidebarOffsetY = -1;
        cfg.Save(ReadPlayerState().name);
        self->UpdateShopBtnPosition();
        return 0;
    }
    case WM_RBUTTONDOWN: {
        if (GetKeyState(VK_SHIFT) & 0x8000) {
            auto& cfg = GetBotEngine().config;
            self->btnHasCustomOffset_ = false;
            self->btnOffsetX_ = -1;
            self->btnOffsetY_ = -1;
            cfg.sidebarPosSaved = false;
            cfg.sidebarOffsetX = -1;
            cfg.sidebarOffsetY = -1;
            cfg.Save(ReadPlayerState().name);
            self->UpdateShopBtnPosition();
            return 0;
        }
        self->btnDragging_ = true;
        SetCapture(hwnd);
        GetCursorPos(&self->btnDragStartScreen_);
        RECT wr = {}; GetWindowRect(hwnd, &wr);
        POINT tl = { 0, 0 }; ClientToScreen(self->gameHwnd_, &tl);
        self->btnDragStartOffX_ = wr.left - tl.x;
        self->btnDragStartOffY_ = wr.top - tl.y;
        self->EnsureCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
        return 0;
    }
    case WM_RBUTTONUP:
    case WM_CAPTURECHANGED:
        if (self->btnLeftPendingDrag_ && msg == WM_CAPTURECHANGED) {
            self->btnLeftPendingDrag_ = false;
            self->btnLeftDidDrag_ = false;
        }
        if (self->btnDragging_) {
            self->btnDragging_ = false;
            if (msg == WM_RBUTTONUP && GetCapture() == hwnd) ReleaseCapture();
            auto& cfg = GetBotEngine().config;
            cfg.sidebarPosSaved = true;
            cfg.sidebarOffsetX = self->btnOffsetX_;
            cfg.sidebarOffsetY = self->btnOffsetY_;
            cfg.Save(ReadPlayerState().name);
            self->SyncCursorVisibility();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK ShopUI::InvTabWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ShopUI* self = reinterpret_cast<ShopUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<ShopUI*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return 0;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        self->PaintInvTab(hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        self->EnsureCursorVisible(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    case WM_MOUSEMOVE:
        if (!self->invTabHover_) {
            self->invTabHover_ = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        { TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 }; TrackMouseEvent(&tme); }
        return 0;
    case WM_MOUSELEAVE:
        self->invTabHover_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        self->SyncCursorVisibility();
        return 0;
    case WM_LBUTTONDOWN:
        self->OpenInboxTab();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShopUI::CreateLoginControls() {
    if (!shopHwnd_) return;
    HINSTANCE hi = GetModuleHandleW(nullptr);
    int cx = SHOP_W / 2;

    edtLogin_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
        cx - 80, 238, 210, 24, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_LOGIN)), hi, nullptr);
    edtPass_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_PASSWORD | ES_AUTOHSCROLL,
        cx - 80, 282, 210, 24, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_PASS)), hi, nullptr);
    btnDoLogin_ = CreateWindowExW(0, L"BUTTON", nage::Tr(L"เข้าสู่ระบบร้านค้า", L"Shop Login", L"登录商城"), WS_CHILD | BS_OWNERDRAW,
        cx - 80, 320, 126, 28, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_LOGIN)), hi, nullptr);
    btnCancelLogin_ = CreateWindowExW(0, L"BUTTON", nage::Tr(L"ยกเลิก", L"Cancel", L"取消"), WS_CHILD | BS_OWNERDRAW,
        cx + 54, 320, 76, 28, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_CANCEL)), hi, nullptr);

    edtRedeem_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | ES_UPPERCASE,
        cx - 126, 266, 252, 26, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_REDEEM)), hi, nullptr);
    btnDoRedeem_ = CreateWindowExW(0, L"BUTTON", nage::Tr(L"รับของรางวัล", L"Redeem Code", L"兑换礼包"), WS_CHILD | BS_OWNERDRAW,
        cx - 126, 306, 134, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_REDEEM)), hi, nullptr);
    btnCancelRedeem_ = CreateWindowExW(0, L"BUTTON", nage::Tr(L"ปิด", L"Close", L"关闭"), WS_CHILD | BS_OWNERDRAW,
        cx + 20, 306, 106, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_RCANCEL)), hi, nullptr);

    edtGiftChar_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
        cx - 126, 272, 252, 26, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_GIFT)), hi, nullptr);
    btnDoGift_ = CreateWindowExW(0, L"BUTTON", nage::Tr(L"ยืนยันส่งของขวัญ", L"Send Gift", L"确认赠送"), WS_CHILD | BS_OWNERDRAW,
        cx - 126, 312, 138, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_GIFT)), hi, nullptr);
    btnCancelGift_ = CreateWindowExW(0, L"BUTTON", nage::Tr(L"ยกเลิก", L"Cancel", L"取消"), WS_CHILD | BS_OWNERDRAW,
        cx + 22, 312, 104, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_GCANCEL)), hi, nullptr);

    edtRecoverReason_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
        cx - 126, 272, 252, 26, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_RECOVER)), hi, nullptr);
    btnDoRecover_ = CreateWindowExW(0, L"BUTTON", nage::Tr(L"ส่งคำขอกู้คืน", L"Submit Request", L"提交申请"), WS_CHILD | BS_OWNERDRAW,
        cx - 126, 312, 138, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_RECOVER)), hi, nullptr);
    btnCancelRecover_ = CreateWindowExW(0, L"BUTTON", nage::Tr(L"ยกเลิก", L"Cancel", L"取消"), WS_CHILD | BS_OWNERDRAW,
        cx + 22, 312, 104, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_RECCANC)), hi, nullptr);

    RECT area = GetContentArea();
    cmbChar_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
        area.left + 70, area.top + 8, 168, 180, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_CMB_CHAR)), hi, nullptr);

    for (HWND h : { edtLogin_, edtPass_, btnDoLogin_, btnCancelLogin_, edtRedeem_, btnDoRedeem_, btnCancelRedeem_,
                    edtGiftChar_, btnDoGift_, btnCancelGift_, edtRecoverReason_, btnDoRecover_, btnCancelRecover_, cmbChar_ }) {
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(fontMain_), TRUE);
    }
    if (edtRedeem_) SendMessageW(edtRedeem_, EM_LIMITTEXT, 32, 0);
    if (edtGiftChar_) SendMessageW(edtGiftChar_, EM_LIMITTEXT, 24, 0);
    if (edtRecoverReason_) SendMessageW(edtRecoverReason_, EM_LIMITTEXT, 200, 0);
}

void ShopUI::ShowLoginOverlay(bool show) {
    if (show) {
        if (redeemOverlayOpen_) ShowRedeemOverlay(false);
        if (giftOverlayOpen_) ShowGiftOverlay(false);
        if (recoverOverlayOpen_) ShowRecoverOverlay(false);
    }
    loginOverlayOpen_ = show;
    int cmd = show ? SW_SHOW : SW_HIDE;
    if (edtLogin_) ShowWindow(edtLogin_, cmd);
    if (edtPass_) {
        SetWindowTextW(edtPass_, L"");
        ShowWindow(edtPass_, cmd);
    }
    if (btnDoLogin_) ShowWindow(btnDoLogin_, cmd);
    if (btnCancelLogin_) ShowWindow(btnCancelLogin_, cmd);
    LayoutControls();
    if (show && edtLogin_) SetFocus(edtLogin_);
    InvalidateRect(shopHwnd_, nullptr, FALSE);
}

void ShopUI::ShowRedeemOverlay(bool show) {
    if (show) {
        if (loginOverlayOpen_) ShowLoginOverlay(false);
        if (giftOverlayOpen_) ShowGiftOverlay(false);
        if (recoverOverlayOpen_) ShowRecoverOverlay(false);
    }
    redeemOverlayOpen_ = show;
    int cmd = show ? SW_SHOW : SW_HIDE;
    if (edtRedeem_) {
        if (show) SetWindowTextW(edtRedeem_, L"");
        ShowWindow(edtRedeem_, cmd);
    }
    if (btnDoRedeem_) ShowWindow(btnDoRedeem_, cmd);
    if (btnCancelRedeem_) ShowWindow(btnCancelRedeem_, cmd);
    LayoutControls();
    if (show && edtRedeem_) SetFocus(edtRedeem_);
    InvalidateRect(shopHwnd_, nullptr, FALSE);
}

void ShopUI::ShowGiftOverlay(bool show, int mallId, const std::wstring& title, int price, const std::string& currencyType) {
    if (show) {
        if (loginOverlayOpen_) ShowLoginOverlay(false);
        if (redeemOverlayOpen_) ShowRedeemOverlay(false);
        if (recoverOverlayOpen_) ShowRecoverOverlay(false);
        giftMallId_ = mallId;
        giftItemTitle_ = title;
        giftItemPrice_ = price;
        giftCurrencyType_ = currencyType;
    }
    giftOverlayOpen_ = show;
    int cmd = show ? SW_SHOW : SW_HIDE;
    if (edtGiftChar_) {
        if (show) SetWindowTextW(edtGiftChar_, L"");
        ShowWindow(edtGiftChar_, cmd);
    }
    if (btnDoGift_) ShowWindow(btnDoGift_, cmd);
    if (btnCancelGift_) ShowWindow(btnCancelGift_, cmd);
    LayoutControls();
    if (show && edtGiftChar_) SetFocus(edtGiftChar_);
    InvalidateRect(shopHwnd_, nullptr, FALSE);
}

void ShopUI::ShowRecoverOverlay(bool show, int charPropId, const std::string& backupId, int itemId, int itemCount, const std::wstring& itemName) {
    if (show) {
        if (loginOverlayOpen_) ShowLoginOverlay(false);
        if (redeemOverlayOpen_) ShowRedeemOverlay(false);
        if (giftOverlayOpen_) ShowGiftOverlay(false);
        breakConfirmOpen_ = false;
        recCharPropId_ = charPropId;
        recBackupId_ = backupId;
        recItemId_ = itemId;
        recItemCount_ = itemCount;
        recItemName_ = itemName;
    }
    recoverOverlayOpen_ = show;
    int cmd = show ? SW_SHOW : SW_HIDE;
    if (edtRecoverReason_) {
        if (show) SetWindowTextW(edtRecoverReason_, nage::Tr(L"ไอเทมสูญหายจากระบบ", L"Item lost in system", L"物品系统丢失"));
        ShowWindow(edtRecoverReason_, cmd);
    }
    if (btnDoRecover_) {
        SetWindowTextW(btnDoRecover_, nage::Tr(L"ส่งคำขอกู้คืน", L"Submit Request", L"提交申请"));
        ShowWindow(btnDoRecover_, cmd);
    }
    if (btnCancelRecover_) ShowWindow(btnCancelRecover_, cmd);
    LayoutControls();
    if (show && edtRecoverReason_) SetFocus(edtRecoverReason_);
    InvalidateRect(shopHwnd_, nullptr, FALSE);
}

void ShopUI::ShowBreakConfirmOverlay(bool show, long long breakId, int charPropId, int itemId, const std::wstring& itemName, int upgradeGrade, int feeAmount, const std::string& feeCurrency) {
    if (show) {
        if (loginOverlayOpen_) ShowLoginOverlay(false);
        if (redeemOverlayOpen_) ShowRedeemOverlay(false);
        if (giftOverlayOpen_) ShowGiftOverlay(false);
        breakConfirmId_ = breakId;
        breakConfirmCharId_ = charPropId;
        breakConfirmItemId_ = itemId;
        breakConfirmItemName_ = itemName;
        breakConfirmGrade_ = upgradeGrade;
        breakConfirmFee_ = feeAmount;
        breakConfirmCurrency_ = feeCurrency;
        breakConfirmOpen_ = true;
        recoverOverlayOpen_ = true;
    } else {
        breakConfirmOpen_ = false;
        recoverOverlayOpen_ = false;
    }
    if (edtRecoverReason_) ShowWindow(edtRecoverReason_, SW_HIDE);
    int cmd = show ? SW_SHOW : SW_HIDE;
    if (btnDoRecover_) {
        SetWindowTextW(btnDoRecover_, show ? nage::Tr(L"ยืนยันกู้คืน", L"Confirm Recover", L"确认找回") : nage::Tr(L"ส่งคำขอกู้คืน", L"Submit Request", L"提交申请"));
        ShowWindow(btnDoRecover_, cmd);
    }
    if (btnCancelRecover_) ShowWindow(btnCancelRecover_, cmd);
    LayoutControls();
    InvalidateRect(shopHwnd_, nullptr, FALSE);
}

void ShopUI::LayoutControls() {
    if (!cmbChar_) return;
    bool anyOverlay = loginOverlayOpen_ || redeemOverlayOpen_ || giftOverlayOpen_ || recoverOverlayOpen_;
    bool showCharBox = (!anyOverlay && (activeCat_ == TAB_CRAFT || activeCat_ == TAB_REWARDS || activeCat_ == TAB_OFFICE || activeCat_ == TAB_INBOX));
    if (showCharBox) {
        RECT area = GetContentArea();
        int width = (activeCat_ == TAB_OFFICE) ? 156 : 196;
        MoveWindow(cmbChar_, area.left + 70, area.top + 8, width, 180, TRUE);
    }
    ShowWindow(cmbChar_, showCharBox ? SW_SHOW : SW_HIDE);
}

int ShopUI::GetSelectedCharPropId() const {
    if (!cmbChar_) return 0;
    int sel = static_cast<int>(SendMessageW(cmbChar_, CB_GETCURSEL, 0, 0));
    if (sel < 0) return 0;
    return static_cast<int>(SendMessageW(cmbChar_, CB_GETITEMDATA, sel, 0));
}

void ShopUI::ClampToVirtualScreen(int& x, int& y) const {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0) vw = GetSystemMetrics(SM_CXSCREEN);
    if (vh <= 0) vh = GetSystemMetrics(SM_CYSCREEN);
    if (x < vx + 8) x = vx + 8;
    if (y < vy + 8) y = vy + 8;
    if (x + SHOP_W > vx + vw - 8) x = vx + vw - SHOP_W - 8;
    if (y + SHOP_H > vy + vh - 8) y = vy + vh - SHOP_H - 8;
}

bool ShopUI::IsShopWindow(HWND h) const {
    if (!h) return false;
    if (shopBtnHwnd_ && h == shopBtnHwnd_) return true;
    if (invTabHwnd_ && h == invTabHwnd_) return true;
    if (shopHwnd_ && (h == shopHwnd_ || IsChild(shopHwnd_, h) != FALSE)) return true;
    return false;
}

void ShopUI::EnsureCursorVisible(HCURSOR cur) {
    SetCursor(cur);
    CURSORINFO ci = { sizeof(ci) };
    if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING)) return;
    int safety = 0;
    while (ShowCursor(TRUE) < 0 && safety < 16) {
        ++cursorShowBoost_;
        ++safety;
    }
    if (safety == 0) ++cursorShowBoost_;
}

void ShopUI::RestoreCursor() {
    while (cursorShowBoost_ > 0) {
        ShowCursor(FALSE);
        --cursorShowBoost_;
    }
}

void ShopUI::SyncCursorVisibility() {
    bool anyVis = visible_ || (shopBtnHwnd_ && IsWindowVisible(shopBtnHwnd_)) || (invTabHwnd_ && IsWindowVisible(invTabHwnd_));
    if (!anyVis) { RestoreCursor(); return; }
    POINT pt = {};
    if (!GetCursorPos(&pt)) return;
    HWND under = WindowFromPoint(pt);
    if (dragging_ || btnDragging_ || IsShopWindow(under)) {
        EnsureCursorVisible(LoadCursorW(nullptr, (dragging_ || btnDragging_) ? IDC_SIZEALL : IDC_ARROW));
    } else {
        RestoreCursor();
    }
}

void ShopUI::Toggle() {
    SetVisible(!visible_);
}

void ShopUI::OpenInboxTab() {
    OpenTab(TAB_INBOX);
}

void ShopUI::OpenUpgradeRecoveryTab() {
    officeSubTab_ = 1;
    OpenTab(TAB_OFFICE);
}

void ShopUI::OpenTab(int tabIdx) {
    activeCat_ = tabIdx;
    scrollY_ = 0;
    pendingBuyMallId_ = 0;
    pendingCraftRecipeId_ = 0;
    pendingVipPkgId_ = 0;
    if (redeemOverlayOpen_) ShowRedeemOverlay(false);
    if (giftOverlayOpen_) ShowGiftOverlay(false);
    if (recoverOverlayOpen_) ShowRecoverOverlay(false);
    SetVisible(true);

    if (tabIdx == TAB_BOSS) {
        StartFetchBosses();
    } else if (tabIdx == TAB_CRAFT) {
        StartFetchCraftCatalog();
    } else if (tabIdx == TAB_VIP) {
        StartFetchVip();
    } else if (tabIdx == TAB_MISSIONS) {
        StartFetchMissions();
    } else if (tabIdx == TAB_OFFICE) {
        int cid = GetSelectedCharPropId();
        if (officeSubTab_ == 0) {
            if (cid > 0) StartFetchOffice(cid);
        } else {
            StartFetchUpgradeBreaks();
            if (cid > 0) StartFetchRecover(cid);
        }
    }

    LayoutControls();
    InvalidateRect(shopHwnd_, nullptr, FALSE);
    if (invTabHwnd_) InvalidateRect(invTabHwnd_, nullptr, FALSE);
    if (shopBtnHwnd_) InvalidateRect(shopBtnHwnd_, nullptr, FALSE);
}

void ShopUI::OpenRedeemOverlay() {
    bool hasTok = false;
    { std::lock_guard<std::mutex> lk(g_shop.mtx); hasTok = !g_shop.sessionToken.empty(); }
    SetVisible(true);
    if (!hasTok) {
        ShowLoginOverlay(true);
        return;
    }
    ShowRedeemOverlay(true);
    if (shopBtnHwnd_) InvalidateRect(shopBtnHwnd_, nullptr, FALSE);
}

void ShopUI::OpenDiscordOrWiki() {
    std::wstring url;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        url = g_shop.discordUrl;
    }
    if (url.size() < 10 || _wcsnicmp(url.c_str(), L"https://", 8) != 0) {
        url = L"https://140.99.98.179:8443/database";
    }
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void ShopUI::SetVisible(bool show) {
    if (!shopHwnd_) return;
    visible_ = show;
    if (show) {
        ShowWindow(shopHwnd_, SW_SHOWNOACTIVATE);
        SetWindowPos(shopHwnd_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        StartFetchCatalog();
        bool hasTok = false;
        { std::lock_guard<std::mutex> lk(g_shop.mtx); hasTok = !g_shop.sessionToken.empty(); }
        if (hasTok) StartFetchMe();
        LayoutControls();
        InvalidateRect(shopHwnd_, nullptr, FALSE);
    } else {
        ShowLoginOverlay(false);
        ShowRedeemOverlay(false);
        ShowGiftOverlay(false);
        ShowRecoverOverlay(false);
        ShowWindow(shopHwnd_, SW_HIDE);
        RestoreCursor();
    }
    if (shopBtnHwnd_) InvalidateRect(shopBtnHwnd_, nullptr, FALSE);
    if (invTabHwnd_) InvalidateRect(invTabHwnd_, nullptr, FALSE);
}

void ShopUI::OnTimerTick() {
    if (!initialized_) return;
    UpdateShopBtnPosition();
    UpdateInvTabPosition();

    if (ProcessPendingMileageBoxOpen()) {
        if (visible_) {
            SetVisible(false);
        }
    }

    if (visible_ && gameHwnd_ && IsIconic(gameHwnd_)) {
        ShowWindow(shopHwnd_, SW_HIDE);
    } else if (visible_ && shopHwnd_ && !IsWindowVisible(shopHwnd_) && gameHwnd_ && !IsIconic(gameHwnd_)) {
        ShowWindow(shopHwnd_, SW_SHOWNOACTIVATE);
    }

    ULONGLONG now = GetTickCount64();

    bool hasTok = false;
    { std::lock_guard<std::mutex> lk(g_shop.mtx); hasTok = !g_shop.sessionToken.empty(); }
    if (hasTok && IsInWorld() && !onlinePulseInFlight_.load()) {
        ULONGLONG nextTick = nextOnlinePulseTickMs_.load();
        if (nextTick == 0) {
            nextOnlinePulseTickMs_.store(now + 60000ULL);
        } else if (now >= nextTick) {
            StartOnlinePulse();
        }
    }

    static ULONGLONG s_nextOnlineCountMs = 0;
    if (now >= s_nextOnlineCountMs && IsInWorld()) {   // also carries the restart notice
        s_nextOnlineCountMs = now + 60000ULL;
        StartFetchOnlineCount();
    }

    bool needBossRepaint = false;
    if (now - lastBossTickMs_ >= 1000ULL) {
        lastBossTickMs_ = now;
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        for (auto& b : g_shop.bosses) {
            if (b.secondsUntilNext > 0) --b.secondsUntilNext;
        }
        needBossRepaint = (visible_ && activeCat_ == TAB_BOSS && !g_shop.bosses.empty());
    }

    bool needQrRepaint = false;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (!g_shop.tmwIdPay.empty() && g_shop.tmwExpireTickMs > 0) {
            int rem = (now < g_shop.tmwExpireTickMs)
                ? static_cast<int>((g_shop.tmwExpireTickMs - now + 999ULL) / 1000ULL)
                : 0;
            if (rem != g_shop.tmwTimeOutSec) {
                g_shop.tmwTimeOutSec = rem;
                needQrRepaint = (visible_ && activeCat_ == TAB_TOPUP_QR);
            }
        }
    }
    if ((needQrRepaint || needBossRepaint) && shopHwnd_) {
        InvalidateRect(shopHwnd_, nullptr, FALSE);
    }
    SyncCursorVisibility();
}

void ShopUI::OnGameWindowMoved() {
    UpdateShopBtnPosition();
    UpdateInvTabPosition();
}

// --- Async API Calls ---
void ShopUI::StartFetchMaps() {
    std::thread([]() {
        HttpResp r = HttpRequest(L"GET", L"/api/database/maps", "", "");
        if (r.status == 200) {
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            if (JsonParser(s).Parse(root)) {
                if (const JVal* arr = root.get("maps"); arr && arr->type == JVal::Array) {
                    for (const auto& m : arr->arr) {
                        int mid = m.getInt("mid", -1);
                        std::wstring name = Utf8ToWide(m.getStr("mapName"));
                        if (mid >= 0 && !name.empty()) {
                            UpdateMapNameCache(mid, name);
                        }
                    }
                }
            }
        }
    }).detach();
}

// Players online on the server, for the info bar. -1 = unknown.
static std::atomic<int> s_onlineCount{ -1 };
static std::atomic<ULONGLONG> s_onlineCountTickMs{ 0 };
static std::atomic<bool> s_onlineFetchInFlight{ false };

int GetServerOnlineCount() {
    // Hide a number that has not been refreshed for 3 minutes.
    if (GetTickCount64() - s_onlineCountTickMs.load() > 180000ULL) return -1;
    return s_onlineCount.load();
}

void ShopUI::StartFetchOnlineCount() {
    if (s_onlineFetchInFlight.exchange(true)) return;
    std::thread([]() {
        HttpResp r = HttpRequest(L"GET", L"/api/public/online", "", "", 4096);
        if (r.status == 200) {
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            if (JsonParser(s).Parse(root)) {
                int n = root.getInt("online", -1);
                if (n >= 0) {
                    s_onlineCount.store(n);
                    s_onlineCountTickMs.store(GetTickCount64());
                }
                SetRestartNotice(root.getInt("restartInSec", INT_MIN));
            }
        }
        s_onlineFetchInFlight.store(false);
    }).detach();
}

void ShopUI::StartFetchCatalog() {
    HWND target = shopHwnd_;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังโหลดรายการสินค้า...", L"Loading catalog...", L"正在加载商品列表...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);

    std::thread([target]() {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/catalog", "", "");
        std::vector<int> iconsToFetch;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200) {
                std::string s(r.body.begin(), r.body.end());
                JVal root;
                JsonParser p(s);
                if (p.Parse(root)) {
                    std::wstring disc = Utf8ToWide(root.getStr("discordUrl"));
                    if (!disc.empty()) g_shop.discordUrl = std::move(disc);
                    g_shop.catalog.clear();
                    if (const JVal* arr = root.get("items"); arr && arr->type == JVal::Array) {
                        for (const auto& it : arr->arr) {
                            ShopMallItem m;
                            m.mallId = it.getInt("mallId", 0);
                            m.category = it.getStr("category", "utility");
                            m.currencyType = it.getStr("currencyType", "points");
                            m.title = Utf8ToWide(it.getStr("title"));
                            m.description = Utf8ToWide(it.getStr("description"));
                            shop_i18n::TranslateMallItem(m.mallId, m.title, m.description);
                            m.badge = Utf8ToWide(it.getStr("badge"));
                            m.pricePoints = it.getInt("pricePoints", 0);
                            m.stockLimit = it.isNullOrMissing("stockLimit") ? -1 : it.getInt("stockLimit", -1);
                            m.soldCount = it.getInt("soldCount", 0);
                            m.remaining = it.isNullOrMissing("remaining") ? -1 : it.getInt("remaining", 0);
                            m.primaryItemId = it.getInt("primaryItemId", 0);
                            if (const JVal* bi = it.get("items"); bi && bi->type == JVal::Array) {
                                for (const auto& b : bi->arr) {
                                    ShopBundleEntry e;
                                    e.itemId = b.getInt("itemId", 0);
                                    e.count = b.getInt("count", 1);
                                    e.label = Utf8ToWide(b.getStr("label"));
                                    m.items.push_back(std::move(e));
                                }
                            }
                            if (m.primaryItemId > 0) iconsToFetch.push_back(m.primaryItemId);
                            g_shop.catalog.push_back(std::move(m));
                        }
                    }
                    g_shop.statusText = nage::Tr(L"โหลดสินค้าแล้ว ", L"Loaded ", L"已加载 ") + std::to_wstring(g_shop.catalog.size()) + nage::Tr(L" รายการ", L" items", L" 件商品");
                    g_shop.statusIsError = false;
                } else {
                    g_shop.statusText = nage::Tr(L"รูปแบบข้อมูลร้านค้าไม่ถูกต้อง", L"Invalid shop data format", L"商城数据格式无效");
                    g_shop.statusIsError = true;
                }
            } else {
                g_shop.statusText = nage::Tr(L"โหลดรายการสินค้าไม่สำเร็จ (HTTP ", L"Failed to load catalog (HTTP ", L"加载商品列表失败 (HTTP ") + std::to_wstring(r.status) + L")";
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        for (int iid : iconsToFetch) {
            if (g_shop.shuttingDown.load()) break;
            GetShopUI().RequestIconAsync(iid);
        }
    }).detach();
}

void ShopUI::IconWorkerLoop() {
    constexpr size_t kMaxIconBytes = 256 * 1024;
    static constexpr uint8_t kPngMagic[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };

    for (;;) {
        int itemId = 0;
        {
            std::unique_lock<std::mutex> lk(iconQueueMtx_);
            iconQueueCv_.wait(lk, [this]() {
                return iconWorkerStop_ || g_shop.shuttingDown.load() || !iconQueue_.empty();
            });
            if (iconWorkerStop_ || g_shop.shuttingDown.load()) break;
            itemId = iconQueue_.front();
            iconQueue_.pop_front();
        }
        if (itemId <= 0 || g_shop.shuttingDown.load()) continue;

        HttpResp r = HttpRequest(L"GET", L"/api/item-icon/" + std::to_wstring(itemId), "", "", kMaxIconBytes, 3000, 4000);
        if (g_shop.shuttingDown.load()) break;

        if (r.status == 200 && !r.truncated &&
            r.body.size() >= 16 && r.body.size() <= kMaxIconBytes &&
            std::memcmp(r.body.data(), kPngMagic, sizeof(kPngMagic)) == 0) {
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, r.body.size());
            if (hMem) {
                void* ptr = GlobalLock(hMem);
                if (ptr) {
                    std::memcpy(ptr, r.body.data(), r.body.size());
                    GlobalUnlock(hMem);
                    IStream* strm = nullptr;
                    if (SUCCEEDED(CreateStreamOnHGlobal(hMem, TRUE, &strm)) && strm) {
                        std::unique_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromStream(strm));
                        strm->Release();
                        if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
                            UINT bw = bmp->GetWidth();
                            UINT bh = bmp->GetHeight();
                            if (bw > 0 && bw <= 512 && bh > 0 && bh <= 512) {
                                std::unique_ptr<Gdiplus::Bitmap> copy(bmp->Clone(0, 0, bw, bh, PixelFormat32bppPARGB));
                                if (copy && copy->GetLastStatus() == Gdiplus::Ok && !g_shop.shuttingDown.load()) {
                                    HWND target = shopHwnd_;
                                    {
                                        std::lock_guard<std::mutex> lk(g_shop.mtx);
                                        if (!g_shop.shuttingDown.load()) {
                                            g_shop.iconBitmaps[itemId] = std::move(copy);
                                        }
                                    }
                                    PostShopRefresh(target);
                                }
                            }
                        }
                    } else {
                        GlobalFree(hMem);
                    }
                } else {
                    GlobalFree(hMem);
                }
            }
        }
    }
}

void ShopUI::RequestIconAsync(int itemId) {
    if (itemId <= 0 || g_shop.shuttingDown.load()) return;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.iconBitmaps.count(itemId) || g_shop.iconRequested.count(itemId)) return;
        g_shop.iconRequested.insert(itemId);
    }

    constexpr size_t kMaxIconQueueSize = 128;
    bool queued = false;
    {
        std::lock_guard<std::mutex> lk(iconQueueMtx_);
        if (!iconWorkerStop_ && !g_shop.shuttingDown.load() && iconQueue_.size() < kMaxIconQueueSize) {
            iconQueue_.push_back(itemId);
            queued = true;
        }
    }
    if (queued) {
        iconQueueCv_.notify_one();
    } else {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.iconRequested.erase(itemId);
    }
}

void ShopUI::StartLogin(const std::wstring& loginId, const std::wstring& password) {
    HWND target = shopHwnd_;
    std::string loginUtf8 = WideToUtf8(loginId);
    std::string passUtf8  = WideToUtf8(password);
    std::string loginEsc  = JsonEscape(loginUtf8);
    std::string passEsc   = JsonEscape(passUtf8);
    std::string body = "{\"login\":\"" + loginEsc + "\",\"password\":\"" + passEsc + "\"}";
    SecureWipeString(passUtf8);
    SecureWipeString(passEsc);
    SecureWipeString(loginUtf8);
    SecureWipeString(loginEsc);

    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.loading) return;
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังเข้าสู่ระบบร้านค้า...", L"Logging into shop...", L"正在登录商城...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);

    std::thread([body = std::move(body), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/login", body, "");
        SecureWipeString(body);
        std::vector<int> icons;
        bool loginOk = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            JsonParser p(s);
            bool parsed = p.Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.sessionToken = SanitizeHeaderValue(root.getStr("token"));
                if (const JVal* st = root.get("state"); st && st->type == JVal::Object) {
                    ParsePlayerStateInto(*st, icons);
                }
                g_shop.statusText = nage::Tr(L"เข้าสู่ระบบสำเร็จ! พอยต์: ", L"Login successful! Points: ", L"登录成功！点数: ") + FormatNumber(g_shop.pointsBalance) + L" Pt | EP: " + FormatNumber(g_shop.eventPoints);
                g_shop.statusIsError = false;
                loginOk = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"เข้าสู่ระบบไม่สำเร็จ", L"Login failed", L"登录失败");
                if (msg.empty()) msg = nage::Tr(L"ชื่อผู้ใช้หรือรหัสผ่านไม่ถูกต้อง", L"Invalid username or password", L"用户名或密码错误");
                g_shop.statusText = msg;
                g_shop.statusIsError = true;
            }
        }
        if (target && IsWindow(target) && !g_shop.shuttingDown.load()) {
            PostMessageW(target, WM_SHOP_DATA_READY, loginOk ? 1 : 0, 0);
        }
        for (int iid : icons) {
            if (g_shop.shuttingDown.load()) break;
            GetShopUI().RequestIconAsync(iid);
        }
    }).detach();
}

void ShopUI::StartFetchMe() {
    HWND target = shopHwnd_;
    int selCid = GetSelectedCharPropId();
    std::wstring onlineName = IsInWorld() ? AnsiToWideCP874(ReadPlayerState().name) : L"";
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
    }
    if (tok.empty()) return;

    std::thread([tok = std::move(tok), selCid, onlineName = std::move(onlineName), target]() mutable {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/me", "", tok);
        SecureWipeString(tok);
        std::vector<int> icons;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            if (r.status == 200) {
                std::string s(r.body.begin(), r.body.end());
                JVal root;
                if (JsonParser(s).Parse(root)) {
                    ParsePlayerStateInto(root, icons);
                    const ShopCharEntry* selChar = nullptr;
                    if (selCid > 0) {
                        for (const auto& ce : g_shop.characters) {
                            if (ce.charPropId == selCid) { selChar = &ce; break; }
                        }
                    }
                    if (!selChar && !onlineName.empty()) {
                        for (const auto& ce : g_shop.characters) {
                            if (_wcsicmp(ce.charName.c_str(), onlineName.c_str()) == 0) { selChar = &ce; break; }
                        }
                    }
                    if (!selChar && !g_shop.characters.empty()) selChar = &g_shop.characters[0];
                    if (selChar && selChar->hero < 2 && !selChar->pendingSHero && !selChar->sheroNote.empty()) {
                        if (g_shop.statusText.empty()
                            || g_shop.statusText.find(nage::Tr(L"กำลังโหลด", L"Loading", L"正在加载")) != std::wstring::npos
                            || g_shop.statusText.find(nage::Tr(L"รีเฟรช", L"Refresh", L"刷新")) != std::wstring::npos
                            || g_shop.statusText.find(nage::Tr(L"เข้าสู่ระบบร้านค้าสำเร็จ", L"Shop login successful", L"商城登录成功")) != std::wstring::npos
                            || g_shop.statusText.find(nage::Tr(L"จองคิว", L"Queued", L"排队")) != std::wstring::npos) {
                            g_shop.statusText = selChar->sheroNote;
                            g_shop.statusIsError = true;
                        }
                    }
                }
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        for (int iid : icons) {
            if (g_shop.shuttingDown.load()) break;
            GetShopUI().RequestIconAsync(iid);
        }
    }).detach();
}

void ShopUI::StartFetchCraftCatalog() {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
    }
    std::thread([tok = std::move(tok), target]() mutable {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/craft/catalog", "", tok);
        SecureWipeString(tok);
        std::vector<int> icons;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            if (r.status == 200) {
                std::string s(r.body.begin(), r.body.end());
                JVal root;
                if (JsonParser(s).Parse(root)) {
                    const JVal* arr = root.get("recipes");
                    if (!arr) arr = root.get("craftRecipes");
                    ParseCraftRecipesInto(arr, icons);
                }
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        for (int iid : icons) {
            if (g_shop.shuttingDown.load()) break;
            GetShopUI().RequestIconAsync(iid);
        }
    }).detach();
}

void ShopUI::StartFetchVip() {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
    }
    std::thread([tok = std::move(tok), target]() mutable {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/vip", "", tok);
        SecureWipeString(tok);
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            if (r.status == 200) {
                std::string s(r.body.begin(), r.body.end());
                JVal root;
                if (JsonParser(s).Parse(root)) {
                    if (root.get("isVip")) g_shop.isVip = root.getBool("isVip", g_shop.isVip);
                    if (root.get("vipDaysRemaining")) g_shop.vipDaysRemaining = root.getInt("vipDaysRemaining", g_shop.vipDaysRemaining);
                    if (root.get("vipDiscountPct")) g_shop.vipDiscountPct = root.getInt("vipDiscountPct", g_shop.vipDiscountPct);
                    if (root.get("vipOnlineMultiplier")) g_shop.vipOnlineMultiplier = std::max(1, root.getInt("vipOnlineMultiplier", g_shop.vipOnlineMultiplier));
                    if (root.get("vipCheckinBonusOp")) g_shop.vipCheckinBonusOp = root.getInt("vipCheckinBonusOp", g_shop.vipCheckinBonusOp);
                    if (root.get("vipCheckinBonusEp")) g_shop.vipCheckinBonusEp = root.getInt("vipCheckinBonusEp", g_shop.vipCheckinBonusEp);
                    std::wstring exp = Utf8ToWide(root.getStr("vipExpiresUtc"));
                    if (!exp.empty()) g_shop.vipExpiresUtc = std::move(exp);
                    const JVal* arr = root.get("packages");
                    if (!arr) arr = root.get("vipPackages");
                    ParseVipPackagesInto(arr);
                }
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
    }).detach();
}

void ShopUI::StartFetchMissions() {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
    }
    if (tok.empty()) return;
    std::thread([tok = std::move(tok), target]() mutable {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/missions", "", tok);
        SecureWipeString(tok);
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            if (r.status == 200) {
                std::string s(r.body.begin(), r.body.end());
                JVal root;
                if (JsonParser(s).Parse(root)) {
                    ParseMissionsInto(root.get("missions"));
                }
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
    }).detach();
}

void ShopUI::StartFetchOffice(int charPropId) {
    if (charPropId <= 0) return;
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        if (tok.empty()) return;
        g_shop.statusText = nage::Tr(L"กำลังอ่านข้อมูลคลังตัวละคร...", L"Reading character warehouse...", L"正在读取角色仓库数据...");
        g_shop.statusIsError = false;
    }
    lastOfficeCharId_ = charPropId;
    std::wstring path = L"/api/ingame-shop/office/" + std::to_wstring(charPropId);
    std::thread([tok = std::move(tok), path, target]() mutable {
        HttpResp r = HttpRequest(L"GET", path, "", tok);
        SecureWipeString(tok);
        std::vector<int> icons;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.officeGameRunning = root.getBool("gameRunning", false);
                g_shop.officeCharName = Utf8ToWide(root.getStr("charName"));
                g_shop.officeSlots.clear();
                if (const JVal* arr = root.get("slots"); arr && arr->type == JVal::Array) {
                    for (const auto& sl : arr->arr) {
                        ShopOfficeSlot os;
                        os.slot = sl.getInt("slot", 0);
                        os.itemId = sl.getInt("itemId", 0);
                        os.name = Utf8ToWide(sl.getStr("name"));
                        os.serial = sl.getU32("serial", 0);
                        os.durability = sl.getInt("durability", 0);
                        os.count = sl.getInt("count", 0);
                        os.maxCount = sl.getInt("maxCount", 0);
                        os.empty = sl.getBool("empty", os.itemId == 0);
                        if (!os.empty && os.itemId > 0) icons.push_back(os.itemId);
                        g_shop.officeSlots.push_back(std::move(os));
                    }
                }
                g_shop.statusText = nage::Tr(L"โหลดคลังระยะไกลเรียบร้อย", L"Remote warehouse loaded", L"远程仓库加载完成");
                g_shop.statusIsError = false;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"อ่านข้อมูลคลังไม่สำเร็จ", L"Failed to read warehouse data", L"读取仓库数据失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"อ่านข้อมูลคลังไม่สำเร็จ", L"Failed to read warehouse data", L"读取仓库数据失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        for (int iid : icons) {
            if (g_shop.shuttingDown.load()) break;
            GetShopUI().RequestIconAsync(iid);
        }
    }).detach();
}

void ShopUI::StartFetchRecover(int charPropId) {
    if (charPropId <= 0) return;
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        if (tok.empty()) return;
        g_shop.statusText = nage::Tr(L"กำลังโหลดข้อมูลกู้คืนไอเทม...", L"Loading item recovery data...", L"正在加载物品找回数据...");
        g_shop.statusIsError = false;
    }
    lastOfficeCharId_ = charPropId;
    std::wstring path = L"/api/ingame-shop/recover/candidates?charPropId=" + std::to_wstring(charPropId);
    std::thread([tok = std::move(tok), path, target]() mutable {
        HttpResp r = HttpRequest(L"GET", path, "", tok);
        SecureWipeString(tok);
        std::vector<int> icons;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.recoverCandidates.clear();
                if (const JVal* cands = root.get("candidates"); cands && cands->type == JVal::Array) {
                    for (const auto& c : cands->arr) {
                        std::string bId = c.getStrCI("backupId");
                        std::wstring bTime = Utf8ToWide(c.getStrCI("createdUtc"));
                        if (const JVal* items = c.get("items"); items && items->type == JVal::Array) {
                            for (const auto& it : items->arr) {
                                ShopRecoverCandidate rc;
                                rc.backupId = bId;
                                rc.createdUtc = bTime;
                                rc.itemId = it.getIntCI("itemId", 0);
                                std::string nm = it.getStrCI("itemName");
                                if (nm.empty()) nm = it.getStrCI("name");
                                rc.name = Utf8ToWide(nm);
                                rc.count = std::max(1, it.getIntCI("count", 1));
                                if (rc.itemId > 0) {
                                    icons.push_back(rc.itemId);
                                    g_shop.recoverCandidates.push_back(std::move(rc));
                                }
                            }
                        } else {
                            ShopRecoverCandidate rc;
                            rc.backupId = bId;
                            rc.createdUtc = bTime;
                            rc.itemId = c.getIntCI("itemId", 0);
                            std::string nm = c.getStrCI("itemName");
                            if (nm.empty()) nm = c.getStrCI("name");
                            rc.name = Utf8ToWide(nm);
                            rc.count = std::max(1, c.getIntCI("count", 1));
                            if (rc.itemId > 0) {
                                icons.push_back(rc.itemId);
                                g_shop.recoverCandidates.push_back(std::move(rc));
                            }
                        }
                    }
                }
                g_shop.recoverRequests.clear();
                if (const JVal* reqs = root.get("requests"); reqs && reqs->type == JVal::Array) {
                    for (const auto& rq : reqs->arr) {
                        ShopRecoverRequest rr;
                        rr.requestId = rq.getI64FlexCI("requestId", 0);
                        rr.itemId = rq.getIntCI("itemId", 0);
                        rr.itemName = Utf8ToWide(rq.getStrCI("itemName"));
                        rr.itemCount = std::max(1, rq.getIntCI("itemCount", 1));
                        rr.status = rq.getStrCI("status", "pending");
                        rr.reason = Utf8ToWide(rq.getStrCI("reason"));
                        rr.adminNote = Utf8ToWide(rq.getStrCI("adminNote"));
                        rr.createdUtc = Utf8ToWide(rq.getStrCI("createdUtc"));
                        if (rr.requestId > 0) g_shop.recoverRequests.push_back(std::move(rr));
                    }
                }
                g_shop.statusText = nage::Tr(L"โหลดรายการกู้คืนไอเทมแล้ว", L"Recovery list loaded", L"已加载物品找回列表");
                g_shop.statusIsError = false;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"โหลดรายการกู้คืนไม่สำเร็จ", L"Failed to load recovery list", L"加载找回列表失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"โหลดรายการกู้คืนไม่สำเร็จ", L"Failed to load recovery list", L"加载找回列表失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        for (int iid : icons) {
            if (g_shop.shuttingDown.load()) break;
            GetShopUI().RequestIconAsync(iid);
        }
    }).detach();
}

void ShopUI::StartBuy(int mallId, int quantity, const std::wstring& giftCharName) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.loading || g_shop.sessionToken.empty()) return;
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = giftCharName.empty() ? std::wstring(nage::Tr(L"กำลังดำเนินการสั่งซื้อ...", L"Processing purchase...", L"正在处理购买...")) : (std::wstring(nage::Tr(L"กำลังส่งของขวัญให้ ", L"Sending gift to ", L"正在赠送礼物给 ")) + giftCharName + L"...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::string body = "{\"mallId\":" + std::to_string(mallId) + ",\"quantity\":" + std::to_string(quantity);
    if (!giftCharName.empty()) {
        body += ",\"giftCharName\":\"" + JsonEscape(WideToUtf8(giftCharName)) + "\"";
    }
    body += "}";

    std::thread([tok = std::move(tok), body = std::move(body), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/buy", body, tok);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.pointsBalance = root.getInt("balanceAfter", g_shop.pointsBalance);
                g_shop.onlinePoints = root.getInt("onlineBalanceAfter", g_shop.onlinePoints);
                if (const JVal* ev = root.get("eventPointsBalanceAfter"); ev && ev->type == JVal::Number) {
                    g_shop.eventPoints = static_cast<int>(ev->i64);
                } else if (const JVal* ev2 = root.get("eventBalanceAfter"); ev2 && ev2->type == JVal::Number) {
                    g_shop.eventPoints = static_cast<int>(ev2->i64);
                }
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"ซื้อสำเร็จ! เข้ากล่องรับของแล้ว", L"Purchase complete! Sent to Inbox", L"购买成功！已发至收件箱") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"สั่งซื้อไม่สำเร็จ", L"Purchase failed", L"购买失败");
                if (msg.empty()) msg = nage::Tr(L"สั่งซื้อไม่สำเร็จ (HTTP ", L"Purchase failed (HTTP ", L"购买失败 (HTTP ") + std::to_wstring(r.status) + L")";
                g_shop.statusText = msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) {
            GetShopUI().StartFetchCatalog();
            GetShopUI().StartFetchMe();
        }
    }).detach();
}

void ShopUI::StartCraft(int recipeId, int charPropId, bool useWarehouse) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.loading || g_shop.sessionToken.empty()) return;
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังดำเนินการคราฟต์ไอเทม...", L"Crafting item...", L"正在合成物品...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::string body = "{\"recipeId\":" + std::to_string(recipeId)
        + ",\"charPropId\":" + std::to_string(charPropId)
        + ",\"useWarehouseMaterials\":" + (useWarehouse ? "true" : "false") + "}";

    std::thread([tok = std::move(tok), body = std::move(body), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/craft", body, tok);
        SecureWipeString(tok);
        bool openBox = false;
        bool refreshMe = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.pointsBalance = root.getInt("pointsBalance", g_shop.pointsBalance);
                g_shop.onlinePoints = root.getInt("onlinePoints", g_shop.onlinePoints);
                g_shop.eventPoints = root.getInt("eventPoints", g_shop.eventPoints);
                bool ok = root.getBool("succeeded", false);
                std::string dMode = root.getStr("deliveryMode");
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? (ok ? nage::Tr(L"คราฟต์สำเร็จ!", L"Craft succeeded!", L"合成成功！") : nage::Tr(L"คราฟต์ไม่สำเร็จ", L"Craft failed", L"合成失败")) : msg;
                g_shop.statusIsError = !ok;
                openBox = ok && (dMode == "online_instant") && IsInWorld();
                refreshMe = true;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"คราฟต์ไม่สำเร็จ", L"Craft failed", L"合成失败");
                if (msg.empty()) msg = nage::Tr(L"คราฟต์ไม่สำเร็จ (HTTP ", L"Craft failed (HTTP ", L"合成失败 (HTTP ") + std::to_wstring(r.status) + L")";
                g_shop.statusText = msg;
                g_shop.statusIsError = true;
            }
        }
        if (openBox && !g_shop.shuttingDown.load()) QueueOpenNativeMileageBox();
        PostShopRefresh(target);
        if (refreshMe && !g_shop.shuttingDown.load()) GetShopUI().StartFetchMe();
    }).detach();
}

void ShopUI::StartBuyVip(int packageId) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.loading || g_shop.sessionToken.empty()) return;
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังสมัคร/ต่ออายุ VIP...", L"Activating/renewing VIP...", L"正在开通/续费 VIP...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::string body = "{\"packageId\":" + std::to_string(packageId) + "}";

    std::thread([tok = std::move(tok), body = std::move(body), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/vip/buy", body, tok);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.isVip = true;
                g_shop.pointsBalance = root.getInt("pointsBalance", g_shop.pointsBalance);
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"เปิดใช้งาน VIP สำเร็จ!", L"VIP activated!", L"VIP 开通成功！") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"ซื้อแพ็กเกจ VIP ไม่สำเร็จ", L"Failed to buy VIP package", L"购买 VIP 套餐失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"ซื้อแพ็กเกจ VIP ไม่สำเร็จ", L"Failed to buy VIP package", L"购买 VIP 套餐失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) {
            GetShopUI().StartFetchMe();
            GetShopUI().StartFetchVip();
        }
    }).detach();
}

void ShopUI::StartClaimMission(int missionId) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.loading || g_shop.sessionToken.empty()) return;
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังรับรางวัลภารกิจ...", L"Claiming mission reward...", L"正在领取任务奖励...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::wstring path = L"/api/ingame-shop/missions/" + std::to_wstring(missionId) + L"/claim";
    std::thread([tok = std::move(tok), path, target]() mutable {
        HttpResp r = HttpRequest(L"POST", path, "{}", tok);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.pointsBalance = root.getInt("pointsBalance", g_shop.pointsBalance);
                g_shop.onlinePoints = root.getInt("onlinePoints", g_shop.onlinePoints);
                g_shop.eventPoints = root.getInt("eventPoints", g_shop.eventPoints);
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"รับรางวัลภารกิจสำเร็จ!", L"Mission reward claimed!", L"任务奖励领取成功！") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"รับรางวัลภารกิจไม่สำเร็จ", L"Failed to claim mission reward", L"领取任务奖励失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"รับรางวัลภารกิจไม่สำเร็จ", L"Failed to claim mission reward", L"领取任务奖励失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) {
            GetShopUI().StartFetchMissions();
            GetShopUI().StartFetchMe();
        }
    }).detach();
}

void ShopUI::StartSubmitRecover(int charPropId, const std::string& backupId, int itemId, int itemCount, const std::wstring& reason) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.loading || g_shop.sessionToken.empty()) return;
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังส่งคำขอกู้คืนไอเทม...", L"Submitting item recovery...", L"正在提交物品找回申请...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::string body = "{\"charPropId\":" + std::to_string(charPropId)
        + ",\"backupId\":\"" + JsonEscape(backupId) + "\""
        + ",\"itemId\":" + std::to_string(itemId)
        + ",\"itemCount\":" + std::to_string(itemCount)
        + ",\"reason\":\"" + JsonEscape(WideToUtf8(reason)) + "\"}";

    std::thread([tok = std::move(tok), body = std::move(body), charPropId, target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/recover", body, tok);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"ส่งคำขอกู้คืนเรียบร้อย รอ GM อนุมัติ", L"Recovery request submitted; pending GM approval", L"找回申请已提交，等待 GM 审核") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"ส่งคำขอกู้คืนไม่สำเร็จ", L"Failed to submit recovery request", L"提交找回申请失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"ส่งคำขอกู้คืนไม่สำเร็จ", L"Failed to submit recovery request", L"提交找回申请失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) {
            GetShopUI().StartFetchRecover(charPropId);
        }
    }).detach();
}

void ShopUI::StartFetchUpgradeBreaks() {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        if (tok.empty()) return;
        g_shop.statusText = nage::Tr(L"กำลังโหลดรายการไอเทมตีแตก...", L"Loading broken items list...", L"正在加载强化碎裂物品列表...");
        g_shop.statusIsError = false;
    }
    std::thread([tok = std::move(tok), target]() mutable {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/upgrade-recovery", "", tok);
        SecureWipeString(tok);
        std::vector<int> icons;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.upgradeRecoveryEnabled = root.getBool("enabled", true);
                g_shop.upgradeRetentionDays = root.getIntCI("retentionDays", 7);
                g_shop.upgradeMinGrade = root.getIntCI("minGrade", 1);
                if (const JVal* w = root.get("wallet"); w && w->type == JVal::Object) {
                    if (w->get("pointsBalance")) g_shop.pointsBalance = w->getIntCI("pointsBalance", g_shop.pointsBalance);
                    if (w->get("onlinePoints")) g_shop.onlinePoints = w->getIntCI("onlinePoints", g_shop.onlinePoints);
                    if (w->get("eventPoints")) g_shop.eventPoints = w->getIntCI("eventPoints", g_shop.eventPoints);
                }
                g_shop.upgradeBreaks.clear();
                if (const JVal* arr = root.get("breaks"); arr && arr->type == JVal::Array) {
                    for (const auto& b : arr->arr) {
                        ShopUpgradeBreak ub;
                        ub.breakId = b.getI64FlexCI("breakId", 0);
                        ub.charPropId = b.getIntCI("charPropId", 0);
                        ub.charName = Utf8ToWide(b.getStrCI("charName"));
                        ub.itemId = b.getIntCI("itemId", 0);
                        ub.itemName = Utf8ToWide(b.getStrCI("itemName"));
                        ub.upgradeGrade = b.getIntCI("upgradeGrade", 0);
                        ub.brokenUtc = Utf8ToWide(b.getStrCI("brokenUtc"));
                        ub.expiresUtc = Utf8ToWide(b.getStrCI("expiresUtc"));
                        ub.remainingHours = b.getIntCI("remainingHours", 0);
                        ub.status = b.getStrCI("status", "expired");
                        ub.feeAmount = b.getIntCI("feeAmount", 0);
                        ub.feeCurrency = b.getStrCI("feeCurrency", "points");
                        ub.canRecover = b.getBool("canRecover", false);
                        ub.deliveryMode = b.getStrCI("deliveryMode", "");
                        if (ub.breakId > 0 && ub.itemId > 0) {
                            icons.push_back(ub.itemId);
                            g_shop.upgradeBreaks.push_back(std::move(ub));
                        }
                    }
                }
                g_shop.statusText = nage::Tr(L"โหลดรายการไอเทมตีแตกแล้ว", L"Broken items list loaded", L"已加载碎裂物品列表");
                g_shop.statusIsError = false;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"โหลดรายการไอเทมตีแตกไม่สำเร็จ", L"Failed to load broken items list", L"加载碎裂物品列表失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"โหลดรายการไอเทมตีแตกไม่สำเร็จ", L"Failed to load broken items list", L"加载碎裂物品列表失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        for (int iid : icons) {
            if (g_shop.shuttingDown.load()) break;
            GetShopUI().RequestIconAsync(iid);
        }
    }).detach();
}

void ShopUI::StartRecoverUpgradeBreak(long long breakId, int charPropId) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.loading || g_shop.sessionToken.empty()) return;
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังกู้คืนไอเทมตีแตก...", L"Recovering broken item...", L"正在找回碎裂物品...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::wstring path = L"/api/ingame-shop/upgrade-recovery/" + std::to_wstring(breakId) + L"/recover";
    std::string body = (charPropId > 0)
        ? ("{\"charPropId\":" + std::to_string(charPropId) + "}")
        : "{}";

    std::thread([tok = std::move(tok), path, body = std::move(body), charPropId, target]() mutable {
        HttpResp r = HttpRequest(L"POST", path, body, tok);
        SecureWipeString(tok);
        bool ok = false;
        bool onlineMail = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                if (root.get("balanceAfter")) g_shop.pointsBalance = root.getIntCI("balanceAfter", g_shop.pointsBalance);
                if (root.get("onlineBalanceAfter")) g_shop.onlinePoints = root.getIntCI("onlineBalanceAfter", g_shop.onlinePoints);
                if (root.get("eventPointsBalanceAfter")) g_shop.eventPoints = root.getIntCI("eventPointsBalanceAfter", g_shop.eventPoints);
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"กู้คืนไอเทมสำเร็จ! ส่งเข้าเมลแล้ว", L"Item recovered! Sent to mail", L"物品找回成功！已发至邮箱") : msg;
                g_shop.statusIsError = false;
                onlineMail = (root.getStrCI("deliveryMode") == "online_mail");
                ok = true;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"กู้คืนไอเทมไม่สำเร็จ", L"Item recovery failed", L"物品找回失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"กู้คืนไอเทมไม่สำเร็จ", L"Item recovery failed", L"物品找回失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) {
            GetShopUI().StartFetchUpgradeBreaks();
            if (onlineMail && charPropId > 0) {
                GetShopUI().StartPullPendingMileage(charPropId);
            }
        }
    }).detach();
}

void ShopUI::StartFetchBosses() {
    HWND target = shopHwnd_;
    std::thread([target]() {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/bosses", "", "");
        if (r.status == 200) {
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            if (JsonParser(s).Parse(root)) {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                ParseBossesInto(root.get("bosses"));
            }
            PostShopRefresh(target);
        } else if (r.status == 401) {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            SecureWipeString(g_shop.sessionToken);
            g_shop.loginId.clear();
            g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
            g_shop.statusIsError = true;
            PostShopRefresh(target);
        }
    }).detach();
}

void ShopUI::StartRedeemCode(const std::wstring& code) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังตรวจสอบโค้ด...", L"Checking code...", L"正在验证兑换码...");
        g_shop.statusIsError = false;
    }
    std::string body = "{\"code\":\"" + JsonEscape(WideToUtf8(code)) + "\"}";
    std::thread([tok = std::move(tok), body = std::move(body), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/redeem", body, tok);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.pointsBalance = root.getInt("pointsBalance", g_shop.pointsBalance);
                g_shop.onlinePoints = root.getInt("onlinePoints", g_shop.onlinePoints);
                g_shop.eventPoints = root.getInt("eventPoints", g_shop.eventPoints);
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"แลกโค้ดสำเร็จ!", L"Code redeemed!", L"兑换成功！") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"แลกโค้ดไม่สำเร็จ", L"Code redemption failed", L"兑换失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"แลกโค้ดไม่สำเร็จ", L"Code redemption failed", L"兑换失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) GetShopUI().StartFetchMe();
    }).detach();
}

void ShopUI::StartDailyCheckin() {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        g_shop.statusText = nage::Tr(L"กำลังเช็คอินรายวัน...", L"Checking in...", L"正在每日签到...");
        g_shop.statusIsError = false;
    }
    std::thread([tok = std::move(tok), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/daily-checkin", "{}", tok);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (r.status == 200 && parsed) {
                g_shop.onlinePoints = root.getInt("onlinePoints", g_shop.onlinePoints);
                g_shop.eventPoints = root.getInt("eventPoints", g_shop.eventPoints);
                g_shop.dailyCheckinStreak = root.getInt("streak", g_shop.dailyCheckinStreak);
                g_shop.checkedInToday = true;
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"เช็คอินสำเร็จ!", L"Check-in successful!", L"签到成功！") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : std::wstring();
                g_shop.statusText = msg.empty() ? nage::Tr(L"เช็คอินไม่สำเร็จ", L"Check-in failed", L"签到失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) GetShopUI().StartFetchMe();
    }).detach();
}

void ShopUI::StartPromoteSHero(int charPropId) {
    if (charPropId <= 0 || g_shop.shuttingDown.load()) return;
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.sessionToken.empty()) {
            g_shop.statusText = nage::Tr(L"กรุณาเข้าสู่ระบบก่อนกดเลื่อนขั้น S-Hero", L"Please log in before promoting to S-Hero", L"请先登录再晋升 S-Hero");
            g_shop.statusIsError = true;
            PostShopRefresh(target);
            return;
        }
        tok = g_shop.sessionToken;
        g_shop.statusText = nage::Tr(L"กำลังเลื่อนขั้น S-Hero...", L"Promoting to S-Hero...", L"正在晋升 S-Hero...");
        g_shop.statusIsError = false;
    }
    PostShopRefresh(target);
    std::string body = "{\"charPropId\":" + std::to_string(charPropId) + "}";
    std::thread([tok = std::move(tok), body = std::move(body), target]() mutable {
        if (g_shop.shuttingDown.load()) {
            SecureWipeString(tok);
            return;
        }
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/promote-shero", body, tok);
        SecureWipeString(tok);
        if (g_shop.shuttingDown.load()) return;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (r.status == 200 && parsed) {
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"เลื่อนขั้นเป็น S-Hero สำเร็จ!", L"Promoted to S-Hero!", L"晋升 S-Hero 成功！") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : std::wstring();
                g_shop.statusText = msg.empty() ? nage::Tr(L"เลื่อนขั้น S-Hero ไม่สำเร็จ", L"S-Hero promotion failed", L"晋升 S-Hero 失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) GetShopUI().StartFetchMe();
    }).detach();
}

void ShopUI::StartClaimLevelReward(int rewardId, int charPropId) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        g_shop.statusText = nage::Tr(L"กำลังรับรางวัลเลเวล...", L"Claiming level reward...", L"正在领取等级奖励...");
        g_shop.statusIsError = false;
    }
    std::wstring path = L"/api/ingame-shop/level-rewards/" + std::to_wstring(rewardId) + L"/claim";
    std::string body = "{\"charPropId\":" + std::to_string(charPropId) + "}";
    std::thread([tok = std::move(tok), path, body, target]() mutable {
        HttpResp r = HttpRequest(L"POST", path, body, tok);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (r.status == 200 && parsed) {
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"รับรางวัลสำเร็จ!", L"Reward claimed!", L"领取奖励成功！") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : std::wstring();
                g_shop.statusText = msg.empty() ? nage::Tr(L"รับรางวัลไม่สำเร็จ", L"Failed to claim reward", L"领取奖励失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) GetShopUI().StartFetchMe();
    }).detach();
}

void ShopUI::StartClaimTopupTier(int tierId) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        g_shop.statusText = nage::Tr(L"กำลังรับรางวัลเติมสะสม...", L"Claiming top-up milestone...", L"正在领取累计充值奖励...");
        g_shop.statusIsError = false;
    }
    std::wstring path = L"/api/ingame-shop/tiers/" + std::to_wstring(tierId) + L"/claim";
    std::thread([tok = std::move(tok), path, target]() mutable {
        HttpResp r = HttpRequest(L"POST", path, "{}", tok);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (r.status == 200 && parsed) {
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"รับรางวัลสำเร็จ!", L"Reward claimed!", L"领取奖励成功！") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : std::wstring();
                g_shop.statusText = msg.empty() ? nage::Tr(L"รับรางวัลไม่สำเร็จ", L"Failed to claim reward", L"领取奖励失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) GetShopUI().StartFetchMe();
    }).detach();
}

void ShopUI::StartOnlinePulse() {
    if (g_shop.shuttingDown.load(std::memory_order_acquire)) return;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
    }
    if (tok.empty()) return;
    if (onlinePulseInFlight_.exchange(true)) return;
    HWND target = shopHwnd_;
    std::thread([this, tok = std::move(tok), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/online-pulse", "{}", tok);
        SecureWipeString(tok);
        if (g_shop.shuttingDown.load(std::memory_order_acquire)) return;
        int nextSec = 900;
        if (r.status == 200) {
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            if (JsonParser(s).Parse(root)) {
                nextSec = std::max(60, root.getInt("nextPulseSec", 900));
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.onlinePoints = root.getInt("onlinePoints", g_shop.onlinePoints);
                if (root.getBool("awarded", false)) {
                    std::wstring msg = Utf8ToWide(root.getStr("message"));
                    g_shop.statusText = msg.empty() ? nage::Tr(L"ได้รับแต้มออนไลน์!", L"Online points received!", L"获得在线点数！") : msg;
                    g_shop.statusIsError = false;
                }
            }
        }
        if (g_shop.shuttingDown.load(std::memory_order_acquire)) return;
        nextOnlinePulseTickMs_.store(GetTickCount64() + static_cast<ULONGLONG>(nextSec) * 1000ULL);
        onlinePulseInFlight_.store(false);
        PostShopRefresh(target);
    }).detach();
}

void ShopUI::StartDeliver(long long inboxId, int charPropId) {
    HWND target = shopHwnd_;
    std::string tok;
    std::wstring activeCharName;
    if (IsInWorld()) {
        activeCharName = AnsiToWideCP874(ReadPlayerState().name);
    }
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.loading || g_shop.sessionToken.empty()) return;
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = nage::Tr(L"กำลังส่งไอเท็มเข้าตัวละคร...", L"Sending item to character...", L"正在发送物品至角色...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::string body = "{\"inboxId\":" + std::to_string(inboxId) + ",\"charPropId\":" + std::to_string(charPropId) + "}";

    std::thread([tok = std::move(tok), body = std::move(body), target, activeCharName]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/deliver", body, tok);
        SecureWipeString(tok);
        bool openNativeBox = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.loading = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                std::string mode = root.getStr("deliveryMode");
                std::wstring targetChar = Utf8ToWide(root.getStr("charName"));
                auto rows = ParseMileageRows(root.get("claimedRows"));
                if (mode == "online_instant" && !rows.empty()) {
                    bool isSameOnlineChar = !activeCharName.empty() && _wcsicmp(activeCharName.c_str(), targetChar.c_str()) == 0;
                    if (isSameOnlineChar) {
                        openNativeBox = true;
                        g_shop.statusText = nage::Tr(L"ส่งเข้ากล่องรับของเกมแล้ว (", L"Sent to in-game inbox (", L"已发送至游戏收件箱（") + std::to_wstring(rows.size()) + nage::Tr(L" ชิ้น) กำลังเปิดหน้าต่างรับของ...", L" items). Opening inbox...", L" 件），正在打开收件箱...");
                    } else {
                        g_shop.statusText = nage::Tr(L"ส่งเข้ากล่องรับของ ", L"Sent to ", L"已发送至 ") + targetChar + nage::Tr(L" แล้ว! สลับตัวนั้นแล้วกด 'เปิดกล่องรับของ'", L"'s inbox! Switch to it and click 'Open Inbox'", L" 的收件箱！请切换角色后点击「打开游戏收件箱」");
                    }
                } else {
                    std::wstring msg = Utf8ToWide(root.getStr("message"));
                    g_shop.statusText = msg.empty() ? nage::Tr(L"ส่งไอเท็มสำเร็จ!", L"Item delivered!", L"物品发送成功！") : msg;
                }
                g_shop.statusIsError = false;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"ส่งไอเท็มไม่สำเร็จ", L"Item delivery failed", L"物品发送失败");
                g_shop.statusText = msg.empty() ? nage::Tr(L"ส่งไอเท็มไม่สำเร็จ", L"Item delivery failed", L"物品发送失败") : msg;
                g_shop.statusIsError = true;
            }
        }
        if (openNativeBox && !g_shop.shuttingDown.load()) {
            QueueOpenNativeMileageBox();
        }
        PostShopRefresh(target);
        if (!g_shop.shuttingDown.load()) {
            GetShopUI().StartFetchMe();
        }
    }).detach();
}

void ShopUI::StartPullPendingMileage(int /*charPropId*/) {
    if (!IsInWorld()) {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.statusText = nage::Tr(L"กรุณาเข้าตัวละครในเกมก่อนกดเปิดกล่องรับของ", L"Please log into a character in-game first", L"请先在游戏中进入角色后再打开收件箱");
        g_shop.statusIsError = true;
        InvalidateRect(shopHwnd_, nullptr, FALSE);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.statusText = nage::Tr(L"กำลังเปิดหน้าต่างกล่องรับของในเกม...", L"Opening in-game inbox...", L"正在打开游戏收件箱...");
        g_shop.statusIsError = false;
    }
    QueueOpenNativeMileageBox();
}

void ShopUI::StartTmwCreate(int amountBaht) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.tmwBusy) return;
        tok = g_shop.sessionToken;
        if (tok.empty()) return;
        g_shop.tmwBusy = true;
        g_shop.statusText = nage::Tr(L"กำลังสร้าง QR พร้อมเพย์ (", L"Generating PromptPay QR (", L"正在生成 PromptPay 二维码（") + FormatNumber(amountBaht) + nage::Tr(L" บาท)...", L" THB)...", L" 泰铢）...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::string body = "{\"amountBaht\":" + std::to_string(amountBaht) + "}";

    std::thread([tok = std::move(tok), body = std::move(body), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/tmw/create", body, tok, 1024 * 1024, 6000, 20000);
        SecureWipeString(tok);

        std::string s(r.body.begin(), r.body.end());
        JVal root;
        bool parsed = JsonParser(s).Parse(root);
        std::unique_ptr<Gdiplus::Bitmap> decodedQr;
        if (r.err.empty() && r.status == 200 && parsed && !g_shop.shuttingDown.load()) {
            decodedQr = DecodeBase64ImageToBitmap(root.getStr("qrBase64"));
        }

        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.tmwBusy = false;
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.tmwIdPay = root.getStr("idPay");
                g_shop.tmwAmountBaht = root.getInt("amountBaht", 0);
                g_shop.tmwExactAmount = Utf8ToWide(root.getStr("amountExact"));
                int timeoutSec = std::max(0, root.getInt("timeOutSec", 600));
                g_shop.tmwTimeOutSec = timeoutSec;
                g_shop.tmwExpireTickMs = timeoutSec > 0 ? (GetTickCount64() + static_cast<ULONGLONG>(timeoutSec) * 1000ULL) : 0;
                g_shop.tmwDummyMode = root.getBool("dummyMode", g_shop.tmwDummyMode);
                g_shop.pointsPerBaht = std::max(1, root.getInt("pointsPerBaht", g_shop.pointsPerBaht));
                std::wstring ppName = Utf8ToWide(root.getStr("promptPayName"));
                std::wstring ppNo = Utf8ToWide(root.getStr("promptPayNo"));
                if (!ppName.empty()) g_shop.promptPayName = std::move(ppName);
                if (!ppNo.empty()) g_shop.promptPayNo = std::move(ppNo);
                if (!g_shop.shuttingDown.load()) {
                    g_shop.qrBitmap = std::move(decodedQr);
                }
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"สร้าง QR สำเร็จ สแกนโอนตามยอดแล้วกด แจ้งการโอนเงิน", L"QR ready! Scan, transfer exact amount, then click Confirm", L"二维码已生成！扫码精确转账后请点击确认付款") : msg;
                g_shop.statusIsError = false;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"สร้าง QR ไม่สำเร็จ", L"Failed to create QR", L"生成二维码失败");
                if (msg.empty()) msg = nage::Tr(L"สร้าง QR ไม่สำเร็จ (HTTP ", L"Failed to create QR (HTTP ", L"生成二维码失败 (HTTP ") + std::to_wstring(r.status) + L")";
                g_shop.statusText = msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
    }).detach();
}

void ShopUI::StartTmwConfirm() {
    HWND target = shopHwnd_;
    std::string tok, idPay;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.tmwBusy || g_shop.sessionToken.empty() || g_shop.tmwIdPay.empty()) return;
        tok = g_shop.sessionToken;
        idPay = g_shop.tmwIdPay;
        g_shop.tmwBusy = true;
        g_shop.statusText = nage::Tr(L"กำลังตรวจสอบยอดโอนจากธนาคาร กรุณารอสักครู่...", L"Verifying bank transfer, please wait...", L"正在核对银行转账，请稍候...");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::string body = "{\"idPay\":\"" + JsonEscape(idPay) + "\"}";

    std::thread([tok = std::move(tok), body = std::move(body), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/tmw/confirm", body, tok, 512 * 1024, 6000, 25000);
        SecureWipeString(tok);
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.tmwBusy = false;
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            bool parsed = JsonParser(s).Parse(root);
            if (!r.err.empty()) {
                g_shop.statusText = r.err;
                g_shop.statusIsError = true;
            } else if (r.status == 200 && parsed) {
                g_shop.pointsBalance = root.getInt("balanceAfter", g_shop.pointsBalance);
                g_shop.tmwIdPay.clear();
                g_shop.tmwAmountBaht = 0;
                g_shop.tmwExactAmount.clear();
                g_shop.tmwTimeOutSec = 0;
                g_shop.tmwExpireTickMs = 0;
                g_shop.qrBitmap.reset();
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? nage::Tr(L"เติมเงินสำเร็จ! พอยต์และยอดสะสมเข้าบัญชีแล้ว", L"Top-up complete! Points credited to account", L"充值成功！点数与累计金额已到账") : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = nage::Tr(L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่", L"Session expired. Please log in again", L"会话已过期，请重新登录商城");
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : nage::Tr(L"ยังไม่พบยอดโอน กรุณารอสักครู่แล้วกดอีกครั้ง", L"Transfer not found yet. Wait a moment and retry", L"暂未检测到转账，请稍候再试");
                if (msg.empty()) msg = nage::Tr(L"ตรวจสอบยอดโอนไม่สำเร็จ (HTTP ", L"Transfer check failed (HTTP ", L"核对转账失败 (HTTP ") + std::to_wstring(r.status) + L")";
                g_shop.statusText = msg;
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) {
            GetShopUI().StartFetchMe();
        }
    }).detach();
}

void ShopUI::StartTmwCancel() {
    HWND target = shopHwnd_;
    std::string tok, idPay;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.tmwBusy || g_shop.tmwIdPay.empty()) return;
        tok = g_shop.sessionToken;
        idPay = g_shop.tmwIdPay;
        g_shop.tmwIdPay.clear();
        g_shop.tmwAmountBaht = 0;
        g_shop.tmwExactAmount.clear();
        g_shop.tmwTimeOutSec = 0;
        g_shop.tmwExpireTickMs = 0;
        g_shop.qrBitmap.reset();
        g_shop.statusText = nage::Tr(L"ยกเลิกรายการ QR แล้ว สามารถเลือกยอดใหม่ได้เลย", L"QR cancelled. You may choose a new amount", L"已取消二维码，可重新选择金额");
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    if (tok.empty()) return;

    std::string body = "{\"idPay\":\"" + JsonEscape(idPay) + "\"}";
    std::thread([tok = std::move(tok), body = std::move(body), target]() mutable {
        HttpRequest(L"POST", L"/api/ingame-shop/tmw/cancel", body, tok, 128 * 1024, 5000, 10000);
        SecureWipeString(tok);
        PostShopRefresh(target);
    }).detach();
}

int ShopUI::GetMaxScroll() const {
    std::lock_guard<std::mutex> lk(g_shop.mtx);
    if (activeCat_ == TAB_TOPUP_QR) return 0;
    RECT area = GetContentArea();
    int viewH = area.bottom - area.top;
    if (activeCat_ == TAB_INBOX) {
        int contentH = 44 + static_cast<int>(g_shop.inbox.size()) * 60;
        return std::max(0, contentH - viewH);
    }
    if (activeCat_ == TAB_REWARDS) {
        int contentH = 42 + 58 + 24 + static_cast<int>(g_shop.levelRewards.size() + g_shop.tiers.size()) * 56 + 44;
        return std::max(0, contentH - viewH);
    }
    if (activeCat_ == TAB_BOSS) {
        int contentH = 20 + static_cast<int>(g_shop.bosses.size()) * 64;
        return std::max(0, contentH - viewH);
    }
    if (activeCat_ == TAB_CRAFT) {
        const char* wantCraft = kCraftCatKeys[std::max(0, std::min(5, craftCatFilter_))];
        int count = 0;
        for (const auto& cr : g_shop.craftRecipes) {
            if (craftCatFilter_ == 0 || cr.category == wantCraft) ++count;
        }
        int contentH = 72 + count * 82 + 12;
        return std::max(0, contentH - viewH);
    }
    if (activeCat_ == TAB_VIP) {
        int contentH = 86 + static_cast<int>(g_shop.vipPackages.size()) * 78 + 16;
        return std::max(0, contentH - viewH);
    }
    if (activeCat_ == TAB_MISSIONS) {
        int contentH = 16 + static_cast<int>(g_shop.missions.size()) * 70 + 16;
        return std::max(0, contentH - viewH);
    }
    if (activeCat_ == TAB_OFFICE) {
        if (officeSubTab_ == 0) {
            int rows = (static_cast<int>(g_shop.officeSlots.size()) + 1) / 2;
            int contentH = 66 + rows * 58 + 16;
            return std::max(0, contentH - viewH);
        } else {
            int brkH = g_shop.upgradeBreaks.empty() ? 34 : static_cast<int>(g_shop.upgradeBreaks.size()) * 60;
            int reqH = g_shop.recoverRequests.empty() ? 0 : (30 + static_cast<int>(g_shop.recoverRequests.size()) * 48);
            int contentH = 66 + brkH + reqH + 16;
            return std::max(0, contentH - viewH);
        }
    }
    int count = 0;
    const char* want = (activeCat_ >= 0 && activeCat_ <= TAB_ONLINE_SHOP) ? kCatKeys[activeCat_] : "all";
    for (const auto& m : g_shop.catalog) {
        if (activeCat_ == 0 || m.category == want) ++count;
    }
    int rows = (count + 1) / 2;
    int contentH = rows * 108 + 12;
    return std::max(0, contentH - viewH);
}

void ShopUI::PaintShop(HDC hdc, const RECT& rc) {
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(mem, bmp));

    // 1. 90s Classic N-Age Upgraded Khaki-Olive Metallic Frame with 3D Bevel & Brass Rivets
    FillVertGrad(mem, rc, COL_FRAME_TOP, COL_FRAME_BOT);
    RECT outerBevel = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevel(mem, outerBevel, COL_FRAME_HI, COL_FRAME_SHAD);
    DrawBorderRect(mem, rc, COL_FRAME_OUTER);
    DrawBrassRivet(mem, 6, 6);
    DrawBrassRivet(mem, rc.right - 7, 6);
    DrawBrassRivet(mem, 6, rc.bottom - 7);
    DrawBrassRivet(mem, rc.right - 7, rc.bottom - 7);

    // 2. Classic Dark Olive Title strip with champagne-gold left accent
    RECT hdr = { 12, 6, rc.right - 12, 30 };
    FillVertGrad(mem, hdr, COL_HDR_TOP, COL_HDR_BOT);
    Draw3DBevel(mem, hdr, COL_FRAME_SHAD, COL_BORDER_DIM);
    DrawBorderRect(mem, hdr, COL_BORDER_DARK);
    RECT hdrAccent = { hdr.left + 1, hdr.top + 1, hdr.left + 4, hdr.bottom - 1 };
    HBRUSH hAccBr = CreateSolidBrush(COL_BORDER_GOLD);
    FillRect(mem, &hdrAccent, hAccBr);
    DeleteObject(hAccBr);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, COL_TEXT_GOLD);
    HFONT oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
    RECT titleRc = { 22, 6, rc.right - 46, 30 };
    DrawTextW(mem, L"N-STATION  •  N-AGE 9.0 SHOP & SYSTEMS (90s)", -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(mem, oldF);

    RECT closeRc = GetCloseBtnRect();
    DrawButton(mem, closeRc, L"X", fontBold_,
        hoverHeaderBtn_ == 3 ? COL_BTN_RED_T : COL_BTN_OLIVE_T,
        hoverHeaderBtn_ == 3 ? COL_BTN_RED_B : COL_BTN_OLIVE_B,
        COL_BORDER_DIM, COL_TEXT_MAIN);

    // 3. Account & Points Bar (LoginID | Pt | OP | EP + [VIP])
    RECT accBar = { 12, 34, rc.right - 12, 65 };
    FillVertGrad(mem, accBar, COL_BG_CARD, COL_BG_DEEP);
    DrawBorderRect(mem, accBar, COL_BORDER_DIM);

    std::wstring loginIdCopy, statusCopy, ppNameCopy, ppNoCopy, tmwExactCopy, vipExpiresCopy, officeCharCopy;
    std::string tmwIdPayCopy;
    int ptsCopy = 0, opCopy = 0, epCopy = 0, vipDaysCopy = 0, vipDiscCopy = 0, vipMultCopy = 1, vipChkOpCopy = 0, vipChkEpCopy = 0;
    int chkStreakCopy = 0, chkOpCopy = 20, totalTopupCopy = 0, seasonTopupCopy = 0, rateCopy = 10, tmwTimeoutCopy = 0;
    bool isLoggedIn = false, isVipCopy = false, statusErr = false, checkedInCopy = false, tmwEnabledCopy = true, tmwDummyCopy = false, tmwBusyCopy = false, officeGameRunCopy = false;
    std::vector<ShopMallItem> filtered;
    std::vector<ShopCraftRecipe> craftCopy;
    std::vector<ShopVipPackage> vipCopy;
    std::vector<ShopMissionEntry> missionsCopy;
    std::vector<ShopOfficeSlot> officeSlotsCopy;
    std::vector<ShopRecoverCandidate> recCandCopy;
    std::vector<ShopRecoverRequest> recReqCopy;
    std::vector<ShopUpgradeBreak> upgBreaksCopy;
    bool upgEnabledCopy = true;
    int upgRetDaysCopy = 7, upgMinGradeCopy = 1;
    std::vector<ShopInboxEntry> inboxCopy;
    std::vector<ShopLevelRewardEntry> levelRewardsCopy;
    std::vector<ShopTopupTierEntry> tiersCopy;
    std::vector<ShopBossEntry> bossesCopy;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        loginIdCopy = g_shop.loginId;
        ptsCopy = g_shop.pointsBalance;
        opCopy = g_shop.onlinePoints;
        epCopy = g_shop.eventPoints;
        isVipCopy = g_shop.isVip;
        vipExpiresCopy = g_shop.vipExpiresUtc;
        vipDaysCopy = g_shop.vipDaysRemaining;
        vipDiscCopy = g_shop.vipDiscountPct;
        vipMultCopy = g_shop.vipOnlineMultiplier;
        vipChkOpCopy = g_shop.vipCheckinBonusOp;
        vipChkEpCopy = g_shop.vipCheckinBonusEp;
        chkStreakCopy = g_shop.dailyCheckinStreak;
        chkOpCopy = g_shop.dailyCheckinOnlinePoints;
        checkedInCopy = g_shop.checkedInToday;
        totalTopupCopy = g_shop.totalTopupBaht;
        seasonTopupCopy = g_shop.seasonTopupBaht;
        rateCopy = std::max(1, g_shop.pointsPerBaht);
        tmwEnabledCopy = g_shop.tmwEnabled;
        tmwDummyCopy = g_shop.tmwDummyMode;
        tmwBusyCopy = g_shop.tmwBusy;
        tmwIdPayCopy = g_shop.tmwIdPay;
        tmwExactCopy = g_shop.tmwExactAmount;
        tmwTimeoutCopy = g_shop.tmwTimeOutSec;
        ppNameCopy = g_shop.promptPayName;
        ppNoCopy = g_shop.promptPayNo;
        isLoggedIn = !g_shop.sessionToken.empty();
        statusCopy = g_shop.statusText.empty() ? nage::Tr(L"กำลังโหลดรายการสินค้า...", L"Loading catalog...", L"正在加载商品列表...") : g_shop.statusText;
        statusErr = g_shop.statusIsError;
        if (activeCat_ >= 0 && activeCat_ <= TAB_ONLINE_SHOP) {
            const char* want = kCatKeys[activeCat_];
            for (const auto& m : g_shop.catalog) {
                if (activeCat_ == 0 || m.category == want) filtered.push_back(m);
            }
        }
        const char* wantCraft = kCraftCatKeys[std::max(0, std::min(5, craftCatFilter_))];
        for (const auto& cr : g_shop.craftRecipes) {
            if (craftCatFilter_ == 0 || cr.category == wantCraft) craftCopy.push_back(cr);
        }
        vipCopy = g_shop.vipPackages;
        missionsCopy = g_shop.missions;
        officeSlotsCopy = g_shop.officeSlots;
        officeGameRunCopy = g_shop.officeGameRunning;
        officeCharCopy = g_shop.officeCharName;
        recCandCopy = g_shop.recoverCandidates;
        recReqCopy = g_shop.recoverRequests;
        upgBreaksCopy = g_shop.upgradeBreaks;
        upgEnabledCopy = g_shop.upgradeRecoveryEnabled;
        upgRetDaysCopy = g_shop.upgradeRetentionDays;
        upgMinGradeCopy = g_shop.upgradeMinGrade;
        inboxCopy = g_shop.inbox;
        levelRewardsCopy = g_shop.levelRewards;
        tiersCopy = g_shop.tiers;
        bossesCopy = g_shop.bosses;
    }

    int accRight = isVipCopy ? (SHOP_W - 410) : (SHOP_W - 364);
    RECT accTextRc = { 20, 36, accRight, 63 };
    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
    int selCharHero = 0;
    bool selCharPendingSHero = false;
    {
        int selCid = GetSelectedCharPropId();
        std::wstring onlineName = IsInWorld() ? AnsiToWideCP874(ReadPlayerState().name) : L"";
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        bool matched = false;
        if (selCid > 0) {
            for (const auto& ce : g_shop.characters) {
                if (ce.charPropId == selCid) {
                    selCharHero = ce.hero;
                    selCharPendingSHero = ce.pendingSHero;
                    matched = true;
                    break;
                }
            }
        }
        if (!matched && !onlineName.empty()) {
            for (const auto& ce : g_shop.characters) {
                if (_wcsicmp(ce.charName.c_str(), onlineName.c_str()) == 0) {
                    selCharHero = ce.hero;
                    selCharPendingSHero = ce.pendingSHero;
                    matched = true;
                    break;
                }
            }
        }
        if (!matched && !g_shop.characters.empty()) {
            selCharHero = g_shop.characters[0].hero;
            selCharPendingSHero = g_shop.characters[0].pendingSHero;
        }
    }
    if (isLoggedIn) {
        SetTextColor(mem, COL_TEXT_GOLD);
        std::wstring line = loginIdCopy + L" | " + FormatNumber(ptsCopy) + L" Pt | " + FormatNumber(opCopy) + L" OP | " + FormatNumber(epCopy) + L" EP";
        DrawTextW(mem, line.c_str(), -1, &accTextRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (isVipCopy) {
            RECT vipPill = { SHOP_W - 406, 40, SHOP_W - 364, 60 };
            HBRUSH vb = CreateSolidBrush(COL_BTN_GOLD_B);
            FillRect(mem, &vipPill, vb);
            DeleteObject(vb);
            DrawBorderRect(mem, vipPill, COL_BORDER_GOLD);
            SelectObject(mem, fontSmall_);
            SetTextColor(mem, RGB(255, 252, 234));
            DrawTextW(mem, L"[VIP]", -1, &vipPill, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    } else {
        SetTextColor(mem, COL_TEXT_MUTED);
        DrawTextW(mem, nage::Tr(L"ยังไม่ได้เข้าสู่ระบบ • กดเข้าสู่ระบบเพื่อใช้งาน", L"Not logged in • Click Login to start", L"尚未登录 • 请点击登录使用"), -1, &accTextRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    SelectObject(mem, oldF);

    bool alreadySHero = (selCharHero >= 2);
    const wchar_t* sHeroLabel = alreadySHero ? nage::Tr(L"S-HERO แล้ว", L"S-HERO", L"已是 S-HERO") : (selCharPendingSHero ? nage::Tr(L"รอออกเกม", L"Relog Req.", L"待重登") : nage::Tr(L"เลื่อน S-Hero", L"S-Hero Up", L"晋升 S-Hero"));
    COLORREF sHeroTop = alreadySHero ? COL_BTN_GOLD_B : (selCharPendingSHero ? COL_BTN_CYAN_T : (hoverHeaderBtn_ == 5 ? COL_BTN_CYAN_T : RGB(104, 68, 134)));
    COLORREF sHeroBot = alreadySHero ? RGB(74, 58, 22) : (selCharPendingSHero ? COL_BTN_CYAN_B : (hoverHeaderBtn_ == 5 ? COL_BTN_CYAN_B : RGB(66, 38, 92)));
    COLORREF sHeroBdr = alreadySHero ? COL_BORDER_GOLD : COL_FRAME_HI;
    DrawButton(mem, GetHeaderSHeroRect(), sHeroLabel, fontSmall_, sHeroTop, sHeroBot, sHeroBdr, COL_TEXT_MAIN, alreadySHero || selCharPendingSHero);

    bool topupActive = (activeCat_ == TAB_TOPUP_QR);
    DrawButton(mem, GetHeaderTopupRect(), nage::Tr(L"เติมเงิน QR", L"Top-up QR", L"扫码充值"), fontBold_,
        (topupActive || hoverHeaderBtn_ == 4) ? COL_BTN_GOLD_T : COL_BTN_OLIVE_T,
        (topupActive || hoverHeaderBtn_ == 4) ? COL_BTN_GOLD_B : COL_BTN_OLIVE_B,
        topupActive ? COL_FRAME_HI : COL_BORDER_GOLD,
        COL_TEXT_MAIN, topupActive);
    DrawButton(mem, GetHeaderRefreshRect(), nage::Tr(L"รีเฟรช", L"Refresh", L"刷新"), fontSmall_,
        hoverHeaderBtn_ == 1 ? RGB(142, 130, 86) : COL_BTN_OLIVE_T,
        hoverHeaderBtn_ == 1 ? RGB(94, 86, 54)   : COL_BTN_OLIVE_B,
        COL_BORDER_DIM, COL_TEXT_MAIN);
    DrawButton(mem, GetHeaderAuthRect(), isLoggedIn ? nage::Tr(L"เปลี่ยนไอดี", L"Switch ID", L"切换账号") : nage::Tr(L"เข้าสู่ระบบ", L"Login", L"登录"), fontBold_,
        isLoggedIn ? COL_BTN_OLIVE_T : COL_BTN_CYAN_T,
        isLoggedIn ? COL_BTN_OLIVE_B : COL_BTN_CYAN_B,
        COL_FRAME_HI, COL_TEXT_MAIN);

    // 4. Left Category Rail (x=12..152, y=70..562)
    RECT railBox = { RAIL_X, 70, RAIL_X + RAIL_W, SHOP_H - 34 };
    FillVertGrad(mem, railBox, COL_HDR_TOP, COL_BG_DEEP);
    DrawBorderRect(mem, railBox, COL_BORDER_DIM);

    int pendingInboxRail = 0;
    int availBreaksRail = 0;
    for (const auto& ie : inboxCopy) {
        if (ie.status == "pending") ++pendingInboxRail;
    }
    for (const auto& ub : upgBreaksCopy) {
        if (ub.canRecover) ++availBreaksRail;
    }

    // Subtle divider lines between grouped rail sections
    HPEN railDiv = CreatePen(PS_SOLID, 1, COL_BORDER_DIM);
    HPEN oldRailPen = static_cast<HPEN>(SelectObject(mem, railDiv));
    MoveToEx(mem, RAIL_X + 10, 74 + 7 * 29 + 3, nullptr);
    LineTo(mem, RAIL_X + RAIL_W - 10, 74 + 7 * 29 + 3);
    MoveToEx(mem, RAIL_X + 10, 74 + 12 * 29 + 13, nullptr);
    LineTo(mem, RAIL_X + RAIL_W - 10, 74 + 12 * 29 + 13);
    SelectObject(mem, oldRailPen);
    DeleteObject(railDiv);

    for (int i = 0; i < TAB_COUNT; ++i) {
        RECT tr = GetTabRect(i);
        bool active = (i == activeCat_);
        bool hov = (i == hoverTabIdx_);
        DrawButton(mem, tr, nage::Tr(kCatLabels[i].th, kCatLabels[i].en, kCatLabels[i].zh), active ? fontBold_ : fontSmall_,
            active ? COL_BTN_CYAN_T : (hov ? RGB(74, 68, 46) : COL_BG_CARD),
            active ? COL_BTN_CYAN_B : (hov ? RGB(50, 46, 32) : COL_BG_DEEP),
            active ? COL_FRAME_HI : COL_BORDER_DIM,
            active ? RGB(255, 252, 240) : COL_TEXT_MAIN, active);
        if (active) {
            RECT bar = { tr.left + 1, tr.top + 2, tr.left + 4, tr.bottom - 2 };
            HBRUSH b = CreateSolidBrush(COL_BORDER_GOLD);
            FillRect(mem, &bar, b);
            DeleteObject(b);
        }
        int rBadge = (i == TAB_INBOX) ? pendingInboxRail : ((i == TAB_OFFICE) ? availBreaksRail : 0);
        if (rBadge > 0) {
            RECT br = { tr.right - 22, tr.top + 4, tr.right - 4, tr.bottom - 4 };
            HBRUSH bb = CreateSolidBrush(i == TAB_INBOX ? COL_BTN_RED_T : COL_BTN_GOLD_T);
            FillRect(mem, &br, bb);
            DeleteObject(bb);
            HFONT pf = static_cast<HFONT>(SelectObject(mem, fontSmall_));
            SetTextColor(mem, RGB(255, 255, 255));
            wchar_t btxt[8];
            std::swprintf(btxt, 8, L"%d", rBadge > 99 ? 99 : rBadge);
            DrawTextW(mem, btxt, -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, pf);
        }
    }

    // 5. Recessed Content Well
    RECT area = GetContentArea();
    HBRUSH wellBr = CreateSolidBrush(COL_BG_DEEP);
    FillRect(mem, &area, wellBr);
    DeleteObject(wellBr);
    DrawBorderRect(mem, area, COL_BORDER_DIM);

    int maxScrollDraw = GetMaxScroll();
    if (scrollY_ > maxScrollDraw) scrollY_ = maxScrollDraw;
    if (scrollY_ < 0) scrollY_ = 0;

    int ocx = SHOP_W / 2;
    if (loginOverlayOpen_) {
        RECT box = { ocx - 165, 186, ocx + 165, 374 };
        FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
        DrawBorderRect(mem, box, COL_FRAME_HI);
        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
        SetTextColor(mem, COL_TEXT_CYAN);
        RECT hRc = { box.left + 14, box.top + 12, box.right - 14, box.top + 36 };
        DrawTextW(mem, nage::Tr(L"เข้าสู่ระบบร้านค้าพ้อยต์ (ไอดีเกม N-Age)", L"Point Shop Login (N-Age Game ID)", L"点数商城登录（N-Age 游戏账号）"), -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, fontMain_);
        SetTextColor(mem, COL_TEXT_MAIN);
        RECT l1 = { box.left + 10, 238, ocx - 86, 262 };
        DrawTextW(mem, nage::Tr(L"ไอดีเกม:", L"Game ID:", L"游戏账号:"), -1, &l1, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        RECT l2 = { box.left + 10, 282, ocx - 86, 306 };
        DrawTextW(mem, nage::Tr(L"รหัสผ่าน:", L"Password:", L"密码:"), -1, &l2, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, oldF);
    } else if (redeemOverlayOpen_) {
        RECT box = { ocx - 165, 198, ocx + 165, 366 };
        FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
        DrawBorderRect(mem, box, COL_BORDER_GOLD);
        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
        SetTextColor(mem, COL_TEXT_GOLD);
        RECT hRc = { box.left + 14, box.top + 14, box.right - 14, box.top + 38 };
        DrawTextW(mem, nage::Tr(L"REDEEM CODE  •  กรอกโค้ดรับของรางวัล", L"REDEEM CODE  •  Enter Reward Code", L"REDEEM CODE  •  输入礼包兑换码"), -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, fontSmall_);
        SetTextColor(mem, COL_TEXT_MUTED);
        RECT sRc = { box.left + 14, box.top + 42, box.right - 14, box.top + 62 };
        DrawTextW(mem, nage::Tr(L"ใส่รหัสโค้ดกิจกรรม เช่น WELCOME2026 (A-Z, 0-9)", L"Enter event code e.g. WELCOME2026 (A-Z, 0-9)", L"请输入活动兑换码 如 WELCOME2026 (A-Z, 0-9)"), -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, oldF);
    } else if (giftOverlayOpen_) {
        RECT box = { ocx - 165, 194, ocx + 165, 370 };
        FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
        DrawBorderRect(mem, box, COL_FRAME_HI);
        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
        SetTextColor(mem, COL_TEXT_CYAN);
        RECT hRc = { box.left + 14, box.top + 14, box.right - 14, box.top + 38 };
        DrawTextW(mem, nage::Tr(L"ส่งของขวัญให้เพื่อน (Gift)", L"Send Gift to Friend", L"赠送礼物给好友"), -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, fontSmall_);
        SetTextColor(mem, COL_TEXT_MAIN);
        const wchar_t* curUnit = (giftCurrencyType_ == "online") ? L" OP)" : (giftCurrencyType_ == "event" ? L" EP)" : L" Pt)");
        std::wstring info = giftItemTitle_ + L" (" + FormatNumber(giftItemPrice_) + curUnit;
        RECT sRc = { box.left + 14, box.top + 42, box.right - 14, box.top + 62 };
        DrawTextW(mem, info.c_str(), -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SetTextColor(mem, COL_TEXT_MUTED);
        RECT lRc = { box.left + 14, box.top + 62, box.right - 14, box.top + 78 };
        DrawTextW(mem, nage::Tr(L"ระบุชื่อตัวละครผู้รับที่ต้องการส่งให้:", L"Enter recipient character name:", L"请输入接收礼物的好友角色名:"), -1, &lRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, oldF);
    } else if (recoverOverlayOpen_) {
        RECT box = { ocx - 165, 194, ocx + 165, 370 };
        FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
        DrawBorderRect(mem, box, COL_BORDER_GOLD);
        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
        SetTextColor(mem, COL_TEXT_GOLD);
        RECT hRc = { box.left + 14, box.top + 14, box.right - 14, box.top + 38 };
        if (breakConfirmOpen_) {
            DrawTextW(mem, nage::Tr(L"ยืนยันกู้คืนไอเทมตีแตก", L"Confirm Broken Item Recovery", L"确认找回强化碎裂物品"), -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, fontBold_);
            SetTextColor(mem, COL_TEXT_MAIN);
            std::wstring info = breakConfirmItemName_ + L" (+" + std::to_wstring(breakConfirmGrade_) + L")";
            RECT sRc = { box.left + 14, box.top + 48, box.right - 14, box.top + 70 };
            DrawTextW(mem, info.c_str(), -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, fontMain_);
            SetTextColor(mem, COL_TEXT_CYAN);
            std::wstring curLbl = (breakConfirmCurrency_ == "online") ? L"OP" : ((breakConfirmCurrency_ == "event") ? L"EP" : L"Pt");
            std::wstring feeLine = nage::Tr(L"ค่ากู้คืน: ", L"Recovery Fee: ", L"找回费用: ") + std::to_wstring(breakConfirmFee_) + L" " + curLbl;
            RECT fRc = { box.left + 14, box.top + 74, box.right - 14, box.top + 94 };
            DrawTextW(mem, feeLine.c_str(), -1, &fRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, fontSmall_);
            SetTextColor(mem, COL_TEXT_OK);
            RECT dRc = { box.left + 14, box.top + 96, box.right - 14, box.top + 114 };
            DrawTextW(mem, nage::Tr(L"ระบบจะส่งไอเทมเข้าเมลตัวละครทันที", L"Item will be sent to character mail immediately", L"物品将立即发送至角色邮箱"), -1, &dRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            DrawTextW(mem, nage::Tr(L"ส่งคำขอกู้คืนไอเทม (RECOVER ITEM)", L"Submit Recovery Request (RECOVER ITEM)", L"提交物品找回申请 (RECOVER ITEM)"), -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, fontSmall_);
            SetTextColor(mem, COL_TEXT_MAIN);
            std::wstring info = recItemName_ + L" x" + std::to_wstring(recItemCount_);
            RECT sRc = { box.left + 14, box.top + 42, box.right - 14, box.top + 62 };
            DrawTextW(mem, info.c_str(), -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetTextColor(mem, COL_TEXT_MUTED);
            RECT lRc = { box.left + 14, box.top + 62, box.right - 14, box.top + 78 };
            DrawTextW(mem, nage::Tr(L"ระบุสาเหตุ/ช่วงเวลาที่ไอเทมสูญหาย:", L"Specify reason / time item was lost:", L"请说明物品丢失原因及时间:"), -1, &lRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(mem, oldF);
    } else {
        HRGN clip = CreateRectRgn(area.left + 2, area.top + 2, area.right - 2, area.bottom - 2);
        SelectClipRgn(mem, clip);
        {
        Gdiplus::Graphics gfx(mem);
        gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);

        if (activeCat_ == TAB_TOPUP_QR) {
            if (!isLoggedIn) {
                RECT box = { area.left + 44, area.top + 74, area.right - 44, area.top + 276 };
                FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
                DrawBorderRect(mem, box, COL_FRAME_HI);
                oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
                SetTextColor(mem, COL_TEXT_GOLD);
                RECT t1 = { box.left + 16, box.top + 22, box.right - 16, box.top + 48 };
                DrawTextW(mem, nage::Tr(L"เติมเงินพร้อมเพย์ QR อัตโนมัติ (N-Age 9.0)", L"Auto PromptPay QR Top-up (N-Age 9.0)", L"PromptPay 二维码自动充值 (N-Age 9.0)"), -1, &t1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, fontMain_);
                SetTextColor(mem, COL_TEXT_MAIN);
                RECT t2 = { box.left + 20, box.top + 54, box.right - 20, box.top + 116 };
                DrawTextW(mem, nage::Tr(L"กรุณาเข้าสู่ระบบร้านค้าด้วยไอดีเกม N-Age ก่อนสร้าง QR Code\nเมื่อโอนและกดแจ้งโอน ระบบจะเติมพอยต์และบันทึกประวัติให้ทันที", L"Please log in with your N-Age Game ID before creating a QR Code.\nPoints and top-up history update right after transfer confirmation.", L"生成二维码前请先使用 N-Age 游戏账号登录商城\n转账并点击确认付款后，系统将立即发放点数并记录累计金额"), -1, &t2, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
                DrawButton(mem, GetTopupLoginBtnRect(), nage::Tr(L"เข้าสู่ระบบเพื่อเติมเงิน", L"Login to Top-up", L"登录以充值"), fontBold_,
                    hoverTopupCtrl_ == 14 ? COL_BTN_GOLD_T : COL_BTN_CYAN_T,
                    hoverTopupCtrl_ == 14 ? COL_BTN_GOLD_B : COL_BTN_CYAN_B,
                    COL_FRAME_HI, COL_TEXT_MAIN);
            } else {
                RECT infoBar = { area.left + 8, area.top + 8, area.right - 8, area.top + 38 };
                FillVertGrad(mem, infoBar, COL_BG_CARD, COL_BG_DEEP);
                DrawBorderRect(mem, infoBar, COL_BORDER_DIM);

                oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
                SetTextColor(mem, COL_TEXT_GOLD);
                std::wstring infoLine = nage::Tr(L"1 บาท = ", L"1 THB = ", L"1 泰铢 = ") + FormatNumber(rateCopy) + nage::Tr(L" Pt  •  สะสมรอบนี้: ", L" Pt  •  Season: ", L" 点  •  本季累计: ")
                    + FormatNumber(seasonTopupCopy) + nage::Tr(L" ฿  •  รวม: ", L" THB  •  Total: ", L" 泰铢  •  总计: ") + FormatNumber(totalTopupCopy) + nage::Tr(L" ฿", L" THB", L" 泰铢");
                RECT infoTxt = { infoBar.left + 8, infoBar.top, infoBar.right - 102, infoBar.bottom };
                DrawTextW(mem, infoLine.c_str(), -1, &infoTxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                RECT badgeRc = { infoBar.right - 96, infoBar.top + 5, infoBar.right - 6, infoBar.bottom - 5 };
                HBRUSH bb = CreateSolidBrush(tmwDummyCopy ? COL_BTN_RED_B : RGB(48, 76, 40));
                FillRect(mem, &badgeRc, bb);
                DeleteObject(bb);
                DrawBorderRect(mem, badgeRc, tmwDummyCopy ? COL_TEXT_ERR : COL_TEXT_OK);
                SetTextColor(mem, COL_TEXT_MAIN);
                DrawTextW(mem, tmwDummyCopy ? L"DUMMY TEST" : L"PromptPay QR", -1, &badgeRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);

                RECT leftCard = { area.left + 8, area.top + 44, area.left + 266, area.bottom - 8 };
                FillVertGrad(mem, leftCard, COL_BG_CARD, COL_BG_DEEP);
                DrawBorderRect(mem, leftCard, COL_BORDER_DIM);

                int selIdx = (selectedTopupIdx_ >= 0 && selectedTopupIdx_ < 9) ? selectedTopupIdx_ : 1;
                int selBaht = kTopupPresets[selIdx];
                int selPts = selBaht * rateCopy;

                oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                SetTextColor(mem, COL_TEXT_CYAN);
                RECT lh1 = { leftCard.left + 8, leftCard.top + 6, leftCard.right - 74, leftCard.top + 28 };
                DrawTextW(mem, nage::Tr(L"เลือกยอดเติมเงิน (บาท)", L"Select Top-up (THB)", L"选择充值金额 (泰铢)"), -1, &lh1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                SetTextColor(mem, COL_TEXT_OK);
                std::wstring previewTop = nage::Tr(L"รับ ", L"Get ", L"获得 ") + FormatNumber(selPts) + L" Pt";
                RECT lh2 = { leftCard.right - 82, leftCard.top + 6, leftCard.right - 8, leftCard.top + 28 };
                DrawTextW(mem, previewTop.c_str(), -1, &lh2, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);

                for (int i = 0; i < 9; ++i) {
                    RECT pr = GetTopupPresetRect(i);
                    bool isSel = (i == selIdx);
                    bool isHov = (hoverTopupCtrl_ == i + 1);
                    std::wstring lbl = FormatNumber(kTopupPresets[i]);
                    DrawButton(mem, pr, lbl.c_str(), isSel ? fontBold_ : fontMain_,
                        isSel ? COL_BTN_GOLD_T : (isHov ? COL_BG_CARD_HI : COL_BTN_OLIVE_T),
                        isSel ? COL_BTN_GOLD_B : (isHov ? COL_BG_CARD : COL_BTN_OLIVE_B),
                        isSel ? COL_FRAME_HI : COL_BORDER_DIM,
                        COL_TEXT_MAIN, isSel);
                }

                RECT sumBox = { leftCard.left + 8, area.top + 206, leftCard.right - 8, area.top + 256 };
                HBRUSH sb = CreateSolidBrush(COL_BG_EDIT);
                FillRect(mem, &sumBox, sb);
                DeleteObject(sb);
                DrawBorderRect(mem, sumBox, COL_BORDER_DIM);

                oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                SetTextColor(mem, COL_TEXT_GOLD);
                std::wstring sumLine1 = nage::Tr(L"เติม ", L"Pay ", L"充值 ") + FormatNumber(selBaht) + nage::Tr(L" บาท → รับ ", L" THB → Get ", L" 泰铢 → 获得 ") + FormatNumber(selPts) + nage::Tr(L" พอยต์", L" Pt", L" 点");
                RECT sl1 = { sumBox.left + 6, sumBox.top + 6, sumBox.right - 6, sumBox.top + 26 };
                DrawTextW(mem, sumLine1.c_str(), -1, &sl1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, fontSmall_);
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT sl2 = { sumBox.left + 6, sumBox.top + 28, sumBox.right - 6, sumBox.bottom - 4 };
                DrawTextW(mem, nage::Tr(L"บันทึกประวัติ + นับยอดสะสมอัตโนมัติ", L"Auto-records history + top-up milestones", L"自动记录历史并计入累计充值"), -1, &sl2, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);

                bool canCreate = tmwEnabledCopy && !tmwBusyCopy;
                DrawButton(mem, GetTopupCreateBtnRect(),
                    tmwBusyCopy ? nage::Tr(L"กำลังติดต่อระบบ...", L"Contacting server...", L"正在连接服务器...") : nage::Tr(L"สร้าง QR Code พร้อมเพย์", L"Generate PromptPay QR", L"生成 PromptPay 二维码"), fontBold_,
                    !canCreate ? COL_BG_EDIT : (hoverTopupCtrl_ == 10 ? COL_BTN_CYAN_T : COL_BTN_GOLD_T),
                    !canCreate ? COL_BG_DEEP : (hoverTopupCtrl_ == 10 ? COL_BTN_CYAN_B : COL_BTN_GOLD_B),
                    canCreate ? COL_FRAME_HI : COL_BORDER_DIM,
                    canCreate ? COL_TEXT_MAIN : COL_TEXT_MUTED);

                DrawButton(mem, GetTopupRefreshBtnRect(), nage::Tr(L"รีเฟรชยอดพอยต์ / ยอดสะสม", L"Refresh Points / Milestones", L"刷新点数 / 累计金额"), fontSmall_,
                    hoverTopupCtrl_ == 11 ? COL_BG_CARD_HI : COL_BTN_OLIVE_T,
                    hoverTopupCtrl_ == 11 ? COL_BG_CARD : COL_BTN_OLIVE_B,
                    COL_BORDER_DIM, COL_TEXT_MAIN);

                oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT noteRc = { leftCard.left + 8, area.top + 338, leftCard.right - 8, leftCard.bottom - 6 };
                DrawTextW(mem, nage::Tr(L"* ช่วง 00:00-02:00 ธนาคารปรับปรุงระบบ\n* หลังโอนเสร็จกด แจ้งการโอนเงิน ด้านขวา", L"* Bank maintenance: 00:00-02:00\n* Click Confirm Transfer on the right after paying", L"* 00:00-02:00 为银行维护时段\n* 转账后请点击右侧确认付款"), -1, &noteRc, DT_LEFT | DT_WORDBREAK);
                SelectObject(mem, oldF);

                RECT rightCard = { area.left + 274, area.top + 44, area.right - 8, area.bottom - 8 };
                FillVertGrad(mem, rightCard, COL_BG_CARD, COL_BG_DEEP);
                DrawBorderRect(mem, rightCard, COL_BORDER_DIM);

                int qrCx = (rightCard.left + rightCard.right) / 2;
                RECT qrFrame = { qrCx - 80, area.top + 54, qrCx + 80, area.top + 214 };
                HBRUSH wBr = CreateSolidBrush(RGB(255, 255, 255));
                FillRect(mem, &qrFrame, wBr);
                DeleteObject(wBr);
                DrawBorderRect(mem, qrFrame, COL_FRAME_HI);

                bool drewQr = false;
                {
                    std::lock_guard<std::mutex> lk(g_shop.mtx);
                    if (g_shop.qrBitmap) {
                        gfx.SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
                        gfx.DrawImage(g_shop.qrBitmap.get(), qrFrame.left + 6, qrFrame.top + 6, 148, 148);
                        gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                        drewQr = true;
                    }
                }
                if (!drewQr) {
                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, RGB(24, 58, 108));
                    RECT qrTxt = { qrFrame.left + 8, qrFrame.top + 8, qrFrame.right - 8, qrFrame.bottom - 8 };
                    const wchar_t* ph = !tmwEnabledCopy
                        ? nage::Tr(L"ระบบเติมเงิน QR\nปิดใช้งานชั่วคราว", L"QR Top-up\nTemporarily Disabled", L"二维码充值\n暂未开启")
                        : (tmwBusyCopy ? nage::Tr(L"กำลังสร้าง QR Code\nกรุณารอสักครู่...", L"Generating QR Code\nPlease wait...", L"正在生成二维码\n请稍候...") : nage::Tr(L"เลือกยอดเงินด้านซ้าย\nแล้วกด สร้าง QR Code", L"Select amount on left\nand click Generate QR", L"请在左侧选择金额\n并点击生成二维码"));
                    DrawTextW(mem, ph, -1, &qrTxt, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                    SelectObject(mem, oldF);
                }

                bool hasActiveQr = !tmwIdPayCopy.empty();
                if (hasActiveQr) {
                    oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
                    SetTextColor(mem, COL_TEXT_GOLD);
                    RECT q1 = { rightCard.left + 6, area.top + 220, rightCard.right - 6, area.top + 242 };
                    std::wstring exactLbl = nage::Tr(L"โอนตรงยอด: ", L"Exact Amount: ", L"精确转账: ") + tmwExactCopy + nage::Tr(L" บาท", L" THB", L" 泰铢");
                    DrawTextW(mem, exactLbl.c_str(), -1, &q1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_MAIN);
                    RECT q2 = { rightCard.left + 6, area.top + 242, rightCard.right - 6, area.top + 260 };
                    std::wstring accLbl = std::wstring(nage::Tr(L"ชื่อบัญชี: ", L"Account: ", L"账户名: ")) + (ppNameCopy.empty() ? nage::Tr(L"พร้อมเพย์อัตโนมัติ", L"Auto PromptPay", L"自动 PromptPay") : ppNameCopy);
                    DrawTextW(mem, accLbl.c_str(), -1, &q2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontBold_);
                    RECT q3 = { rightCard.left + 6, area.top + 260, rightCard.right - 6, area.top + 278 };
                    if (tmwTimeoutCopy > 0) {
                        SetTextColor(mem, COL_TEXT_OK);
                        std::wstring cd = nage::Tr(L"เหลือเวลา ", L"Time left ", L"剩余时间 ") + FormatCountdownMMSS(tmwTimeoutCopy) + L" • #" + Utf8ToWide(tmwIdPayCopy);
                        DrawTextW(mem, cd.c_str(), -1, &q3, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    } else {
                        SetTextColor(mem, COL_TEXT_ERR);
                        DrawTextW(mem, nage::Tr(L"QR หมดเวลาแล้ว กรุณายกเลิกแล้วสร้างใหม่", L"QR expired. Please cancel and recreate", L"二维码已过期，请取消后重新生成"), -1, &q3, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    }
                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_ERR);
                    RECT q4 = { rightCard.left + 6, area.top + 278, rightCard.right - 6, area.top + 296 };
                    DrawTextW(mem, nage::Tr(L"** โอนให้ตรงยอดสตางค์ที่แสดงเท่านั้น **", L"** Transfer the exact satang amount shown **", L"** 请务必按显示的小数金额精确转账 **"), -1, &q4, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                } else {
                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_MAIN);
                    RECT q1 = { rightCard.left + 6, area.top + 226, rightCard.right - 6, area.top + 246 };
                    std::wstring accLbl = std::wstring(nage::Tr(L"บัญชีรับโอน: ", L"Recipient: ", L"收款账户: ")) + (ppNameCopy.empty() ? nage::Tr(L"พร้อมเพย์อัตโนมัติ", L"Auto PromptPay", L"自动 PromptPay") : ppNameCopy);
                    DrawTextW(mem, accLbl.c_str(), -1, &q1, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_MUTED);
                    RECT q2 = { rightCard.left + 6, area.top + 248, rightCard.right - 6, area.top + 266 };
                    std::wstring noLbl = nage::Tr(L"พร้อมเพย์: ", L"PromptPay: ", L"PromptPay: ") + (ppNoCopy.empty() ? L"-" : ppNoCopy);
                    DrawTextW(mem, noLbl.c_str(), -1, &q2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SetTextColor(mem, COL_TEXT_CYAN);
                    RECT q3 = { rightCard.left + 6, area.top + 270, rightCard.right - 6, area.top + 290 };
                    DrawTextW(mem, nage::Tr(L"รองรับทุกแอปธนาคาร • ทรูมันนี่วอเลท", L"All Thai Bank Apps • TrueMoney Wallet", L"支持所有泰国银行 App • TrueMoney"), -1, &q3, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                }

                bool canConfirm = hasActiveQr && !tmwBusyCopy;
                DrawButton(mem, GetTopupConfirmBtnRect(),
                    tmwBusyCopy && hasActiveQr ? nage::Tr(L"กำลังตรวจสอบ...", L"Checking...", L"正在核对...") : nage::Tr(L"แจ้งการโอนเงิน (ตรวจยอด)", L"Confirm Transfer (Verify)", L"确认已付款（核对账单）"), fontBold_,
                    !canConfirm ? COL_BG_EDIT : (hoverTopupCtrl_ == 12 ? COL_BTN_GREEN_T : COL_BTN_GREEN_T),
                    !canConfirm ? COL_BG_DEEP : COL_BTN_GREEN_B,
                    canConfirm ? COL_FRAME_HI : COL_BORDER_DIM,
                    canConfirm ? COL_TEXT_MAIN : COL_TEXT_MUTED);

                DrawButton(mem, GetTopupCancelBtnRect(), nage::Tr(L"ยกเลิก / สร้าง QR ใหม่", L"Cancel / New QR", L"取消 / 重新生成二维码"), fontSmall_,
                    !canConfirm ? COL_BG_EDIT : (hoverTopupCtrl_ == 13 ? COL_BTN_RED_T : COL_BTN_OLIVE_T),
                    !canConfirm ? COL_BG_DEEP : (hoverTopupCtrl_ == 13 ? COL_BTN_RED_B : COL_BTN_OLIVE_B),
                    canConfirm ? COL_BORDER_GOLD : COL_BORDER_DIM,
                    canConfirm ? COL_TEXT_MAIN : COL_TEXT_MUTED);
            }
        } else if (activeCat_ == TAB_CRAFT) {
            // Craft System Tab
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_CYAN);
            RECT chLbl = { area.left + 8, area.top + 8, area.left + 68, area.top + 32 };
            DrawTextW(mem, nage::Tr(L"ตัวละคร:", L"Char:", L"角色:"), -1, &chLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);

            RECT srcBtn = { area.right - 232, area.top + 7, area.right - 16, area.top + 31 };
            DrawButton(mem, srcBtn,
                craftUseWarehouse_ ? nage::Tr(L"วัตถุดิบ: คลังเกม (ต้องออฟไลน์)", L"Mats: Warehouse (Offline)", L"材料: 游戏仓库 (需离线)") : nage::Tr(L"วัตถุดิบ: กล่องเว็บ (Inbox)", L"Mats: Web Inbox", L"材料: 网页收件箱"),
                fontSmall_,
                craftUseWarehouse_ ? COL_BTN_GOLD_T : (hoverCraftSub_ == 10 ? COL_BTN_CYAN_T : COL_BTN_OLIVE_T),
                craftUseWarehouse_ ? COL_BTN_GOLD_B : (hoverCraftSub_ == 10 ? COL_BTN_CYAN_B : COL_BTN_OLIVE_B),
                COL_BORDER_DIM, COL_TEXT_MAIN);

            for (int f = 0; f < 6; ++f) {
                int fw = (area.right - area.left - 24 - 5 * 4) / 6;
                RECT fr = { area.left + 8 + f * (fw + 4), area.top + 38, area.left + 8 + f * (fw + 4) + fw, area.top + 60 };
                bool act = (craftCatFilter_ == f);
                DrawButton(mem, fr, nage::Tr(kCraftCatLabels[f].th, kCraftCatLabels[f].en, kCraftCatLabels[f].zh), act ? fontBold_ : fontSmall_,
                    act ? COL_BTN_CYAN_T : (hoverCraftSub_ == f ? COL_BG_CARD_HI : COL_BTN_OLIVE_T),
                    act ? COL_BTN_CYAN_B : (hoverCraftSub_ == f ? COL_BG_CARD : COL_BTN_OLIVE_B),
                    act ? COL_FRAME_HI : COL_BORDER_DIM, COL_TEXT_MAIN, act);
            }

            if (craftCopy.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 16, area.top + 96, area.right - 16, area.top + 150 };
                DrawTextW(mem, nage::Tr(L"ยังไม่มีสูตรคราฟต์ในหมวดนี้", L"No craft recipes in this category", L"此分类暂无合成配方"), -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < craftCopy.size(); ++i) {
                    const auto& cr = craftCopy[i];
                    int y = area.top + 68 + static_cast<int>(i) * 82 - scrollY_;
                    if (y + 76 < area.top + 64 || y > area.bottom) continue;
                    RECT card = { area.left + 8, y, area.right - 16, y + 76 };
                    FillVertGrad(mem, card, COL_BG_CARD, COL_BG_DEEP);
                    DrawBorderRect(mem, card, pendingCraftRecipeId_ == cr.recipeId ? COL_FRAME_HI : COL_BORDER_DIM);

                    RECT icBox = { card.left + 8, card.top + 8, card.left + 52, card.top + 52 };
                    HBRUSH ib = CreateSolidBrush(COL_BG_EDIT);
                    FillRect(mem, &icBox, ib);
                    DeleteObject(ib);
                    DrawBorderRect(mem, icBox, COL_BORDER_DIM);
                    {
                        std::lock_guard<std::mutex> lk(g_shop.mtx);
                        auto it = g_shop.iconBitmaps.find(cr.resultItemId);
                        if (it != g_shop.iconBitmaps.end() && it->second) {
                            gfx.DrawImage(it->second.get(), icBox.left + 3, icBox.top + 3, 38, 38);
                        }
                    }

                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_MAIN);
                    std::wstring titleStr = cr.title + L" x" + std::to_wstring(cr.resultCount);
                    RECT tRc = { card.left + 60, card.top + 6, card.right - 116, card.top + 24 };
                    DrawTextW(mem, titleStr.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_CYAN);
                    std::wstring rateStr = nage::Tr(L"โอกาส ", L"Success ", L"成功率 ") + std::to_wstring(cr.successRatePct) + L"%";
                    if (cr.keepMaterialsOnFail) rateStr += nage::Tr(L" • ไม่หาย", L" • Safe", L" • 失败不碎");
                    RECT rRc = { card.left + 60, card.top + 24, card.right - 116, card.top + 40 };
                    DrawTextW(mem, rateStr.c_str(), -1, &rRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                    SetTextColor(mem, COL_TEXT_MUTED);
                    std::wstring matStr = nage::Tr(L"วัตถุดิบ: ", L"Materials: ", L"材料: ");
                    for (size_t mi = 0; mi < cr.materials.size(); ++mi) {
                        if (mi > 0) matStr += L", ";
                        matStr += cr.materials[mi].label + L" x" + std::to_wstring(cr.materials[mi].count);
                    }
                    if (cr.materials.empty()) matStr += L"-";
                    RECT mRc = { card.left + 60, card.top + 40, card.right - 116, card.top + 56 };
                    DrawTextW(mem, matStr.c_str(), -1, &mRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SetTextColor(mem, COL_TEXT_GOLD);
                    std::wstring costStr = nage::Tr(L"ค่าใช้จ่าย: ", L"Cost: ", L"费用: ");
                    bool anyCost = false;
                    if (cr.costPoints > 0) { costStr += FormatNumber(cr.costPoints) + L" Pt "; anyCost = true; }
                    if (cr.costOnlinePoints > 0) { costStr += FormatNumber(cr.costOnlinePoints) + L" OP "; anyCost = true; }
                    if (cr.costEventPoints > 0) { costStr += FormatNumber(cr.costEventPoints) + L" EP"; anyCost = true; }
                    if (!anyCost) costStr += nage::Tr(L"ฟรี", L"Free", L"免费");
                    RECT cRc = { card.left + 60, card.top + 56, card.right - 116, card.bottom - 4 };
                    DrawTextW(mem, costStr.c_str(), -1, &cRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(mem, oldF);

                    RECT bRc = { card.right - 108, card.top + 20, card.right - 10, card.top + 54 };
                    bool conf = (pendingCraftRecipeId_ == cr.recipeId);
                    DrawButton(mem, bRc, conf ? nage::Tr(L"ยืนยันคราฟต์?", L"Confirm?", L"确认合成?") : nage::Tr(L"คราฟต์", L"Craft", L"合成"), fontBold_,
                        conf ? COL_BTN_GREEN_T : (hoverCraftSub_ == static_cast<int>(100 + i) ? COL_BTN_CYAN_T : COL_BTN_GOLD_T),
                        conf ? COL_BTN_GREEN_B : (hoverCraftSub_ == static_cast<int>(100 + i) ? COL_BTN_CYAN_B : COL_BTN_GOLD_B),
                        COL_FRAME_HI, COL_TEXT_MAIN);
                }
            }
        } else if (activeCat_ == TAB_VIP) {
            // VIP Membership Tab
            int y = area.top + 8 - scrollY_;
            RECT statusCard = { area.left + 8, y, area.right - 16, y + 68 };
            FillVertGrad(mem, statusCard, COL_BG_CARD_HI, COL_BG_DEEP);
            DrawBorderRect(mem, statusCard, isVipCopy ? COL_BORDER_GOLD : COL_BORDER_DIM);
            oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
            SetTextColor(mem, isVipCopy ? COL_TEXT_GOLD : COL_TEXT_MUTED);
            std::wstring vipHdr = isVipCopy
                ? (nage::Tr(L"★ สถานะ [VIP] เปิดใช้งานอยู่ (เหลือ ", L"★ [VIP] Active (", L"★ [VIP] 已激活（剩余 ") + std::to_wstring(vipDaysCopy) + nage::Tr(L" วัน)", L" days left)", L" 天）"))
                : nage::Tr(L"สถานะสมาชิก: ทั่วไป (เลือกแพ็กเกจ VIP ด้านล่าง)", L"Member Status: Standard (Choose a VIP plan below)", L"会员状态: 普通会员（请在下方选择 VIP 套餐）");
            RECT vhRc = { statusCard.left + 12, statusCard.top + 8, statusCard.right - 12, statusCard.top + 32 };
            DrawTextW(mem, vipHdr.c_str(), -1, &vhRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, fontSmall_);
            SetTextColor(mem, COL_TEXT_MAIN);
            std::wstring perkLine = isVipCopy
                ? (nage::Tr(L"สิทธิพิเศษ: แต้มออนไลน์ x", L"Perks: Online Pts x", L"特权: 在线点数 x") + std::to_wstring(vipMultCopy)
                    + nage::Tr(L" • เช็คอิน +", L" • Check-in +", L" • 签到 +") + std::to_wstring(vipChkOpCopy) + L" OP / +" + std::to_wstring(vipChkEpCopy)
                    + nage::Tr(L" EP • ลดราคามอลล์ ", L" EP • Mall Disc. ", L" EP • 商城折扣 ") + std::to_wstring(vipDiscCopy) + L"%")
                : nage::Tr(L"สิทธิพิเศษ VIP: แต้มออนไลน์ x2, โบนัสเช็คอิน OP/EP, ส่วนลดเว็บมอลล์ และป้าย [VIP] บน Ranking", L"VIP Perks: 2x Online Pts, Check-in OP/EP bonus, Mall discount & [VIP] Ranking tag", L"VIP 特权: 在线点数双倍、签到 OP/EP 加成、商城折扣及排行榜 [VIP] 徽章");
            RECT vpRc = { statusCard.left + 12, statusCard.top + 34, statusCard.right - 12, statusCard.bottom - 8 };
            DrawTextW(mem, perkLine.c_str(), -1, &vpRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, oldF);
            y += 78;

            if (vipCopy.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 16, y + 20, area.right - 16, y + 60 };
                DrawTextW(mem, nage::Tr(L"ยังไม่มีแพ็กเกจ VIP เปิดขาย", L"No VIP packages available", L"暂无可购买的 VIP 套餐"), -1, &em, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < vipCopy.size(); ++i) {
                    const auto& vp = vipCopy[i];
                    if (y + 70 >= area.top && y <= area.bottom) {
                        RECT card = { area.left + 8, y, area.right - 16, y + 70 };
                        FillVertGrad(mem, card, COL_BG_CARD, COL_BG_DEEP);
                        DrawBorderRect(mem, card, pendingVipPkgId_ == vp.packageId ? COL_FRAME_HI : COL_BORDER_GOLD);

                        oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                        SetTextColor(mem, COL_TEXT_GOLD);
                        std::wstring t = vp.title + L" (" + std::to_wstring(vp.durationDays) + nage::Tr(L" วัน)", L" days)", L" 天）");
                        RECT tRc = { card.left + 12, card.top + 6, card.right - 126, card.top + 26 };
                        DrawTextW(mem, t.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                        SelectObject(mem, fontSmall_);
                        SetTextColor(mem, COL_TEXT_MAIN);
                        std::wstring d = L"OP x" + std::to_wstring(vp.onlineMultiplier)
                            + nage::Tr(L" | เช็คอิน +", L" | Check-in +", L" | 签到 +") + std::to_wstring(vp.checkinBonusOp) + L" OP +" + std::to_wstring(vp.checkinBonusEp) + L" EP"
                            + nage::Tr(L" | ลดมอลล์ ", L" | Mall -", L" | 商城 -") + std::to_wstring(vp.mallDiscountPct) + L"%";
                        RECT dRc = { card.left + 12, card.top + 28, card.right - 126, card.top + 46 };
                        DrawTextW(mem, d.c_str(), -1, &dRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                        SetTextColor(mem, COL_TEXT_CYAN);
                        std::wstring pStr = nage::Tr(L"ราคา: ", L"Price: ", L"价格: ") + FormatNumber(vp.pricePoints) + L" Pt";
                        RECT pRc = { card.left + 12, card.top + 46, card.right - 126, card.bottom - 4 };
                        DrawTextW(mem, pStr.c_str(), -1, &pRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                        SelectObject(mem, oldF);

                        RECT bRc = { card.right - 118, card.top + 18, card.right - 12, card.bottom - 18 };
                        bool conf = (pendingVipPkgId_ == vp.packageId);
                        DrawButton(mem, bRc, conf ? nage::Tr(L"ยืนยันซื้อ VIP?", L"Confirm VIP?", L"确认购买?") : nage::Tr(L"ซื้อ VIP", L"Buy VIP", L"购买 VIP"), fontBold_,
                            conf ? COL_BTN_GREEN_T : (hoverVipIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_T : COL_BTN_GOLD_T),
                            conf ? COL_BTN_GREEN_B : (hoverVipIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_B : COL_BTN_GOLD_B),
                            COL_FRAME_HI, COL_TEXT_MAIN);
                    }
                    y += 78;
                }
            }
        } else if (activeCat_ == TAB_MISSIONS) {
            // Daily / Weekly Missions Tab
            if (!isLoggedIn) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 16, area.top + 80, area.right - 16, area.top + 130 };
                DrawTextW(mem, nage::Tr(L"กรุณาเข้าสู่ระบบเพื่อดูความคืบหน้าภารกิจและกดรับรางวัล", L"Please log in to view mission progress and claim rewards", L"请登录后查看任务进度并领取奖励"), -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else if (missionsCopy.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 16, area.top + 80, area.right - 16, area.top + 130 };
                DrawTextW(mem, nage::Tr(L"ยังไม่มีภารกิจที่เปิดใช้งาน", L"No active missions available", L"暂无已开启的任务"), -1, &em, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < missionsCopy.size(); ++i) {
                    const auto& ms = missionsCopy[i];
                    int y = area.top + 10 + static_cast<int>(i) * 70 - scrollY_;
                    if (y + 64 < area.top || y > area.bottom) continue;
                    RECT card = { area.left + 8, y, area.right - 16, y + 64 };
                    FillVertGrad(mem, card, ms.eligible ? COL_BG_CARD_HI : COL_BG_CARD, COL_BG_DEEP);
                    DrawBorderRect(mem, card, ms.eligible ? COL_BORDER_GOLD : COL_BORDER_DIM);

                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_MAIN);
                    std::wstring pTag = (ms.periodType == "weekly") ? nage::Tr(L"[รายสัปดาห์] ", L"[Weekly] ", L"[每周] ") : nage::Tr(L"[รายวัน] ", L"[Daily] ", L"[每日] ");
                    std::wstring tStr = pTag + ms.title;
                    RECT tRc = { card.left + 10, card.top + 6, card.right - 120, card.top + 24 };
                    DrawTextW(mem, tStr.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_CYAN);
                    std::wstring prog = nage::Tr(L"ความคืบหน้า: ", L"Progress: ", L"进度: ") + FormatNumber(std::min(ms.progress, ms.targetValue)) + L" / " + FormatNumber(ms.targetValue);
                    RECT pRc = { card.left + 10, card.top + 25, card.right - 120, card.top + 42 };
                    DrawTextW(mem, prog.c_str(), -1, &pRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                    SetTextColor(mem, COL_TEXT_GOLD);
                    std::wstring rew = nage::Tr(L"รางวัล: ", L"Reward: ", L"奖励: ");
                    if (ms.rewardPoints > 0) rew += L"+" + FormatNumber(ms.rewardPoints) + L" Pt ";
                    if (ms.rewardOnlinePoints > 0) rew += L"+" + FormatNumber(ms.rewardOnlinePoints) + L" OP ";
                    if (ms.rewardEventPoints > 0) rew += L"+" + FormatNumber(ms.rewardEventPoints) + L" EP";
                    RECT rRc = { card.left + 10, card.top + 43, card.right - 120, card.bottom - 4 };
                    DrawTextW(mem, rew.c_str(), -1, &rRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(mem, oldF);

                    RECT bRc = { card.right - 112, card.top + 16, card.right - 10, card.bottom - 16 };
                    if (ms.claimed) DrawButton(mem, bRc, nage::Tr(L"รับแล้ว ✓", L"Claimed ✓", L"已领取 ✓"), fontSmall_, COL_BG_EDIT, COL_BG_DEEP, COL_BORDER_DIM, COL_TEXT_OK);
                    else if (ms.eligible) DrawButton(mem, bRc, nage::Tr(L"รับรางวัล", L"Claim", L"领取奖励"), fontBold_,
                        hoverMissionIdx_ == static_cast<int>(i) ? COL_BTN_GREEN_T : COL_BTN_GREEN_T, COL_BTN_GREEN_B, COL_FRAME_HI, COL_TEXT_MAIN);
                    else DrawButton(mem, bRc, nage::Tr(L"ยังไม่ครบ", L"Incomplete", L"未完成"), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
                }
            }
        } else if (activeCat_ == TAB_OFFICE) {
            // OFFICE (Remote Warehouse) & RECOVER ITEM Tab
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_CYAN);
            RECT chLbl = { area.left + 8, area.top + 8, area.left + 68, area.top + 32 };
            DrawTextW(mem, nage::Tr(L"ตัวละคร:", L"Char:", L"角色:"), -1, &chLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);

            RECT sub0 = { area.left + 234, area.top + 7, area.left + 334, area.top + 31 };
            RECT sub1 = { area.left + 338, area.top + 7, area.left + 444, area.top + 31 };
            RECT subR = { area.left + 448, area.top + 7, area.right - 16, area.top + 31 };
            DrawButton(mem, sub0, nage::Tr(L"คลัง OFFICE", L"OFFICE Box", L"OFFICE 仓库"), fontSmall_,
                officeSubTab_ == 0 ? COL_BTN_CYAN_T : (hoverOfficeSub_ == 0 ? COL_BG_CARD_HI : COL_BTN_OLIVE_T),
                officeSubTab_ == 0 ? COL_BTN_CYAN_B : COL_BTN_OLIVE_B,
                officeSubTab_ == 0 ? COL_FRAME_HI : COL_BORDER_DIM, COL_TEXT_MAIN, officeSubTab_ == 0);
            DrawButton(mem, sub1, nage::Tr(L"กู้ของตีแตก", L"Break Recover", L"碎裂找回"), fontSmall_,
                officeSubTab_ == 1 ? COL_BTN_GOLD_T : (hoverOfficeSub_ == 1 ? COL_BG_CARD_HI : COL_BTN_OLIVE_T),
                officeSubTab_ == 1 ? COL_BTN_GOLD_B : COL_BTN_OLIVE_B,
                officeSubTab_ == 1 ? COL_FRAME_HI : COL_BORDER_DIM, COL_TEXT_MAIN, officeSubTab_ == 1);
            DrawButton(mem, subR, nage::Tr(L"โหลดข้อมูล", L"Load Data", L"加载数据"), fontSmall_,
                hoverOfficeSub_ == 2 ? COL_BTN_CYAN_T : COL_BTN_OLIVE_T,
                hoverOfficeSub_ == 2 ? COL_BTN_CYAN_B : COL_BTN_OLIVE_B,
                COL_BORDER_DIM, COL_TEXT_MAIN);

            if (!isLoggedIn) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 16, area.top + 80, area.right - 16, area.top + 130 };
                DrawTextW(mem, nage::Tr(L"กรุณาเข้าสู่ระบบเพื่อดูคลังระยะไกลหรือแจ้งกู้คืนไอเทม", L"Please log in to view remote warehouse or recover items", L"请登录后查看远程仓库或申请找回物品"), -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else if (officeSubTab_ == 0) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
                SetTextColor(mem, officeGameRunCopy ? COL_TEXT_GOLD : COL_TEXT_MUTED);
                std::wstring note = std::wstring(nage::Tr(L"คลังระยะไกล (อ่านอย่างเดียว) ตัวละคร: ", L"Remote Warehouse (Read-only) Char: ", L"远程仓库（只读）角色: ")) + (officeCharCopy.empty() ? L"-" : officeCharCopy);
                RECT nRc = { area.left + 10, area.top + 38, area.right - 10, area.top + 56 };
                DrawTextW(mem, note.c_str(), -1, &nRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);

                if (officeSlotsCopy.empty()) {
                    oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                    SetTextColor(mem, COL_TEXT_MUTED);
                    RECT em = { area.left + 16, area.top + 90, area.right - 16, area.top + 140 };
                    DrawTextW(mem, nage::Tr(L"กด 'โหลดข้อมูล' เพื่อดูไอเทมในคลัง (titem_)", L"Click 'Load Data' to view warehouse items (titem_)", L"点击「加载数据」查看仓库物品 (titem_)"), -1, &em, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                } else {
                    const int colW = 258;
                    for (size_t i = 0; i < officeSlotsCopy.size(); ++i) {
                        const auto& sl = officeSlotsCopy[i];
                        int col = static_cast<int>(i % 2);
                        int row = static_cast<int>(i / 2);
                        int x = area.left + 8 + col * (colW + 8);
                        int y = area.top + 62 + row * 58 - scrollY_;
                        if (y + 52 < area.top + 58 || y > area.bottom) continue;
                        RECT card = { x, y, x + colW, y + 52 };
                        FillVertGrad(mem, card, sl.empty ? COL_BG_EDIT : COL_BG_CARD, COL_BG_DEEP);
                        DrawBorderRect(mem, card, sl.empty ? COL_BORDER_DARK : COL_BORDER_DIM);

                        RECT icBox = { card.left + 6, card.top + 6, card.left + 46, card.top + 46 };
                        HBRUSH ib = CreateSolidBrush(COL_BG_EDIT);
                        FillRect(mem, &icBox, ib);
                        DeleteObject(ib);
                        DrawBorderRect(mem, icBox, COL_BORDER_DIM);
                        if (!sl.empty && sl.itemId > 0) {
                            std::lock_guard<std::mutex> lk(g_shop.mtx);
                            auto it = g_shop.iconBitmaps.find(sl.itemId);
                            if (it != g_shop.iconBitmaps.end() && it->second) {
                                gfx.DrawImage(it->second.get(), icBox.left + 2, icBox.top + 2, 36, 36);
                            }
                        }

                        oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                        SetTextColor(mem, sl.empty ? COL_TEXT_MUTED : COL_TEXT_MAIN);
                        std::wstring title = sl.empty ? (nage::Tr(L"ช่อง #", L"Slot #", L"格位 #") + std::to_wstring(sl.slot + 1) + nage::Tr(L" (ว่าง)", L" (Empty)", L"（空）")) : sl.name;
                        RECT tRc = { card.left + 52, card.top + 6, card.right - 6, card.top + 26 };
                        DrawTextW(mem, title.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                        if (!sl.empty) {
                            SelectObject(mem, fontSmall_);
                            SetTextColor(mem, COL_TEXT_CYAN);
                            std::wstring sub = L"#" + std::to_wstring(sl.slot + 1) + nage::Tr(L" • จำนวน ", L" • Qty ", L" • 数量 ") + std::to_wstring(sl.count) + L" • Dur " + std::to_wstring(sl.durability);
                            RECT sRc = { card.left + 52, card.top + 27, card.right - 6, card.bottom - 4 };
                            DrawTextW(mem, sub.c_str(), -1, &sRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        }
                        SelectObject(mem, oldF);
                    }
                }
            } else {
                // UPGRADE-BREAK AUTO-RECOVERY sub-tab
                int y = area.top + 40 - scrollY_;
                oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                SetTextColor(mem, upgEnabledCopy ? COL_TEXT_GOLD : COL_TEXT_ERR);
                std::wstring hdr = upgEnabledCopy
                    ? (nage::Tr(L"กู้คืนไอเทมตีแตกอัตโนมัติ (ย้อนหลัง ", L"Auto Break Recovery (Last ", L"强化碎裂自动找回（最近 ") + std::to_wstring(upgRetDaysCopy) + nage::Tr(L" วัน • ขั้นต่ำ +", L"d • Min +", L" 天 • 最低 +") + std::to_wstring(upgMinGradeCopy) + nage::Tr(L" • รับเข้าเมลทันที)", L" • Instant Mail)", L" • 立即发至邮箱）"))
                    : nage::Tr(L"ระบบกู้คืนไอเทมตีแตกปิดใช้งานชั่วคราว", L"Broken item recovery is temporarily disabled", L"强化碎裂找回系统暂未开启");
                RECT h1 = { area.left + 10, y, area.right - 10, y + 20 };
                DrawTextW(mem, hdr.c_str(), -1, &h1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                SelectObject(mem, oldF);
                y += 26;

                if (upgBreaksCopy.empty()) {
                    oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
                    SetTextColor(mem, COL_TEXT_MUTED);
                    RECT em = { area.left + 12, y, area.right - 12, y + 28 };
                    DrawTextW(mem, nage::Tr(L"ยังไม่มีรายการไอเทมตีแตกของบัญชีนี้ (หรือกด โหลดข้อมูล)", L"No broken items on this account (or click Load Data)", L"此账号暂无碎裂物品记录（或点击加载数据）"), -1, &em, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                    y += 34;
                } else {
                    for (size_t i = 0; i < upgBreaksCopy.size(); ++i) {
                        const auto& ub = upgBreaksCopy[i];
                        if (y + 54 >= area.top + 36 && y <= area.bottom) {
                            RECT card = { area.left + 8, y, area.right - 16, y + 54 };
                            FillVertGrad(mem, card, ub.canRecover ? COL_BG_CARD : COL_BG_EDIT, COL_BG_DEEP);
                            DrawBorderRect(mem, card, ub.canRecover ? COL_BORDER_GOLD : COL_BORDER_DIM);

                            RECT icBox = { card.left + 7, card.top + 7, card.left + 47, card.top + 47 };
                            HBRUSH ib = CreateSolidBrush(COL_BG_EDIT);
                            FillRect(mem, &icBox, ib);
                            DeleteObject(ib);
                            DrawBorderRect(mem, icBox, COL_BORDER_DIM);
                            if (ub.itemId > 0) {
                                std::lock_guard<std::mutex> lk(g_shop.mtx);
                                auto it = g_shop.iconBitmaps.find(ub.itemId);
                                if (it != g_shop.iconBitmaps.end() && it->second) {
                                    gfx.DrawImage(it->second.get(), icBox.left + 2, icBox.top + 2, 36, 36);
                                }
                            }

                            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                            SetTextColor(mem, COL_TEXT_MAIN);
                            std::wstring t = ub.itemName + L"  [+" + std::to_wstring(ub.upgradeGrade) + L"]";
                            RECT tRc = { card.left + 54, card.top + 6, card.right - 134, card.top + 26 };
                            DrawTextW(mem, t.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                            SelectObject(mem, fontSmall_);
                            std::wstring sub;
                            if (ub.status == "recovered") {
                                SetTextColor(mem, COL_TEXT_OK);
                                sub = nage::Tr(L"ตัวละคร: ", L"Char: ", L"角色: ") + ub.charName + L" • " + (ub.deliveryMode == "online_mail" ? nage::Tr(L"ส่งเข้าเมลแล้ว", L"Sent to mail", L"已发至邮箱") : nage::Tr(L"เข้ากล่องของขวัญ", L"Sent to inbox", L"已发至收件箱"));
                            } else if (ub.status == "expired") {
                                SetTextColor(mem, COL_TEXT_MUTED);
                                sub = nage::Tr(L"ตัวละคร: ", L"Char: ", L"角色: ") + ub.charName + nage::Tr(L" • หมดอายุแล้ว", L" • Expired", L" • 已过期");
                            } else {
                                SetTextColor(mem, COL_TEXT_CYAN);
                                sub = nage::Tr(L"ตัวละคร: ", L"Char: ", L"角色: ") + ub.charName + nage::Tr(L" • เหลือ ", L" • ", L" • 剩余 ") + std::to_wstring(ub.remainingHours) + nage::Tr(L" ชม.", L"h left", L" 小时");
                            }
                            RECT sRc = { card.left + 54, card.top + 28, card.right - 134, card.bottom - 6 };
                            DrawTextW(mem, sub.c_str(), -1, &sRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                            SelectObject(mem, oldF);

                            RECT bRc = { card.right - 126, card.top + 11, card.right - 8, card.bottom - 11 };
                            if (ub.canRecover) {
                                std::wstring curLbl = (ub.feeCurrency == "online") ? L"OP" : ((ub.feeCurrency == "event") ? L"EP" : L"Pt");
                                std::wstring btnTxt = nage::Tr(L"กู้คืน ", L"Recover ", L"找回 ") + std::to_wstring(ub.feeAmount) + L" " + curLbl;
                                DrawButton(mem, bRc, btnTxt.c_str(), fontBold_,
                                    hoverOfficeSub_ == static_cast<int>(200 + i) ? COL_BTN_GREEN_T : COL_BTN_GOLD_T,
                                    hoverOfficeSub_ == static_cast<int>(200 + i) ? COL_BTN_GREEN_B : COL_BTN_GOLD_B,
                                    COL_FRAME_HI, COL_TEXT_MAIN);
                            } else if (ub.status == "recovered") {
                                DrawButton(mem, bRc, nage::Tr(L"กู้คืนแล้ว ✓", L"Recovered ✓", L"已找回 ✓"), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_TEXT_OK, COL_TEXT_OK);
                            } else if (ub.status == "expired") {
                                DrawButton(mem, bRc, nage::Tr(L"หมดอายุ", L"Expired", L"已过期"), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
                            } else {
                                DrawButton(mem, bRc, nage::Tr(L"ไม่เข้าเงื่อนไข", L"Ineligible", L"不符合条件"), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
                            }
                        }
                        y += 60;
                    }
                }

                if (!recReqCopy.empty()) {
                    y += 6;
                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_CYAN);
                    RECT h2 = { area.left + 10, y, area.right - 10, y + 20 };
                    DrawTextW(mem, nage::Tr(L"ประวัติคำขอกู้คืนเดิม (GM Review)", L"Past Recovery Requests (GM Review)", L"历史找回申请记录 (GM 审核)"), -1, &h2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                    y += 24;

                    for (size_t i = 0; i < recReqCopy.size(); ++i) {
                        const auto& rr = recReqCopy[i];
                        if (y + 42 >= area.top + 36 && y <= area.bottom) {
                            RECT card = { area.left + 8, y, area.right - 16, y + 42 };
                            FillVertGrad(mem, card, COL_BG_EDIT, COL_BG_DEEP);
                            DrawBorderRect(mem, card, COL_BORDER_DIM);

                            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                            SetTextColor(mem, COL_TEXT_MAIN);
                            std::wstring t = rr.itemName + L" x" + std::to_wstring(rr.itemCount);
                            RECT tRc = { card.left + 10, card.top + 4, card.right - 108, card.top + 20 };
                            DrawTextW(mem, t.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                            SelectObject(mem, fontSmall_);
                            SetTextColor(mem, COL_TEXT_MUTED);
                            std::wstring note = rr.adminNote.empty() ? rr.reason : rr.adminNote;
                            RECT nRc = { card.left + 10, card.top + 21, card.right - 108, card.bottom - 4 };
                            DrawTextW(mem, note.c_str(), -1, &nRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                            std::wstring stTxt = (rr.status == "approved") ? nage::Tr(L"อนุมัติแล้ว ✓", L"Approved ✓", L"已批准 ✓") : (rr.status == "rejected" ? nage::Tr(L"ปฏิเสธ", L"Rejected", L"已拒绝") : nage::Tr(L"รอดำเนินการ", L"Pending", L"待处理"));
                            COLORREF stCol = (rr.status == "approved") ? COL_TEXT_OK : (rr.status == "rejected" ? COL_TEXT_ERR : COL_TEXT_GOLD);
                            SetTextColor(mem, stCol);
                            RECT stRc = { card.right - 104, card.top + 4, card.right - 8, card.bottom - 4 };
                            DrawTextW(mem, stTxt.c_str(), -1, &stRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                            SelectObject(mem, oldF);
                        }
                        y += 48;
                    }
                }
            }
        } else if (activeCat_ == TAB_REWARDS) {
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_CYAN);
            RECT chLbl = { area.left + 8, area.top + 8, area.left + 68, area.top + 32 };
            DrawTextW(mem, nage::Tr(L"ตัวละคร:", L"Char:", L"角色:"), -1, &chLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);

            int y = area.top + 42 - scrollY_;
            RECT chkCard = { area.left + 8, y, area.right - 16, y + 48 };
            FillVertGrad(mem, chkCard, COL_BG_CARD, COL_BG_DEEP);
            DrawBorderRect(mem, chkCard, COL_BORDER_GOLD);
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_GOLD);
            std::wstring chkTitle = nage::Tr(L"เช็คอินรายวัน • ต่อเนื่อง ", L"Daily Check-in • Streak: ", L"每日签到 • 连续 ") + std::to_wstring(chkStreakCopy) + nage::Tr(L" วัน", L"d", L" 天");
            RECT ctRc = { chkCard.left + 12, chkCard.top + 4, chkCard.right - 170, chkCard.top + 24 };
            DrawTextW(mem, chkTitle.c_str(), -1, &ctRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, fontSmall_);
            SetTextColor(mem, COL_TEXT_MUTED);
            std::wstring chkSub = nage::Tr(L"กดรับฟรี +", L"Claim free +", L"免费领取 +") + std::to_wstring(chkOpCopy) + L" OP"
                + (isVipCopy && (vipChkOpCopy > 0 || vipChkEpCopy > 0)
                    ? (L" (VIP +" + std::to_wstring(vipChkOpCopy) + L" OP / +" + std::to_wstring(vipChkEpCopy) + L" EP)")
                    : nage::Tr(L" ได้ทุกวัน", L" daily", L" 每日可领"));
            RECT csRc = { chkCard.left + 12, chkCard.top + 24, chkCard.right - 170, chkCard.bottom - 4 };
            DrawTextW(mem, chkSub.c_str(), -1, &csRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, oldF);

            RECT chkBtn = GetRewardsCheckinBtnRect();
            chkBtn.top = chkCard.top + 8;
            chkBtn.bottom = chkCard.bottom - 8;
            if (!isLoggedIn) {
                DrawButton(mem, chkBtn, nage::Tr(L"เข้าสู่ระบบก่อน", L"Login First", L"请先登录"), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
            } else if (checkedInCopy) {
                DrawButton(mem, chkBtn, nage::Tr(L"เช็คอินแล้ว ✓", L"Checked In ✓", L"今日已签 ✓"), fontBold_, COL_BG_EDIT, COL_BG_DEEP, COL_BORDER_DIM, COL_TEXT_OK);
            } else {
                DrawButton(mem, chkBtn, nage::Tr(L"รับเช็คอินวันนี้", L"Check In", L"立即签到"), fontBold_,
                    hoverCheckinBtn_ ? COL_BTN_CYAN_T : COL_BTN_GREEN_T,
                    hoverCheckinBtn_ ? COL_BTN_CYAN_B : COL_BTN_GREEN_B,
                    COL_FRAME_HI, COL_TEXT_MAIN);
            }
            y += 58;

            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_GOLD);
            RECT h1 = { area.left + 10, y, area.right - 10, y + 20 };
            DrawTextW(mem, nage::Tr(L"★ รางวัลอัปเลเวล (Level-Up Milestones)", L"★ Level-Up Milestones", L"★ 等级里程碑奖励"), -1, &h1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);
            y += 24;

            if (!isLoggedIn) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 16, y + 10, area.right - 16, y + 40 };
                DrawTextW(mem, nage::Tr(L"กรุณาเข้าสู่ระบบเพื่อดูสถานะรางวัลเลเวลและเติมสะสม", L"Please log in to view level & top-up milestone rewards", L"请登录后查看等级及累计充值奖励"), -1, &em, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < levelRewardsCopy.size(); ++i) {
                    const auto& lr = levelRewardsCopy[i];
                    if (y + 50 >= area.top && y <= area.bottom) {
                        RECT card = { area.left + 8, y, area.right - 16, y + 48 };
                        FillVertGrad(mem, card, lr.eligible ? COL_BG_CARD_HI : COL_BG_CARD, COL_BG_DEEP);
                        DrawBorderRect(mem, card, lr.eligible ? COL_BORDER_GOLD : COL_BORDER_DIM);
                        oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                        SetTextColor(mem, COL_TEXT_MAIN);
                        RECT tRc = { card.left + 10, card.top + 5, card.right - 118, card.top + 23 };
                        DrawTextW(mem, lr.title.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, fontSmall_);
                        SetTextColor(mem, COL_TEXT_MUTED);
                        RECT dRc = { card.left + 10, card.top + 24, card.right - 118, card.bottom - 4 };
                        DrawTextW(mem, lr.description.c_str(), -1, &dRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, oldF);

                        RECT bRc = { card.right - 110, card.top + 9, card.right - 10, card.bottom - 9 };
                        if (lr.claimed) DrawButton(mem, bRc, nage::Tr(L"รับแล้ว ✓", L"Claimed ✓", L"已领取 ✓"), fontSmall_, COL_BG_EDIT, COL_BG_DEEP, COL_BORDER_DIM, COL_TEXT_OK);
                        else if (lr.eligible) DrawButton(mem, bRc, nage::Tr(L"รับรางวัล", L"Claim", L"领取奖励"), fontBold_, hoverRewardIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_T : COL_BTN_GREEN_T, COL_BTN_GREEN_B, COL_FRAME_HI, COL_TEXT_MAIN);
                        else DrawButton(mem, bRc, (L"Lv." + std::to_wstring(lr.requiredLevel)).c_str(), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
                    }
                    y += 54;
                }

                y += 8;
                oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                SetTextColor(mem, COL_TEXT_GOLD);
                RECT h2 = { area.left + 10, y, area.right - 10, y + 20 };
                std::wstring tierHdr = nage::Tr(L"★ โปรโมชั่นเติมเงินสะสม (ยอดรอบนี้: ", L"★ Top-up Milestones (Season: ", L"★ 累计充值奖励（本季: ") + FormatNumber(seasonTopupCopy) + nage::Tr(L" บาท)", L" THB)", L" 泰铢）");
                DrawTextW(mem, tierHdr.c_str(), -1, &h2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);
                y += 24;

                for (size_t i = 0; i < tiersCopy.size(); ++i) {
                    const auto& tr = tiersCopy[i];
                    if (y + 50 >= area.top && y <= area.bottom) {
                        RECT card = { area.left + 8, y, area.right - 16, y + 48 };
                        FillVertGrad(mem, card, tr.eligible ? COL_BG_CARD_HI : COL_BG_CARD, COL_BG_DEEP);
                        DrawBorderRect(mem, card, tr.eligible ? COL_BORDER_GOLD : COL_BORDER_DIM);
                        oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                        SetTextColor(mem, COL_TEXT_MAIN);
                        RECT tRc = { card.left + 10, card.top + 5, card.right - 118, card.top + 23 };
                        DrawTextW(mem, tr.title.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, fontSmall_);
                        SetTextColor(mem, COL_TEXT_MUTED);
                        RECT dRc = { card.left + 10, card.top + 24, card.right - 118, card.bottom - 4 };
                        DrawTextW(mem, tr.description.c_str(), -1, &dRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, oldF);

                        RECT bRc = { card.right - 110, card.top + 9, card.right - 10, card.bottom - 9 };
                        if (tr.claimed) DrawButton(mem, bRc, nage::Tr(L"รับแล้ว ✓", L"Claimed ✓", L"已领取 ✓"), fontSmall_, COL_BG_EDIT, COL_BG_DEEP, COL_BORDER_DIM, COL_TEXT_OK);
                        else if (tr.eligible) DrawButton(mem, bRc, nage::Tr(L"รับรางวัล", L"Claim", L"领取奖励"), fontBold_, hoverRewardIdx_ == static_cast<int>(1000 + i) ? COL_BTN_CYAN_T : COL_BTN_GREEN_T, COL_BTN_GREEN_B, COL_FRAME_HI, COL_TEXT_MAIN);
                        else DrawButton(mem, bRc, (FormatNumber(tr.thresholdBaht) + nage::Tr(L" ฿", L" THB", L" 泰铢")).c_str(), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
                    }
                    y += 54;
                }
            }
        } else if (activeCat_ == TAB_BOSS) {
            if (bossesCopy.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 20, area.top + 80, area.right - 20, area.top + 130 };
                DrawTextW(mem, nage::Tr(L"ยังไม่มีข้อมูลตารางเวลาบอส", L"No boss schedule data available", L"暂无 Boss 刷新时间表"), -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < bossesCopy.size(); ++i) {
                    const auto& b = bossesCopy[i];
                    int y = area.top + 10 + static_cast<int>(i) * 62 - scrollY_;
                    if (y + 56 < area.top || y > area.bottom) continue;
                    RECT card = { area.left + 8, y, area.right - 16, y + 56 };
                    FillVertGrad(mem, card, COL_BG_CARD, COL_BG_DEEP);
                    DrawBorderRect(mem, card, COL_BORDER_DIM);
                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_GOLD);
                    RECT nRc = { card.left + 12, card.top + 6, card.right - 144, card.top + 26 };
                    DrawTextW(mem, b.bossName.c_str(), -1, &nRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_MUTED);
                    std::wstring meta = nage::Tr(L"แผนที่: ", L"Map: ", L"地图: ") + b.mapName + nage::Tr(L" • รอบ: ", L" • Times: ", L" • 时间: ") + b.spawnTimesCsv;
                    RECT mRc = { card.left + 12, card.top + 28, card.right - 144, card.bottom - 6 };
                    DrawTextW(mem, meta.c_str(), -1, &mRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontTitle_);
                    SetTextColor(mem, COL_TEXT_OK);
                    RECT tRc = { card.right - 140, card.top + 6, card.right - 12, card.top + 30 };
                    std::wstring cd = FormatCountdownHMS(b.secondsUntilNext);
                    DrawTextW(mem, cd.c_str(), -1, &tRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_CYAN);
                    RECT nxRc = { card.right - 140, card.top + 32, card.right - 12, card.bottom - 6 };
                    std::wstring nx = nage::Tr(L"รอบถัดไป ", L"Next ", L"下次 ") + b.nextSpawnThai + nage::Tr(L" น.", L"", L"");
                    DrawTextW(mem, nx.c_str(), -1, &nxRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                }
            }
        } else if (activeCat_ == TAB_INBOX) {
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_CYAN);
            RECT chLbl = { area.left + 8, area.top + 8, area.left + 68, area.top + 32 };
            DrawTextW(mem, nage::Tr(L"รับเข้าตัว:", L"Deliver to:", L"发送至:"), -1, &chLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);

            DrawButton(mem, GetInboxPullBtnRect(), nage::Tr(L"เปิดกล่องรับของเกม", L"Open Game Inbox", L"打开游戏收件箱"), fontBold_,
                hoverPullBtn_ ? COL_BTN_CYAN_T : COL_BTN_GOLD_T,
                hoverPullBtn_ ? COL_BTN_CYAN_B : COL_BTN_GOLD_B,
                COL_FRAME_HI, COL_TEXT_MAIN);

            if (!isLoggedIn) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 20, area.top + 70, area.right - 20, area.top + 120 };
                DrawTextW(mem, nage::Tr(L"กรุณากดปุ่ม 'เข้าสู่ระบบ' ด้านบนเพื่อดูกล่องรับของและส่งไอเท็มเข้าคลัง", L"Click 'Login' above to view your Inbox and deliver items", L"请点击上方「登录」查看收件箱并发送物品至游戏"), -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else if (inboxCopy.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 20, area.top + 70, area.right - 20, area.top + 120 };
                DrawTextW(mem, nage::Tr(L"ยังไม่มีสินค้าในกล่องรับของ", L"Your inbox is empty", L"收件箱暂无物品"), -1, &em, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < inboxCopy.size(); ++i) {
                    const auto& ie = inboxCopy[i];
                    int y = area.top + 42 + static_cast<int>(i) * 58 - scrollY_;
                    if (y + 52 < area.top || y > area.bottom) continue;
                    RECT card = { area.left + 8, y, area.right - 16, y + 52 };
                    FillVertGrad(mem, card, COL_BG_CARD, COL_BG_DEEP);
                    DrawBorderRect(mem, card, COL_BORDER_DIM);

                    RECT icBox = { card.left + 6, card.top + 6, card.left + 46, card.top + 46 };
                    HBRUSH ib = CreateSolidBrush(COL_BG_EDIT);
                    FillRect(mem, &icBox, ib);
                    DeleteObject(ib);
                    DrawBorderRect(mem, icBox, COL_BORDER_DIM);
                    {
                        std::lock_guard<std::mutex> lk(g_shop.mtx);
                        auto it = g_shop.iconBitmaps.find(ie.primaryItemId);
                        if (it != g_shop.iconBitmaps.end() && it->second) {
                            gfx.DrawImage(it->second.get(), icBox.left + 2, icBox.top + 2, 36, 36);
                        }
                    }

                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_MAIN);
                    RECT tRc = { card.left + 54, card.top + 6, card.right - 114, card.top + 26 };
                    DrawTextW(mem, ie.title.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontSmall_);
                    bool pending = (ie.status == "pending");
                    SetTextColor(mem, pending ? COL_TEXT_GOLD : COL_TEXT_OK);
                    std::wstring sub = pending ? std::wstring(nage::Tr(L"พร้อมรับเข้าตัวทันทีขณะออนไลน์", L"Ready to deliver while online", L"在线即可立即领取到角色")) : (std::wstring(nage::Tr(L"ส่งแล้ว -> ", L"Delivered -> ", L"已发送 -> ")) + ie.targetCharName);
                    RECT sRc = { card.left + 54, card.top + 26, card.right - 118, card.top + 46 };
                    DrawTextW(mem, sub.c_str(), -1, &sRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(mem, oldF);

                    if (pending) {
                        RECT btnRc = { card.right - 110, card.top + 11, card.right - 10, card.bottom - 11 };
                        DrawButton(mem, btnRc, nage::Tr(L"รับเข้าตัวทันที", L"Send Now", L"立即发送"), fontBold_,
                            hoverBtnIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_T : COL_BTN_GREEN_T,
                            hoverBtnIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_B : COL_BTN_GREEN_B,
                            COL_FRAME_HI, COL_TEXT_MAIN);
                    }
                }
            }
        } else {
            // Product Cards Grid (2 columns inside 510px content area)
            if (filtered.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 20, area.top + 80, area.right - 20, area.top + 130 };
                DrawTextW(mem, nage::Tr(L"ยังไม่มีสินค้าในหมวดหมู่นี้", L"No items in this category", L"此分类暂无商品"), -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else {
                const int colW = 258;
                const int cardH = 100;
                const int gapX = 8;
                const int gapY = 8;
                for (size_t i = 0; i < filtered.size(); ++i) {
                    const auto& m = filtered[i];
                    int col = static_cast<int>(i % 2);
                    int row = static_cast<int>(i / 2);
                    int x = area.left + 9 + col * (colW + gapX);
                    int y = area.top + 8 + row * (cardH + gapY) - scrollY_;
                    if (y + cardH < area.top || y > area.bottom) continue;

                    RECT card = { x, y, x + colW, y + cardH };
                    FillVertGrad(mem, card, hoverBtnIdx_ == static_cast<int>(i) ? COL_BG_CARD_HI : COL_BG_CARD, COL_BG_DEEP);
                    DrawBorderRect(mem, card, pendingBuyMallId_ == m.mallId ? COL_FRAME_HI : COL_BORDER_DIM);

                    RECT icBox = { x + 8, y + 10, x + 52, y + 54 };
                    HBRUSH ib = CreateSolidBrush(COL_BG_EDIT);
                    FillRect(mem, &icBox, ib);
                    DeleteObject(ib);
                    DrawBorderRect(mem, icBox, COL_BORDER_DIM);

                    bool drewIcon = false;
                    {
                        std::lock_guard<std::mutex> lk(g_shop.mtx);
                        auto it = g_shop.iconBitmaps.find(m.primaryItemId);
                        if (it != g_shop.iconBitmaps.end() && it->second) {
                            gfx.DrawImage(it->second.get(), icBox.left + 3, icBox.top + 3, 38, 38);
                            drewIcon = true;
                        }
                    }
                    if (!drewIcon) {
                        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
                        SetTextColor(mem, COL_TEXT_CYAN);
                        DrawTextW(mem, L"★", -1, &icBox, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                        SelectObject(mem, oldF);
                    }

                    int titleLeft = x + 58;
                    if (!m.badge.empty()) {
                        RECT bgRc = { x + 8, y + 58, x + 52, y + 74 };
                        HBRUSH bb = CreateSolidBrush(COL_BTN_GOLD_B);
                        FillRect(mem, &bgRc, bb);
                        DeleteObject(bb);
                        DrawBorderRect(mem, bgRc, COL_BORDER_GOLD);
                        oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
                        SetTextColor(mem, COL_TEXT_MAIN);
                        DrawTextW(mem, m.badge.c_str(), -1, &bgRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, oldF);
                    }

                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_MAIN);
                    RECT tRc = { titleLeft, y + 7, x + colW - 8, y + 25 };
                    DrawTextW(mem, m.title.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_MUTED);
                    std::wstring desc = m.description;
                    if (desc.empty() && !m.items.empty()) {
                        for (size_t bi = 0; bi < m.items.size() && bi < 3; ++bi) {
                            if (bi > 0) desc += L", ";
                            desc += (m.items[bi].label.empty() ? (L"#" + std::to_wstring(m.items[bi].itemId)) : m.items[bi].label);
                            desc += L" x" + std::to_wstring(m.items[bi].count);
                        }
                    }
                    RECT dRc = { titleLeft, y + 26, x + colW - 8, y + 54 };
                    DrawTextW(mem, desc.c_str(), -1, &dRc, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);

                    bool soldOut = (m.stockLimit > 0 && m.remaining <= 0);
                    std::wstring stockStr = (m.stockLimit < 0)
                        ? nage::Tr(L"ไม่จำกัด", L"Unlimited", L"不限量")
                        : (soldOut ? nage::Tr(L"หมดสต็อก", L"Sold Out", L"已售罄") : (nage::Tr(L"เหลือ ", L"Left ", L"剩余 ") + FormatNumber(m.remaining) + L"/" + FormatNumber(m.stockLimit)));
                    SetTextColor(mem, soldOut ? COL_TEXT_ERR : (m.stockLimit > 0 ? COL_TEXT_OK : COL_TEXT_MUTED));
                    RECT stRc = { titleLeft, y + 56, x + colW - 104, y + 72 };
                    DrawTextW(mem, stockStr.c_str(), -1, &stRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                    bool isOnlineCur = (m.currencyType == "online");
                    bool isEventCur  = (m.currencyType == "event");
                    int effPrice = ComputeEffectiveMallPrice(m, isVipCopy, vipDiscCopy);
                    SelectObject(mem, fontBold_);
                    SetTextColor(mem, isEventCur ? RGB(214, 174, 232) : (isOnlineCur ? COL_TEXT_CYAN : COL_TEXT_GOLD));
                    RECT prRc = { titleLeft, y + 73, x + colW - 102, y + 92 };
                    std::wstring prStr = FormatNumber(effPrice) + (isEventCur ? L" EP" : (isOnlineCur ? L" OP" : L" Pt"));
                    if (effPrice < m.pricePoints) prStr += L" (-VIP)";
                    DrawTextW(mem, prStr.c_str(), -1, &prRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(mem, oldF);

                    RECT giftRc = { x + colW - 98, y + 64, x + colW - 66, y + 91 };
                    RECT buyRc  = { x + colW - 63, y + 64, x + colW - 7,  y + 91 };
                    if (soldOut) {
                        DrawButton(mem, buyRc, nage::Tr(L"หมด", L"Out", L"售罄"), fontSmall_, COL_BG_EDIT, COL_BG_DEEP, COL_BORDER_DIM, COL_TEXT_MUTED);
                    } else {
                        DrawButton(mem, giftRc, nage::Tr(L"ส่ง", L"Gift", L"赠"), fontSmall_,
                            hoverGiftBtnIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_T : COL_BTN_OLIVE_T,
                            hoverGiftBtnIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_B : COL_BTN_OLIVE_B,
                            COL_BORDER_DIM, COL_TEXT_MAIN);
                        bool isConfirming = (pendingBuyMallId_ == m.mallId);
                        DrawButton(mem, buyRc, isConfirming ? nage::Tr(L"ยืนยัน?", L"Confirm", L"确认?") : nage::Tr(L"ซื้อ", L"Buy", L"购买"), fontBold_,
                            isConfirming ? COL_BTN_GREEN_T : (hoverBtnIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_T : (isOnlineCur ? COL_BTN_CYAN_T : COL_BTN_GOLD_T)),
                            isConfirming ? COL_BTN_GREEN_B : (hoverBtnIdx_ == static_cast<int>(i) ? COL_BTN_CYAN_B : (isOnlineCur ? COL_BTN_CYAN_B : COL_BTN_GOLD_B)),
                            COL_FRAME_HI, COL_TEXT_MAIN);
                    }
                }
            }
        }

        }
        SelectClipRgn(mem, nullptr);
        DeleteObject(clip);

        // Slim visual scrollbar (when content exceeds visible area)
        if (maxScrollDraw > 0) {
            int trackTop = area.top + 6;
            int trackBot = area.bottom - 6;
            int trackH = trackBot - trackTop;
            int viewH = area.bottom - area.top;
            int totalH = viewH + maxScrollDraw;
            int thumbH = std::max(28, trackH * viewH / std::max(1, totalH));
            int thumbMaxTravel = std::max(1, trackH - thumbH);
            int thumbY = trackTop + (scrollY_ * thumbMaxTravel / maxScrollDraw);
            RECT trackRc = { area.right - 9, trackTop, area.right - 4, trackBot };
            HBRUSH trBr = CreateSolidBrush(COL_BG_EDIT);
            FillRect(mem, &trackRc, trBr);
            DeleteObject(trBr);
            RECT thumbRc = { area.right - 9, thumbY, area.right - 4, thumbY + thumbH };
            HBRUSH thBr = CreateSolidBrush(COL_FRAME_HI);
            FillRect(mem, &thumbRc, thBr);
            DeleteObject(thBr);
        }
    }

    // 6. Footer Status Strip
    RECT foot = { 12, rc.bottom - 30, rc.right - 12, rc.bottom - 8 };
    FillVertGrad(mem, foot, COL_HDR_TOP, COL_BG_EDIT);
    DrawBorderRect(mem, foot, COL_BORDER_DIM);
    oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
    SetTextColor(mem, statusErr ? COL_TEXT_ERR : COL_TEXT_MAIN);
    RECT stMsgRc = { 20, rc.bottom - 29, rc.right - 204, rc.bottom - 9 };
    DrawTextW(mem, statusCopy.c_str(), -1, &stMsgRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SetTextColor(mem, COL_TEXT_MUTED);
    RECT hintRc = { rc.right - 200, rc.bottom - 29, rc.right - 18, rc.bottom - 9 };
    DrawTextW(mem, activeCat_ == TAB_TOPUP_QR ? nage::Tr(L"สแกน QR แล้วกดแจ้งโอน • F10", L"Scan QR & Confirm • F10", L"扫码并确认付款 • F10") : nage::Tr(L"เลื่อนลูกกลิ้งเพื่อดูเพิ่ม • F10", L"Scroll for more • F10", L"滚动查看更多 • F10"), -1, &hintRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, oldF);

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void ShopUI::HandleMouseMove(int x, int y) {
    POINT pt = { x, y };
    int newHdr = 0;
    if (PtInRect(&GetHeaderSHeroRect(), pt)) newHdr = 5;
    else if (PtInRect(&GetHeaderTopupRect(), pt)) newHdr = 4;
    else if (PtInRect(&GetHeaderRefreshRect(), pt)) newHdr = 1;
    else if (PtInRect(&GetHeaderAuthRect(), pt)) newHdr = 2;
    else if (PtInRect(&GetCloseBtnRect(), pt)) newHdr = 3;

    int newTab = -1;
    for (int i = 0; i < TAB_COUNT; ++i) {
        RECT tr = GetTabRect(i);
        if (PtInRect(&tr, pt)) { newTab = i; break; }
    }

    int newBtn = -1;
    int newGiftBtn = -1;
    bool newPull = false;
    bool newCheckin = false;
    int newRewardIdx = -1;
    int newCraftSub = -1;
    int newVipIdx = -1;
    int newMissionIdx = -1;
    int newOfficeSub = -1;
    int newTopupCtrl = 0;
    RECT area = GetContentArea();
    if (!loginOverlayOpen_ && !redeemOverlayOpen_ && !giftOverlayOpen_ && !recoverOverlayOpen_ && PtInRect(&area, pt)) {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (activeCat_ == TAB_TOPUP_QR) {
            if (g_shop.sessionToken.empty()) {
                RECT lRc = GetTopupLoginBtnRect();
                if (PtInRect(&lRc, pt)) newTopupCtrl = 14;
            } else {
                for (int i = 0; i < 9; ++i) {
                    RECT pr = GetTopupPresetRect(i);
                    if (PtInRect(&pr, pt)) { newTopupCtrl = i + 1; break; }
                }
                if (newTopupCtrl == 0) {
                    RECT rCreate = GetTopupCreateBtnRect();
                    RECT rRef = GetTopupRefreshBtnRect();
                    RECT rConf = GetTopupConfirmBtnRect();
                    RECT rCanc = GetTopupCancelBtnRect();
                    if (PtInRect(&rCreate, pt)) newTopupCtrl = 10;
                    else if (PtInRect(&rRef, pt)) newTopupCtrl = 11;
                    else if (!g_shop.tmwIdPay.empty() && PtInRect(&rConf, pt)) newTopupCtrl = 12;
                    else if (!g_shop.tmwIdPay.empty() && PtInRect(&rCanc, pt)) newTopupCtrl = 13;
                }
            }
        } else if (activeCat_ == TAB_CRAFT) {
            RECT srcBtn = { area.right - 232, area.top + 7, area.right - 16, area.top + 31 };
            if (PtInRect(&srcBtn, pt)) newCraftSub = 10;
            for (int f = 0; f < 6 && newCraftSub < 0; ++f) {
                int fw = (area.right - area.left - 24 - 5 * 4) / 6;
                RECT fr = { area.left + 8 + f * (fw + 4), area.top + 38, area.left + 8 + f * (fw + 4) + fw, area.top + 60 };
                if (PtInRect(&fr, pt)) newCraftSub = f;
            }
            if (newCraftSub < 0 && pt.y >= area.top + 64 && pt.y < area.bottom) {
                const char* wantCraft = kCraftCatKeys[std::max(0, std::min(5, craftCatFilter_))];
                int idx = 0;
                for (const auto& cr : g_shop.craftRecipes) {
                    if (craftCatFilter_ != 0 && cr.category != wantCraft) continue;
                    int cy = area.top + 68 + idx * 82 - scrollY_;
                    if (cy + 76 >= area.top + 64 && cy <= area.bottom) {
                        RECT bRc = { area.right - 124, cy + 20, area.right - 26, cy + 54 };
                        if (PtInRect(&bRc, pt)) { newCraftSub = 100 + idx; break; }
                    }
                    ++idx;
                }
            }
        } else if (activeCat_ == TAB_VIP) {
            int y = area.top + 8 - scrollY_ + 78;
            for (size_t i = 0; i < g_shop.vipPackages.size(); ++i) {
                RECT bRc = { area.right - 134, y + 18, area.right - 28, y + 52 };
                if (PtInRect(&bRc, pt)) { newVipIdx = static_cast<int>(i); break; }
                y += 78;
            }
        } else if (activeCat_ == TAB_MISSIONS) {
            for (size_t i = 0; i < g_shop.missions.size(); ++i) {
                int cy = area.top + 10 + static_cast<int>(i) * 70 - scrollY_;
                RECT bRc = { area.right - 128, cy + 16, area.right - 26, cy + 48 };
                if (g_shop.missions[i].eligible && PtInRect(&bRc, pt)) { newMissionIdx = static_cast<int>(i); break; }
            }
        } else if (activeCat_ == TAB_OFFICE) {
            RECT sub0 = { area.left + 234, area.top + 7, area.left + 334, area.top + 31 };
            RECT sub1 = { area.left + 338, area.top + 7, area.left + 444, area.top + 31 };
            RECT subR = { area.left + 448, area.top + 7, area.right - 16, area.top + 31 };
            if (PtInRect(&sub0, pt)) newOfficeSub = 0;
            else if (PtInRect(&sub1, pt)) newOfficeSub = 1;
            else if (PtInRect(&subR, pt)) newOfficeSub = 2;
            else if (officeSubTab_ == 1 && pt.y >= area.top + 36 && pt.y < area.bottom) {
                int y = area.top + 40 - scrollY_ + 26;
                for (size_t i = 0; i < g_shop.upgradeBreaks.size(); ++i) {
                    if (g_shop.upgradeBreaks[i].canRecover && y + 54 >= area.top + 36 && y <= area.bottom) {
                        RECT bRc = { area.right - 142, y + 11, area.right - 24, y + 43 };
                        if (PtInRect(&bRc, pt)) { newOfficeSub = static_cast<int>(200 + i); break; }
                    }
                    y += 60;
                }
            }
        } else if (activeCat_ == TAB_REWARDS) {
            int y = area.top + 42 - scrollY_;
            RECT chkBtn = GetRewardsCheckinBtnRect();
            chkBtn.top = y + 8; chkBtn.bottom = y + 40;
            if (!g_shop.sessionToken.empty() && !g_shop.checkedInToday && PtInRect(&chkBtn, pt)) newCheckin = true;
            y += 58 + 24;
            for (size_t i = 0; i < g_shop.levelRewards.size(); ++i) {
                RECT bRc = { area.right - 126, y + 9, area.right - 26, y + 39 };
                if (g_shop.levelRewards[i].eligible && PtInRect(&bRc, pt)) { newRewardIdx = static_cast<int>(i); break; }
                y += 54;
            }
            if (newRewardIdx < 0) {
                y += 8 + 24;
                for (size_t i = 0; i < g_shop.tiers.size(); ++i) {
                    RECT bRc = { area.right - 126, y + 9, area.right - 26, y + 39 };
                    if (g_shop.tiers[i].eligible && PtInRect(&bRc, pt)) { newRewardIdx = static_cast<int>(1000 + i); break; }
                    y += 54;
                }
            }
        } else if (activeCat_ == TAB_INBOX) {
            RECT pullRc = GetInboxPullBtnRect();
            if (PtInRect(&pullRc, pt)) {
                newPull = true;
            } else {
                for (size_t i = 0; i < g_shop.inbox.size(); ++i) {
                    int cy = area.top + 42 + static_cast<int>(i) * 58 - scrollY_;
                    RECT btnRc = { area.right - 126, cy + 11, area.right - 26, cy + 41 };
                    if (PtInRect(&btnRc, pt)) { newBtn = static_cast<int>(i); break; }
                }
            }
        } else if (activeCat_ <= TAB_ONLINE_SHOP) {
            const char* want = kCatKeys[activeCat_];
            int idx = 0;
            for (const auto& m : g_shop.catalog) {
                if (activeCat_ != 0 && m.category != want) continue;
                int col = idx % 2, row = idx / 2;
                int cx = area.left + 9 + col * 266;
                int cy = area.top + 8 + row * 108 - scrollY_;
                RECT giftRc = { cx + 258 - 98, cy + 64, cx + 258 - 66, cy + 91 };
                RECT card = { cx, cy, cx + 258, cy + 100 };
                if (PtInRect(&giftRc, pt)) { newGiftBtn = idx; newBtn = idx; break; }
                if (PtInRect(&card, pt)) { newBtn = idx; break; }
                ++idx;
            }
        }
    }

    if (newHdr != hoverHeaderBtn_ || newTab != hoverTabIdx_ || newBtn != hoverBtnIdx_ || newGiftBtn != hoverGiftBtnIdx_ ||
        newPull != hoverPullBtn_ || newCheckin != hoverCheckinBtn_ || newRewardIdx != hoverRewardIdx_ ||
        newCraftSub != hoverCraftSub_ || newVipIdx != hoverVipIdx_ || newMissionIdx != hoverMissionIdx_ ||
        newOfficeSub != hoverOfficeSub_ || newTopupCtrl != hoverTopupCtrl_) {
        hoverHeaderBtn_ = newHdr;
        hoverTabIdx_ = newTab;
        hoverBtnIdx_ = newBtn;
        hoverGiftBtnIdx_ = newGiftBtn;
        hoverPullBtn_ = newPull;
        hoverCheckinBtn_ = newCheckin;
        hoverRewardIdx_ = newRewardIdx;
        hoverCraftSub_ = newCraftSub;
        hoverVipIdx_ = newVipIdx;
        hoverMissionIdx_ = newMissionIdx;
        hoverOfficeSub_ = newOfficeSub;
        hoverTopupCtrl_ = newTopupCtrl;
        InvalidateRect(shopHwnd_, nullptr, FALSE);
    }
}

void ShopUI::HandleClick(int x, int y) {
    POINT pt = { x, y };
    if (PtInRect(&GetCloseBtnRect(), pt)) {
        SetVisible(false);
        return;
    }
    if (PtInRect(&GetHeaderSHeroRect(), pt)) {
        int targetCid = GetSelectedCharPropId();
        bool alreadySHero = false;
        std::wstring onlineName = IsInWorld() ? AnsiToWideCP874(ReadPlayerState().name) : L"";
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            const ShopCharEntry* matched = nullptr;
            if (targetCid > 0) {
                for (const auto& ce : g_shop.characters) {
                    if (ce.charPropId == targetCid) { matched = &ce; break; }
                }
            }
            if (!matched && !onlineName.empty()) {
                for (const auto& ce : g_shop.characters) {
                    if (_wcsicmp(ce.charName.c_str(), onlineName.c_str()) == 0) { matched = &ce; break; }
                }
            }
            if (!matched && !g_shop.characters.empty()) matched = &g_shop.characters[0];
            if (matched) {
                targetCid = matched->charPropId;
                if (matched->hero >= 2) {
                    alreadySHero = true;
                    g_shop.statusText = nage::Tr(L"ตัวละครนี้เป็น S-HERO แล้ว (สามารถสวมใส่ชุด/อาวุธ S-Hero ได้ทันที)", L"Character is already S-HERO (can equip S-Hero gear now)", L"该角色已是 S-HERO（可直接穿戴 S-Hero 装备）");
                    g_shop.statusIsError = false;
                }
            }
        }
        if (alreadySHero) {
            InvalidateRect(shopHwnd_, nullptr, FALSE);
            return;
        }
        StartPromoteSHero(targetCid);
        return;
    }
    if (PtInRect(&GetHeaderTopupRect(), pt)) {
        OpenTab(TAB_TOPUP_QR);
        return;
    }
    if (PtInRect(&GetHeaderRefreshRect(), pt)) {
        pendingBuyMallId_ = 0;
        pendingCraftRecipeId_ = 0;
        pendingVipPkgId_ = 0;
        StartFetchCatalog();
        StartFetchMe();
        if (activeCat_ == TAB_BOSS) StartFetchBosses();
        else if (activeCat_ == TAB_CRAFT) StartFetchCraftCatalog();
        else if (activeCat_ == TAB_VIP) StartFetchVip();
        else if (activeCat_ == TAB_MISSIONS) StartFetchMissions();
        else if (activeCat_ == TAB_OFFICE) {
            int cid = GetSelectedCharPropId();
            if (cid > 0) {
                if (officeSubTab_ == 0) StartFetchOffice(cid);
                else StartFetchRecover(cid);
            }
        }
        return;
    }
    if (PtInRect(&GetHeaderAuthRect(), pt)) {
        pendingBuyMallId_ = 0;
        ShowLoginOverlay(!loginOverlayOpen_);
        return;
    }

    for (int i = 0; i < TAB_COUNT; ++i) {
        RECT tr = GetTabRect(i);
        if (PtInRect(&tr, pt)) {
            if (activeCat_ != i || redeemOverlayOpen_ || giftOverlayOpen_ || recoverOverlayOpen_) {
                OpenTab(i);
            }
            return;
        }
    }

    if (loginOverlayOpen_ || redeemOverlayOpen_ || giftOverlayOpen_ || recoverOverlayOpen_) return;
    RECT area = GetContentArea();
    if (!PtInRect(&area, pt)) {
        pendingBuyMallId_ = 0;
        pendingCraftRecipeId_ = 0;
        pendingVipPkgId_ = 0;
        return;
    }

    if (activeCat_ == TAB_TOPUP_QR) {
        bool loggedIn = false, tmwEnabled = true, tmwBusy = false, hasQr = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            loggedIn = !g_shop.sessionToken.empty();
            tmwEnabled = g_shop.tmwEnabled;
            tmwBusy = g_shop.tmwBusy;
            hasQr = !g_shop.tmwIdPay.empty();
        }
        if (!loggedIn) {
            RECT lRc = GetTopupLoginBtnRect();
            if (PtInRect(&lRc, pt)) ShowLoginOverlay(true);
            return;
        }
        for (int i = 0; i < 9; ++i) {
            RECT pr = GetTopupPresetRect(i);
            if (PtInRect(&pr, pt)) {
                selectedTopupIdx_ = i;
                InvalidateRect(shopHwnd_, nullptr, FALSE);
                return;
            }
        }
        RECT rCreate = GetTopupCreateBtnRect();
        if (PtInRect(&rCreate, pt)) {
            if (tmwEnabled && !tmwBusy) {
                int idx = (selectedTopupIdx_ >= 0 && selectedTopupIdx_ < 9) ? selectedTopupIdx_ : 1;
                StartTmwCreate(kTopupPresets[idx]);
            }
            return;
        }
        RECT rRef = GetTopupRefreshBtnRect();
        if (PtInRect(&rRef, pt)) {
            StartFetchMe();
            return;
        }
        RECT rConf = GetTopupConfirmBtnRect();
        if (hasQr && !tmwBusy && PtInRect(&rConf, pt)) {
            StartTmwConfirm();
            return;
        }
        RECT rCanc = GetTopupCancelBtnRect();
        if (hasQr && !tmwBusy && PtInRect(&rCanc, pt)) {
            StartTmwCancel();
            return;
        }
        return;
    }

    if (activeCat_ == TAB_CRAFT) {
        RECT srcBtn = { area.right - 232, area.top + 7, area.right - 16, area.top + 31 };
        if (PtInRect(&srcBtn, pt)) {
            craftUseWarehouse_ = !craftUseWarehouse_;
            InvalidateRect(shopHwnd_, nullptr, FALSE);
            return;
        }
        for (int f = 0; f < 6; ++f) {
            int fw = (area.right - area.left - 24 - 5 * 4) / 6;
            RECT fr = { area.left + 8 + f * (fw + 4), area.top + 38, area.left + 8 + f * (fw + 4) + fw, area.top + 60 };
            if (PtInRect(&fr, pt)) {
                craftCatFilter_ = f;
                scrollY_ = 0;
                pendingCraftRecipeId_ = 0;
                InvalidateRect(shopHwnd_, nullptr, FALSE);
                return;
            }
        }
        int clickedRecipeId = 0;
        std::wstring recipeTitle;
        bool loggedIn = false;
        if (pt.y >= area.top + 64 && pt.y < area.bottom) {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            loggedIn = !g_shop.sessionToken.empty();
            const char* wantCraft = kCraftCatKeys[std::max(0, std::min(5, craftCatFilter_))];
            int idx = 0;
            for (const auto& cr : g_shop.craftRecipes) {
                if (craftCatFilter_ != 0 && cr.category != wantCraft) continue;
                int cy = area.top + 68 + idx * 82 - scrollY_;
                if (cy + 76 >= area.top + 64 && cy <= area.bottom) {
                    RECT bRc = { area.right - 124, cy + 20, area.right - 26, cy + 54 };
                    if (PtInRect(&bRc, pt)) {
                        clickedRecipeId = cr.recipeId;
                        recipeTitle = cr.title;
                        break;
                    }
                }
                ++idx;
            }
        }
        if (clickedRecipeId > 0) {
            if (!loggedIn) { ShowLoginOverlay(true); return; }
            int cid = GetSelectedCharPropId();
            if (cid <= 0) {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.statusText = nage::Tr(L"กรุณาเลือกตัวละครก่อนทำการคราฟต์", L"Please select a character before crafting", L"合成前请先选择角色");
                g_shop.statusIsError = true;
                InvalidateRect(shopHwnd_, nullptr, FALSE);
                return;
            }
            if (pendingCraftRecipeId_ == clickedRecipeId) {
                pendingCraftRecipeId_ = 0;
                StartCraft(clickedRecipeId, cid, craftUseWarehouse_);
            } else {
                pendingCraftRecipeId_ = clickedRecipeId;
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.statusText = nage::Tr(L"กด 'ยืนยันคราฟต์?' อีกครั้งเพื่อคราฟต์ \"", L"Click 'Confirm?' again to craft \"", L"再次点击「确认合成?」以合成 \"") + recipeTitle + L"\"";
                g_shop.statusIsError = false;
                InvalidateRect(shopHwnd_, nullptr, FALSE);
            }
        }
        return;
    }

    if (activeCat_ == TAB_VIP) {
        int clickedPkgId = 0;
        std::wstring pkgTitle;
        int pkgPrice = 0;
        bool loggedIn = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            loggedIn = !g_shop.sessionToken.empty();
            int y = area.top + 8 - scrollY_ + 78;
            for (size_t i = 0; i < g_shop.vipPackages.size(); ++i) {
                RECT bRc = { area.right - 134, y + 18, area.right - 28, y + 52 };
                if (PtInRect(&bRc, pt)) {
                    clickedPkgId = g_shop.vipPackages[i].packageId;
                    pkgTitle = g_shop.vipPackages[i].title;
                    pkgPrice = g_shop.vipPackages[i].pricePoints;
                    break;
                }
                y += 78;
            }
        }
        if (clickedPkgId > 0) {
            if (!loggedIn) { ShowLoginOverlay(true); return; }
            if (pendingVipPkgId_ == clickedPkgId) {
                pendingVipPkgId_ = 0;
                StartBuyVip(clickedPkgId);
            } else {
                pendingVipPkgId_ = clickedPkgId;
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.statusText = nage::Tr(L"กด 'ยืนยันซื้อ VIP?' อีกครั้งเพื่อซื้อ ", L"Click 'Confirm VIP?' again to buy ", L"再次点击「确认购买?」以购买 ") + pkgTitle + L" (" + FormatNumber(pkgPrice) + L" Pt)";
                g_shop.statusIsError = false;
                InvalidateRect(shopHwnd_, nullptr, FALSE);
            }
        }
        return;
    }

    if (activeCat_ == TAB_MISSIONS) {
        int clickedMissionId = 0;
        bool loggedIn = false;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            loggedIn = !g_shop.sessionToken.empty();
            for (size_t i = 0; i < g_shop.missions.size(); ++i) {
                int cy = area.top + 10 + static_cast<int>(i) * 70 - scrollY_;
                RECT bRc = { area.right - 128, cy + 16, area.right - 26, cy + 48 };
                if (g_shop.missions[i].eligible && PtInRect(&bRc, pt)) {
                    clickedMissionId = g_shop.missions[i].missionId;
                    break;
                }
            }
        }
        if (!loggedIn) { ShowLoginOverlay(true); return; }
        if (clickedMissionId > 0) StartClaimMission(clickedMissionId);
        return;
    }

    if (activeCat_ == TAB_OFFICE) {
        RECT sub0 = { area.left + 234, area.top + 7, area.left + 334, area.top + 31 };
        RECT sub1 = { area.left + 338, area.top + 7, area.left + 444, area.top + 31 };
        RECT subR = { area.left + 448, area.top + 7, area.right - 16, area.top + 31 };
        int cid = GetSelectedCharPropId();
        if (PtInRect(&sub0, pt)) {
            officeSubTab_ = 0;
            scrollY_ = 0;
            if (cid > 0) StartFetchOffice(cid);
            InvalidateRect(shopHwnd_, nullptr, FALSE);
            return;
        }
        if (PtInRect(&sub1, pt)) {
            officeSubTab_ = 1;
            scrollY_ = 0;
            StartFetchUpgradeBreaks();
            if (cid > 0) StartFetchRecover(cid);
            InvalidateRect(shopHwnd_, nullptr, FALSE);
            return;
        }
        if (PtInRect(&subR, pt)) {
            if (officeSubTab_ == 0) {
                if (cid > 0) StartFetchOffice(cid);
            } else {
                StartFetchUpgradeBreaks();
                if (cid > 0) StartFetchRecover(cid);
            }
            return;
        }
        if (officeSubTab_ == 1 && pt.y >= area.top + 36 && pt.y < area.bottom) {
            bool loggedIn = false;
            ShopUpgradeBreak chosen;
            bool found = false;
            {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                loggedIn = !g_shop.sessionToken.empty();
                int y = area.top + 40 - scrollY_ + 26;
                for (size_t i = 0; i < g_shop.upgradeBreaks.size(); ++i) {
                    if (g_shop.upgradeBreaks[i].canRecover && y + 54 >= area.top + 36 && y <= area.bottom) {
                        RECT bRc = { area.right - 142, y + 11, area.right - 24, y + 43 };
                        if (PtInRect(&bRc, pt)) {
                            chosen = g_shop.upgradeBreaks[i];
                            found = true;
                            break;
                        }
                    }
                    y += 60;
                }
            }
            if (found) {
                if (!loggedIn) { ShowLoginOverlay(true); return; }
                int targetCid = (cid > 0) ? cid : chosen.charPropId;
                ShowBreakConfirmOverlay(true, chosen.breakId, targetCid, chosen.itemId, chosen.itemName,
                    chosen.upgradeGrade, chosen.feeAmount, chosen.feeCurrency);
            }
        }
        return;
    }

    if (activeCat_ == TAB_REWARDS) {
        bool loggedIn = false, checkedIn = false, clickedCheckin = false;
        int clickedRewardId = 0, clickedTierId = 0;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            loggedIn = !g_shop.sessionToken.empty();
            checkedIn = g_shop.checkedInToday;
            int y = area.top + 42 - scrollY_;
            RECT chkBtn = GetRewardsCheckinBtnRect();
            chkBtn.top = y + 8; chkBtn.bottom = y + 40;
            if (PtInRect(&chkBtn, pt)) {
                clickedCheckin = true;
            } else {
                y += 58 + 24;
                for (size_t i = 0; i < g_shop.levelRewards.size(); ++i) {
                    RECT bRc = { area.right - 126, y + 9, area.right - 26, y + 39 };
                    if (g_shop.levelRewards[i].eligible && PtInRect(&bRc, pt)) {
                        clickedRewardId = g_shop.levelRewards[i].rewardId;
                        break;
                    }
                    y += 54;
                }
                if (clickedRewardId == 0) {
                    y += 8 + 24;
                    for (size_t i = 0; i < g_shop.tiers.size(); ++i) {
                        RECT bRc = { area.right - 126, y + 9, area.right - 26, y + 39 };
                        if (g_shop.tiers[i].eligible && PtInRect(&bRc, pt)) {
                            clickedTierId = g_shop.tiers[i].tierId;
                            break;
                        }
                        y += 54;
                    }
                }
            }
        }
        if (clickedCheckin) {
            if (!loggedIn) ShowLoginOverlay(true);
            else if (!checkedIn) StartDailyCheckin();
            return;
        }
        if (clickedRewardId > 0) {
            int charPropId = GetSelectedCharPropId();
            if (charPropId > 0) StartClaimLevelReward(clickedRewardId, charPropId);
        } else if (clickedTierId > 0) {
            StartClaimTopupTier(clickedTierId);
        }
        return;
    }

    if (activeCat_ == TAB_BOSS) return;

    if (activeCat_ == TAB_INBOX) {
        RECT pullRc = GetInboxPullBtnRect();
        if (PtInRect(&pullRc, pt)) {
            StartPullPendingMileage(GetSelectedCharPropId());
            return;
        }
        long long deliverInboxId = 0;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            for (size_t i = 0; i < g_shop.inbox.size(); ++i) {
                if (g_shop.inbox[i].status != "pending") continue;
                int cy = area.top + 42 + static_cast<int>(i) * 58 - scrollY_;
                RECT btnRc = { area.right - 126, cy + 11, area.right - 26, cy + 41 };
                if (PtInRect(&btnRc, pt)) {
                    deliverInboxId = g_shop.inbox[i].inboxId;
                    break;
                }
            }
        }
        if (deliverInboxId > 0) {
            int charPropId = GetSelectedCharPropId();
            if (charPropId <= 0) {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.statusText = nage::Tr(L"ไม่พบตัวละครในบัญชีนี้สำหรับส่งเข้าคลัง", L"No character found on this account for delivery", L"未找到可用于接收物品的角色");
                g_shop.statusIsError = true;
                InvalidateRect(shopHwnd_, nullptr, FALSE);
            } else {
                StartDeliver(deliverInboxId, charPropId);
            }
        }
        return;
    }

    // Mall item Buy / Gift
    int clickedMallId = 0;
    bool clickedGift = false;
    bool soldOut = false;
    bool loggedIn = false;
    std::string currencyType = "points";
    std::wstring itemTitle;
    int effPrice = 0;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        loggedIn = !g_shop.sessionToken.empty();
        const char* want = kCatKeys[activeCat_];
        int idx = 0;
        for (const auto& m : g_shop.catalog) {
            if (activeCat_ != 0 && m.category != want) continue;
            int col = idx % 2, row = idx / 2;
            int cx = area.left + 9 + col * 266;
            int cy = area.top + 8 + row * 108 - scrollY_;
            RECT giftRc = { cx + 258 - 98, cy + 64, cx + 258 - 66, cy + 91 };
            RECT buyRc  = { cx + 258 - 63, cy + 64, cx + 258 - 7,  cy + 91 };
            if (PtInRect(&giftRc, pt)) {
                clickedMallId = m.mallId;
                clickedGift = true;
                soldOut = (m.stockLimit > 0 && m.remaining <= 0);
                itemTitle = m.title;
                currencyType = m.currencyType;
                effPrice = ComputeEffectiveMallPrice(m, g_shop.isVip, g_shop.vipDiscountPct);
                break;
            }
            if (PtInRect(&buyRc, pt)) {
                clickedMallId = m.mallId;
                clickedGift = false;
                soldOut = (m.stockLimit > 0 && m.remaining <= 0);
                itemTitle = m.title;
                currencyType = m.currencyType;
                effPrice = ComputeEffectiveMallPrice(m, g_shop.isVip, g_shop.vipDiscountPct);
                break;
            }
            ++idx;
        }
    }

    if (clickedMallId > 0 && !soldOut) {
        if (!loggedIn) {
            ShowLoginOverlay(true);
            return;
        }
        if (clickedGift) {
            pendingBuyMallId_ = 0;
            ShowGiftOverlay(true, clickedMallId, itemTitle, effPrice, currencyType);
            return;
        }
        if (pendingBuyMallId_ == clickedMallId) {
            pendingBuyMallId_ = 0;
            StartBuy(clickedMallId, 1);
        } else {
            pendingBuyMallId_ = clickedMallId;
            const wchar_t* unit = (currencyType == "online") ? L" OP)" : (currencyType == "event" ? L" EP)" : L" Pt)");
            {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.statusText = nage::Tr(L"กด 'ยืนยัน?' อีกครั้งเพื่อซื้อ \"", L"Click 'Confirm' again to buy \"", L"再次点击「确认?」以购买 \"") + itemTitle + L"\" (" + FormatNumber(effPrice) + unit;
                g_shop.statusIsError = false;
            }
            InvalidateRect(shopHwnd_, nullptr, FALSE);
        }
    } else if (pendingBuyMallId_ != 0) {
        pendingBuyMallId_ = 0;
        InvalidateRect(shopHwnd_, nullptr, FALSE);
    }
}

void ShopUI::HandleWheel(int delta) {
    if (loginOverlayOpen_ || redeemOverlayOpen_ || giftOverlayOpen_ || recoverOverlayOpen_) return;
    int maxS = GetMaxScroll();
    scrollY_ -= (delta / 120) * 44;
    if (scrollY_ < 0) scrollY_ = 0;
    if (scrollY_ > maxS) scrollY_ = maxS;
    InvalidateRect(shopHwnd_, nullptr, FALSE);
}

LRESULT CALLBACK ShopUI::ShopWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ShopUI* self = reinterpret_cast<ShopUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<ShopUI*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return 0;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        self->PaintShop(hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetTextColor(hdc, COL_TEXT_MAIN);
        SetBkColor(hdc, COL_BG_EDIT);
        return reinterpret_cast<LRESULT>(self->brushEdit_);
    }

    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        bool pressed = (dis->itemState & ODS_SELECTED) != 0;
        wchar_t txt[64] = {};
        GetWindowTextW(dis->hwndItem, txt, 63);
        if (dis->CtlID == ID_SHOP_BTN_LOGIN || dis->CtlID == ID_SHOP_BTN_GIFT) {
            DrawButton(dis->hDC, dis->rcItem, txt, self->fontBold_, COL_BTN_CYAN_T, COL_BTN_CYAN_B, COL_FRAME_HI, COL_TEXT_MAIN, pressed);
            return TRUE;
        }
        if (dis->CtlID == ID_SHOP_BTN_REDEEM || dis->CtlID == ID_SHOP_BTN_RECOVER) {
            bool isConfirm = (dis->CtlID == ID_SHOP_BTN_RECOVER && self->breakConfirmOpen_);
            DrawButton(dis->hDC, dis->rcItem, txt, self->fontBold_,
                isConfirm ? COL_BTN_GREEN_T : COL_BTN_GOLD_T,
                isConfirm ? COL_BTN_GREEN_B : COL_BTN_GOLD_B,
                COL_FRAME_HI, COL_TEXT_MAIN, pressed);
            return TRUE;
        }
        if (dis->CtlID == ID_SHOP_BTN_CANCEL || dis->CtlID == ID_SHOP_BTN_RCANCEL ||
            dis->CtlID == ID_SHOP_BTN_GCANCEL || dis->CtlID == ID_SHOP_BTN_RECCANC) {
            DrawButton(dis->hDC, dis->rcItem, txt, self->fontMain_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MAIN, pressed);
            return TRUE;
        }
        break;
    }

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            if (self->loginOverlayOpen_) self->ShowLoginOverlay(false);
            else if (self->redeemOverlayOpen_) self->ShowRedeemOverlay(false);
            else if (self->giftOverlayOpen_) self->ShowGiftOverlay(false);
            else if (self->breakConfirmOpen_) self->ShowBreakConfirmOverlay(false);
            else if (self->recoverOverlayOpen_) self->ShowRecoverOverlay(false);
            else self->SetVisible(false);
            return 0;
        }
        break;

    case WM_SETCURSOR: {
        HCURSOR cur = self->dragging_
            ? LoadCursorW(nullptr, IDC_SIZEALL)
            : LoadCursorW(nullptr, (self->hoverHeaderBtn_ || self->hoverTabIdx_ >= 0 || self->hoverBtnIdx_ >= 0 ||
                                    self->hoverPullBtn_ || self->hoverTopupCtrl_ > 0 || self->hoverCraftSub_ >= 0 ||
                                    self->hoverVipIdx_ >= 0 || self->hoverMissionIdx_ >= 0 || self->hoverOfficeSub_ >= 0) ? IDC_HAND : IDC_ARROW);
        self->EnsureCursorVisible(cur);
        return TRUE;
    }

    case WM_MOUSEMOVE: {
        if (self->dragging_) {
            POINT pt;
            GetCursorPos(&pt);
            int nx = self->dragStartWinX_ + (pt.x - self->dragStartScreen_.x);
            int ny = self->dragStartWinY_ + (pt.y - self->dragStartScreen_.y);
            self->ClampToVirtualScreen(nx, ny);
            SetWindowPos(hwnd, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        self->HandleMouseMove(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)));
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->hoverBtnIdx_ = -1;
        self->hoverGiftBtnIdx_ = -1;
        self->hoverTabIdx_ = -1;
        self->hoverHeaderBtn_ = 0;
        self->hoverPullBtn_ = false;
        self->hoverCheckinBtn_ = false;
        self->hoverRewardIdx_ = -1;
        self->hoverCraftSub_ = -1;
        self->hoverVipIdx_ = -1;
        self->hoverMissionIdx_ = -1;
        self->hoverOfficeSub_ = -1;
        self->hoverTopupCtrl_ = 0;
        InvalidateRect(hwnd, nullptr, FALSE);
        self->SyncCursorVisibility();
        return 0;

    case WM_MOUSEWHEEL:
        self->HandleWheel(GET_WHEEL_DELTA_WPARAM(wp));
        return 0;

    case WM_LBUTTONDOWN: {
        int x = static_cast<short>(LOWORD(lp));
        int y = static_cast<short>(HIWORD(lp));
        RECT closeRc = GetCloseBtnRect();
        POINT pt = { x, y };
        if (y <= 32 && !PtInRect(&closeRc, pt)) {
            self->dragging_ = true;
            SetCapture(hwnd);
            GetCursorPos(&self->dragStartScreen_);
            RECT wr = {};
            GetWindowRect(hwnd, &wr);
            self->dragStartWinX_ = wr.left;
            self->dragStartWinY_ = wr.top;
            self->EnsureCursorVisible(LoadCursorW(nullptr, IDC_SIZEALL));
            return 0;
        }
        self->HandleClick(x, y);
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (self->dragging_) {
            self->dragging_ = false;
            if (msg == WM_LBUTTONUP && GetCapture() == hwnd) ReleaseCapture();
            if (self->gameHwnd_ && IsWindow(self->gameHwnd_)) {
                RECT wr = {}, gr = {};
                GetWindowRect(hwnd, &wr);
                GetWindowRect(self->gameHwnd_, &gr);
                auto& cfg = GetBotEngine().config;
                cfg.shopPosSaved = true;
                cfg.shopOffsetX = wr.left - gr.left;
                cfg.shopOffsetY = wr.top - gr.top;
                cfg.Save(ReadPlayerState().name);
            }
            self->SyncCursorVisibility();
        }
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == ID_SHOP_CMB_CHAR && code == CBN_SELCHANGE) {
            int cid = self->GetSelectedCharPropId();
            if (cid > 0) {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                for (const auto& ce : g_shop.characters) {
                    if (ce.charPropId == cid) {
                        if (ce.hero < 2 && !ce.pendingSHero && !ce.sheroNote.empty()) {
                            g_shop.statusText = ce.sheroNote;
                            g_shop.statusIsError = true;
                        }
                        break;
                    }
                }
            }
            InvalidateRect(self->shopHwnd_, nullptr, FALSE);
            if (self->activeCat_ == TAB_OFFICE && cid > 0 && cid != self->lastOfficeCharId_) {
                if (self->officeSubTab_ == 0) self->StartFetchOffice(cid);
                else self->StartFetchRecover(cid);
            }
            return 0;
        }
        if (id == ID_SHOP_BTN_LOGIN) {
            wchar_t u[64] = {}, p[64] = {};
            GetWindowTextW(self->edtLogin_, u, 64);
            GetWindowTextW(self->edtPass_, p, 64);
            if (u[0] && p[0]) {
                self->StartLogin(u, p);
            }
            SecureZeroMemory(p, sizeof(p));
            SecureZeroMemory(u, sizeof(u));
            return 0;
        }
        if (id == ID_SHOP_BTN_CANCEL) {
            self->ShowLoginOverlay(false);
            return 0;
        }
        if (id == ID_SHOP_BTN_REDEEM) {
            wchar_t codeBuf[48] = {};
            GetWindowTextW(self->edtRedeem_, codeBuf, 48);
            if (codeBuf[0]) {
                self->StartRedeemCode(codeBuf);
                self->ShowRedeemOverlay(false);
            }
            return 0;
        }
        if (id == ID_SHOP_BTN_RCANCEL) {
            self->ShowRedeemOverlay(false);
            return 0;
        }
        if (id == ID_SHOP_BTN_GIFT) {
            wchar_t friendName[48] = {};
            GetWindowTextW(self->edtGiftChar_, friendName, 48);
            if (friendName[0] && self->giftMallId_ > 0) {
                self->StartBuy(self->giftMallId_, 1, friendName);
                self->ShowGiftOverlay(false);
            }
            return 0;
        }
        if (id == ID_SHOP_BTN_GCANCEL) {
            self->ShowGiftOverlay(false);
            return 0;
        }
        if (id == ID_SHOP_BTN_RECOVER) {
            if (self->breakConfirmOpen_) {
                if (self->breakConfirmId_ > 0) {
                    self->StartRecoverUpgradeBreak(self->breakConfirmId_, self->breakConfirmCharId_);
                }
                self->ShowBreakConfirmOverlay(false);
                return 0;
            }
            wchar_t reasonBuf[200] = {};
            GetWindowTextW(self->edtRecoverReason_, reasonBuf, 200);
            if (self->recCharPropId_ > 0 && self->recItemId_ > 0) {
                self->StartSubmitRecover(self->recCharPropId_, self->recBackupId_, self->recItemId_, self->recItemCount_,
                    reasonBuf[0] ? reasonBuf : nage::Tr(L"ไอเทมสูญหาย", L"Item lost", L"物品丢失"));
                self->ShowRecoverOverlay(false);
            }
            return 0;
        }
        if (id == ID_SHOP_BTN_RECCANC) {
            if (self->breakConfirmOpen_) self->ShowBreakConfirmOverlay(false);
            else self->ShowRecoverOverlay(false);
            return 0;
        }
        break;
    }

    case WM_SHOP_DATA_READY: {
        if (wp == 1) {
            self->ShowLoginOverlay(false);
        }
        if (self->cmbChar_) {
            int prevSel = static_cast<int>(SendMessageW(self->cmbChar_, CB_GETCURSEL, 0, 0));
            std::wstring onlineName = IsInWorld() ? AnsiToWideCP874(ReadPlayerState().name) : L"";
            std::vector<ShopCharEntry> charsCopy;
            {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                charsCopy = g_shop.characters;
            }
            int matchedOnlineIdx = -1;
            SendMessageW(self->cmbChar_, CB_RESETCONTENT, 0, 0);
            for (size_t i = 0; i < charsCopy.size(); ++i) {
                const auto& c = charsCopy[i];
                std::wstring badge = (c.hero >= 2) ? L" [S-HERO]" : (c.pendingSHero ? nage::Tr(L" [รอออกเกม]", L" [Relog Req]", L" [待重登]") : ((c.hero == 1) ? L" [HERO]" : L""));
                std::wstring lbl = c.charName + L" (Lv." + std::to_wstring(c.lv) + L")" + badge;
                int idx = static_cast<int>(SendMessageW(self->cmbChar_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lbl.c_str())));
                if (idx >= 0) SendMessageW(self->cmbChar_, CB_SETITEMDATA, idx, c.charPropId);
                if (!onlineName.empty() && _wcsicmp(c.charName.c_str(), onlineName.c_str()) == 0) {
                    matchedOnlineIdx = static_cast<int>(i);
                }
            }
            if (!charsCopy.empty()) {
                int sel = (matchedOnlineIdx >= 0)
                    ? matchedOnlineIdx
                    : ((prevSel >= 0 && prevSel < static_cast<int>(charsCopy.size())) ? prevSel : 0);
                SendMessageW(self->cmbChar_, CB_SETCURSEL, sel, 0);
            }
        }
        self->LayoutControls();
        if (self->activeCat_ == TAB_OFFICE && self->lastOfficeCharId_ == 0) {
            int cid = self->GetSelectedCharPropId();
            if (cid > 0) {
                if (self->officeSubTab_ == 0) self->StartFetchOffice(cid);
                else {
                    self->StartFetchUpgradeBreaks();
                    self->StartFetchRecover(cid);
                }
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace nage
