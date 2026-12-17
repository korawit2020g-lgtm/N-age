#include "shop_ui.h"
#include "game_api.h"
#include <winhttp.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <atomic>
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
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")

namespace nage {

namespace {

constexpr UINT WM_SHOP_DATA_READY = WM_APP + 0x61;

constexpr int SHOP_W = 584;
constexpr int SHOP_H = 524;
constexpr int SHOP_BTN_W = 96;
constexpr int SHOP_BTN_H = 30;
constexpr int INV_TAB_W  = 24;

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
    ID_SHOP_EDT_LOGIN = 2101,
    ID_SHOP_EDT_PASS  = 2102,
    ID_SHOP_BTN_LOGIN = 2103,
    ID_SHOP_BTN_CANCEL = 2104,
    ID_SHOP_CMB_CHAR  = 2105,
};

struct ShopBundleEntry {
    int itemId = 0;
    int count = 1;
    std::wstring label;
};

struct ShopMallItem {
    int mallId = 0;
    std::string category;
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

struct ShopSharedState {
    std::mutex mtx;
    std::wstring scheme = L"https";
    std::wstring host = L"192.168.1.13";
    INTERNET_PORT port = 8443;

    bool loading = false;
    std::wstring statusText = L"กำลังโหลดรายการสินค้า...";
    bool statusIsError = false;

    std::string sessionToken;
    std::wstring loginId;
    int pointsBalance = 0;
    int totalTopupBaht = 0;

    std::vector<ShopMallItem> catalog;
    std::vector<ShopCharEntry> characters;
    std::vector<ShopInboxEntry> inbox;

    std::unordered_map<int, std::unique_ptr<Gdiplus::Bitmap>> iconBitmaps;
    std::set<int> iconRequested;
    std::atomic<bool> shuttingDown{ false };
};

ShopSharedState g_shop;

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
    int getInt(const std::string& k, int def = 0) const {
        const JVal* v = get(k);
        return (v && v->type == Number) ? static_cast<int>(v->i64) : def;
    }
    long long getI64(const std::string& k, long long def = 0) const {
        const JVal* v = get(k);
        return (v && v->type == Number) ? v->i64 : def;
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
        if (!ParseVal(out)) return false;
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

    bool ParseVal(JVal& out) {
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
                if (!ParseVal(val)) return false;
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
                if (!ParseVal(val)) return false;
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

// --- WinHTTP helper ---
struct HttpResp {
    DWORD status = 0;
    std::vector<uint8_t> body;
    std::wstring err;
};

HttpResp HttpRequest(const wchar_t* method, const std::wstring& path, const std::string& jsonBody, const std::string& shopToken) {
    HttpResp res;
    std::wstring scheme, host;
    INTERNET_PORT port = 8443;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        scheme = g_shop.scheme;
        host = g_shop.host;
        port = g_shop.port;
    }

    HINTERNET hSess = WinHttpOpen(L"Nage9-InGameShop/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) { res.err = L"เปิด WinHTTP ไม่สำเร็จ"; return res; }
    WinHttpSetTimeouts(hSess, 5000, 6000, 8000, 10000);

    HINTERNET hConn = WinHttpConnect(hSess, host.c_str(), port, 0);
    if (!hConn) {
        WinHttpCloseHandle(hSess);
        res.err = L"เชื่อมต่อเซิร์ฟเวอร์ร้านค้าไม่ได้";
        return res;
    }

    bool isHttps = (_wcsicmp(scheme.c_str(), L"https") == 0);
    HINTERNET hReq = WinHttpOpenRequest(hConn, method, path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, isHttps ? WINHTTP_FLAG_SECURE : 0);
    if (!hReq) {
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        res.err = L"สร้างคำขอร้านค้าไม่ได้";
        return res;
    }

    if (isHttps) {
        // Allow local LAN self-signed cert on private server host
        DWORD secFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                         SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(hReq, WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));
    }

    std::wstring hdrs;
    if (!jsonBody.empty()) hdrs += L"Content-Type: application/json; charset=utf-8\r\n";
    if (!shopToken.empty()) hdrs += L"X-Shop-Token: " + Utf8ToWide(shopToken) + L"\r\n";

    BOOL ok = WinHttpSendRequest(
        hReq,
        hdrs.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdrs.c_str(),
        hdrs.empty() ? 0 : static_cast<DWORD>(hdrs.size()),
        jsonBody.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(jsonBody.data()),
        static_cast<DWORD>(jsonBody.size()),
        static_cast<DWORD>(jsonBody.size()),
        0);

    if (ok && WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD st = 0, stSz = sizeof(st);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &st, &stSz, WINHTTP_NO_HEADER_INDEX);
        res.status = st;

        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
            if (res.body.size() + avail > 2 * 1024 * 1024) break; // cap 2MB
            size_t oldSz = res.body.size();
            res.body.resize(oldSz + avail);
            DWORD read = 0;
            if (!WinHttpReadData(hReq, res.body.data() + oldSz, avail, &read) || read == 0) {
                res.body.resize(oldSz);
                break;
            }
            res.body.resize(oldSz + read);
        }
    } else {
        res.err = L"ไม่สามารถติดต่อเซิร์ฟเวอร์ร้านค้า (ตรวจสอบว่าเปิดเว็บเซิร์ฟเวอร์แล้ว)";
    }

    WinHttpCloseHandle(hReq);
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

const wchar_t* kCatLabels[7] = { L"ทั้งหมด", L"แฟชั่นเซ็ต", L"ประดับ/หมวก", L"พาหนะ", L"ช่วยเล่น", L"ของแรร์", L"กล่องรับของ" };
const char*    kCatKeys[7]   = { "all", "fashion_set", "fashion_head", "vehicle", "utility", "rare", "inbox" };

RECT GetTabRect(int idx) {
    int x0 = 14;
    int totalW = SHOP_W - 28;
    int w = totalW / 7;
    int x = x0 + idx * w;
    int r = (idx == 6) ? (SHOP_W - 14) : (x + w - 2);
    return { x, 72, r, 96 };
}

RECT GetContentArea() {
    return { 14, 100, SHOP_W - 14, SHOP_H - 36 };
}

RECT GetHeaderRefreshRect() { return { SHOP_W - 188, 37, SHOP_W - 122, 62 }; }
RECT GetHeaderAuthRect()    { return { SHOP_W - 116, 37, SHOP_W - 18, 62 }; }
RECT GetCloseBtnRect()      { return { SHOP_W - 36, 9, SHOP_W - 14, 27 }; }
RECT GetInboxPullBtnRect()  { return { SHOP_W - 188, 106, SHOP_W - 22, 134 }; }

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

void ParsePlayerStateInto(const JVal& st) {
    g_shop.loginId = Utf8ToWide(st.getStr("loginId"));
    g_shop.pointsBalance = st.getInt("pointsBalance", 0);
    g_shop.totalTopupBaht = st.getInt("totalTopupBaht", 0);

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
    initialized_ = true;
    return true;
}

void ShopUI::Shutdown() {
    if (!initialized_) return;
    g_shop.shuttingDown.store(true);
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
    // Auto-read host/url from Nage9-Launcher.json in the game folder so any domain/IP change works automatically
    std::string cfgPath = GetGameDir() + "Nage9-Launcher.json";
    std::ifstream f(cfgPath, std::ios::binary);
    if (!f.is_open()) return;
    std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    JVal root;
    JsonParser p(raw);
    if (!p.Parse(root) || root.type != JVal::Object) return;

    std::string url = root.getStr("MemberUrl");
    if (url.empty()) url = root.getStr("RegisterUrl");
    if (url.empty()) url = root.getStr("WebBaseUrl");
    if (url.empty()) {
        std::string host = root.getStr("Host");
        if (!host.empty()) url = "https://" + host + ":8443";
    }
    if (url.empty()) return;

    std::wstring wurl = Utf8ToWide(url);
    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t sch[16] = {}, hst[128] = {};
    uc.lpszScheme = sch; uc.dwSchemeLength = 16;
    uc.lpszHostName = hst; uc.dwHostNameLength = 128;
    if (WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc) && hst[0] != 0) {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.scheme = sch[0] ? sch : L"https";
        g_shop.host = hst;
        g_shop.port = uc.nPort ? uc.nPort : (g_shop.scheme == L"https" ? 443 : 80);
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
        RECT gr = {};
        GetWindowRect(gameHwnd_, &gr);
        px = gr.left + ((gr.right - gr.left) - SHOP_W) / 2;
        py = gr.top + ((gr.bottom - gr.top) - SHOP_H) / 2;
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
        L"N-Age Shop Button",
        WS_POPUP,
        0, 0, SHOP_BTN_W, SHOP_BTN_H,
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
    RECT cli = {};
    GetClientRect(gameHwnd_, &cli);
    POINT tl = { 0, 0 };
    ClientToScreen(gameHwnd_, &tl);
    int cliW = cli.right - cli.left;
    int cliH = cli.bottom - cli.top;
    if (cliW < 200 || cliH < 150) return;

    int ox = btnHasCustomOffset_ ? btnOffsetX_ : (cliW - SHOP_BTN_W - 10);
    int oy = btnHasCustomOffset_ ? btnOffsetY_ : 92; // Cleanly right below BOT HUD (56+32+4)
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;
    if (ox > cliW - SHOP_BTN_W) ox = cliW - SHOP_BTN_W;
    if (oy > cliH - SHOP_BTN_H) oy = cliH - SHOP_BTN_H;

    SetWindowPos(shopBtnHwnd_, HWND_TOP, tl.x + ox, tl.y + oy, SHOP_BTN_W, SHOP_BTN_H, SWP_NOACTIVATE);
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
    FillVertGrad(hdc, rc, COL_FRAME_TOP, COL_FRAME_BOT);
    RECT bevel = { 1, 1, rc.right - 1, rc.bottom - 1 };
    Draw3DBevel(hdc, bevel, COL_FRAME_HI, COL_FRAME_SHAD);
    DrawBorderRect(hdc, rc, COL_FRAME_OUTER);

    DrawRivet(hdc, 4, 4);
    DrawRivet(hdc, rc.right - 5, 4);
    DrawRivet(hdc, 4, rc.bottom - 5);
    DrawRivet(hdc, rc.right - 5, rc.bottom - 5);

    RECT inner = { 8, 4, rc.right - 8, rc.bottom - 4 };
    DrawButton(hdc, inner, L"★ SHOP", fontBold_,
        (btnHover_ || visible_) ? RGB(236, 174, 62) : COL_BTN_GOLD_T,
        (btnHover_ || visible_) ? RGB(166, 108, 24) : COL_BTN_GOLD_B,
        (btnHover_ || visible_) ? COL_FRAME_HI : COL_BORDER_GOLD,
        RGB(255, 250, 232), visible_);
}

void ShopUI::PaintInvTab(HDC hdc, const RECT& rc) {
    // Vertical N-Age tab matching the left spine of the Inventory ('I') window
    bool active = (visible_ && activeCat_ == 6);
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
        if (!self->btnHover_) {
            self->btnHover_ = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->btnHover_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        self->SyncCursorVisibility();
        return 0;
    case WM_LBUTTONDOWN:
        self->Toggle();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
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
        192, 224, 210, 24, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_LOGIN)), hi, nullptr);
    edtPass_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_PASSWORD | ES_AUTOHSCROLL,
        192, 268, 210, 24, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_EDT_PASS)), hi, nullptr);
    btnDoLogin_ = CreateWindowExW(0, L"BUTTON", L"เข้าสู่ระบบร้านค้า", WS_CHILD | BS_PUSHBUTTON,
        192, 306, 126, 28, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_LOGIN)), hi, nullptr);
    btnCancelLogin_ = CreateWindowExW(0, L"BUTTON", L"ยกเลิก", WS_CHILD | BS_PUSHBUTTON,
        326, 306, 76, 28, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_BTN_CANCEL)), hi, nullptr);

    cmbChar_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
        122, 108, 250, 180, shopHwnd_, reinterpret_cast<HMENU>(static_cast<uintptr_t>(ID_SHOP_CMB_CHAR)), hi, nullptr);

    for (HWND h : { edtLogin_, edtPass_, btnDoLogin_, btnCancelLogin_, cmbChar_ }) {
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(fontMain_), TRUE);
    }
}

void ShopUI::ShowLoginOverlay(bool show) {
    loginOverlayOpen_ = show;
    int cmd = show ? SW_SHOW : SW_HIDE;
    if (edtLogin_) ShowWindow(edtLogin_, cmd);
    if (edtPass_) {
        if (show) SetWindowTextW(edtPass_, L"");
        ShowWindow(edtPass_, cmd);
    }
    if (btnDoLogin_) ShowWindow(btnDoLogin_, cmd);
    if (btnCancelLogin_) ShowWindow(btnCancelLogin_, cmd);
    if (show && cmbChar_) ShowWindow(cmbChar_, SW_HIDE);
    else LayoutControls();
    if (show && edtLogin_) SetFocus(edtLogin_);
    InvalidateRect(shopHwnd_, nullptr, FALSE);
}

void ShopUI::LayoutControls() {
    if (!cmbChar_) return;
    bool showCharBox = (!loginOverlayOpen_ && activeCat_ == 6);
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
    activeCat_ = 6;
    scrollY_ = 0;
    pendingBuyMallId_ = 0;
    SetVisible(true);
    LayoutControls();
    InvalidateRect(shopHwnd_, nullptr, FALSE);
    if (invTabHwnd_) InvalidateRect(invTabHwnd_, nullptr, FALSE);
}

void ShopUI::SetVisible(bool show) {
    if (!shopHwnd_) return;
    visible_ = show;
    if (show) {
        ShowWindow(shopHwnd_, SW_SHOWNOACTIVATE);
        SetWindowPos(shopHwnd_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        StartFetchCatalog();
        {
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            if (!g_shop.sessionToken.empty()) {
                // refresh points & inbox too
            }
        }
        bool hasTok = false;
        { std::lock_guard<std::mutex> lk(g_shop.mtx); hasTok = !g_shop.sessionToken.empty(); }
        if (hasTok) StartFetchMe();
        LayoutControls();
        InvalidateRect(shopHwnd_, nullptr, FALSE);
    } else {
        ShowLoginOverlay(false);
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

    int sentDelta = 0, fullDelta = 0, rem = 0;
    if (ProcessPendingMileageClaims(sentDelta, fullDelta, rem)) {
        bool changedStatus = false;
        if (sentDelta > 0) {
            mileageClaimSentTotal_ += sentDelta;
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            if (rem == 0) {
                g_shop.statusText = L"รับไอเท็มเข้ากระเป๋าเรียบร้อยแล้ว (" + std::to_wstring(mileageClaimSentTotal_) + L" ชิ้น) เปิดช่อง I ดูได้เลย!";
                mileageClaimSentTotal_ = 0;
            } else {
                g_shop.statusText = L"กำลังรับไอเท็มเข้ากระเป๋า... (" + std::to_wstring(mileageClaimSentTotal_) + L" ชิ้น, เหลือ " + std::to_wstring(rem) + L")";
            }
            g_shop.statusIsError = false;
            changedStatus = true;
        } else if (fullDelta > 0) {
            mileageClaimSentTotal_ = 0;
            std::lock_guard<std::mutex> lk(g_shop.mtx);
            g_shop.statusText = L"กระเป๋า/ช่องกล่องเต็ม! เคลียร์ช่องว่างแล้วกด 'ดึงของค้างเข้าตัว' (ยังค้าง " + std::to_wstring(fullDelta) + L" ชิ้น)";
            g_shop.statusIsError = true;
            changedStatus = true;
        }
        if (changedStatus && shopHwnd_ && IsWindow(shopHwnd_)) {
            InvalidateRect(shopHwnd_, nullptr, FALSE);
        }
    }

    if (visible_ && gameHwnd_ && IsIconic(gameHwnd_)) {
        ShowWindow(shopHwnd_, SW_HIDE);
    } else if (visible_ && shopHwnd_ && !IsWindowVisible(shopHwnd_) && gameHwnd_ && !IsIconic(gameHwnd_)) {
        ShowWindow(shopHwnd_, SW_SHOWNOACTIVATE);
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
                    g_shop.catalog.clear();
                    if (const JVal* arr = root.get("items"); arr && arr->type == JVal::Array) {
                        for (const auto& it : arr->arr) {
                            ShopMallItem m;
                            m.mallId = it.getInt("mallId", 0);
                            m.category = it.getStr("category", "utility");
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

void ShopUI::RequestIconAsync(int itemId) {
    if (itemId <= 0 || g_shop.shuttingDown.load()) return;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (g_shop.iconBitmaps.count(itemId) || g_shop.iconRequested.count(itemId)) return;
        g_shop.iconRequested.insert(itemId);
    }
    HWND target = shopHwnd_;
    std::thread([itemId, target]() {
        HttpResp r = HttpRequest(L"GET", L"/api/item-icon/" + std::to_wstring(itemId), "", "");
        if (g_shop.shuttingDown.load()) return;
        if (r.status == 200 && r.body.size() > 16) {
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
                            // Clone to memory-backed bitmap independent of stream
                            std::unique_ptr<Gdiplus::Bitmap> copy(bmp->Clone(0, 0, bmp->GetWidth(), bmp->GetHeight(), PixelFormat32bppPARGB));
                            if (copy && copy->GetLastStatus() == Gdiplus::Ok) {
                                std::lock_guard<std::mutex> lk(g_shop.mtx);
                                g_shop.iconBitmaps[itemId] = std::move(copy);
                                PostShopRefresh(target);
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
    }).detach();
}

void ShopUI::StartLogin(const std::wstring& loginId, const std::wstring& password) {
    HWND target = shopHwnd_;
    std::string body = "{\"login\":\"" + JsonEscape(WideToUtf8(loginId)) + "\",\"password\":\"" + JsonEscape(WideToUtf8(password)) + "\"}";
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.loading = true;
        g_shop.statusText = L"กำลังเข้าสู่ระบบร้านค้า...";
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);

    std::thread([body, target]() {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/login", body, "");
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
                g_shop.sessionToken = root.getStr("token");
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
        for (int iid : inbIcons) GetShopUI().RequestIconAsync(iid);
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

    std::thread([tok, target]() {
        HttpResp r = HttpRequest(L"GET", L"/api/ingame-shop/me", "", tok);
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
                g_shop.sessionToken.clear();
                g_shop.loginId.clear();
                g_shop.statusText = L"เซสชันหมดอายุ กรุณาเข้าสู่ระบบร้านค้าใหม่";
                g_shop.statusIsError = true;
            }
        }
        PostShopRefresh(target);
        for (int iid : inbIcons) GetShopUI().RequestIconAsync(iid);
    }).detach();
}

void ShopUI::StartBuy(int mallId, int quantity) {
    HWND target = shopHwnd_;
    std::string tok;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        g_shop.loading = true;
        g_shop.statusText = L"กำลังดำเนินการสั่งซื้อ...";
        g_shop.statusIsError = false;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::string body = "{\"mallId\":" + std::to_string(mallId) + ",\"quantity\":" + std::to_string(quantity) + "}";

    std::thread([tok, body, target]() {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/buy", body, tok);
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
        if (ok) {
            GetShopUI().StartFetchCatalog();
            GetShopUI().StartFetchMe();
        }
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

    std::thread([tok, body, target, activeCharName]() {
        HttpResp r = HttpRequest(L"POST", L"/api/ingame-shop/deliver", body, tok);
        std::vector<MileageClaimItem> claimsToRun;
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
                        claimsToRun = std::move(rows);
                        g_shop.statusText = L"กำลังดึงไอเท็ม " + std::to_wstring(claimsToRun.size()) + L" ชิ้นเข้ากระเป๋าทันที...";
                    } else {
                        g_shop.statusText = L"ส่งเข้ากล่องรับของ " + targetChar + L" แล้ว! สลับตัวนั้นแล้วกด 'ดึงของค้างเข้าตัว'";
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
        if (!claimsToRun.empty()) {
            QueueMileageClaims(claimsToRun);
        }
        PostShopRefresh(target);
        GetShopUI().StartFetchMe();
    }).detach();
}

void ShopUI::StartPullPendingMileage(int charPropId) {
    HWND target = shopHwnd_;
    std::string tok;
    if (!IsInWorld()) {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.statusText = L"กรุณาเข้าตัวละครในเกมก่อนกดดึงของค้างเข้าตัว";
        g_shop.statusIsError = true;
        InvalidateRect(target, nullptr, FALSE);
        return;
    }
    std::wstring activeCharName = AnsiToWideCP874(ReadPlayerState().name);
    int matchedCharId = charPropId;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        tok = g_shop.sessionToken;
        for (const auto& c : g_shop.characters) {
            if (!activeCharName.empty() && _wcsicmp(c.charName.c_str(), activeCharName.c_str()) == 0) {
                matchedCharId = c.charPropId;
                break;
            }
        }
        g_shop.loading = true;
        g_shop.statusText = L"กำลังตรวจสอบของค้างรับในกล่องออนไลน์...";
        g_shop.statusIsError = false;
    }
    if (tok.empty() || matchedCharId <= 0) {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        g_shop.loading = false;
        g_shop.statusText = L"กรุณาเข้าสู่ระบบร้านค้าก่อน";
        g_shop.statusIsError = true;
        InvalidateRect(target, nullptr, FALSE);
        return;
    }
    InvalidateRect(target, nullptr, FALSE);
    std::wstring path = L"/api/ingame-shop/pending-mileage?charPropId=" + std::to_wstring(matchedCharId);

    std::thread([tok, path, target]() {
        HttpResp r = HttpRequest(L"GET", path, "", tok);
        std::vector<MileageClaimItem> claimsToRun;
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
                claimsToRun = ParseMileageRows(root.get("rows"));
                if (claimsToRun.empty()) {
                    g_shop.statusText = L"ไม่มีไอเท็มค้างรับในกล่องออนไลน์ของตัวละครนี้";
                } else {
                    g_shop.statusText = L"พบของค้าง " + std::to_wstring(claimsToRun.size()) + L" ชิ้น กำลังดึงเข้ากระเป๋าทันที...";
                }
                g_shop.statusIsError = false;
            } else {
                std::wstring msg = parsed ? Utf8ToWide(root.getStr("error")) : L"ตรวจสอบของค้างไม่สำเร็จ";
                g_shop.statusText = msg.empty() ? L"ตรวจสอบของค้างไม่สำเร็จ" : msg;
                g_shop.statusIsError = true;
            }
        }
        if (!claimsToRun.empty()) {
            QueueMileageClaims(claimsToRun);
        }
        PostShopRefresh(target);
    }).detach();
}

int ShopUI::GetMaxScroll() const {
    std::lock_guard<std::mutex> lk(g_shop.mtx);
    RECT area = GetContentArea();
    int viewH = area.bottom - area.top;
    if (activeCat_ == 6) {
        int contentH = 40 + static_cast<int>(g_shop.inbox.size()) * 60;
        return std::max(0, contentH - viewH);
    }
    int count = 0;
    const char* want = kCatKeys[activeCat_];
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

    std::wstring loginIdCopy, statusCopy;
    int ptsCopy = 0;
    bool isLoggedIn = false, statusErr = false;
    std::vector<ShopMallItem> filtered;
    std::vector<ShopInboxEntry> inboxCopy;
    {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        loginIdCopy = g_shop.loginId;
        ptsCopy = g_shop.pointsBalance;
        isLoggedIn = !g_shop.sessionToken.empty();
        statusCopy = g_shop.statusText;
        statusErr = g_shop.statusIsError;
        const char* want = kCatKeys[activeCat_];
        for (const auto& m : g_shop.catalog) {
            if (activeCat_ == 0 || m.category == want) filtered.push_back(m);
        }
        inboxCopy = g_shop.inbox;
    }

    RECT accTextRc = { 22, 36, SHOP_W - 196, 63 };
    oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
    if (isLoggedIn) {
        SetTextColor(mem, COL_TEXT_GOLD);
        std::wstring line = L"ไอดี: " + loginIdCopy + L"   |   พ้อยต์คงเหลือ: " + FormatNumber(ptsCopy) + L" Pt";
        DrawTextW(mem, line.c_str(), -1, &accTextRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else {
        SetTextColor(mem, COL_TEXT_MUTED);
        DrawTextW(mem, L"ยังไม่ได้เข้าสู่ระบบ • กดเข้าสู่ระบบเพื่อซื้อสินค้า", -1, &accTextRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    SelectObject(mem, oldF);

    DrawButton(mem, GetHeaderRefreshRect(), L"รีเฟรช", fontSmall_,
        hoverHeaderBtn_ == 1 ? RGB(154, 142, 92) : COL_BTN_OLIVE_T,
        hoverHeaderBtn_ == 1 ? RGB(104, 96, 60) : COL_BTN_OLIVE_B,
        COL_BORDER_GOLD, COL_TEXT_MAIN);
    DrawButton(mem, GetHeaderAuthRect(), isLoggedIn ? L"เปลี่ยนไอดี" : L"เข้าสู่ระบบ", fontBold_,
        isLoggedIn ? COL_BTN_OLIVE_T : COL_BTN_GOLD_T,
        isLoggedIn ? COL_BTN_OLIVE_B : COL_BTN_GOLD_B,
        COL_BORDER_GOLD, COL_TEXT_MAIN);

    // 4. Category Tabs
    for (int i = 0; i < 7; ++i) {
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
        RECT box = { 120, 172, SHOP_W - 120, 360 };
        FillVertGrad(mem, box, COL_BG_CARD, COL_BG_DEEP);
        Draw3DBevel(mem, box, COL_BORDER_GOLD, COL_BORDER_DARK);
        DrawBorderRect(mem, box, COL_FRAME_OUTER);

        oldF = static_cast<HFONT>(SelectObject(mem, fontTitle_));
        SetTextColor(mem, COL_TEXT_GOLD);
        RECT hRc = { box.left + 16, box.top + 12, box.right - 16, box.top + 36 };
        DrawTextW(mem, L"เข้าสู่ระบบร้านค้าพ้อยต์ (ใช้ไอดีเกม N-Age)", -1, &hRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(mem, fontMain_);
        SetTextColor(mem, COL_TEXT_MAIN);
        RECT l1 = { box.left + 18, 224, 186, 248 };
        DrawTextW(mem, L"ไอดีเกม:", -1, &l1, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        RECT l2 = { box.left + 18, 268, 186, 292 };
        DrawTextW(mem, L"รหัสผ่าน:", -1, &l2, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, oldF);
    } else {
        // Clip inside content well; keep Gdiplus::Graphics inside inner scope so it releases HDC before unclipping
        HRGN clip = CreateRectRgn(area.left + 2, area.top + 2, area.right - 2, area.bottom - 2);
        SelectClipRgn(mem, clip);
        {
        Gdiplus::Graphics gfx(mem);
        gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);

        if (activeCat_ == 6) {
            // Inbox Tab
            oldF = static_cast<HFONT>(SelectObject(mem, fontBold_));
            SetTextColor(mem, COL_TEXT_GOLD);
            RECT chLbl = { area.left + 10, area.top + 8, 120, area.top + 32 };
            DrawTextW(mem, L"รับเข้าตัว:", -1, &chLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);

            DrawButton(mem, GetInboxPullBtnRect(), L"ดึงของค้างเข้าตัว", fontSmall_,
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

                    SelectObject(mem, fontBold_);
                    SetTextColor(mem, COL_TEXT_GOLD);
                    RECT prRc = { titleLeft, y + 73, x + colW - 82, y + 92 };
                    std::wstring prStr = FormatNumber(m.pricePoints) + L" Pt";
                    DrawTextW(mem, prStr.c_str(), -1, &prRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(mem, oldF);

                    // Buy Button
                    RECT buyRc = { x + colW - 76, y + 63, x + colW - 8, y + 90 };
                    if (soldOut) {
                        DrawButton(mem, buyRc, L"หมด", fontSmall_, RGB(70, 62, 54), RGB(48, 42, 36), COL_BORDER_DIM, COL_TEXT_MUTED);
                    } else {
                        bool isConfirming = (pendingBuyMallId_ == m.mallId);
                        DrawButton(mem, buyRc, isConfirming ? L"ยืนยัน?" : L"ซื้อเลย", fontBold_,
                            isConfirming ? COL_BTN_GREEN_T : (hoverBtnIdx_ == static_cast<int>(i) ? RGB(236, 174, 62) : COL_BTN_GOLD_T),
                            isConfirming ? COL_BTN_GREEN_B : (hoverBtnIdx_ == static_cast<int>(i) ? RGB(166, 108, 24) : COL_BTN_GOLD_B),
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
    RECT hintRc = { rc.right - 184, rc.bottom - 29, rc.right - 20, rc.bottom - 9 };
    DrawTextW(mem, L"เลื่อนลูกกลิ้งเพื่อดูเพิ่ม • F10", -1, &hintRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, oldF);

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void ShopUI::HandleMouseMove(int x, int y) {
    POINT pt = { x, y };
    int newHdr = 0;
    if (PtInRect(&GetHeaderRefreshRect(), pt)) newHdr = 1;
    else if (PtInRect(&GetHeaderAuthRect(), pt)) newHdr = 2;
    else if (PtInRect(&GetCloseBtnRect(), pt)) newHdr = 3;

    int newTab = -1;
    for (int i = 0; i < 7; ++i) {
        RECT tr = GetTabRect(i);
        if (PtInRect(&tr, pt)) { newTab = i; break; }
    }

    int newBtn = -1;
    bool newPull = false;
    RECT area = GetContentArea();
    if (!loginOverlayOpen_ && PtInRect(&area, pt)) {
        std::lock_guard<std::mutex> lk(g_shop.mtx);
        if (activeCat_ == 6) {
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
        } else {
            const char* want = kCatKeys[activeCat_];
            int idx = 0;
            for (const auto& m : g_shop.catalog) {
                if (activeCat_ != 0 && m.category != want) continue;
                int col = idx % 2, row = idx / 2;
                int cx = area.left + 8 + col * 274;
                int cy = area.top + 8 + row * 106 - scrollY_;
                RECT card = { cx, cy, cx + 266, cy + 98 };
                if (PtInRect(&card, pt)) { newBtn = idx; break; }
                ++idx;
            }
        }
    }

    if (newHdr != hoverHeaderBtn_ || newTab != hoverTabIdx_ || newBtn != hoverBtnIdx_ || newPull != hoverPullBtn_) {
        hoverHeaderBtn_ = newHdr;
        hoverTabIdx_ = newTab;
        hoverBtnIdx_ = newBtn;
        hoverPullBtn_ = newPull;
        InvalidateRect(shopHwnd_, nullptr, FALSE);
    }
}

void ShopUI::HandleClick(int x, int y) {
    POINT pt = { x, y };
    if (PtInRect(&GetCloseBtnRect(), pt)) {
        SetVisible(false);
        return;
    }
    if (PtInRect(&GetHeaderRefreshRect(), pt)) {
        pendingBuyMallId_ = 0;
        StartFetchCatalog();
        StartFetchMe();
        return;
    }
    if (PtInRect(&GetHeaderAuthRect(), pt)) {
        pendingBuyMallId_ = 0;
        ShowLoginOverlay(!loginOverlayOpen_);
        return;
    }

    for (int i = 0; i < 7; ++i) {
        RECT tr = GetTabRect(i);
        if (PtInRect(&tr, pt)) {
            if (activeCat_ != i) {
                activeCat_ = i;
                scrollY_ = 0;
                pendingBuyMallId_ = 0;
                if (loginOverlayOpen_) ShowLoginOverlay(false);
                LayoutControls();
                InvalidateRect(shopHwnd_, nullptr, FALSE);
            }
            return;
        }
    }

    if (loginOverlayOpen_) return;
    RECT area = GetContentArea();
    if (!PtInRect(&area, pt)) {
        pendingBuyMallId_ = 0;
        return;
    }

    if (activeCat_ == 6) {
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

    // Click Buy button on a product card (2-click inline confirmation: "ซื้อเลย" -> "ยืนยัน?")
    int clickedMallId = 0;
    bool soldOut = false;
    bool loggedIn = false;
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
            RECT buyRc = { cx + 266 - 76, cy + 63, cx + 266 - 8, cy + 90 };
            if (PtInRect(&buyRc, pt)) {
                clickedMallId = m.mallId;
                soldOut = (m.stockLimit > 0 && m.remaining <= 0);
                itemTitle = m.title;
                itemPrice = m.pricePoints;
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
        if (pendingBuyMallId_ == clickedMallId) {
            pendingBuyMallId_ = 0;
            StartBuy(clickedMallId, 1);
        } else {
            pendingBuyMallId_ = clickedMallId;
            {
                std::lock_guard<std::mutex> lk(g_shop.mtx);
                g_shop.statusText = L"กด 'ยืนยัน?' อีกครั้งเพื่อซื้อ \"" + itemTitle + L"\" (" + FormatNumber(itemPrice) + L" Pt)";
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
            : LoadCursorW(nullptr, (self->hoverHeaderBtn_ || self->hoverTabIdx_ >= 0 || self->hoverBtnIdx_ >= 0 || self->hoverPullBtn_) ? IDC_HAND : IDC_ARROW);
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
            return 0;
        }
        if (id == ID_SHOP_BTN_CANCEL) {
            self->ShowLoginOverlay(false);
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
