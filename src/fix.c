#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <strsafe.h>
#include <shellapi.h>
#include <shlobj.h>
#include "util.h"
#include "config.h"
#include "gui.h"
#include "pages.h"

enum {
    CMB_FIX_SERVICE = ID_FIX_BASE,
    IDC_FIX_SVC_START,
    IDC_FIX_SVC_STOP,
    IDC_FIX_SVC_REFRESH,
    IDC_FIX_SPOOLER_CLEAN,
    IDC_FIX_SVC_MSC,
    IDC_FIX_TIME_SYNC,
    IDC_FIX_DATETIME,
    CMB_FIX_NTP,
    IDC_FIX_HOSTS_VIEW,
    IDC_FIX_HOSTS_EDIT,
    IDC_FIX_HOSTS_RESET,
    IDC_FIX_ICONCACHE,
    IDC_FIX_PCICON
};

typedef struct {
    WCHAR ntp[200];
} FixParams;

typedef struct {
    int  op;
    WCHAR name[64];
} SvcParams;

static HWND pnl, hLog;
static HWND ghSvc, ghTime, ghHosts, ghFaq;
static HWND cmbSvc, cmbNtp;

static void LoadServiceList(void);
static void LoadNtpList(BOOL selectSaved);

static void GetHostsPath(WCHAR* buf, size_t cap)
{
    WCHAR win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    StringCchPrintfW(buf, cap, L"%s\\System32\\drivers\\etc\\hosts", win);
}

static DWORD SvcQueryState(SC_HANDLE scm, const WCHAR* name);

static void SpoolerCleanWorker(void* pv)
{
    WCHAR win[MAX_PATH], dir[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int files = 0, failed = 0;
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    /* 查不到服务状态时按原来"停→删→启"的流程处理 */
    BOOL wasRunning = !scm || SvcQueryState(scm, L"Spooler") == SERVICE_RUNNING;

    (void)pv;
    if (wasRunning) {
        RunCmdLog(L"net stop spooler");
    } else {
        PostLog(L"● 打印服务当前未运行，直接清理队列文件。");
    }

    GetWindowsDirectoryW(win, MAX_PATH);
    StringCchPrintfW(dir, MAX_PATH, L"%s\\System32\\spool\\PRINTERS", win);
    StringCchPrintfW(pat, MAX_PATH, L"%s\\*.*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            WCHAR full[MAX_PATH];
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            StringCchPrintfW(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
            if (DeleteFileW(full)) files++;
            else failed++;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (wasRunning) RunCmdLog(L"net start spooler");
    if (scm) CloseServiceHandle(scm);

    PostLog(L"已删除队列文件 %d 个%s。", files, failed ? L"" : L"，队列为空");
    if (failed) PostLog(L"× 另有 %d 个文件删除失败（被占用或无权限）。", failed);
    PostDone(failed == 0, failed ? L"部分队列文件未能删除" : L"打印队列已清空");
}

static const WCHAR* SvcStateText(DWORD state)
{
    switch (state) {
    case SERVICE_RUNNING:       return L"运行中";
    case SERVICE_STOPPED:       return L"已停止";
    case SERVICE_START_PENDING: return L"正在启动";
    case SERVICE_STOP_PENDING:  return L"正在停止";
    case SERVICE_PAUSED:        return L"已暂停";
    case SERVICE_PAUSE_PENDING: return L"正在暂停";
    case SERVICE_CONTINUE_PENDING: return L"正在恢复";
    default:                    return L"未知状态";
    }
}

static DWORD SvcQueryState(SC_HANDLE scm, const WCHAR* name)
{
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_QUERY_STATUS);
    SERVICE_STATUS st;
    DWORD state = 0;
    DWORD err = ERROR_SUCCESS;

    if (!svc) return 0;
    if (QueryServiceStatus(svc, &st)) state = st.dwCurrentState;
    else err = GetLastError();
    CloseServiceHandle(svc);
    /* CloseServiceHandle 会覆盖错误码：失败时把真实错误码放回去 */
    if (!state) SetLastError(err);
    return state;
}

static DWORD SvcStop(SC_HANDLE scm, const WCHAR* name, DWORD timeoutMs)
{
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_STOP | SERVICE_QUERY_STATUS);
    SERVICE_STATUS st;
    ULONGLONG start;
    DWORD err;

    if (!svc) return GetLastError();
    if (!ControlService(svc, SERVICE_CONTROL_STOP, &st)) {
        err = GetLastError();
        CloseServiceHandle(svc);
        if (err == ERROR_SERVICE_NOT_ACTIVE) return 0;
        return err;
    }
    start = GetTickCount64();
    while (QueryServiceStatus(svc, &st) && st.dwCurrentState != SERVICE_STOPPED) {
        if (GetTickCount64() - start > timeoutMs) break;
        Sleep(300);
    }
    CloseServiceHandle(svc);
    return (st.dwCurrentState == SERVICE_STOPPED) ? 0 : ERROR_SERVICE_REQUEST_TIMEOUT;
}

static DWORD SvcStart(SC_HANDLE scm, const WCHAR* name)
{
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_START | SERVICE_QUERY_STATUS);
    SERVICE_STATUS st;
    DWORD err;

    if (!svc) return GetLastError();
    if (!StartService(svc, 0, NULL)) {
        err = GetLastError();
        CloseServiceHandle(svc);
        return err;
    }
    {
        ULONGLONG start = GetTickCount64();
        while (QueryServiceStatus(svc, &st) && st.dwCurrentState == SERVICE_START_PENDING) {
            if (GetTickCount64() - start > 15000) break;
            Sleep(300);
        }
    }
    CloseServiceHandle(svc);
    return 0;
}

static void SvcWorker(void* pv)
{
    SvcParams* p = (SvcParams*)pv;
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    BOOL ok = FALSE;
    DWORD state;

    if (!scm) {
        PostLog(L"× 无法打开服务管理器（%lu）", GetLastError());
        PostDone(FALSE, L"服务操作失败");
        HeapFree(GetProcessHeap(), 0, p);
        return;
    }

    PostLog(L"—— 服务 [%s] %s ——", p->name,
            p->op == 0 ? L"启用" : p->op == 1 ? L"停用" : L"刷新状态");

    state = SvcQueryState(scm, p->name);
    if (state == 0) {
        DWORD err = GetLastError();
        PostLog(L"× 服务 [%s] 无法查询（%s，错误码 %lu）。", p->name,
                err == ERROR_SERVICE_DOES_NOT_EXIST ? L"服务不存在" :
                err == ERROR_ACCESS_DENIED ? L"权限不足" : L"未知错误", err);
        PostDone(FALSE, L"服务操作失败");
        CloseServiceHandle(scm);
        HeapFree(GetProcessHeap(), 0, p);
        return;
    }
    PostLog(L"  当前状态：%s", SvcStateText(state));

    switch (p->op) {
    case 0:
        if (state == SERVICE_RUNNING) {
            PostLog(L"● 服务已在运行，无需启用。");
            ok = TRUE;
        } else {
            DWORD err = SvcStart(scm, p->name);
            if (err == 0) {
                state = SvcQueryState(scm, p->name);
                PostLog(L"√ 已启用，当前状态：%s", SvcStateText(state));
                ok = (state == SERVICE_RUNNING);
            } else {
                PostLog(L"× 启用失败（%lu），服务可能被禁用或依赖未就绪。", err);
            }
        }
        break;

    case 1:
        if (state == SERVICE_STOPPED) {
            PostLog(L"● 服务已停止，无需停用。");
            ok = TRUE;
        } else {
            DWORD err = SvcStop(scm, p->name, 20000);
            if (err == 0) {
                PostLog(L"√ 已停用，当前状态：%s", SvcStateText(SvcQueryState(scm, p->name)));
                ok = TRUE;
            } else {
                PostLog(L"× 停用失败（%lu），服务可能不允许停止。", err);
            }
        }
        break;

    case 2:
        PostLog(L"√ 服务 [%s] 当前状态：%s", p->name, SvcStateText(state));
        ok = TRUE;
        break;
    }

    CloseServiceHandle(scm);
    PostDone(ok, ok ? L"服务操作完成" : L"服务操作失败");
    HeapFree(GetProcessHeap(), 0, p);
}

/* 读取 W32Time 当前时间源配置（Type：NTP/NT5DS/NoSync；NtpServer：对等端列表） */
static BOOL TimeReadCfg(WCHAR* type, size_t typeCap, WCHAR* ntp, size_t ntpCap)
{
    static const WCHAR* KEY = L"SYSTEM\\CurrentControlSet\\Services\\W32Time\\Parameters";
    HKEY k;
    DWORD sz, t;
    BOOL ok;

    type[0] = ntp[0] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
        return FALSE;
    sz = (DWORD)(typeCap * sizeof(WCHAR));
    ok = RegQueryValueExW(k, L"Type", NULL, &t, (BYTE*)type, &sz) == ERROR_SUCCESS;
    sz = (DWORD)(ntpCap * sizeof(WCHAR));
    if (RegQueryValueExW(k, L"NtpServer", NULL, &t, (BYTE*)ntp, &sz) != ERROR_SUCCESS) ntp[0] = 0;
    RegCloseKey(k);
    return ok && type[0];
}

static void TimeSyncWorker(void* pv)
{
    FixParams* p = (FixParams*)pv;
    WCHAR cmd[600], *out = NULL;
    DWORD rc;
    BOOL synced;
    SYSTEMTIME st;

    GetLocalTime(&st);
    PostLog(L"—— 时间同步 ——");
    {
        WCHAR before[32];
        StringCchPrintfW(before, 32, L"%04u-%02u-%02u %02u:%02u:%02u",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

        rc = RunCommand(L"w32tm /resync /force", &out);
        if (out) {
            if (out[0]) PostLogRaw(out);
            HeapFree(GetProcessHeap(), 0, out);
        }
        synced = (rc == 0);

        if (rc != 0 && !StrEmpty(p->ntp) && !CmdSafeStr(p->ntp)) {
            PostLog(L"× 手动 NTP 值含命令行特殊字符，已拒绝执行（配置不安全）：%s", p->ntp);
            synced = FALSE;
        } else if (rc != 0 && !StrEmpty(p->ntp)) {
            WCHAR oldType[32], oldNtp[256];
            BOOL haveCfg = TimeReadCfg(oldType, 32, oldNtp, 256);
            PostLog(L"直接同步失败，改为手动指定 NTP：%s", p->ntp);
            StringCchPrintfW(cmd, 600,
                             L"w32tm /config /manualpeerlist:\"%s\" /syncfromflags:manual /update",
                             p->ntp);
            RunCmdLog(cmd);
            {
                WCHAR* o2 = NULL;
                DWORD r2 = RunCommand(L"w32tm /resync /force", &o2);
                if (o2) {
                    if (o2[0]) PostLogRaw(o2);
                    HeapFree(GetProcessHeap(), 0, o2);
                }
                synced = (r2 == 0);
            }
            /* 兜底结束后把时间源改回原配置，不留下永久改动 */
            if (haveCfg && !CmdSafeStr(oldNtp) && _wcsicmp(oldType, L"NT5DS") != 0) {
                PostLog(L"× 原时间源配置含命令行特殊字符，未自动恢复——请手动核对 w32tm /query /configuration。");
            } else if (haveCfg) {
                if (_wcsicmp(oldType, L"NT5DS") == 0)
                    StringCchCopyW(cmd, 600, L"w32tm /config /syncfromflags:domhier /update");
                else
                    StringCchPrintfW(cmd, 600,
                                     L"w32tm /config /manualpeerlist:\"%s\" /syncfromflags:manual /update",
                                     oldNtp);
                RunCmdLog(cmd);
                PostLog(L"● 已恢复原时间源配置（%s）。", oldType);
            } else {
                PostLog(L"× 无法读取原时间源配置，未能自动恢复——请手动核对 w32tm /query /configuration。");
            }
        }
        if (!synced)
            PostLog(L"× 时间同步未成功——请确认 W32Time 时间服务正在运行、"
                    L"网络可达所选 NTP 服务器（[fix] ntpServer/ntpServers）。");

        GetLocalTime(&st);
        PostLog(L"本地时间：%s → %04u-%02u-%02u %02u:%02u:%02u", before,
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    }
    PostDone(synced, synced ? L"时间同步完成" : L"时间同步未成功");

    SecureZeroMemory(p, sizeof(*p));
    HeapFree(GetProcessHeap(), 0, p);
}

static void HostsViewWorker(void* pv)
{
    WCHAR path[MAX_PATH];
    HANDLE h;
    DWORD size, read = 0;
    CHAR* buf;
    WCHAR* w;
    int need;

    (void)pv;
    GetHostsPath(path, MAX_PATH);
    PostLog(L"—— hosts 文件内容（%s）——", path);

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        PostLog(L"× 无法读取 hosts（%lu）", GetLastError());
        PostDone(FALSE, L"读取 hosts 失败");
        return;
    }
    size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || size > 256 * 1024) size = 256 * 1024;
    buf = (CHAR*)HeapAlloc(GetProcessHeap(), 0, size + 1);
    if (!buf) { CloseHandle(h); PostDone(FALSE, L"内存不足"); return; }
    ReadFile(h, buf, size, &read, NULL);
    CloseHandle(h);
    buf[read] = 0;

    {
        CHAR* p = buf;
        DWORD n = read;
        UINT cp = CP_UTF8;
        if (n >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
            p += 3;
            n -= 3;
        }
        need = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, p, (int)n, NULL, 0);
        if (need <= 0) {
            cp = CP_ACP;
            need = MultiByteToWideChar(cp, 0, p, (int)n, NULL, 0);
        }
        if (need > 0) {
            w = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (size_t)(need + 1) * sizeof(WCHAR));
            if (w) {
                MultiByteToWideChar(cp, 0, p, (int)n, w, need);
                w[need] = 0;
                PostLogRaw(w);
                HeapFree(GetProcessHeap(), 0, w);
            }
        } else {
            PostLog(L"（hosts 为空）");
        }
    }
    HeapFree(GetProcessHeap(), 0, buf);
    PostDone(TRUE, L"hosts 已读取");
}

typedef struct {
    WCHAR path[MAX_PATH];
    WCHAR label[128];
} HostsBkItem;

static HostsBkItem* g_hbItems = NULL;
static int   g_hbCount = 0;
static int   g_hbSel   = -1;
static BOOL  g_hbDone  = TRUE;
static HWND  g_hbList  = NULL;

static void HbFree(void)
{
    if (g_hbItems) HeapFree(GetProcessHeap(), 0, g_hbItems);
    g_hbItems = NULL;
    g_hbCount = 0;
    g_hbSel   = -1;
    g_hbDone  = TRUE;
}

static void HbTsLabel(const WCHAR* file, WCHAR* label, size_t cap)
{
    const WCHAR* ts = wcsstr(file, L"WinOpsBackup-");
    if (ts && wcslen(ts + 13) >= 14) {
        const WCHAR* d = ts + 13;
        WCHAR y[5], mo[3], da[3], h[3], mi[3], s[3];
        memcpy(y,  d,      4 * sizeof(WCHAR)); y[4] = 0;
        memcpy(mo, d + 4,  2 * sizeof(WCHAR)); mo[2] = 0;
        memcpy(da, d + 6,  2 * sizeof(WCHAR)); da[2] = 0;
        memcpy(h,  d + 8,  2 * sizeof(WCHAR)); h[2] = 0;
        memcpy(mi, d + 10, 2 * sizeof(WCHAR)); mi[2] = 0;
        memcpy(s,  d + 12, 2 * sizeof(WCHAR)); s[2] = 0;
        StringCchPrintfW(label, cap, L"%s-%s-%s %s:%s:%s", y, mo, da, h, mi, s);
        return;
    }
    StrCopy(label, cap, file);
}

static LRESULT CALLBACK HbPickProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        HWND lbl, bok, bcancel;
        int i;

        lbl = CreateWindowExW(0, L"STATIC", L"选择要还原的 hosts 配置（含保存时间）：",
                              WS_CHILD | WS_VISIBLE, 12, 12, 456, 20,
                              hwnd, NULL, NULL, NULL);
        g_hbList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                   WS_CHILD | WS_VISIBLE | WS_VSCROLL |
                                   LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_TABSTOP,
                                   12, 36, 456, 240, hwnd, (HMENU)100, NULL, NULL);
        bok = CreateWindowExW(0, L"BUTTON", L"还原",
                              WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                              12, 286, 100, 30, hwnd, (HMENU)IDOK, NULL, NULL);
        bcancel = CreateWindowExW(0, L"BUTTON", L"取消",
                                  WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                                  124, 286, 100, 30, hwnd, (HMENU)IDCANCEL, NULL, NULL);
        SendMessageW(lbl, WM_SETFONT, (WPARAM)GuiFont(), TRUE);
        SendMessageW(g_hbList, WM_SETFONT, (WPARAM)GuiFont(), TRUE);
        SendMessageW(bok, WM_SETFONT, (WPARAM)GuiFont(), TRUE);
        SendMessageW(bcancel, WM_SETFONT, (WPARAM)GuiFont(), TRUE);
        for (i = 0; i < g_hbCount; i++)
            SendMessageW(g_hbList, LB_ADDSTRING, 0, (LPARAM)g_hbItems[i].label);
        SendMessageW(g_hbList, LB_SETCURSEL, 0, 0);
        SetFocus(g_hbList);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || HIWORD(wParam) == LBN_DBLCLK) {
            g_hbSel = (int)SendMessageW(g_hbList, LB_GETCURSEL, 0, 0);
            g_hbDone = TRUE;
            DestroyWindow(hwnd);
        } else if (LOWORD(wParam) == IDCANCEL) {
            g_hbSel = -1;
            g_hbDone = TRUE;
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_CLOSE:
        g_hbSel = -1;
        g_hbDone = TRUE;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static BOOL HbPick(HWND owner)
{
    static BOOL clsReg = FALSE;
    WNDCLASSW wc;
    RECT ro, rw;
    HWND w;
    MSG msg;
    int vw, vh;

    if (!clsReg) {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc   = HbPickProc;
        wc.hInstance     = GetModuleHandleW(NULL);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        wc.lpszClassName = L"WinOpsHostsPick";
        if (!RegisterClassW(&wc)) return FALSE;
        clsReg = TRUE;
    }

    rw.left = 0; rw.top = 0; rw.right = GuiScale(480); rw.bottom = GuiScale(328);
    AdjustWindowRect(&rw, WS_CAPTION | WS_SYSMENU, FALSE);
    vw = rw.right - rw.left;
    vh = rw.bottom - rw.top;
    GetWindowRect(owner, &ro);
    rw.left = ro.left + ((ro.right - ro.left) - vw) / 2;
    rw.top  = ro.top  + ((ro.bottom - ro.top) - vh) / 2;
    if (rw.left < 0) rw.left = 0;
    if (rw.top < 0)  rw.top = 0;

    g_hbSel  = -1;
    g_hbDone = FALSE;
    EnableWindow(owner, FALSE);
    w = CreateWindowExW(WS_EX_DLGMODALFRAME, L"WinOpsHostsPick", L"还原 hosts 配置",
                        WS_CAPTION | WS_SYSMENU,
                        rw.left, rw.top, vw, vh, owner, NULL,
                        GetModuleHandleW(NULL), NULL);
    if (!w) {
        EnableWindow(owner, TRUE);
        g_hbDone = TRUE;
        return FALSE;
    }
    ShowWindow(w, SW_SHOW);
    UpdateWindow(w);
    while (!g_hbDone && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_QUIT) {
            g_hbDone = TRUE;
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (!IsDialogMessageW(w, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(owner, TRUE);
    SetActiveWindow(GetMainHwnd());
    return TRUE;
}

static void HostsRestoreWorker(void* pv)
{
    WCHAR path[MAX_PATH], backup[MAX_PATH];
    WCHAR* sel = (WCHAR*)pv;
    BOOL toDefault = StrEmpty(sel);
    HANDLE h;
    DWORD written;
    SYSTEMTIME st;

    PostLog(L"—— %s ——", toDefault ? L"恢复默认 hosts" : L"还原 hosts 备份");
    GetHostsPath(path, MAX_PATH);
    GetLocalTime(&st);
    StringCchPrintfW(backup, MAX_PATH, L"%s.WinOpsBackup-%04u%02u%02u%02u%02u%02u",
                     path, st.wYear, st.wMonth, st.wDay,
                     st.wHour, st.wMinute, st.wSecond);

    if (!MoveFileW(path, backup)) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) {
            WCHAR sys[512];
            SysErrText(GetLastError(), sys, 512);
            PostLog(L"× 备份当前 hosts 失败：%s（已取消还原）", sys);
            PostDone(FALSE, L"还原 hosts 失败");
            HeapFree(GetProcessHeap(), 0, sel);
            return;
        }
    }

    if (toDefault) {
        static const char content[] = "127.0.0.1 localhost\r\n::1 localhost\r\n";
        h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            if (MoveFileW(backup, path))
                PostLog(L"× 写入默认内容失败（%lu），已把备份还原到原位置。", err);
            else
                PostLog(L"× 写入默认内容失败（%lu），且备份还原失败——备份仍在：%s", err, backup);
            PostDone(FALSE, L"恢复 hosts 失败");
            HeapFree(GetProcessHeap(), 0, sel);
            return;
        }
        if (!WriteFile(h, content, (DWORD)(sizeof(content) - 1), &written, NULL)) {
            CloseHandle(h);
            if (MoveFileW(backup, path))
                PostLog(L"× 默认内容写入失败（%lu），已把备份还原到原位置。", GetLastError());
            else
                PostLog(L"× 默认内容写入失败（%lu），且备份还原失败——备份仍在：%s",
                        GetLastError(), backup);
            PostDone(FALSE, L"恢复 hosts 失败");
            HeapFree(GetProcessHeap(), 0, sel);
            return;
        }
        CloseHandle(h);
        PostLog(L"√ hosts 已恢复为默认内容（原文件已备份为：%s）。", backup);
        PostDone(TRUE, L"hosts 已恢复默认");
    } else {
        if (!CopyFileW(sel, path, FALSE)) {
            DWORD err = GetLastError();
            if (MoveFileW(backup, path))
                PostLog(L"× 复制备份内容失败（%lu），当前 hosts 未受影响。", err);
            else
                PostLog(L"× 复制备份内容失败（%lu），且备份还原失败——备份仍在：%s", err, backup);
            PostDone(FALSE, L"还原 hosts 失败");
        } else {
            PostLog(L"√ 已从备份还原：%s（当前 hosts 已备份为：%s）。", sel, backup);
            PostDone(TRUE, L"hosts 已还原");
        }
    }
    HeapFree(GetProcessHeap(), 0, sel);
}

/* 重建图标缓存：结束资源管理器 → 删 Shell Icons 注册表项 → 删登录用户的图标缓存
 * → 以登录用户身份重启资源管理器（对应手工流程：任务管理器结束 explorer →
 * 删 HKLM/HKCU 的 Shell Icons 项 → 删 iconcache_*.db → 重启资源管理器）。
 * 缓存目录取登录用户 LocalAppData（图标缓存属于交互登录用户，非提权管理员）；
 * HKCU 注册表同理，提权进程的 HKCU 指向管理员，须经 LoggedHKOpen 打开登录用户配置单元。 */
static void IconCacheWorker(void* pv)
{
    WCHAR localApp[MAX_PATH], dir[MAX_PATH], file[MAX_PATH];
    WCHAR* out = NULL;
    DWORD rc;
    int removed = 0;

    (void)pv;
    PostLog(L"—— 重建图标缓存 ——");

    if (!LoggedFolderPath(CSIDL_LOCAL_APPDATA, localApp, MAX_PATH)) {
        PostLog(L"× 无法定位登录用户的 LocalAppData 目录，操作终止。");
        PostDone(FALSE, L"重建图标缓存失败");
        return;
    }

    /* 第 1 步：结束资源管理器（IconCache.db 被 explorer 占用，必须先结束） */
    PostLog(L"第 1 步：结束资源管理器 explorer.exe（桌面与任务栏将短暂消失）");
    rc = RunCommand(L"taskkill /f /im explorer.exe", &out);
    if (out) {
        if (out[0]) PostLogRaw(out);
        HeapFree(GetProcessHeap(), 0, out);
        out = NULL;
    }
    if (rc != 0)
        PostLog(L"● taskkill 退出码 %lu（128 = 没有正在运行的资源管理器，属正常）。", rc);

    /* 第 2 步：删除 Shell Icons 注册表项。该项存在时会用自定义图标覆盖系统默认
     * 图标，残留损坏的项会导致图标显示异常，删除后系统恢复默认图标映射。 */
    PostLog(L"第 2 步：删除 Shell Icons 注册表项（若存在）");
    rc = RegDeleteTreeW(HKEY_LOCAL_MACHINE,
                        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Icons");
    if (rc == ERROR_SUCCESS)
        PostLog(L"√ 已删除 HKLM\\SOFTWARE\\...\\Explorer\\Shell Icons");
    else if (rc == ERROR_FILE_NOT_FOUND)
        PostLog(L"● HKLM\\SOFTWARE\\...\\Explorer\\Shell Icons 不存在（跳过）");
    else
        PostLog(L"× HKLM\\SOFTWARE\\...\\Explorer\\Shell Icons 删除失败（%lu）。", rc);

    {
        HKEY hk = NULL;
        if (LoggedHKOpen(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer",
                         DELETE, &hk)) {
            rc = RegDeleteTreeW(hk, L"Shell Icons");
            RegCloseKey(hk);
            if (rc == ERROR_SUCCESS)
                PostLog(L"√ 已删除 登录用户 HKCU\\Software\\...\\Explorer\\Shell Icons");
            else if (rc == ERROR_FILE_NOT_FOUND)
                PostLog(L"● 登录用户 HKCU\\...\\Explorer\\Shell Icons 不存在（跳过）");
            else
                PostLog(L"× 登录用户 HKCU\\...\\Explorer\\Shell Icons 删除失败（%lu）。", rc);
        } else {
            PostLog(L"● 无法打开登录用户注册表配置单元，跳过 HKCU Shell Icons。");
        }
    }

    /* 第 3 步：删除图标缓存（登录用户 LocalAppData） */
    PostLog(L"第 3 步：删除图标缓存文件");
    StringCchPrintfW(file, MAX_PATH, L"%s\\IconCache.db", localApp);
    if (GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES) {
        if (DeleteFileW(file)) {
            removed++;
            PostLog(L"√ 已删除 IconCache.db");
        } else {
            PostLog(L"× IconCache.db 删除失败（%lu）", GetLastError());
        }
    } else {
        PostLog(L"● IconCache.db 不存在（跳过）");
    }

    StringCchPrintfW(dir, MAX_PATH, L"%s\\Microsoft\\Windows\\Explorer", localApp);
    StringCchPrintfW(file, MAX_PATH, L"%s\\iconcache_*.db", dir);
    {
        WIN32_FIND_DATAW fd;
        HANDLE hFind = FindFirstFileW(file, &fd);
        int okN = 0, failN = 0;
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                StringCchPrintfW(file, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
                if (DeleteFileW(file)) okN++;
                else {
                    failN++;
                    PostLog(L"× 删除失败（%lu）：%s", GetLastError(), fd.cFileName);
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
            removed += okN;
            if (okN || failN)
                PostLog(L"√ 已删除 Explorer\\iconcache_*.db 共 %d 个（失败 %d 个）。", okN, failN);
        } else {
            PostLog(L"● Explorer\\iconcache_*.db 不存在（跳过）");
        }
    }

    if (removed == 0)
        PostLog(L"● 未删除任何缓存文件（缓存本就不存在，或仍被占用）。");

    /* 第 4 步：以登录用户身份重启资源管理器（避免启动出管理员权限的桌面）。
     * 显式走 cmd.exe /c：RunCommandAsUser 的无用户回退路径用 CreateProcessW
     * 直接启动命令行，"start" 不是可执行文件会失败；cmd.exe 则两条路径都可用。 */
    PostLog(L"第 4 步：重启资源管理器（以登录用户身份）");
    rc = RunCommandAsUserTimeout(L"cmd.exe /c start \"\" explorer.exe", 15000, &out);
    if (out) HeapFree(GetProcessHeap(), 0, out);
    if (rc != 0 && rc != (DWORD)-1) {
        PostLog(L"● 重启命令退出码 %lu，尝试以当前身份直接启动 explorer.exe ...", rc);
        rc = RunCommandTimeout(L"explorer.exe", 15000, &out);
        if (out) HeapFree(GetProcessHeap(), 0, out);
    }
    if (rc != 0)
        PostLog(L"× explorer.exe 重启命令未成功（退出码 %lu）。", rc);
    else
        PostLog(L"√ 图标缓存已清空，资源管理器已重启；图标会在随后几秒内陆续重建。"
                L"若桌面未恢复，可在任务管理器运行 explorer.exe。");
    PostDone(rc == 0, rc == 0 ? L"图标缓存已重建" : L"图标缓存已清理，但 explorer 重启失败");
}

static BOOL StartFix(void (*fn)(void*), void* param)
{
    SetActiveLog(hLog);
    UiSetBusy(TRUE);
    SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)L"正在执行修复操作...");
    if (!RunWorker(fn, param)) {
        if (param) HeapFree(GetProcessHeap(), 0, param);
        UiSetBusy(FALSE);
        MessageBoxW(pnl, L"启动操作线程失败。", APP_TITLE, MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

static void LoadServiceList(void)
{
    WCHAR* buf;
    WCHAR* p;
    WCHAR ini[MAX_PATH];
    int i, n;

    n = (int)SendMessageW(cmbSvc, CB_GETCOUNT, 0, 0);
    for (i = 0; i < n; i++) {
        WCHAR* old = (WCHAR*)(INT_PTR)SendMessageW(cmbSvc, CB_GETITEMDATA, i, 0);
        if (old) HeapFree(GetProcessHeap(), 0, old);
    }
    SendMessageW(cmbSvc, CB_RESETCONTENT, 0, 0);
    GetConfigPath(ini, MAX_PATH);
    buf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 32768 * sizeof(WCHAR));
    if (!buf) return;
    GetPrivateProfileSectionW(L"services", buf, 32768, ini);

    if (!buf[0]) {
        SetActiveLog(hLog);
        PostLog(L"[系统服务] config.ini 未配置 [services] 节，下拉框为空。"
                L"格式：服务名=中文介绍，配置保存后重启程序生效。");
    } else {
        for (p = buf; *p; p += wcslen(p) + 1) {
            WCHAR* eq = wcschr(p, L'=');
            if (!eq || eq == p) continue;
            *eq = 0;
            {
                int idx = (int)SendMessageW(cmbSvc, CB_ADDSTRING, 0, (LPARAM)p);
                WCHAR* desc = (WCHAR*)HeapAlloc(GetProcessHeap(), 0,
                                                (wcslen(eq + 1) + 1) * sizeof(WCHAR));
                if (idx >= 0 && desc) {
                    StrCopy(desc, wcslen(eq + 1) + 1, eq + 1);
                    SendMessageW(cmbSvc, CB_SETITEMDATA, idx, (LPARAM)(INT_PTR)desc);
                } else if (desc) {
                    HeapFree(GetProcessHeap(), 0, desc);
                }
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, buf);
}

static void LoadNtpList(BOOL selectSaved)
{
    WCHAR list[1024], saved[256];
    WCHAR* p;

    SendMessageW(cmbNtp, CB_RESETCONTENT, 0, 0);
    IniGetStr(L"fix", L"ntpServers", L"", list, 1024);
    IniGetStr(L"fix", L"ntpServer", L"", saved, 256);

    for (p = list; *p; ) {
        WCHAR* comma = wcschr(p, L',');
        size_t n = comma ? (size_t)(comma - p) : wcslen(p);
        WCHAR item[160];
        if (n == 0 || n >= 160) { if (!comma) break; p = comma + 1; continue; }
        memcpy(item, p, n * sizeof(WCHAR));
        item[n] = 0;
        { size_t s = 0, e = n; while (s < n && (item[s] == L' ' || item[s] == L'\t')) s++;
          while (e > s && (item[e-1] == L' ' || item[e-1] == L'\t')) e--;
          item[e] = 0; if (e > s) memmove(item, item + s, (e - s + 1) * sizeof(WCHAR)); }
        if (item[0])
            SendMessageW(cmbNtp, CB_ADDSTRING, 0, (LPARAM)item);
        if (!comma) break;
        p = comma + 1;
    }

    if (selectSaved && saved[0]) {
        int idx = (int)SendMessageW(cmbNtp, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)saved);
        if (idx >= 0) SendMessageW(cmbNtp, CB_SETCURSEL, idx, 0);
    }
}

void FixPage_Init(HWND panel)
{
    AppConfig cfg;

    pnl = panel;
    ConfigLoad(&cfg);

    ghSvc = GuiGroup(panel, 0, L"系统服务", 12, 8, 1010, 56);
    GuiLabel(panel, 0, L"服务：", 26, 34, 44, 18);
    cmbSvc = GuiCombo(panel, CMB_FIX_SERVICE, 72, 28, 240, 24);
    GuiButton(panel, IDC_FIX_SVC_MSC,       L"系统服务",     322, 28, 100, 30);
    GuiButton(panel, IDC_FIX_SVC_START,     L"启用服务",     432, 28, 100, 30);
    GuiButton(panel, IDC_FIX_SVC_STOP,      L"停用服务",     542, 28, 100, 30);
    GuiButton(panel, IDC_FIX_SVC_REFRESH,   L"刷新状态",     652, 28, 100, 30);
    GuiButton(panel, IDC_FIX_SPOOLER_CLEAN, L"清空打印队列", 762, 28, 130, 30);

    ghTime = GuiGroup(panel, 0, L"时间同步", 12, 72, 1010, 56);
    GuiLabel(panel, 0, L"NTP：", 26, 96, 44, 18);
    cmbNtp = GuiCombo(panel, CMB_FIX_NTP, 72, 90, 240, 24);
    GuiButton(panel, IDC_FIX_TIME_SYNC, L"立即同步时间", 322, 90, 130, 30);
    GuiButton(panel, IDC_FIX_DATETIME,  L"更改日期和时间", 462, 90, 140, 30);

    ghHosts = GuiGroup(panel, 0, L"hosts 文件", 12, 136, 1010, 72);
    GuiButton(panel, IDC_FIX_HOSTS_VIEW,  L"查看地址",      26, 164, 90, 30);
    GuiButton(panel, IDC_FIX_HOSTS_EDIT,  L"更改地址", 124, 164, 120, 30);
    GuiButton(panel, IDC_FIX_HOSTS_RESET, L"恢复默认",  252, 164, 110, 30);

    ghFaq = GuiGroup(panel, 0, L"常见问题", 12, 216, 1010, 56);
    GuiButton(panel, IDC_FIX_ICONCACHE, L"重建图标缓存", 26, 236, 130, 30);
    GuiButton(panel, IDC_FIX_PCICON,    L"此电脑图标",   166, 236, 130, 30);

    LoadNtpList(TRUE);

    hLog = GuiLog(panel, 0, 12, 284, 1010, 180);
    SetActiveLog(hLog);

    LoadServiceList();
}

void FixPage_ActivateLog(void)
{
    SetActiveLog(hLog);
}

void FixPage_Layout(int w, int h)
{
    MoveWindow(ghSvc,     GuiScale(12), GuiScale(8),   w - GuiScale(24), GuiScale(56),  TRUE);
    MoveWindow(ghTime,    GuiScale(12), GuiScale(72),  w - GuiScale(24), GuiScale(56),  TRUE);
    MoveWindow(ghHosts,   GuiScale(12), GuiScale(136), w - GuiScale(24), GuiScale(72),  TRUE);
    MoveWindow(ghFaq,     GuiScale(12), GuiScale(216), w - GuiScale(24), GuiScale(56),  TRUE);
    MoveWindow(hLog,      GuiScale(12), GuiScale(284), w - GuiScale(24), h - GuiScale(296), TRUE);
}

void FixPage_Command(int id, int code)
{
    if (id == CMB_FIX_SERVICE && code == CBN_SELCHANGE) {
        int sel = (int)SendMessageW(cmbSvc, CB_GETCURSEL, 0, 0);
        if (sel >= 0) {
            WCHAR name[64];
            const WCHAR* desc = (const WCHAR*)(INT_PTR)SendMessageW(cmbSvc, CB_GETITEMDATA, sel, 0);
            name[0] = 0;
            ComboSelText(cmbSvc, name, 64);
            SetActiveLog(hLog);
            PostLog(L"[服务] %s：%s", name, desc && desc[0] ? desc
                            : L"（此服务未填写介绍，可在 config.ini [services] 补充）");
        }
        return;
    }

    if (code != BN_CLICKED) return;

    switch (id) {
    case IDC_FIX_SVC_MSC: {
        HINSTANCE h = ShellOpenSys(pnl, L"services.msc", NULL);
        SetActiveLog(hLog);
        if ((INT_PTR)h <= 32)
            PostLog(L"× 无法打开\"系统服务\"（services.msc，错误 %d）。", (int)(INT_PTR)h);
        else
            PostLog(L"√ 已打开\"系统服务\"（services.msc）");
        break;
    }

    case IDC_FIX_SVC_START:
    case IDC_FIX_SVC_STOP:
    case IDC_FIX_SVC_REFRESH: {
        SvcParams* p;
        int sel = (int)SendMessageW(cmbSvc, CB_GETCURSEL, 0, 0);
        WCHAR name[64];

        if (sel < 0) {
            MessageBoxW(pnl, L"请先在下拉框中选择一个服务。", APP_TITLE, MB_ICONINFORMATION);
            return;
        }
        if (!ComboSelText(cmbSvc, name, 64)) return;

        p = (SvcParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SvcParams));
        if (!p) return;
        p->op = (id == IDC_FIX_SVC_START) ? 0 : (id == IDC_FIX_SVC_STOP) ? 1 : 2;
        StrCopy(p->name, 64, name);

        if (p->op == 1) {
            if (MessageBoxW(pnl,
                    L"确定停用服务吗？依赖此服务的程序可能无法运行。",
                    L"确认停用服务", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
                HeapFree(GetProcessHeap(), 0, p);
                return;
            }
        }
        StartFix(SvcWorker, p);
        break;
    }

    case IDC_FIX_SPOOLER_CLEAN:
        StartFix(SpoolerCleanWorker, NULL);
        break;

    case IDC_FIX_TIME_SYNC: {
        FixParams* p = (FixParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(FixParams));
        if (!p) return;
        ComboSelText(cmbNtp, p->ntp, 200);
        StartFix(TimeSyncWorker, p);
        break;
    }

    case IDC_FIX_DATETIME: {
        /* .cpl 经 control.exe 宿主启动：提权进程直接 ShellExecute .cpl 在 Win11 上报错误 31 */
        HINSTANCE h = ShellOpenSys(pnl, L"control.exe", L"timedate.cpl");
        SetActiveLog(hLog);
        if ((INT_PTR)h <= 32)
            PostLog(L"× 无法打开\"日期和时间\"设置（%d）。", (int)(INT_PTR)h);
        else
            PostLog(L"√ 已打开\"日期和时间\"设置（timedate.cpl）");
        break;
    }

    case IDC_FIX_HOSTS_VIEW:
        StartFix(HostsViewWorker, NULL);
        break;

    case IDC_FIX_HOSTS_EDIT: {
        WCHAR path[MAX_PATH];
        GetHostsPath(path, MAX_PATH);
        SetActiveLog(hLog);
        PostLog(L"用记事本打开 hosts（保存后生效）...");
        {
            HINSTANCE h = ShellOpenSys(pnl, L"notepad.exe", path);
            if ((INT_PTR)h <= 32) PostLog(L"× 无法打开记事本（%d）。", (int)(INT_PTR)h);
        }
        break;
    }

    case IDC_FIX_HOSTS_RESET: {
        WCHAR hostsPath[MAX_PATH], hostsDir[MAX_PATH], pat[MAX_PATH];
        WCHAR* slash;
        WIN32_FIND_DATAW fd;
        HANDLE f;
        int cnt = 0;
        HostsBkItem* items;

        GetHostsPath(hostsPath, MAX_PATH);
        /* 备份是 hosts 的同级文件（hosts.WinOpsBackup-时间戳），列表项要用目录拼全路径 */
        StringCchCopyW(hostsDir, MAX_PATH, hostsPath);
        slash = wcsrchr(hostsDir, L'\\');
        if (!slash) return;
        *slash = 0;
        StringCchPrintfW(pat, MAX_PATH, L"%s.WinOpsBackup-*", hostsPath);
        f = FindFirstFileW(pat, &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) cnt++;
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }

        items = (HostsBkItem*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                        (cnt + 1) * sizeof(HostsBkItem));
        if (!items) return;
        StrCopy(items[0].path, MAX_PATH, L"");
        StrCopy(items[0].label, 128, L"恢复默认内容（127.0.0.1 localhost / ::1 localhost）");
        cnt = 1;
        f = FindFirstFileW(pat, &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                StringCchPrintfW(items[cnt].path, MAX_PATH, L"%s\\%s", hostsDir, fd.cFileName);
                HbTsLabel(fd.cFileName, items[cnt].label, 128);
                cnt++;
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }
        g_hbItems = items;
        g_hbCount = cnt;
        HbPick(pnl);
        if (g_hbSel >= 0 && g_hbSel < g_hbCount) {
            WCHAR* sel = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, MAX_PATH * sizeof(WCHAR));
            if (sel) {
                StrCopy(sel, MAX_PATH, g_hbItems[g_hbSel].path);
                StartFix(HostsRestoreWorker, sel);
            }
        }
        HbFree();
        break;
    }

    case IDC_FIX_ICONCACHE:
        if (MessageBoxW(pnl,
                L"将结束资源管理器（explorer.exe）并执行清理：\n\n"
                L"  · 删除注册表 Shell Icons 图标覆盖项（HKLM 与当前用户）\n"
                L"  · 删除图标缓存文件（IconCache.db、iconcache_*.db）\n"
                L"  · 桌面、任务栏会短暂消失，几秒后自动恢复\n"
                L"  · 请先保存正在编辑的内容\n"
                L"  · 图标缓存在删除后由系统自动重建，耗时取决于图标数量\n\n"
                L"（适用：图标变白/变通用图标但程序能正常打开。若快捷方式"
                L"双击报\"项目已更改或移动\"，那是快捷方式指向失效，"
                L"重建缓存不能解决，需右键属性核对目标路径。）\n\n"
                L"确定继续吗？",
                APP_TITLE, MB_OKCANCEL | MB_ICONWARNING) != IDOK)
            return;
        StartFix(IconCacheWorker, NULL);
        break;

    case IDC_FIX_PCICON:
        PcIcon_Open(GetMainHwnd());
        break;
    }
}
