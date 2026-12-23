#include "shop_ui.h"
#include "bot_engine.h"
#include "bot_ui.h"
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

constexpr int SHOP_W = 584;
constexpr int SHOP_H = 548;
constexpr int SIDEBAR_W = 60;
constexpr int SIDEBAR_H_OPEN = 266;
constexpr int SIDEBAR_H_CLOSED = 26;
constexpr int INV_TAB_W  = 24;
constexpr int TAB_COUNT = 10;
constexpr int TAB_ONLINE_SHOP = 6;
constexpr int TAB_REWARDS = 7;
constexpr int TAB_BOSS = 8;
constexpr int TAB_INBOX = 9;
constexpr int TAB_TOPUP_QR = 10;

// Authentic 2004 N-Age metallic khaki-olive palette (matching bot_ui.cpp)
constexpr COLORREF COL_FRAME_OUTER  = RGB(26, 22, 14);
constexpr COLORREF COL_FRAME_HI     = RGB(212, 191, 127);
constexpr COLORREF COL_FRAME_TOP    = RGB(136, 120, 76);
constexpr COLORREF COL_FRAME_BOT    = RGB(104, 91, 56);
constexpr COLORREF COL_FRAME_SHAD   = RGB(64, 54, 32);
constexpr COLORREF COL_BG_DEEP      = RGB(36, 28, 18);
constexpr COLORREF COL_BG_CARD      = RGB(46, 45, 34);
constexpr COLORREF COL_BG_CARD_HI   = RGB(58, 56, 42);
constexpr COLORREF COL_BG_EDIT      = RGB(24, 23, 18);
constexpr COLORREF COL_HDR_TOP      = RGB(52, 60, 46);
constexpr COLORREF COL_HDR_BOT      = RGB(34, 40, 30);
constexpr COLORREF COL_BORDER_GOLD  = RGB(196, 178, 114);
constexpr COLORREF COL_BORDER_DIM   = RGB(114, 102, 66);
constexpr COLORREF COL_BORDER_DARK  = RGB(16, 14, 10);
constexpr COLORREF COL_TEXT_MAIN    = RGB(246, 240, 220);
constexpr COLORREF COL_TEXT_GOLD    = RGB(246, 214, 112);
constexpr COLORREF COL_TEXT_MUTED   = RGB(198, 188, 152);
constexpr COLORREF COL_TEXT_OK      = RGB(112, 232, 138);
constexpr COLORREF COL_TEXT_ERR     = RGB(246, 104, 92);
constexpr COLORREF COL_BTN_GOLD_T   = RGB(212, 152, 46);
constexpr COLORREF COL_BTN_GOLD_B   = RGB(144, 90, 18);
constexpr COLORREF COL_BTN_OLIVE_T  = RGB(126, 118, 78);
constexpr COLORREF COL_BTN_OLIVE_B  = RGB(82, 76, 48);
constexpr COLORREF COL_BTN_GREEN_T  = RGB(86, 132, 74);
constexpr COLORREF COL_BTN_GREEN_B  = RGB(52, 84, 44);
constexpr COLORREF COL_BTN_RED_T    = RGB(182, 58, 50);
constexpr COLORREF COL_BTN_RED_B    = RGB(114, 28, 24);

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
};

struct ShopBundleEntry {
    int itemId = 0;
    int count = 1;
    std::wstring label;
};

struct ShopMallItem {
    int mallId = 0;
    std::string category;
    std::string currencyType = "points"; // "points" or "online"
    std::wstring title;
    std::wstring description;
    std::wstring badge;
    int pricePoints = 0;
    int stockLimit = -1; // -1 = unlimited
    int soldCount = 0;
    int remaining = -1;  // -1 = unlimited
    int primaryItemId = 0;
    std::vector<ShopBundleEntry> items;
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
    std::string expectedCertSha256 = kEmbeddedCertSha256; // lowercase 64-hex SHA-256 of pinned server DER cert
    bool configRejected = false;
    std::wstring configError;

    bool loading = false;
    std::wstring statusText = L"กำลังโหลดรายการสินค้า...";
    bool statusIsError = false;

    std::string sessionToken;
    std::wstring loginId;
    int pointsBalance = 0;
    int onlinePoints = 0;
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
    if (cleaned.empty()) {
        return true; // Unconfigured (strict OS CA trust only)
    }
    if (cleaned.size() != 64) {
        return false;
    }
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
    // IPv4 literal: a.b.c.d (4 decimal octets 0..255)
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

    // IPv6 literal: contains ':' and only hex digits / ':' / '.' / '[' / ']'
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

// --- UTF-8 <-> UTF-16 helpers ---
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
    std::string getStr(const std::string& k, const std::string& def = "") const {
        const JVal* v = get(k);
        return (v && v->type == String) ? v->str : def;
    }
    std::string getStrCI(const char* k, const std::string& def = "") const {
        if (type != Object || !k) return def;
        const JVal* exact = get(k);
        if (exact && exact->type == String) return exact->str;
        for (const auto& kv : obj) {
            if (_stricmp(kv.first.c_str(), k) == 0 && kv.second.type == String) {
                return kv.second.str;
            }
        }
        return def;
    }
    int getInt(const std::string& k, int def = 0) const {
        const JVal* v = get(k);
        return (v && v->type == Number) ? static_cast<int>(v->i64) : def;
    }
    long long getI64(const std::string& k, long long def = 0) const {
        const JVal* v = get(k);
        return (v && v->type == Number) ? v->i64 : def;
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
        if (!ParseVal(out, 0)) return false;
        return true;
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
    std::string expectedSha256; // empty = OS CA only; 64-hex = strict pinned leaf cert SHA-256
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
        // Fires AFTER TLS handshake completes and BEFORE HTTP headers (X-Shop-Token) or body (password) are sent!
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
            // Abort request immediately before any credentials or session tokens leave the client!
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
        res.err = cfgErr.empty() ? L"การตั้งค่าเซิร์ฟเวอร์ร้านค้าไม่ปลอดภัย" : cfgErr;
        return res;
    }
    if (_wcsicmp(scheme.c_str(), L"https") != 0 || host.empty()) {
        res.err = L"ระบบรองรับเฉพาะการเชื่อมต่อแบบ HTTPS ที่ปลอดภัยเท่านั้น";
        return res;
    }

    HINTERNET hSess = WinHttpOpen(L"Nage9-InGameShop/2.6", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) { res.err = L"เปิด WinHTTP ไม่สำเร็จ"; return res; }
    WinHttpSetTimeouts(hSess, 5000, connectTimeoutMs, 8000, recvTimeoutMs);

    // Enforce TLS 1.2+ (enable TLS 1.3 where supported by OS)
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
        res.err = L"เชื่อมต่อเซิร์ฟเวอร์ร้านค้าไม่ได้";
        return res;
    }

    // Strict HTTPS only (always WINHTTP_FLAG_SECURE)
    HINTERNET hReq = WinHttpOpenRequest(hConn, method, path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hReq) {
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        res.err = L"สร้างคำขอร้านค้าไม่ได้";
        return res;
    }

    // Never follow redirects automatically (prevents HTTPS->HTTP downgrade or X-Shop-Token leakage)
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
        res.err = L"ตั้งค่าการตรวจสอบใบรับรอง TLS ไม่สำเร็จ";
        return res;
    }

    if (!expectedPin.empty()) {
        // Pinned self-signed cert: allow UNKNOWN_CA (and CN mismatch ONLY for IP-literal hosts),
        // NEVER ignore expired date or wrong usage, and enforce exact SHA-256 pin before sending headers/body.
        DWORD secFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA;
        if (IsIpLiteralHost(host)) {
            secFlags |= SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
        }
        WinHttpSetOption(hReq, WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));
    }
    // When expectedPin is empty: do NOT set any SECURITY_FLAG_IGNORE_* flags (strict OS CA trust only).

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

    // Fail closed if pin was configured but callback never verified it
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
            res.err = L"ใบรับรองความปลอดภัยของเซิร์ฟเวอร์หมดอายุ ปฏิเสธการเชื่อมต่อ";
        } else {
            BotLog("SECURITY: TLS certificate SHA-256 pin mismatch! expected=%.12s... actual=%.12s...",
                pinCtx.expectedSha256.c_str(),
                pinCtx.actualSha256.empty() ? "(none)" : pinCtx.actualSha256.c_str());
            res.err = L"ใบรับรองความปลอดภัย (TLS Pin) ของเซิร์ฟเวอร์ไม่ตรงกับที่กำหนด ปฏิเสธการเชื่อมต่อ";
        }
    } else if (expectedPin.empty() && (sendErr == ERROR_WINHTTP_SECURE_FAILURE || pinCtx.secureFailureFlags != 0)) {
        BotLog("TLS ERROR: Untrusted/self-signed cert rejected (flags=0x%08lX); embedded CertificateSha256 missing",
            static_cast<unsigned long>(pinCtx.secureFailureFlags));
        res.err = L"ไม่พบ CertificateSha256 ที่ฝังในระบบสำหรับใบรับรองเซิร์ฟเวอร์แบบ Self-Signed";
    } else if (sendErr == ERROR_WINHTTP_SECURE_FAILURE || pinCtx.secureFailureFlags != 0) {
        BotLog("TLS ERROR: WinHTTP secure handshake failed (flags=0x%08lX err=%lu)",
            static_cast<unsigned long>(pinCtx.secureFailureFlags), static_cast<unsigned long>(sendErr));
        res.err = L"การตรวจสอบใบรับรองความปลอดภัย HTTPS/TLS ไม่ผ่าน";
    } else {
        res.err = L"ไม่สามารถติดต่อเซิร์ฟเวอร์ร้านค้า (ตรวจสอบว่าเปิดเว็บเซิร์ฟเวอร์แล้ว)";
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

void DrawRivet(HDC hdc, int cx, int cy) {
    HBRUSH body = CreateSolidBrush(RGB(178, 152, 86));
    HPEN rim = CreatePen(PS_SOLID, 1, RGB(44, 36, 18));
    HBRUSH oldB = static_cast<HBRUSH>(SelectObject(hdc, body));
    HPEN oldP = static_cast<HPEN>(SelectObject(hdc, rim));
    Ellipse(hdc, cx - 3, cy - 3, cx + 4, cy + 4);
    SelectObject(hdc, oldB);
    SelectObject(hdc, oldP);
    DeleteObject(body);
    DeleteObject(rim);
    SetPixel(hdc, cx - 1, cy - 1, RGB(248, 236, 188));
}

void DrawButton(HDC hdc, const RECT& rc, const wchar_t* txt, HFONT font, COLORREF t, COLORREF b, COLORREF rim, COLORREF fg, bool pressed = false) {
    FillVertGrad(hdc, rc, pressed ? b : t, pressed ? t : b);
    RECT in = { rc.left + 1, rc.top + 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevel(hdc, in, pressed ? COL_BORDER_DARK : COL_FRAME_HI, pressed ? COL_FRAME_HI : COL_BORDER_DARK);
    DrawBorderRect(hdc, rc, rim);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, font));
    RECT tr = rc;
    if (pressed) OffsetRect(&tr, 1, 1);
    DrawTextW(hdc, txt, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldF);
}

const wchar_t* kCatLabels[TAB_COUNT] = {
    L"ทั้งหมด", L"แฟชั่นเซ็ต", L"ประดับ/หมวก", L"พาหนะ", L"ช่วยเล่น",
    L"ของแรร์", L"แต้มออนไลน์", L"รางวัล", L"ตารางบอส", L"กล่องรับของ"
};
const char* kCatKeys[TAB_COUNT] = {
    "all", "fashion_set", "fashion_head", "vehicle", "utility",
    "rare", "online_shop", "rewards", "boss", "inbox"
};
const int kTopupPresets[9] = { 50, 100, 150, 300, 500, 1000, 3000, 4000, 6000 };

RECT GetTabRect(int idx) {
    int row = (idx < 5) ? 0 : 1;
    int col = (idx < 5) ? idx : (idx - 5);
    int x0 = 14;
    int totalW = SHOP_W - 28;
    int w = totalW / 5;
    int x = x0 + col * w;
    int r = (col == 4) ? (SHOP_W - 14) : (x + w - 2);
    int y = (row == 0) ? 70 : 94;
    return { x, y, r, y + 22 };
}

RECT GetContentArea() {
    return { 14, 120, SHOP_W - 14, SHOP_H - 34 };
}

RECT GetSidebarItemRect(int idx) {
    // idx 0 = collapse toggle, 1..7 = AUTO..DISCORD
    if (idx == 0) return { 4, 4, SIDEBAR_W - 4, 22 };
    int y = 26 + (idx - 1) * 34;
    return { 4, y, SIDEBAR_W - 4, y + 31 };
}

RECT GetHeaderTopupRect()   { return { SHOP_W - 270, 37, SHOP_W - 194, 62 }; }
RECT GetHeaderRefreshRect() { return { SHOP_W - 188, 37, SHOP_W - 122, 62 }; }
RECT GetHeaderAuthRect()    { return { SHOP_W - 116, 37, SHOP_W - 18, 62 }; }
RECT GetCloseBtnRect()      { return { SHOP_W - 36, 9, SHOP_W - 14, 27 }; }
RECT GetInboxPullBtnRect()  { return { SHOP_W - 188, 126, SHOP_W - 22, 154 }; }
RECT GetRewardsCheckinBtnRect() { return { SHOP_W - 184, 134, SHOP_W - 26, 166 }; }

std::wstring FormatCountdownHMS(int sec) {
    if (sec < 0) return L"--:--:--";
    int h = sec / 3600;
    int m = (sec % 3600) / 60;
    int s = sec % 60;
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%02d:%02d:%02d", h, m, s);
    return buf;
}

RECT GetTopupPresetRect(int idx) {
    int col = idx % 3;
    int row = idx / 3;
    int x = 30 + col * 88;
    int y = 200 + row * 42;
    return { x, y, x + 80, y + 34 };
}
RECT GetTopupCreateBtnRect()  { return { 30, 386, 286, 420 }; }
RECT GetTopupRefreshBtnRect() { return { 30, 428, 286, 454 }; }
RECT GetTopupConfirmBtnRect() { return { 314, 424, 550, 458 }; }
RECT GetTopupCancelBtnRect()  { return { 314, 464, 550, 490 }; }
RECT GetTopupLoginBtnRect()   { return { 202, 314, 382, 350 }; }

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

std::wstring FormatCountdownMMSS(int sec) {
    if (sec <= 0) return L"00:00";
    int m = sec / 60;
    int s = sec % 60;
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%02d:%02d", m, s);
    return buf;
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
        if (be.bossId > 0) g_shop.bosses.push_back(std::move(be));
    }
}

void ParsePlayerStateInto(const JVal& st) {
    g_shop.loginId = Utf8ToWide(st.getStr("loginId"));
    g_shop.pointsBalance = st.getInt("pointsBalance", 0);
    g_shop.onlinePoints = st.getInt("onlinePoints", g_shop.onlinePoints);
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
            if (ce.charPropId > 0) g_shop.characters.push_back(std::move(ce));
        }
    }

    g_shop.inbox.clear();
    if (const JVal* inb = st.get("inbox"); inb && inb->type == JVal::Array) {
        for (const auto& it : inb->arr) {
            ShopInboxEntry ie;
            ie.inboxId = it.getI64("inboxId", 0);
            ie.title = Utf8ToWide(it.getStr("title"));
            ie.status = it.getStr("status", "pending");
            ie.targetCharName = Utf8ToWide(it.getStr("targetCharName"));
            ie.primaryItemId = it.getInt("primaryItemId", 0);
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
            e.thresholdBaht = it.getInt("thresholdBaht", 0);
            e.bonusPoints = it.getInt("bonusPoints", 0);
            e.claimed = it.getBool("claimed", false);
            e.eligible = it.getBool("eligible", false);
            e.primaryItemId = it.getInt("primaryItemId", 0);
            if (e.tierId > 0) g_shop.tiers.push_back(std::move(e));
        }
    }

    ParseBossesInto(st.get("bosses"));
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

    fontMain_  = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, THAI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    fontBold_  = CreateFontW(-13, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, THAI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    fontSmall_ = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, THAI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    fontTitle_ = CreateFontW(-14, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, THAI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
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

    initialized_ = true;
    return true;
}

void ShopUI::Shutdown() {
    if (!initialized_) return;
    g_shop.shuttingDown.store(true);

    // Stop and join single bounded icon worker BEFORE destroying GDI+ bitmaps or calling GdiplusShutdown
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
            g_shop.configError = L"ค่า CertificateSha256 ที่ฝังในระบบไม่ถูกต้อง";
            BotLog("SECURITY: Invalid embedded CertificateSha256");
        } else {
            g_shop.expectedCertSha256 = normPin;
        }
    }

    std::string hostUtf8;
    INTERNET_PORT loggedPort = 0;
    std::string loggedPin;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        hostUtf8 = WideToUtf8(g_shop.host);
        loggedPort = g_shop.port;
        loggedPin = g_shop.expectedCertSha256;
    }
    BotLog("Shop embedded config loaded: https://%s:%u (tlsPin=%s)",
        hostUtf8.c_str(), static_cast<unsigned int>(loggedPort),
        loggedPin.empty() ? "OS-CA-only" : loggedPin.substr(0, 12).c_str());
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
        L"N-Age Point Shop",
        WS_POPUP | WS_CLIPCHILDREN,
        px, py, SHOP_W, SHOP_H,
        gameHwnd_, nullptr, GetModuleHandleW(nullptr), this);
}

void ShopUI::CreateShopBtnWindow() {
    static bool regBtn = false;
    if (!regBtn) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ShopBtnWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
        wc.lpszClassName = L"Nage9ShopHudBtnWnd";
        RegisterClassExW(&wc);
        regBtn = true;
    }
    shopBtnHwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"Nage9ShopHudBtnWnd",
        L"N-Age Quick Sidebar",
        WS_POPUP,
        0, 0, SIDEBAR_W, SIDEBAR_H_OPEN,
        gameHwnd_, nullptr, GetModuleHandleW(nullptr), this);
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
    int oy = btnHasCustomOffset_ ? btnOffsetY_ : std::max(56, (cliH - sbH) / 2 - 40);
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
    // Hide the docked inventory tab while the full Shop window is open so it never overlaps Shop UI
    bool invOpen = !visible_ && IsWindowVisible(gameHwnd_) && !IsIconic(gameHwnd_) && ReadInventoryBoxAnchor(bx, by, bh);
    if (!invOpen) {
        if (IsWindowVisible(invTabHwnd_)) ShowWindow(invTabHwnd_, SW_HIDE);
        return;
    }

    POINT tl = { 0, 0 };
    ClientToScreen(gameHwnd_, &tl);
    int tabH = std::max(84, std::min(112, bh * 2 + 6));
    invTabHeight_ = tabH;
    // Dock flush onto the left spine of Inventory ('I') right under the pink "กระเป๋า" tab
    int sx = tl.x + bx - 36;
    int sy = tl.y + by - 4;
    SetWindowPos(invTabHwnd_, HWND_TOP, sx, sy, INV_TAB_W, tabH, SWP_NOACTIVATE);
    if (!IsWindowVisible(invTabHwnd_)) {
        ShowWindow(invTabHwnd_, SW_SHOWNOACTIVATE);
    }
    InvalidateRect(invTabHwnd_, nullptr, FALSE);
}

void ShopUI::PaintShopBtn(HDC hdc, const RECT& rc) {
    // Unified Right-Edge Vertical Quick-Button Sidebar (v2.7.0)
    FillVertGrad(hdc, rc, COL_FRAME_TOP, COL_FRAME_BOT);
    RECT bevel = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevel(hdc, bevel, COL_FRAME_HI, COL_FRAME_SHAD);
    DrawBorderRect(hdc, rc, COL_FRAME_OUTER);

    RECT togRc = GetSidebarItemRect(0);
    DrawButton(hdc, togRc, sidebarCollapsed_ ? L"« เปิด" : L"» ย่อ", fontSmall_,
        sidebarHoverIdx_ == 0 ? RGB(154, 142, 92) : COL_HDR_TOP,
        sidebarHoverIdx_ == 0 ? RGB(104, 96, 60) : COL_HDR_BOT,
        COL_BORDER_DIM, COL_TEXT_GOLD);

    if (sidebarCollapsed_) return;

    bool botOn = GetBotEngine().IsRunning();
    int pendingCnt = 0;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        for (const auto& ie : g_shop.inbox) {
            if (ie.status == "pending") ++pendingCnt;
        }
    }

    const wchar_t* labels[7] = { L"AUTO", L"MAIL", L"SHOP", L"REWARD", L"REDEEM", L"BOSS", L"WIKI" };
    for (int i = 0; i < 7; ++i) {
        RECT r = GetSidebarItemRect(i + 1);
        bool hov = (sidebarHoverIdx_ == i + 1);
        bool active = false;
        COLORREF ct = COL_BTN_OLIVE_T, cb = COL_BTN_OLIVE_B, rim = COL_BORDER_DIM, fg = COL_TEXT_MAIN;
        if (i == 0) { // AUTO
            active = botOn;
            ct = botOn ? COL_BTN_GREEN_T : (hov ? RGB(150, 74, 66) : RGB(104, 54, 48));
            cb = botOn ? COL_BTN_GREEN_B : (hov ? RGB(104, 44, 38) : RGB(68, 32, 28));
            rim = botOn ? RGB(106, 238, 134) : COL_BORDER_DIM;
            fg = RGB(255, 250, 232);
        } else if (i == 1) { // MAIL
            active = (visible_ && activeCat_ == TAB_INBOX);
            ct = (hov || active) ? RGB(222, 160, 56) : COL_BTN_OLIVE_T;
            cb = (hov || active) ? RGB(154, 100, 24) : COL_BTN_OLIVE_B;
            rim = active ? COL_FRAME_HI : COL_BORDER_DIM;
        } else if (i == 2) { // SHOP
            active = (visible_ && activeCat_ <= TAB_ONLINE_SHOP);
            ct = (hov || active) ? RGB(236, 174, 62) : COL_BTN_GOLD_T;
            cb = (hov || active) ? RGB(166, 108, 24) : COL_BTN_GOLD_B;
            rim = COL_BORDER_GOLD;
            fg = RGB(255, 252, 234);
        } else if (i == 3) { // REWARDS
            active = (visible_ && activeCat_ == TAB_REWARDS);
            ct = (hov || active) ? RGB(118, 168, 98) : COL_BTN_GREEN_T;
            cb = (hov || active) ? RGB(72, 112, 58) : COL_BTN_GREEN_B;
            rim = active ? COL_FRAME_HI : COL_BORDER_DIM;
        } else if (i == 4) { // REDEEM
            active = (visible_ && redeemOverlayOpen_);
            ct = (hov || active) ? RGB(166, 128, 72) : RGB(116, 88, 48);
            cb = (hov || active) ? RGB(112, 82, 40) : RGB(76, 56, 28);
            rim = active ? COL_FRAME_HI : COL_BORDER_GOLD;
        } else if (i == 5) { // BOSS
            active = (visible_ && activeCat_ == TAB_BOSS);
            ct = (hov || active) ? RGB(178, 72, 62) : RGB(126, 48, 42);
            cb = (hov || active) ? RGB(118, 38, 32) : RGB(84, 28, 24);
            rim = active ? COL_FRAME_HI : COL_BORDER_DIM;
        } else { // DISCORD / WIKI
            ct = hov ? RGB(104, 118, 236) : RGB(72, 84, 182);
            cb = hov ? RGB(68, 78, 172) : RGB(46, 54, 122);
            rim = RGB(144, 156, 248);
        }
        DrawButton(hdc, r, labels[i], fontSmall_, ct, cb, rim, fg, active);

        // Live LED dot on AUTO
        if (i == 0) {
            HBRUSH led = CreateSolidBrush(botOn ? RGB(74, 238, 120) : RGB(236, 78, 72));
            RECT lr = { r.left + 4, r.top + 4, r.left + 10, r.top + 10 };
            FillRect(hdc, &lr, led);
            DeleteObject(led);
        }
        // Unread badge on MAIL
        if (i == 1 && pendingCnt > 0) {
            RECT bRc = { r.right - 16, r.top + 1, r.right - 1, r.top + 14 };
            HBRUSH redBr = CreateSolidBrush(RGB(204, 42, 36));
            FillRect(hdc, &bRc, redBr);
            DeleteObject(redBr);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(255, 255, 255));
            HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontSmall_));
            wchar_t btxt[8];
            std::swprintf(btxt, 8, L"%d", pendingCnt > 99 ? 99 : pendingCnt);
            DrawTextW(hdc, btxt, -1, &bRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, oldF);
        }
    }
}

void ShopUI::PaintInvTab(HDC hdc, const RECT& rc) {
    // Vertical N-Age tab matching the left spine of the Inventory ('I') window
    bool active = (visible_ && activeCat_ == TAB_INBOX);
    COLORREF tCol = (invTabHover_ || active) ? RGB(228, 166, 62) : RGB(194, 136, 44);
    COLORREF bCol = (invTabHover_ || active) ? RGB(160, 102, 22) : RGB(128, 78, 18);
    FillVertGrad(hdc, rc, tCol, bCol);

    RECT inner = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevel(hdc, inner, COL_FRAME_HI, COL_FRAME_SHAD);
    DrawBorderRect(hdc, rc, COL_FRAME_OUTER);

    int pendingCnt = 0;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        for (const auto& ie : g_shop.inbox) {
            if (ie.status == "pending") ++pendingCnt;
        }
    }

    // Small star / badge at top
    SetBkMode(hdc, TRANSPARENT);
    HFONT oldF = static_cast<HFONT>(SelectObject(hdc, fontSmall_));
    if (pendingCnt > 0) {
        RECT bRc = { 3, 4, rc.right - 3, 20 };
        HBRUSH redBr = CreateSolidBrush(RGB(196, 44, 38));
        FillRect(hdc, &bRc, redBr);
        DeleteObject(redBr);
        DrawBorderRect(hdc, bRc, COL_FRAME_HI);
        SetTextColor(hdc, RGB(255, 252, 240));
        wchar_t buf[16];
        std::swprintf(buf, 16, L"%d", pendingCnt > 99 ? 99 : pendingCnt);
        DrawTextW(hdc, buf, -1, &bRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        RECT sRc = { 2, 4, rc.right - 2, 18 };
        SetTextColor(hdc, RGB(255, 246, 200));
        DrawTextW(hdc, L"★", -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(hdc, oldF);

    // Vertical upward text "คลัง Shop" matching native "กระเป๋า" spine orientation
    HFONT vFont = CreateFontW(-12, 0, 900, 900, FW_BOLD, FALSE, FALSE, FALSE,
        THAI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    oldF = static_cast<HFONT>(SelectObject(hdc, vFont));
    const wchar_t* label = L"คลัง Shop";
    SIZE sz = {};
    GetTextExtentPoint32W(hdc, label, static_cast<int>(wcslen(label)), &sz);
    int tx = (rc.right - sz.cy) / 2;
    int ty = 22 + ((rc.bottom - 26) + sz.cx) / 2;
    if (ty > rc.bottom - 6) ty = rc.bottom - 6;
    SetTextColor(hdc, RGB(34, 22, 8));
    TextOutW(hdc, tx + 1, ty + 1, label, static_cast<int>(wcslen(label)));
    SetTextColor(hdc, RGB(255, 250, 232));
    TextOutW(hdc, tx, ty, label, static_cast<int>(wcslen(label)));
    SelectObject(hdc, oldF);
    DeleteObject(vFont);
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
    case WM_SETCURSOR:
        self->EnsureCursorVisible(LoadCursorW(nullptr, self->btnDragging_ ? IDC_SIZEALL : IDC_HAND));
        return TRUE;
    case WM_MOUSEMOVE: {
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
        int maxIdx = self->sidebarCollapsed_ ? 0 : 7;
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
        int maxIdx = self->sidebarCollapsed_ ? 0 : 7;
        for (int i = 0; i <= maxIdx; ++i) {
            RECT ir = GetSidebarItemRect(i);
            if (PtInRect(&ir, mp)) { hit = i; break; }
        }
        if (hit == 0) {
            self->sidebarCollapsed_ = !self->sidebarCollapsed_;
            auto& cfg = GetBotEngine().config;
            cfg.sidebarCollapsed = self->sidebarCollapsed_;
            cfg.Save(ReadPlayerState().name);
            self->UpdateShopBtnPosition();
        } else if (hit == 1) { // AUTO
            if (GetKeyState(VK_SHIFT) & 0x8000) GetBotEngine().Toggle();
            else GetBotUI().TogglePanel();
        } else if (hit == 2) { // MAIL
            self->OpenInboxTab();
        } else if (hit == 3) { // SHOP
            self->OpenTab(0);
        } else if (hit == 4) { // REWARDS
            self->OpenTab(TAB_REWARDS);
        } else if (hit == 5) { // REDEEM
            self->OpenRedeemOverlay();
        } else if (hit == 6) { // BOSS
            self->OpenTab(TAB_BOSS);
        } else if (hit == 7) { // DISCORD / WIKI
            self->OpenDiscordOrWiki();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_RBUTTONDOWN: {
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

    edtLogin_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
        192, 238, 210, 24, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_LOGIN)), hi, nullptr);
    edtPass_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_PASSWORD | ES_AUTOHSCROLL,
        192, 282, 210, 24, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_PASS)), hi, nullptr);
    btnDoLogin_ = CreateWindowExW(0, L"BUTTON", L"เข้าสู่ระบบร้านค้า", WS_CHILD | BS_PUSHBUTTON,
        192, 320, 126, 28, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_LOGIN)), hi, nullptr);
    btnCancelLogin_ = CreateWindowExW(0, L"BUTTON", L"ยกเลิก", WS_CHILD | BS_PUSHBUTTON,
        326, 320, 76, 28, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_CANCEL)), hi, nullptr);

    edtRedeem_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | ES_UPPERCASE,
        166, 266, 252, 26, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_REDEEM)), hi, nullptr);
    btnDoRedeem_ = CreateWindowExW(0, L"BUTTON", L"รับของรางวัล", WS_CHILD | BS_PUSHBUTTON,
        166, 306, 134, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_REDEEM)), hi, nullptr);
    btnCancelRedeem_ = CreateWindowExW(0, L"BUTTON", L"ปิด", WS_CHILD | BS_PUSHBUTTON,
        312, 306, 106, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_RCANCEL)), hi, nullptr);

    edtGiftChar_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
        166, 272, 252, 26, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_GIFT)), hi, nullptr);
    btnDoGift_ = CreateWindowExW(0, L"BUTTON", L"ยืนยันส่งของขวัญ", WS_CHILD | BS_PUSHBUTTON,
        166, 312, 138, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_GIFT)), hi, nullptr);
    btnCancelGift_ = CreateWindowExW(0, L"BUTTON", L"ยกเลิก", WS_CHILD | BS_PUSHBUTTON,
        314, 312, 104, 30, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_GCANCEL)), hi, nullptr);

    cmbChar_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
        122, 128, 250, 180, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_CMB_CHAR)), hi, nullptr);

    for (HWND h : { edtLogin_, edtPass_, btnDoLogin_, btnCancelLogin_, edtRedeem_, btnDoRedeem_, btnCancelRedeem_, edtGiftChar_, btnDoGift_, btnCancelGift_, cmbChar_ }) {
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(fontMain_), TRUE);
    }
    if (edtRedeem_) SendMessageW(edtRedeem_, EM_LIMITTEXT, 32, 0);
    if (edtGiftChar_) SendMessageW(edtGiftChar_, EM_LIMITTEXT, 24, 0);
}

void ShopUI::ShowLoginOverlay(bool show) {
    if (show) {
        if (redeemOverlayOpen_) ShowRedeemOverlay(false);
        if (giftOverlayOpen_) ShowGiftOverlay(false);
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
    if (show && cmbChar_) ShowWindow(cmbChar_, SW_HIDE);
    else LayoutControls();
    if (show && edtLogin_) SetFocus(edtLogin_);
    InvalidateRect(shopHwnd_, nullptr, FALSE);
}

void ShopUI::ShowRedeemOverlay(bool show) {
    if (show) {
        if (loginOverlayOpen_) ShowLoginOverlay(false);
        if (giftOverlayOpen_) ShowGiftOverlay(false);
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

void ShopUI::ShowGiftOverlay(bool show, int mallId, const std::wstring& title, int price, bool isOnline) {
    if (show) {
        if (loginOverlayOpen_) ShowLoginOverlay(false);
        if (redeemOverlayOpen_) ShowRedeemOverlay(false);
        giftMallId_ = mallId;
        giftItemTitle_ = title;
        giftItemPrice_ = price;
        giftIsOnline_ = isOnline;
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

void ShopUI::LayoutControls() {
    if (!cmbChar_) return;
    bool anyOverlay = loginOverlayOpen_ || redeemOverlayOpen_ || giftOverlayOpen_;
    bool showCharBox = (!anyOverlay && (activeCat_ == TAB_INBOX || activeCat_ == TAB_REWARDS));
    ShowWindow(cmbChar_, showCharBox ? SW_SHOW : SW_HIDE);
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

void ShopUI::OpenTab(int tabIdx) {
    activeCat_ = tabIdx;
    scrollY_ = 0;
    pendingBuyMallId_ = 0;
    if (redeemOverlayOpen_) ShowRedeemOverlay(false);
    if (giftOverlayOpen_) ShowGiftOverlay(false);
    SetVisible(true);
    if (tabIdx == TAB_BOSS) StartFetchBosses();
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

    // Online points heartbeat while logged into Shop & in-world
    bool hasTok = false;
    { std::lock_guard<std::mutex> lk(g_shop.mtx); hasTok = !g_shop.sessionToken.empty(); }
    if (hasTok && IsInWorld() && !onlinePulseInFlight_) {
        if (nextOnlinePulseTickMs_ == 0) {
            nextOnlinePulseTickMs_ = now + 60000ULL; // First check 60s after login
        } else if (now >= nextOnlinePulseTickMs_) {
            StartOnlinePulse();
        }
    }

    // Tick Boss countdowns every 1s
    bool needBossRepaint = false;
    if (now - lastBossTickMs_ >= 1000ULL) {
        lastBossTickMs_ = now;
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        for (auto& b : g_shop.bosses) {
            if (b.secondsUntilNext > 0) --b.secondsUntilNext;
        }
        needBossRepaint = (visible_ && activeCat_ == TAB_BOSS && !g_shop.bosses.empty());
    }

    // Update PromptPay QR countdown once per second while a QR session is active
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
void ShopUI::StartFetchCatalog() {
    HWND target = shopHwnd_;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.loading = true;
        g_shop.statusText = L"กำลังโหลดรายการสินค้า...";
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
                    g_shop.statusText = L"โหลดสินค้าแล้ว " + std::to_wstring(g_shop.catalog.size()) + L" รายการ";
                    g_shop.statusIsError = false;
                } else {
                    g_shop.statusText = L"รูปแบบข้อมูลร้านค้าไม่ถูกต้อง";
                    g_shop.statusIsError = true;
                }
            } else {
                g_shop.statusText = L"โหลดรายการสินค้าไม่สำเร็จ (HTTP " + std::to_wstring(r.status) + L")";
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

        // Validate PNG magic header and bounded size (<= 256 KB) before invoking GDI+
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
                                // Clone to memory-backed bitmap independent of stream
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
        g_shop.loading = true;
        g_shop.statusText = L"กำลังเข้าสู่ระบบร้านค้า...";
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);

    std::thread([body = std::move(body), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/login", body, "");
        SecureWipeString(body);
        std::vector<int> inbIcons;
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
                    ParsePlayerStateInto(*st);
                    for (const auto& ie : g_shop.inbox) {
                        if (ie.primaryItemId > 0) inbIcons.push_back(ie.primaryItemId);
                    }
                }
                g_shop.statusText = L"เข้าสู่ระบบสำเร็จ! ยอดพ้อยต์: " + FormatNumber(g_shop.pointsBalance) + L" Pt";
                g_shop.statusIsError = false;
                loginOk = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : L"เข้าสู่ระบบไม่สำเร็จ";
                if (msg.empty()) msg = L"ชื่อผู้ใช้หรือรหัสผ่านไม่ถูกต้อง";
                g_shop.statusText = msg;
                g_shop.statusIsError = true;
            }
        }
        if (target && IsWindow(target) && !g_shop.shuttingDown.load()) {
            PostMessageW(target, WM_SHOP_DATA_READY, loginOk ? 1 : 0, 0);
        }
        for (int iid : inbIcons) {
            if (g_shop.shuttingDown.load()) break;
            GetShopUI().RequestIconAsync(iid);
        }
    }).detach();
}

void ShopUI::StartFetchMe() {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
    }
    if (tok.empty()) return;

    std::thread([tok = std::move(tok), target]() mutable {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/me", "", tok);
        SecureWipeString(tok);
        std::vector<int> inbIcons;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            if (r.status == 200) {
                std::string s(r.body.begin(), r.body.end());
                JVal root;
                if (JsonParser(s).Parse(root)) {
                    ParsePlayerStateInto(root);
                    for (const auto& ie : g_shop.inbox) {
                        if (ie.primaryItemId > 0) inbIcons.push_back(ie.primaryItemId);
                    }
                }
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่";
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        for (int iid : inbIcons) {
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
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = giftCharName.empty() ? L"กำลังดำเนินการสั่งซื้อ..." : (L"กำลังส่งของขวัญให้ " + giftCharName + L"...");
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
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? L"ซื้อสำเร็จ! เข้ากล่องรับของแล้ว" : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : L"สั่งซื้อไม่สำเร็จ";
                if (msg.empty()) msg = L"สั่งซื้อไม่สำเร็จ (HTTP " + std::to_wstring(r.status) + L")";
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
        g_shop.statusText = L"กำลังตรวจสอบโค้ด...";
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
                std::wstring msg = Utf8ToWide(root.getStr("message"));
                g_shop.statusText = msg.empty() ? L"แลกโค้ดสำเร็จ!" : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : L"แลกโค้ดไม่สำเร็จ";
                g_shop.statusText = msg.empty() ? L"แลกโค้ดไม่สำเร็จ" : msg;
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
        g_shop.statusText = L"กำลังเช็คอินรายวัน...";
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
                g_shop.dailyCheckinStreak = root.getInt("streak", g_shop.dailyCheckinStreak);
                g_shop.checkedInToday = true;
                g_shop.statusText = Utf8ToWide(root.getStr("message", "เช็คอินสำเร็จ!"));
                g_shop.statusIsError = false;
                ok = true;
            } else {
                g_shop.statusText = parsed ? Utf8ToWide(root.getStr("error", "เช็คอินไม่สำเร็จ")) : L"เช็คอินไม่สำเร็จ";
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
        g_shop.statusText = L"กำลังรับรางวัลเลเวล...";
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
                g_shop.statusText = Utf8ToWide(root.getStr("message", "รับรางวัลสำเร็จ!"));
                g_shop.statusIsError = false;
                ok = true;
            } else {
                g_shop.statusText = parsed ? Utf8ToWide(root.getStr("error", "รับรางวัลไม่สำเร็จ")) : L"รับรางวัลไม่สำเร็จ";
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
        g_shop.statusText = L"กำลังรับรางวัลเติมสะสม...";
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
                g_shop.statusText = Utf8ToWide(root.getStr("message", "รับรางวัลสำเร็จ!"));
                g_shop.statusIsError = false;
                ok = true;
            } else {
                g_shop.statusText = parsed ? Utf8ToWide(root.getStr("error", "รับรางวัลไม่สำเร็จ")) : L"รับรางวัลไม่สำเร็จ";
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        if (ok && !g_shop.shuttingDown.load()) GetShopUI().StartFetchMe();
    }).detach();
}

void ShopUI::StartOnlinePulse() {
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
    }
    if (tok.empty()) return;
    onlinePulseInFlight_ = true;
    HWND target = shopHwnd_;
    std::thread([this, tok = std::move(tok), target]() mutable {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/online-pulse", "{}", tok);
        SecureWipeString(tok);
        int nextSec = 900;
        if (r.status == 200) {
            std::string s(r.body.begin(), r.body.end());
            JVal root;
            if (JsonParser(s).Parse(root)) {
                nextSec = std::max(60, root.getInt("nextPulseSec", 900));
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.onlinePoints = root.getInt("onlinePoints", g_shop.onlinePoints);
                if (root.getBool("awarded", false)) {
                    g_shop.statusText = Utf8ToWide(root.getStr("message", "ได้รับแต้มออนไลน์!"));
                    g_shop.statusIsError = false;
                }
            }
        }
        nextOnlinePulseTickMs_ = GetTickCount64() + static_cast<ULONGLONG>(nextSec) * 1000ULL;
        onlinePulseInFlight_ = false;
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
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = L"กำลังส่งไอเท็มเข้าตัวละคร...";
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
                        g_shop.statusText = L"ส่งเข้ากล่องรับของเกมแล้ว (" + std::to_wstring(rows.size()) + L" ชิ้น) กำลังเปิดหน้าต่างรับของ...";
                    } else {
                        g_shop.statusText = L"ส่งเข้ากล่องรับของ " + targetChar + L" แล้ว! สลับตัวนั้นแล้วกด 'เปิดกล่องรับของ'";
                    }
                } else {
                    std::wstring msg = Utf8ToWide(root.getStr("message"));
                    g_shop.statusText = msg.empty() ? L"ส่งไอเท็มสำเร็จ!" : msg;
                }
                g_shop.statusIsError = false;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : L"ส่งไอเท็มไม่สำเร็จ";
                g_shop.statusText = msg.empty() ? L"ส่งไอเท็มไม่สำเร็จ" : msg;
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
        g_shop.statusText = L"กรุณาเข้าตัวละครในเกมก่อนกดเปิดกล่องรับของ";
        g_shop.statusIsError = true;
        InvalidateRect(shopHwnd_, nullptr, FALSE);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.statusText = L"กำลังเปิดหน้าต่างกล่องรับของในเกม...";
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
        g_shop.statusText = L"กำลังสร้าง QR พร้อมเพย์ (" + FormatNumber(amountBaht) + L" บาท)...";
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
                g_shop.statusText = msg.empty() ? L"สร้าง QR สำเร็จ สแกนโอนตามยอดแล้วกด แจ้งการโอนเงิน" : msg;
                g_shop.statusIsError = false;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่";
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : L"สร้าง QR ไม่สำเร็จ";
                if (msg.empty()) msg = L"สร้าง QR ไม่สำเร็จ (HTTP " + std::to_wstring(r.status) + L")";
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
        g_shop.statusText = L"กำลังตรวจสอบยอดโอนจากธนาคาร กรุณารอสักครู่...";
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
                g_shop.statusText = msg.empty() ? L"เติมเงินสำเร็จ! พอยต์และยอดสะสมเข้าบัญชีแล้ว" : msg;
                g_shop.statusIsError = false;
                ok = true;
            } else if (r.status == 401) {
                SecureWipeString(g_shop.sessionToken);
                g_shop.loginId.clear();
                g_shop.statusText = L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่";
                g_shop.statusIsError = true;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : L"ยังไม่พบยอดโอน กรุณารอสักครู่แล้วกดอีกครั้ง";
                if (msg.empty()) msg = L"ตรวจสอบยอดโอนไม่สำเร็จ (HTTP " + std::to_wstring(r.status) + L")";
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
        g_shop.statusText = L"ยกเลิกรายการ QR แล้ว สามารถเลือกยอดใหม่ได้เลย";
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
    int count = 0;
    const char* want = (activeCat_ >= 0 && activeCat_ < TAB_COUNT) ? kCatKeys[activeCat_] : "all";
    for (const auto& m : g_shop.catalog) {
        if (activeCat_ == 0 || m.category == want) ++count;
    }
    int rows = (count + 1) / 2;
    int contentH = rows * 106 + 12;
    return std::max(0, contentH - viewH);
}

void ShopUI::PaintShop(HDC hdc, const RECT& rc) {
    // Double-buffered painting to avoid flicker
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(mem, bmp));

    // 1. Metallic N-Age outer frame + rivets
    FillVertGrad(mem, rc, COL_FRAME_TOP, COL_FRAME_BOT);
    RECT b1 = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevel(mem, b1, COL_FRAME_HI, COL_FRAME_SHAD);
    RECT b2 = { 2, 2, rc.right - 2, rc.bottom - 2 };
    Draw3DBevel(mem, b2, RGB(178, 160, 104), COL_FRAME_SHAD);
    DrawBorderRect(mem, rc, COL_FRAME_OUTER);

    DrawRivet(mem, 5, 5);
    DrawRivet(mem, rc.right - 6, 5);
    DrawRivet(mem, 5, rc.bottom / 2);
    DrawRivet(mem, rc.right - 6, rc.bottom / 2);
    DrawRivet(mem, 5, rc.bottom - 6);
    DrawRivet(mem, rc.right - 6, rc.bottom - 6);

    // 2. Title strip
    RECT hdr = { 12, 6, rc.right - 12, 30 };
    FillVertGrad(mem, hdr, COL_HDR_TOP, COL_HDR_BOT);
    Draw3DBevel(mem, hdr, COL_BORDER_DARK, COL_BORDER_DIM);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, COL_TEXT_GOLD);
    HFONT oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
    RECT titleRc = { 20, 6, rc.right - 46, 30 };
    DrawTextW(mem, L"★ N-AGE POINT SHOP  •  ร้านค้าไอเท็มพ้อยต์ (ลากขยับได้)", -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, oldF);

    RECT closeRc = GetCloseBtnRect();
    DrawButton(mem, closeRc, L"X", fontBold_,
        hoverHeaderBtn_ == 3 ? COL_BTN_RED_T : COL_BTN_OLIVE_T,
        hoverHeaderBtn_ == 3 ? COL_BTN_RED_B : COL_BTN_OLIVE_B,
        COL_FRAME_OUTER, COL_TEXT_MAIN);

    // 3. Account & Points Bar
    RECT accBar = { 14, 34, rc.right - 14, 65 };
    FillVertGrad(mem, accBar, COL_BG_CARD, COL_BG_DEEP);
    Draw3DBevel(mem, accBar, COL_BORDER_DARK, COL_BORDER_DIM);

    std::wstring loginIdCopy, statusCopy, ppNameCopy, ppNoCopy, tmwExactCopy;
    std::string tmwIdPayCopy;
    int ptsCopy = 0, opCopy = 0, chkStreakCopy = 0, chkOpCopy = 20, totalTopupCopy = 0, seasonTopupCopy = 0, rateCopy = 10, tmwTimeoutCopy = 0;
    bool isLoggedIn = false, statusErr = false, checkedInCopy = false, tmwEnabledCopy = true, tmwDummyCopy = false, tmwBusyCopy = false;
    std::vector<ShopMallItem> filtered;
    std::vector<ShopInboxEntry> inboxCopy;
    std::vector<ShopLevelRewardEntry> levelRewardsCopy;
    std::vector<ShopTopupTierEntry> tiersCopy;
    std::vector<ShopBossEntry> bossesCopy;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        loginIdCopy = g_shop.loginId;
        ptsCopy = g_shop.pointsBalance;
        opCopy = g_shop.onlinePoints;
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
        statusCopy = g_shop.statusText;
        statusErr = g_shop.statusIsError;
        if (activeCat_ >= 0 && activeCat_ <= TAB_ONLINE_SHOP) {
            const char* want = kCatKeys[activeCat_];
            for (const auto& m : g_shop.catalog) {
                if (activeCat_ == 0 || m.category == want) filtered.push_back(m);
            }
        }
        inboxCopy = g_shop.inbox;
        levelRewardsCopy = g_shop.levelRewards;
        tiersCopy = g_shop.tiers;
        bossesCopy = g_shop.bosses;
    }

    RECT accTextRc = { 22, 36, SHOP_W - 276, 63 };
    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
    if (isLoggedIn) {
        SetTextColor(mem, COL_TEXT_GOLD);
        std::wstring line = loginIdCopy + L"  |  " + FormatNumber(ptsCopy) + L" Pt  |  " + FormatNumber(opCopy) + L" OP";
        DrawTextW(mem, line.c_str(), -1, &accTextRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else {
        SetTextColor(mem, COL_TEXT_MUTED);
        DrawTextW(mem, L"ยังไม่ได้เข้าสู่ระบบ • กดเข้าสู่ระบบ", -1, &accTextRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    SelectObject(mem, oldF);

    bool topupActive = (activeCat_ == TAB_TOPUP_QR);
    DrawButton(mem, GetHeaderTopupRect(), L"เติมเงิน QR", fontBold_,
        (topupActive || hoverHeaderBtn_ == 4) ? RGB(238, 176, 62) : COL_BTN_GOLD_T,
        (topupActive || hoverHeaderBtn_ == 4) ? RGB(172, 110, 24) : COL_BTN_GOLD_B,
        topupActive ? COL_FRAME_HI : COL_BORDER_GOLD,
        RGB(255, 252, 234), topupActive);
    DrawButton(mem, GetHeaderRefreshRect(), L"รีเฟรช", fontSmall_,
        hoverHeaderBtn_ == 1 ? RGB(154, 142, 92) : COL_BTN_OLIVE_T,
        hoverHeaderBtn_ == 1 ? RGB(104, 96, 60) : COL_BTN_OLIVE_B,
        COL_BORDER_GOLD, COL_TEXT_MAIN);
    DrawButton(mem, GetHeaderAuthRect(), isLoggedIn ? L"เปลี่ยนไอดี" : L"เข้าสู่ระบบ", fontBold_,
        isLoggedIn ? COL_BTN_OLIVE_T : COL_BTN_GOLD_T,
        isLoggedIn ? COL_BTN_OLIVE_B : COL_BTN_GOLD_B,
        COL_BORDER_GOLD, COL_TEXT_MAIN);

    // 4. Category Tabs (2 compact rows of 5)
    for (int i = 0; i < TAB_COUNT; ++i) {
        RECT tr = GetTabRect(i);
        bool active = (i == activeCat_);
        bool hov = (i == hoverTabIdx_);
        DrawButton(mem, tr, kCatLabels[i], active ? fontBold_ : fontSmall_,
            active ? COL_BTN_GOLD_T : (hov ? RGB(144, 134, 88) : COL_BTN_OLIVE_T),
            active ? COL_BTN_GOLD_B : (hov ? RGB(96, 88, 56) : COL_BTN_OLIVE_B),
            active ? COL_FRAME_HI : COL_BORDER_DIM,
            active ? RGB(255, 250, 232) : COL_TEXT_MAIN, active);
    }

    // 5. Recessed Content Well
    RECT area = GetContentArea();
    HBRUSH wellBr = CreateSolidBrush(COL_BG_DEEP);
    FillRect(mem, &area, wellBr);
    DeleteObject(wellBr);
    Draw3DBevel(mem, area, COL_BORDER_DARK, COL_BORDER_DIM);

    if (loginOverlayOpen_) {
        RECT box = { 120, 186, SHOP_W - 120, 374 };
        FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
        Draw3DBevel(mem, box, COL_BORDER_GOLD, COL_BORDER_DARK);
        DrawBorderRect(mem, box, COL_FRAME_OUTER);

        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
        SetTextColor(mem, COL_TEXT_GOLD);
        RECT hRc = { box.left + 16, box.top + 12, box.right - 16, box.top + 36 };
        DrawTextW(mem, L"เข้าสู่ระบบร้านค้าพ้อยต์ (ใช้ไอดีเกม N-Age)", -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(mem, fontMain_);
        SetTextColor(mem, COL_TEXT_MAIN);
        RECT l1 = { box.left + 18, 238, 186, 262 };
        DrawTextW(mem, L"ไอดีเกม:", -1, &l1, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        RECT l2 = { box.left + 18, 282, 186, 306 };
        DrawTextW(mem, L"รหัสผ่าน:", -1, &l2, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, oldF);
    } else if (redeemOverlayOpen_) {
        RECT box = { 120, 198, SHOP_W - 120, 366 };
        FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
        Draw3DBevel(mem, box, COL_BORDER_GOLD, COL_BORDER_DARK);
        DrawBorderRect(mem, box, COL_FRAME_OUTER);
        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
        SetTextColor(mem, COL_TEXT_GOLD);
        RECT hRc = { box.left + 16, box.top + 14, box.right - 16, box.top + 38 };
        DrawTextW(mem, L"REDEEM CODE  •  กรอกโค้ดรับของรางวัล", -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, fontSmall_);
        SetTextColor(mem, COL_TEXT_MUTED);
        RECT sRc = { box.left + 16, box.top + 42, box.right - 16, box.top + 62 };
        DrawTextW(mem, L"ใส่รหัสโค้ดกิจกรรม เช่น WELCOME2026 (A-Z, 0-9)", -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, oldF);
    } else if (giftOverlayOpen_) {
        RECT box = { 120, 194, SHOP_W - 120, 370 };
        FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
        Draw3DBevel(mem, box, COL_BORDER_GOLD, COL_BORDER_DARK);
        DrawBorderRect(mem, box, COL_FRAME_OUTER);
        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
        SetTextColor(mem, COL_TEXT_GOLD);
        RECT hRc = { box.left + 16, box.top + 14, box.right - 16, box.top + 38 };
        DrawTextW(mem, L"ส่งของขวัญให้เพื่อน (Gift)", -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, fontSmall_);
        SetTextColor(mem, COL_TEXT_MAIN);
        std::wstring info = giftItemTitle_ + L" (" + FormatNumber(giftItemPrice_) + (giftIsOnline_ ? L" OP)" : L" Pt)");
        RECT sRc = { box.left + 16, box.top + 42, box.right - 16, box.top + 62 };
        DrawTextW(mem, info.c_str(), -1, &sRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SetTextColor(mem, COL_TEXT_MUTED);
        RECT lRc = { box.left + 16, box.top + 62, box.right - 16, box.top + 78 };
        DrawTextW(mem, L"ระบุชื่อตัวละครผู้รับที่ต้องการส่งให้:", -1, &lRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, oldF);
    } else {
        // Clip inside content well; keep Gdiplus::Graphics inside inner scope so it releases HDC before unclipping
        HRGN clip = CreateRectRgn(area.left + 2, area.top + 2, area.right - 2, area.bottom - 2);
        SelectClipRgn(mem, clip);
        {
        Gdiplus::Graphics gfx(mem);
        gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);

        if (activeCat_ == TAB_TOPUP_QR) {
            // Native PromptPay QR Auto-Topup Tab (TMWeasy)
            if (!isLoggedIn) {
                RECT box = { 84, 178, SHOP_W - 84, 356 };
                FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
                Draw3DBevel(mem, box, COL_BORDER_GOLD, COL_BORDER_DARK);
                DrawBorderRect(mem, box, COL_FRAME_OUTER);

                oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
                SetTextColor(mem, COL_TEXT_GOLD);
                RECT t1 = { box.left + 16, box.top + 22, box.right - 16, box.top + 48 };
                DrawTextW(mem, L"เติมเงินพร้อมเพย์ QR อัตโนมัติ (N-Age 9.0)", -1, &t1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                SelectObject(mem, fontMain_);
                SetTextColor(mem, COL_TEXT_MAIN);
                RECT t2 = { box.left + 20, box.top + 54, box.right - 20, box.top + 104 };
                DrawTextW(mem, L"กรุณาเข้าสู่ระบบร้านค้าด้วยไอดีเกม N-Age ก่อนสร้าง QR Code\nเมื่อโอนและกดแจ้งโอน ระบบจะเติมพอยต์และบันทึกประวัติให้ทันที", -1, &t2, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);

                DrawButton(mem, GetTopupLoginBtnRect(), L"เข้าสู่ระบบเพื่อเติมเงิน", fontBold_,
                    hoverTopupCtrl_ == 14 ? RGB(238, 176, 62) : COL_BTN_GOLD_T,
                    hoverTopupCtrl_ == 14 ? RGB(172, 110, 24) : COL_BTN_GOLD_B,
                    COL_FRAME_HI, RGB(255, 252, 234));
            } else {
                // Top info strip
                RECT infoBar = { area.left + 8, area.top + 8, area.right - 8, area.top + 38 };
                FillVertGrad(mem, infoBar, COL_BG_CARD, COL_BG_DEEP);
                Draw3DBevel(mem, infoBar, COL_BORDER_DIM, COL_BORDER_DARK);

                oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
                SetTextColor(mem, COL_TEXT_GOLD);
                std::wstring infoLine = L"อัตราเติม: 1 บาท = " + FormatNumber(rateCopy) + L" Pt   •   สะสมรอบนี้: "
                    + FormatNumber(seasonTopupCopy) + L" บาท   •   สะสมรวม: " + FormatNumber(totalTopupCopy) + L" บาท";
                RECT infoTxt = { infoBar.left + 8, infoBar.top, infoBar.right - 110, infoBar.bottom };
                DrawTextW(mem, infoLine.c_str(), -1, &infoTxt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                RECT badgeRc = { infoBar.right - 104, infoBar.top + 5, infoBar.right - 6, infoBar.bottom - 5 };
                if (tmwDummyCopy) {
                    HBRUSH rb = CreateSolidBrush(RGB(168, 42, 36));
                    FillRect(mem, &badgeRc, rb);
                    DeleteObject(rb);
                    DrawBorderRect(mem, badgeRc, COL_FRAME_HI);
                    SetTextColor(mem, RGB(255, 246, 224));
                    DrawTextW(mem, L"DUMMY TEST", -1, &badgeRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                } else {
                    HBRUSH gb = CreateSolidBrush(RGB(44, 68, 40));
                    FillRect(mem, &badgeRc, gb);
                    DeleteObject(gb);
                    DrawBorderRect(mem, badgeRc, COL_BORDER_GOLD);
                    SetTextColor(mem, COL_TEXT_OK);
                    DrawTextW(mem, L"PromptPay QR", -1, &badgeRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
                SelectObject(mem, oldF);

                // Left Column: Amount selector
                RECT leftCard = { 22, 166, 294, 500 };
                FillVertGrad(mem, leftCard, COL_BG_CARD, COL_BG_DEEP);
                Draw3DBevel(mem, leftCard, COL_BORDER_DIM, COL_BORDER_DARK);

                int selIdx = (selectedTopupIdx_ >= 0 && selectedTopupIdx_ < 9) ? selectedTopupIdx_ : 1;
                int selBaht = kTopupPresets[selIdx];
                int selPts = selBaht * rateCopy;

                oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                SetTextColor(mem, COL_TEXT_GOLD);
                RECT lh1 = { 30, 172, 192, 194 };
                DrawTextW(mem, L"เลือกยอดเติมเงิน (บาท)", -1, &lh1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                SetTextColor(mem, COL_TEXT_OK);
                std::wstring previewTop = L"รับ " + FormatNumber(selPts) + L" Pt";
                RECT lh2 = { 190, 172, 286, 194 };
                DrawTextW(mem, previewTop.c_str(), -1, &lh2, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);

                for (int i = 0; i < 9; ++i) {
                    RECT pr = GetTopupPresetRect(i);
                    bool isSel = (i == selIdx);
                    bool isHov = (hoverTopupCtrl_ == i + 1);
                    std::wstring lbl = FormatNumber(kTopupPresets[i]);
                    DrawButton(mem, pr, lbl.c_str(), isSel ? fontBold_ : fontMain_,
                        isSel ? COL_BTN_GOLD_T : (isHov ? RGB(144, 134, 88) : COL_BTN_OLIVE_T),
                        isSel ? COL_BTN_GOLD_B : (isHov ? RGB(96, 88, 56) : COL_BTN_OLIVE_B),
                        isSel ? COL_FRAME_HI : COL_BORDER_DIM,
                        isSel ? RGB(255, 252, 234) : COL_TEXT_MAIN, isSel);
                }

                // Summary inset box
                RECT sumBox = { 30, 326, 286, 376 };
                HBRUSH sb = CreateSolidBrush(COL_BG_EDIT);
                FillRect(mem, &sumBox, sb);
                DeleteObject(sb);
                Draw3DBevel(mem, sumBox, COL_BORDER_DARK, COL_BORDER_DIM);

                oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                SetTextColor(mem, COL_TEXT_GOLD);
                std::wstring sumLine1 = L"เติม " + FormatNumber(selBaht) + L" บาท  →  รับ " + FormatNumber(selPts) + L" พอยต์";
                RECT sl1 = { sumBox.left + 8, sumBox.top + 6, sumBox.right - 8, sumBox.top + 26 };
                DrawTextW(mem, sumLine1.c_str(), -1, &sl1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, fontSmall_);
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT sl2 = { sumBox.left + 8, sumBox.top + 28, sumBox.right - 8, sumBox.bottom - 4 };
                DrawTextW(mem, L"บันทึกประวัติจริง + นับยอดสะสมโปรโมชั่นอัตโนมัติ", -1, &sl2, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);

                bool canCreate = tmwEnabledCopy && !tmwBusyCopy;
                DrawButton(mem, GetTopupCreateBtnRect(),
                    tmwBusyCopy ? L"กำลังติดต่อระบบ..." : L"สร้าง QR Code พร้อมเพย์", fontBold_,
                    !canCreate ? RGB(74, 68, 54) : (hoverTopupCtrl_ == 10 ? RGB(238, 176, 62) : COL_BTN_GOLD_T),
                    !canCreate ? RGB(52, 48, 38) : (hoverTopupCtrl_ == 10 ? RGB(172, 110, 24) : COL_BTN_GOLD_B),
                    canCreate ? COL_FRAME_HI : COL_BORDER_DIM,
                    canCreate ? RGB(255, 252, 234) : COL_TEXT_MUTED);

                DrawButton(mem, GetTopupRefreshBtnRect(), L"รีเฟรชยอดพอยต์ / ยอดสะสม", fontSmall_,
                    hoverTopupCtrl_ == 11 ? RGB(150, 140, 92) : COL_BTN_OLIVE_T,
                    hoverTopupCtrl_ == 11 ? RGB(100, 92, 58) : COL_BTN_OLIVE_B,
                    COL_BORDER_DIM, COL_TEXT_MAIN);

                oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT noteRc = { 30, 460, 286, 496 };
                DrawTextW(mem, L"* ช่วง 00:00-02:00 ธนาคารปรับปรุงระบบ อาจตรวจช้า\n* หลังโอนเสร็จกด แจ้งการโอนเงิน ด้านขวาเพื่อรับพอยต์", -1, &noteRc, DT_LEFT | DT_WORDBREAK);
                SelectObject(mem, oldF);

                // Right Column: QR Code Panel
                RECT rightCard = { 302, 166, 562, 500 };
                FillVertGrad(mem, rightCard, COL_BG_CARD, COL_BG_DEEP);
                Draw3DBevel(mem, rightCard, COL_BORDER_DIM, COL_BORDER_DARK);

                // Pure white QR mat for reliable mobile banking scanning
                RECT qrFrame = { 348, 176, 516, 344 };
                HBRUSH wBr = CreateSolidBrush(RGB(255, 255, 255));
                FillRect(mem, &qrFrame, wBr);
                DeleteObject(wBr);
                DrawBorderRect(mem, qrFrame, COL_BORDER_GOLD);

                bool drewQr = false;
                {
                    std::lock_guard<std::mutex> lk(g_shop.mtx);
                    if (g_shop.qrBitmap) {
                        gfx.SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
                        gfx.DrawImage(g_shop.qrBitmap.get(), qrFrame.left + 6, qrFrame.top + 6, 156, 156);
                        gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                        drewQr = true;
                    }
                }
                if (!drewQr) {
                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, RGB(24, 58, 108));
                    RECT qrTxt = { qrFrame.left + 10, qrFrame.top + 10, qrFrame.right - 10, qrFrame.bottom - 10 };
                    const wchar_t* ph = !tmwEnabledCopy
                        ? L"ระบบเติมเงิน QR\nปิดใช้งานชั่วคราว"
                        : (tmwBusyCopy ? L"กำลังสร้าง QR Code\nกรุณารอสักครู่..." : L"เลือกยอดเงินด้านซ้าย\nแล้วกด สร้าง QR Code");
                    DrawTextW(mem, ph, -1, &qrTxt, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                    SelectObject(mem, oldF);
                }

                // Transfer details below QR
                bool hasActiveQr = !tmwIdPayCopy.empty();
                if (hasActiveQr) {
                    oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
                    SetTextColor(mem, COL_TEXT_GOLD);
                    RECT q1 = { 310, 348, 554, 370 };
                    std::wstring exactLbl = L"โอนตรงยอด: " + tmwExactCopy + L" บาท";
                    DrawTextW(mem, exactLbl.c_str(), -1, &q1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_MAIN);
                    RECT q2 = { 310, 370, 554, 388 };
                    std::wstring accLbl = L"ชื่อบัญชี: " + (ppNameCopy.empty() ? L"พร้อมเพย์อัตโนมัติ" : ppNameCopy);
                    DrawTextW(mem, accLbl.c_str(), -1, &q2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontBold_);
                    RECT q3 = { 310, 388, 554, 406 };
                    if (tmwTimeoutCopy > 0) {
                        SetTextColor(mem, COL_TEXT_OK);
                        std::wstring cd = L"เหลือเวลา " + FormatCountdownMMSS(tmwTimeoutCopy) + L"  •  #" + Utf8ToWide(tmwIdPayCopy);
                        DrawTextW(mem, cd.c_str(), -1, &q3, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    } else {
                        SetTextColor(mem, COL_TEXT_ERR);
                        DrawTextW(mem, L"QR หมดเวลาแล้ว กรุณากดยกเลิกแล้วสร้างใหม่", -1, &q3, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    }

                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_ERR);
                    RECT q4 = { 310, 406, 554, 421 };
                    DrawTextW(mem, L"** โอนให้ตรงยอดสตางค์ที่แสดงเท่านั้น **", -1, &q4, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                } else {
                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_MAIN);
                    RECT q1 = { 310, 354, 554, 374 };
                    std::wstring accLbl = L"บัญชีรับโอน: " + (ppNameCopy.empty() ? L"พร้อมเพย์อัตโนมัติ" : ppNameCopy);
                    DrawTextW(mem, accLbl.c_str(), -1, &q1, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_MUTED);
                    RECT q2 = { 310, 375, 554, 393 };
                    std::wstring noLbl = L"พร้อมเพย์: " + (ppNoCopy.empty() ? L"-" : ppNoCopy);
                    DrawTextW(mem, noLbl.c_str(), -1, &q2, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SetTextColor(mem, COL_TEXT_GOLD);
                    RECT q3 = { 310, 395, 554, 415 };
                    DrawTextW(mem, L"รองรับทุกแอปธนาคาร • ทรูมันนี่วอเลท", -1, &q3, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                }

                bool canConfirm = hasActiveQr && !tmwBusyCopy;
                DrawButton(mem, GetTopupConfirmBtnRect(),
                    tmwBusyCopy && hasActiveQr ? L"กำลังตรวจสอบยอดโอน..." : L"แจ้งการโอนเงิน (ตรวจยอด)", fontBold_,
                    !canConfirm ? RGB(66, 62, 50) : (hoverTopupCtrl_ == 12 ? RGB(108, 162, 92) : COL_BTN_GREEN_T),
                    !canConfirm ? RGB(46, 42, 34) : (hoverTopupCtrl_ == 12 ? RGB(66, 106, 56) : COL_BTN_GREEN_B),
                    canConfirm ? COL_FRAME_HI : COL_BORDER_DIM,
                    canConfirm ? RGB(255, 252, 236) : COL_TEXT_MUTED);

                DrawButton(mem, GetTopupCancelBtnRect(), L"ยกเลิก / สร้าง QR ใหม่", fontSmall_,
                    !canConfirm ? RGB(60, 56, 46) : (hoverTopupCtrl_ == 13 ? COL_BTN_RED_T : COL_BTN_OLIVE_T),
                    !canConfirm ? RGB(44, 40, 34) : (hoverTopupCtrl_ == 13 ? COL_BTN_RED_B : COL_BTN_OLIVE_B),
                    canConfirm ? COL_BORDER_GOLD : COL_BORDER_DIM,
                    canConfirm ? COL_TEXT_MAIN : COL_TEXT_MUTED);
            }
        } else if (activeCat_ == TAB_REWARDS) {
            // Daily Check-in + Level-Up Rewards + Top-Up Tiers (reserve y=area.top+8..34 for cmbChar_)
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_GOLD);
            RECT chLbl = { area.left + 10, area.top + 8, 120, area.top + 32 };
            DrawTextW(mem, L"ตัวละคร:", -1, &chLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);

            int y = area.top + 42 - scrollY_;
            RECT chkCard = { area.left + 8, y, area.right - 8, y + 48 };
            FillVertGrad(mem, chkCard, COL_BG_CARD, COL_BG_DEEP);
            Draw3DBevel(mem, chkCard, COL_BORDER_GOLD, COL_BORDER_DARK);
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_GOLD);
            std::wstring chkTitle = L"เช็คอินรายวัน • ต่อเนื่อง " + std::to_wstring(chkStreakCopy) + L" วัน";
            RECT ctRc = { chkCard.left + 12, chkCard.top + 4, chkCard.right - 178, chkCard.top + 24 };
            DrawTextW(mem, chkTitle.c_str(), -1, &ctRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, fontSmall_);
            SetTextColor(mem, COL_TEXT_MUTED);
            std::wstring chkSub = L"กดรับฟรี +" + std::to_wstring(chkOpCopy) + L" แต้มออนไลน์ (OP) ได้ทุกวัน";
            RECT csRc = { chkCard.left + 12, chkCard.top + 24, chkCard.right - 178, chkCard.bottom - 4 };
            DrawTextW(mem, chkSub.c_str(), -1, &csRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);

            RECT chkBtn = GetRewardsCheckinBtnRect();
            chkBtn.top = chkCard.top + 8;
            chkBtn.bottom = chkCard.bottom - 8;
            if (!isLoggedIn) {
                DrawButton(mem, chkBtn, L"เข้าสู่ระบบก่อน", fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
            } else if (checkedInCopy) {
                DrawButton(mem, chkBtn, L"เช็คอินแล้ว ✓", fontBold_, RGB(60, 74, 56), RGB(40, 50, 38), COL_BORDER_DIM, COL_TEXT_OK);
            } else {
                DrawButton(mem, chkBtn, L"รับเช็คอินวันนี้", fontBold_,
                    hoverCheckinBtn_ ? RGB(112, 166, 94) : COL_BTN_GREEN_T,
                    hoverCheckinBtn_ ? RGB(68, 108, 56) : COL_BTN_GREEN_B,
                    COL_FRAME_HI, RGB(255, 252, 236));
            }
            y += 58;

            // Section 1: Level-Up Rewards
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_GOLD);
            RECT h1 = { area.left + 10, y, area.right - 10, y + 20 };
            DrawTextW(mem, L"★ รางวัลอัปเลเวล (Level-Up Milestones)", -1, &h1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);
            y += 24;

            if (!isLoggedIn) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 16, y + 10, area.right - 16, y + 40 };
                DrawTextW(mem, L"กรุณาเข้าสู่ระบบเพื่อดูสถานะรางวัลเลเวลและเติมสะสม", -1, &em, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < levelRewardsCopy.size(); ++i) {
                    const auto& lr = levelRewardsCopy[i];
                    if (y + 50 >= area.top && y <= area.bottom) {
                        RECT card = { area.left + 8, y, area.right - 8, y + 48 };
                        FillVertGrad(mem, card, lr.eligible ? COL_BG_CARD_HI : COL_BG_CARD, COL_BG_DEEP);
                        DrawBorderRect(mem, card, lr.eligible ? COL_BORDER_GOLD : COL_BORDER_DIM);
                        oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                        SetTextColor(mem, COL_TEXT_MAIN);
                        RECT tRc = { card.left + 10, card.top + 5, card.right - 122, card.top + 23 };
                        DrawTextW(mem, lr.title.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, fontSmall_);
                        SetTextColor(mem, COL_TEXT_MUTED);
                        RECT dRc = { card.left + 10, card.top + 24, card.right - 122, card.bottom - 4 };
                        DrawTextW(mem, lr.description.c_str(), -1, &dRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, oldF);

                        RECT bRc = { card.right - 114, card.top + 9, card.right - 10, card.bottom - 9 };
                        if (lr.claimed) DrawButton(mem, bRc, L"รับแล้ว ✓", fontSmall_, RGB(56, 68, 52), RGB(38, 48, 36), COL_BORDER_DIM, COL_TEXT_OK);
                        else if (lr.eligible) DrawButton(mem, bRc, L"รับรางวัล", fontBold_, hoverRewardIdx_ == static_cast<int>(i) ? RGB(112, 166, 94) : COL_BTN_GREEN_T, COL_BTN_GREEN_B, COL_FRAME_HI, RGB(255, 252, 236));
                        else DrawButton(mem, bRc, (L"Lv." + std::to_wstring(lr.requiredLevel)).c_str(), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
                    }
                    y += 54;
                }

                y += 8;
                oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                SetTextColor(mem, COL_TEXT_GOLD);
                RECT h2 = { area.left + 10, y, area.right - 10, y + 20 };
                std::wstring tierHdr = L"★ โปรโมชั่นเติมเงินสะสม (ยอดรอบนี้: " + FormatNumber(seasonTopupCopy) + L" บาท)";
                DrawTextW(mem, tierHdr.c_str(), -1, &h2, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);
                y += 24;

                for (size_t i = 0; i < tiersCopy.size(); ++i) {
                    const auto& tr = tiersCopy[i];
                    if (y + 50 >= area.top && y <= area.bottom) {
                        RECT card = { area.left + 8, y, area.right - 8, y + 48 };
                        FillVertGrad(mem, card, tr.eligible ? COL_BG_CARD_HI : COL_BG_CARD, COL_BG_DEEP);
                        DrawBorderRect(mem, card, tr.eligible ? COL_BORDER_GOLD : COL_BORDER_DIM);
                        oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                        SetTextColor(mem, COL_TEXT_MAIN);
                        RECT tRc = { card.left + 10, card.top + 5, card.right - 122, card.top + 23 };
                        DrawTextW(mem, tr.title.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, fontSmall_);
                        SetTextColor(mem, COL_TEXT_MUTED);
                        RECT dRc = { card.left + 10, card.top + 24, card.right - 122, card.bottom - 4 };
                        DrawTextW(mem, tr.description.c_str(), -1, &dRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, oldF);

                        RECT bRc = { card.right - 114, card.top + 9, card.right - 10, card.bottom - 9 };
                        if (tr.claimed) DrawButton(mem, bRc, L"รับแล้ว ✓", fontSmall_, RGB(56, 68, 52), RGB(38, 48, 36), COL_BORDER_DIM, COL_TEXT_OK);
                        else if (tr.eligible) DrawButton(mem, bRc, L"รับรางวัล", fontBold_, hoverRewardIdx_ == static_cast<int>(1000 + i) ? RGB(112, 166, 94) : COL_BTN_GREEN_T, COL_BTN_GREEN_B, COL_FRAME_HI, RGB(255, 252, 236));
                        else DrawButton(mem, bRc, (FormatNumber(tr.thresholdBaht) + L" ฿").c_str(), fontSmall_, COL_BTN_OLIVE_T, COL_BTN_OLIVE_B, COL_BORDER_DIM, COL_TEXT_MUTED);
                    }
                    y += 54;
                }
            }
        } else if (activeCat_ == TAB_BOSS) {
            // Boss Schedule Tab (live UTC+7 countdowns)
            if (bossesCopy.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 20, area.top + 80, area.right - 20, area.top + 130 };
                DrawTextW(mem, L"ยังไม่มีข้อมูลตารางเวลาบอส (ตั้งค่าได้ในหน้า /admin/shop)", -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < bossesCopy.size(); ++i) {
                    const auto& b = bossesCopy[i];
                    int y = area.top + 10 + static_cast<int>(i) * 62 - scrollY_;
                    if (y + 56 < area.top || y > area.bottom) continue;
                    RECT card = { area.left + 8, y, area.right - 8, y + 56 };
                    FillVertGrad(mem, card, COL_BG_CARD, COL_BG_DEEP);
                    Draw3DBevel(mem, card, COL_BORDER_DIM, COL_BORDER_DARK);
                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_GOLD);
                    RECT nRc = { card.left + 12, card.top + 6, card.right - 148, card.top + 26 };
                    DrawTextW(mem, b.bossName.c_str(), -1, &nRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_MUTED);
                    std::wstring meta = L"แผนที่: " + b.mapName + L"  •  รอบ: " + b.spawnTimesCsv;
                    RECT mRc = { card.left + 12, card.top + 28, card.right - 148, card.bottom - 6 };
                    DrawTextW(mem, meta.c_str(), -1, &mRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    SelectObject(mem, fontTitle_);
                    SetTextColor(mem, COL_TEXT_OK);
                    RECT tRc = { card.right - 144, card.top + 6, card.right - 12, card.top + 30 };
                    std::wstring cd = FormatCountdownHMS(b.secondsUntilNext);
                    DrawTextW(mem, cd.c_str(), -1, &tRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, fontSmall_);
                    SetTextColor(mem, COL_TEXT_GOLD);
                    RECT nxRc = { card.right - 144, card.top + 32, card.right - 12, card.bottom - 6 };
                    std::wstring nx = L"รอบถัดไป " + b.nextSpawnThai + L" น.";
                    DrawTextW(mem, nx.c_str(), -1, &nxRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);
                }
            }
        } else if (activeCat_ == TAB_INBOX) {
            // Inbox Tab
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_GOLD);
            RECT chLbl = { area.left + 10, area.top + 8, 120, area.top + 32 };
            DrawTextW(mem, L"รับเข้าตัว:", -1, &chLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);

            DrawButton(mem, GetInboxPullBtnRect(), L"เปิดกล่องรับของเกม", fontBold_,
                hoverPullBtn_ ? RGB(232, 170, 62) : COL_BTN_GOLD_T,
                hoverPullBtn_ ? RGB(160, 102, 22) : COL_BTN_GOLD_B,
                COL_BORDER_GOLD, RGB(255, 250, 232));

            if (!isLoggedIn) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 20, area.top + 70, area.right - 20, area.top + 120 };
                DrawTextW(mem, L"กรุณากดปุ่ม 'เข้าสู่ระบบ' ด้านบนเพื่อดูกล่องรับของและส่งไอเท็มเข้าคลัง", -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else if (inboxCopy.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 20, area.top + 70, area.right - 20, area.top + 120 };
                DrawTextW(mem, L"ยังไม่มีสินค้าในกล่องรับของ", -1, &em, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(mem, oldF);
            } else {
                for (size_t i = 0; i < inboxCopy.size(); ++i) {
                    const auto& ie = inboxCopy[i];
                    int y = area.top + 42 + static_cast<int>(i) * 58 - scrollY_;
                    if (y + 52 < area.top || y > area.bottom) continue;
                    RECT card = { area.left + 8, y, area.right - 8, y + 52 };
                    FillVertGrad(mem, card, COL_BG_CARD, COL_BG_DEEP);
                    DrawBorderRect(mem, card, COL_BORDER_DIM);

                    // Icon box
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
                    std::wstring sub = pending ? L"พร้อมรับเข้ากระเป๋าทันทีขณะออนไลน์ (ไม่ต้องออกเกม!)" : (L"ส่งแล้ว -> " + ie.targetCharName);
                    RECT sRc = { card.left + 54, card.top + 26, card.right - 122, card.top + 46 };
                    DrawTextW(mem, sub.c_str(), -1, &sRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    SelectObject(mem, oldF);

                    if (pending) {
                        RECT btnRc = { card.right - 114, card.top + 11, card.right - 10, card.bottom - 11 };
                        DrawButton(mem, btnRc, L"รับเข้าตัวทันที", fontBold_,
                            hoverBtnIdx_ == static_cast<int>(i) ? RGB(112, 166, 94) : COL_BTN_GREEN_T,
                            hoverBtnIdx_ == static_cast<int>(i) ? RGB(68, 108, 56) : COL_BTN_GREEN_B,
                            COL_BORDER_GOLD, COL_TEXT_MAIN);
                    }
                }
            }
        } else {
            // Product Cards Grid (2 columns)
            if (filtered.empty()) {
                oldF = static_cast<HFONT>(SelectObject(mem, fontMain_));
                SetTextColor(mem, COL_TEXT_MUTED);
                RECT em = { area.left + 20, area.top + 80, area.right - 20, area.top + 130 };
                DrawTextW(mem, L"ยังไม่มีสินค้าในหมวดหมู่นี้ (แอดเพิ่มได้จากหน้า GM Console /admin/shop)", -1, &em, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                SelectObject(mem, oldF);
            } else {
                const int colW = 266;
                const int cardH = 98;
                const int gapX = 8;
                const int gapY = 8;
                for (size_t i = 0; i < filtered.size(); ++i) {
                    const auto& m = filtered[i];
                    int col = static_cast<int>(i % 2);
                    int row = static_cast<int>(i / 2);
                    int x = area.left + 8 + col * (colW + gapX);
                    int y = area.top + 8 + row * (cardH + gapY) - scrollY_;
                    if (y + cardH < area.top || y > area.bottom) continue;

                    RECT card = { x, y, x + colW, y + cardH };
                    FillVertGrad(mem, card, hoverBtnIdx_ == static_cast<int>(i) ? COL_BG_CARD_HI : COL_BG_CARD, COL_BG_DEEP);
                    Draw3DBevel(mem, card, COL_BORDER_DIM, COL_BORDER_DARK);

                    // Real Item Icon Box (46x46)
                    RECT icBox = { x + 8, y + 10, x + 54, y + 56 };
                    HBRUSH ib = CreateSolidBrush(COL_BG_EDIT);
                    FillRect(mem, &icBox, ib);
                    DeleteObject(ib);
                    Draw3DBevel(mem, icBox, COL_BORDER_DARK, COL_BORDER_GOLD);

                    bool drewIcon = false;
                    {
                        std::lock_guard<std::mutex> lk(g_shop.mtx);
                        auto it = g_shop.iconBitmaps.find(m.primaryItemId);
                        if (it != g_shop.iconBitmaps.end() && it->second) {
                            gfx.DrawImage(it->second.get(), icBox.left + 3, icBox.top + 3, 40, 40);
                            drewIcon = true;
                        }
                    }
                    if (!drewIcon) {
                        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
                        SetTextColor(mem, COL_TEXT_GOLD);
                        DrawTextW(mem, L"★", -1, &icBox, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                        SelectObject(mem, oldF);
                    }

                    // Badge pill
                    int titleLeft = x + 62;
                    if (!m.badge.empty()) {
                        RECT bgRc = { x + 8, y + 60, x + 54, y + 76 };
                        HBRUSH bb = CreateSolidBrush(RGB(148, 86, 22));
                        FillRect(mem, &bgRc, bb);
                        DeleteObject(bb);
                        DrawBorderRect(mem, bgRc, COL_BORDER_GOLD);
                        oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
                        SetTextColor(mem, RGB(255, 248, 220));
                        DrawTextW(mem, m.badge.c_str(), -1, &bgRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(mem, oldF);
                    }

                    // Title
                    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
                    SetTextColor(mem, COL_TEXT_MAIN);
                    RECT tRc = { titleLeft, y + 7, x + colW - 8, y + 25 };
                    DrawTextW(mem, m.title.c_str(), -1, &tRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                    // Description / bundle summary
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

                    // Stock + Price
                    bool soldOut = (m.stockLimit > 0 && m.remaining <= 0);
                    std::wstring stockStr = (m.stockLimit < 0)
                        ? L"จำนวนขาย: ไม่จำกัด"
                        : (soldOut ? L"สินค้าหมดสต็อก" : (L"คงเหลือ: " + FormatNumber(m.remaining) + L"/" + FormatNumber(m.stockLimit)));
                    SetTextColor(mem, soldOut ? COL_TEXT_ERR : (m.stockLimit > 0 ? COL_TEXT_OK : COL_TEXT_MUTED));
                    RECT stRc = { titleLeft, y + 56, x + colW - 82, y + 72 };
                    DrawTextW(mem, stockStr.c_str(), -1, &stRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                    bool isOnlineCur = (m.currencyType == "online");
                    SelectObject(mem, fontBold_);
                    SetTextColor(mem, isOnlineCur ? RGB(92, 232, 208) : COL_TEXT_GOLD);
                    RECT prRc = { titleLeft, y + 73, x + colW - 114, y + 92 };
                    std::wstring prStr = FormatNumber(m.pricePoints) + (isOnlineCur ? L" OP" : L" Pt");
                    DrawTextW(mem, prStr.c_str(), -1, &prRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);

                    // Gift Button + Buy Button
                    RECT giftRc = { x + colW - 110, y + 63, x + colW - 76, y + 90 };
                    RECT buyRc  = { x + colW - 73,  y + 63, x + colW - 8,  y + 90 };
                    if (soldOut) {
                        DrawButton(mem, buyRc, L"หมด", fontSmall_, RGB(70, 62, 54), RGB(48, 42, 36), COL_BORDER_DIM, COL_TEXT_MUTED);
                    } else {
                        DrawButton(mem, giftRc, L"ส่ง", fontSmall_,
                            hoverGiftBtnIdx_ == static_cast<int>(i) ? RGB(104, 152, 212) : COL_BTN_OLIVE_T,
                            hoverGiftBtnIdx_ == static_cast<int>(i) ? RGB(64, 102, 156) : COL_BTN_OLIVE_B,
                            COL_BORDER_DIM, COL_TEXT_MAIN);
                        bool isConfirming = (pendingBuyMallId_ == m.mallId);
                        DrawButton(mem, buyRc, isConfirming ? L"ยืนยัน?" : L"ซื้อ", fontBold_,
                            isConfirming ? COL_BTN_GREEN_T : (hoverBtnIdx_ == static_cast<int>(i) ? RGB(236, 174, 62) : (isOnlineCur ? COL_BTN_GREEN_T : COL_BTN_GOLD_T)),
                            isConfirming ? COL_BTN_GREEN_B : (hoverBtnIdx_ == static_cast<int>(i) ? RGB(166, 108, 24) : (isOnlineCur ? COL_BTN_GREEN_B : COL_BTN_GOLD_B)),
                            COL_FRAME_HI, COL_TEXT_MAIN);
                    }
                }
            }
        }

        }
        SelectClipRgn(mem, nullptr);
        DeleteObject(clip);
    }

    // 6. Footer Status Strip
    RECT foot = { 14, rc.bottom - 30, rc.right - 14, rc.bottom - 8 };
    FillVertGrad(mem, foot, COL_HDR_TOP, COL_BG_EDIT);
    Draw3DBevel(mem, foot, COL_BORDER_DARK, COL_BORDER_DIM);
    oldF = static_cast<HFONT>(SelectObject(mem, fontSmall_));
    SetTextColor(mem, statusErr ? COL_TEXT_ERR : COL_TEXT_MAIN);
    RECT stMsgRc = { 22, rc.bottom - 29, rc.right - 186, rc.bottom - 9 };
    DrawTextW(mem, statusCopy.c_str(), -1, &stMsgRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SetTextColor(mem, COL_TEXT_MUTED);
    RECT hintRc = { rc.right - 200, rc.bottom - 29, rc.right - 20, rc.bottom - 9 };
    DrawTextW(mem, activeCat_ == TAB_TOPUP_QR ? L"สแกน QR แล้วกดแจ้งโอน • F10" : L"เลื่อนลูกกลิ้งเพื่อดูเพิ่ม • F10", -1, &hintRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, oldF);

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void ShopUI::HandleMouseMove(int x, int y) {
    POINT pt = { x, y };
    int newHdr = 0;
    if (PtInRect(&GetHeaderTopupRect(), pt)) newHdr = 4;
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
    int newTopupCtrl = 0;
    RECT area = GetContentArea();
    if (!loginOverlayOpen_ && !redeemOverlayOpen_ && !giftOverlayOpen_ && PtInRect(&area, pt)) {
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
        } else if (activeCat_ == TAB_REWARDS) {
            int y = area.top + 42 - scrollY_;
            RECT chkBtn = GetRewardsCheckinBtnRect();
            chkBtn.top = y + 8; chkBtn.bottom = y + 40;
            if (!g_shop.sessionToken.empty() && !g_shop.checkedInToday && PtInRect(&chkBtn, pt)) newCheckin = true;
            y += 58 + 24;
            for (size_t i = 0; i < g_shop.levelRewards.size(); ++i) {
                RECT bRc = { area.right - 122, y + 9, area.right - 18, y + 39 };
                if (g_shop.levelRewards[i].eligible && PtInRect(&bRc, pt)) { newRewardIdx = static_cast<int>(i); break; }
                y += 54;
            }
            if (newRewardIdx < 0) {
                y += 8 + 24;
                for (size_t i = 0; i < g_shop.tiers.size(); ++i) {
                    RECT bRc = { area.right - 122, y + 9, area.right - 18, y + 39 };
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
                    RECT btnRc = { area.right - 122, cy + 11, area.right - 18, cy + 41 };
                    if (PtInRect(&btnRc, pt)) { newBtn = static_cast<int>(i); break; }
                }
            }
        } else if (activeCat_ <= TAB_ONLINE_SHOP) {
            const char* want = kCatKeys[activeCat_];
            int idx = 0;
            for (const auto& m : g_shop.catalog) {
                if (activeCat_ != 0 && m.category != want) continue;
                int col = idx % 2, row = idx / 2;
                int cx = area.left + 8 + col * 274;
                int cy = area.top + 8 + row * 106 - scrollY_;
                RECT giftRc = { cx + 266 - 110, cy + 63, cx + 266 - 76, cy + 90 };
                RECT card = { cx, cy, cx + 266, cy + 98 };
                if (PtInRect(&giftRc, pt)) { newGiftBtn = idx; newBtn = idx; break; }
                if (PtInRect(&card, pt)) { newBtn = idx; break; }
                ++idx;
            }
        }
    }

    if (newHdr != hoverHeaderBtn_ || newTab != hoverTabIdx_ || newBtn != hoverBtnIdx_ || newGiftBtn != hoverGiftBtnIdx_ || newPull != hoverPullBtn_ || newCheckin != hoverCheckinBtn_ || newRewardIdx != hoverRewardIdx_ || newTopupCtrl != hoverTopupCtrl_) {
        hoverHeaderBtn_ = newHdr;
        hoverTabIdx_ = newTab;
        hoverBtnIdx_ = newBtn;
        hoverGiftBtnIdx_ = newGiftBtn;
        hoverPullBtn_ = newPull;
        hoverCheckinBtn_ = newCheckin;
        hoverRewardIdx_ = newRewardIdx;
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
    if (PtInRect(&GetHeaderTopupRect(), pt)) {
        OpenTab(TAB_TOPUP_QR);
        return;
    }
    if (PtInRect(&GetHeaderRefreshRect(), pt)) {
        pendingBuyMallId_ = 0;
        StartFetchCatalog();
        StartFetchMe();
        if (activeCat_ == TAB_BOSS) StartFetchBosses();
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
            if (activeCat_ != i || redeemOverlayOpen_ || giftOverlayOpen_) {
                OpenTab(i);
            }
            return;
        }
    }

    if (loginOverlayOpen_ || redeemOverlayOpen_ || giftOverlayOpen_) return;
    RECT area = GetContentArea();
    if (!PtInRect(&area, pt)) {
        pendingBuyMallId_ = 0;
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

    if (activeCat_ == TAB_REWARDS) {
        bool loggedIn = false, checkedIn = false;
        int clickedRewardId = 0, clickedTierId = 0;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            loggedIn = !g_shop.sessionToken.empty();
            checkedIn = g_shop.checkedInToday;
            int y = area.top + 42 - scrollY_;
            RECT chkBtn = GetRewardsCheckinBtnRect();
            chkBtn.top = y + 8; chkBtn.bottom = y + 40;
            if (PtInRect(&chkBtn, pt)) {
                if (!loggedIn) { ShowLoginOverlay(true); return; }
                if (!checkedIn) { StartDailyCheckin(); return; }
                return;
            }
            y += 58 + 24;
            for (size_t i = 0; i < g_shop.levelRewards.size(); ++i) {
                RECT bRc = { area.right - 122, y + 9, area.right - 18, y + 39 };
                if (g_shop.levelRewards[i].eligible && PtInRect(&bRc, pt)) {
                    clickedRewardId = g_shop.levelRewards[i].rewardId;
                    break;
                }
                y += 54;
            }
            if (clickedRewardId == 0) {
                y += 8 + 24;
                for (size_t i = 0; i < g_shop.tiers.size(); ++i) {
                    RECT bRc = { area.right - 122, y + 9, area.right - 18, y + 39 };
                    if (g_shop.tiers[i].eligible && PtInRect(&bRc, pt)) {
                        clickedTierId = g_shop.tiers[i].tierId;
                        break;
                    }
                    y += 54;
                }
            }
        }
        if (clickedRewardId > 0) {
            int charPropId = 0;
            int sel = static_cast<int>(SendMessageW(cmbChar_, CB_GETCURSEL, 0, 0));
            if (sel >= 0) charPropId = static_cast<int>(SendMessageW(cmbChar_, CB_GETITEMDATA, sel, 0));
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
            int charPropId = 0;
            int sel = static_cast<int>(SendMessageW(cmbChar_, CB_GETCURSEL, 0, 0));
            if (sel >= 0) charPropId = static_cast<int>(SendMessageW(cmbChar_, CB_GETITEMDATA, sel, 0));
            StartPullPendingMileage(charPropId);
            return;
        }
        // Click "รับเข้าตัวทันที" on an inbox row
        long long deliverInboxId = 0;
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            for (size_t i = 0; i < g_shop.inbox.size(); ++i) {
                if (g_shop.inbox[i].status != "pending") continue;
                int cy = area.top + 42 + static_cast<int>(i) * 58 - scrollY_;
                RECT btnRc = { area.right - 122, cy + 11, area.right - 18, cy + 41 };
                if (PtInRect(&btnRc, pt)) {
                    deliverInboxId = g_shop.inbox[i].inboxId;
                    break;
                }
            }
        }
        if (deliverInboxId > 0) {
            int charPropId = 0;
            int sel = static_cast<int>(SendMessageW(cmbChar_, CB_GETCURSEL, 0, 0));
            if (sel >= 0) {
                charPropId = static_cast<int>(SendMessageW(cmbChar_, CB_GETITEMDATA, sel, 0));
            }
            if (charPropId <= 0) {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.statusText = L"ไม่พบตัวละครในบัญชีนี้สำหรับส่งเข้าคลัง";
                g_shop.statusIsError = true;
                InvalidateRect(shopHwnd_, nullptr, FALSE);
            } else {
                StartDeliver(deliverInboxId, charPropId);
            }
        }
        return;
    }

    // Click Gift ("ส่ง") or Buy ("ซื้อ") button on a product card
    int clickedMallId = 0;
    bool clickedGift = false;
    bool soldOut = false;
    bool loggedIn = false;
    bool isOnlineCur = false;
    std::wstring itemTitle;
    int itemPrice = 0;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        loggedIn = !g_shop.sessionToken.empty();
        const char* want = kCatKeys[activeCat_];
        int idx = 0;
        for (const auto& m : g_shop.catalog) {
            if (activeCat_ != 0 && m.category != want) continue;
            int col = idx % 2, row = idx / 2;
            int cx = area.left + 8 + col * 274;
            int cy = area.top + 8 + row * 106 - scrollY_;
            RECT giftRc = { cx + 266 - 110, cy + 63, cx + 266 - 76, cy + 90 };
            RECT buyRc  = { cx + 266 - 73,  cy + 63, cx + 266 - 8,  cy + 90 };
            if (PtInRect(&giftRc, pt)) {
                clickedMallId = m.mallId;
                clickedGift = true;
                soldOut = (m.stockLimit > 0 && m.remaining <= 0);
                itemTitle = m.title;
                itemPrice = m.pricePoints;
                isOnlineCur = (m.currencyType == "online");
                break;
            }
            if (PtInRect(&buyRc, pt)) {
                clickedMallId = m.mallId;
                clickedGift = false;
                soldOut = (m.stockLimit > 0 && m.remaining <= 0);
                itemTitle = m.title;
                itemPrice = m.pricePoints;
                isOnlineCur = (m.currencyType == "online");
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
            ShowGiftOverlay(true, clickedMallId, itemTitle, itemPrice, isOnlineCur);
            return;
        }
        if (pendingBuyMallId_ == clickedMallId) {
            pendingBuyMallId_ = 0;
            StartBuy(clickedMallId, 1);
        } else {
            pendingBuyMallId_ = clickedMallId;
            {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.statusText = L"กด 'ยืนยัน?' อีกครั้งเพื่อซื้อ \"" + itemTitle + L"\" (" + FormatNumber(itemPrice) + (isOnlineCur ? L" OP)" : L" Pt)");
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
    if (loginOverlayOpen_) return;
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

    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wp);
        SetTextColor(hdc, COL_TEXT_MAIN);
        SetBkColor(hdc, COL_BG_EDIT);
        return reinterpret_cast<LRESULT>(self->brushEdit_);
    }

    case WM_SETCURSOR: {
        HCURSOR cur = self->dragging_
            ? LoadCursorW(nullptr, IDC_SIZEALL)
            : LoadCursorW(nullptr, (self->hoverHeaderBtn_ || self->hoverTabIdx_ >= 0 || self->hoverBtnIdx_ >= 0 || self->hoverPullBtn_ || self->hoverTopupCtrl_ > 0) ? IDC_HAND : IDC_ARROW);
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
        self->hoverTabIdx_ = -1;
        self->hoverHeaderBtn_ = 0;
        self->hoverPullBtn_ = false;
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
            wchar_t code[48] = {};
            GetWindowTextW(self->edtRedeem_, code, 48);
            if (code[0]) {
                self->StartRedeemCode(code);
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
        break;
    }

    case WM_SHOP_DATA_READY: {
        if (wp == 1) {
            self->ShowLoginOverlay(false);
        }
        // Populate character combobox (auto-select active online character if matched)
        if (self->cmbChar_) {
            int prevSel = static_cast<int>(SendMessageW(self->cmbChar_, CB_GETCURSEL, 0, 0));
            std::wstring onlineName = IsInWorld() ? AnsiToWideCP874(ReadPlayerState().name) : L"";
            int matchedOnlineIdx = -1;
            SendMessageW(self->cmbChar_, CB_RESETCONTENT, 0, 0);
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            for (size_t i = 0; i < g_shop.characters.size(); ++i) {
                const auto& c = g_shop.characters[i];
                std::wstring lbl = c.charName + L" (Lv." + std::to_wstring(c.lv) + L")";
                int idx = static_cast<int>(SendMessageW(self->cmbChar_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(lbl.c_str())));
                if (idx >= 0) SendMessageW(self->cmbChar_, CB_SETITEMDATA, idx, c.charPropId);
                if (!onlineName.empty() && _wcsicmp(c.charName.c_str(), onlineName.c_str()) == 0) {
                    matchedOnlineIdx = static_cast<int>(i);
                }
            }
            if (!g_shop.characters.empty()) {
                int sel = (matchedOnlineIdx >= 0)
                    ? matchedOnlineIdx
                    : ((prevSel >= 0 && prevSel < static_cast<int>(g_shop.characters.size())) ? prevSel : 0);
                SendMessageW(self->cmbChar_, CB_SETCURSEL, sel, 0);
            }
        }
        self->LayoutControls();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace nage
