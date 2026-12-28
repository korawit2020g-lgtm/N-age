#include "client_i18n.h"
#include "game_api.h"
#include <cstring>
#include <cctype>
#include <cstdio>
#include <vector>

namespace nage {

namespace {

constexpr uintptr_t kExeBase = 0x00400000;

volatile LONG g_clientLang = static_cast<LONG>(ClientLang::Th);
volatile LONG g_redirectedMask = 0;
char g_gameDir[MAX_PATH] = {};
bool g_gameDirReady = false;
thread_local bool t_inCreateFileHook = false;

struct IatSlot {
    void** slot = nullptr;
    void* original = nullptr;
    bool patched = false;
};

using FnCreateFileA          = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using FnCreateFontA          = HFONT(WINAPI*)(int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, LPCSTR);
using FnCreateFontIndirectA  = HFONT(WINAPI*)(const LOGFONTA*);
using FnTextOutA             = BOOL(WINAPI*)(HDC, int, int, LPCSTR, int);
using FnExtTextOutA          = BOOL(WINAPI*)(HDC, int, int, UINT, const RECT*, LPCSTR, UINT, const INT*);
using FnGetTextExtentPoint32A= BOOL(WINAPI*)(HDC, LPCSTR, int, LPSIZE);
using FnDrawTextA            = int(WINAPI*)(HDC, LPCSTR, int, LPRECT, UINT);
using FnTabbedTextOutA       = LONG(WINAPI*)(HDC, int, int, LPCSTR, int, int, const INT*, int);

IatSlot g_slotCreateFileA;
IatSlot g_slotCreateFontA;
IatSlot g_slotCreateFontIndirectA;
IatSlot g_slotTextOutA;
IatSlot g_slotExtTextOutA;
IatSlot g_slotGetTextExtent32A;
IatSlot g_slotDrawTextA;
IatSlot g_slotTabbedTextOutA;

const char* const kLocalizedMsgFiles[] = {
    "MSGFILE.msg",
    "message.msg",
    "LoadingTip.msg",
    "npcsp.msg",
    "npn.msg",
    "chatact.msg"
};

bool HasNonAsciiBytes(const char* s, int len) {
    if (!s || len <= 0) return false;
    for (int i = 0; i < len; ++i) {
        if (static_cast<unsigned char>(s[i]) >= 0x80) return true;
    }
    return false;
}

bool StrIEqAscii(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        unsigned char ca = static_cast<unsigned char>(*a++);
        unsigned char cb = static_cast<unsigned char>(*b++);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + 32);
        if (ca != cb) return false;
    }
    return (*a == '\0' && *b == '\0');
}

void EnsureGameDir() {
    if (g_gameDirReady) return;
    DWORD len = GetModuleFileNameA(nullptr, g_gameDir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        g_gameDir[0] = '\0';
        return;
    }
    char* slash = std::strrchr(g_gameDir, '\\');
    if (!slash) {
        g_gameDir[0] = '\0';
        return;
    }
    *(slash + 1) = '\0';
    g_gameDirReady = true;
}

ClientLang ParseLangValue(const char* val) {
    if (!val) return ClientLang::Th;
    while (*val == ' ' || *val == '\t') ++val;
    char buf[16] = {};
    int n = 0;
    while (val[n] && val[n] != ' ' && val[n] != '\t' && val[n] != '\r' && val[n] != '\n' && n < 15) {
        char c = val[n];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        buf[n++] = c;
    }
    buf[n] = '\0';
    if (std::strcmp(buf, "en") == 0 || std::strcmp(buf, "eng") == 0 || std::strcmp(buf, "english") == 0) {
        return ClientLang::En;
    }
    if (std::strcmp(buf, "zh") == 0 || std::strcmp(buf, "cn") == 0 || std::strcmp(buf, "zh-cn") == 0 || std::strcmp(buf, "chinese") == 0) {
        return ClientLang::Zh;
    }
    return ClientLang::Th;
}

// Raw CreateFileA+ReadFile INI reader safe inside DllMain (zero heap allocations, zero loader lock risk).
ClientLang ReadLangFromIniRaw() {
    EnsureGameDir();
    if (!g_gameDirReady) return ClientLang::Th;

    char iniPath[MAX_PATH] = {};
    if (std::strlen(g_gameDir) + 12 >= MAX_PATH) return ClientLang::Th;
    std::strcpy(iniPath, g_gameDir);
    std::strcat(iniPath, "nage.ini");

    HANDLE h = CreateFileA(iniPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return ClientLang::Th;

    char buf[2048] = {};
    DWORD read = 0;
    BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &read, nullptr);
    CloseHandle(h);
    if (!ok || read == 0) return ClientLang::Th;
    buf[read] = '\0';

    bool inNage = false;
    const char* p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p) break;
        const char* lineStart = p;
        while (*p && *p != '\r' && *p != '\n') ++p;
        size_t len = static_cast<size_t>(p - lineStart);
        if (len >= 3 && lineStart[0] == '[') {
            inNage = (len >= 6 &&
                      (lineStart[1] == 'n' || lineStart[1] == 'N') &&
                      (lineStart[2] == 'a' || lineStart[2] == 'A') &&
                      (lineStart[3] == 'g' || lineStart[3] == 'G') &&
                      (lineStart[4] == 'e' || lineStart[4] == 'E') &&
                      lineStart[5] == ']');
            continue;
        }
        if (!inNage || lineStart[0] == ';' || lineStart[0] == '#') continue;
        if (len > 9) {
            char key[16] = {};
            size_t eq = 0;
            while (eq < len && lineStart[eq] != '=') ++eq;
            if (eq > 0 && eq < len) {
                size_t kn = 0;
                for (size_t i = 0; i < eq && kn < 15; ++i) {
                    char c = lineStart[i];
                    if (c == ' ' || c == '\t') continue;
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
                    key[kn++] = c;
                }
                key[kn] = '\0';
                if (std::strcmp(key, "language") == 0) {
                    return ParseLangValue(lineStart + eq + 1);
                }
            }
        }
    }
    return ClientLang::Th;
}

bool IsHostNageClient() {
    __try {
        auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(kExeBase);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        if (dos->e_lfanew < 0x40 || dos->e_lfanew > 0x1000) return false;
        auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(kExeBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
        return nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void** FindIatSlot(const char* targetDll, const char* targetFunc, DWORD fallbackFtRva, uintptr_t fallbackSlotVa) {
    __try {
        auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(kExeBase);
        auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(kExeBase + dos->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (dir.VirtualAddress == 0 || dir.Size == 0) return nullptr;

        auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(kExeBase + dir.VirtualAddress);
        for (; desc->Name != 0; ++desc) {
            const char* dllName = reinterpret_cast<const char*>(kExeBase + desc->Name);
            if (!StrIEqAscii(dllName, targetDll)) continue;

            // Tier 1: OriginalFirstThunk present -> standard IMAGE_IMPORT_BY_NAME lookup.
            if (desc->OriginalFirstThunk != 0) {
                auto* ilt = reinterpret_cast<const IMAGE_THUNK_DATA32*>(kExeBase + desc->OriginalFirstThunk);
                auto* iat = reinterpret_cast<IMAGE_THUNK_DATA32*>(kExeBase + desc->FirstThunk);
                for (; ilt->u1.AddressOfData != 0; ++ilt, ++iat) {
                    if (IMAGE_SNAP_BY_ORDINAL32(ilt->u1.Ordinal)) continue;
                    auto* imp = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(kExeBase + ilt->u1.AddressOfData);
                    if (std::strcmp(reinterpret_cast<const char*>(imp->Name), targetFunc) == 0) {
                        return reinterpret_cast<void**>(&iat->u1.Function);
                    }
                }
                continue;
            }

            // Tier 2: OriginalFirstThunk == 0 -> match resolved runtime proc address in FirstThunk.
            HMODULE hMod = GetModuleHandleA(targetDll);
            FARPROC targetProc = hMod ? GetProcAddress(hMod, targetFunc) : nullptr;
            if (targetProc != nullptr) {
                auto* iat = reinterpret_cast<IMAGE_THUNK_DATA32*>(kExeBase + desc->FirstThunk);
                for (int idx = 0; idx < 512 && iat->u1.Function != 0; ++idx, ++iat) {
                    if (reinterpret_cast<void*>(iat->u1.Function) == reinterpret_cast<void*>(targetProc)) {
                        return reinterpret_cast<void**>(&iat->u1.Function);
                    }
                }
            }

            // Tier 3: Compat-shim fallback when OriginalFirstThunk == 0 and proc address didn't match directly.
            if (fallbackFtRva != 0 && desc->FirstThunk == fallbackFtRva &&
                fallbackSlotVa >= kExeBase + desc->FirstThunk) {
                auto* iat = reinterpret_cast<IMAGE_THUNK_DATA32*>(kExeBase + desc->FirstThunk);
                for (int idx = 0; idx < 512 && iat->u1.Function != 0; ++idx, ++iat) {
                    if (reinterpret_cast<uintptr_t>(&iat->u1.Function) == fallbackSlotVa) {
                        return reinterpret_cast<void**>(&iat->u1.Function);
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
    return nullptr;
}

void InstallIatHook(IatSlot& rec, const char* dll, const char* fn, void* hookFn, DWORD fallbackFtRva, uintptr_t fallbackSlotVa) {
    if (rec.patched) return;
    void** slot = FindIatSlot(dll, fn, fallbackFtRva, fallbackSlotVa);
    if (!slot) return;
    DWORD oldProt = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) return;
    rec.slot = slot;
    rec.original = *slot;
    *slot = hookFn;
    rec.patched = true;
    VirtualProtect(slot, sizeof(void*), oldProt, &oldProt);
}

void RestoreIatHook(IatSlot& rec) {
    if (!rec.patched || !rec.slot) return;
    DWORD oldProt = 0;
    if (VirtualProtect(rec.slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
        *rec.slot = rec.original;
        VirtualProtect(rec.slot, sizeof(void*), oldProt, &oldProt);
    }
    rec.patched = false;
    rec.slot = nullptr;
    rec.original = nullptr;
}

void ApplyFontFaceAndCharset(int height, DWORD& charset, const char*& faceOut, char faceBuf[LF_FACESIZE]) {
    ClientLang lang = GetClientLang();
    if (lang == ClientLang::Zh) {
        charset = GB2312_CHARSET;
        const char* want = (height != 0 && (height < 0 ? -height : height) <= 13) ? "SimSun" : "Microsoft YaHei";
        std::strncpy(faceBuf, want, LF_FACESIZE - 1);
        faceBuf[LF_FACESIZE - 1] = '\0';
        faceOut = faceBuf;
    } else if (lang == ClientLang::En) {
        charset = ANSI_CHARSET;
        std::strncpy(faceBuf, "Tahoma", LF_FACESIZE - 1);
        faceBuf[LF_FACESIZE - 1] = '\0';
        faceOut = faceBuf;
    } else {
        charset = THAI_CHARSET;
        std::strncpy(faceBuf, "Tahoma", LF_FACESIZE - 1);
        faceBuf[LF_FACESIZE - 1] = '\0';
        faceOut = faceBuf;
    }
}

HANDLE WINAPI HookedCreateFileA(
    LPCSTR lpFileName,
    DWORD dwDesiredAccess,
    DWORD dwShareMode,
    LPSECURITY_ATTRIBUTES lpSecurityAttributes,
    DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes,
    HANDLE hTemplateFile)
{
    auto orig = reinterpret_cast<FnCreateFileA>(g_slotCreateFileA.original);
    if (!orig) return INVALID_HANDLE_VALUE;

    const bool isReadOpen = ((dwDesiredAccess & GENERIC_WRITE) == 0) &&
                            (dwCreationDisposition == OPEN_EXISTING || dwCreationDisposition == OPEN_ALWAYS);

    if (!t_inCreateFileHook && isReadOpen && lpFileName && lpFileName[0] != '\0') {
        const char* base = lpFileName;
        for (const char* p = lpFileName; *p; ++p) {
            if (*p == '\\' || *p == '/') base = p + 1;
        }
        const char* matched = nullptr;
        int matchedIdx = -1;
        for (size_t i = 0; i < sizeof(kLocalizedMsgFiles) / sizeof(kLocalizedMsgFiles[0]); ++i) {
            if (StrIEqAscii(base, kLocalizedMsgFiles[i])) {
                matched = kLocalizedMsgFiles[i];
                matchedIdx = static_cast<int>(i);
                break;
            }
        }
        if (matched && matchedIdx >= 0) {
            EnsureGameDir();
            if (g_gameDirReady) {
                char altPath[MAX_PATH] = {};
                const char* code = GetClientLangCode();
                if (std::strlen(g_gameDir) + std::strlen("lang\\") + std::strlen(code) + 1 + std::strlen(matched) + 1 < MAX_PATH) {
                    std::strcpy(altPath, g_gameDir);
                    std::strcat(altPath, "lang\\");
                    std::strcat(altPath, code);
                    std::strcat(altPath, "\\");
                    std::strcat(altPath, matched);
                    t_inCreateFileHook = true;
                    HANDLE hAlt = orig(altPath, dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
                    t_inCreateFileHook = false;
                    if (hAlt != INVALID_HANDLE_VALUE) {
                        InterlockedOr(&g_redirectedMask, (1L << matchedIdx));
                        return hAlt;
                    }
                }
            }
        }
    }
    return orig(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

HFONT WINAPI HookedCreateFontA(
    int cHeight, int cWidth, int cEscapement, int cOrientation, int cWeight,
    DWORD bItalic, DWORD bUnderline, DWORD bStrikeOut, DWORD iCharSet,
    DWORD iOutPrecision, DWORD iClipPrecision, DWORD iQuality, DWORD iPitchAndFamily, LPCSTR pszFaceName)
{
    auto orig = reinterpret_cast<FnCreateFontA>(g_slotCreateFontA.original);
    if (!orig) return nullptr;
    DWORD cs = iCharSet;
    const char* face = pszFaceName;
    char buf[LF_FACESIZE] = {};
    ApplyFontFaceAndCharset(cHeight, cs, face, buf);
    return orig(cHeight, cWidth, cEscapement, cOrientation, cWeight, bItalic, bUnderline, bStrikeOut,
                cs, iOutPrecision, iClipPrecision, iQuality, iPitchAndFamily, face);
}

HFONT WINAPI HookedCreateFontIndirectA(const LOGFONTA* lplf) {
    auto orig = reinterpret_cast<FnCreateFontIndirectA>(g_slotCreateFontIndirectA.original);
    if (!orig) return nullptr;
    if (!lplf) return orig(lplf);
    LOGFONTA lf = *lplf;
    DWORD cs = lf.lfCharSet;
    const char* face = lf.lfFaceName;
    char buf[LF_FACESIZE] = {};
    ApplyFontFaceAndCharset(lf.lfHeight, cs, face, buf);
    lf.lfCharSet = static_cast<BYTE>(cs);
    std::strncpy(lf.lfFaceName, face, LF_FACESIZE - 1);
    lf.lfFaceName[LF_FACESIZE - 1] = '\0';
    return orig(&lf);
}

BOOL WINAPI HookedTextOutA(HDC hdc, int x, int y, LPCSTR lpString, int c) {
    auto orig = reinterpret_cast<FnTextOutA>(g_slotTextOutA.original);
    if (c > 0 && lpString && HasNonAsciiBytes(lpString, c)) {
        UINT cp = GetClientAnsiCodePage();
        int wlen = MultiByteToWideChar(cp, 0, lpString, c, nullptr, 0);
        if (wlen > 0) {
            if (wlen <= 256) {
                wchar_t wbuf[256];
                MultiByteToWideChar(cp, 0, lpString, c, wbuf, wlen);
                return TextOutW(hdc, x, y, wbuf, wlen);
            }
            std::wstring wbuf(wlen, L'\0');
            MultiByteToWideChar(cp, 0, lpString, c, &wbuf[0], wlen);
            return TextOutW(hdc, x, y, wbuf.data(), wlen);
        }
    }
    return orig ? orig(hdc, x, y, lpString, c) : FALSE;
}

BOOL WINAPI HookedExtTextOutA(HDC hdc, int x, int y, UINT options, const RECT* lprect, LPCSTR lpString, UINT c, const INT* lpDx) {
    auto orig = reinterpret_cast<FnExtTextOutA>(g_slotExtTextOutA.original);
    if (!(options & ETO_GLYPH_INDEX) && c > 0 && lpString && HasNonAsciiBytes(lpString, static_cast<int>(c))) {
        UINT cp = GetClientAnsiCodePage();
        int wlen = MultiByteToWideChar(cp, 0, lpString, static_cast<int>(c), nullptr, 0);
        if (wlen > 0) {
            if (wlen <= 256) {
                wchar_t wbuf[256];
                MultiByteToWideChar(cp, 0, lpString, static_cast<int>(c), wbuf, wlen);
                return ExtTextOutW(hdc, x, y, options, lprect, wbuf, static_cast<UINT>(wlen), lpDx);
            }
            std::wstring wbuf(wlen, L'\0');
            MultiByteToWideChar(cp, 0, lpString, static_cast<int>(c), &wbuf[0], wlen);
            return ExtTextOutW(hdc, x, y, options, lprect, wbuf.data(), static_cast<UINT>(wlen), lpDx);
        }
    }
    return orig ? orig(hdc, x, y, options, lprect, lpString, c, lpDx) : FALSE;
}

BOOL WINAPI HookedGetTextExtentPoint32A(HDC hdc, LPCSTR lpString, int c, LPSIZE psizl) {
    auto orig = reinterpret_cast<FnGetTextExtentPoint32A>(g_slotGetTextExtent32A.original);
    if (c > 0 && lpString && HasNonAsciiBytes(lpString, c)) {
        UINT cp = GetClientAnsiCodePage();
        int wlen = MultiByteToWideChar(cp, 0, lpString, c, nullptr, 0);
        if (wlen > 0) {
            if (wlen <= 256) {
                wchar_t wbuf[256];
                MultiByteToWideChar(cp, 0, lpString, c, wbuf, wlen);
                return GetTextExtentPoint32W(hdc, wbuf, wlen, psizl);
            }
            std::wstring wbuf(wlen, L'\0');
            MultiByteToWideChar(cp, 0, lpString, c, &wbuf[0], wlen);
            return GetTextExtentPoint32W(hdc, wbuf.data(), wlen, psizl);
        }
    }
    return orig ? orig(hdc, lpString, c, psizl) : FALSE;
}

int WINAPI HookedDrawTextA(HDC hdc, LPCSTR lpchText, int cchText, LPRECT lprc, UINT format) {
    auto orig = reinterpret_cast<FnDrawTextA>(g_slotDrawTextA.original);
    if (lpchText) {
        int len = (cchText == -1) ? static_cast<int>(std::strlen(lpchText)) : cchText;
        if (len > 0 && HasNonAsciiBytes(lpchText, len)) {
            UINT cp = GetClientAnsiCodePage();
            int wlen = MultiByteToWideChar(cp, 0, lpchText, len, nullptr, 0);
            if (wlen > 0) {
                if (wlen <= 512) {
                    wchar_t wbuf[512];
                    MultiByteToWideChar(cp, 0, lpchText, len, wbuf, wlen);
                    return DrawTextW(hdc, wbuf, wlen, lprc, format);
                }
                std::wstring wbuf(wlen, L'\0');
                MultiByteToWideChar(cp, 0, lpchText, len, &wbuf[0], wlen);
                return DrawTextW(hdc, wbuf.data(), wlen, lprc, format);
            }
        }
    }
    return orig ? orig(hdc, lpchText, cchText, lprc, format) : 0;
}

LONG WINAPI HookedTabbedTextOutA(HDC hdc, int x, int y, LPCSTR lpString, int chCount, int nTabPositions, const INT* lpnTabStopPositions, int nTabOrigin) {
    auto orig = reinterpret_cast<FnTabbedTextOutA>(g_slotTabbedTextOutA.original);
    if (lpString && chCount > 0 && HasNonAsciiBytes(lpString, chCount)) {
        UINT cp = GetClientAnsiCodePage();
        int wlen = MultiByteToWideChar(cp, 0, lpString, chCount, nullptr, 0);
        if (wlen > 0) {
            if (wlen <= 256) {
                wchar_t wbuf[256];
                MultiByteToWideChar(cp, 0, lpString, chCount, wbuf, wlen);
                return TabbedTextOutW(hdc, x, y, wbuf, wlen, nTabPositions, lpnTabStopPositions, nTabOrigin);
            }
            std::wstring wbuf(wlen, L'\0');
            MultiByteToWideChar(cp, 0, lpString, chCount, &wbuf[0], wlen);
            return TabbedTextOutW(hdc, x, y, wbuf.data(), wlen, nTabPositions, lpnTabStopPositions, nTabOrigin);
        }
    }
    return orig ? orig(hdc, x, y, lpString, chCount, nTabPositions, lpnTabStopPositions, nTabOrigin) : 0;
}

} // namespace

void InitClientI18nEarly() {
    if (!IsHostNageClient()) return;
    EnsureGameDir();
    ClientLang lang = ReadLangFromIniRaw();
    InterlockedExchange(&g_clientLang, static_cast<LONG>(lang));

    InstallIatHook(g_slotCreateFileA, "KERNEL32.DLL", "CreateFileA", reinterpret_cast<void*>(&HookedCreateFileA), 0x2C63F0, 0x006C6620);
    InstallIatHook(g_slotCreateFontA, "GDI32.dll", "CreateFontA", reinterpret_cast<void*>(&HookedCreateFontA), 0x2C60E0, 0x006C6220);
    InstallIatHook(g_slotCreateFontIndirectA, "GDI32.dll", "CreateFontIndirectA", reinterpret_cast<void*>(&HookedCreateFontIndirectA), 0x2C60E0, 0x006C6168);
    InstallIatHook(g_slotTextOutA, "GDI32.dll", "TextOutA", reinterpret_cast<void*>(&HookedTextOutA), 0x2C60E0, 0x006C6278);
    InstallIatHook(g_slotExtTextOutA, "GDI32.dll", "ExtTextOutA", reinterpret_cast<void*>(&HookedExtTextOutA), 0x2C60E0, 0x006C613C);
    InstallIatHook(g_slotGetTextExtent32A, "GDI32.dll", "GetTextExtentPoint32A", reinterpret_cast<void*>(&HookedGetTextExtentPoint32A), 0x2C60E0, 0x006C60E0);

    // Never call LoadLibraryA inside DllMain; only patch USER32 immediately if already loaded.
    if (GetModuleHandleA("USER32.dll") != nullptr) {
        InstallIatHook(g_slotDrawTextA, "USER32.dll", "DrawTextA", reinterpret_cast<void*>(&HookedDrawTextA), 0x2C667C, 0x006C69A0);
        InstallIatHook(g_slotTabbedTextOutA, "USER32.dll", "TabbedTextOutA", reinterpret_cast<void*>(&HookedTabbedTextOutA), 0x2C667C, 0x006C68D4);
    }
}

void EnsureClientI18nUser32Hooks() {
    if (!IsHostNageClient()) return;
    InstallIatHook(g_slotCreateFileA, "KERNEL32.DLL", "CreateFileA", reinterpret_cast<void*>(&HookedCreateFileA), 0x2C63F0, 0x006C6620);
    InstallIatHook(g_slotCreateFontA, "GDI32.dll", "CreateFontA", reinterpret_cast<void*>(&HookedCreateFontA), 0x2C60E0, 0x006C6220);
    InstallIatHook(g_slotCreateFontIndirectA, "GDI32.dll", "CreateFontIndirectA", reinterpret_cast<void*>(&HookedCreateFontIndirectA), 0x2C60E0, 0x006C6168);
    InstallIatHook(g_slotTextOutA, "GDI32.dll", "TextOutA", reinterpret_cast<void*>(&HookedTextOutA), 0x2C60E0, 0x006C6278);
    InstallIatHook(g_slotExtTextOutA, "GDI32.dll", "ExtTextOutA", reinterpret_cast<void*>(&HookedExtTextOutA), 0x2C60E0, 0x006C613C);
    InstallIatHook(g_slotGetTextExtent32A, "GDI32.dll", "GetTextExtentPoint32A", reinterpret_cast<void*>(&HookedGetTextExtentPoint32A), 0x2C60E0, 0x006C60E0);
    InstallIatHook(g_slotDrawTextA, "USER32.dll", "DrawTextA", reinterpret_cast<void*>(&HookedDrawTextA), 0x2C667C, 0x006C69A0);
    InstallIatHook(g_slotTabbedTextOutA, "USER32.dll", "TabbedTextOutA", reinterpret_cast<void*>(&HookedTabbedTextOutA), 0x2C667C, 0x006C68D4);
}

void LogClientI18nStatus() {
    const int cf = g_slotCreateFileA.patched ? 1 : 0;
    const int cFont = g_slotCreateFontA.patched ? 1 : 0;
    const int cFontInd = g_slotCreateFontIndirectA.patched ? 1 : 0;
    const int textOut = g_slotTextOutA.patched ? 1 : 0;
    const int extTextOut = g_slotExtTextOutA.patched ? 1 : 0;
    const int extent = g_slotGetTextExtent32A.patched ? 1 : 0;
    const int drawText = g_slotDrawTextA.patched ? 1 : 0;
    const int tabbed = g_slotTabbedTextOutA.patched ? 1 : 0;
    const int total = cf + cFont + cFontInd + textOut + extTextOut + extent + drawText + tabbed;

    LONG mask = InterlockedCompareExchange(&g_redirectedMask, 0, 0);
    char redirBuf[256] = {};
    size_t pos = 0;
    for (size_t i = 0; i < sizeof(kLocalizedMsgFiles) / sizeof(kLocalizedMsgFiles[0]); ++i) {
        if ((mask & (1L << static_cast<int>(i))) != 0) {
            const char* name = kLocalizedMsgFiles[i];
            size_t nlen = std::strlen(name);
            if (pos > 0 && pos + 2 < sizeof(redirBuf)) {
                redirBuf[pos++] = ',';
            }
            if (pos + nlen < sizeof(redirBuf)) {
                std::memcpy(redirBuf + pos, name, nlen);
                pos += nlen;
            }
        }
    }
    redirBuf[pos] = '\0';

    BotLog("ClientI18n: lang=%s cp=%u hooks=%d/8 (CF=%d CFont=%d CFontInd=%d TextOut=%d ExtTextOut=%d Extent=%d DrawText=%d Tabbed=%d) redirected=[%s]",
           GetClientLangCode(),
           GetClientAnsiCodePage(),
           total,
           cf, cFont, cFontInd, textOut, extTextOut, extent, drawText, tabbed,
           pos > 0 ? redirBuf : "none");
}

void ShutdownClientI18n() {
    RestoreIatHook(g_slotTabbedTextOutA);
    RestoreIatHook(g_slotDrawTextA);
    RestoreIatHook(g_slotGetTextExtent32A);
    RestoreIatHook(g_slotExtTextOutA);
    RestoreIatHook(g_slotTextOutA);
    RestoreIatHook(g_slotCreateFontIndirectA);
    RestoreIatHook(g_slotCreateFontA);
    RestoreIatHook(g_slotCreateFileA);
}

void RefreshClientLangFromIni() {
    ClientLang lang = ReadLangFromIniRaw();
    InterlockedExchange(&g_clientLang, static_cast<LONG>(lang));
}

ClientLang GetClientLang() {
    LONG v = InterlockedCompareExchange(&g_clientLang, 0, 0);
    if (v == static_cast<LONG>(ClientLang::En)) return ClientLang::En;
    if (v == static_cast<LONG>(ClientLang::Zh)) return ClientLang::Zh;
    return ClientLang::Th;
}

const char* GetClientLangCode() {
    switch (GetClientLang()) {
    case ClientLang::En: return "en";
    case ClientLang::Zh: return "zh";
    default: return "th";
    }
}

UINT GetClientAnsiCodePage() {
    switch (GetClientLang()) {
    case ClientLang::En: return 1252;
    case ClientLang::Zh: return 936;
    default: return 874;
    }
}

const wchar_t* Tr(const wchar_t* th, const wchar_t* en, const wchar_t* zh) {
    switch (GetClientLang()) {
    case ClientLang::En: return en ? en : th;
    case ClientLang::Zh: return zh ? zh : th;
    default: return th;
    }
}

std::string WideToClientAnsi(const std::wstring& w) {
    if (w.empty()) return "";
    UINT cp = GetClientAnsiCodePage();
    int len = WideCharToMultiByte(cp, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string out(len - 1, '\0');
    WideCharToMultiByte(cp, 0, w.c_str(), -1, &out[0], len, nullptr, nullptr);
    return out;
}

std::wstring ClientAnsiToWide(const std::string& s) {
    if (s.empty()) return L"";
    UINT cp = GetClientAnsiCodePage();
    int len = MultiByteToWideChar(cp, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 0) return L"";
    std::wstring out(len - 1, L'\0');
    MultiByteToWideChar(cp, 0, s.c_str(), -1, &out[0], len);
    return out;
}

} // namespace nage
