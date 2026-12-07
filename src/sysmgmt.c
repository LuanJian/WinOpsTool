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
    IDC_SYS_SCAN = ID_SYSM_BASE,
    IDC_SYS_DISABLE,
    IDC_SYS_ENABLE,
    LBX_SYS_STARTUP,
    IDC_SYS_DISK_CHECK,
    IDC_SYS_DISK_SCAN,
    IDC_SYS_DISK_CLEAN,
    CHK_SYS_RECYCLE
};

static HWND pnl, hLog;
static HWND ghStartup, ghDisk;
static HWND lbxStartup;

static BOOL StartSys(void (*fn)(void*), void* param)
{
    SetActiveLog(hLog);
    UiSetBusy(TRUE);
    SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)L"正在执行系统管理操作...");
    if (!RunWorker(fn, param)) {
        if (param) HeapFree(GetProcessHeap(), 0, param);
        UiSetBusy(FALSE);
        MessageBoxW(pnl, L"启动操作线程失败。", APP_TITLE, MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

typedef struct {
    int  kind;
    int  disabled;
    WCHAR key[300];
    WCHAR name[128];
    WCHAR cmd[1024];
    DWORD type;            /* 原值类型（REG_SZ / REG_EXPAND_SZ），恢复时原样写回 */
} StartupItem;

static const struct { HKEY root; const WCHAR* key; const WCHAR* src; } RUN_ROOTS[] = {
    { HKEY_CURRENT_USER,  L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"HKCU" },
    { HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"HKLM" },
    { HKEY_LOCAL_MACHINE, L"Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Run", L"HKLM32" },
};

static void StartupClearList(void)
{
    int i, n = (int)SendMessageW(lbxStartup, LB_GETCOUNT, 0, 0);
    for (i = 0; i < n; i++) {
        StartupItem* it = (StartupItem*)(INT_PTR)SendMessageW(lbxStartup, LB_GETITEMDATA, i, 0);
        if (it) HeapFree(GetProcessHeap(), 0, it);
    }
    SendMessageW(lbxStartup, LB_RESETCONTENT, 0, 0);
}

static void StartupAdd(int kind, int disabled, DWORD type, const WCHAR* key, const WCHAR* name,
                       const WCHAR* cmd)
{
    StartupItem* it = (StartupItem*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(StartupItem));
    WCHAR disp[160];
    int idx;
    if (!it) return;
    it->kind = kind;
    it->disabled = disabled;
    it->type = (type == REG_EXPAND_SZ) ? REG_EXPAND_SZ : REG_SZ;
    StrCopy(it->key, 300, key);
    StrCopy(it->name, 128, name);
    StrCopy(it->cmd, 1024, cmd);
    if (disabled)
        StringCchPrintfW(disp, 160, L"%s（已禁用）", name);
    else
        StrCopy(disp, 160, name);
    idx = (int)SendMessageW(lbxStartup, LB_ADDSTRING, 0, (LPARAM)disp);
    if (idx >= 0)
        SendMessageW(lbxStartup, LB_SETITEMDATA, idx, (LPARAM)(INT_PTR)it);
    else
        HeapFree(GetProcessHeap(), 0, it);
}

static void StartupEnumItems(void)
{
    int i;
    WCHAR dir[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    for (i = 0; i < (int)(sizeof(RUN_ROOTS) / sizeof(RUN_ROOTS[0])); i++) {
        HKEY k;
        DWORD vi = 0;
        if (i == 0 ? !LoggedHKOpen(RUN_ROOTS[0].key, KEY_READ, &k)
                   : RegOpenKeyExW(RUN_ROOTS[i].root, RUN_ROOTS[i].key, 0, KEY_READ, &k) != ERROR_SUCCESS)
            continue;
        for (;;) {
            WCHAR name[128], data[1024];
            DWORD nameLen = 128, dataLen = sizeof(data), type = 0;
            DWORD rc2 = RegEnumValueW(k, vi++, name, &nameLen, NULL, &type, (BYTE*)data, &dataLen);
            if (rc2 != ERROR_SUCCESS) {
                if (rc2 == ERROR_MORE_DATA) continue;
                break;
            }
            if ((type == REG_SZ || type == REG_EXPAND_SZ) && data[0])
                StartupAdd(i, 0, type, RUN_ROOTS[i].key, name, data);
        }
        RegCloseKey(k);
    }

    for (i = 0; i < (int)(sizeof(RUN_ROOTS) / sizeof(RUN_ROOTS[0])); i++) {
        HKEY k;
        DWORD vi = 0;
        WCHAR disKey[600];
        StringCchPrintfW(disKey, 600, L"%s\\WinOpsDisabled", RUN_ROOTS[i].key);
        if (i == 0 ? !LoggedHKOpen(disKey, KEY_READ, &k)
                   : RegOpenKeyExW(RUN_ROOTS[i].root, disKey, 0, KEY_READ, &k) != ERROR_SUCCESS)
            continue;
        for (;;) {
            WCHAR name[128], data[1024];
            DWORD nameLen = 128, dataLen = sizeof(data), type = 0;
            DWORD rc2 = RegEnumValueW(k, vi++, name, &nameLen, NULL, &type, (BYTE*)data, &dataLen);
            if (rc2 != ERROR_SUCCESS) {
                if (rc2 == ERROR_MORE_DATA) continue;
                break;
            }
            if ((type == REG_SZ || type == REG_EXPAND_SZ) && data[0])
                StartupAdd(i, 1, type, RUN_ROOTS[i].key, name, data);
        }
        RegCloseKey(k);
    }

    if (LoggedFolderPath(CSIDL_STARTUP, dir, MAX_PATH)) {
        StringCchPrintfW(pat, MAX_PATH, L"%s\\*.lnk", dir);
        h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                WCHAR full[MAX_PATH];
                StringCchPrintfW(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
                StartupAdd(3, 0, REG_SZ, dir, fd.cFileName, full);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        StringCchPrintfW(pat, MAX_PATH, L"%s\\WinOpsDisabled\\*.lnk", dir);
        h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                WCHAR full[MAX_PATH];
                StringCchPrintfW(full, MAX_PATH, L"%s\\WinOpsDisabled\\%s", dir, fd.cFileName);
                StartupAdd(3, 1, REG_SZ, dir, fd.cFileName, full);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (SHGetSpecialFolderPathW(NULL, dir, CSIDL_COMMON_STARTUP, FALSE)) {
        StringCchPrintfW(pat, MAX_PATH, L"%s\\*.lnk", dir);
        h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                WCHAR full[MAX_PATH];
                StringCchPrintfW(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
                StartupAdd(4, 0, REG_SZ, dir, fd.cFileName, full);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        StringCchPrintfW(pat, MAX_PATH, L"%s\\WinOpsDisabled\\*.lnk", dir);
        h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                WCHAR full[MAX_PATH];
                StringCchPrintfW(full, MAX_PATH, L"%s\\WinOpsDisabled\\%s", dir, fd.cFileName);
                StartupAdd(4, 1, REG_SZ, dir, fd.cFileName, full);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    SendMessageW(lbxStartup, LB_SETHORIZONTALEXTENT, GuiScale(1150), 0);
}

static void ScanStartupWorker(void* pv)
{
    (void)pv;
    StartupClearList();
    StartupEnumItems();
    PostLog(L"—— 开机启动项（共 %d 项，选中后可禁用/恢复）——",
            (int)SendMessageW(lbxStartup, LB_GETCOUNT, 0, 0));
    PostDone(TRUE, L"启动项扫描完成");
}

static void StartupOpWorker(void* pv)
{
    StartupItem* p = (StartupItem*)pv;
    BOOL enable = (p->kind >= 100);
    int kind = p->kind % 100;
    WCHAR disabledKey[600], sub[600], full[600];
    HKEY rootK = RUN_ROOTS[kind].root;
    BOOL rootOpened = FALSE;

    if (kind == 0) {
        if (LoggedHKOpen(L"", KEY_READ | KEY_SET_VALUE | KEY_CREATE_SUB_KEY, &rootK))
            rootOpened = TRUE;
        else
            rootK = HKEY_CURRENT_USER;
    }

    if (kind <= 2) {
        HKEY base = NULL, dis = NULL;
        DWORD type = REG_SZ;
        BYTE data[2048];
        DWORD dataLen = sizeof(data);
        LONG rc;
        StringCchPrintfW(disabledKey, 600, L"%s\\WinOpsDisabled", p->key);

        if (!enable) {
            if (RegOpenKeyExW(rootK, p->key, 0, KEY_SET_VALUE, &base) != ERROR_SUCCESS ||
                RegCreateKeyExW(rootK, disabledKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &dis, NULL) != ERROR_SUCCESS) {
                PostLog(L"× 无法打开注册表键（%lu）", GetLastError());
                if (base) RegCloseKey(base);
                PostDone(FALSE, L"禁用失败");
                goto out;
            }
            /* 先确认备份写入成功，再删原值；备份失败时不动原值 */
            rc = RegSetValueExW(dis, p->name, 0, p->type, (const BYTE*)p->cmd,
                                (DWORD)((wcslen(p->cmd) + 1) * sizeof(WCHAR)));
            if (rc == ERROR_SUCCESS)
                rc = RegDeleteValueW(base, p->name);
            RegCloseKey(base);
            RegCloseKey(dis);
            if (rc != ERROR_SUCCESS) {
                PostLog(L"× 禁用未完成（%lu）：原值未被删除，可重新扫描后重试。", rc);
                PostDone(FALSE, L"禁用失败");
                goto out;
            }
            PostLog(L"√ 已禁用：%s（可随时恢复）", p->name);
            PostDone(TRUE, L"启动项已禁用");
        } else {
            if (RegOpenKeyExW(rootK, disabledKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &dis) != ERROR_SUCCESS ||
                RegQueryValueExW(dis, p->name, NULL, &type, data, &dataLen) != ERROR_SUCCESS) {
                PostLog(L"× 未找到已禁用项（可能已被其他工具处理）");
                if (dis) RegCloseKey(dis);
                PostDone(FALSE, L"恢复失败");
                goto out;
            }
            /* 旧版一律把禁用项存成 REG_SZ：命令里含 %变量% 的按 REG_EXPAND_SZ 写回 */
            if (type == REG_SZ) {
                const WCHAR* a = wcschr((WCHAR*)data, L'%');
                while (a) {
                    const WCHAR* b = wcschr(a + 1, L'%');
                    if (b && b > a + 1) { type = REG_EXPAND_SZ; break; }
                    a = b ? b + 1 : NULL;
                }
            }
            rc = ERROR_SUCCESS;
            if (RegOpenKeyExW(rootK, p->key, 0, KEY_SET_VALUE, &base) != ERROR_SUCCESS ||
                (rc = RegSetValueExW(base, p->name, 0, type, data, dataLen)) != ERROR_SUCCESS) {
                if (rc == ERROR_SUCCESS) rc = GetLastError();
                if (base) RegCloseKey(base);
                RegCloseKey(dis);
                PostLog(L"× 写回原键失败（%lu），已保留禁用备份，未删除 WinOpsDisabled 项。", rc);
                PostDone(FALSE, L"恢复失败");
            } else {
                RegCloseKey(base);
                RegDeleteValueW(dis, p->name);
                RegCloseKey(dis);
                PostLog(L"√ 已恢复：%s", p->name);
                PostDone(TRUE, L"启动项已恢复");
            }
        }
    } else {
        StringCchPrintfW(sub, 600, L"%s\\WinOpsDisabled", p->key);
        StringCchPrintfW(full, 600, L"%s\\%s", p->key, p->name);
        if (!enable) {
            WCHAR dst[600];
            CreateDirectoryW(sub, NULL);
            StringCchPrintfW(dst, 600, L"%s\\%s", sub, p->name);
            if (MoveFileW(full, dst)) {
                PostLog(L"√ 已禁用：%s（移入 WinOpsDisabled 文件夹）", p->name);
                PostDone(TRUE, L"启动项已禁用");
            } else {
                PostLog(L"× 移动失败（%lu）", GetLastError());
                PostDone(FALSE, L"禁用失败");
            }
        } else {
            WCHAR src[600];
            StringCchPrintfW(src, 600, L"%s\\%s", sub, p->name);
            if (MoveFileW(src, full)) {
                PostLog(L"√ 已恢复：%s", p->name);
                PostDone(TRUE, L"启动项已恢复");
            } else {
                PostLog(L"× 移动失败（%lu）", GetLastError());
                PostDone(FALSE, L"恢复失败");
            }
        }
    }

out:
    if (rootOpened) RegCloseKey(rootK);
    StartupClearList();
    StartupEnumItems();
    SecureZeroMemory(p, sizeof(*p));
    HeapFree(GetProcessHeap(), 0, p);
}

static ULONGLONG DirSizeW(const WCHAR* dir)
{
    WCHAR pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    ULONGLONG total = 0;

    if (!dir || !dir[0]) return 0;
    StringCchPrintfW(pat, MAX_PATH, L"%s\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        WCHAR full[MAX_PATH];
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        StringCchPrintfW(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            total += DirSizeW(full);
        else
            total += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return total;
}

#define CLEAN_SKIP_RECENT_SECONDS  (24ull * 3600ull * 10000000ull)

static BOOL CleanFileTooRecent(const WIN32_FIND_DATAW* fd)
{
    FILETIME nowFt;
    ULARGE_INTEGER now, wt;
    GetSystemTimeAsFileTime(&nowFt);
    now.LowPart = nowFt.dwLowDateTime;
    now.HighPart = nowFt.dwHighDateTime;
    wt.LowPart = fd->ftLastWriteTime.dwLowDateTime;
    wt.HighPart = fd->ftLastWriteTime.dwHighDateTime;
    return wt.QuadPart != 0 && wt.QuadPart > now.QuadPart - CLEAN_SKIP_RECENT_SECONDS;
}

static void CleanDelFile(const WCHAR* full, const WIN32_FIND_DATAW* fd,
                         DWORD* files, ULONGLONG* bytes, DWORD* skipped)
{
    ULONGLONG sz = ((ULONGLONG)fd->nFileSizeHigh << 32) | fd->nFileSizeLow;
    if (CleanFileTooRecent(fd)) { (*skipped)++; return; }
    if (DeleteFileW(full)) {
        (*files)++;
        *bytes += sz;
    } else {
        (*skipped)++;
    }
}

static void CleanDirW(const WCHAR* dir, DWORD* files, ULONGLONG* bytes, DWORD* skipped)
{
    WCHAR pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    if (!dir || !dir[0]) return;
    StringCchPrintfW(pat, MAX_PATH, L"%s\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        WCHAR full[MAX_PATH];
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        StringCchPrintfW(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            CleanDirW(full, files, bytes, skipped);
            RemoveDirectoryW(full);
        } else {
            CleanDelFile(full, &fd, files, bytes, skipped);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

typedef struct {
    WCHAR name[48];
    WCHAR path[MAX_PATH];
    BOOL  isDir;
    WCHAR pattern[64];
} CleanTarget;

static BOOL CleanHasGlob(const WCHAR* path)
{
    return wcschr(path, L'*') != NULL || wcschr(path, L'?') != NULL;
}

static int CleanExpandGlob(const WCHAR* pat, WCHAR out[][MAX_PATH], int outMax)
{
    const WCHAR* star = wcschr(pat, L'*');
    const WCHAR* segEnd;
    WCHAR dirPart[MAX_PATH], rest[MAX_PATH], segPat[MAX_PATH], probe[MAX_PATH];
    size_t dl, sl, rl;
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int n = 0;

    if (!star) return 0;
    segEnd = star;
    while (*segEnd && *segEnd != L'\\') segEnd++;
    dl = (size_t)(star - pat);
    while (dl > 0 && pat[dl - 1] != L'\\') dl--;
    if (dl > 0) dl--;
    if (dl == 0 || dl >= MAX_PATH) return 0;
    memcpy(dirPart, pat, dl * sizeof(WCHAR)); dirPart[dl] = 0;

    rl = wcslen(segEnd);
    if (rl >= MAX_PATH) return 0;
    memcpy(rest, segEnd, (rl + 1) * sizeof(WCHAR));

    sl = (size_t)(segEnd - star);
    if (sl == 0 || sl >= MAX_PATH) return 0;
    memcpy(segPat, star, sl * sizeof(WCHAR)); segPat[sl] = 0;

    StringCchPrintfW(probe, MAX_PATH, L"%s\\%s", dirPart, segPat);
    h = FindFirstFileW(probe, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        StringCchPrintfW(out[n], MAX_PATH, L"%s\\%s%s", dirPart, fd.cFileName, rest);
        n++;
    } while (n < outMax && FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

static ULONGLONG CleanTargetSize(const WCHAR* path)
{
    if (CleanHasGlob(path)) {
        WCHAR ex[16][MAX_PATH];
        int m = CleanExpandGlob(path, ex, 16), j;
        ULONGLONG s = 0;
        for (j = 0; j < m; j++) s += DirSizeW(ex[j]);
        return s;
    }
    return DirSizeW(path);
}

static void CleanTargetDir(const WCHAR* path, DWORD* files, ULONGLONG* bytes, DWORD* skipped)
{
    if (CleanHasGlob(path)) {
        WCHAR ex[16][MAX_PATH];
        int m = CleanExpandGlob(path, ex, 16), j;
        for (j = 0; j < m; j++) CleanDirW(ex[j], files, bytes, skipped);
        return;
    }
    CleanDirW(path, files, bytes, skipped);
}

static int BuildCleanTargets(CleanTarget* t, int max)
{
    WCHAR win[MAX_PATH], lad[MAX_PATH], cad[MAX_PATH];
    WCHAR doc[MAX_PATH], ad[MAX_PATH];
    WCHAR temp[MAX_PATH];
    int n = 0;

    GetWindowsDirectoryW(win, MAX_PATH);
    LoggedFolderPath(CSIDL_LOCAL_APPDATA, lad, MAX_PATH);
    LoggedFolderPath(CSIDL_COMMON_APPDATA, cad, MAX_PATH);
    LoggedFolderPath(CSIDL_PERSONAL, doc, MAX_PATH);
    LoggedFolderPath(CSIDL_APPDATA, ad, MAX_PATH);
    temp[0] = 0;
    if (!LoggedTempPath(temp, MAX_PATH)) temp[0] = 0;
    if (temp[0] && temp[wcslen(temp) - 1] == L'\\') temp[wcslen(temp) - 1] = 0;

    if (temp[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"用户临时目录");
        StringCchCopyW(t[n].path, MAX_PATH, temp);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (n < max) {
        StringCchCopyW(t[n].name, 48, L"系统临时目录");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\Temp", win);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (n < max) {
        StringCchCopyW(t[n].name, 48, L"Windows 更新缓存");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\SoftwareDistribution\\Download", win);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (cad[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"Windows 错误报告（队列）");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\Microsoft\\Windows\\WER\\ReportQueue", cad);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (cad[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"Windows 错误报告（归档）");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\Microsoft\\Windows\\WER\\ReportArchive", cad);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (n < max) {
        StringCchCopyW(t[n].name, 48, L"Prefetch 预读取");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\Prefetch", win);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (lad[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"DirectX 着色器缓存");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\D3DSCache", lad);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (lad[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"缩略图/图标缓存");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\Microsoft\\Windows\\Explorer", lad);
        t[n].isDir = FALSE;
        StringCchCopyW(t[n].pattern, 64, L"*.db");
        n++;
    }

    if (doc[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"微信缓存（不碰聊天记录）");
        StringCchPrintfW(t[n].path, MAX_PATH,
                         L"%s\\WeChat Files\\*\\FileStorage\\Cache", doc);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (doc[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"微信临时图片");
        StringCchPrintfW(t[n].path, MAX_PATH,
                         L"%s\\WeChat Files\\*\\FileStorage\\MessageTemp", doc);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (ad[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"企业微信缓存");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\Tencent\\WXWork\\*\\Cache", ad);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (ad[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"QQ 缓存");
        StringCchPrintfW(t[n].path, MAX_PATH, L"%s\\Tencent\\QQ\\Temp", ad);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }

    if (lad[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"Chrome 浏览器缓存");
        StringCchPrintfW(t[n].path, MAX_PATH,
                         L"%s\\Google\\Chrome\\User Data\\*\\Cache", lad);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    if (lad[0] && n < max) {
        StringCchCopyW(t[n].name, 48, L"Edge 浏览器缓存");
        StringCchPrintfW(t[n].path, MAX_PATH,
                         L"%s\\Microsoft\\Edge\\User Data\\*\\Cache", lad);
        t[n].isDir = TRUE; t[n].pattern[0] = 0;
        n++;
    }
    return n;
}

static void CleanCustomEntryScan(ULONGLONG* total);
static void CleanCustomEntryRun(DWORD* files, ULONGLONG* bytes);

static void DiskCheckWorker(void* pv)
{
    WCHAR c;
    int fails = 0;

    (void)pv;
    PostLog(L"—— 磁盘空间体检 ——");
    for (c = L'C'; c <= L'Z'; c++) {
        WCHAR root[4];
        ULONGLONG total = 0, freeb = 0;
        root[0] = c; root[1] = L':'; root[2] = L'\\'; root[3] = 0;
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        if (!GetDiskFreeSpaceExW(root, (PULARGE_INTEGER)&freeb, (PULARGE_INTEGER)&total, NULL))
            continue;
        {
            unsigned percent = total ? (unsigned)(freeb * 100 / total) : 0;
            PostLog(L"%c: 总 %lu GB / 剩余 %lu GB（%u%%）",
                    c,
                    (unsigned long)(total / 1073741824ull),
                    (unsigned long)(freeb / 1073741824ull),
                    percent);
            if (freeb / 1073741824ull < 10 || percent < 10) {
                PostLog(L"  × 剩余空间不足（小于 10GB 或 10%%），建议清理临时文件");
                fails++;
            }
        }
    }
    PostDone(fails == 0, fails ? L"存在磁盘空间不足" : L"磁盘空间正常");
}

/* 空间体检的 BitLocker 标注（v0.0.13，自运维报告页移入）：
 * 已加密磁盘时标注卷与加密百分比，未加密时不输出任何内容。 */
static BOOL BlkPctOfLine(const WCHAR* line, double* pct)
{
    const WCHAR* pctch = wcschr(line, L'%');
    const WCHAR* p;

    if (!pctch) return FALSE;
    if (!wcsstr(line, L"百分比") && !wcsstr(line, L"Percentage")) return FALSE;
    p = pctch;
    while (p > line && ((p[-1] >= L'0' && p[-1] <= L'9') || p[-1] == L'.')) p--;
    if (p == pctch) return FALSE;
    *pct = wcstod(p, NULL);
    return TRUE;
}

static BOOL BlkIsVolLine(const WCHAR* line, WCHAR* vol)
{
    while (*line == L' ' || *line == L'\t') line++;
    if (wcsncmp(line, L"卷 ", 2) == 0)            line += 2;
    else if (_wcsnicmp(line, L"Volume ", 7) == 0) line += 7;
    else return FALSE;
    vol[0] = 0;
    while (*line == L' ') line++;
    if ((*line >= L'A' && *line <= L'Z') || (*line >= L'a' && *line <= L'z')) {
        vol[0] = *line; vol[1] = L':'; vol[2] = 0;
    }
    return TRUE;
}

static void BitLockerScanNote(void)
{
    WCHAR* out = NULL;
    WCHAR cur[4] = L"";
    WCHAR vols[8][4];
    double pcts[8];
    int n = 0, i;

    if (RunCommandTimeout(L"manage-bde -status", 120000, &out) != 0 || !out || !out[0]) {
        if (out) HeapFree(GetProcessHeap(), 0, out);
        return;
    }
    {
        const WCHAR* p = out;
        while (*p) {
            const WCHAR* eol = wcschr(p, L'\n');
            size_t len = eol ? (size_t)(eol - p) : wcslen(p);
            WCHAR line[512];
            double pct;
            BOOL dup;

            if (len >= 512) len = 511;
            memcpy(line, p, len * sizeof(WCHAR)); line[len] = 0;

            if (BlkIsVolLine(line, cur)) {
            } else if (cur[0] && n < 8 && BlkPctOfLine(line, &pct) && pct >= 0.0) {
                dup = FALSE;
                for (i = 0; i < n; i++) {
                    if (vols[i][0] == cur[0]) {
                        dup = TRUE;
                        if (pcts[i] < pct) pcts[i] = pct;
                    }
                }
                if (!dup && pct > 0.0) {
                    StringCchCopyW(vols[n], 4, cur);
                    pcts[n] = pct;
                    n++;
                }
            }
            if (!eol) break;
            p = eol + 1;
        }
    }
    HeapFree(GetProcessHeap(), 0, out);
    if (n == 0) return;

    {
        WCHAR list[600];
        list[0] = 0;
        for (i = 0; i < n; i++) {
            WCHAR one[72];
            StringCchPrintfW(one, 72, L"%s（已加密 %.1f%%）%s",
                             vols[i], pcts[i], i + 1 < n ? L"、" : L"");
            StringCchCatW(list, 600, one);
        }
        PostLog(L"● BitLocker 加密标注：%s 处于 BitLocker 加密状态。", list);
    }
}

static void DiskScanWorker(void* pv)
{
    CleanTarget targets[20];
    int n, i;
    ULONGLONG total = 0, rbBytes = 0;
    DWORD rbItems = 0;
    WCHAR drvRoot[8];

    (void)pv;
    PostLog(L"—— 扫描可清理项 ——");
    n = BuildCleanTargets(targets, 20);
    for (i = 0; i < n; i++) {
        ULONGLONG s = CleanTargetSize(targets[i].path);
        total += s;
        PostLog(L"[%s] %lu MB（%s）", targets[i].name,
                (unsigned long)(s / 1048576ull), targets[i].path);
    }
    CleanCustomEntryScan(&total);
    for (WCHAR c = L'C'; c <= L'Z'; c++) {
        SHQUERYRBINFO q;
        drvRoot[0] = c; drvRoot[1] = L':'; drvRoot[2] = 0;
        if (GetDriveTypeW(drvRoot) != DRIVE_FIXED) continue;
        drvRoot[1] = L':'; drvRoot[2] = L'\\'; drvRoot[3] = 0;
        ZeroMemory(&q, sizeof(q));
        q.cbSize = sizeof(q);
        if (SHQueryRecycleBinW(drvRoot, &q) == S_OK) {
            rbBytes += q.i64Size;
            rbItems += q.i64NumItems;
        }
    }
    PostLog(L"[回收站] %lu MB（%lu 项，勾选\"含回收站\"后可清空）",
            (unsigned long)(rbBytes / 1048576ull), rbItems);
    total += rbBytes;
    PostLog(L"合计可清理约 %lu MB。", (unsigned long)(total / 1048576ull));
    BitLockerScanNote();
    PostDone(TRUE, L"可清理项扫描完成");
}

static void DiskCleanWorker(void* pv)
{
    BOOL* recycle = (BOOL*)pv;
    CleanTarget targets[20];
    DWORD files = 0, skipped = 0;
    ULONGLONG bytes = 0;
    int n, i;

    PostLog(L"—— 开始清理 ——");
    n = BuildCleanTargets(targets, 20);
    for (i = 0; i < n; i++) {
        DWORD f0 = files, k0 = skipped;
        if (targets[i].isDir)
            CleanTargetDir(targets[i].path, &files, &bytes, &skipped);
        else {
            WCHAR pat[MAX_PATH + 8];
            WIN32_FIND_DATAW fd;
            HANDLE h;
            StringCchPrintfW(pat, MAX_PATH + 8, L"%s\\%s", targets[i].path, targets[i].pattern);
            h = FindFirstFileW(pat, &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    WCHAR full[MAX_PATH];
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    StringCchPrintfW(full, MAX_PATH, L"%s\\%s", targets[i].path, fd.cFileName);
                    CleanDelFile(full, &fd, &files, &bytes, &skipped);
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
        }
        PostLog(L"[%s] 清理 %lu 个文件、保留 %lu 个（24 小时内的新文件/被占用项）",
                targets[i].name, files - f0, skipped - k0);
    }
    CleanCustomEntryRun(&files, &bytes);
    {
        WCHAR* out = NULL;
        if (RunCommand(L"powershell.exe -NoProfile -Command \"Delete-DeliveryOptimizationCache -Force\"",
                       &out) == 0)
            PostLog(L"[传递优化缓存] 已清理。");
        else
            PostLog(L"[传递优化缓存] 清理跳过（系统不支持或无缓存）。");
        if (out) HeapFree(GetProcessHeap(), 0, out);
    }
    if (*recycle) {
        if (SHEmptyRecycleBinW(NULL, NULL,
                SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND) == S_OK)
            PostLog(L"回收站已清空。");
        else
            PostLog(L"回收站清空失败（可能本来就是空的）。");
    }
    PostLog(L"√ 已清理 %lu 个文件，约 %lu MB；24 小时内的新文件与被占用项自动保留 %lu 个。",
            files, (unsigned long)(bytes / 1048576ull), skipped);
    PostDone(TRUE, L"清理完成");
    HeapFree(GetProcessHeap(), 0, recycle);
}

/* —— 自定义清理路径安全防护（v0.0.37 重写）——
 * 任意盘符统一按「根之后的部分」判断，默认拒绝、白名单放行：
 *   · 盘根、共享根（\\主机\共享）、管理共享根（\\主机\C$）
 *   · Windows / Program Files / Program Files (x86) / ProgramData / Users 整棵子树，
 *     仅放行 CLEAN_ROOT_ALLOW 列出的缓存、日志位置和当前登录用户自己的主目录
 *   · 盘根下的系统安装/恢复目录（$WINDOWS.~BT、Windows.old、Recovery、Boot 等）与引导文件
 *   · 其他用户或系统账户的主目录（ProfileList\*\ProfileImagePath，含子目录）
 *   · 段为 $RECYCLE.BIN / System Volume Information、8.3 短名段、尾部点号/空格段
 * 以上规则同时作用于字面路径和解析 junction / 符号链接 / 短名后的真实路径。 */

/* 根之下默认拒绝的系统目录（任意盘符，含整棵子树） */
static const WCHAR* const CLEAN_ROOT_DENY[] = {
    L"windows", L"program files", L"program files (x86)", L"programdata", L"users",
    L"documents and settings", L"efi",
    L"$windows.~bt", L"$windows.~ws", L"$sysreset", L"$winreagent", L"windows.old",
    L"recovery", L"boot", L"config.msi",
    NULL
};

/* 上述目录内明确可清的缓存/日志位置（含子目录） */
static const WCHAR* const CLEAN_ROOT_ALLOW[] = {
    L"windows\\temp",
    L"windows\\prefetch",
    L"windows\\logs",
    L"windows\\softwaredistribution\\download",
    L"windows\\minidump",
    L"windows\\livekernelreports",
    L"windows\\downloaded program files",
    L"programdata\\microsoft\\windows\\wer",
    L"programdata\\microsoft\\windows\\deliveryoptimization\\cache",
    L"programdata\\usoshared\\logs",
    NULL
};

/* 盘根下不允许删除的引导/系统文件 */
static const WCHAR* const CLEAN_ROOT_FILE_DENY[] = {
    L"bootmgr", L"bootmgr.efi", L"ntldr", L"boot.ini", L"bootnxt", L"bootsect.bak",
    L"pagefile.sys", L"hiberfil.sys", L"swapfile.sys",
    NULL
};

#define CLEAN_PROFILE_LIST  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList"

/* 去掉尾部反斜杠并转小写（盘根 c:\ 保留） */
static void CleanNorm(WCHAR* path)
{
    size_t n = wcslen(path);
    while (n > 3 && path[n - 1] == L'\\') path[--n] = 0;
    CharLowerW(path);
}

/* rest 是否等于 prefix 或位于其下 */
static BOOL CleanUnder(const WCHAR* rest, const WCHAR* prefix)
{
    size_t n = wcslen(prefix);
    return wcsncmp(rest, prefix, n) == 0 && (rest[n] == 0 || rest[n] == L'\\');
}

/* 路径各段的规则：$RECYCLE.BIN / System Volume Information、8.3 短名、尾部点号/空格 */
static BOOL CleanSegDanger(const WCHAR* full, WCHAR* danger, size_t cap)
{
    static const WCHAR* const segBlacks[] = {
        L"$RECYCLE.BIN", L"SYSTEM VOLUME INFORMATION"
    };
    WCHAR scan[MAX_PATH];
    WCHAR* seg = scan;
    int i;

    StringCchCopyW(scan, MAX_PATH, full);
    while (*seg) {
        WCHAR* next = wcschr(seg, L'\\');
        size_t sl = next ? (size_t)(next - seg) : wcslen(seg);
        if (sl > 0) {
            WCHAR save = 0;
            if (next) { save = next[0]; next[0] = 0; }
            for (i = 0; i < (int)(sizeof(segBlacks) / sizeof(segBlacks[0])); i++) {
                if (lstrcmpiW(seg, segBlacks[i]) == 0) {
                    if (next) next[0] = save;
                    StringCchPrintfW(danger, cap, L"路径包含系统保留目录 %s", segBlacks[i]);
                    return TRUE;
                }
            }
            if (sl >= 2 && seg[sl - 2] == L'~' && seg[sl - 1] >= L'1' && seg[sl - 1] <= L'9') {
                if (next) next[0] = save;
                StringCchPrintfW(danger, cap, L"路径含 8.3 短文件名段 %s（禁止绕过手法）", seg);
                return TRUE;
            }
            {
                size_t tl = sl;
                while (tl > 0 && (seg[tl - 1] == L'.' || seg[tl - 1] == L' ')) tl--;
                if (tl != sl) {
                    if (next) next[0] = save;
                    StringCchPrintfW(danger, cap, L"路径段含尾部点号/空格（绕过手法）");
                    return TRUE;
                }
            }
            if (next) next[0] = save;
        }
        if (!next) break;
        seg = next + 1;
    }
    return FALSE;
}

/* path（小写）是否落在其他用户/系统账户的主目录内，或是配置文件根目录本身 */
static BOOL CleanInOtherProfile(const WCHAR* path, const WCHAR* ownLower)
{
    HKEY k;
    DWORD idx = 0, type, sz;
    WCHAR name[128];
    BOOL hit = FALSE;
    WCHAR raw[MAX_PATH], exp[MAX_PATH];

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, CLEAN_PROFILE_LIST, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return FALSE;

    sz = sizeof(raw);
    if (RegQueryValueExW(k, L"ProfilesDirectory", NULL, &type, (BYTE*)raw, &sz) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && raw[0] &&
        ExpandEnvironmentStringsW(raw, exp, MAX_PATH) && exp[0]) {
        WCHAR full[MAX_PATH];
        if (GetFullPathNameW(exp, MAX_PATH, full, NULL)) {
            CleanNorm(full);
            if (lstrcmpiW(path, full) == 0) hit = TRUE;
        }
    }

    while (!hit) {
        HKEY sk;
        WCHAR full[MAX_PATH];
        LONG r;
        size_t n;

        sz = 128;
        if (RegEnumKeyExW(k, idx++, name, &sz, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        if (RegOpenKeyExW(k, name, 0, KEY_QUERY_VALUE, &sk) != ERROR_SUCCESS) continue;
        sz = sizeof(raw);
        r = RegQueryValueExW(sk, L"ProfileImagePath", NULL, &type, (BYTE*)raw, &sz);
        RegCloseKey(sk);
        if (r != ERROR_SUCCESS || !(type == REG_SZ || type == REG_EXPAND_SZ) || !raw[0]) continue;
        if (!ExpandEnvironmentStringsW(raw, exp, MAX_PATH) || !exp[0]) continue;
        if (!GetFullPathNameW(exp, MAX_PATH, full, NULL)) continue;
        CleanNorm(full);
        if (ownLower && lstrcmpiW(full, ownLower) == 0) continue;
        n = wcslen(full);
        if (wcsncmp(path, full, n) == 0 && (path[n] == 0 || path[n] == L'\\')) hit = TRUE;
    }
    RegCloseKey(k);
    return hit;
}

/* 对一条已小写的完整路径执行规则；path 形如 x:\rest 或 \\主机\共享\rest */
static BOOL CleanLexDanger(const WCHAR* path, WCHAR* danger, size_t cap)
{
    WCHAR buf[MAX_PATH], profile[MAX_PATH], top[64];
    const WCHAR* rest = NULL;
    const WCHAR* own = NULL;
    const WCHAR* p;
    size_t pl;
    int i;
    BOOL deny = FALSE, allow = FALSE;

    StringCchCopyW(buf, MAX_PATH, path);
    if (wcsncmp(buf, L"\\\\?\\", 4) == 0) {
        if (_wcsnicmp(buf + 4, L"unc\\", 4) == 0) {
            buf[0] = L'\\'; buf[1] = L'\\';
            memmove(buf + 2, buf + 7, (wcslen(buf) - 6) * sizeof(WCHAR));
        } else {
            memmove(buf, buf + 4, (wcslen(buf) - 3) * sizeof(WCHAR));
        }
    }
    if (_wcsnicmp(buf, L"\\\\.\\", 4) == 0 || _wcsnicmp(buf, L"\\??\\", 4) == 0 ||
        _wcsnicmp(buf, L"\\global??\\", 10) == 0) {
        StringCchCopyW(danger, cap, L"设备命名空间路径");
        return TRUE;
    }
    CleanNorm(buf);

    if (buf[0] == L'\\' && buf[1] == L'\\') {
        /* UNC：\\主机\共享[\rest] */
        p = buf + 2;
        while (*p && *p != L'\\') p++;
        if (!*p) {
            StringCchCopyW(danger, cap, L"UNC 路径不完整");
            return TRUE;
        }
        p++;
        if (p[1] == L'$' && p[2] == L'\\' &&
            ((p[0] >= L'a' && p[0] <= L'z') || (p[0] >= L'0' && p[0] <= L'9'))) {
            /* 管理共享 \\主机\C$\rest：按盘符规则处理 */
            rest = p + 3;
            if (!*rest) {
                StringCchPrintfW(danger, cap, L"%s 是管理共享根目录（相当于盘根）", path);
                return TRUE;
            }
        } else {
            if (!wcschr(p, L'\\')) {
                StringCchPrintfW(danger, cap, L"%s 是共享根目录", path);
                return TRUE;
            }
            return CleanSegDanger(buf, danger, cap);
        }
    } else if (buf[1] == L':' && buf[0] >= L'a' && buf[0] <= L'z') {
        rest = buf[2] == L'\\' ? buf + 3 : buf + 2;
        if (!*rest) {
            StringCchPrintfW(danger, cap, L"%s 是盘根目录", buf);
            return TRUE;
        }
    } else {
        StringCchCopyW(danger, cap, L"无法识别的路径格式");
        return TRUE;
    }

    /* 当前登录用户自己的主目录：本身拒绝，其下放行 */
    if (LoggedFolderPath(CSIDL_PROFILE, profile, MAX_PATH) && profile[0]) {
        CleanNorm(profile);
        if (lstrcmpiW(buf, profile) == 0) {
            StringCchPrintfW(danger, cap, L"%s 是用户主目录本身", buf);
            return TRUE;
        }
        pl = wcslen(profile);
        if (wcsncmp(buf, profile, pl) == 0 && buf[pl] == L'\\') own = profile;
    }
    if (!own && CleanInOtherProfile(buf, own)) {
        StringCchPrintfW(danger, cap, L"%s 是其他用户/系统账户的主目录或配置文件根目录", buf);
        return TRUE;
    }

    /* 根下第一段：系统目录默认拒绝 */
    p = wcschr((WCHAR*)rest, L'\\');
    StringCchCopyNW(top, 64, rest, p ? (size_t)(p - rest) : wcslen(rest));
    for (i = 0; CLEAN_ROOT_DENY[i] && !deny; i++)
        if (lstrcmpiW(top, CLEAN_ROOT_DENY[i]) == 0) deny = TRUE;
    if (!deny) {
        /* 实际系统目录不以通用名称命名时（如 Windows 装在 \WinNT）也按真实位置拒绝 */
        static const int sysCsidl[] = {
            CSIDL_PROGRAM_FILES, CSIDL_PROGRAM_FILESX86, CSIDL_COMMON_APPDATA
        };
        WCHAR sysdir[MAX_PATH];
        int c;
        if (GetWindowsDirectoryW(sysdir, MAX_PATH) && sysdir[0]) {
            CleanNorm(sysdir);
            if (sysdir[3] && lstrcmpiW(top, sysdir + 3) == 0) deny = TRUE;
        }
        for (c = 0; c < 3 && !deny; c++) {
            if (LoggedFolderPath(sysCsidl[c], sysdir, MAX_PATH) && sysdir[0]) {
                CleanNorm(sysdir);
                if (sysdir[3] && lstrcmpiW(top, sysdir + 3) == 0) deny = TRUE;
            }
        }
    }
    if (deny) {
        for (i = 0; CLEAN_ROOT_ALLOW[i] && !allow; i++)
            if (CleanUnder(rest, CLEAN_ROOT_ALLOW[i])) allow = TRUE;
        if (!allow && !own) {
            StringCchPrintfW(danger, cap, L"%s 位于系统目录「%s」子树内", path, top);
            return TRUE;
        }
    }

    /* 盘根下的引导/系统文件 */
    if (!wcschr(rest, L'\\')) {
        for (i = 0; CLEAN_ROOT_FILE_DENY[i]; i++) {
            if (lstrcmpiW(rest, CLEAN_ROOT_FILE_DENY[i]) == 0) {
                StringCchPrintfW(danger, cap, L"%s 是系统引导/内存交换文件", path);
                return TRUE;
            }
        }
    }
    return CleanSegDanger(buf, danger, cap);
}

/* 解析 junction / 符号链接 / 8.3 短名得到真实路径；路径含通配符或无法打开时返回 FALSE */
static BOOL CleanRealPath(const WCHAR* path, WCHAR* out, size_t cap)
{
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    WCHAR buf[MAX_PATH];
    DWORD n;
    BOOL ok = FALSE;

    if (h == INVALID_HANDLE_VALUE) return FALSE;
    n = GetFinalPathNameByHandleW(h, buf, MAX_PATH, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(h);
    if (n == 0 || n >= MAX_PATH) return FALSE;
    /* 返回形如 \\?\C:\\… 的路径，前缀由 CleanLexDanger 统一处理 */
    if (wcslen(buf) < cap) {
        StringCchCopyW(out, cap, buf);
        ok = TRUE;
    }
    return ok;
}

static BOOL CleanGuardReject(const WCHAR* dir, WCHAR* danger, size_t cap)
{
    WCHAR full[MAX_PATH], real[MAX_PATH];

    if (!dir || !dir[0]) return TRUE;
    if (!GetFullPathNameW(dir, MAX_PATH, full, NULL)) return TRUE;
    CleanNorm(full);
    if (CleanLexDanger(full, danger, cap)) return TRUE;

    /* 字面路径放行后，再按解析链接后的真实路径判一次 */
    if (!CleanHasGlob(full) && CleanRealPath(full, real, MAX_PATH)) {
        CleanNorm(real);
        if (lstrcmpiW(real, full) != 0 && CleanLexDanger(real, danger, cap)) return TRUE;
    }
    return FALSE;
}

static void CleanCustomPath(const WCHAR* raw, DWORD* files, ULONGLONG* bytes, int* matched,
                            DWORD* skipped)
{
    WCHAR expanded[MAX_PATH], dirPart[MAX_PATH], danger[320];
    WCHAR* slash;
    WIN32_FIND_DATAW fd;
    HANDLE h;
    BOOL hasWild = CleanHasGlob(raw);

    ExpandUserEnvStr(raw, expanded, MAX_PATH);

    if (!hasWild) {
        DWORD attr = GetFileAttributesW(expanded);
        if (CleanGuardReject(expanded, danger, 320)) {
            PostLog(L"× 已拒绝（安全防护）：%s —— %s", expanded, danger);
            return;
        }
        if (attr == INVALID_FILE_ATTRIBUTES) {
            PostLog(L"● 路径不存在，跳过：%s", expanded);
            return;
        }
        if (attr & FILE_ATTRIBUTE_DIRECTORY) {
            CleanDirW(expanded, files, bytes, skipped);
            (*matched)++;
            return;
        }
        {
            /* 按文件名直接指定的文件不设 24h 保护；体积须在删除前取得 */
            ULONGLONG sz = 0;
            WIN32_FILE_ATTRIBUTE_DATA fa;
            if (GetFileAttributesExW(expanded, GetFileExInfoStandard, &fa))
                sz = ((ULONGLONG)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
            if (DeleteFileW(expanded)) {
                (*files)++;
                *bytes += sz;
                (*matched)++;
            } else if (skipped) {
                (*skipped)++;
            }
        }
        return;
    }

    StringCchCopyW(dirPart, MAX_PATH, expanded);
    slash = wcsrchr(dirPart, L'\\');
    if (!slash) return;
    *slash = 0;

    if (CleanGuardReject(dirPart, danger, 320)) {
        PostLog(L"× 已拒绝（安全防护）：%s —— %s", dirPart, danger);
        return;
    }

    h = FindFirstFileW(expanded, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        PostLog(L"● 通配未匹配到任何文件/目录：%s", expanded);
        return;
    }
    do {
        WCHAR full[MAX_PATH];
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        StringCchPrintfW(full, MAX_PATH, L"%s\\%s", dirPart, fd.cFileName);
        /* 通配到的目录本身可能是指向别处的 junction，逐项再过一次防护 */
        if (CleanGuardReject(full, danger, 320)) {
            PostLog(L"× 已拒绝（安全防护）：%s —— %s", full, danger);
            continue;
        }
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            CleanDirW(full, files, bytes, skipped);
        else
            CleanDelFile(full, &fd, files, bytes, skipped);
        (*matched)++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

typedef struct {
    WCHAR name[48];
    WCHAR path[MAX_PATH];
} CleanCustomEntry;

static int CleanLoadCustom(CleanCustomEntry* e, int max)
{
    WCHAR ini[MAX_PATH], *buf, *q;
    int n = 0;

    GetConfigPath(ini, MAX_PATH);
    buf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 32768 * sizeof(WCHAR));
    if (!buf) return 0;
    GetPrivateProfileSectionW(L"cleanup", buf, 32768, ini);
    for (q = buf; *q && n < max; q += wcslen(q) + 1) {
        WCHAR* eq = wcschr(q, L'=');
        if (!eq || eq == q || !eq[1]) continue;
        *eq = 0;
        StrCopy(e[n].name, 48, q);
        StrCopy(e[n].path, MAX_PATH, eq + 1);
        n++;
    }
    HeapFree(GetProcessHeap(), 0, buf);
    return n;
}

static ULONGLONG CleanCustomEntrySize(const WCHAR* raw)
{
    WCHAR exp[MAX_PATH];
    DWORD attr;

    ExpandUserEnvStr(raw, exp, MAX_PATH);
    attr = GetFileAttributesW(exp);
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (GetFileAttributesExW(exp, GetFileExInfoStandard, &fa))
            return ((ULONGLONG)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        return 0;
    }
    return CleanTargetSize(exp);
}

static void CleanCustomEntryScan(ULONGLONG* total)
{
    CleanCustomEntry ce[32];
    int m = CleanLoadCustom(ce, 32), k;

    if (m <= 0) return;
    PostLog(L"—— 自定义清理路径（config.ini [cleanup]，共 %d 条）——", m);
    for (k = 0; k < m; k++) {
        WCHAR exp[MAX_PATH], danger[320];
        WCHAR* slash;
        ExpandUserEnvStr(ce[k].path, exp, MAX_PATH);
        /* 通配路径与实际清理一致：按通配所在的目录判断 */
        if (CleanHasGlob(exp)) {
            slash = wcsrchr(exp, L'\\');
            if (slash) *slash = 0;
        }
        if (CleanGuardReject(exp, danger, 320)) {
            PostLog(L"× [自定义] %s 已拒绝：%s —— %s", ce[k].name, exp, danger);
            continue;
        }
        {
            ULONGLONG s = CleanCustomEntrySize(ce[k].path);
            if (total) *total += s;
            PostLog(L"[自定义] %s：%lu MB（%s）", ce[k].name,
                    (unsigned long)(s / 1048576ull), exp);
        }
    }
}

static void CleanCustomEntryRun(DWORD* files, ULONGLONG* bytes)
{
    CleanCustomEntry ce[32];
    int m = CleanLoadCustom(ce, 32), k;

    if (m <= 0) return;
    PostLog(L"—— 自定义清理路径（config.ini [cleanup]，共 %d 条）——", m);
    for (k = 0; k < m; k++) {
        DWORD f0 = files ? *files : 0, sk = 0;
        int matched = 0;
        CleanCustomPath(ce[k].path, files, bytes, &matched, &sk);
        PostLog(L"√ [自定义] %s：匹配 %d 项，清理 %lu 个文件，保留 %lu 个（24 小时内新文件/被占用）。",
                ce[k].name, matched, files ? *files - f0 : 0, sk);
    }
}

void SysMgmtPage_Init(HWND panel)
{
    pnl = panel;

    ghDisk = GuiGroup(panel, 0, L"磁盘空间与清理", 12, 8, 1010, 56);
    GuiButton(panel, IDC_SYS_DISK_CHECK, L"空间体检",   26, 26, 105, 30);
    GuiButton(panel, IDC_SYS_DISK_SCAN,  L"扫描可清理", 141, 26, 110, 30);
    GuiButton(panel, IDC_SYS_DISK_CLEAN, L"开始清理", 261, 26, 130, 30);
    GuiCheck(panel, CHK_SYS_RECYCLE, L"含回收站（清空后不可恢复）", 401, 30, 265, 22);

    ghStartup = GuiGroup(panel, 0, L"开机启动项", 12, 72, 1010, 208);
    GuiButton(panel, IDC_SYS_SCAN,    L"扫描启动项", 26, 98, 120, 30);
    GuiButton(panel, IDC_SYS_DISABLE, L"禁用选中项", 156, 98, 120, 30);
    GuiButton(panel, IDC_SYS_ENABLE,  L"恢复选中项", 286, 98, 120, 30);
    lbxStartup = GuiList(panel, LBX_SYS_STARTUP, 26, 136, 982, 132);

    hLog = GuiLog(panel, 0, 12, 288, 1010, 367);
    SetActiveLog(hLog);
}

void SysMgmtPage_Layout(int w, int h)
{
    MoveWindow(ghDisk,     GuiScale(12), GuiScale(8),   w - GuiScale(24), GuiScale(56),  TRUE);
    MoveWindow(ghStartup,  GuiScale(12), GuiScale(72),  w - GuiScale(24), GuiScale(208), TRUE);
    MoveWindow(lbxStartup, GuiScale(26), GuiScale(136), w - GuiScale(52), GuiScale(132), TRUE);
    MoveWindow(hLog,       GuiScale(12), GuiScale(288), w - GuiScale(24),
               h - GuiScale(300), TRUE);
}

void SysMgmtPage_DrawItem(const DRAWITEMSTRUCT* di)
{
    StartupItem* it = (StartupItem*)(INT_PTR)di->itemData;
    BOOL selected = (di->itemState & ODS_SELECTED) != 0;
    COLORREF bg = selected ? RGB(0, 120, 215) : RGB(255, 255, 255);
    COLORREF fg;
    WCHAR txt[600];
    HBRUSH br;
    HFONT of;

    if (it && it->disabled)
        fg = selected ? RGB(255, 210, 210) : RGB(204, 0, 0);
    else
        fg = selected ? RGB(255, 255, 255) : GUI_COLOR_TEXT;

    br = CreateSolidBrush(bg);
    FillRect(di->hDC, &di->rcItem, br);
    DeleteObject(br);

    if (di->itemID != (DWORD)-1) {
        txt[0] = 0;
        SendMessageW(di->hwndItem, LB_GETTEXT, di->itemID, (LPARAM)txt);
        SetBkMode(di->hDC, TRANSPARENT);
        SetTextColor(di->hDC, fg);
        of = (HFONT)SelectObject(di->hDC, GuiFont());
        {
            RECT rc = di->rcItem;
            rc.left += 4;
            DrawTextW(di->hDC, txt, -1, &rc,
                      DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
        SelectObject(di->hDC, of);
    }
    if (di->itemState & ODS_FOCUS)
        DrawFocusRect(di->hDC, &di->rcItem);
}

void SysMgmtPage_Command(int id, int code)
{
    if (code != BN_CLICKED) return;

    switch (id) {
    case IDC_SYS_SCAN:
        StartSys(ScanStartupWorker, NULL);
        break;

    case IDC_SYS_DISABLE:
    case IDC_SYS_ENABLE: {
        int sel = (int)SendMessageW(lbxStartup, LB_GETCURSEL, 0, 0);
        StartupItem* it;
        StartupItem* op;
        BOOL enable = (id == IDC_SYS_ENABLE);
        if (sel < 0) {
            MessageBoxW(pnl, L"请先在列表中选择一个启动项。", APP_TITLE, MB_ICONINFORMATION);
            return;
        }
        it = (StartupItem*)(INT_PTR)SendMessageW(lbxStartup, LB_GETITEMDATA, sel, 0);
        if (!it) return;
        if (enable && !it->disabled) {
            MessageBoxW(pnl, L"该启动项未处于禁用状态，无需恢复。", APP_TITLE, MB_ICONINFORMATION);
            return;
        }
        if (!enable && it->disabled) {
            MessageBoxW(pnl, L"该启动项已处于禁用状态，请使用「恢复选中项」。", APP_TITLE, MB_ICONINFORMATION);
            return;
        }
        op = (StartupItem*)HeapAlloc(GetProcessHeap(), 0, sizeof(StartupItem));
        if (!op) return;
        *op = *it;
        op->kind = it->kind + (enable ? 100 : 0);
        StartSys(StartupOpWorker, op);
        break;
    }

    case IDC_SYS_DISK_CHECK:
        StartSys(DiskCheckWorker, NULL);
        break;

    case IDC_SYS_DISK_SCAN:
        StartSys(DiskScanWorker, NULL);
        break;

    case IDC_SYS_DISK_CLEAN: {
        BOOL* flag;
        BOOL recycle = (Button_GetCheck(GetDlgItem(pnl, CHK_SYS_RECYCLE)) == BST_CHECKED);
        CleanCustomEntry ce[32];
        int custom = CleanLoadCustom(ce, 32);
        WCHAR msg[900];

        if (custom > 0)
            StringCchPrintfW(msg, 900,
                L"将删除临时目录、更新缓存等可清理项（占用中的文件自动跳过），\n"
                L"并一并清理 config.ini [cleanup] 中的 %d 条自定义路径。\n"
                L"删除不可恢复，确定继续吗？", custom);
        else
            StringCchCopyW(msg, 900,
                L"将删除用户/系统临时目录与 Windows 更新缓存中的文件"
                L"（占用中的文件自动跳过）。\n确定继续吗？");
        if (MessageBoxW(pnl, msg, APP_TITLE, MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
        flag = (BOOL*)HeapAlloc(GetProcessHeap(), 0, sizeof(BOOL));
        if (!flag) return;
        *flag = recycle;
        StartSys(DiskCleanWorker, flag);
        break;
    }
    }
}
