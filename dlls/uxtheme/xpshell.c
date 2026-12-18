/*
 * XP shell painting support for Wine 10.10 (original implementation).
 *
 * Handles themed painting for the native XP taskbar's children: taskbar and
 * notification area backgrounds, the taskbar rebar grippers and tail, the
 * tray clock, and the soft Start panel user name shadow.
 *
 * Only active with WIN4WINE_EXTERNAL_SHELL.
 */

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "commctrl.h"
#include "uxtheme.h"
#include "vssym32.h"
#include "uxthemedll.h"
#include "wine/win4wine.h"

#define XP_RP_GRIPPER     1
#define XP_RP_GRIPPERVERT 2

static const WCHAR xp_hook_prop[] = L"Win4WineXPShellHook";

struct xp_hook
{
    WNDPROC original;
    HTHEME theme;
    BOOL enabled;
    BOOL is_clock;
};

/* Find the nearest Shell_TrayWnd ancestor and remember the first
 * TrayNotifyWnd between hwnd and the taskbar. */
static HWND find_taskbar(HWND hwnd, HWND *notify)
{
    HWND cur = hwnd;
    WCHAR cls[64];

    if (notify) *notify = NULL;
    while (cur)
    {
        if (GetClassNameW(cur, cls, ARRAY_SIZE(cls)))
        {
            if (!lstrcmpiW(cls, L"Shell_TrayWnd")) return cur;
            if (notify && !*notify && !lstrcmpiW(cls, L"TrayNotifyWnd")) *notify = cur;
        }
        cur = GetParent(cur);
    }
    return NULL;
}

/* Paint the Taskbar background at the taskbar's coordinates, clipped to the
 * caller's rectangle. Inside the notification area, the TrayNotify background
 * goes on top so its transparent edges show the taskbar below. */
BOOL xp_taskbar_backdrop(HWND hwnd, HDC dc, const RECT *clip)
{
    HWND tray, notify = NULL;
    WCHAR cls[64];
    HTHEME theme;
    RECT rc, screen;
    int part, saved;
    HRESULT hr;

    if (!win4wine_external_shell() || !IsThemeActive()) return FALSE;

    tray = find_taskbar(hwnd, &notify);
    if (!tray) return FALSE;

    theme = OpenThemeDataForDpi(NULL, L"Taskbar", GetDpiForWindow(tray));
    if (!theme) return FALSE;

    GetWindowRect(tray, &screen);
    if (screen.right - screen.left >= screen.bottom - screen.top)
        part = screen.top < GetSystemMetrics(SM_CYSCREEN) / 2 ? TBP_BACKGROUNDTOP
                                                             : TBP_BACKGROUNDBOTTOM;
    else
        part = screen.left < GetSystemMetrics(SM_CXSCREEN) / 2 ? TBP_BACKGROUNDLEFT
                                                             : TBP_BACKGROUNDRIGHT;

    GetClientRect(tray, &rc);
    MapWindowPoints(tray, hwnd, (POINT *)&rc, 2);

    saved = SaveDC(dc);
    if (!saved) { CloseThemeData(theme); return FALSE; }

    if (clip) IntersectClipRect(dc, clip->left, clip->top, clip->right, clip->bottom);
    hr = DrawThemeBackground(theme, dc, part, 0, &rc, NULL);
    CloseThemeData(theme);

    if (SUCCEEDED(hr) && notify &&
        (theme = OpenThemeDataForDpi(notify, L"TrayNotify", GetDpiForWindow(notify))))
    {
        GetClientRect(notify, &rc);
        MapWindowPoints(notify, hwnd, (POINT *)&rc, 2);
        hr = DrawThemeBackground(theme, dc, TNP_BACKGROUND, 0, &rc, NULL);
        CloseThemeData(theme);
    }

    RestoreDC(dc, saved);
    (void)cls;
    return SUCCEEDED(hr);
}

/* Blur the text coverage with a 5x5 tent kernel and blend a soft shadow. */
void xp_draw_soft_text_shadow(HDC hdc, LPCWSTR text, int count, DWORD flags,
                              const RECT *rect, POINT offset, COLORREF color)
{
    static const int kernel[5] = { 1, 2, 3, 2, 1 };
    const int pad = 2;
    int w = rect->right - rect->left + pad * 2;
    int h = rect->bottom - rect->top + pad * 2;
    BITMAPINFO bmi;
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    DWORD *cover = NULL, *out = NULL;
    HBITMAP hbmp_cover = NULL, hbmp_out = NULL;
    HDC dc_cover = NULL, dc_out = NULL;

    if (w <= pad * 2 || h <= pad * 2 || w > 4096 || h > 4096) return;
    if (GetMapMode(hdc) != MM_TEXT) return;

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    dc_cover = CreateCompatibleDC(hdc);
    dc_out = CreateCompatibleDC(hdc);
    if (!dc_cover || !dc_out) goto done;

    hbmp_cover = CreateDIBSection(dc_cover, &bmi, DIB_RGB_COLORS, (void **)&cover, NULL, 0);
    hbmp_out = CreateDIBSection(dc_out, &bmi, DIB_RGB_COLORS, (void **)&out, NULL, 0);
    if (!hbmp_cover || !hbmp_out || !cover || !out) goto done;

    {
        HGDIOBJ old_cover = SelectObject(dc_cover, hbmp_cover);
        HGDIOBJ old_out = SelectObject(dc_out, hbmp_out);
        HGDIOBJ old_font = SelectObject(dc_cover, GetCurrentObject(hdc, OBJ_FONT));
        RECT text_rc = { pad, pad, w - pad, h - pad };
        int x, y, dx, dy;
        BYTE r = GetRValue(color), g = GetGValue(color), b = GetBValue(color);

        memset(cover, 0, (size_t)w * h * 4);
        SetBkMode(dc_cover, TRANSPARENT);
        SetTextColor(dc_cover, RGB(255, 255, 255));
        DrawTextW(dc_cover, text, count, &text_rc, flags);
        GdiFlush();

        for (y = 0; y < h; y++)
        {
            for (x = 0; x < w; x++)
            {
                unsigned int sum = 0, alpha;
                for (dy = -2; dy <= 2; dy++)
                {
                    int sy = y + dy;
                    if (sy < 0 || sy >= h) continue;
                    for (dx = -2; dx <= 2; dx++)
                    {
                        int sx = x + dx;
                        if (sx < 0 || sx >= w) continue;
                        sum += (cover[(size_t)sy * w + sx] & 0xff) *
                               kernel[dx + 2] * kernel[dy + 2];
                    }
                }
                alpha = (sum / 81) * 240 / 255;
                out[(size_t)y * w + x] = (alpha << 24) |
                                         ((r * alpha / 255) << 16) |
                                         ((g * alpha / 255) << 8) |
                                         (b * alpha / 255);
            }
        }

        GdiAlphaBlend(hdc, rect->left - pad + offset.x - 1, rect->top - pad + offset.y - 1,
                      w, h, dc_out, 0, 0, w, h, blend);
        SelectObject(dc_cover, old_font);
        SelectObject(dc_cover, old_cover);
        SelectObject(dc_out, old_out);
    }

done:
    if (hbmp_cover) DeleteObject(hbmp_cover);
    if (hbmp_out) DeleteObject(hbmp_out);
    if (dc_cover) DeleteDC(dc_cover);
    if (dc_out) DeleteDC(dc_out);
}

/* ----- Taskbar rebar theming ----- */

static BOOL rebar_theme(HWND hwnd, struct xp_hook *hook)
{
    if (!hook->enabled || !IsThemeActive()) return FALSE;
    if (!hook->theme)
        hook->theme = OpenThemeDataForDpi(NULL, L"Taskbar::Rebar", GetDpiForWindow(hwnd));
    return hook->theme != NULL;
}

static void rebar_paint_tail(HWND hwnd, HDC dc, BOOL vertical)
{
    REBARBANDINFOW band;
    RECT rc_band, rc_child, rc_tail;
    WCHAR cls[64];
    int i, count = (int)SendMessageW(hwnd, RB_GETBANDCOUNT, 0, 0);

    for (i = 0; i < count && i < 256; i++)
    {
        memset(&band, 0, sizeof(band));
        band.cbSize = REBARBANDINFOW_V6_SIZE;
        band.fMask = RBBIM_STYLE | RBBIM_CHILD | RBBIM_HEADERSIZE;
        if (!SendMessageW(hwnd, RB_GETBANDINFOW, i, (LPARAM)&band)) continue;
        if (band.fStyle & (RBBS_HIDDEN | RBBS_USECHEVRON | RBBS_CHILDEDGE)) continue;
        if (!(band.fStyle & RBBS_HIDETITLE)) continue;
        if (GetParent(band.hwndChild) != hwnd) continue;
        if (!GetClassNameW(band.hwndChild, cls, ARRAY_SIZE(cls))) continue;
        if (lstrcmpiW(cls, L"MSTaskSwWClass")) continue;
        if (!SendMessageW(hwnd, RB_GETRECT, i, (LPARAM)&rc_band)) continue;
        if (!GetWindowRect(band.hwndChild, &rc_child)) continue;
        MapWindowPoints(NULL, hwnd, (POINT *)&rc_child, 2);

        if (vertical)
        {
            if (rc_child.left > rc_band.left || rc_child.right < rc_band.right) continue;
            rc_tail = rc_band;
            rc_tail.top = max(rc_child.bottom, rc_band.top + band.cxHeader);
        }
        else
        {
            if (rc_child.top > rc_band.top || rc_child.bottom < rc_band.bottom) continue;
            rc_tail = rc_band;
            rc_tail.left = max(rc_child.right, rc_band.left + band.cxHeader);
        }
        if (!IsRectEmpty(&rc_tail)) DrawThemeParentBackground(hwnd, dc, &rc_tail);
    }
}

static void rebar_paint(HWND hwnd, HDC dc, struct xp_hook *hook)
{
    HTHEME theme = hook->theme;
    BOOL vertical = (GetWindowLongW(hwnd, GWL_STYLE) & CCS_VERT) != 0;
    int part = vertical ? XP_RP_GRIPPERVERT : XP_RP_GRIPPER;
    int i, count, saved;
    RECT client, rc_band, rc_head, rc_grip;
    REBARBANDINFOW band;
    SIZE grip_size;

    if (!rebar_theme(hwnd, hook)) return;
    theme = hook->theme;

    saved = SaveDC(dc);
    if (!saved) return;
    GetClientRect(hwnd, &client);
    IntersectClipRect(dc, client.left, client.top, client.right, client.bottom);

    rebar_paint_tail(hwnd, dc, vertical);

    if (SUCCEEDED(GetThemePartSize(theme, dc, part, 0, NULL, TS_TRUE, &grip_size)))
    {
        count = (int)SendMessageW(hwnd, RB_GETBANDCOUNT, 0, 0);
        for (i = 0; i < count; i++)
        {
            memset(&band, 0, sizeof(band));
            band.cbSize = REBARBANDINFOW_V6_SIZE;
            band.fMask = RBBIM_STYLE | RBBIM_HEADERSIZE;
            if (!SendMessageW(hwnd, RB_GETBANDINFOW, i, (LPARAM)&band)) continue;
            if (band.fStyle & (RBBS_HIDDEN | RBBS_NOGRIPPER | RBBS_FIXEDSIZE)) continue;
            if (!(band.fStyle & RBBS_HIDETITLE)) continue;
            if (!(band.fStyle & RBBS_GRIPPERALWAYS) && count < 2) continue;
            if (!band.cxHeader) continue;
            if (!SendMessageW(hwnd, RB_GETRECT, i, (LPARAM)&rc_band)) continue;

            rc_head = rc_band;
            if (vertical) rc_head.bottom = min(rc_head.bottom, rc_head.top + band.cxHeader);
            else rc_head.right = min(rc_head.right, rc_head.left + band.cxHeader);

            DrawThemeParentBackground(hwnd, dc, &rc_head);
            rc_grip = rc_head;
            if (vertical) rc_grip.bottom = rc_grip.top + grip_size.cy;
            else rc_grip.right = rc_grip.left + grip_size.cx;
            DrawThemeBackground(theme, dc, part, 0, &rc_grip, &rc_head);
        }
    }

    RestoreDC(dc, saved);
}

/* ----- Tray clock theming ----- */

static BOOL clock_theme(HWND hwnd, struct xp_hook *hook)
{
    if (!hook->enabled || !IsThemeActive()) return FALSE;
    if (!hook->theme)
        hook->theme = OpenThemeDataForDpi(NULL, L"TrayNotify::Clock", GetDpiForWindow(hwnd));
    return hook->theme != NULL;
}

static void clock_paint(HWND hwnd, HDC dc, struct xp_hook *hook)
{
    RECT rc;
    WCHAR text[128];
    int saved;

    if (!clock_theme(hwnd, hook)) return;
    saved = SaveDC(dc);
    if (!saved) return;

    GetClientRect(hwnd, &rc);
    IntersectClipRect(dc, rc.left, rc.top, rc.right, rc.bottom);
    DrawThemeParentBackground(hwnd, dc, NULL);

    GetWindowTextW(hwnd, text, ARRAY_SIZE(text));
    DrawThemeText(hook->theme, dc, CLP_TIME, CLS_NORMAL, text, -1,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX, 0, &rc);
    RestoreDC(dc, saved);
}

/* ----- Subclass window procedure ----- */

static LRESULT CALLBACK xp_hook_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct xp_hook *hook = (void *)GetPropW(hwnd, xp_hook_prop);
    WNDPROC original;
    LRESULT ret;

    if (!hook) return DefWindowProcW(hwnd, msg, wp, lp);
    original = hook->original;

    if (msg == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)original);
        RemovePropW(hwnd, xp_hook_prop);
        if (hook->theme) CloseThemeData(hook->theme);
        HeapFree(GetProcessHeap(), 0, hook);
        return CallWindowProcW(original, hwnd, msg, wp, lp);
    }
    if (msg == WM_THEMECHANGED)
    {
        if (hook->theme) CloseThemeData(hook->theme);
        hook->theme = NULL;
        InvalidateRect(hwnd, NULL, TRUE);
    }
    if (msg == WM_ERASEBKGND && hook->enabled)
    {
        if (hook->is_clock ? clock_theme(hwnd, hook) : rebar_theme(hwnd, hook)) return 1;
    }

    ret = CallWindowProcW(original, hwnd, msg, wp, lp);

    /* The window may have been destroyed during the original paint. */
    if (GetPropW(hwnd, xp_hook_prop) == (HANDLE)hook && hook->enabled &&
        (msg == WM_PAINT || msg == WM_PRINTCLIENT))
    {
        HDC dc = (msg == WM_PAINT) ? GetDC(hwnd) : (HDC)wp;
        if (dc)
        {
            if (hook->is_clock) clock_paint(hwnd, dc, hook);
            else rebar_paint(hwnd, dc, hook);
            if (msg == WM_PAINT) ReleaseDC(hwnd, dc);
        }
    }
    return ret;
}

static void install_hook(HWND hwnd, BOOL is_clock)
{
    struct xp_hook *hook;

    if (!win4wine_external_shell()) return;
    if ((hook = (void *)GetPropW(hwnd, xp_hook_prop)))
    {
        hook->enabled = TRUE;
        return;
    }
    if (!(hook = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*hook)))) return;
    hook->enabled = TRUE;
    hook->is_clock = is_clock;
    hook->original = (WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    if (!SetPropW(hwnd, xp_hook_prop, (HANDLE)hook))
    {
        HeapFree(GetProcessHeap(), 0, hook);
        return;
    }
    SetLastError(0);
    if (!SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)xp_hook_proc) && GetLastError())
    {
        RemovePropW(hwnd, xp_hook_prop);
        HeapFree(GetProcessHeap(), 0, hook);
    }
}

/* Called from SetWindowTheme: the shell names the taskbar rebar as "Taskbar"
 * and the tray clock as "TrayNotify" with no sub-class list. */
void xp_shell_theme_hook(HWND hwnd, const WCHAR *app, const WCHAR *classes)
{
    WCHAR cls[64], parent_cls[64];
    HWND parent;
    DWORD pid;
    BOOL is_clock = FALSE, is_rebar = FALSE;

    if (!app || classes) return;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return;
    if (!GetClassNameW(hwnd, cls, ARRAY_SIZE(cls))) return;
    parent = GetParent(hwnd);
    if (!parent || !GetClassNameW(parent, parent_cls, ARRAY_SIZE(parent_cls))) return;

    if (!lstrcmpiW(app, L"TrayNotify") && !lstrcmpiW(cls, L"TrayClockWClass") &&
        !lstrcmpiW(parent_cls, L"TrayNotifyWnd"))
        is_clock = TRUE;
    else if (!lstrcmpiW(app, L"Taskbar") && !lstrcmpiW(cls, L"ReBarWindow32") &&
             !lstrcmpiW(parent_cls, L"Shell_TrayWnd"))
        is_rebar = TRUE;
    else
        return;

    install_hook(hwnd, is_clock);
}
