#include "Shared.h"
#include <commctrl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <unordered_map>
#include <vector>

namespace {

enum CtrlId : int {
    IDC_CHK_PREMIERE   = 202,
    IDC_CHK_AE         = 203,
    IDC_CHK_ENCODER    = 204,
    IDC_CHK_AUDITION   = 205,

    IDC_CHK_SEPARATOR  = 301,
    IDC_CHK_STARTUP    = 302,

    IDC_BTN_START      = 401,
    IDC_BTN_STOP       = 402,
};

constexpr UINT_PTR kTimerScan         = 1;
constexpr UINT_PTR kTimerHousekeeping = 2;
constexpr UINT_PTR kTimerAutoSettle   = 3;
constexpr UINT_PTR kTimerThemeWatch   = 4;
constexpr UINT_PTR kTimerPreload      = 5;

constexpr DWORD kPendingPollMs     = 50;
constexpr DWORD kPendingMaxWaitMs  = 8000;
constexpr DWORD kCoalesceScanMs    = 35;
constexpr DWORD kAutoSettleMs      = 60;
constexpr DWORD kThemeWatchMs      = 100;
constexpr DWORD kHousekeepMs       = 3000;
constexpr DWORD kPreloadPollMs     = 50;
constexpr DWORD kPreloadMaxWaitMs  = 15000;
constexpr DWORD kLightConfirmMs    = 400;
constexpr DWORD kStartupPhaseMs    = 10000;
constexpr DWORD kFastWatchMs       = 30;
constexpr DWORD kFastWatchSpanMs   = 1200;

constexpr COLORREF kUiBg           = df::colors::kDarkest;
constexpr COLORREF kUiTitleBg      = df::colors::kDarkest;
constexpr COLORREF kUiText         = df::colors::kText;
constexpr COLORREF kUiGroupBorder  = df::colors::kBorder;
constexpr COLORREF kUiStatusBorder = df::colors::kBorder;
constexpr COLORREF kUiStatusText   = df::colors::kMuted;

constexpr COLORREF kBtnBg          = df::colors::kSurface;
constexpr COLORREF kBtnBgHover     = df::colors::kBorder;
constexpr COLORREF kBtnBgPressed   = df::colors::kDarkest;
constexpr COLORREF kBtnText        = df::colors::kText;
constexpr COLORREF kBtnTextHover   = df::colors::kWhite;
constexpr COLORREF kBtnHi          = df::colors::kBorder;
constexpr COLORREF kBtnLo          = df::colors::kBlack;

struct PatchedInfo {
    DWORD          pid          = 0;
    df::TargetApp app          = df::TargetApp::None;
    df::ThemeMode appliedMode  = df::ThemeMode::Restore;
    df::ThemeMode lastAutoMode = df::ThemeMode::Darkest;
    bool           appliedSep   = false;
    df::ThemeMode  candidate      = df::ThemeMode::Restore;
    ULONGLONG      candidateSince = 0;
    ULONGLONG      firstSampled   = 0;
};

struct PreloadInfo {
    HWND      hwnd  = nullptr;
    DWORD     tid   = 0;
    HMODULE   hDll  = nullptr;
    HHOOK     hHook = nullptr;
    ULONGLONG since = 0;
    bool      done  = false;
};

HWND          g_hSettingsWnd = nullptr;
std::wstring  g_dllPath;
std::wstring  g_configPath;
df::AppConfig g_cfg;

UINT          g_msgApply  = 0;
UINT          g_msgPreload = 0;
UINT          g_msgShowUi = 0;
UINT          g_msgStop   = 0;

HWINEVENTHOOK g_hEvCreate     = nullptr;
HWINEVENTHOOK g_hEvShow       = nullptr;
HWINEVENTHOOK g_hEvHide       = nullptr;
HWINEVENTHOOK g_hEvName       = nullptr;
HWINEVENTHOOK g_hEvFg         = nullptr;
HWINEVENTHOOK g_hEvCaptureEnd = nullptr;
bool          g_themeWatchActive = false;
ULONGLONG     g_fastWatchUntil   = 0;

std::unordered_map<DWORD, df::TargetApp> g_pidCache;
std::unordered_map<HWND, PatchedInfo>     g_patchedMain;
std::unordered_map<HWND, ULONGLONG>       g_pendingMain;
std::unordered_map<HWND, PatchedInfo>     g_patchedAux;
std::unordered_map<DWORD, PreloadInfo>    g_preloads;
std::unordered_map<int, df::ThemeMode>    g_lastTheme;
ULONGLONG                                 g_lastPidCacheClear = 0;

constexpr int kClientW = 336;
constexpr int kClientH = 236;

bool   g_serviceRunning = false;
UINT   g_dpi            = 96;
HFONT  g_hUiFont        = nullptr;
HFONT  g_hStatusFont    = nullptr;
HBRUSH g_hbrUiBg        = nullptr;
HWND   g_hoveredBtn     = nullptr;
RECT   g_rcVersion      = {};
bool   g_versionHover   = false;

using fnGetDpiForWindow          = UINT(WINAPI*)(HWND);
using fnAdjustWindowRectExForDpi = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
fnGetDpiForWindow          g_pGetDpiForWindow          = nullptr;
fnAdjustWindowRectExForDpi g_pAdjustWindowRectExForDpi = nullptr;

int S(int px) {
    return MulDiv(px, static_cast<int>(g_dpi), 96);
}

UINT QueryDpi(HWND hwnd) {
    if (!g_pGetDpiForWindow) {
        HMODULE hUser = GetModuleHandleW(L"user32.dll");
        if (hUser) {
            g_pGetDpiForWindow          = df::LoadProc<fnGetDpiForWindow>(hUser, "GetDpiForWindow");
            g_pAdjustWindowRectExForDpi = df::LoadProc<fnAdjustWindowRectExForDpi>(hUser, "AdjustWindowRectExForDpi");
        }
    }
    if (g_pGetDpiForWindow && hwnd) {
        UINT d = g_pGetDpiForWindow(hwnd);
        if (d > 0) return d;
    }
    HDC hdc = GetDC(nullptr);
    UINT d = 96;
    if (hdc) {
        d = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSY));
        ReleaseDC(nullptr, hdc);
    }
    return d > 0 ? d : 96;
}

bool IsStartupEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    bool exists = (RegQueryValueExW(hKey, df::kStartupValueName, nullptr, &type, nullptr, &size) == ERROR_SUCCESS
                   && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t));
    RegCloseKey(hKey);
    return exists;
}

bool SetStartupEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        std::wstring cmd = L"\"" + df::GetExecutablePath() + L"\" --background";
        st = RegSetValueExW(
            hKey,
            df::kStartupValueName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(cmd.c_str()),
            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))
        );
    } else {
        st = RegDeleteValueW(hKey, df::kStartupValueName);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return (st == ERROR_SUCCESS);
}

void SyncStartupPathIfEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return;
    }
    DWORD type = 0;
    DWORD size = 0;
    LSTATUS st = RegQueryValueExW(hKey, df::kStartupValueName, nullptr, &type, nullptr, &size);
    if (st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t)) {
        std::wstring current(size / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(hKey, df::kStartupValueName, nullptr, &type,
                             reinterpret_cast<BYTE*>(current.data()), &size) == ERROR_SUCCESS) {
            while (!current.empty() && current.back() == L'\0') current.pop_back();
            const std::wstring expected = L"\"" + df::GetExecutablePath() + L"\" --background";
            if (_wcsicmp(current.c_str(), expected.c_str()) != 0) {
                RegCloseKey(hKey);
                SetStartupEnabled(true);
                return;
            }
        }
    }
    RegCloseKey(hKey);
}

df::TargetApp GetAdobeAppForPid(DWORD pid) {
    if (pid == 0 || pid == GetCurrentProcessId()) return df::TargetApp::None;

    auto it = g_pidCache.find(pid);
    if (it != g_pidCache.end()) return it->second;

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) {

        return df::TargetApp::None;
    }

    df::TargetApp app = df::TargetApp::None;
    wchar_t path[MAX_PATH * 2] = {};
    DWORD len = static_cast<DWORD>(std::size(path));
    bool queried = (QueryFullProcessImageNameW(hProc, 0, path, &len) != 0);
    CloseHandle(hProc);

    if (!queried) return df::TargetApp::None;

    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    app = df::IdentifyTargetProcessName(name);

    g_pidCache[pid] = app;
    return app;
}

bool IsTransientOverlayWindow(HWND hwnd) {
    if (!hwnd) return true;
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) > 0) {
        if (wcscmp(cls, L"#32768") == 0) return true;
        if (_wcsicmp(cls, L"tooltips_class32") == 0) return true;
    }
    return false;
}

df::ThemeMode SampleAdobeTheme(HWND hwnd, DWORD adobePid, df::ThemeMode fallback) {
    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return fallback;
    }

    DWORD threadId = GetWindowThreadProcessId(hwnd, nullptr);
    GUITHREADINFO gti = {};
    gti.cbSize = sizeof(gti);
    if (GetGUIThreadInfo(threadId, &gti)) {
        if ((gti.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)) != 0) {
            return fallback;
        }
    }

    RECT rcClient = {};
    if (!GetClientRect(hwnd, &rcClient)) return fallback;
    const int w = rcClient.right - rcClient.left;
    const int h = rcClient.bottom - rcClient.top;
    if (w < 200 || h < 200) return fallback;

    POINT topLeft = { 0, 0 };
    ClientToScreen(hwnd, &topLeft);

    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen) return fallback;

    auto classifyLum = [](const std::vector<int>& lums) -> df::ThemeMode {
        std::vector<int> sorted = lums;
        std::sort(sorted.begin(), sorted.end());
        const int med = sorted[sorted.size() / 2];
        if (med > 160) return df::ThemeMode::Light;
        if (med >= 44) return df::ThemeMode::Dark;
        return df::ThemeMode::Darkest;
    };

    const int headerY = topLeft.y + 8;
    const int xs[5] = {
        topLeft.x + 8,
        topLeft.x + 48,
        topLeft.x + w / 2,
        topLeft.x + w - 96,
        topLeft.x + w - 8
    };

    std::vector<int> mainLums;
    mainLums.reserve(5);

    for (int x : xs) {
        POINT pt = { x, headerY };
        HWND hUnder = WindowFromPoint(pt);
        if (!hUnder || IsTransientOverlayWindow(hUnder)) continue;
        HWND hRoot = GetAncestor(hUnder, GA_ROOT);
        if (hRoot != hwnd || IsTransientOverlayWindow(hRoot)) continue;

        COLORREF c = GetPixel(hdcScreen, x, headerY);
        if (c == CLR_INVALID) continue;
        const int lum = (299 * GetRValue(c) + 587 * GetGValue(c) + 114 * GetBValue(c)) / 1000;
        mainLums.push_back(lum);
    }

    if (!mainLums.empty()) {
        ReleaseDC(nullptr, hdcScreen);
        return classifyLum(mainLums);
    }

    const int bodyYs[3] = { topLeft.y + 180, topLeft.y + 260, topLeft.y + 340 };
    std::vector<int> bodyLums;
    bodyLums.reserve(3);

    for (int y : bodyYs) {
        if (y >= topLeft.y + h - 16) continue;
        POINT pt = { topLeft.x + w - 24, y };
        HWND hUnder = WindowFromPoint(pt);
        if (!hUnder || IsTransientOverlayWindow(hUnder)) continue;
        HWND hRoot = GetAncestor(hUnder, GA_ROOT);
        if (IsTransientOverlayWindow(hRoot)) continue;

        DWORD underPid = 0;
        GetWindowThreadProcessId(hUnder, &underPid);
        if (underPid != adobePid) continue;

        COLORREF c = GetPixel(hdcScreen, pt.x, pt.y);
        if (c == CLR_INVALID) continue;
        const int lum = (299 * GetRValue(c) + 587 * GetGValue(c) + 114 * GetBValue(c)) / 1000;
        bodyLums.push_back(lum);
    }

    ReleaseDC(nullptr, hdcScreen);

    if (!bodyLums.empty()) {
        return classifyLum(bodyLums);
    }
    return fallback;
}

df::ThemeMode ThemeFromProp(HWND hwnd, const wchar_t* prop) {
    return static_cast<df::ThemeMode>(reinterpret_cast<INT_PTR>(GetPropW(hwnd, prop)));
}

df::ThemeMode CurrentAutoTheme(HWND hwndMain, const PatchedInfo& info) {
    const df::ThemeMode detected = ThemeFromProp(hwndMain, df::kPropDetectedTheme);
    return (detected != df::ThemeMode::Auto) ? detected : info.lastAutoMode;
}

LPARAM ApplyFlags() {
    return (g_cfg.menuBarSeparator ? df::kApplyFlagShowSeparator : 0) |
           (g_cfg.theme == df::ThemeMode::Auto ? df::kApplyFlagAutoTheme : 0);
}

df::ThemeMode LastKnownTheme(df::TargetApp app) {
    if (g_cfg.theme != df::ThemeMode::Auto) return g_cfg.theme;
    const int key = static_cast<int>(app);
    auto it = g_lastTheme.find(key);
    if (it == g_lastTheme.end()) {
        it = g_lastTheme.emplace(key, df::LoadLastTheme(app, g_configPath)).first;
    }
    return it->second;
}

void RememberTheme(df::TargetApp app, df::ThemeMode mode) {
    if (g_cfg.theme != df::ThemeMode::Auto || LastKnownTheme(app) == mode) return;
    g_lastTheme[static_cast<int>(app)] = mode;
    df::SaveLastTheme(app, mode, g_configPath);
}

// The hook reads the theme from Adobe's own surfaces and applies it on the spot; this side
// only follows. Sampling the screen is the fallback for windows the hook cannot read.
// While an app starts up, a window that has not painted yet looks exactly like the Light
// theme, so a switch to or from Light has to hold for a moment before it is accepted.
df::ThemeMode ResolveThemeForWindow(HWND hwnd, PatchedInfo& info) {
    if (g_cfg.theme != df::ThemeMode::Auto) return g_cfg.theme;

    const df::ThemeMode detected = ThemeFromProp(hwnd, df::kPropDetectedTheme);
    if (detected != df::ThemeMode::Auto) {
        info.candidate    = df::ThemeMode::Restore;
        info.lastAutoMode = detected;
        RememberTheme(info.app, detected);
        return detected;
    }

    const df::ThemeMode sampled = SampleAdobeTheme(hwnd, info.pid, info.lastAutoMode);
    if (info.firstSampled == 0) info.firstSampled = GetTickCount64();
    const bool startingUp    = GetTickCount64() - info.firstSampled < kStartupPhaseMs;
    const bool involvesLight = startingUp && (sampled == df::ThemeMode::Light || info.lastAutoMode == df::ThemeMode::Light);
    if (sampled != info.lastAutoMode && involvesLight) {
        const ULONGLONG now = GetTickCount64();
        if (info.candidate != sampled) {
            info.candidate      = sampled;
            info.candidateSince = now;
        }
        if (now - info.candidateSince < kLightConfirmMs) {
            if (g_hSettingsWnd) SetTimer(g_hSettingsWnd, kTimerAutoSettle, kThemeWatchMs, nullptr);
            return info.lastAutoMode;
        }
    }
    info.candidate    = df::ThemeMode::Restore;
    info.lastAutoMode = sampled;
    RememberTheme(info.app, sampled);
    return sampled;
}

void ApplyDirectDwmTitleBar(HWND hwnd, df::ThemeMode mode) {
    if (!IsWindow(hwnd)) return;

    if (mode == df::ThemeMode::Restore) {
        BOOL useDark = FALSE;
        if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark)))) {
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, &useDark, sizeof(useDark));
        }
        COLORREF defClr = DWMWA_COLOR_DEFAULT;
        DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &defClr, sizeof(defClr));
        return;
    }

    const df::ThemePalette pal = df::GetPalette(mode);
    BOOL useDark = pal.useDarkDwm ? TRUE : FALSE;

    if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark)))) {
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, &useDark, sizeof(useDark));
    }
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &pal.captionBg, sizeof(pal.captionBg));
}

bool SendThemeToMainWindow(HWND hwnd, df::ThemeMode mode) {
    const bool alreadyPatched = (GetPropW(hwnd, df::kPropPatched) != nullptr);
    const LPARAM flags = ApplyFlags();

    if (alreadyPatched) {
        DWORD_PTR res = 0;
        LRESULT ok = SendMessageTimeoutW(
            hwnd, g_msgApply, static_cast<WPARAM>(mode), flags,
            SMTO_ABORTIFHUNG, 2000, &res
        );
        return (ok != 0);
    }

    if (mode == df::ThemeMode::Restore) return true;

    HMODULE hDll = LoadLibraryW(g_dllPath.c_str());
    if (!hDll) return false;

    bool ok = false;
    auto hookProc = df::LoadProc<HOOKPROC>(hDll, "HookProc");
    if (hookProc) {
        DWORD threadId = GetWindowThreadProcessId(hwnd, nullptr);
        HHOOK hHook = SetWindowsHookExW(WH_CALLWNDPROC, hookProc, hDll, threadId);
        if (hHook) {
            DWORD_PTR res = 0;
            SendMessageTimeoutW(
                hwnd, g_msgApply, static_cast<WPARAM>(mode), flags,
                SMTO_ABORTIFHUNG, 3000, &res
            );
            UnhookWindowsHookEx(hHook);
            ok = (GetPropW(hwnd, df::kPropPatched) != nullptr);
        }
    }

    FreeLibrary(hDll);
    return ok;
}

void ReleasePreloadHook(PreloadInfo& p) {
    if (p.hHook) { UnhookWindowsHookEx(p.hHook); p.hHook = nullptr; }
    if (p.hDll)  { FreeLibrary(p.hDll);          p.hDll  = nullptr; }
}

// Loads the hook DLL while the app is still showing its splash screen. The message is
// queued rather than sent, because the app is busy loading and may not respond for seconds.
void BeginPreload(HWND hwnd, DWORD pid, df::TargetApp app) {
    if (g_preloads.find(pid) != g_preloads.end()) return;

    PreloadInfo p;
    p.hwnd  = hwnd;
    p.tid   = GetWindowThreadProcessId(hwnd, nullptr);
    p.since = GetTickCount64();
    p.hDll  = LoadLibraryW(g_dllPath.c_str());
    if (!p.hDll) return;
    if (auto hookProc = df::LoadProc<HOOKPROC>(p.hDll, "HookProc")) {
        p.hHook = SetWindowsHookExW(WH_CALLWNDPROC, hookProc, p.hDll, p.tid);
    }
    const LPARAM flags = ApplyFlags();
    if (!p.hHook || !SendNotifyMessageW(hwnd, g_msgPreload, static_cast<WPARAM>(LastKnownTheme(app)), flags)) {
        ReleasePreloadHook(p);
        return;
    }
    g_preloads[pid] = p;
    if (g_hSettingsWnd) SetTimer(g_hSettingsWnd, kTimerPreload, kPreloadPollMs, nullptr);
}

void PollPreloads() {
    bool waiting = false;
    const ULONGLONG now = GetTickCount64();
    for (auto it = g_preloads.begin(); it != g_preloads.end();) {
        PreloadInfo& p = it->second;
        if (!p.done) {
            if (GetPropW(p.hwnd, df::kPropPreloaded) != nullptr) {
                p.done = true;
                ReleasePreloadHook(p);
            } else if (!IsWindow(p.hwnd) || now - p.since > kPreloadMaxWaitMs) {
                ReleasePreloadHook(p);
                it = g_preloads.erase(it);
                continue;
            } else {
                waiting = true;
            }
        }
        ++it;
    }
    if (!waiting && g_hSettingsWnd) KillTimer(g_hSettingsWnd, kTimerPreload);
}

BOOL CALLBACK FindThreadWindowProc(HWND hwnd, LPARAM lParam) {
    *reinterpret_cast<HWND*>(lParam) = hwnd;
    return FALSE;
}

// Undoes a preload in a process whose main window was never patched.
void RestorePreloadedThread(const PreloadInfo& p) {
    HWND hwnd = nullptr;
    EnumThreadWindows(p.tid, FindThreadWindowProc, reinterpret_cast<LPARAM>(&hwnd));
    HMODULE hDll = hwnd ? LoadLibraryW(g_dllPath.c_str()) : nullptr;
    if (!hDll) return;
    if (auto hookProc = df::LoadProc<HOOKPROC>(hDll, "HookProc")) {
        if (HHOOK hHook = SetWindowsHookExW(WH_CALLWNDPROC, hookProc, hDll, p.tid)) {
            DWORD_PTR res = 0;
            SendMessageTimeoutW(hwnd, g_msgApply, static_cast<WPARAM>(df::ThemeMode::Restore), 0,
                                SMTO_ABORTIFHUNG, 2000, &res);
            UnhookWindowsHookEx(hHook);
        }
    }
    FreeLibrary(hDll);
}

bool HasPatchedMainForPid(DWORD pid) {
    for (const auto& kv : g_patchedMain) {
        if (kv.second.pid == pid && IsWindow(kv.first)) return true;
    }
    return false;
}

struct DiscoveredWindow {
    HWND           hwnd;
    DWORD          pid;
    df::TargetApp app;
    bool           hasMenu;
};

BOOL CALLBACK CollectAdobeWindowsProc(HWND hwnd, LPARAM lParam) {
    if (!IsWindowVisible(hwnd)) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);

    const df::TargetApp app = GetAdobeAppForPid(pid);
    if (app == df::TargetApp::None) return TRUE;

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CHILD) != 0) return TRUE;

    const bool hasCaption = ((style & WS_CAPTION) == WS_CAPTION);
    const bool wasStripped = (GetPropW(hwnd, df::kPropStrippedCaption) != nullptr);
    if (!hasCaption && !wasStripped) return TRUE;

    auto* out = reinterpret_cast<std::vector<DiscoveredWindow>*>(lParam);
    out->push_back({ hwnd, pid, app, GetMenu(hwnd) != nullptr });
    return TRUE;
}

void ProcessMainWindow(const DiscoveredWindow& w) {
    const bool enabled = g_cfg.IsAppEnabled(w.app);
    auto it = g_patchedMain.find(w.hwnd);

    if (!enabled) {
        g_pendingMain.erase(w.hwnd);
        if (it != g_patchedMain.end() || GetPropW(w.hwnd, df::kPropPatched) != nullptr) {
            SendThemeToMainWindow(w.hwnd, df::ThemeMode::Restore);
            g_patchedMain.erase(w.hwnd);
        }
        return;
    }

    if (it != g_patchedMain.end() && it->second.pid == w.pid) {
        const df::ThemeMode targetMode = ResolveThemeForWindow(w.hwnd, it->second);
        if (ThemeFromProp(w.hwnd, df::kPropAppliedTheme) == targetMode) it->second.appliedMode = targetMode;
        if (it->second.appliedMode != targetMode ||
            it->second.appliedSep  != g_cfg.menuBarSeparator ||
            GetPropW(w.hwnd, df::kPropPatched) == nullptr) {
            if (SendThemeToMainWindow(w.hwnd, targetMode)) {
                it->second.appliedMode = targetMode;
                it->second.appliedSep  = g_cfg.menuBarSeparator;
            }
        }
        return;
    }

    const df::ThemeMode initialMode = LastKnownTheme(w.app);
    ApplyDirectDwmTitleBar(w.hwnd, initialMode);

    HMENU hMenu = GetMenu(w.hwnd);
    const bool menuReady = (hMenu != nullptr && GetMenuItemCount(hMenu) > 0);
    if (!menuReady) {
        const ULONGLONG now = GetTickCount64();
        if (g_pendingMain.find(w.hwnd) == g_pendingMain.end()) {
            g_pendingMain[w.hwnd] = now;
        }
        if (g_hSettingsWnd) SetTimer(g_hSettingsWnd, kTimerScan, kPendingPollMs, nullptr);
        return;
    }

    if (SendThemeToMainWindow(w.hwnd, initialMode)) {
        g_patchedMain[w.hwnd] = { w.pid, w.app, initialMode, initialMode, g_cfg.menuBarSeparator };
        g_pendingMain.erase(w.hwnd);
        if (g_cfg.theme == df::ThemeMode::Auto && g_hSettingsWnd) {
            SetTimer(g_hSettingsWnd, kTimerAutoSettle, kAutoSettleMs, nullptr);
        }
    } else {
        const ULONGLONG now = GetTickCount64();
        if (g_pendingMain.find(w.hwnd) == g_pendingMain.end()) {
            g_pendingMain[w.hwnd] = now;
        }
        if (g_hSettingsWnd) SetTimer(g_hSettingsWnd, kTimerScan, kPendingPollMs, nullptr);
    }
}

void ProcessAuxWindow(const DiscoveredWindow& w) {
    const bool enabled = g_cfg.IsAppEnabled(w.app);
    auto it = g_patchedAux.find(w.hwnd);

    if (!enabled) {
        if (it != g_patchedAux.end()) {
            ApplyDirectDwmTitleBar(w.hwnd, df::ThemeMode::Restore);
            g_patchedAux.erase(w.hwnd);
        }
        return;
    }

    df::ThemeMode targetMode = LastKnownTheme(w.app);
    if (g_cfg.theme == df::ThemeMode::Auto) {
        for (const auto& kv : g_patchedMain) {
            if (kv.second.pid == w.pid) {
                targetMode = CurrentAutoTheme(kv.first, kv.second);
                break;
            }
        }
    }

    if (it == g_patchedAux.end() || it->second.pid != w.pid || it->second.appliedMode != targetMode) {
        ApplyDirectDwmTitleBar(w.hwnd, targetMode);
        if (GetPropW(w.hwnd, df::kPropStrippedCaption) != nullptr) {
            COLORREF borderClr = (targetMode == df::ThemeMode::Light) ? df::colors::kSilver : df::colors::kBorder;
            DwmSetWindowAttribute(w.hwnd, DWMWA_BORDER_COLOR, &borderClr, sizeof(borderClr));
        }
        g_patchedAux[w.hwnd] = { w.pid, w.app, targetMode, targetMode };
    }
    df::TryStripBlankAlertCaption(w.hwnd, targetMode);

    if (!HasPatchedMainForPid(w.pid)) {
        const ULONGLONG now = GetTickCount64();
        auto pit = g_pendingMain.find(w.hwnd);
        if (pit == g_pendingMain.end()) {
            g_pendingMain[w.hwnd] = now;
            if (g_hSettingsWnd) SetTimer(g_hSettingsWnd, kTimerScan, kPendingPollMs, nullptr);
        } else if (now - pit->second < kPendingMaxWaitMs) {
            if (g_hSettingsWnd) SetTimer(g_hSettingsWnd, kTimerScan, kPendingPollMs, nullptr);
        } else {
            g_pendingMain.erase(pit);
        }
    }
}

void ScanAndApplyAll() {
    std::vector<DiscoveredWindow> windows;
    windows.reserve(16);
    EnumWindows(CollectAdobeWindowsProc, reinterpret_cast<LPARAM>(&windows));

    for (const auto& w : windows) {
        if (w.hasMenu) ProcessMainWindow(w);
    }

    for (const auto& w : windows) {
        if (!w.hasMenu) ProcessAuxWindow(w);
    }
}

bool IsAdobeForeground() {
    HWND hFg = GetForegroundWindow();
    if (!hFg) return false;
    DWORD fgPid = 0;
    GetWindowThreadProcessId(hFg, &fgPid);
    const df::TargetApp app = GetAdobeAppForPid(fgPid);
    return (app != df::TargetApp::None && g_cfg.IsAppEnabled(app));
}

void StopThemeWatch();

void EnsureThemeWatchRunning() {
    if (!g_serviceRunning || !g_hSettingsWnd) return;
    if (g_cfg.theme != df::ThemeMode::Auto || g_patchedMain.empty()) return;
    const bool needsSampling = std::any_of(g_patchedMain.begin(), g_patchedMain.end(), [](const auto& kv) {
        return ThemeFromProp(kv.first, df::kPropDetectedTheme) == df::ThemeMode::Auto;
    });
    if (!needsSampling) {
        StopThemeWatch();
        return;
    }
    if (!g_themeWatchActive) {
        // The theme can only change through a click, so look closely right after one.
        const bool fast = GetTickCount64() < g_fastWatchUntil;
        SetTimer(g_hSettingsWnd, kTimerThemeWatch, fast ? kFastWatchMs : kThemeWatchMs, nullptr);
        g_themeWatchActive = true;
    }
}

void StopThemeWatch() {
    if (g_themeWatchActive) {
        if (g_hSettingsWnd) KillTimer(g_hSettingsWnd, kTimerThemeWatch);
        g_themeWatchActive = false;
    }
}

void CheckAutoThemeChanges() {
    if (!g_serviceRunning || g_cfg.theme != df::ThemeMode::Auto || g_patchedMain.empty()) return;

    for (auto& kv : g_patchedMain) {
        HWND hwndMain = kv.first;
        PatchedInfo& info = kv.second;
        if (!IsWindow(hwndMain) || !g_cfg.IsAppEnabled(info.app)) continue;

        const df::ThemeMode targetMode = ResolveThemeForWindow(hwndMain, info);

        if (info.appliedMode != targetMode) {
            const bool live = (ThemeFromProp(hwndMain, df::kPropAppliedTheme) == targetMode);
            if (!live) ApplyDirectDwmTitleBar(hwndMain, targetMode);
            if (live || SendThemeToMainWindow(hwndMain, targetMode)) {
                info.appliedMode = targetMode;
                info.appliedSep  = g_cfg.menuBarSeparator;
            }

            for (auto& akv : g_patchedAux) {
                if (akv.second.pid != info.pid || !IsWindow(akv.first)) continue;
                if (akv.second.appliedMode != targetMode) {
                    ApplyDirectDwmTitleBar(akv.first, targetMode);
                    if (GetPropW(akv.first, df::kPropStrippedCaption) != nullptr) {
                        COLORREF borderClr = (targetMode == df::ThemeMode::Light) ? df::colors::kSilver : df::colors::kBorder;
                        DwmSetWindowAttribute(akv.first, DWMWA_BORDER_COLOR, &borderClr, sizeof(borderClr));
                    }
                    akv.second.appliedMode  = targetMode;
                    akv.second.lastAutoMode = targetMode;
                }
            }
        }
    }
}

void PruneClosedWindows() {
    for (auto it = g_patchedMain.begin(); it != g_patchedMain.end();) {
        it = IsWindow(it->first) ? ++it : g_patchedMain.erase(it);
    }
    for (auto it = g_pendingMain.begin(); it != g_pendingMain.end();) {
        it = IsWindow(it->first) ? ++it : g_pendingMain.erase(it);
    }
    for (auto it = g_patchedAux.begin(); it != g_patchedAux.end();) {
        it = IsWindow(it->first) ? ++it : g_patchedAux.erase(it);
    }

    for (auto it = g_preloads.begin(); it != g_preloads.end();) {
        DWORD exitCode = 0;
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, it->first);
        const bool alive = hProc && GetExitCodeProcess(hProc, &exitCode) && exitCode == STILL_ACTIVE;
        if (hProc) CloseHandle(hProc);
        if (alive) {
            ++it;
        } else {
            ReleasePreloadHook(it->second);
            it = g_preloads.erase(it);
        }
    }

    const ULONGLONG now = GetTickCount64();
    if (now - g_lastPidCacheClear > 30000) {
        g_pidCache.clear();
        g_lastPidCacheClear = now;
    }
}

void CALLBACK WinEventProc(
    HWINEVENTHOOK , DWORD event, HWND hwnd,
    LONG idObject, LONG idChild, DWORD , DWORD
) {
    if (!g_serviceRunning || !hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    const df::TargetApp app = GetAdobeAppForPid(pid);
    if (app == df::TargetApp::None) return;

    if (event == EVENT_SYSTEM_CAPTUREEND) {
        if (g_cfg.theme == df::ThemeMode::Auto && g_cfg.IsAppEnabled(app) && !g_patchedMain.empty()) {
            CheckAutoThemeChanges();
            g_fastWatchUntil = GetTickCount64() + kFastWatchSpanMs;
            StopThemeWatch();
            if (g_hSettingsWnd) {
                SetTimer(g_hSettingsWnd, kTimerAutoSettle, kAutoSettleMs, nullptr);
            }
            EnsureThemeWatchRunning();
        }
        return;
    }

    if ((event == EVENT_OBJECT_CREATE || event == EVENT_OBJECT_SHOW || event == EVENT_SYSTEM_FOREGROUND)
        && g_cfg.IsAppEnabled(app)) {
        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if ((style & WS_CHILD) == 0 && (style & WS_VISIBLE) != 0 && !HasPatchedMainForPid(pid)) {
            BeginPreload(hwnd, pid, app);
        }
        if ((style & WS_CHILD) == 0 &&
            (((style & WS_CAPTION) == WS_CAPTION) || ((style & WS_DLGFRAME) != 0))) {
            df::ThemeMode targetMode = LastKnownTheme(app);
            if (g_cfg.theme == df::ThemeMode::Auto) {
                for (const auto& kv : g_patchedMain) {
                    if (kv.second.pid == pid) {
                        targetMode = CurrentAutoTheme(kv.first, kv.second);
                        break;
                    }
                }
            }

            HMENU hMenu = GetMenu(hwnd);
            bool alreadySame = false;
            if (hMenu != nullptr) {
                auto mit = g_patchedMain.find(hwnd);
                alreadySame = (mit != g_patchedMain.end() && mit->second.pid == pid && mit->second.appliedMode == targetMode);
            } else {
                auto ait = g_patchedAux.find(hwnd);
                alreadySame = (ait != g_patchedAux.end() && ait->second.pid == pid && ait->second.appliedMode == targetMode);
            }

            if (!alreadySame) {
                ApplyDirectDwmTitleBar(hwnd, targetMode);
            }

            static bool s_inDirectInject = false;
            if (hMenu != nullptr && GetMenuItemCount(hMenu) > 0 && IsWindowVisible(hwnd) && !s_inDirectInject) {

                if (GetPropW(hwnd, df::kPropPatched) == nullptr) {
                    s_inDirectInject = true;
                    if (SendThemeToMainWindow(hwnd, targetMode)) {
                        g_patchedMain[hwnd] = { pid, app, targetMode, targetMode, g_cfg.menuBarSeparator };
                        g_pendingMain.erase(hwnd);
                    }
                    s_inDirectInject = false;
                }
            } else if (hMenu == nullptr) {
                g_patchedAux[hwnd] = { pid, app, targetMode, targetMode };
                if (event == EVENT_OBJECT_SHOW || event == EVENT_SYSTEM_FOREGROUND) {
                    df::TryStripBlankAlertCaption(hwnd, targetMode);
                }

                if (!HasPatchedMainForPid(pid)) {
                    const ULONGLONG now = GetTickCount64();
                    if (g_pendingMain.find(hwnd) == g_pendingMain.end()) {
                        g_pendingMain[hwnd] = now;
                    }
                }
            }
        }
    }

    if (g_hSettingsWnd) {
        SetTimer(g_hSettingsWnd, kTimerScan, kCoalesceScanMs, nullptr);
        if (g_cfg.theme == df::ThemeMode::Auto &&
            (event == EVENT_SYSTEM_FOREGROUND || event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_SHOW)) {
            if ((event == EVENT_SYSTEM_FOREGROUND || event == EVENT_OBJECT_HIDE) && !g_patchedMain.empty()) {
                CheckAutoThemeChanges();
            }
            SetTimer(g_hSettingsWnd, kTimerAutoSettle, kAutoSettleMs, nullptr);
            EnsureThemeWatchRunning();
        }
    }
}

void InstallWinEventHooks() {
    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    g_hEvCreate     = SetWinEventHook(EVENT_OBJECT_CREATE,     EVENT_OBJECT_CREATE,     nullptr, WinEventProc, 0, 0, flags);
    g_hEvShow       = SetWinEventHook(EVENT_OBJECT_SHOW,       EVENT_OBJECT_SHOW,       nullptr, WinEventProc, 0, 0, flags);
    g_hEvHide       = SetWinEventHook(EVENT_OBJECT_HIDE,       EVENT_OBJECT_HIDE,       nullptr, WinEventProc, 0, 0, flags);
    g_hEvName       = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, nullptr, WinEventProc, 0, 0, flags);
    g_hEvFg         = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, WinEventProc, 0, 0, flags);
    g_hEvCaptureEnd = SetWinEventHook(EVENT_SYSTEM_CAPTUREEND, EVENT_SYSTEM_CAPTUREEND, nullptr, WinEventProc, 0, 0, flags);
}

void UninstallWinEventHooks() {
    if (g_hEvCreate)     { UnhookWinEvent(g_hEvCreate);     g_hEvCreate     = nullptr; }
    if (g_hEvShow)       { UnhookWinEvent(g_hEvShow);       g_hEvShow       = nullptr; }
    if (g_hEvHide)       { UnhookWinEvent(g_hEvHide);       g_hEvHide       = nullptr; }
    if (g_hEvName)       { UnhookWinEvent(g_hEvName);       g_hEvName       = nullptr; }
    if (g_hEvFg)         { UnhookWinEvent(g_hEvFg);         g_hEvFg         = nullptr; }
    if (g_hEvCaptureEnd) { UnhookWinEvent(g_hEvCaptureEnd); g_hEvCaptureEnd = nullptr; }
}

void RestoreAllPatchedWindows() {
    for (auto& kv : g_preloads) {
        ReleasePreloadHook(kv.second);
        if (kv.second.done && !HasPatchedMainForPid(kv.first)) RestorePreloadedThread(kv.second);
    }
    g_preloads.clear();
    for (const auto& kv : g_patchedMain) {
        if (IsWindow(kv.first)) {
            SendThemeToMainWindow(kv.first, df::ThemeMode::Restore);
        }
    }
    for (const auto& kv : g_patchedAux) {
        if (IsWindow(kv.first)) {
            ApplyDirectDwmTitleBar(kv.first, df::ThemeMode::Restore);
        }
    }
    g_patchedMain.clear();
    g_pendingMain.clear();
    g_patchedAux.clear();
}

bool HasAnyAppEnabled() {
    return g_cfg.premierePro || g_cfg.afterEffects || g_cfg.mediaEncoder || g_cfg.audition;
}

void UpdateServiceButtonsUi(HWND hwnd) {
    const bool canStart = !g_serviceRunning && HasAnyAppEnabled();
    HWND hStart = GetDlgItem(hwnd, IDC_BTN_START);
    HWND hStop  = GetDlgItem(hwnd, IDC_BTN_STOP);
    if (hStart) {
        EnableWindow(hStart, canStart ? TRUE : FALSE);
        if (g_hoveredBtn == hStart && !canStart) g_hoveredBtn = nullptr;
        InvalidateRect(hStart, nullptr, FALSE);
    }
    if (hStop) {
        EnableWindow(hStop, g_serviceRunning ? TRUE : FALSE);
        if (g_hoveredBtn == hStop && !g_serviceRunning) g_hoveredBtn = nullptr;
        InvalidateRect(hStop, nullptr, FALSE);
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

void StartService(HWND hwnd) {
    if (g_serviceRunning || !HasAnyAppEnabled()) return;
    g_serviceRunning = true;
    InstallWinEventHooks();
    ScanAndApplyAll();
    if (IsAdobeForeground()) {
        EnsureThemeWatchRunning();
    }
    SetTimer(hwnd, kTimerHousekeeping, kHousekeepMs, nullptr);
    UpdateServiceButtonsUi(hwnd);
}

void StopService(HWND hwnd) {
    if (!g_serviceRunning) return;
    g_serviceRunning = false;
    KillTimer(hwnd, kTimerScan);
    KillTimer(hwnd, kTimerAutoSettle);
    KillTimer(hwnd, kTimerPreload);
    StopThemeWatch();
    KillTimer(hwnd, kTimerHousekeeping);
    UninstallWinEventHooks();
    RestoreAllPatchedWindows();
    UpdateServiceButtonsUi(hwnd);
}

void RecreateUiFonts() {
    if (g_hUiFont)     { DeleteObject(g_hUiFont);     g_hUiFont     = nullptr; }
    if (g_hStatusFont) { DeleteObject(g_hStatusFont); g_hStatusFont = nullptr; }

    g_hUiFont = CreateFontW(
        -MulDiv(9, static_cast<int>(g_dpi), 72), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
        L"Tahoma"
    );
    g_hStatusFont = CreateFontW(
        -MulDiv(8, static_cast<int>(g_dpi), 72), 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
        L"Tahoma"
    );
}

void ApplySettingsDarkTitleBar(HWND hwnd) {
    BOOL useDark = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark)))) {
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, &useDark, sizeof(useDark));
    }
    COLORREF cap = kUiTitleBg;
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &cap, sizeof(cap));
}

HWND CreateClassicCtrl(
    HWND hParent, const wchar_t* cls, const wchar_t* text,
    DWORD style, int x, int y, int w, int h, int id
) {
    HWND hCtrl = CreateWindowExW(
        0, cls, text, WS_CHILD | WS_VISIBLE | style,
        S(x), S(y), S(w), S(h),
        hParent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr
    );
    if (hCtrl) {

        SetWindowTheme(hCtrl, L"", L"");
        SendMessageW(hCtrl, WM_SETFONT, reinterpret_cast<WPARAM>(g_hUiFont), FALSE);
    }
    return hCtrl;
}

void LayoutSettingsControls(HWND hwnd) {
    struct Spec { int id; int x, y, w, h; };
    static const Spec kLayout[] = {
        { IDC_CHK_PREMIERE,  24,  30, 142, 20 },
        { IDC_CHK_AE,       174,  30, 136, 20 },
        { IDC_CHK_ENCODER,   24,  52, 142, 20 },
        { IDC_CHK_AUDITION, 174,  52, 136, 20 },

        { IDC_CHK_SEPARATOR, 24, 112, 286, 20 },
        { IDC_CHK_STARTUP,   24, 134, 286, 20 },

        { IDC_BTN_START,     12, 174, 152, 28 },
        { IDC_BTN_STOP,     172, 174, 152, 28 },
    };

    for (const auto& s : kLayout) {
        HWND hCtrl = GetDlgItem(hwnd, s.id);
        if (hCtrl) {
            SendMessageW(hCtrl, WM_SETFONT, reinterpret_cast<WPARAM>(g_hUiFont), FALSE);
            MoveWindow(hCtrl, S(s.x), S(s.y), S(s.w), S(s.h), TRUE);
        }
    }
}

void ResizeWindowToClient(HWND hwnd, int clientW, int clientH, bool centerOnScreen) {
    RECT rc = { 0, 0, S(clientW), S(clientH) };
    const DWORD style   = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
    if (g_pAdjustWindowRectExForDpi) {
        g_pAdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, g_dpi);
    } else {
        AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    }

    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;

    if (centerOnScreen) {
        RECT wa = {};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        const int x = wa.left + ((wa.right - wa.left) - winW) / 2;
        const int y = wa.top  + ((wa.bottom - wa.top) - winH) / 2;
        SetWindowPos(hwnd, nullptr, x, y, winW, winH, SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        SetWindowPos(hwnd, nullptr, 0, 0, winW, winH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void SyncControlsFromConfig(HWND hwnd) {
    CheckDlgButton(hwnd, IDC_CHK_PREMIERE,  g_cfg.premierePro      ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_AE,        g_cfg.afterEffects     ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_ENCODER,   g_cfg.mediaEncoder     ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_AUDITION,  g_cfg.audition         ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_SEPARATOR, g_cfg.menuBarSeparator ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_STARTUP,   IsStartupEnabled()     ? BST_CHECKED : BST_UNCHECKED);
    UpdateServiceButtonsUi(hwnd);
}

LRESULT CALLBACK ClassicBtnSubclassProc(
    HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR
) {
    switch (uMsg) {
        case WM_MOUSEMOVE:
            if (IsWindowEnabled(hwnd) && g_hoveredBtn != hwnd) {
                TRACKMOUSEEVENT tme = {};
                tme.cbSize    = sizeof(tme);
                tme.dwFlags   = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                g_hoveredBtn = hwnd;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;

        case WM_MOUSELEAVE:
            if (g_hoveredBtn == hwnd) {
                g_hoveredBtn = nullptr;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;

        case WM_NCDESTROY:
            if (g_hoveredBtn == hwnd) g_hoveredBtn = nullptr;
            RemoveWindowSubclass(hwnd, ClassicBtnSubclassProc, uIdSubclass);
            break;
    }
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

void DrawClassicActionButton(const DRAWITEMSTRUCT* dis, const wchar_t* label) {
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;

    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const bool pressed  = !disabled && ((dis->itemState & ODS_SELECTED) != 0);
    const bool focused  = !disabled && ((dis->itemState & ODS_FOCUS) != 0);
    const bool hovered  = !disabled && (g_hoveredBtn == dis->hwndItem);

    COLORREF bg  = disabled ? kUiBg
                 : (pressed ? kBtnBgPressed : (hovered ? kBtnBgHover : kBtnBg));
    COLORREF txt = disabled ? kUiStatusText
                 : ((pressed || hovered) ? kBtnTextHover : kBtnText);

    HBRUSH hbrFill = CreateSolidBrush(bg);
    FillRect(hdc, &rc, hbrFill);
    DeleteObject(hbrFill);

    if (disabled) {

        HPEN hPen = CreatePen(PS_SOLID, 1, kUiGroupBorder);
        HPEN hOldPen = static_cast<HPEN>(SelectObject(hdc, hPen));
        HBRUSH hOldBr = static_cast<HBRUSH>(SelectObject(hdc, GetStockObject(HOLLOW_BRUSH)));
        Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
        SelectObject(hdc, hOldBr);
        SelectObject(hdc, hOldPen);
        DeleteObject(hPen);
    } else {

        HPEN hPenTL = CreatePen(PS_SOLID, 1, pressed ? kBtnLo : kBtnHi);
        HPEN hPenBR = CreatePen(PS_SOLID, 1, pressed ? kBtnHi : kBtnLo);
        HPEN hOldPen = static_cast<HPEN>(SelectObject(hdc, hPenTL));

        MoveToEx(hdc, rc.left, rc.bottom - 1, nullptr);
        LineTo(hdc, rc.left, rc.top);
        LineTo(hdc, rc.right - 1, rc.top);

        SelectObject(hdc, hPenBR);
        MoveToEx(hdc, rc.right - 1, rc.top, nullptr);
        LineTo(hdc, rc.right - 1, rc.bottom - 1);
        LineTo(hdc, rc.left, rc.bottom - 1);

        SelectObject(hdc, hOldPen);
        DeleteObject(hPenTL);
        DeleteObject(hPenBR);
    }

    RECT rcText = rc;
    if (pressed) OffsetRect(&rcText, 1, 1);

    HFONT    hOldFont = static_cast<HFONT>(SelectObject(hdc, g_hUiFont));
    int      oldBk    = SetBkMode(hdc, TRANSPARENT);
    COLORREF oldClr   = SetTextColor(hdc, txt);

    DrawTextW(hdc, label, -1, &rcText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SetTextColor(hdc, oldClr);
    SetBkMode(hdc, oldBk);
    SelectObject(hdc, hOldFont);

    if (focused) {
        RECT rcFocus = rc;
        InflateRect(&rcFocus, -3, -3);
        DrawFocusRect(hdc, &rcFocus);
    }
}

void DrawDarkGroupFrame(HDC hdc, const wchar_t* title, int x, int y, int w, int h) {
    const int sx = S(x);
    const int sy = S(y);
    const int sw = S(w);
    const int sh = S(h);

    HFONT hOldFont = static_cast<HFONT>(SelectObject(hdc, g_hUiFont));
    SIZE  ts = {};
    GetTextExtentPoint32W(hdc, title, static_cast<int>(wcslen(title)), &ts);

    const int boxTop = sy + ts.cy / 2;
    HPEN hPen    = CreatePen(PS_SOLID, 1, kUiGroupBorder);
    HPEN hOldPen = static_cast<HPEN>(SelectObject(hdc, hPen));
    HBRUSH hOldBr = static_cast<HBRUSH>(SelectObject(hdc, GetStockObject(HOLLOW_BRUSH)));

    Rectangle(hdc, sx, boxTop, sx + sw, sy + sh);

    SelectObject(hdc, hOldBr);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    const int padX = S(4);
    RECT rcLabel = { sx + S(8) - padX, sy, sx + S(8) + ts.cx + padX, sy + ts.cy };
    FillRect(hdc, &rcLabel, g_hbrUiBg);

    int      oldBk  = SetBkMode(hdc, TRANSPARENT);
    COLORREF oldClr = SetTextColor(hdc, kUiText);
    RECT     rcTxt  = { sx + S(8), sy, sx + S(8) + ts.cx + 2, sy + ts.cy };
    DrawTextW(hdc, title, -1, &rcTxt, DT_LEFT | DT_TOP | DT_SINGLELINE);

    SetTextColor(hdc, oldClr);
    SetBkMode(hdc, oldBk);
    SelectObject(hdc, hOldFont);
}

void PaintStatusBar(HWND hwnd, HDC hdc) {
    RECT rcClient = {};
    GetClientRect(hwnd, &rcClient);

    const int barH = S(22);
    RECT rcBar = { 0, rcClient.bottom - barH, rcClient.right, rcClient.bottom };
    FillRect(hdc, &rcBar, g_hbrUiBg);

    HPEN hPen = CreatePen(PS_SOLID, 1, kUiStatusBorder);
    HPEN hOldPen = static_cast<HPEN>(SelectObject(hdc, hPen));
    MoveToEx(hdc, 0, rcBar.top, nullptr);
    LineTo(hdc, rcClient.right, rcBar.top);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    const int dotSize = S(6);
    const int dotX    = S(10);
    const int dotY    = rcBar.top + 1 + ((rcBar.bottom - (rcBar.top + 1)) - dotSize) / 2;
    {
        COLORREF dotClr = g_serviceRunning ? kUiText : kUiStatusText;
        HPEN hDotPen = CreatePen(PS_SOLID, 1, dotClr);
        HPEN hPrevPen = static_cast<HPEN>(SelectObject(hdc, hDotPen));
        HBRUSH hDotBr = g_serviceRunning ? CreateSolidBrush(dotClr) : nullptr;
        HBRUSH hPrevBr = static_cast<HBRUSH>(SelectObject(
            hdc, hDotBr ? static_cast<HGDIOBJ>(hDotBr) : GetStockObject(HOLLOW_BRUSH)));

        Ellipse(hdc, dotX, dotY, dotX + dotSize, dotY + dotSize);

        SelectObject(hdc, hPrevBr);
        SelectObject(hdc, hPrevPen);
        if (hDotBr) DeleteObject(hDotBr);
        DeleteObject(hDotPen);
    }

    HFONT    hOldFont = static_cast<HFONT>(SelectObject(hdc, g_hStatusFont));
    int      oldBk    = SetBkMode(hdc, TRANSPARENT);
    COLORREF oldClr   = SetTextColor(hdc, g_serviceRunning ? kUiText : kUiStatusText);

    const wchar_t* leftText  = g_serviceRunning ? L"Running" : L"Stopped";
    const wchar_t* rightText = g_serviceRunning
        ? L"You can close this window"
        : (HasAnyAppEnabled() ? L"Ready to start" : L"Select at least one app");

    RECT rcLeft = { dotX + dotSize + S(6), rcBar.top + 1, rcClient.right / 2, rcBar.bottom };
    DrawTextW(hdc, leftText, -1, &rcLeft, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SIZE szVersion = {};
    SIZE szSeparator = {};
    constexpr wchar_t kSeparator[] = L"  |  ";
    GetTextExtentPoint32W(hdc, df::kAppVersion, lstrlenW(df::kAppVersion), &szVersion);
    GetTextExtentPoint32W(hdc, kSeparator, lstrlenW(kSeparator), &szSeparator);

    const int textRight = rcClient.right - S(10);
    RECT rcVersion = { textRight - szVersion.cx, rcBar.top + 1, textRight, rcBar.bottom };
    g_rcVersion = { rcVersion.left - S(4), rcVersion.top, rcVersion.right + S(4), rcVersion.bottom };

    SetTextColor(hdc, g_versionHover ? kBtnTextHover : kUiStatusText);
    DrawTextW(hdc, df::kAppVersion, -1, &rcVersion, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    SetTextColor(hdc, kUiStatusText);
    RECT rcSeparator = { rcVersion.left - szSeparator.cx, rcBar.top + 1, rcVersion.left, rcBar.bottom };
    DrawTextW(hdc, kSeparator, -1, &rcSeparator, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    RECT rcRight = { rcClient.right / 2 - S(80), rcBar.top + 1, rcSeparator.left, rcBar.bottom };
    DrawTextW(hdc, rightText, -1, &rcRight, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    SetTextColor(hdc, oldClr);
    SetBkMode(hdc, oldBk);
    SelectObject(hdc, hOldFont);
}

void SetVersionHover(HWND hwnd, bool hover) {
    if (g_versionHover == hover) return;
    g_versionHover = hover;
    InvalidateRect(hwnd, &g_rcVersion, FALSE);
}

void TrimWorkingSet() {
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

void ShowAndFocusSettings(HWND hwnd) {
    SyncControlsFromConfig(hwnd);
    if (!IsWindowVisible(hwnd)) {
        ResizeWindowToClient(hwnd, kClientW, kClientH, true);

        BOOL cloak = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        DwmFlush();
        cloak = FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    } else if (IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }
    SetForegroundWindow(hwnd);
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (g_msgShowUi != 0 && uMsg == g_msgShowUi) {
        ShowAndFocusSettings(hwnd);
        return 0;
    }
    if (g_msgStop != 0 && uMsg == g_msgStop) {
        StopService(hwnd);
        DestroyWindow(hwnd);
        return 0;
    }

    switch (uMsg) {
        case WM_CREATE: {
            g_dpi = QueryDpi(hwnd);
            RecreateUiFonts();
            g_hbrUiBg = CreateSolidBrush(kUiBg);

            ApplySettingsDarkTitleBar(hwnd);

            if (g_msgShowUi) ChangeWindowMessageFilterEx(hwnd, g_msgShowUi, MSGFLT_ALLOW, nullptr);
            if (g_msgStop)   ChangeWindowMessageFilterEx(hwnd, g_msgStop,   MSGFLT_ALLOW, nullptr);

            CreateClassicCtrl(hwnd, L"BUTTON", L"Premiere Pro",  BS_AUTOCHECKBOX | WS_TABSTOP,  24,  30, 142, 20, IDC_CHK_PREMIERE);
            CreateClassicCtrl(hwnd, L"BUTTON", L"After Effects", BS_AUTOCHECKBOX | WS_TABSTOP, 174,  30, 136, 20, IDC_CHK_AE);
            CreateClassicCtrl(hwnd, L"BUTTON", L"Media Encoder", BS_AUTOCHECKBOX | WS_TABSTOP,  24,  52, 142, 20, IDC_CHK_ENCODER);
            CreateClassicCtrl(hwnd, L"BUTTON", L"Audition",      BS_AUTOCHECKBOX | WS_TABSTOP, 174,  52, 136, 20, IDC_CHK_AUDITION);

            CreateClassicCtrl(hwnd, L"BUTTON", L"Show menu bar separator",          BS_AUTOCHECKBOX | WS_TABSTOP, 24, 112, 286, 20, IDC_CHK_SEPARATOR);
            CreateClassicCtrl(hwnd, L"BUTTON", L"Start automatically with Windows", BS_AUTOCHECKBOX | WS_TABSTOP, 24, 134, 286, 20, IDC_CHK_STARTUP);

            HWND hStart = CreateWindowExW(
                0, L"BUTTON", L"Start Service",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                S(12), S(174), S(152), S(28),
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_START)),
                GetModuleHandleW(nullptr), nullptr
            );
            if (hStart) {
                SetWindowSubclass(hStart, ClassicBtnSubclassProc, 1, 0);
            }

            HWND hStop = CreateWindowExW(
                0, L"BUTTON", L"Stop Service",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                S(172), S(174), S(152), S(28),
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_STOP)),
                GetModuleHandleW(nullptr), nullptr
            );
            if (hStop) {
                SetWindowSubclass(hStop, ClassicBtnSubclassProc, 1, 0);
            }

            SyncControlsFromConfig(hwnd);
            ResizeWindowToClient(hwnd, kClientW, kClientH, true);
            return 0;
        }

        case WM_COMMAND: {
            const int id   = LOWORD(wParam);
            const int code = HIWORD(wParam);
            if (code != BN_CLICKED) break;

            bool configChanged = false;
            switch (id) {
                case IDC_CHK_PREMIERE:
                    g_cfg.premierePro = (IsDlgButtonChecked(hwnd, IDC_CHK_PREMIERE) == BST_CHECKED);
                    configChanged = true;
                    break;
                case IDC_CHK_AE:
                    g_cfg.afterEffects = (IsDlgButtonChecked(hwnd, IDC_CHK_AE) == BST_CHECKED);
                    configChanged = true;
                    break;
                case IDC_CHK_ENCODER:
                    g_cfg.mediaEncoder = (IsDlgButtonChecked(hwnd, IDC_CHK_ENCODER) == BST_CHECKED);
                    configChanged = true;
                    break;
                case IDC_CHK_AUDITION:
                    g_cfg.audition = (IsDlgButtonChecked(hwnd, IDC_CHK_AUDITION) == BST_CHECKED);
                    configChanged = true;
                    break;

                case IDC_CHK_SEPARATOR:
                    g_cfg.menuBarSeparator = (IsDlgButtonChecked(hwnd, IDC_CHK_SEPARATOR) == BST_CHECKED);
                    configChanged = true;
                    break;

                case IDC_CHK_STARTUP: {
                    const bool want = (IsDlgButtonChecked(hwnd, IDC_CHK_STARTUP) == BST_CHECKED);
                    if (!SetStartupEnabled(want)) {
                        CheckDlgButton(hwnd, IDC_CHK_STARTUP, IsStartupEnabled() ? BST_CHECKED : BST_UNCHECKED);
                    }
                    break;
                }

                case IDC_BTN_START:
                    StartService(hwnd);
                    return 0;

                case IDC_BTN_STOP:
                    StopService(hwnd);
                    return 0;

                case IDCANCEL:
                    if (g_serviceRunning) {
                        ShowWindow(hwnd, SW_HIDE);
                        TrimWorkingSet();
                    } else {
                        DestroyWindow(hwnd);
                    }
                    return 0;
            }

            if (configChanged) {
                df::SaveConfig(g_cfg, g_configPath);
                if (g_serviceRunning) {
                    if (!HasAnyAppEnabled()) {
                        StopService(hwnd);
                    } else {
                        SetTimer(hwnd, kTimerScan, kCoalesceScanMs, nullptr);
                    }
                } else {
                    UpdateServiceButtonsUi(hwnd);
                }
            }
            return 0;
        }

        case WM_TIMER: {
            if (!g_serviceRunning) return 0;
            if (wParam == kTimerScan) {
                KillTimer(hwnd, kTimerScan);
                ScanAndApplyAll();

                const ULONGLONG now = GetTickCount64();
                for (auto it = g_pendingMain.begin(); it != g_pendingMain.end();) {
                    if (!IsWindow(it->first) || (now - it->second >= kPendingMaxWaitMs)) {
                        it = g_pendingMain.erase(it);
                    } else {
                        ++it;
                    }
                }
                if (!g_pendingMain.empty()) {
                    SetTimer(hwnd, kTimerScan, kPendingPollMs, nullptr);
                }
            } else if (wParam == kTimerAutoSettle) {
                KillTimer(hwnd, kTimerAutoSettle);
                if (g_cfg.theme == df::ThemeMode::Auto) {
                    if (!g_patchedMain.empty()) {
                        CheckAutoThemeChanges();
                    } else {
                        ScanAndApplyAll();
                    }
                }
            } else if (wParam == kTimerPreload) {
                PollPreloads();
            } else if (wParam == kTimerThemeWatch) {
                if (g_cfg.theme != df::ThemeMode::Auto || g_patchedMain.empty() || !IsAdobeForeground()) {
                    StopThemeWatch();
                } else {
                    CheckAutoThemeChanges();
                    if (g_fastWatchUntil != 0 && GetTickCount64() >= g_fastWatchUntil) {
                        g_fastWatchUntil = 0;
                        StopThemeWatch();
                        EnsureThemeWatchRunning();
                    }
                }
            } else if (wParam == kTimerHousekeeping) {
                PruneClosedWindows();
                if (!g_pendingMain.empty()) {
                    ScanAndApplyAll();
                } else if (g_cfg.theme == df::ThemeMode::Auto && IsAdobeForeground()) {
                    CheckAutoThemeChanges();
                    EnsureThemeWatchRunning();
                }
            }
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, kUiText);
            SetBkColor(hdc, kUiBg);
            return reinterpret_cast<INT_PTR>(g_hbrUiBg);
        }

        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (dis) {
                if (dis->CtlID == IDC_BTN_START) {
                    DrawClassicActionButton(dis, L"Start Service");
                    return TRUE;
                }
                if (dis->CtlID == IDC_BTN_STOP) {
                    DrawClassicActionButton(dis, L"Stop Service");
                    return TRUE;
                }
            }
            break;
        }

        case WM_ERASEBKGND: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_hbrUiBg);
            return 1;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            DrawDarkGroupFrame(hdc, L"Applications", 12, 10, 312, 72);
            DrawDarkGroupFrame(hdc, L"Options",      12, 92, 312, 72);
            PaintStatusBar(hwnd, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            const POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            const bool hover = PtInRect(&g_rcVersion, pt) != FALSE;
            if (hover && !g_versionHover) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            SetVersionHover(hwnd, hover);
            return 0;
        }

        case WM_MOUSELEAVE:
            SetVersionHover(hwnd, false);
            return 0;

        case WM_SETCURSOR: {
            POINT pt = {};
            if (reinterpret_cast<HWND>(wParam) == hwnd && LOWORD(lParam) == HTCLIENT &&
                GetCursorPos(&pt) && ScreenToClient(hwnd, &pt) && PtInRect(&g_rcVersion, pt)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        }

        case WM_LBUTTONUP: {
            const POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            if (PtInRect(&g_rcVersion, pt)) {
                ShellExecuteW(hwnd, L"open", df::kReleasesUrl, nullptr, nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }

        case WM_DPICHANGED: {
            g_dpi = HIWORD(wParam);
            RecreateUiFonts();
            LayoutSettingsControls(hwnd);
            auto* prc = reinterpret_cast<const RECT*>(lParam);
            if (prc) {
                SetWindowPos(hwnd, nullptr, prc->left, prc->top,
                             prc->right - prc->left, prc->bottom - prc->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            InvalidateRect(hwnd, nullptr, TRUE);
            return 0;
        }

        case WM_CLOSE:

            if (g_serviceRunning) {
                ShowWindow(hwnd, SW_HIDE);
                TrimWorkingSet();
            } else {
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerScan);
            KillTimer(hwnd, kTimerAutoSettle);
            KillTimer(hwnd, kTimerHousekeeping);
            UninstallWinEventHooks();
            if (g_hUiFont)     { DeleteObject(g_hUiFont);     g_hUiFont     = nullptr; }
            if (g_hStatusFont) { DeleteObject(g_hStatusFont); g_hStatusFont = nullptr; }
            if (g_hbrUiBg)     { DeleteObject(g_hbrUiBg);     g_hbrUiBg     = nullptr; }
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

bool HasArg(const wchar_t* cmdLine, const wchar_t* flag) {
    if (!cmdLine || !flag) return false;

    std::wstring lowerCmd(cmdLine);
    std::wstring lowerFlag(flag);
    std::transform(lowerCmd.begin(), lowerCmd.end(), lowerCmd.begin(), towlower);
    std::transform(lowerFlag.begin(), lowerFlag.end(), lowerFlag.begin(), towlower);
    return lowerCmd.find(lowerFlag) != std::wstring::npos;
}

}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int) {
    const bool startBackground = HasArg(lpCmdLine, L"--background") || HasArg(lpCmdLine, L"/background");
    const bool requestStop     = HasArg(lpCmdLine, L"--stop")       || HasArg(lpCmdLine, L"/stop");

    g_msgApply  = RegisterWindowMessageW(df::kMsgApplyName);
    g_msgPreload = RegisterWindowMessageW(df::kMsgPreloadName);
    g_msgShowUi = RegisterWindowMessageW(df::kMsgShowUiName);
    g_msgStop   = RegisterWindowMessageW(df::kMsgStopName);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, df::kMutexName);
    if (!hMutex) {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND hExisting = FindWindowW(df::kSettingsClass, nullptr);
        if (hExisting) {
            if (requestStop) {
                PostMessageW(hExisting, g_msgStop, 0, 0);
            } else if (!startBackground) {
                DWORD pid = 0;
                GetWindowThreadProcessId(hExisting, &pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(hExisting, g_msgShowUi, 0, 0);
            }
        }
        CloseHandle(hMutex);
        return 0;
    }

    if (requestStop) {
        CloseHandle(hMutex);
        return 0;
    }

    g_dllPath = df::GetExecutableDir() + L"\\" + df::kDllName;
    if (GetFileAttributesW(g_dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::wstring errMsg = std::wstring(df::kDllName) + L" was not found in the application folder.";
        MessageBoxW(
            nullptr,
            errMsg.c_str(),
            df::kAppName,
            MB_ICONERROR | MB_OK
        );
        CloseHandle(hMutex);
        return 1;
    }

    g_configPath = df::ResolveConfigPath();
    df::LoadConfig(g_cfg, g_configPath);
    df::SaveConfig(g_cfg, g_configPath);
    SyncStartupPathIfEnabled();

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = SettingsWndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon         = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(df::kAppIconId), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR
    ));
    wc.hIconSm       = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(df::kAppIconId), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR
    ));
    wc.hbrBackground = CreateSolidBrush(kUiBg);
    wc.lpszClassName = df::kSettingsClass;
    if (!RegisterClassExW(&wc)) {
        CloseHandle(hMutex);
        return 1;
    }

    g_hSettingsWnd = CreateWindowExW(
        0,
        df::kSettingsClass,
        df::kAppName,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 360, 330,
        nullptr, nullptr, hInst, nullptr
    );

    if (!g_hSettingsWnd) {
        CloseHandle(hMutex);
        return 1;
    }

    if (startBackground) {

        if (!HasAnyAppEnabled()) {
            DestroyWindow(g_hSettingsWnd);
            CloseHandle(hMutex);
            return 0;
        }
        StartService(g_hSettingsWnd);
        TrimWorkingSet();
    } else {

        ShowAndFocusSettings(g_hSettingsWnd);
    }

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(g_hSettingsWnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    CloseHandle(hMutex);
    return 0;
}
