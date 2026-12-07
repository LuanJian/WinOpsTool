#include <windows.h>
#include <commctrl.h>
#include "gui.h"

static HFONT g_font    = NULL;
static HFONT g_fontBold = NULL;
static int   g_dpi     = 96;
static HBRUSH g_brPanel = NULL;
static HBRUSH g_brLog   = NULL;

void GuiInit(void)
{
    HDC dc = GetDC(NULL);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);

    g_font = CreateFontW(-GuiScale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                         L"Microsoft YaHei UI");
    if (!g_font)
        g_font = CreateFontW(-GuiScale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                             L"MS Shell Dlg 2");

    g_fontBold = CreateFontW(-GuiScale(12), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                             L"Microsoft YaHei UI");
    if (!g_fontBold) { g_fontBold = g_font; }

    g_brPanel = CreateSolidBrush(GUI_COLOR_PANEL);
    g_brLog   = CreateSolidBrush(GUI_COLOR_LOG);
}

int GuiScale(int v) { return MulDiv(v, g_dpi, 96); }

HFONT GuiFont(void)     { return g_font; }
HFONT GuiBoldFont(void) { return g_fontBold; }
HBRUSH GuiPanelBrush(void) { return g_brPanel; }
HBRUSH GuiLogBrush(void)   { return g_brLog; }

static HWND Mk(DWORD ex, const WCHAR* cls, const WCHAR* text, DWORD style,
               HWND parent, int id, int x, int y, int w, int h)
{
    HWND ctl = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style,
                               GuiScale(x), GuiScale(y), GuiScale(w), GuiScale(h),
                               parent, (HMENU)(INT_PTR)id, NULL, NULL);
    if (ctl && g_font)
        SendMessageW(ctl, WM_SETFONT, (WPARAM)g_font, TRUE);
    return ctl;
}

HWND GuiLabel(HWND p, int id, const WCHAR* text, int x, int y, int w, int h)
{
    return Mk(0, L"STATIC", text, SS_LEFT, p, id, x, y, w, h);
}

HWND GuiGroup(HWND p, int id, const WCHAR* text, int x, int y, int w, int h)
{
    HWND hctl = Mk(0, L"BUTTON", text, BS_GROUPBOX, p, id, x, y, w, h);
    if (hctl && g_fontBold)
        SendMessageW(hctl, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
    return hctl;
}

HWND GuiButton(HWND p, int id, const WCHAR* text, int x, int y, int w, int h)
{
    return Mk(0, L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, p, id, x, y, w, h);
}

HWND GuiButtonPrimary(HWND p, int id, const WCHAR* text, int x, int y, int w, int h)
{
    return Mk(0, L"BUTTON", text, BS_DEFPUSHBUTTON | WS_TABSTOP, p, id, x, y, w, h);
}

HWND GuiCheck(HWND p, int id, const WCHAR* text, int x, int y, int w, int h)
{
    return Mk(0, L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, p, id, x, y, w, h);
}

HWND GuiEdit(HWND p, int id, int x, int y, int w, int h, DWORD extraStyles)
{
    return Mk(WS_EX_CLIENTEDGE, L"EDIT", L"",
              ES_AUTOHSCROLL | ES_CENTER | WS_TABSTOP | extraStyles,
              p, id, x, y, w, h);
}

HWND GuiCombo(HWND p, int id, int x, int y, int w, int h)
{
    HWND ctl = Mk(WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
              CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS |
              WS_TABSTOP | WS_VSCROLL, p, id, x, y, w, h + 200);
    if (ctl) {
        int ih = GuiScale(26);
        RECT rc;
        SendMessageW(ctl, CB_SETITEMHEIGHT, (WPARAM)(UINT)-1, ih);
        GetWindowRect(ctl, &rc);
        SetWindowPos(ctl, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOREDRAW | SWP_NOACTIVATE);
    }
    return ctl;
}

HWND GuiList(HWND p, int id, int x, int y, int w, int h)
{
    return Mk(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
              LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS |
              WS_VSCROLL | WS_HSCROLL | WS_TABSTOP,
              p, id, x, y, w, h);
}

void GuiListMeasure(HWND ctl, MEASUREITEMSTRUCT* mi)
{
    HDC dc = GetDC(ctl);
    HFONT of = (HFONT)SelectObject(dc, GuiFont());
    TEXTMETRICW tm;

    GetTextMetricsW(dc, &tm);
    SelectObject(dc, of);
    ReleaseDC(ctl, dc);
    mi->itemHeight = tm.tmHeight + 8;
}

void GuiComboMeasure(HWND ctl, MEASUREITEMSTRUCT* mi)
{
    HDC dc = GetDC(ctl);
    HFONT of = (HFONT)SelectObject(dc, GuiFont());
    TEXTMETRICW tm;

    GetTextMetricsW(dc, &tm);
    SelectObject(dc, of);
    ReleaseDC(ctl, dc);
    mi->itemHeight = tm.tmHeight + 8;
}

void GuiComboDraw(HWND ctl, DRAWITEMSTRUCT* di)
{
    HDC dc = di->hDC;
    RECT rc = di->rcItem;
    WCHAR text[256];
    HFONT of;
    COLORREF bg, fg;
    BOOL dropSel  = (di->itemState & ODS_SELECTED) && di->itemID != (UINT)-1;
    BOOL disabled = (di->itemState & ODS_DISABLED) != 0;

    if (dropSel)       { bg = GetSysColor(COLOR_HIGHLIGHT); fg = GetSysColor(COLOR_HIGHLIGHTTEXT); }
    else if (disabled) { bg = GUI_COLOR_PANEL;             fg = GetSysColor(COLOR_GRAYTEXT); }
    else               { bg = GUI_COLOR_PANEL;             fg = GUI_COLOR_TEXT; }

    {
        HBRUSH br = CreateSolidBrush(bg);
        FillRect(dc, &rc, br);
        DeleteObject(br);
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, fg);

    text[0] = 0;
    if (di->itemID != (UINT)-1) {
        /* 只在条目能放进缓冲时取文本，超长条目按空处理，防止 CB_GETLBTEXT 溢出 */
        LRESULT len = SendMessageW(ctl, CB_GETLBTEXTLEN, di->itemID, 0);
        if (len > 0 && len < 256)
            SendMessageW(ctl, CB_GETLBTEXT, di->itemID, (LPARAM)text);
    } else
        GetWindowTextW(ctl, text, 256);

    of = (HFONT)SelectObject(dc, GuiFont());
    {
        SIZE sz;
        int tx, ty;
        GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
        tx = rc.left + ((rc.right - rc.left) - sz.cx) / 2;
        ty = rc.top  + ((rc.bottom - rc.top) - sz.cy) / 2;
        if (tx < rc.left + 1) tx = rc.left + 1;
        TextOutW(dc, tx, ty, text, (int)wcslen(text));
    }
    SelectObject(dc, of);

    if (di->itemState & ODS_FOCUS) DrawFocusRect(dc, &rc);
}

HWND GuiLog(HWND p, int id, int x, int y, int w, int h)
{
    return Mk(WS_EX_CLIENTEDGE, L"EDIT", L"",
              ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
              p, id, x, y, w, h);
}
