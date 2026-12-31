#pragma once

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <cwchar>
#include <string>

static_assert(sizeof(void*) == 8, "DarkFrame must be compiled as 64-bit (x64).");

#ifndef DWMWA_CLOAK
#define DWMWA_CLOAK 13
#endif

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE_OLD
#define DWMWA_USE_IMMERSIVE_DARK_MODE_OLD 19
#endif

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif

#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif

#ifndef DWMWA_COLOR_DEFAULT
#define DWMWA_COLOR_DEFAULT 0xFFFFFFFF
#endif

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

namespace df {

constexpr wchar_t kAppName[]          = L"DarkFrame";
constexpr wchar_t kDllName[]          = L"DarkFrameHook.dll";
constexpr wchar_t kMutexName[]        = L"Local\\DarkFrame_SingleInstance_V1";
constexpr wchar_t kSettingsClass[]    = L"DarkFrame_SettingsWindow_V1";
constexpr wchar_t kStartupValueName[] = L"DarkFrame";
constexpr int     kAppIconId          = 101;
constexpr wchar_t kAppVersion[]       = L"v2.0";
constexpr wchar_t kReleasesUrl[]      = L"https://github.com/rayyansukri/DarkFrame/releases/latest";

constexpr wchar_t kMsgApplyName[]     = L"DARKFRAME_APPLY_V1";
constexpr wchar_t kMsgPreloadName[]   = L"DARKFRAME_PRELOAD_V1";
constexpr wchar_t kMsgShowUiName[]    = L"DARKFRAME_SHOW_UI_V1";
constexpr wchar_t kMsgStopName[]      = L"DARKFRAME_STOP_V1";

constexpr LPARAM  kApplyFlagShowSeparator = 0x01;
constexpr LPARAM  kApplyFlagAutoTheme     = 0x02;

constexpr wchar_t kPropPatched[]         = L"DarkFrame_Patched";
constexpr wchar_t kPropPreloaded[]       = L"DarkFrame_Preloaded";
constexpr wchar_t kPropCloaked[]         = L"DarkFrame_Cloaked";
constexpr wchar_t kPropAppliedTheme[]    = L"DarkFrame_AppliedTheme";
constexpr wchar_t kPropDetectedTheme[]   = L"DarkFrame_DetectedTheme";
constexpr wchar_t kPropStrippedCaption[] = L"DarkFrame_StrippedCaption";

namespace colors {
constexpr COLORREF kBlack   = RGB(0, 0, 0);
constexpr COLORREF kDarkest = RGB(29, 29, 29);
constexpr COLORREF kSurface = RGB(44, 44, 44);
constexpr COLORREF kDark    = RGB(50, 50, 50);
constexpr COLORREF kBorder  = RGB(68, 68, 68);
constexpr COLORREF kMuted   = RGB(136, 136, 136);
constexpr COLORREF kSilver  = RGB(204, 204, 204);
constexpr COLORREF kDivider = RGB(213, 213, 213);
constexpr COLORREF kText    = RGB(220, 220, 220);
constexpr COLORREF kWhite   = RGB(255, 255, 255);
constexpr COLORREF kLight   = RGB(248, 248, 248);
}

enum class ThemeMode : int {
    Auto    = 0,
    Darkest = 1,
    Dark    = 2,
    Light   = 3,
    Restore = 4,
};

enum class TargetApp : int {
    None         = 0,
    PremierePro  = 1,
    AfterEffects = 2,
    MediaEncoder = 3,
    Audition     = 4,
};

struct ThemePalette {
    bool     useDarkDwm;
    int      uxthemeAppMode;
    COLORREF captionBg;
    COLORREF menuBg;
    COLORREF menuHover;
    COLORREF menuText;
    COLORREF menuTextHover;
    COLORREF menuTextDim;
    COLORREF borderLine;
    COLORREF popupBg;
};

inline ThemePalette GetPalette(ThemeMode resolved) {
    using namespace colors;
    switch (resolved) {
        case ThemeMode::Dark:
            return {
                true,
                2,
                kDark,
                kDark,
                kBorder,
                kText,
                kWhite,
                kMuted,
                kDarkest,
                kSurface,
            };

        case ThemeMode::Light:
            return {
                false,
                3,
                kLight,
                kLight,
                kText,
                kDarkest,
                kBlack,
                kMuted,
                kDivider,
                kLight,
            };

        case ThemeMode::Darkest:
        default:
            return {
                true,
                2,
                kDarkest,
                kDarkest,
                kSurface,
                kSilver,
                kWhite,
                kMuted,
                kBlack,
                kSurface,
            };
    }
}

inline const wchar_t* ThemeModeToString(ThemeMode mode) {
    switch (mode) {
        case ThemeMode::Auto:    return L"Auto";
        case ThemeMode::Darkest: return L"Darkest";
        case ThemeMode::Dark:    return L"Dark";
        case ThemeMode::Light:   return L"Light";
        default:                 return L"Darkest";
    }
}

inline ThemeMode StringToThemeMode(const wchar_t* str) {
    if (!str) return ThemeMode::Auto;
    if (_wcsicmp(str, L"Darkest") == 0) return ThemeMode::Darkest;
    if (_wcsicmp(str, L"Dark") == 0)    return ThemeMode::Dark;
    if (_wcsicmp(str, L"Light") == 0)   return ThemeMode::Light;
    return ThemeMode::Auto;
}

struct AppConfig {
    ThemeMode theme            = ThemeMode::Auto;
    bool      premierePro      = true;
    bool      afterEffects     = true;
    bool      mediaEncoder     = true;
    bool      audition         = true;
    bool      menuBarSeparator = false;

    bool IsAppEnabled(TargetApp app) const {
        switch (app) {
            case TargetApp::PremierePro:  return premierePro;
            case TargetApp::AfterEffects: return afterEffects;
            case TargetApp::MediaEncoder: return mediaEncoder;
            case TargetApp::Audition:     return audition;
            default:                      return false;
        }
    }
};

inline std::wstring GetExecutablePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return L"";
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

inline std::wstring GetExecutableDir() {
    std::wstring exe = GetExecutablePath();
    size_t pos = exe.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? exe.substr(0, pos) : L".";
}

inline std::wstring ResolveConfigPath() {
    std::wstring localPath = GetExecutableDir() + L"\\config.ini";

    HANDLE hTest = CreateFileW(
        localPath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (hTest != INVALID_HANDLE_VALUE) {
        CloseHandle(hTest);
        return localPath;
    }

    wchar_t appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\" + kAppName;
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\config.ini";
    }
    return localPath;
}

inline void LoadConfig(AppConfig& cfg, const std::wstring& path) {
    wchar_t themeBuf[32] = {};
    GetPrivateProfileStringW(L"Theme", L"Mode", L"Auto", themeBuf, 32, path.c_str());
    cfg.theme            = StringToThemeMode(themeBuf);
    cfg.premierePro      = GetPrivateProfileIntW(L"Apps",    L"PremierePro",      1, path.c_str()) != 0;
    cfg.afterEffects     = GetPrivateProfileIntW(L"Apps",    L"AfterEffects",     1, path.c_str()) != 0;
    cfg.mediaEncoder     = GetPrivateProfileIntW(L"Apps",    L"MediaEncoder",     1, path.c_str()) != 0;
    cfg.audition         = GetPrivateProfileIntW(L"Apps",    L"Audition",         1, path.c_str()) != 0;
    cfg.menuBarSeparator = GetPrivateProfileIntW(L"Options", L"MenuBarSeparator", 0, path.c_str()) != 0;
}

inline void SaveConfig(const AppConfig& cfg, const std::wstring& path) {
    WritePrivateProfileStringW(L"Theme",   L"Mode",             ThemeModeToString(cfg.theme),       path.c_str());
    WritePrivateProfileStringW(L"Apps",    L"PremierePro",      cfg.premierePro      ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Apps",    L"AfterEffects",     cfg.afterEffects     ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Apps",    L"MediaEncoder",     cfg.mediaEncoder     ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Apps",    L"Audition",         cfg.audition         ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Options", L"MenuBarSeparator", cfg.menuBarSeparator ? L"1" : L"0", path.c_str());
}

inline const wchar_t* TargetAppKey(TargetApp app) {
    switch (app) {
        case TargetApp::PremierePro:  return L"PremierePro";
        case TargetApp::AfterEffects: return L"AfterEffects";
        case TargetApp::MediaEncoder: return L"MediaEncoder";
        case TargetApp::Audition:     return L"Audition";
        default:                      return nullptr;
    }
}

inline ThemeMode LoadLastTheme(TargetApp app, const std::wstring& path) {
    const wchar_t* key = TargetAppKey(app);
    if (!key) return ThemeMode::Darkest;
    wchar_t buf[32] = {};
    GetPrivateProfileStringW(L"LastTheme", key, L"Darkest", buf, 32, path.c_str());
    const ThemeMode mode = StringToThemeMode(buf);
    return (mode == ThemeMode::Auto) ? ThemeMode::Darkest : mode;
}

inline void SaveLastTheme(TargetApp app, ThemeMode mode, const std::wstring& path) {
    const wchar_t* key = TargetAppKey(app);
    if (key) WritePrivateProfileStringW(L"LastTheme", key, ThemeModeToString(mode), path.c_str());
}

inline TargetApp IdentifyTargetProcessName(const wchar_t* exeName) {
    if (!exeName) return TargetApp::None;
    if (_wcsicmp(exeName, L"Adobe Premiere Pro.exe") == 0 ||
        _wcsicmp(exeName, L"Adobe Premiere Pro (Beta).exe") == 0)  return TargetApp::PremierePro;
    if (_wcsicmp(exeName, L"AfterFX.exe") == 0 ||
        _wcsicmp(exeName, L"AfterFX (Beta).exe") == 0)             return TargetApp::AfterEffects;
    if (_wcsicmp(exeName, L"Adobe Media Encoder.exe") == 0 ||
        _wcsicmp(exeName, L"Adobe Media Encoder (Beta).exe") == 0) return TargetApp::MediaEncoder;
    if (_wcsicmp(exeName, L"Adobe Audition.exe") == 0 ||
        _wcsicmp(exeName, L"Adobe Audition (Beta).exe") == 0)      return TargetApp::Audition;
    return TargetApp::None;
}

template <typename Fn>
inline Fn LoadProc(HMODULE hMod, LPCSTR name) {
    if (!hMod) return nullptr;
    FARPROC p = GetProcAddress(hMod, name);
    return reinterpret_cast<Fn>(reinterpret_cast<void*>(p));
}

inline void SetImmersiveDarkMode(HWND hwnd, bool dark) {
    BOOL useDark = dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark)))) {
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, &useDark, sizeof(useDark));
    }
}

inline void SetTitleBarColors(HWND hwnd, ThemeMode mode) {
    const bool restore = (mode == ThemeMode::Restore);
    const ThemePalette pal = GetPalette(mode);
    const COLORREF caption = restore ? DWMWA_COLOR_DEFAULT : pal.captionBg;
    SetImmersiveDarkMode(hwnd, !restore && pal.useDarkDwm);
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
}

inline void SetAlertBorderColor(HWND hwnd, ThemeMode mode) {
    const COLORREF border = (mode == ThemeMode::Light) ? colors::kSilver : colors::kBorder;
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

inline bool IsBlankAlertDialog(HWND hwnd) {
    if (!IsWindow(hwnd)) return false;
    if (GetPropW(hwnd, kPropStrippedCaption) != nullptr) return false;
    if (GetMenu(hwnd) != nullptr) return false;

    const LONG_PTR style   = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    if ((style & WS_CHILD) != 0) return false;
    if ((style & WS_CAPTION) != WS_CAPTION) return false;
    if ((style & WS_SYSMENU) != 0) return false;
    if ((exStyle & WS_EX_TOOLWINDOW) != 0) return false;
    if (GetWindowTextLengthW(hwnd) != 0) return false;
    if (GetWindow(hwnd, GW_OWNER) == nullptr) return false;

    RECT rcWin = {};
    if (!GetWindowRect(hwnd, &rcWin)) return false;
    const int w = rcWin.right - rcWin.left;
    const int h = rcWin.bottom - rcWin.top;
    if (w < 180 || w > 900 || h < 80 || h > 500) return false;

    return true;
}

inline void TryStripBlankAlertCaption(HWND hwnd, ThemeMode mode) {
    if (!IsBlankAlertDialog(hwnd)) return;

    RECT rcWin = {};
    RECT rcCli = {};
    if (!GetWindowRect(hwnd, &rcWin) || !GetClientRect(hwnd, &rcCli)) return;

    const int cliW = rcCli.right - rcCli.left;
    const int cliH = rcCli.bottom - rcCli.top;
    if (cliW <= 0 || cliH <= 0) return;

    const LONG_PTR oldStyle   = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR oldExStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    const LONG_PTR newStyle   = oldStyle & ~(WS_CAPTION | WS_BORDER | WS_THICKFRAME | WS_DLGFRAME);
    const LONG_PTR newExStyle = oldExStyle & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);

    RECT rcNew = { 0, 0, cliW, cliH };
    AdjustWindowRectEx(&rcNew, static_cast<DWORD>(newStyle), FALSE, static_cast<DWORD>(newExStyle));
    const int newW = rcNew.right - rcNew.left;
    const int newH = rcNew.bottom - rcNew.top;
    const int oldW = rcWin.right - rcWin.left;
    const int oldH = rcWin.bottom - rcWin.top;

    const int newX = rcWin.left + (oldW - newW) / 2;
    const int newY = rcWin.top  + (oldH - newH) / 2;

    SetPropW(hwnd, kPropStrippedCaption, reinterpret_cast<HANDLE>(1));
    SetWindowLongPtrW(hwnd, GWL_STYLE, newStyle);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, newExStyle);

    DWORD cornerPref = 2;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    SetAlertBorderColor(hwnd, mode);

    SetWindowPos(hwnd, nullptr, newX, newY, newW, newH,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

}
