#include "Shared.h"
#include <commctrl.h>
#include <uxtheme.h>
#include <unordered_map>

#ifndef WM_UAHDRAWMENU
#define WM_UAHDRAWMENU     0x0091
#endif

#ifndef WM_UAHDRAWMENUITEM
#define WM_UAHDRAWMENUITEM 0x0092
#endif

namespace {

union UAHMENUITEMMETRICS {
    struct { DWORD cx; DWORD cy; } rgsizeBar[2];
    struct { DWORD cx; DWORD cy; } rgsizePopup[4];
};

struct UAHMENUPOPUPMETRICS {
    DWORD rgcx[4];
    DWORD fUpdateMaxWidths : 2;
};

struct UAHMENU {
    HMENU hmenu;
    HDC   hdc;
    DWORD dwFlags;
};

struct UAHMENUITEM {
    int                 iPosition;
    UAHMENUITEMMETRICS  umim;
    UAHMENUPOPUPMETRICS umpm;
};

struct UAHDRAWMENUITEM {
    DRAWITEMSTRUCT dis;
    UAHMENU        um;
    UAHMENUITEM    umi;
};

constexpr UINT_PTR kMainSubclassId  = 0xDF01;
constexpr UINT_PTR kPopupSubclassId = 0xDF02;
constexpr int      kBorderHeight    = 2;

CRITICAL_SECTION g_cs;
bool             g_csInit = false;

df::ThemeMode    g_activeTheme   = df::ThemeMode::Darkest;
df::ThemePalette g_palette       = df::GetPalette(df::ThemeMode::Darkest);
bool              g_showSeparator = false;

HBRUSH g_hbrBg      = nullptr;
HBRUSH g_hbrHover   = nullptr;
HBRUSH g_hbrBorder  = nullptr;
HBRUSH g_hbrPopupBg = nullptr;
HBRUSH g_hbrClassBg = nullptr;
HFONT  g_hFont      = nullptr;
UINT   g_fontDpi    = 0;

std::unordered_map<ATOM, ULONG_PTR> g_origClassBrushes;
std::unordered_map<ATOM, HWND>      g_classSampleHwnds;

HHOOK  g_hCbtHook    = nullptr;
HHOOK  g_hCwpRetHook = nullptr;
UINT   g_msgApply    = 0;

using fnAllowDarkModeForWindow = BOOL(WINAPI*)(HWND, BOOL);
using fnSetPreferredAppMode    = int(WINAPI*)(int);
using fnFlushMenuThemes        = void(WINAPI*)();
using fnGetDpiForWindow        = UINT(WINAPI*)(HWND);
using fnSpiForDpi              = BOOL(WINAPI*)(UINT, UINT, PVOID, UINT, UINT);

fnAllowDarkModeForWindow g_pAllowDarkModeForWindow = nullptr;
fnSetPreferredAppMode    g_pSetPreferredAppMode    = nullptr;
fnFlushMenuThemes        g_pFlushMenuThemes        = nullptr;
fnGetDpiForWindow        g_pGetDpiForWindow        = nullptr;
fnSpiForDpi              g_pSpiForDpi              = nullptr;
bool                     g_apisResolved            = false;

void ResolveDynamicApis() {
    if (g_apisResolved) return;
    g_apisResolved = true;

    HMODULE hUx = GetModuleHandleW(L"uxtheme.dll");
    if (!hUx) {
        hUx = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (hUx) {
        g_pAllowDarkModeForWindow = df::LoadProc<fnAllowDarkModeForWindow>(hUx, MAKEINTRESOURCEA(133));
        g_pSetPreferredAppMode    = df::LoadProc<fnSetPreferredAppMode>(hUx, MAKEINTRESOURCEA(135));
        g_pFlushMenuThemes        = df::LoadProc<fnFlushMenuThemes>(hUx, MAKEINTRESOURCEA(136));
    }

    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    if (hUser) {
        g_pGetDpiForWindow = df::LoadProc<fnGetDpiForWindow>(hUser, "GetDpiForWindow");
        g_pSpiForDpi       = df::LoadProc<fnSpiForDpi>(hUser, "SystemParametersInfoForDpi");
    }
}

UINT QueryWindowDpi(HWND hwnd) {
    if (g_pGetDpiForWindow && hwnd) {
        UINT dpi = g_pGetDpiForWindow(hwnd);
        if (dpi > 0) return dpi;
    }
    HDC hdc = GetDC(nullptr);
    UINT dpi = 96;
    if (hdc) {
        dpi = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSY));
        ReleaseDC(nullptr, hdc);
    }
    return dpi > 0 ? dpi : 96;
}

bool IsAdobeDroverClass(const wchar_t* cls) {
    if (!cls || !cls[0]) return false;
    return (_wcsnicmp(cls, L"DroverLord", 10) == 0 ||
            _wcsnicmp(cls, L"Premiere", 8) == 0 ||
            _wcsnicmp(cls, L"AE_", 3) == 0);
}

void ApplyClassBrushToWindowLocked(HWND hwnd) {
    if (!IsWindow(hwnd) || !g_hbrClassBg) return;
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) <= 0 || !IsAdobeDroverClass(cls)) return;

    ATOM atom = static_cast<ATOM>(GetClassWord(hwnd, GCW_ATOM));
    if (atom == 0) return;

    if (g_origClassBrushes.find(atom) == g_origClassBrushes.end()) {
        g_origClassBrushes[atom] = static_cast<ULONG_PTR>(GetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND));
    }
    g_classSampleHwnds[atom] = hwnd;
    SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(g_hbrClassBg));
}

void UpdateAllTrackedClassBrushesLocked(HBRUSH hNewBrush) {
    HBRUSH hOldClassBrush = g_hbrClassBg;
    g_hbrClassBg = hNewBrush;

    for (auto it = g_classSampleHwnds.begin(); it != g_classSampleHwnds.end();) {
        if (IsWindow(it->second)) {
            if (g_hbrClassBg) {
                SetClassLongPtrW(it->second, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(g_hbrClassBg));
            } else {
                auto oit = g_origClassBrushes.find(it->first);
                if (oit != g_origClassBrushes.end()) {
                    SetClassLongPtrW(it->second, GCLP_HBRBACKGROUND, static_cast<LONG_PTR>(oit->second));
                }
            }
            ++it;
        } else {
            it = g_classSampleHwnds.erase(it);
        }
    }

    if (hOldClassBrush) {
        DeleteObject(hOldClassBrush);
    }
}

void DeleteBrushesLocked() {
    if (g_hbrBg)      { DeleteObject(g_hbrBg);      g_hbrBg      = nullptr; }
    if (g_hbrHover)   { DeleteObject(g_hbrHover);   g_hbrHover   = nullptr; }
    if (g_hbrBorder)  { DeleteObject(g_hbrBorder);  g_hbrBorder  = nullptr; }
    if (g_hbrPopupBg) { DeleteObject(g_hbrPopupBg); g_hbrPopupBg = nullptr; }
}

void RebuildBrushesLocked() {
    DeleteBrushesLocked();
    g_hbrBg      = CreateSolidBrush(g_palette.menuBg);
    g_hbrHover   = CreateSolidBrush(g_palette.menuHover);
    g_hbrBorder  = CreateSolidBrush(g_palette.borderLine);
    g_hbrPopupBg = CreateSolidBrush(g_palette.popupBg);
    UpdateAllTrackedClassBrushesLocked(CreateSolidBrush(g_palette.menuBg));
}

void RefreshMenuFontLocked(UINT dpi) {
    if (dpi == 0) dpi = 96;
    if (g_hFont && g_fontDpi == dpi) return;

    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    BOOL ok = FALSE;
    if (g_pSpiForDpi) {
        ok = g_pSpiForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    }
    if (!ok) {
        ok = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    }
    if (ok) {
        HFONT hNew = CreateFontIndirectW(&ncm.lfMenuFont);
        if (hNew) {
            if (g_hFont) DeleteObject(g_hFont);
            g_hFont   = hNew;
            g_fontDpi = dpi;
        }
    }
}

void CleanupResources() {
    if (!g_csInit) return;
    EnterCriticalSection(&g_cs);
    UpdateAllTrackedClassBrushesLocked(nullptr);
    DeleteBrushesLocked();
    if (g_hFont) {
        DeleteObject(g_hFont);
        g_hFont   = nullptr;
        g_fontDpi = 0;
    }
    LeaveCriticalSection(&g_cs);
}

void ApplyUxthemeProcessMode(df::ThemeMode mode) {
    ResolveDynamicApis();
    int appMode = 0;
    if (mode != df::ThemeMode::Restore) {
        appMode = df::GetPalette(mode).uxthemeAppMode;
    }
    if (g_pSetPreferredAppMode) g_pSetPreferredAppMode(appMode);
    if (g_pFlushMenuThemes)     g_pFlushMenuThemes();
}

void ApplyTitleBarTheme(HWND hwnd, df::ThemeMode mode) {
    if (!IsWindow(hwnd)) return;

    if (mode == df::ThemeMode::Restore) {
        BOOL useDark = FALSE;
        if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark)))) {
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, &useDark, sizeof(useDark));
        }
        COLORREF defColor = DWMWA_COLOR_DEFAULT;
        DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &defColor, sizeof(defColor));
        if (g_pAllowDarkModeForWindow) g_pAllowDarkModeForWindow(hwnd, FALSE);
        RemovePropW(hwnd, df::kPropAppliedTheme);
        return;
    }

    const df::ThemePalette pal = df::GetPalette(mode);
    BOOL useDark = pal.useDarkDwm ? TRUE : FALSE;

    if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark)))) {
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_OLD, &useDark, sizeof(useDark));
    }
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &pal.captionBg, sizeof(pal.captionBg));

    if (g_pAllowDarkModeForWindow) {
        g_pAllowDarkModeForWindow(hwnd, useDark);
    }

    SetPropW(hwnd, df::kPropAppliedTheme, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(mode)));
}

void ApplyTooltipTheme(HWND hwnd, df::ThemeMode mode) {
    if (!IsWindow(hwnd)) return;
    const bool isDark = (mode != df::ThemeMode::Restore && mode != df::ThemeMode::Light);
    if (g_pAllowDarkModeForWindow) {
        g_pAllowDarkModeForWindow(hwnd, isDark ? TRUE : FALSE);
    }

    SetWindowTheme(hwnd, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

int ComputeMenuBorderHeight(HWND hwnd) {
    const UINT dpi = QueryWindowDpi(hwnd);
    int h = MulDiv(kBorderHeight, static_cast<int>(dpi), 96);
    return (h < kBorderHeight) ? kBorderHeight : h;
}

void DrawMenuBottomLine(HWND hwnd) {
    MENUBARINFO mbi = {};
    mbi.cbSize = sizeof(mbi);
    if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) return;

    RECT rcClient = {};
    GetClientRect(hwnd, &rcClient);
    MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&rcClient), 2);

    RECT rcWindow = {};
    GetWindowRect(hwnd, &rcWindow);

    const int left         = rcClient.left - rcWindow.left;
    const int right        = rcClient.right - rcWindow.left;
    const int gapTop       = mbi.rcBar.bottom - rcWindow.top;
    const int gapBottom    = rcClient.top - rcWindow.top;
    const int borderHeight = ComputeMenuBorderHeight(hwnd);

    if (right <= left || gapBottom < borderHeight) return;

    HDC hdc = GetWindowDC(hwnd);
    if (!hdc) return;

    EnterCriticalSection(&g_cs);
    if (g_hbrBg && g_hbrBorder) {
        if (g_showSeparator) {
            const int borderTop = gapBottom - borderHeight;
            if (borderTop > gapTop) {
                RECT rcPad = { left, gapTop, right, borderTop };
                FillRect(hdc, &rcPad, g_hbrBg);
            }
            RECT rcLine = { left, borderTop, right, gapBottom };
            FillRect(hdc, &rcLine, g_hbrBorder);
        } else if (gapBottom > gapTop) {
            RECT rcGap = { left, gapTop, right, gapBottom };
            FillRect(hdc, &rcGap, g_hbrBg);
        }
    }
    LeaveCriticalSection(&g_cs);

    ReleaseDC(hwnd, hdc);
}

LRESULT CALLBACK PopupMenuSubclassProc(
    HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR
) {
    if (uMsg == WM_ERASEBKGND) {
        EnterCriticalSection(&g_cs);
        if (g_activeTheme != df::ThemeMode::Restore &&
            g_palette.useDarkDwm && g_hbrPopupBg != nullptr) {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, g_hbrPopupBg);
            LeaveCriticalSection(&g_cs);
            return 1;
        }
        LeaveCriticalSection(&g_cs);
    } else if (uMsg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, PopupMenuSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

struct ProcessWindowWalkCtx {
    DWORD          pid;
    df::ThemeMode mode;
};

BOOL CALLBACK EnumProcessWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<ProcessWindowWalkCtx*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;

    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);

    if (_wcsicmp(cls, L"tooltips_class32") == 0) {
        ApplyTooltipTheme(hwnd, ctx->mode);
        return TRUE;
    }

    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CAPTION) == WS_CAPTION) {
        ApplyTitleBarTheme(hwnd, ctx->mode);
        if (ctx->mode != df::ThemeMode::Restore) {
            EnterCriticalSection(&g_cs);
            ApplyClassBrushToWindowLocked(hwnd);
            LeaveCriticalSection(&g_cs);
        }
        if (IsWindowVisible(hwnd) && GetMenu(hwnd) != nullptr) {
            DrawMenuBar(hwnd);
            if (ctx->mode != df::ThemeMode::Restore) {
                DrawMenuBottomLine(hwnd);
            }
        }
    }
    return TRUE;
}

LRESULT CALLBACK CbtHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (g_activeTheme != df::ThemeMode::Restore) {
        if (nCode == HCBT_CREATEWND) {
            HWND hwnd = reinterpret_cast<HWND>(wParam);
            auto* pCreate = reinterpret_cast<CBT_CREATEWNDW*>(lParam);
            wchar_t cls[64] = {};
            bool isSpecial = false;
            if (GetClassNameW(hwnd, cls, 64) > 0) {
                if (wcscmp(cls, L"#32768") == 0) {
                    isSpecial = true;
                    if (g_palette.useDarkDwm) {
                        if (g_pAllowDarkModeForWindow) g_pAllowDarkModeForWindow(hwnd, TRUE);
                        SetWindowSubclass(hwnd, PopupMenuSubclassProc, kPopupSubclassId, 0);
                    }
                } else if (_wcsicmp(cls, L"tooltips_class32") == 0) {
                    isSpecial = true;
                    ApplyTooltipTheme(hwnd, g_activeTheme);
                }
            }

            if (!isSpecial && pCreate && pCreate->lpcs) {
                EnterCriticalSection(&g_cs);
                ApplyClassBrushToWindowLocked(hwnd);
                LeaveCriticalSection(&g_cs);
            }
        } else if (nCode == HCBT_ACTIVATE) {
            HWND hwnd = reinterpret_cast<HWND>(wParam);
            const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            if ((style & WS_CAPTION) == WS_CAPTION) {
                HANDLE prev = GetPropW(hwnd, df::kPropAppliedTheme);
                if (reinterpret_cast<INT_PTR>(prev) != static_cast<INT_PTR>(g_activeTheme)) {
                    ApplyTitleBarTheme(hwnd, g_activeTheme);
                }
            }
        }
    }
    return CallNextHookEx(g_hCbtHook, nCode, wParam, lParam);
}

LRESULT CALLBACK CallWndRetHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    static thread_local bool s_inCwpRet = false;

    if (nCode == HC_ACTION && !s_inCwpRet && g_activeTheme != df::ThemeMode::Restore) {
        auto* ret = reinterpret_cast<const CWPRETSTRUCT*>(lParam);
        if (ret && (ret->message == WM_WINDOWPOSCHANGING || ret->message == WM_WINDOWPOSCHANGED)) {
            auto* wp = reinterpret_cast<const WINDOWPOS*>(ret->lParam);
            if (wp && (wp->flags & SWP_SHOWWINDOW) && ret->hwnd) {
                const LONG_PTR style = GetWindowLongPtrW(ret->hwnd, GWL_STYLE);
                if ((style & WS_CHILD) == 0 && (style & WS_CAPTION) == WS_CAPTION) {
                    s_inCwpRet = true;
                    HANDLE prev = GetPropW(ret->hwnd, df::kPropAppliedTheme);
                    if (reinterpret_cast<INT_PTR>(prev) != static_cast<INT_PTR>(g_activeTheme)) {
                        ApplyTitleBarTheme(ret->hwnd, g_activeTheme);
                    }

                    if (ret->message == WM_WINDOWPOSCHANGED) {
                        df::TryStripBlankAlertCaption(ret->hwnd, g_activeTheme);
                    }
                    s_inCwpRet = false;
                }
            }
        }
    }
    return CallNextHookEx(g_hCwpRetHook, nCode, wParam, lParam);
}

void EnsureCbtHookInstalled() {
    const DWORD tid = GetCurrentThreadId();
    if (!g_hCbtHook) {
        g_hCbtHook = SetWindowsHookExW(WH_CBT, CbtHookProc, nullptr, tid);
    }
    if (!g_hCwpRetHook) {
        g_hCwpRetHook = SetWindowsHookExW(WH_CALLWNDPROCRET, CallWndRetHookProc, nullptr, tid);
    }
}

void RemoveCbtHook() {
    if (g_hCwpRetHook) {
        UnhookWindowsHookEx(g_hCwpRetHook);
        g_hCwpRetHook = nullptr;
    }
    if (g_hCbtHook) {
        UnhookWindowsHookEx(g_hCbtHook);
        g_hCbtHook = nullptr;
    }
}

LRESULT CALLBACK DarkMenuSubclassProc(
    HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR
);

void ApplyThemeInProcess(HWND hwndMain, df::ThemeMode mode, bool showSeparator) {
    ResolveDynamicApis();

    if (mode == df::ThemeMode::Restore) {
        EnterCriticalSection(&g_cs);
        g_activeTheme = df::ThemeMode::Restore;
        UpdateAllTrackedClassBrushesLocked(nullptr);
        LeaveCriticalSection(&g_cs);

        RemoveCbtHook();
        ApplyUxthemeProcessMode(df::ThemeMode::Restore);

        ProcessWindowWalkCtx ctx = { GetCurrentProcessId(), df::ThemeMode::Restore };
        EnumWindows(EnumProcessWindowsProc, reinterpret_cast<LPARAM>(&ctx));

        RemovePropW(hwndMain, df::kPropPatched);
        RemoveWindowSubclass(hwndMain, DarkMenuSubclassProc, kMainSubclassId);

        DrawMenuBar(hwndMain);
        return;
    }

    if (mode == df::ThemeMode::Auto) {
        mode = df::ThemeMode::Darkest;
    }

    EnterCriticalSection(&g_cs);
    g_activeTheme   = mode;
    g_palette       = df::GetPalette(mode);
    g_showSeparator = showSeparator;
    RebuildBrushesLocked();
    RefreshMenuFontLocked(QueryWindowDpi(hwndMain));
    LeaveCriticalSection(&g_cs);

    ApplyUxthemeProcessMode(mode);
    EnsureCbtHookInstalled();

    if (GetMenu(hwndMain) != nullptr) {
        SetWindowSubclass(hwndMain, DarkMenuSubclassProc, kMainSubclassId, 0);
    }

    SetPropW(hwndMain, df::kPropPatched, reinterpret_cast<HANDLE>(1));

    ProcessWindowWalkCtx ctx = { GetCurrentProcessId(), mode };
    EnumWindows(EnumProcessWindowsProc, reinterpret_cast<LPARAM>(&ctx));
}

LRESULT CALLBACK DarkMenuSubclassProc(
    HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR
) {
    if (g_msgApply != 0 && uMsg == g_msgApply) {
        const auto mode = static_cast<df::ThemeMode>(wParam);
        const bool showSeparator = (lParam & df::kApplyFlagShowSeparator) != 0;
        ApplyThemeInProcess(hwnd, mode, showSeparator);
        return 1;
    }

    if (g_activeTheme == df::ThemeMode::Restore) {
        if (uMsg == WM_NCDESTROY) {
            RemoveWindowSubclass(hwnd, DarkMenuSubclassProc, uIdSubclass);
        }
        return DefSubclassProc(hwnd, uMsg, wParam, lParam);
    }

    switch (uMsg) {
        case WM_UAHDRAWMENU: {
            auto* pUDM = reinterpret_cast<UAHMENU*>(lParam);
            MENUBARINFO mbi = {};
            mbi.cbSize = sizeof(mbi);
            if (GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) {
                RECT rcWindow = {};
                GetWindowRect(hwnd, &rcWindow);

                RECT rc = mbi.rcBar;
                OffsetRect(&rc, -rcWindow.left, -rcWindow.top);
                rc.top -= 1;

                EnterCriticalSection(&g_cs);
                if (g_hbrBg) FillRect(pUDM->hdc, &rc, g_hbrBg);
                LeaveCriticalSection(&g_cs);
            }
            return 0;
        }

        case WM_UAHDRAWMENUITEM: {
            auto* pUDMI = reinterpret_cast<UAHDRAWMENUITEM*>(lParam);

            wchar_t text[256] = {};
            MENUITEMINFOW mii = {};
            mii.cbSize     = sizeof(mii);
            mii.fMask      = MIIM_STRING;
            mii.dwTypeData = text;
            mii.cch        = 256;
            GetMenuItemInfoW(pUDMI->um.hmenu, pUDMI->umi.iPosition, TRUE, &mii);

            const UINT state      = pUDMI->dis.itemState;
            const bool isHot      = (state & (ODS_HOTLIGHT | ODS_SELECTED)) != 0;
            const bool isDisabled = (state & (ODS_DISABLED | ODS_GRAYED | ODS_INACTIVE)) != 0;

            RECT rcItem = pUDMI->dis.rcItem;
            RECT rcClient = {};
            GetClientRect(hwnd, &rcClient);
            MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&rcClient), 2);
            RECT rcWindow = {};
            GetWindowRect(hwnd, &rcWindow);
            const int borderTop = (rcClient.top - rcWindow.top) - ComputeMenuBorderHeight(hwnd);

            DWORD flags = DT_CENTER | DT_SINGLELINE | DT_VCENTER;
            if (state & ODS_NOACCEL) flags |= DT_HIDEPREFIX;

            EnterCriticalSection(&g_cs);
            RECT rcFill = rcItem;
            if (g_showSeparator && borderTop > rcFill.top && borderTop < rcFill.bottom) {
                rcFill.bottom = borderTop;
            }

            HBRUSH   hbrItem   = isHot ? g_hbrHover : g_hbrBg;
            HFONT    hFont     = g_hFont;
            COLORREF textColor = isDisabled
                ? g_palette.menuTextDim
                : (isHot ? g_palette.menuTextHover : g_palette.menuText);

            if (hbrItem) FillRect(pUDMI->um.hdc, &rcFill, hbrItem);

            HFONT    hOldFont   = hFont ? static_cast<HFONT>(SelectObject(pUDMI->um.hdc, hFont)) : nullptr;
            int      oldBkMode  = SetBkMode(pUDMI->um.hdc, TRANSPARENT);
            COLORREF oldTextClr = SetTextColor(pUDMI->um.hdc, textColor);

            DrawTextW(pUDMI->um.hdc, text, -1, &rcFill, flags);

            if (g_showSeparator && g_hbrBorder && borderTop > rcItem.top && rcItem.bottom > borderTop) {
                RECT rcSep = { rcItem.left, borderTop, rcItem.right, rcItem.bottom };
                FillRect(pUDMI->um.hdc, &rcSep, g_hbrBorder);
            }

            SetTextColor(pUDMI->um.hdc, oldTextClr);
            SetBkMode(pUDMI->um.hdc, oldBkMode);
            if (hOldFont) SelectObject(pUDMI->um.hdc, hOldFont);
            LeaveCriticalSection(&g_cs);
            return 0;
        }

        case WM_NCPAINT:
        case WM_NCACTIVATE: {
            LRESULT lr = DefSubclassProc(hwnd, uMsg, wParam, lParam);
            DrawMenuBottomLine(hwnd);
            return lr;
        }

        case WM_DPICHANGED: {
            LRESULT lr = DefSubclassProc(hwnd, uMsg, wParam, lParam);
            const UINT newDpi = HIWORD(wParam);
            EnterCriticalSection(&g_cs);
            RefreshMenuFontLocked(newDpi);
            LeaveCriticalSection(&g_cs);
            DrawMenuBar(hwnd);
            DrawMenuBottomLine(hwnd);
            return lr;
        }

        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED: {
            LRESULT lr = DefSubclassProc(hwnd, uMsg, wParam, lParam);
            if (uMsg == WM_THEMECHANGED || wParam == SPI_SETNONCLIENTMETRICS || wParam == 0) {
                EnterCriticalSection(&g_cs);
                RefreshMenuFontLocked(QueryWindowDpi(hwnd));
                LeaveCriticalSection(&g_cs);
                ApplyTitleBarTheme(hwnd, g_activeTheme);
                DrawMenuBar(hwnd);
                DrawMenuBottomLine(hwnd);
            }
            return lr;
        }

        case WM_NCDESTROY: {
            RemovePropW(hwnd, df::kPropPatched);
            RemovePropW(hwnd, df::kPropAppliedTheme);
            RemoveWindowSubclass(hwnd, DarkMenuSubclassProc, uIdSubclass);
            break;
        }
    }

    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

}

extern "C" __declspec(dllexport)
LRESULT CALLBACK HookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (g_msgApply == 0) {
        g_msgApply = RegisterWindowMessageW(df::kMsgApplyName);
    }

    if (nCode == HC_ACTION) {
        auto* pCwp = reinterpret_cast<CWPSTRUCT*>(lParam);
        if (pCwp->message == g_msgApply) {

            HMODULE hSelf = nullptr;
            GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(&HookProc),
                &hSelf
            );

            const auto mode = static_cast<df::ThemeMode>(pCwp->wParam);
            const bool showSeparator = (pCwp->lParam & df::kApplyFlagShowSeparator) != 0;
            if (GetMenu(pCwp->hwnd) != nullptr && mode != df::ThemeMode::Restore) {

                SetWindowSubclass(pCwp->hwnd, DarkMenuSubclassProc, kMainSubclassId, 0);
            } else {
                ApplyThemeInProcess(pCwp->hwnd, mode, showSeparator);
            }
        }
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hModule);
            InitializeCriticalSection(&g_cs);
            g_csInit = true;
            g_msgApply = RegisterWindowMessageW(df::kMsgApplyName);
            break;

        case DLL_PROCESS_DETACH:

            if (reserved == nullptr) {
                RemoveCbtHook();
                CleanupResources();
                if (g_csInit) {
                    DeleteCriticalSection(&g_cs);
                    g_csInit = false;
                }
            }
            break;
    }
    return TRUE;
}
