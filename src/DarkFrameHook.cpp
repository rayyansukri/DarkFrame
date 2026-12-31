#include "Shared.h"
#include <commctrl.h>
#include <uxtheme.h>
#include <cstdint>
#include <cstdlib>
#include <unordered_map>

#ifndef WM_UAHDRAWMENU
#define WM_UAHDRAWMENU     0x0091
#endif

#ifndef WM_UAHDRAWMENUITEM
#define WM_UAHDRAWMENUITEM 0x0092
#endif

#ifndef MN_SELECTITEM
#define MN_SELECTITEM      0x01E5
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
constexpr UINT_PTR kThemeSubclassId = 0xDF03;
constexpr int      kBorderHeight    = 2;

CRITICAL_SECTION g_cs;
bool             g_csInit = false;

df::ThemeMode    g_activeTheme   = df::ThemeMode::Darkest;
df::ThemePalette g_palette       = df::GetPalette(df::ThemeMode::Darkest);
bool              g_showSeparator = false;
bool              g_autoTheme     = false;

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
HMODULE g_hSelfModule = nullptr;
HWND   g_hwndMain    = nullptr;
HWND   g_themeBar = nullptr;
bool   g_borrowingStyle = false;
DWORD  g_hookTid     = 0;
UINT   g_msgApply    = 0;
UINT   g_msgPreload  = 0;

using fnAllowDarkModeForWindow = BOOL(WINAPI*)(HWND, BOOL);
using fnSetPreferredAppMode    = int(WINAPI*)(int);
using fnFlushMenuThemes        = void(WINAPI*)();

fnAllowDarkModeForWindow g_pAllowDarkModeForWindow = nullptr;
fnSetPreferredAppMode    g_pSetPreferredAppMode    = nullptr;
fnFlushMenuThemes        g_pFlushMenuThemes        = nullptr;
bool                     g_apisResolved            = false;

void ResolveDynamicApis() {
    if (g_apisResolved) return;
    g_apisResolved = true;

    HMODULE hUx = GetModuleHandleW(L"uxtheme.dll");
    if (hUx) {
        g_pAllowDarkModeForWindow = df::LoadProc<fnAllowDarkModeForWindow>(hUx, MAKEINTRESOURCEA(133));
        g_pSetPreferredAppMode    = df::LoadProc<fnSetPreferredAppMode>(hUx, MAKEINTRESOURCEA(135));
        g_pFlushMenuThemes        = df::LoadProc<fnFlushMenuThemes>(hUx, MAKEINTRESOURCEA(136));
    }
}

UINT QueryWindowDpi(HWND hwnd) {
    if (hwnd) {
        UINT dpi = GetDpiForWindow(hwnd);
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

// The main window's class name differs per app and version ("Premiere Pro", "Adobe Media
// Encoder 2027"), but it is always the top-level window that owns the menu bar.
bool IsAdobeAppWindow(HWND hwnd, const wchar_t* cls) {
    if (IsAdobeDroverClass(cls)) return true;
    return (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) == 0 && GetMenu(hwnd) != nullptr;
}

void ApplyClassBrushToWindowLocked(HWND hwnd, bool ownsMenu = false) {
    if (!IsWindow(hwnd) || !g_hbrClassBg) return;
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) <= 0 || (!ownsMenu && !IsAdobeAppWindow(hwnd, cls))) return;

    ATOM atom = static_cast<ATOM>(GetClassWord(hwnd, GCW_ATOM));
    if (atom == 0) return;

    if (g_origClassBrushes.find(atom) == g_origClassBrushes.end()) {
        g_origClassBrushes[atom] = static_cast<ULONG_PTR>(GetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND));
    }
    g_classSampleHwnds[atom] = hwnd;
    SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(g_hbrClassBg));
}

bool IsOwnWindowOfClass(HWND hwnd, ATOM atom) {
    DWORD pid = 0;
    return IsWindow(hwnd) && GetWindowThreadProcessId(hwnd, &pid) != 0 && pid == GetCurrentProcessId() &&
           static_cast<ATOM>(GetClassWord(hwnd, GCW_ATOM)) == atom;
}

struct ClassWindowSearch {
    ATOM atom  = 0;
    HWND found = nullptr;
};

BOOL CALLBACK FindChildOfClassProc(HWND hwnd, LPARAM lParam) {
    auto* search = reinterpret_cast<ClassWindowSearch*>(lParam);
    if (IsOwnWindowOfClass(hwnd, search->atom)) search->found = hwnd;
    return search->found == nullptr;
}

BOOL CALLBACK FindWindowOfClassProc(HWND hwnd, LPARAM lParam) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    if (FindChildOfClassProc(hwnd, lParam)) EnumChildWindows(hwnd, FindChildOfClassProc, lParam);
    return reinterpret_cast<ClassWindowSearch*>(lParam)->found == nullptr;
}

void UpdateAllTrackedClassBrushesLocked(HBRUSH hNewBrush) {
    HBRUSH hOldClassBrush = g_hbrClassBg;
    g_hbrClassBg = hNewBrush;
    bool oldBrushInUse = false;

    for (auto& kv : g_classSampleHwnds) {
        // The last window seen may be a dialog that has closed since, while others of its class live on.
        if (!IsOwnWindowOfClass(kv.second, kv.first)) {
            ClassWindowSearch search;
            search.atom = kv.first;
            EnumWindows(FindWindowOfClassProc, reinterpret_cast<LPARAM>(&search));
            if (!search.found) {
                oldBrushInUse = true;
                continue;
            }
            kv.second = search.found;
        }
        const LONG_PTR brush = g_hbrClassBg ? reinterpret_cast<LONG_PTR>(g_hbrClassBg)
                                            : static_cast<LONG_PTR>(g_origClassBrushes[kv.first]);
        SetClassLongPtrW(kv.second, GCLP_HBRBACKGROUND, brush);
    }

    if (hOldClassBrush && !oldBrushInUse) {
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
    BOOL ok = SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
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

// Read-only text boxes in Adobe's dialogs (New Sequence, System Info) are plain Windows
// controls, whose scroll bars stay white. Only the scroll bar changes; Adobe colours the text.
bool HasNativeScrollBar(HWND hwnd, HWND parent, LONG_PTR style) {
    if ((style & WS_CHILD) == 0 || (style & (WS_VSCROLL | WS_HSCROLL)) == 0) return false;
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) <= 0) return false;
    if (_wcsicmp(cls, L"Edit") != 0 && _wcsicmp(cls, L"ListBox") != 0) return false;
    return GetClassNameW(parent, cls, 64) > 0 && _wcsnicmp(cls, L"DroverLord", 10) == 0;
}

void ApplyScrollBarTheme(HWND hwnd, df::ThemeMode mode) {
    const bool isDark = (mode != df::ThemeMode::Restore && mode != df::ThemeMode::Light);
    if (g_pAllowDarkModeForWindow) g_pAllowDarkModeForWindow(hwnd, isDark ? TRUE : FALSE);
    SetWindowTheme(hwnd, isDark ? L"DarkMode_Explorer" : nullptr, nullptr);
}

BOOL CALLBACK ThemeScrollBarsProc(HWND hwnd, LPARAM lParam) {
    if (HasNativeScrollBar(hwnd, GetAncestor(hwnd, GA_PARENT), GetWindowLongPtrW(hwnd, GWL_STYLE))) {
        ApplyScrollBarTheme(hwnd, static_cast<df::ThemeMode>(lParam));
    }
    return TRUE;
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

inline uint32_t ColorRefToBgra(COLORREF c) {
    return (static_cast<uint32_t>(GetRValue(c)) << 16) |
           (static_cast<uint32_t>(GetGValue(c)) << 8)  |
           static_cast<uint32_t>(GetBValue(c));
}

inline COLORREF BgraToColorRef(uint32_t p) {
    return RGB((p >> 16) & 0xFF, (p >> 8) & 0xFF, p & 0xFF);
}

inline bool IsNearColor(COLORREF a, COLORREF b, int tol) {
    return std::abs(static_cast<int>(GetRValue(a)) - static_cast<int>(GetRValue(b))) <= tol &&
           std::abs(static_cast<int>(GetGValue(a)) - static_cast<int>(GetGValue(b))) <= tol &&
           std::abs(static_cast<int>(GetBValue(a)) - static_cast<int>(GetBValue(b))) <= tol;
}

inline int ColorLuminance(COLORREF c) {
    return (static_cast<int>(GetRValue(c)) +
            static_cast<int>(GetGValue(c)) +
            static_cast<int>(GetBValue(c))) / 3;
}

void PatchScrollStrip(
    HDC hdc, int winW, int stripY, int stripH,
    int ncLeft, int ncRight, bool isTop,
    bool isDark, const df::ThemePalette& pal
) {
    if (winW <= ncLeft + ncRight + 4 || stripH <= 4) return;

    // While scrolling, Windows draws an arrow box taller than the strip, so it spills
    // into the item area. Capture that side as well.
    const int spill = stripH;
    const int capY  = isTop ? stripY : (stripY - spill);
    const int capH  = stripH + spill;
    const int strip0 = isTop ? 0 : spill;

    const COLORREF sysMenuBg   = GetSysColor(COLOR_MENU);
    const COLORREF sysHiLight  = GetSysColor(COLOR_3DHILIGHT);
    const COLORREF sysMenuText = GetSysColor(COLOR_MENUTEXT);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = winW;
    bmi.bmiHeader.biHeight      = -capH;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    HDC memDC = CreateCompatibleDC(hdc);
    if (!memDC) return;

    HBITMAP hBmp = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
    if (!hBmp || !pBits) {
        if (hBmp) DeleteObject(hBmp);
        DeleteDC(memDC);
        return;
    }

    HGDIOBJ hOldBmp = SelectObject(memDC, hBmp);
    const BOOL copied = BitBlt(memDC, 0, 0, winW, capH, hdc, 0, capY, SRCCOPY);
    if (!copied) {
        SelectObject(memDC, hOldBmp);
        DeleteObject(hBmp);
        DeleteDC(memDC);
        return;
    }

    auto* px = static_cast<uint32_t*>(pBits);
    const int borderY = isTop ? 0 : (capH - 1);
    const int scanY0  = isTop ? 1 : strip0;
    const int scanY1  = isTop ? stripH : (capH - 1);
    const int sampleY = scanY0 + (scanY1 - scanY0) / 2;

    COLORREF stripBg = pal.popupBg;
    bool sampledStripBg = false;
    bool allMatchedSysMenu = true;
    const int sampleXs[3] = {
        winW / 2,
        winW - ncRight - 4,
        ncLeft + 4,
    };
    for (int sx : sampleXs) {
        if (sx <= 0 || sx >= winW - 1) continue;
        const COLORREF c = BgraToColorRef(px[sampleY * winW + sx]);
        if (!IsNearColor(c, sysMenuBg, 4)) {
            allMatchedSysMenu = false;
            const int lum = ColorLuminance(c);
            if ((isDark && lum < 120) || (!isDark && lum > 150)) {
                stripBg = c;
                sampledStripBg = true;
                break;
            }
        }
    }

    if (!sampledStripBg && !isDark && allMatchedSysMenu) {
        SelectObject(memDC, hOldBmp);
        DeleteObject(hBmp);
        DeleteDC(memDC);
        return;
    }

    if (IsNearColor(stripBg, sysMenuBg, 4)) {
        SelectObject(memDC, hOldBmp);
        DeleteObject(hBmp);
        DeleteDC(memDC);
        return;
    }

    int boxX0 = winW;
    int boxX1 = -1;
    int boxY0 = capH;
    int boxY1 = -1;
    int matchCount = 0;

    for (int y = scanY0; y < scanY1; ++y) {
        const uint32_t* row = px + y * winW;
        for (int x = 1; x < winW - 1; ++x) {
            const COLORREF c = BgraToColorRef(row[x]);
            if (IsNearColor(c, sysMenuBg, 4)) {
                if (x < boxX0) boxX0 = x;
                if (x > boxX1) boxX1 = x;
                if (y < boxY0) boxY0 = y;
                if (y > boxY1) boxY1 = y;
                ++matchCount;
            }
        }
    }

    if (matchCount < 16 || (boxX1 - boxX0) < 4 || (boxY1 - boxY0) < 4) {
        SelectObject(memDC, hOldBmp);
        DeleteObject(hBmp);
        DeleteDC(memDC);
        return;
    }

    const uint32_t bgBgra       = ColorRefToBgra(stripBg);
    const uint32_t enabledBgra  = ColorRefToBgra(pal.menuText);
    const uint32_t disabledBgra = ColorRefToBgra(isDark ? RGB(109, 109, 109) : RGB(160, 160, 160));

    for (int y = boxY0; y <= boxY1; ++y) {
        uint32_t* row = px + y * winW;
        for (int x = boxX0; x <= boxX1; ++x) {
            const COLORREF c = BgraToColorRef(row[x]);
            const uint32_t alpha = row[x] & 0xFF000000u;
            if (IsNearColor(c, sysMenuBg, 6) || IsNearColor(c, sysHiLight, 6)) {
                row[x] = alpha | bgBgra;
            } else if (isDark) {
                const int lum = ColorLuminance(c);
                if (IsNearColor(c, sysMenuText, 40) || lum < 80) {
                    row[x] = alpha | enabledBgra;
                } else {
                    row[x] = alpha | disabledBgra;
                }
            } else {
                if (IsNearColor(c, sysMenuText, 40)) {
                    row[x] = alpha | enabledBgra;
                }
            }
        }
    }

    int blitY0 = boxY0;
    int blitY1 = boxY1;

    const int spillStep = isTop ? 1 : -1;
    for (int y = isTop ? stripH : (strip0 - 1); y >= 0 && y < capH; y += spillStep) {
        uint32_t* row = px + y * winW;
        int light = 0;
        for (int x = boxX0; x <= boxX1; ++x) {
            const COLORREF c = BgraToColorRef(row[x]);
            if (IsNearColor(c, sysMenuBg, 6) || IsNearColor(c, sysHiLight, 6)) ++light;
        }
        if (light * 2 < boxX1 - boxX0 + 1) break;
        for (int x = boxX0; x <= boxX1; ++x) {
            const COLORREF c = BgraToColorRef(row[x]);
            if (IsNearColor(c, sysMenuBg, 6) || IsNearColor(c, sysHiLight, 6)) {
                row[x] = (row[x] & 0xFF000000u) | bgBgra;
            }
        }
        if (y < blitY0) blitY0 = y;
        if (y > blitY1) blitY1 = y;
    }

    bool hasBorderClr = false;
    COLORREF borderClr = pal.borderLine;
    const int borderXs[5] = {
        winW / 2,
        boxX1 + 6,
        boxX0 - 6,
        winW - ncRight - 8,
        ncLeft + 8,
    };
    for (int bx : borderXs) {
        if (bx < ncLeft + 4 || bx >= winW - ncRight - 4) continue;
        if (bx >= boxX0 && bx <= boxX1) continue;
        const COLORREF c = BgraToColorRef(px[borderY * winW + bx]);
        if (!IsNearColor(c, sysMenuBg, 4)) {
            borderClr = c;
            hasBorderClr = true;
            break;
        }
    }

    if (hasBorderClr) {
        const uint32_t borderBgra = ColorRefToBgra(borderClr);
        uint32_t* borderRow = px + borderY * winW;
        bool healedBorder = false;
        for (int x = boxX0; x <= boxX1; ++x) {
            const COLORREF c = BgraToColorRef(borderRow[x]);
            if (IsNearColor(c, sysMenuBg, 6) || IsNearColor(c, sysHiLight, 6)) {
                borderRow[x] = (borderRow[x] & 0xFF000000u) | borderBgra;
                healedBorder = true;
            }
        }
        if (healedBorder) {
            if (borderY < blitY0) blitY0 = borderY;
            if (borderY > blitY1) blitY1 = borderY;
        }
    }

    BitBlt(
        hdc,
        boxX0,
        capY + blitY0,
        boxX1 - boxX0 + 1,
        blitY1 - blitY0 + 1,
        memDC,
        boxX0,
        blitY0,
        SRCCOPY
    );

    SelectObject(memDC, hOldBmp);
    DeleteObject(hBmp);
    DeleteDC(memDC);
}

void PatchPopupScrollArrows(HWND hwnd, HDC targetHdc) {
    if (!IsWindow(hwnd)) return;

    df::ThemeMode mode = df::ThemeMode::Restore;
    df::ThemePalette pal = {};
    EnterCriticalSection(&g_cs);
    mode = g_activeTheme;
    pal  = g_palette;
    LeaveCriticalSection(&g_cs);

    if (mode == df::ThemeMode::Restore) return;

    RECT rcWin = {};
    RECT rcCli = {};
    if (!GetWindowRect(hwnd, &rcWin) || !GetClientRect(hwnd, &rcCli)) return;

    POINT cliOrg = { 0, 0 };
    if (!ClientToScreen(hwnd, &cliOrg)) return;

    const int winW     = rcWin.right - rcWin.left;
    const int winH     = rcWin.bottom - rcWin.top;
    const int ncLeft   = cliOrg.x - rcWin.left;
    const int ncTop    = cliOrg.y - rcWin.top;
    const int ncRight  = rcWin.right - (cliOrg.x + rcCli.right);
    const int ncBottom = rcWin.bottom - (cliOrg.y + rcCli.bottom);

    const bool hasTopStrip = (ncTop > ncLeft + 4 && ncTop < winH);
    const bool hasBotStrip = (ncBottom > ncLeft + 4 && ncBottom < winH);
    if (!hasTopStrip && !hasBotStrip) return;

    HDC hdc = targetHdc ? targetHdc : GetWindowDC(hwnd);
    if (!hdc) return;

    if (hasTopStrip) {
        PatchScrollStrip(hdc, winW, 0, ncTop, ncLeft, ncRight, true, pal.useDarkDwm, pal);
    }
    if (hasBotStrip) {
        PatchScrollStrip(hdc, winW, winH - ncBottom, ncBottom, ncLeft, ncRight, false, pal.useDarkDwm, pal);
    }

    if (!targetHdc) {
        ReleaseDC(hwnd, hdc);
    }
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
    } else if (uMsg == WM_PRINT) {
        LRESULT lr = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if ((lParam & PRF_NONCLIENT) != 0 && wParam != 0) {
            PatchPopupScrollArrows(hwnd, reinterpret_cast<HDC>(wParam));
        }
        return lr;
    } else if (uMsg == WM_NCPAINT || uMsg == WM_PAINT || uMsg == WM_TIMER ||
               uMsg == WM_MOUSEWHEEL || uMsg == WM_KEYDOWN || uMsg == MN_SELECTITEM) {
        LRESULT lr = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        PatchPopupScrollArrows(hwnd, nullptr);
        return lr;
    } else if (uMsg == WM_MOUSEMOVE || uMsg == WM_LBUTTONDOWN) {
        LRESULT lr = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        RECT rcCli = {};
        GetClientRect(hwnd, &rcCli);
        const int y = static_cast<short>(HIWORD(lParam));
        if (y < 0 || y >= rcCli.bottom) {
            PatchPopupScrollArrows(hwnd, nullptr);
        }
        return lr;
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

    EnumChildWindows(hwnd, ThemeScrollBarsProc, static_cast<LPARAM>(ctx->mode));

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
                    bool useDark = false;
                    EnterCriticalSection(&g_cs);
                    useDark = g_palette.useDarkDwm;
                    LeaveCriticalSection(&g_cs);
                    if (g_pAllowDarkModeForWindow) {
                        g_pAllowDarkModeForWindow(hwnd, useDark ? TRUE : FALSE);
                    }
                    SetWindowSubclass(hwnd, PopupMenuSubclassProc, kPopupSubclassId, 0);
                } else if (_wcsicmp(cls, L"tooltips_class32") == 0) {
                    isSpecial = true;
                    ApplyTooltipTheme(hwnd, g_activeTheme);
                }
            }

            if (!isSpecial && pCreate && pCreate->lpcs) {
                EnterCriticalSection(&g_cs);
                const CREATESTRUCTW* cs = pCreate->lpcs;
                ApplyClassBrushToWindowLocked(hwnd, (cs->style & WS_CHILD) == 0 && cs->hMenu != nullptr);
                LeaveCriticalSection(&g_cs);
                if (HasNativeScrollBar(hwnd, cs->hwndParent, cs->style)) ApplyScrollBarTheme(hwnd, g_activeTheme);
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

void PaintMenuBar(HWND hwnd, LPARAM lParam) {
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
}

void PaintMenuItem(HWND hwnd, LPARAM lParam) {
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

    // Centred in the whole item, so the separator does not nudge the text up.
    DrawTextW(pUDMI->um.hdc, text, -1, &rcItem, flags);

    if (g_showSeparator && g_hbrBorder && borderTop > rcItem.top && rcItem.bottom > borderTop) {
        RECT rcSep = { rcItem.left, borderTop, rcItem.right, rcItem.bottom };
        FillRect(pUDMI->um.hdc, &rcSep, g_hbrBorder);
    }

    SetTextColor(pUDMI->um.hdc, oldTextClr);
    SetBkMode(pUDMI->um.hdc, oldBkMode);
    if (hOldFont) SelectObject(pUDMI->um.hdc, hOldFont);
    LeaveCriticalSection(&g_cs);
}

LRESULT CALLBACK ThemeSourceSubclassProc(
    HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR
);
void TrackThemeSources(const CWPRETSTRUCT* ret);

// Adobe's own dialogs (Preferences, Keyboard Shortcuts, alerts) are standard dialog
// windows hosting a DroverLord panel. Plain system dialogs have no such child.
bool IsAdobeHostedDialog(HWND hwnd, const wchar_t* cls) {
    return wcscmp(cls, L"#32770") == 0 &&
           FindWindowExW(hwnd, nullptr, L"DroverLord - Window Class", nullptr) != nullptr;
}

// Adobe shows these windows before it has painted them, and DWM presents the
// unpainted surface as solid white.
bool NeedsFlashGuard(HWND hwnd) {
    const LONG_PTR style   = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((style & WS_CHILD) != 0 || (exStyle & WS_EX_LAYERED) != 0) return false;
    if ((style & WS_CAPTION) != WS_CAPTION && GetPropW(hwnd, df::kPropStrippedCaption) == nullptr) return false;
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) <= 0) return false;
    return IsAdobeAppWindow(hwnd, cls) || wcscmp(cls, L"#32770") == 0;
}

void SetCloaked(HWND hwnd, bool cloaked) {
    BOOL value = cloaked ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &value, sizeof(value));
}

void FillWindowBackground(HWND hwnd) {
    // DCX_CACHE without DCX_CLIPCHILDREN also covers child windows, which share this surface.
    HDC hdc = GetDCEx(hwnd, nullptr, DCX_CACHE);
    if (!hdc) return;
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    EnterCriticalSection(&g_cs);
    if (g_hbrBg) FillRect(hdc, &rc, g_hbrBg);
    LeaveCriticalSection(&g_cs);
    ReleaseDC(hwnd, hdc);
}

// Covers the menu bar until the main window is subclassed. The app replaces its window
// procedure right after creation, which would discard a subclass installed this early.
void PaintUnpatchedMenu(const CWPRETSTRUCT* ret) {
    switch (ret->message) {
        case WM_UAHDRAWMENU:
        case WM_UAHDRAWMENUITEM:
        case WM_NCPAINT:
        case WM_NCACTIVATE:
            break;
        default:
            return;
    }
    wchar_t cls[64] = {};
    if (GetPropW(ret->hwnd, df::kPropPatched) != nullptr ||
        GetClassNameW(ret->hwnd, cls, 64) <= 0 || !IsAdobeAppWindow(ret->hwnd, cls) ||
        (GetWindowLongPtrW(ret->hwnd, GWL_STYLE) & WS_CHILD) != 0 ||
        GetMenu(ret->hwnd) == nullptr) {
        return;
    }
    if (ret->message == WM_UAHDRAWMENU) {
        PaintMenuBar(ret->hwnd, ret->lParam);
    } else if (ret->message == WM_UAHDRAWMENUITEM) {
        EnterCriticalSection(&g_cs);
        RefreshMenuFontLocked(QueryWindowDpi(ret->hwnd));
        LeaveCriticalSection(&g_cs);
        PaintMenuItem(ret->hwnd, ret->lParam);
    } else {
        DrawMenuBottomLine(ret->hwnd);
    }
}

// Showing a window sends WINDOWPOSCHANGING, NCPAINT, ERASEBKGND, WINDOWPOSCHANGED
// synchronously. Keep it cloaked across that sequence and fill it at NCPAINT, so the
// first frame DWM presents is already themed and the app's own erase still wins.
void GuardFirstFrame(const CWPRETSTRUCT* ret) {
    if (ret->message == WM_SHOWWINDOW) {
        // Stripping the empty caption after the alert is visible exposes unpainted edges.
        if (ret->wParam != 0 && !IsWindowVisible(ret->hwnd)) {
            df::TryStripBlankAlertCaption(ret->hwnd, g_activeTheme);
        }
    } else if (ret->message == WM_WINDOWPOSCHANGING) {
        auto* wp = reinterpret_cast<const WINDOWPOS*>(ret->lParam);
        const bool firstShow = wp && (wp->flags & SWP_SHOWWINDOW) != 0 && !IsWindowVisible(ret->hwnd);
        // Maximizing a main window that is still starting up copies its old, unpainted
        // frame into the client area.
        const bool startupResize = wp && (wp->flags & SWP_NOSIZE) == 0 && IsWindowVisible(ret->hwnd) &&
                                   GetPropW(ret->hwnd, df::kPropPatched) == nullptr &&
                                   (GetWindowLongPtrW(ret->hwnd, GWL_STYLE) & WS_CHILD) == 0 &&
                                   GetMenu(ret->hwnd) != nullptr;
        if ((firstShow || startupResize) && NeedsFlashGuard(ret->hwnd)) {
            // Some apps attach their menu only after creating the window.
            EnterCriticalSection(&g_cs);
            ApplyClassBrushToWindowLocked(ret->hwnd);
            LeaveCriticalSection(&g_cs);

            wchar_t cls[64] = {};
            GetClassNameW(ret->hwnd, cls, 64);
            if (g_autoTheme && IsAdobeHostedDialog(ret->hwnd, cls)) {
                SetWindowSubclass(FindWindowExW(ret->hwnd, nullptr, L"DroverLord - Window Class", nullptr),
                                  ThemeSourceSubclassProc, kThemeSubclassId, 0);
            }
            if (SetPropW(ret->hwnd, df::kPropCloaked, reinterpret_cast<HANDLE>(1))) {
                SetCloaked(ret->hwnd, true);
            }
        }
    } else if (ret->message == WM_NCPAINT) {
        if (GetPropW(ret->hwnd, df::kPropCloaked) != nullptr) {
            FillWindowBackground(ret->hwnd);
        }
    } else if (ret->message == WM_WINDOWPOSCHANGED) {
        if (RemovePropW(ret->hwnd, df::kPropCloaked) != nullptr) {
            wchar_t cls[64] = {};
            GetClassNameW(ret->hwnd, cls, 64);
            if (GetMenu(ret->hwnd) != nullptr || IsAdobeHostedDialog(ret->hwnd, cls)) {
                // Maximizing on creation leaves a copy of the menu bar inside the client
                // area, and a dialog's default erase has just painted it light.
                FillWindowBackground(ret->hwnd);
                RedrawWindow(ret->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
            } else if (wcscmp(cls, L"#32770") == 0) {
                // Standard controls erase themselves white first; let them finish while hidden.
                RedrawWindow(ret->hwnd, nullptr, nullptr,
                             RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            }
            // Uncloaking takes effect at once, but drawing reaches DWM with the next frame.
            GdiFlush();
            DwmFlush();
            SetCloaked(ret->hwnd, false);
        }
    }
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
        if (ret && ret->hwnd) {
            s_inCwpRet = true;
            GuardFirstFrame(ret);
            PaintUnpatchedMenu(ret);
            TrackThemeSources(ret);
            s_inCwpRet = false;
        }
    }
    return CallNextHookEx(g_hCwpRetHook, nCode, wParam, lParam);
}

// The background colours Adobe's UI uses for each of its colour themes.
df::ThemeMode ClassifyAdobeBackground(COLORREF c) {
    if (IsNearColor(c, RGB(29, 29, 29), 2))    return df::ThemeMode::Darkest;
    if (IsNearColor(c, RGB(50, 50, 50), 2))    return df::ThemeMode::Dark;
    if (IsNearColor(c, RGB(248, 248, 248), 2)) return df::ThemeMode::Light;
    return df::ThemeMode::Auto;
}

// A thin bar spanning the whole main window: the header or toolbar, or the status strip.
bool IsFullWidthBar(HWND hwnd, RECT* pos) {
    if (GetAncestor(hwnd, GA_ROOT) != g_hwndMain) return false;
    RECT rc = {};
    RECT rcMain = {};
    GetClientRect(hwnd, &rc);
    GetClientRect(g_hwndMain, &rcMain);
    if (rc.bottom < 8 || rc.bottom > MulDiv(60, static_cast<int>(QueryWindowDpi(hwnd)), 96)) return false;
    if (rc.right < rcMain.right - 8) return false;
    MapWindowPoints(hwnd, g_hwndMain, reinterpret_cast<POINT*>(&rc), 2);
    *pos = rc;
    return true;
}

bool IsStatusStrip(HWND hwnd) {
    RECT pos = {};
    RECT rcMain = {};
    GetClientRect(g_hwndMain, &rcMain);
    return IsFullWidthBar(hwnd, &pos) && pos.bottom >= rcMain.bottom - 4;
}

// Not every app has a status strip, so the header serves as a second choice.
bool IsHeaderBar(HWND hwnd) {
    RECT pos = {};
    return IsFullWidthBar(hwnd, &pos) && pos.top <= 8;
}

bool IsDroverPanel(HWND hwnd) {
    wchar_t cls[64] = {};
    return GetClassNameW(hwnd, cls, 64) > 0 && _wcsnicmp(cls, L"DroverLord", 10) == 0;
}

// These surfaces carry the plain theme background: the status strip (or header) of the
// main window, and the panel of an Adobe dialog such as Preferences.
df::ThemeMode ReadThemeFrom(HWND hwnd) {
    RECT rc = {};
    if (!IsWindowVisible(hwnd) || !GetClientRect(hwnd, &rc) || rc.right < 16 || rc.bottom < 8) {
        return df::ThemeMode::Auto;
    }
    // The window's own surface, so whatever covers it on screen does not matter.
    HDC hdc = GetDC(hwnd);
    if (!hdc) return df::ThemeMode::Auto;
    const COLORREF a = GetPixel(hdc, 2, 2);
    const COLORREF b = GetPixel(hdc, rc.right - 3, rc.bottom - 3);
    ReleaseDC(hwnd, hdc);
    if (a == CLR_INVALID || a != b) return df::ThemeMode::Auto;
    return ClassifyAdobeBackground(a);
}

struct ThemeBars {
    HWND strip  = nullptr;
    HWND header = nullptr;
};

BOOL CALLBACK FindThemeBarsProc(HWND hwnd, LPARAM lParam) {
    auto* bars = reinterpret_cast<ThemeBars*>(lParam);
    // Each bar is a pair of nested windows; only the inner one is painted.
    if (IsDroverPanel(hwnd) && GetWindow(hwnd, GW_CHILD) == nullptr) {
        if (!bars->strip && IsStatusStrip(hwnd))       bars->strip  = hwnd;
        else if (!bars->header && IsHeaderBar(hwnd))   bars->header = hwnd;
    }
    return TRUE;
}

// Adobe repaints its panels one after another and reaches the header last, a quarter of a
// second in. Paint the bars that touch the frame first, so they change together with it.
void PaintBarsNow() {
    if (!g_hwndMain) return;
    for (HWND child = GetWindow(g_hwndMain, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        RECT pos = {};
        if (IsWindowVisible(child) && IsDroverPanel(child) && IsFullWidthBar(child, &pos)) {
            RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        }
    }
}

// On the Home screen the bars are all that is left of the main window's own content.
bool OnlyBarsVisible(HWND hwndMain) {
    if (hwndMain != g_hwndMain) return false;
    bool anyBar = false;
    for (HWND child = GetWindow(hwndMain, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (!IsWindowVisible(child)) continue;
        RECT pos = {};
        if (!IsDroverPanel(child) || !IsFullWidthBar(child, &pos)) return false;
        anyBar = true;
    }
    return anyBar;
}

// The main window paints straight over its children, after PaintBarsNow has coloured them.
// On the Home screen that leaves the status strip black below the page, so clip the
// children out while it paints. The app does not need to hear about the borrowed style.
LRESULT PaintMainAroundBars(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CLIPCHILDREN) != 0 || !OnlyBarsVisible(hwnd)) return DefSubclassProc(hwnd, uMsg, wParam, lParam);

    g_borrowingStyle = true;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style | WS_CLIPCHILDREN);
    g_borrowingStyle = false;

    const LRESULT lr = DefSubclassProc(hwnd, uMsg, wParam, lParam);

    if (IsWindow(hwnd)) {
        g_borrowingStyle = true;
        SetWindowLongPtrW(hwnd, GWL_STYLE, GetWindowLongPtrW(hwnd, GWL_STYLE) & ~static_cast<LONG_PTR>(WS_CLIPCHILDREN));
        g_borrowingStyle = false;
    }
    return lr;
}

void ApplyDetectedTheme(df::ThemeMode detected);

// Attached to the surfaces themselves instead of a message hook, which plugins loaded
// into the app can cut off. Adobe repaints both as soon as its theme changes.
LRESULT CALLBACK ThemeSourceSubclassProc(
    HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR
) {
    if (uMsg == WM_PAINT) {
        LRESULT lr = DefSubclassProc(hwnd, uMsg, wParam, lParam);
        if (g_autoTheme) ApplyDetectedTheme(ReadThemeFrom(hwnd));
        return lr;
    }
    if (uMsg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ThemeSourceSubclassProc, uIdSubclass);
        // Opening a project rebuilds the bars, which takes seconds. The detected theme stays
        // in place meanwhile, so nobody has to guess it from a half-painted screen.
        if (hwnd == g_themeBar) g_themeBar = nullptr;
    }
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

void WatchThemeBar(HWND hwnd) {
    if (g_themeBar) RemoveWindowSubclass(g_themeBar, ThemeSourceSubclassProc, kThemeSubclassId);
    g_themeBar = SetWindowSubclass(hwnd, ThemeSourceSubclassProc, kThemeSubclassId, 0) ? hwnd : nullptr;
}

// The bars are rebuilt when a project opens, so pick it up again as it is laid out.
void TrackThemeSources(const CWPRETSTRUCT* ret) {
    if (!g_autoTheme || !g_hwndMain || ret->hwnd == g_themeBar) return;
    if (ret->message != WM_WINDOWPOSCHANGED && ret->message != WM_SHOWWINDOW) return;
    if ((GetWindowLongPtrW(ret->hwnd, GWL_STYLE) & WS_CHILD) == 0) return;
    if (!IsDroverPanel(ret->hwnd) || GetWindow(ret->hwnd, GW_CHILD) != nullptr) return;
    // A bar's outer window shows up before the inner one that gets painted. Do not settle for it.
    const bool watching = g_themeBar != nullptr && GetWindow(g_themeBar, GW_CHILD) == nullptr;
    if (!IsStatusStrip(ret->hwnd) && (watching || !IsHeaderBar(ret->hwnd))) return;
    WatchThemeBar(ret->hwnd);
}

void RemoveCbtHook();

void EnsureCbtHookInstalled() {
    const DWORD tid = GetCurrentThreadId();
    if (g_hookTid != tid) {
        RemoveCbtHook();
        g_hookTid = tid;
    }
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
    g_hookTid = 0;
}

LRESULT CALLBACK DarkMenuSubclassProc(
    HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR
);

// Runs while the app is still on its splash screen, so the hooks and class brushes
// are in place before the main window is created.
void PreloadInProcess(HWND hwnd, df::ThemeMode mode, bool showSeparator) {
    if (mode == df::ThemeMode::Restore) return;
    if (g_hCbtHook == nullptr) {
        ResolveDynamicApis();
        EnterCriticalSection(&g_cs);
        g_activeTheme   = mode;
        g_palette       = df::GetPalette(mode);
        g_showSeparator = showSeparator;
        RebuildBrushesLocked();
        LeaveCriticalSection(&g_cs);
        ApplyUxthemeProcessMode(mode);
        EnsureCbtHookInstalled();
    }
    SetPropW(hwnd, df::kPropPreloaded, reinterpret_cast<HANDLE>(1));
}

void ApplyThemeInProcess(HWND hwndMain, df::ThemeMode mode, bool showSeparator, bool autoTheme) {
    ResolveDynamicApis();
    g_autoTheme = autoTheme && mode != df::ThemeMode::Restore;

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
        RemovePropW(hwndMain, df::kPropPreloaded);
        RemovePropW(hwndMain, df::kPropDetectedTheme);
        if (g_themeBar) RemoveWindowSubclass(g_themeBar, ThemeSourceSubclassProc, kThemeSubclassId);
        g_themeBar = nullptr;
        g_hwndMain    = nullptr;
        RemoveWindowSubclass(hwndMain, DarkMenuSubclassProc, kMainSubclassId);

        DrawMenuBar(hwndMain);
        return;
    }

    if (mode == df::ThemeMode::Auto) {
        mode = df::ThemeMode::Darkest;
    }

    if (GetMenu(hwndMain) != nullptr) g_hwndMain = hwndMain;
    if (g_themeBar) {
        RemoveWindowSubclass(g_themeBar, ThemeSourceSubclassProc, kThemeSubclassId);
        g_themeBar = nullptr;
    }
    if (g_autoTheme && g_hwndMain) {
        ThemeBars bars;
        EnumChildWindows(g_hwndMain, FindThemeBarsProc, reinterpret_cast<LPARAM>(&bars));
        if (HWND source = bars.strip ? bars.strip : bars.header) {
            WatchThemeBar(source);
            const df::ThemeMode detected = ReadThemeFrom(source);
            if (detected != df::ThemeMode::Auto) {
                mode = detected;
                SetPropW(g_hwndMain, df::kPropDetectedTheme, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(mode)));
            }
        }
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

void ApplyDetectedTheme(df::ThemeMode detected) {
    if (detected == df::ThemeMode::Auto || g_activeTheme == df::ThemeMode::Restore) return;
    if (g_hwndMain) {
        SetPropW(g_hwndMain, df::kPropDetectedTheme, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(detected)));
    }
    if (detected == g_activeTheme) return;

    EnterCriticalSection(&g_cs);
    g_activeTheme = detected;
    g_palette     = df::GetPalette(detected);
    RebuildBrushesLocked();
    LeaveCriticalSection(&g_cs);

    PaintBarsNow();
    ApplyUxthemeProcessMode(detected);
    ProcessWindowWalkCtx ctx = { GetCurrentProcessId(), detected };
    EnumWindows(EnumProcessWindowsProc, reinterpret_cast<LPARAM>(&ctx));
}

LRESULT CALLBACK DarkMenuSubclassProc(
    HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR
) {
    if (g_msgApply != 0 && uMsg == g_msgApply) {
        const auto mode = static_cast<df::ThemeMode>(wParam);
        const bool showSeparator = (lParam & df::kApplyFlagShowSeparator) != 0;
        ApplyThemeInProcess(hwnd, mode, showSeparator, (lParam & df::kApplyFlagAutoTheme) != 0);
        return 1;
    }

    if (g_activeTheme == df::ThemeMode::Restore) {
        if (uMsg == WM_NCDESTROY) {
            RemoveWindowSubclass(hwnd, DarkMenuSubclassProc, uIdSubclass);
        }
        return DefSubclassProc(hwnd, uMsg, wParam, lParam);
    }

    switch (uMsg) {
        case WM_PAINT:
            return PaintMainAroundBars(hwnd, uMsg, wParam, lParam);

        case WM_STYLECHANGING:
        case WM_STYLECHANGED:
            if (g_borrowingStyle) return 0;
            break;

        case WM_UAHDRAWMENU:
            PaintMenuBar(hwnd, lParam);
            return 0;

        case WM_UAHDRAWMENUITEM:
            PaintMenuItem(hwnd, lParam);
            return 0;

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
            RemovePropW(hwnd, df::kPropDetectedTheme);
            if (g_hwndMain == hwnd) g_hwndMain = nullptr;
            RemoveWindowSubclass(hwnd, DarkMenuSubclassProc, uIdSubclass);
            break;
        }
    }

    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK HookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (g_msgApply == 0) {
        g_msgApply = RegisterWindowMessageW(df::kMsgApplyName);
    }
    if (g_msgPreload == 0) {
        g_msgPreload = RegisterWindowMessageW(df::kMsgPreloadName);
    }

    if (nCode == HC_ACTION) {
        auto* pCwp = reinterpret_cast<CWPSTRUCT*>(lParam);
        if (pCwp->message == g_msgApply || pCwp->message == g_msgPreload) {

            HMODULE hSelf = nullptr;
            GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(&HookProc),
                &hSelf
            );

            const auto mode = static_cast<df::ThemeMode>(pCwp->wParam);
            const bool showSeparator = (pCwp->lParam & df::kApplyFlagShowSeparator) != 0;
            if (pCwp->message == g_msgPreload) {
                PreloadInProcess(pCwp->hwnd, mode, showSeparator);
            } else if (GetMenu(pCwp->hwnd) != nullptr && mode != df::ThemeMode::Restore) {

                SetWindowSubclass(pCwp->hwnd, DarkMenuSubclassProc, kMainSubclassId, 0);
            } else {
                ApplyThemeInProcess(pCwp->hwnd, mode, showSeparator, (pCwp->lParam & df::kApplyFlagAutoTheme) != 0);
            }
        }
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

}

extern "C" __declspec(dllexport)
HHOOK AttachWindowHook(DWORD threadId) {
    return g_hSelfModule ? SetWindowsHookExW(WH_CALLWNDPROC, HookProc, g_hSelfModule, threadId) : nullptr;
}

extern "C" __declspec(dllexport)
void DetachWindowHook(HHOOK hHook) {
    if (hHook) UnhookWindowsHookEx(hHook);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            g_hSelfModule = hModule;
            DisableThreadLibraryCalls(hModule);
            InitializeCriticalSection(&g_cs);
            g_csInit = true;
            g_msgApply   = RegisterWindowMessageW(df::kMsgApplyName);
            g_msgPreload = RegisterWindowMessageW(df::kMsgPreloadName);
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
