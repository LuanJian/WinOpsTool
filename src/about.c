
#include <windows.h>
#include <windowsx.h>
#include <winhttp.h>
#include <strsafe.h>
#include "util.h"
#include "gui.h"
#include "version.h"

#define AB_API_PATH   L"/repos/LuanJian/WinOpsTool/releases/latest"
#define AB_DL_HOST    L"github.com"
#define AB_DL_PATH    L"/LuanJian/WinOpsTool/releases/latest/download/WinOpsTool.exe"
#define AB_DL_NAME    L"WinOpsTool-new.exe"
#define AB_OLD_NAME   L"WinOpsTool-old.exe"

enum {
    AB_BTN_DOWNLOAD = 1,
    AB_ST_CUR,
    AB_ST_LATEST,
    AB_ST_DESC,
    AB_ICO
};

#define AB_W 460
#define AB_H 168

static HWND g_wnd;
static HWND g_download, g_latest;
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

static DWORD WINAPI UpdateThread(LPVOID p)
{
    HWND wnd = (HWND)p;
    WCHAR tag[32], err[256];
    WCHAR* msg;
    WCHAR* heap;
    size_t n;
    WPARAM code;

    if (FetchLatestTag(tag, 32, err, 256)) {
        code = VerNewer(tag) ? 1 : 0;
        msg = tag;
    } else {
        code = 2;
        msg = err;
    }
    n = wcslen(msg);
    heap = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (!heap) return 0;
    memcpy(heap, msg, (n + 1) * sizeof(WCHAR));
    if (!PostMessageW(wnd, WM_APP_UPDATE, code, (LPARAM)heap))
        HeapFree(GetProcessHeap(), 0, heap);
    return 0;
}

static BOOL DownloadExe(WCHAR* out, DWORD outCch, WCHAR* err, DWORD errCch)
{
    HINTERNET ses = NULL, con = NULL, req = NULL;
    DWORD status = 0, stLen = sizeof(status), got = 0;
    HANDLE file = INVALID_HANDLE_VALUE;
    BOOL ok = FALSE, first = TRUE;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WCHAR ua[48], dir[MAX_PATH], full[MAX_PATH];
    WCHAR* slash;

    err[0] = 0;
    out[0] = 0;
    full[0] = 0;
    wsprintfW(ua, L"WinOpsTool/%d.%d.%d", APP_VER_MAJOR, APP_VER_MINOR, APP_VER_PATCH);

    ses = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                      WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { lstrcpynW(err, L"初始化 WinHTTP 失败", (int)errCch); goto done; }
    WinHttpSetTimeouts(ses, 10000, 10000, 30000, 30000);
    WinHttpSetOption(ses, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));

    con = WinHttpConnect(ses, AB_DL_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!con) { lstrcpynW(err, L"无法连接 github.com（网络不可用或被拦截）", (int)errCch); goto done; }
    req = WinHttpOpenRequest(con, L"GET", AB_DL_PATH, NULL, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!req) { lstrcpynW(err, L"创建下载请求失败", (int)errCch); goto done; }
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, NULL)) {
        lstrcpynW(err, L"下载请求失败（超时或网络中断）", (int)errCch); goto done;
    }

    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &stLen,
                        WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        wsprintfW(err, L"下载失败，服务返回状态码 %lu%s", status,
                  status == 403 ? L"（请求频率受限，请稍后再试）" : L"");
        goto done;
    }

    {
        DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) { lstrcpynW(err, L"无法定位程序目录", (int)errCch); goto done; }
        slash = wcsrchr(dir, L'\\');
        if (slash) *(slash + 1) = 0; else dir[0] = 0;
    }
    if (lstrlenW(dir) + lstrlenW(AB_DL_NAME) >= (int)outCch) {
        lstrcpynW(err, L"目标路径过长", (int)errCch); goto done;
    }
    lstrcpynW(full, dir, MAX_PATH);
    lstrcatW(full, AB_DL_NAME);

    file = CreateFileW(full, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        wsprintfW(err, L"无法写入 %s（文件被占用或无写权限）", AB_DL_NAME);
        goto done;
    }

    for (;;) {
        BYTE buf[8192];
        DWORD written = 0;
        if (!WinHttpReadData(req, buf, sizeof(buf), &got)) {
            lstrcpynW(err, L"读取下载数据失败", (int)errCch); goto done;
        }
        if (got == 0) break;
        if (first) {
            first = FALSE;
            if (got < 2 || buf[0] != 'M' || buf[1] != 'Z') {
                lstrcpynW(err, L"下载内容不是可执行文件（发布包可能未上传 exe）", (int)errCch);
                goto done;
            }
        }
        if (!WriteFile(file, buf, got, &written, NULL) || written != got) {
            lstrcpynW(err, L"写入文件失败（磁盘空间不足？）", (int)errCch); goto done;
        }
    }
    CloseHandle(file);
    file = INVALID_HANDLE_VALUE;

    {
        WCHAR curFull[MAX_PATH], oldFull[MAX_PATH];
        DWORD n = GetModuleFileNameW(NULL, curFull, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) {
            lstrcpynW(err, L"无法定位当前程序路径", (int)errCch);
            goto done;
        }
        if (lstrlenW(dir) + lstrlenW(AB_OLD_NAME) >= MAX_PATH) {
            lstrcpynW(err, L"目标路径过长", (int)errCch);
            goto done;
        }
        lstrcpynW(oldFull, dir, MAX_PATH);
        lstrcatW(oldFull, AB_OLD_NAME);
        DeleteFileW(oldFull);
        if (!MoveFileW(curFull, oldFull)) {
            lstrcpynW(err, L"无法重命名当前程序（请关闭占用该文件的进程后重试）", (int)errCch);
            goto done;
        }
        if (!MoveFileW(full, curFull)) {
            MoveFileW(oldFull, curFull);
            lstrcpynW(err, L"新文件安装失败，已还原原程序", (int)errCch);
            goto done;
        }
        lstrcpynW(out, curFull, (int)outCch);
    }
    ok = TRUE;

done:
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!ok && full[0]) DeleteFileW(full);
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    return ok;
}

static DWORD WINAPI DownloadThread(LPVOID p)
{
    HWND wnd = (HWND)p;
    WCHAR path[MAX_PATH], err[256];
    WCHAR* msg;
    WCHAR* heap;
    size_t n;
    WPARAM code;

    if (DownloadExe(path, MAX_PATH, err, 256)) {
        code = 0;
        msg = path;
    } else {
        code = 1;
        msg = err;
    }
    n = wcslen(msg);
    heap = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (!heap) return 0;
    memcpy(heap, msg, (n + 1) * sizeof(WCHAR));
    if (!PostMessageW(wnd, WM_APP_DOWNLOAD, code, (LPARAM)heap))
        HeapFree(GetProcessHeap(), 0, heap);
    return 0;
}

static LRESULT CALLBACK AboutProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        WCHAR cur[64];
        HINSTANCE hInst = GetModuleHandleW(NULL);
        HICON ico = LoadIconW(hInst, MAKEINTRESOURCEW(1));
        HANDLE t;
        wsprintfW(cur, L"当前版本 v%d.%d.%d", APP_VER_MAJOR, APP_VER_MINOR, APP_VER_PATCH);

        CreateWindowExW(0, L"STATIC", NULL, WS_CHILD | WS_VISIBLE | SS_ICON,
                        GuiScale(18), GuiScale(18), GuiScale(32), GuiScale(32),
                        hwnd, (HMENU)(INT_PTR)AB_ICO, hInst, NULL);
        SendDlgItemMessageW(hwnd, AB_ICO, STM_SETICON, (WPARAM)ico, 0);

        MkStatic(hwnd, AB_ST_CUR, cur, 64, 17, 260, 16, 0);
        g_latest = MkStatic(hwnd, AB_ST_LATEST, L"最新版本 检测中…", 64, 33, 260, 16, 0);
        MkStatic(hwnd, AB_ST_DESC,
                 L"面向企业 IT 支持的绿色单文件运维工具\n"
                 L"（纯 C + Win32 API，零第三方库、零运行时依赖），\n"
                 L"覆盖员工电脑日常支持的高频场景：系统加域、网络体检与修复、\n"
                 L"故障排查、系统管理、安全基线与标准化配置。",
                 18, 70, AB_W - 36, 72, 0);
        g_download = GuiButton(hwnd, AB_BTN_DOWNLOAD, L"下载更新", AB_W - 118, 18, 100, 30);
        EnableWindow(g_download, FALSE);

        t = CreateThread(NULL, 0, UpdateThread, hwnd, 0, NULL);
        if (t) CloseHandle(t);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
        (void)wParam;
        return (LRESULT)GuiPanelBrush();

    case WM_APP_UPDATE: {
        WCHAR* s = (WCHAR*)lParam;
        WCHAR txt[320];
        switch (wParam) {
        case 0:
            wsprintfW(txt, L"最新版本 v%s（已是最新）", s ? s : L"?");
            EnableWindow(g_download, FALSE);
            break;
        case 1:
            wsprintfW(txt, L"最新版本 v%s（可更新）", s ? s : L"?");
            EnableWindow(g_download, TRUE);
            break;
        default:
            wsprintfW(txt, L"最新版本 检测失败：%s", s ? s : L"未知错误");
            EnableWindow(g_download, FALSE);
            break;
        }
        SetWindowTextW(g_latest, txt);
        if (s) HeapFree(GetProcessHeap(), 0, s);
        return 0;
    }

    case WM_APP_DOWNLOAD: {
        WCHAR* s = (WCHAR*)lParam;
        WCHAR txt[512];
        if (wParam == 0) {
            wsprintfW(txt, L"新版本已安装到：\n%s\n\n请关闭并重新启动本程序，以使用新版本。\n原程序已备份为 WinOpsTool-old.exe，确认新版可用后可手动删除。",
                      s ? s : L"");
            MessageBoxW(hwnd, txt, L"更新完成", MB_ICONINFORMATION | MB_OK);
        } else {
            wsprintfW(txt, L"下载失败：%s", s ? s : L"未知错误");
            MessageBoxW(hwnd, txt, L"下载更新", MB_ICONERROR | MB_OK);
        }
        if (s) HeapFree(GetProcessHeap(), 0, s);
        SetWindowTextW(g_download, L"下载更新");
        EnableWindow(g_download, wParam != 0);
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam), code = HIWORD(wParam);
        (void)code;
        if (id == AB_BTN_DOWNLOAD) {
            HANDLE t;
            SetWindowTextW(g_download, L"下载中…");
            EnableWindow(g_download, FALSE);
            t = CreateThread(NULL, 0, DownloadThread, hwnd, 0, NULL);
            if (!t) {
                MessageBoxW(hwnd, L"无法启动下载线程", L"下载更新", MB_ICONERROR | MB_OK);
                SetWindowTextW(g_download, L"下载更新");
                EnableWindow(g_download, TRUE);
            } else {
                CloseHandle(t);
            }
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

    rw.left = 0; rw.top = 0; rw.right = GuiScale(AB_W); rw.bottom = GuiScale(AB_H);
    AdjustWindowRect(&rw, WS_CAPTION | WS_SYSMENU, FALSE);
    vw = rw.right - rw.left;
    vh = rw.bottom - rw.top;

    {
        RECT rm;
        GetWindowRect(main, &rm);
        g_done = FALSE;
        EnableWindow(main, FALSE);
        g_wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"WinOpsAbout", L"关于工具",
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

void About_CleanupOldExe(void)
{
    WCHAR old[MAX_PATH];
    GetExeDir(old, MAX_PATH);
    if (FAILED(StringCchCatW(old, MAX_PATH, L"\\")) ||
        FAILED(StringCchCatW(old, MAX_PATH, AB_OLD_NAME)))
        return;
    if (GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES)
        DeleteFileW(old);
}
