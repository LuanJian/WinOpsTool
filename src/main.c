#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <strsafe.h>
#include "util.h"
#include "config.h"
#include "gui.h"
#include "pages.h"

static const WCHAR MAIN_CLASS[]  = L"WinOpsMainWnd";
static const WCHAR PANEL_CLASS[] = L"WinOpsPanel";

#define IDC_MAIN_TAB 100
#define IDC_MAIN_ABOUT 1600   /* 页签栏右侧常驻「关于工具」按钮（避开 200~1499 页 ID 段） */

#define APP_CLIENT_W 1040
#define APP_CLIENT_H 724
#define MAIN_STYLE   (WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX)

/* 单实例：互斥体放在 Local\ 会话命名空间——每个登录会话各允许一份，
 * 同会话内第二次启动不再开新窗口，而是唤醒已运行的实例。
 * 已有实例尚未建好窗口时最多等待 5 秒；超时仍无窗口（互斥体被其他进程占用等）
 * 则照常启动，避免程序被同名对象占位而永远打不开。 */
#define SINGLE_INSTANCE_MUTEX L"Local\\WinOpsTool_SingleInstance_7E3F5A2C-9B14-4D6A-8C25-0F1B2D3E4A70"

static HWND g_tab;
static HWND g_status;
static HWND g_aboutBtn;
static HWND g_panel[PAGE_COUNT];
static HANDLE g_hInstanceMutex = NULL;

static int Scale(int v) { return GuiScale(v); }

static HWND FindRunningInstance(void)
{
    HWND hwnd = NULL;
    int i;
    for (i = 0; i < 50; i++) {
        hwnd = FindWindowW(MAIN_CLASS, NULL);
        if (hwnd) break;
        Sleep(100);
    }
    return hwnd;
}

static void ForceForeground(HWND hwnd)
{
    HWND fg = GetForegroundWindow();
    DWORD fgTid = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD myTid = GetCurrentThreadId();

    if (SetForegroundWindow(hwnd)) return;
    /* 前台锁定导致置前失败：借用前台线程的输入队列后再置前 */
    if (fgTid && fgTid != myTid && AttachThreadInput(myTid, fgTid, TRUE)) {
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        AttachThreadInput(myTid, fgTid, FALSE);
    }
}

static void ActivateRunningInstance(void)
{
    HWND hwnd = FindRunningInstance();
    DWORD pid = 0;

    if (!hwnd) return;
    GetWindowThreadProcessId(hwnd, &pid);
    /* 把自己的前台权限授予已有实例，便于其自行置前 */
    if (pid) AllowSetForegroundWindow(pid);
    if (PostMessageW(hwnd, WM_APP_ACTIVATE, 0, 0)) return;
    /* 消息发不过去（完整性级别不同等）：直接跨进程恢复窗口 */
    ShowWindowAsync(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd);
}

static LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_COMMAND:
        SendMessageW(GetMainHwnd(), WM_COMMAND, wParam, lParam);
        return 0;
    case WM_NOTIFY:
        SendMessageW(GetMainHwnd(), WM_NOTIFY, wParam, lParam);
        return 0;
    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT* mi = (MEASUREITEMSTRUCT*)lParam;
        WCHAR cls[32];
        GetClassNameW(GetDlgItem(hwnd, (int)mi->CtlID), cls, 32);
        if (lstrcmpiW(cls, L"ComboBox") == 0)
            GuiComboMeasure(GetDlgItem(hwnd, (int)mi->CtlID), mi);
        else if (lstrcmpiW(cls, L"ListBox") == 0)
            GuiListMeasure(GetDlgItem(hwnd, (int)mi->CtlID), mi);
        else
            return TRUE;
        return TRUE;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT* di = (DRAWITEMSTRUCT*)lParam;
        WCHAR cls[32];
        GetClassNameW(di->hwndItem, cls, 32);
        if (lstrcmpiW(cls, L"ComboBox") == 0) {
            GuiComboDraw(di->hwndItem, di);
            return TRUE;
        }
        if (lstrcmpiW(cls, L"ListBox") == 0) {
            if (di->CtlID == LBX_DRV_LIST)
                DrvPage_DrawItem(di);
            else
                SysMgmtPage_DrawItem(di);
            return TRUE;
        }
        break;
    }
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wParam;
        SetBkColor(dc, GUI_COLOR_PANEL);
        SetTextColor(dc, GUI_COLOR_TEXT);
        return (LRESULT)GuiPanelBrush();
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wParam;
        HWND ctl = (HWND)lParam;
        WCHAR cls[32];
        GetClassNameW(ctl, cls, 32);
        if (lstrcmpiW(cls, L"edit") == 0) {
            /* 只读编辑框（ES_READONLY 走 STATIC 消息）：与普通输入框同款配色 */
            SetBkColor(dc, GUI_COLOR_PANEL);
            SetTextColor(dc, GUI_COLOR_TEXT);
            return (LRESULT)GuiPanelBrush();
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GUI_COLOR_TEXT);
        return (LRESULT)GuiPanelBrush();
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void Layout(HWND hwnd)
{
    RECT rc, rs;
    int w, h, sh, pw, ph, i;

    SendMessageW(g_status, WM_SIZE, 0, 0);
    GetWindowRect(g_status, &rs);
    sh = rs.bottom - rs.top;

    GetClientRect(hwnd, &rc);
    w = rc.right;
    h = rc.bottom;

    MoveWindow(g_tab, 0, 0, w, Scale(34), TRUE);
    MoveWindow(g_aboutBtn, w - Scale(100), Scale(4), Scale(90), Scale(26), TRUE);
    pw = w - Scale(6);
    ph = h - Scale(30) - sh - Scale(4);
    for (i = 0; i < PAGE_COUNT; i++)
        MoveWindow(g_panel[i], Scale(3), Scale(30), pw, ph, TRUE);

    JoinPage_Layout(pw, ph);
    FixPage_Layout(pw, ph);
    SysMgmtPage_Layout(pw, ph);
    NewPcPage_Layout(pw, ph);
    SoftMgrPage_Layout(pw, ph);
    DrvPage_Layout(pw, ph);
    ReportPage_Layout(pw, ph);
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_SIZE:
        Layout(hwnd);
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lParam;
        RECT r;
        r.left = 0; r.top = 0;
        r.right = Scale(APP_CLIENT_W); r.bottom = Scale(APP_CLIENT_H);
        AdjustWindowRect(&r, MAIN_STYLE, FALSE);
        mmi->ptMinTrackSize.x = mmi->ptMaxTrackSize.x = r.right - r.left;
        mmi->ptMinTrackSize.y = mmi->ptMaxTrackSize.y = r.bottom - r.top;
        return 0;
    }

    case WM_NOTIFY: {
        LPNMHDR nm = (LPNMHDR)lParam;
        if (nm->idFrom == IDC_MAIN_TAB && nm->code == TCN_SELCHANGE) {
            int cur = TabCtrl_GetCurSel(g_tab);
            int i;
            for (i = 0; i < PAGE_COUNT; i++)
                ShowWindow(g_panel[i], i == cur ? SW_SHOW : SW_HIDE);
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = (int)LOWORD(wParam);
        int code = (int)HIWORD(wParam);
        if (UiBusy()) { MessageBeep(MB_ICONEXCLAMATION); return 0; }
        if (id == IDC_MAIN_ABOUT) {
            About_Open(hwnd);
            return 0;
        }
        if ((id >= ID_DOMAIN_BASE && id < ID_TOOL_BASE) ||
            (id >= ID_SMB_BASE    && id < ID_SMB_BASE + 100))
            JoinPage_Command(id, code);
        else if (id >= ID_TOOL_BASE && id < ID_SYSM_BASE)
            ReportPage_Command(id, code);
        else if (id >= ID_SYSM_BASE && id < ID_FIX_BASE)
            SysMgmtPage_Command(id, code);
        else if (id >= ID_FIX_BASE && id < ID_SMB_BASE)
            FixPage_Command(id, code);
        else if (id >= ID_NEWPC_BASE && id < ID_NEWPC_BASE + 200)
            NewPcPage_Command(id, code);
        else if (id >= ID_SOFTMGMT_BASE && id < ID_DRV_BASE)
            SoftMgrPage_Command(id, code);
        else if (id >= ID_DRV_BASE && id < ID_DRV_BASE + 100)
            DrvPage_Command(id, code);
        return 0;
    }

    case WM_APP_ACTIVATE: {
        /* 第二次启动：主窗口从最小化恢复并置前；若正开着子窗口（网络测试等），一并恢复 */
        HWND popup = GetLastActivePopup(hwnd);
        ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
        if (popup && popup != hwnd && IsIconic(popup)) ShowWindow(popup, SW_RESTORE);
        ForceForeground(hwnd);
        return 0;
    }

    case WM_APP_LOG:
    case WM_APP_LOG_RAW: {
        WCHAR* s = (WCHAR*)lParam;
        if (s) {
            AppendLogText(ActiveLog(), s);
            if (msg == WM_APP_LOG || !s[0] || s[wcslen(s) - 1] != L'\n')
                AppendLogText(ActiveLog(), L"\r\n");
            HeapFree(GetProcessHeap(), 0, s);
        }
        return 0;
    }

    case WM_APP_PKGLIST: {
        SoftMgrPage_OnPkgList((struct PkgListMsg*)lParam);
        return 0;
    }

    case WM_APP_DONE: {
        WCHAR* s = (WCHAR*)lParam;
        UiSetBusy(FALSE);
        if (s) {
            SendMessageW(g_status, SB_SETTEXTW, 0, (LPARAM)s);
            HeapFree(GetProcessHeap(), 0, s);
        }
        return 0;
    }

    case WM_CLOSE:
        /* 任务进行中关窗会直接结束工作线程：先确认，避免误关 */
        if (UiBusy() &&
            MessageBoxW(hwnd,
                L"有任务正在执行，此时关闭会直接中断它（已做的改动不会回滚）。\n\n"
                L"确定要关闭吗？", APP_TITLE,
                MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK)
            return 0;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void CreateControls(HWND hwnd)
{
    static const WCHAR* tabNames[PAGE_COUNT] = {
        L"系统加域", L"新机配置", L"软件管理", L"系统管理", L"故障修复", L"驱动管理", L"运维报告"
    };
    TCITEMW ti;
    int i;

    g_status = CreateWindowExW(0, STATUSCLASSNAMEW, L"就绪",
                               WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                               0, 0, 0, 0, hwnd, (HMENU)900, NULL, NULL);
    SendMessageW(g_status, WM_SETFONT, (WPARAM)GuiFont(), TRUE);

    g_tab = CreateWindowExW(0, WC_TABCONTROLW, NULL,
                            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_TABS,
                            0, 0, 100, 34, hwnd, (HMENU)IDC_MAIN_TAB, NULL, NULL);
    SendMessageW(g_tab, WM_SETFONT, (WPARAM)GuiFont(), TRUE);
    TabCtrl_SetItemSize(g_tab, Scale(128), Scale(28));

    /* 页签栏右端常驻「关于工具」（v0.0.44 自运维报告页内移出） */
    g_aboutBtn = GuiButton(hwnd, IDC_MAIN_ABOUT, L"关于工具", 0, 0, Scale(90), Scale(26));

    for (i = 0; i < PAGE_COUNT; i++) {
        ZeroMemory(&ti, sizeof(ti));
        ti.mask = TCIF_TEXT;
        ti.pszText = (LPWSTR)tabNames[i];
        TabCtrl_InsertItem(g_tab, i, &ti);

        g_panel[i] = CreateWindowExW(0, PANEL_CLASS, NULL,
                                     WS_CHILD | WS_CLIPSIBLINGS,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)(110 + i), NULL, NULL);
    }

    JoinPage_Init(g_panel[0]);
    NewPcPage_Init(g_panel[1]);
    SoftMgrPage_Init(g_panel[2]);
    SysMgmtPage_Init(g_panel[3]);
    FixPage_Init(g_panel[4]);
    DrvPage_Init(g_panel[5]);
    ReportPage_Init(g_panel[6]);

    ShowWindow(g_panel[0], SW_SHOW);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR lpCmdLine, int nShow)
{
    WNDCLASSW wc;
    MSG msg;
    WSADATA wsa;
    RECT r;
    HWND hwnd;
    BOOL newConfig;

    (void)hPrev; (void)lpCmdLine;

    g_hInstanceMutex = CreateMutexW(NULL, TRUE, SINGLE_INSTANCE_MUTEX);
    if (g_hInstanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        /* 已有实例在运行：唤醒它，本进程退出（不碰配置与数据文件，避免并发） */
        ActivateRunningInstance();
        CloseHandle(g_hInstanceMutex);
        g_hInstanceMutex = NULL;
        return 0;
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        MessageBoxW(NULL, L"初始化网络组件 (Winsock) 失败。", APP_TITLE, MB_ICONERROR);
        return 1;
    }
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    MigrateLegacyDataFiles();
    newConfig = ConfigEnsureDefault();

    GuiInit();

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc   = MainProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon         = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = MAIN_CLASS;
    RegisterClassW(&wc);

    wc.lpfnWndProc   = PanelProc;
    wc.hIcon         = NULL;
    wc.lpszClassName = PANEL_CLASS;
    RegisterClassW(&wc);

    r.left = 0; r.top = 0; r.right = Scale(APP_CLIENT_W); r.bottom = Scale(APP_CLIENT_H);
    AdjustWindowRect(&r, MAIN_STYLE, FALSE);

    hwnd = CreateWindowExW(0, MAIN_CLASS, APP_TITLE_MAIN, MAIN_STYLE,
                           CW_USEDEFAULT, CW_USEDEFAULT,
                           r.right - r.left, r.bottom - r.top,
                           NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;

    SetMainHwnd(hwnd);
    CreateControls(hwnd);
    Layout(hwnd);
    ShowWindow(hwnd, nShow);
    UpdateWindow(hwnd);

    /* 登录账户提醒：当前登录用户非内置 Administrator 时输出引导。
     * 提醒定向到系统加域页日志（默认显示页）。 */
    {
        WCHAR acc[64];
        JoinPage_ActivateLog();
        LoggedUserName(acc, 64);
        if (acc[0] && lstrcmpiW(acc, L"Administrator") != 0) {
            PostLog(L"—— 登录账户提醒 ——");
            PostLog(L"当前登录账户：%s（非内置 Administrator）。", acc);
            PostLog(L"建议：如需以最高权限账户执行运维操作，可先在\"系统加域\"页点击【启用本地管理员】");
            PostLog(L"启用内置 Administrator（config.ini adminPassword 已填时同时设置密码），");
            PostLog(L"然后注销/切换用户，以 Administrator 登录后再运行本工具。");
        }
    }

    if (!IsAdmin())
        MessageBoxW(hwnd,
            L"当前未以管理员身份运行，加域、修改网络配置等功能将不可用。\n"
            L"请右键选择\"以管理员身份运行\"。",
            APP_TITLE, MB_ICONWARNING);

    if (newConfig)
        MessageBoxW(hwnd,
            L"首次运行：已在程序目录 Config 子目录生成默认配置文件 config.ini。\n\n"
            L"请用记事本按公司环境修改（域名、域账号、DNS、安装清单等），\n"
            L"修改保存后无需重启程序即可生效。",
            APP_TITLE, MB_ICONINFORMATION);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    CoUninitialize();
    WSACleanup();
    return (int)msg.wParam;
}
