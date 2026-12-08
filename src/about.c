/* 关于工具弹窗 + 检查更新：
 * 入口在运维报告页右上角「关于工具」按钮。弹窗为自建模态窗口
 * （风格同 pcicon.c：EnableWindow 禁主窗 + 局部消息循环）。
 * 检查更新：WinHTTP 同步请求 GitHub API releases/latest（UA 必需，
 * 超时 10s），解析 "tag_name":"vX.Y.Z" 后与 version.h 三段宏逐段比较；
 * 结果经 WM_APP_UPDATE 通道 PostMessage 回弹窗（lParam 为 HeapAlloc
 * 字符串，弹窗侧负责释放；弹窗提前关闭时 PostMessage 失败无害）。
 * 仅手动触发，无任何后台自动联网行为。 */

#include <windows.h>
#include <windowsx.h>
#include <winhttp.h>
#include "util.h"
#include "gui.h"
#include "version.h"

#define AB_REPO_URL   L"https://github.com/LuanJian/WinOpsTool"
#define AB_RELEASES   L"https://github.com/LuanJian/WinOpsTool/releases"
#define AB_API_PATH   L"/repos/LuanJian/WinOpsTool/releases/latest"

enum {
    AB_BTN_CHECK = 1,   /* 弹窗为独立窗口，控件 ID 从 1 起自成一域 */
    AB_BTN_OPEN,
    AB_BTN_CLOSE,
    AB_ST_TITLE,
    AB_ST_VER,
    AB_ST_DESC,
    AB_ST_REPO,
    AB_ST_STATUS,
    AB_ICO
};

#define AB_W 460
#define AB_H 250

static HWND g_wnd;          /* 当前弹窗（模态循环期间有效） */
static HWND g_check, g_open, g_status;
static BOOL g_done;

static HWND MkStatic(HWND p, int id, const WCHAR* text, int x, int y, int w, int h, DWORD extra)
{
    HWND s = CreateWindowExW(0, L"STATIC", text,
                             WS_CHILD | WS_VISIBLE | extra,
                             GuiScale(x), GuiScale(y), GuiScale(w), GuiScale(h),
                             p, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(s, WM_SETFONT, (WPARAM)GuiFont(), TRUE);
    return s;
}

/* ---------------- 版本比较 ---------------- */

/* "v0.0.43" / "0.0.43" -> 三段整数，成功返回 TRUE */
static BOOL ParseVer(const WCHAR* s, int* maj, int* min, int* pat)
{
    int v[3] = { 0, 0, 0 };
    int i;
    if (*s == L'v' || *s == L'V') s++;
    for (i = 0; i < 3; i++) {
        WCHAR* end;
        long n = wcstol(s, &end, 10);
        if (end == s || n < 0 || n > 9999) return FALSE;
        v[i] = (int)n;
        s = end;
        if (i < 2) {
            if (*s != L'.') return FALSE;
            s++;
        }
    }
    if (*s) return FALSE;
    *maj = v[0]; *min = v[1]; *pat = v[2];
    return TRUE;
}

static BOOL VerNewer(const WCHAR* remote)
{
    int rmaj, rmin, rpat;
    if (!ParseVer(remote, &rmaj, &rmin, &rpat)) return FALSE;
    if (rmaj != APP_VER_MAJOR) return rmaj > APP_VER_MAJOR;
    if (rmin != APP_VER_MINOR) return rmin > APP_VER_MINOR;
    return rpat > APP_VER_PATCH;
}

/* ---------------- GitHub API 拉取 ---------------- */

/* 成功返回 TRUE 并填充 tag（如 "v0.0.43"）；失败填充 err */
static BOOL FetchLatestTag(WCHAR* tag, DWORD tagCch, WCHAR* err, DWORD errCch)
{
    static const WCHAR HOST[] = L"api.github.com";
    HINTERNET ses = NULL, con = NULL, req = NULL;
    CHAR* body = NULL;
    size_t blen = 0, bcap = 0;
    DWORD status = 0, stLen = sizeof(status), got = 0;
    BOOL ok = FALSE;
    WCHAR ua[48];

    err[0] = 0;
    tag[0] = 0;
    wsprintfW(ua, L"WinOpsTool/%d.%d.%d", APP_VER_MAJOR, APP_VER_MINOR, APP_VER_PATCH);

    ses = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                      WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { lstrcpynW(err, L"初始化 WinHTTP 失败", (int)errCch); goto done; }
    WinHttpSetTimeouts(ses, 10000, 10000, 10000, 10000);

    con = WinHttpConnect(ses, HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!con) {
        lstrcpynW(err, L"无法连接 api.github.com（网络不可用或被拦截）", (int)errCch);
        goto done;
    }
    req = WinHttpOpenRequest(con, L"GET", AB_API_PATH, NULL, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!req) { lstrcpynW(err, L"创建请求失败", (int)errCch); goto done; }

    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, NULL)) {
        lstrcpynW(err, L"发送请求失败（超时或网络中断）", (int)errCch);
        goto done;
    }

    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &stLen,
                        WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        wsprintfW(err, L"服务返回状态码 %lu%s", status,
                  status == 403 ? L"（请求频率受限，请稍后再试）" : L"");
        goto done;
    }

    /* 读完整个响应体（UTF-8，tag 为 ASCII，窄字符处理即可） */
    for (;;) {
        CHAR tmp[8192];
        if (!WinHttpReadData(req, tmp, sizeof(tmp), &got) || got == 0) break;
        if (blen + got + 1 > bcap) {
            CHAR* nb;
            bcap = (blen + got + 1) * 2;
            if (body)
                nb = (CHAR*)HeapReAlloc(GetProcessHeap(), 0, body, bcap);
            else
                nb = (CHAR*)HeapAlloc(GetProcessHeap(), 0, bcap);
            if (!nb) { lstrcpynW(err, L"内存不足", (int)errCch); goto done; }
            body = nb;
        }
        memcpy(body + blen, tmp, got);
        blen += got;
        body[blen] = 0;
    }
    if (!body) { lstrcpynW(err, L"响应为空", (int)errCch); goto done; }

    /* 提取 "tag_name":"vX.Y.Z"（窄字符定位） */
    {
        static const CHAR KEY[] = "\"tag_name\":\"";
        const CHAR* p = strstr(body, KEY);
        const CHAR* q;
        size_t n;
        if (!p) { lstrcpynW(err, L"响应中未找到版本号（接口结构可能已变化）", (int)errCch); goto done; }
        p += sizeof(KEY) - 1;
        q = strchr(p, '"');
        if (!q || q == p) { lstrcpynW(err, L"版本号解析失败", (int)errCch); goto done; }
        n = (size_t)(q - p);
        if (n >= tagCch) n = tagCch - 1;
        {
            DWORD i;
            for (i = 0; i < n; i++) tag[i] = (WCHAR)(BYTE)p[i];
            tag[n] = 0;
        }
        /* 去 v 前缀统一展示 */
        if (tag[0] == L'v' || tag[0] == L'V') {
            WCHAR* s = tag;
            while ((*s = *(s + 1)) != 0) s++;
        }
    }
    ok = TRUE;

done:
    if (body) HeapFree(GetProcessHeap(), 0, body);
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    return ok;
}

/* ---------------- 检查更新线程 ---------------- */

/* code: 0=已是最新 1=有新版 2=失败；lParam=HeapAlloc 宽串（远端 tag 或错误文本），接收方释放 */
static DWORD WINAPI UpdateThread(LPVOID p)
{
    HWND wnd = (HWND)p;
    WCHAR tag[32], err[256];
    WCHAR* heap;
    size_t n;
    WPARAM code;
    BOOL newer;

    if (FetchLatestTag(tag, 32, err, 256)) {
        newer = VerNewer(tag);
        code = newer ? 1 : 0;
        n = wcslen(tag);
    } else {
        newer = FALSE;
        code = 2;
        n = wcslen(err);
        lstrcpynW(tag, err, 256);
    }
    heap = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (!heap) return 0;
    memcpy(heap, tag, (n + 1) * sizeof(WCHAR));
    PostMessageW(wnd, WM_APP_UPDATE, code, (LPARAM)heap);
    return 0;
}

/* ---------------- 弹窗过程 ---------------- */

static LRESULT CALLBACK AboutProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        WCHAR cur[64];
        HINSTANCE hInst = GetModuleHandleW(NULL);
        HICON ico = LoadIconW(hInst, MAKEINTRESOURCEW(1));
        wsprintfW(cur, L"当前版本 v%d.%d.%d", APP_VER_MAJOR, APP_VER_MINOR, APP_VER_PATCH);

        CreateWindowExW(0, L"STATIC", NULL, WS_CHILD | WS_VISIBLE | SS_ICON,
                        GuiScale(18), GuiScale(18), GuiScale(32), GuiScale(32),
                        hwnd, (HMENU)(INT_PTR)AB_ICO, hInst, NULL);
        SendDlgItemMessageW(hwnd, AB_ICO, STM_SETICON, (WPARAM)ico, 0);

        MkStatic(hwnd, AB_ST_TITLE, L"WinOpsTool 桌面运维工具", 64, 16, 340, 20, 0);
        MkStatic(hwnd, AB_ST_VER, cur, 64, 42, 340, 18, 0);
        MkStatic(hwnd, AB_ST_DESC,
                 L"面向企业 IT 支持的绿色单文件运维工具\n"
                 L"（纯 C + Win32 API，零第三方库、零运行时依赖），\n"
                 L"覆盖员工电脑日常支持的高频场景：系统加域、网络体检与修复、\n"
                 L"故障排查、系统管理、安全基线与标准化配置。",
                 18, 76, AB_W - 36, 64, 0);
        MkStatic(hwnd, AB_ST_REPO, L"github.com/LuanJian/WinOpsTool", 18, 146, 300, 18, 0);
        g_status = MkStatic(hwnd, AB_ST_STATUS,
                            L"点击「检查更新」对比 GitHub 最新发布版本",
                            18, 170, AB_W - 36, 18, 0);

        g_check = GuiButton(hwnd, AB_BTN_CHECK, L"检查更新", 18, 204, 100, 30);
        g_open  = GuiButton(hwnd, AB_BTN_OPEN,  L"打开发布页", 126, 204, 110, 30);
        ShowWindow(g_open, SW_HIDE);
        GuiButton(hwnd, AB_BTN_CLOSE, L"关闭", AB_W - 118, 204, 100, 30);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
        /* STATIC 默认灰底（COLOR_BTNFACE）在白色面板上形成灰块，改透明 */
        SetBkMode((HDC)wParam, TRANSPARENT);
        return (LRESULT)GetStockObject(NULL_BRUSH);

    case WM_APP_UPDATE: {
        WCHAR* s = (WCHAR*)lParam;
        WCHAR txt[320];
        switch (wParam) {
        case 0:
            wsprintfW(txt, L"√ 当前已是最新版本（v%d.%d.%d）",
                      APP_VER_MAJOR, APP_VER_MINOR, APP_VER_PATCH);
            SetWindowTextW(g_status, txt);
            break;
        case 1:
            wsprintfW(txt, L"● 发现新版本 %s（当前 v%d.%d.%d）",
                      s ? s : L"?", APP_VER_MAJOR, APP_VER_MINOR, APP_VER_PATCH);
            SetWindowTextW(g_status, txt);
            ShowWindow(g_open, SW_SHOW);
            break;
        default:
            wsprintfW(txt, L"× 检查失败：%s", s ? s : L"未知错误");
            SetWindowTextW(g_status, txt);
            break;
        }
        if (s) HeapFree(GetProcessHeap(), 0, s);
        EnableWindow(g_check, TRUE);
        SetFocus(g_check);
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam), code = HIWORD(wParam);
        (void)code;
        switch (id) {
        case AB_BTN_CHECK:
            SetWindowTextW(g_status, L"正在检查更新…");
            EnableWindow(g_check, FALSE);
            {
                HANDLE t = CreateThread(NULL, 0, UpdateThread, hwnd, 0, NULL);
                if (!t) {
                    SetWindowTextW(g_status, L"× 启动检查线程失败");
                    EnableWindow(g_check, TRUE);
                } else {
                    CloseHandle(t);
                }
            }
            return 0;
        case AB_BTN_OPEN:
            ShellExecuteW(hwnd, L"open", AB_RELEASES, NULL, NULL, SW_SHOWNORMAL);
            return 0;
        case AB_BTN_CLOSE:
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        g_done = TRUE;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_wnd == hwnd) g_wnd = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void About_Open(HWND main)
{
    static BOOL clsDone = FALSE;
    WNDCLASSW wc;
    RECT rw;
    MSG msg;
    int vw, vh;

    if (g_wnd) { SetForegroundWindow(g_wnd); return; }

    if (!clsDone) {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc   = AboutProc;
        wc.hInstance     = GetModuleHandleW(NULL);
        wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
        wc.hbrBackground = GuiPanelBrush();
        wc.lpszClassName = L"WinOpsAbout";
        RegisterClassW(&wc);
        clsDone = TRUE;
    }

    /* 客户区按当前 DPI 缩放后再交给 AdjustWindowRect——控件坐标全部经 GuiScale，
     * 若此处用逻辑值，高 DPI 下按钮会落到客户区外（不可见/被裁） */
    rw.left = 0; rw.top = 0; rw.right = GuiScale(AB_W); rw.bottom = GuiScale(AB_H);
    AdjustWindowRect(&rw, WS_CAPTION | WS_SYSMENU, FALSE);
    vw = rw.right - rw.left;
    vh = rw.bottom - rw.top;

    {
        RECT rm;
        GetWindowRect(main, &rm);
        g_done = FALSE;
        EnableWindow(main, FALSE);
        g_wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"WinOpsAbout", L"关于 WinOpsTool",
                                WS_CAPTION | WS_SYSMENU,
                                rm.left + ((rm.right - rm.left) - vw) / 2,
                                rm.top  + ((rm.bottom - rm.top) - vh) / 2,
                                vw, vh, main, NULL, GetModuleHandleW(NULL), NULL);
        if (!g_wnd) { EnableWindow(main, TRUE); return; }
        ShowWindow(g_wnd, SW_SHOW);
        UpdateWindow(g_wnd);
        while (!g_done && GetMessageW(&msg, NULL, 0, 0) > 0) {
            if (msg.message == WM_QUIT) { g_done = TRUE; PostQuitMessage((int)msg.wParam); break; }
            if (!IsDialogMessageW(g_wnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        EnableWindow(main, TRUE);
        SetForegroundWindow(main);
    }
}
