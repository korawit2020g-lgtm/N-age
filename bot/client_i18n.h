#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>

namespace nage {

enum class ClientLang {
    Th = 0,
    En = 1,
    Zh = 2
};

// Early IAT setup safe to invoke from DllMain (uses raw Win32 file/IAT APIs only).
void InitClientI18nEarly();

// Installs USER32 IAT hooks (DrawTextA / TabbedTextOutA) and re-checks GDI32/KERNEL32 hooks.
// Invoke on the game main thread from WM_BOT_INIT.
void EnsureClientI18nUser32Hooks();

// Restores all IAT hooks cleanly on teardown.
void ShutdownClientI18n();

// Reloads language setting from nage.ini (informational; .msg redirect applies on next launch).
void RefreshClientLangFromIni();

ClientLang GetClientLang();
const char* GetClientLangCode(); // "th", "en", or "zh"
UINT GetClientAnsiCodePage();    // 874 (TH), 1252 (EN), 936 (ZH-CN)

const wchar_t* Tr(const wchar_t* th, const wchar_t* en, const wchar_t* zh);
std::string WideToClientAnsi(const std::wstring& w);
std::wstring ClientAnsiToWide(const std::string& s);

} // namespace nage
