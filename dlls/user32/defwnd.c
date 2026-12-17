/*
 * Default window procedure
 *
 * Copyright 1993, 1996 Alexandre Julliard
 *	     1995 Alex Korobka
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "user_private.h"
#include "controls.h"
#include "wine/debug.h"
#include "wine/win4wine.h"

WINE_DEFAULT_DEBUG_CHANNEL(win);

static void default_ime_compositionW( HWND hwnd, WPARAM wparam, LPARAM lparam )
{
    WCHAR *buf = NULL;
    LONG size, i;
    HIMC himc;

    if (!(lparam & GCS_RESULTSTR) || !(himc = ImmGetContext( hwnd ))) return;

    if ((size = ImmGetCompositionStringW( himc, GCS_RESULTSTR, NULL, 0 )))
    {
        if (!(buf = HeapAlloc( GetProcessHeap(), 0, size * sizeof(WCHAR) ))) size = 0;
        else size = ImmGetCompositionStringW( himc, GCS_RESULTSTR, buf, size * sizeof(WCHAR) );
    }
    ImmReleaseContext( hwnd, himc );

    for (i = 0; i < size / sizeof(WCHAR); i++)
        SendMessageW( hwnd, WM_IME_CHAR, buf[i], 1 );
    HeapFree( GetProcessHeap(), 0, buf );
}

static void default_ime_compositionA( HWND hwnd, WPARAM wparam, LPARAM lparam )
{
    unsigned char lead = 0;
    char *buf = NULL;
    LONG size, i;
    HIMC himc;

    if (!(lparam & GCS_RESULTSTR) || !(himc = ImmGetContext( hwnd ))) return;

    if ((size = ImmGetCompositionStringA( himc, GCS_RESULTSTR, NULL, 0 )))
    {
        if (!(buf = HeapAlloc( GetProcessHeap(), 0, size ))) size = 0;
        else size = ImmGetCompositionStringA( himc, GCS_RESULTSTR, buf, size );
    }
    ImmReleaseContext( hwnd, himc );

    for (i = 0; i < size; i++)
    {
        unsigned char c = buf[i];
        if (!lead)
        {
            if (IsDBCSLeadByte( c )) lead = c;
            else SendMessageA( hwnd, WM_IME_CHAR, c, 1 );
        }
        else
        {
            SendMessageA( hwnd, WM_IME_CHAR, MAKEWORD(c, lead), 1 );
            lead = 0;
        }
    }

    HeapFree( GetProcessHeap(), 0, buf );
}

/* Refresh Wine's process-local theme state before repainting a broadcast
 * WM_THEMECHANGED. The registry watcher consumes the change notification. */
static void external_shell_refresh_theme(void)
{
    HMODULE theme;
    BOOL (WINAPI *is_active)(void);
    if (!win4wine_external_shell()) return;
    theme = GetModuleHandleW(L"uxtheme.dll");
    if (!theme) theme = LoadLibraryW(L"uxtheme.dll");
    is_active = theme ? (void *)GetProcAddress(theme, "IsThemeActive") : NULL;
    if (is_active) is_active();
}

/* Optional Window-part renderer provided by Wine's own uxtheme. */
static void external_shell_draw_nonclient( HWND hwnd, HDC dc )
{
    HMODULE theme;
    BOOL (WINAPI *draw)(HWND, HDC);
    if (!win4wine_external_shell()) return;
    theme = GetModuleHandleW( L"uxtheme.dll" );
    if (!theme) theme = LoadLibraryW( L"uxtheme.dll" );
    draw = theme ? (void *)GetProcAddress( theme, "Win4WineDrawNonClient" ) : NULL;
    if (draw) draw( hwnd, dc );
}

/* RDW_FRAME sends WM_NCPAINT even when only client pixels or the side and
 * bottom borders were exposed, as when a bridged native window moves off its
 * frame. Repaint just that part unless the update reaches the caption. */
static void external_shell_paint_nonclient( HWND hwnd, HRGN update )
{
    RECT window, caption;
    POINT origin = {0, 0};
    HRGN clip;
    HDC dc;

    GetWindowRect( hwnd, &window );
    ClientToScreen( hwnd, &origin );
    SetRect( &caption, window.left, window.top, window.right, origin.y );
    if ((UINT_PTR)update <= 1 || RectInRegion( update, &caption ) ||
        !(clip = CreateRectRgn( 0, 0, 0, 0 )))
    {
        external_shell_draw_nonclient( hwnd, NULL );
        return;
    }
    CombineRgn( clip, update, NULL, RGN_COPY );
    /* The DC owns the clip region from here on. */
    if (!(dc = NtUserGetDCEx( hwnd, clip, DCX_USESTYLE | DCX_WINDOW | DCX_INTERSECTRGN )))
    {
        DeleteObject( clip );
        return;
    }
    external_shell_draw_nonclient( hwnd, dc );
    NtUserReleaseDC( hwnd, dc );
}

/* The default WM_NCPAINT's update region without the band that the Luna
 * caption covers right after (uxtheme's Win4WineCaptionBand): the classic
 * caption and its buttons were drawn there only to be painted over, at each
 * step of a resize. The menu bar and the borders below stay. */
static HRGN external_shell_classic_update( HWND hwnd, HRGN update )
{
    BOOL (WINAPI *caption_band)(HWND, RECT *);
    HMODULE theme;
    RECT band, window;
    HRGN rest, caption;

    if (!win4wine_external_shell() || !(theme = GetModuleHandleW( L"uxtheme.dll" )) ||
        !(caption_band = (void *)GetProcAddress( theme, "Win4WineCaptionBand" )) ||
        !caption_band( hwnd, &band ))
        return update;
    GetWindowRect( hwnd, &window );
    OffsetRect( &band, window.left, window.top );
    if (!(rest = CreateRectRgnIndirect( &window ))) return update;
    if ((UINT_PTR)update > 1) CombineRgn( rest, update, NULL, RGN_COPY );
    if (!(caption = CreateRectRgnIndirect( &band )))
    {
        DeleteObject( rest );
        return update;
    }
    CombineRgn( rest, rest, caption, RGN_DIFF );
    DeleteObject( caption );
    return rest;
}

static LRESULT external_shell_classic_nc_paint( HWND hwnd, HRGN update, BOOL ansi )
{
    HRGN classic = external_shell_classic_update( hwnd, update );
    LRESULT result = NtUserMessageCall( hwnd, WM_NCPAINT, (WPARAM)classic, 0, 0, NtUserDefWindowProc, ansi );
    if (classic != update) DeleteObject( classic );
    return result;
}

static LRESULT external_shell_nonclient_hit( HWND hwnd, LPARAM point, LRESULT original )
{
    HMODULE theme;
    LRESULT (WINAPI *hit)(HWND, LPARAM, LRESULT);
    if (!win4wine_external_shell()) return original;
    theme = GetModuleHandleW( L"uxtheme.dll" );
    hit = theme ? (void *)GetProcAddress( theme, "Win4WineNcHitTest" ) : NULL;
    return hit ? hit( hwnd, point, original ) : original;
}

static void external_shell_nonclient_mouse( HWND hwnd, UINT msg )
{
    POINT point;
    int hit = 0, previous;
    TRACKMOUSEEVENT track = {sizeof(track), TME_NONCLIENT | TME_LEAVE, hwnd, 0};
    if (!win4wine_external_shell()) return;
    previous = HandleToLong(GetPropW(hwnd, L"Win4WineNcHot"));
    if (msg == WM_NCMOUSEMOVE)
    {
        GetCursorPos(&point);
        hit = SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y));
        if (hit != HTCLOSE && hit != HTMINBUTTON && hit != HTMAXBUTTON && hit != HTHELP) hit = 0;
        NtUserTrackMouseEvent(&track);
    }
    if (hit != previous)
    {
        if (hit) SetPropW(hwnd, L"Win4WineNcHot", LongToHandle(hit));
        else RemovePropW(hwnd, L"Win4WineNcHot");
        external_shell_draw_nonclient(hwnd, NULL);
    }
}

/* The caption's help button: track the press like the other caption buttons,
 * then enter XP's context help mode, where the next click on a control sends
 * it WM_HELP. Wine's default window procedure has neither. */
static void external_shell_track_help( HWND hwnd )
{
    BOOL pressed = TRUE, previous;
    MSG msg = {0};

    if (!win4wine_external_shell()) return;
    NtUserSetCapture( hwnd );
    external_shell_draw_nonclient( hwnd, NULL );
    for (;;)
    {
        if (!GetMessageW( &msg, 0, WM_MOUSEFIRST, WM_MOUSELAST )) break;
        if (NtUserCallMsgFilter( &msg, MSGF_MAX )) continue;
        if (msg.message == WM_LBUTTONUP) break;
        if (msg.message != WM_MOUSEMOVE) continue;
        previous = pressed;
        pressed = SendMessageW( hwnd, WM_NCHITTEST, 0, MAKELPARAM( msg.pt.x, msg.pt.y ) ) == HTHELP;
        if (pressed != previous) external_shell_draw_nonclient( hwnd, NULL );
    }
    NtUserReleaseCapture();
    external_shell_draw_nonclient( hwnd, NULL );
    if (pressed) SendMessageW( hwnd, WM_SYSCOMMAND, SC_CONTEXTHELP, MAKELPARAM( msg.pt.x, msg.pt.y ) );
}

static void external_shell_context_help( HWND hwnd )
{
    HCURSOR cursor = LoadCursorW( 0, (LPCWSTR)IDC_HELP );
    MSG msg;

    if (!win4wine_external_shell()) return;
    NtUserSetCapture( hwnd );
    NtUserSetCursor( cursor );
    while (GetCapture() == hwnd)
    {
        if (!GetMessageW( &msg, 0, 0, 0 ))
        {
            NtUserPostQuitMessage( msg.wParam );
            break;
        }
        if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN)
        {
            if (msg.wParam == VK_ESCAPE) break;
            continue;
        }
        if (msg.message == WM_LBUTTONDOWN || msg.message == WM_NCLBUTTONDOWN)
        {
            HWND child = hwnd, next;
            POINT point = msg.pt;
            HELPINFO info = {sizeof(info)};

            NtUserReleaseCapture();
            if (WindowFromPoint( msg.pt ) != hwnd && !IsChild( hwnd, WindowFromPoint( msg.pt ) )) return;
            for (;;)
            {
                POINT client = point;
                ScreenToClient( child, &client );
                next = ChildWindowFromPointEx( child, client, CWP_SKIPINVISIBLE );
                if (!next || next == child) break;
                child = next;
            }
            info.iContextType = HELPINFO_WINDOW;
            info.iCtrlId = GetDlgCtrlID( child );
            info.hItemHandle = child;
            info.dwContextId = NtUserGetWindowContextHelpId( child );
            info.MousePos = point;
            SendMessageW( child, WM_HELP, 0, (LPARAM)&info );
            return;
        }
        if (msg.message >= WM_MOUSEFIRST && msg.message <= WM_MOUSELAST) { NtUserSetCursor( cursor ); continue; }
        if (msg.message >= WM_NCMOUSEMOVE && msg.message <= WM_NCMBUTTONDBLCLK) { NtUserSetCursor( cursor ); continue; }
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    if (GetCapture() == hwnd) NtUserReleaseCapture();
}

/* XP captures the Start panel through WM_PRINT before its show animation.
 * The win32u default only prints the parent; include visible descendants in
 * the caller's DC for the explicitly selected external shell. */
static LRESULT external_shell_print( HWND hwnd, HDC dc, LPARAM flags )
{
    RECT rect, window;
    POINT origin = {0};
    HWND child;
    int saved;

    if ((flags & PRF_CHECKVISIBLE) && !IsWindowVisible( hwnd )) return 0;
    if (!(saved = SaveDC( dc ))) return 0;
    GetClientRect( hwnd, &rect );
    if (flags & PRF_NONCLIENT)
    {
        NtUserMessageCall( hwnd, WM_PRINT, (WPARAM)dc, PRF_NONCLIENT, 0, NtUserDefWindowProc, FALSE );
        external_shell_draw_nonclient( hwnd, dc );
        GetWindowRect( hwnd, &window );
        MapWindowPoints( hwnd, NULL, &origin, 1 );
        OffsetViewportOrgEx( dc, origin.x - window.left, origin.y - window.top, NULL );
    }
    IntersectClipRect( dc, rect.left, rect.top, rect.right, rect.bottom );
    if (flags & PRF_ERASEBKGND) SendMessageW( hwnd, WM_ERASEBKGND, (WPARAM)dc, 0 );
    if (flags & PRF_CLIENT) SendMessageW( hwnd, WM_PRINTCLIENT, (WPARAM)dc, flags );
    if (flags & PRF_CHILDREN)
    {
        /* Paint bottom-to-top so overlapping siblings preserve their Z order. */
        child = GetWindow( hwnd, GW_CHILD );
        if (child) child = GetWindow( child, GW_HWNDLAST );
        for (; child; child = GetWindow( child, GW_HWNDPREV ))
        {
            int child_saved;
            if (!(GetWindowLongW( child, GWL_STYLE ) & WS_VISIBLE)) continue;
            if (!(child_saved = SaveDC( dc ))) continue;
            if (flags & PRF_NONCLIENT)
            {
                GetWindowRect( child, &window );
                MapWindowPoints( NULL, hwnd, (POINT *)&window, 2 );
                origin.x = window.left;
                origin.y = window.top;
            }
            else
            {
                origin.x = origin.y = 0;
                MapWindowPoints( child, hwnd, &origin, 1 );
            }
            OffsetViewportOrgEx( dc, origin.x, origin.y, NULL );
            SendMessageW( child, WM_PRINT, (WPARAM)dc, flags & ~PRF_OWNED );
            RestoreDC( dc, child_saved );
        }
    }
    RestoreDC( dc, saved );
    if (flags & PRF_OWNED)
    {
        POINT parent = {0};
        MapWindowPoints( hwnd, NULL, &parent, 1 );
        if (flags & PRF_NONCLIENT)
        {
            GetWindowRect( hwnd, &window );
            parent.x = window.left;
            parent.y = window.top;
        }
        child = GetTopWindow( NULL );
        if (child) child = GetWindow( child, GW_HWNDLAST );
        for (; child; child = GetWindow( child, GW_HWNDPREV ))
        {
            if (GetWindow( child, GW_OWNER ) != hwnd || !IsWindowVisible( child )) continue;
            if (!(saved = SaveDC( dc ))) continue;
            GetWindowRect( child, &window );
            origin.x = window.left;
            origin.y = window.top;
            if (!(flags & PRF_NONCLIENT))
            {
                origin.x = origin.y = 0;
                MapWindowPoints( child, NULL, &origin, 1 );
            }
            OffsetViewportOrgEx( dc, origin.x - parent.x, origin.y - parent.y, NULL );
            SendMessageW( child, WM_PRINT, (WPARAM)dc, flags );
            RestoreDC( dc, saved );
        }
    }
    return 0;
}

/* The external shell's frames after DefWindowProc's own handling of MSG. */
static LRESULT external_shell_defwnd( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT result )
{
    switch (msg)
    {
    case WM_THEMECHANGED:
        if (!win4wine_external_shell()) break;
        external_shell_refresh_theme();
        if (!(GetWindowLongW( hwnd, GWL_STYLE ) & WS_CHILD))
            NtUserRedrawWindow( hwnd, NULL, 0, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW );
        break;
    case WM_NCPAINT:
        external_shell_paint_nonclient( hwnd, (HRGN)wparam );
        break;
    case WM_NCACTIVATE:
    case WM_SETTEXT:
    /* WM_SETICON repaints the caption with the classic code too, as when a
     * folder window shows the icon of the folder it navigated to. */
    case WM_SETICON:
        external_shell_draw_nonclient( hwnd, NULL );
        break;
    case WM_PRINT:
        if ((lparam & PRF_NONCLIENT) && !(lparam & (PRF_CHILDREN | PRF_OWNED)))
            external_shell_draw_nonclient( hwnd, (HDC)wparam );
        break;
    case WM_NCHITTEST:
        return external_shell_nonclient_hit( hwnd, lparam, result );
    case WM_NCLBUTTONDOWN:
        if (wparam == HTHELP) external_shell_track_help( hwnd );
        break;
    case WM_SYSCOMMAND:
        if ((wparam & 0xfff0) == SC_CONTEXTHELP) external_shell_context_help( hwnd );
        break;
    case WM_NCMOUSEMOVE:
    case WM_NCMOUSELEAVE:
        external_shell_nonclient_mouse( hwnd, msg );
        break;
    }
    return result;
}

/***********************************************************************
 *              DefWindowProcA (USER32.@)
 *
 * See DefWindowProcW.
 */
LRESULT WINAPI DefWindowProcA( HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam )
{
    LRESULT result = 0;
    HWND full_handle;

    if (!(full_handle = WIN_IsCurrentProcess( hwnd )))
    {
        if (!IsWindow( hwnd )) return 0;
        ERR( "called for other process window %p\n", hwnd );
        return 0;
    }
    hwnd = full_handle;

    SPY_EnterMessage( SPY_DEFWNDPROC, hwnd, msg, wParam, lParam );

    switch(msg)
    {
    case WM_PRINT:
        if (win4wine_external_shell() && (lParam & (PRF_CHILDREN | PRF_OWNED)))
            result = external_shell_print( hwnd, (HDC)wParam, lParam );
        else
            result = NtUserMessageCall( hwnd, msg, wParam, lParam, 0, NtUserDefWindowProc, TRUE );
        break;

    case WM_NCPAINT:
        result = external_shell_classic_nc_paint( hwnd, (HRGN)wParam, TRUE );
        break;

    case WM_SYSCOMMAND:
        result = NC_HandleSysCommand( hwnd, wParam, lParam );
        break;

    case WM_IME_CHAR:
        if (HIBYTE(wParam)) PostMessageA( hwnd, WM_CHAR, HIBYTE(wParam), lParam );
        PostMessageA( hwnd, WM_CHAR, LOBYTE(wParam), lParam );
        break;

    case WM_IME_KEYDOWN:
        result = PostMessageA( hwnd, WM_KEYDOWN, wParam, lParam );
        break;

    case WM_IME_KEYUP:
        result = PostMessageA( hwnd, WM_KEYUP, wParam, lParam );
        break;

    case WM_IME_COMPOSITION:
    {
        HWND ime_hwnd = NtUserQueryWindow( hwnd, WindowDefaultImeWindow );
        if (!ime_hwnd || ime_hwnd == NtUserGetParent( hwnd )) break;

        default_ime_compositionA( hwnd, wParam, lParam );
        /* fall through */
    }

    default:
        result = NtUserMessageCall( hwnd, msg, wParam, lParam, 0, NtUserDefWindowProc, TRUE );
        break;
    }

    result = external_shell_defwnd( hwnd, msg, wParam, lParam, result );

    SPY_ExitMessage( SPY_RESULT_DEFWND, hwnd, msg, result, wParam, lParam );
    return result;
}


/***********************************************************************
 *              DefWindowProcW (USER32.@) Calls default window message handler
 *
 * Calls default window procedure for messages not processed
 *  by application.
 *
 *  RETURNS
 *     Return value is dependent upon the message.
*/
LRESULT WINAPI DefWindowProcW(
    HWND hwnd,      /* [in] window procedure receiving message */
    UINT msg,       /* [in] message identifier */
    WPARAM wParam,  /* [in] first message parameter */
    LPARAM lParam )   /* [in] second message parameter */
{
    LRESULT result = 0;
    HWND full_handle;

    if (!(full_handle = WIN_IsCurrentProcess( hwnd )))
    {
        if (!IsWindow( hwnd )) return 0;
        ERR( "called for other process window %p\n", hwnd );
        return 0;
    }
    hwnd = full_handle;
    SPY_EnterMessage( SPY_DEFWNDPROC, hwnd, msg, wParam, lParam );

    switch(msg)
    {
    case WM_PRINT:
        if (win4wine_external_shell() && (lParam & (PRF_CHILDREN | PRF_OWNED)))
            result = external_shell_print( hwnd, (HDC)wParam, lParam );
        else
            result = NtUserMessageCall( hwnd, msg, wParam, lParam, 0, NtUserDefWindowProc, FALSE );
        break;

    case WM_NCPAINT:
        result = external_shell_classic_nc_paint( hwnd, (HRGN)wParam, FALSE );
        break;

    case WM_SYSCOMMAND:
        result = NC_HandleSysCommand( hwnd, wParam, lParam );
        break;

    case WM_IME_CHAR:
        PostMessageW( hwnd, WM_CHAR, wParam, lParam );
        break;

    case WM_IME_KEYDOWN:
        result = PostMessageW( hwnd, WM_KEYDOWN, wParam, lParam );
        break;

    case WM_IME_KEYUP:
        result = PostMessageW( hwnd, WM_KEYUP, wParam, lParam );
        break;

    case WM_IME_COMPOSITION:
    {
        HWND ime_hwnd = NtUserQueryWindow( hwnd, WindowDefaultImeWindow );
        if (!ime_hwnd || ime_hwnd == NtUserGetParent( hwnd )) break;

        default_ime_compositionW( hwnd, wParam, lParam );
        /* fall through */
    }

    default:
        result = NtUserMessageCall( hwnd, msg, wParam, lParam, 0, NtUserDefWindowProc, FALSE );
        break;
    }
    result = external_shell_defwnd( hwnd, msg, wParam, lParam, result );

    SPY_ExitMessage( SPY_RESULT_DEFWND, hwnd, msg, result, wParam, lParam );
    return result;
}
