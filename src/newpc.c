#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <strsafe.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include "util.h"
#include "config.h"
#include "gui.h"
#include "pages.h"

enum {
    CMB_NP_BROWSER = ID_NEWPC_BASE,
    IDC_NP_BK_BACKUP,
    IDC_NP_BK_RESTORE,
    IDC_NP_WIFI_LIST,
    IDC_NP_WIFI_EXPORT,
    IDC_NP_WIFI_IMPORT,
    IDC_NP_WIFI_CONNECT,
    IDC_NP_ENV_DEFAULT,
    IDC_NP_ENV_VERIFY,
    IDC_NP_ENV_VIEW,
    IDC_NP_PS_SET,
    IDC_NP_UAC_DEF,
    IDC_NP_DEFPOLICY,
    CMB_NP_MIG_DRIVE,

    IDC_NP_MIG_RUN,
    IDC_NP_MIG_RESET
};

static const WCHAR PS_REG_KEY[]  = L"SOFTWARE\\Microsoft\\PowerShell\\1\\ShellIds\\Microsoft.PowerShell";
static const WCHAR UAC_REG_KEY[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
static const WCHAR SYS_ENV_KEY[] = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment";
static const WCHAR USR_ENV_KEY[] = L"Environment";

static HWND pnl, hLog;
static HWND ghBrowser, ghEnv, ghPs, ghMigrate;
static HWND cmbBrowser;
static HWND cmbMigDrive;

static const struct {
    const WCHAR* name;
    const WCHAR* shortName;
    const WCHAR* relPath;
    const WCHAR* procName;
} BROWSERS[] = {
    { L"Google Chrome",  L"Chrome", L"Google\\Chrome\\User Data",   L"chrome.exe" },
    { L"Microsoft Edge", L"Edge",   L"Microsoft\\Edge\\User Data",  L"msedge.exe" },
};

static const WCHAR* PROFILE_FILES[] = { L"Bookmarks", L"Login Data", L"Login Data For Account" };

typedef struct {
    int  browser;
    WCHAR path[MAX_PATH];
} BkParams;

static BOOL IsProcessRunning(const WCHAR* exe)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe;
    BOOL found = FALSE;
    if (snap == INVALID_HANDLE_VALUE) return FALSE;
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (lstrcmpiW(pe.szExeFile, exe) == 0) { found = TRUE; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

static void GetUserdataPath(int browserIdx, WCHAR* buf, size_t cap)
{
    WCHAR lad[MAX_PATH];
    LoggedFolderPath(CSIDL_LOCAL_APPDATA, lad, MAX_PATH);
    StringCchPrintfW(buf, cap, L"%s\\%s", lad, BROWSERS[browserIdx].relPath);
}

static void RefreshBrowserState(void)
{
    int sel = ComboBox_GetCurSel(cmbBrowser);
    WCHAR ud[MAX_PATH], msg[600];
    DWORD attr;
    if (sel < 0) sel = 0;
    GetUserdataPath(sel, ud, MAX_PATH);
    attr = GetFileAttributesW(ud);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY))
        StringCchPrintfW(msg, 600, L"[浏览器] %s 已安装，数据目录：%s", BROWSERS[sel].name, ud);
    else
        StringCchPrintfW(msg, 600, L"[浏览器] %s 未检测到安装（未找到 %s）", BROWSERS[sel].name, ud);
    LogDirect(hLog, L"%s", msg);
}

static BOOL CopyInto(const WCHAR* srcFile, const WCHAR* destDir)
{
    WCHAR dst[MAX_PATH];
    const WCHAR* name = wcsrchr(srcFile, L'\\');
    if (!name) return FALSE;
    name++;
    CreateDirectoryW(destDir, NULL);
    StringCchPrintfW(dst, MAX_PATH, L"%s\\%s", destDir, name);
    return CopyFileW(srcFile, dst, FALSE) != 0;
}

static void BkRoot(WCHAR* out, const WCHAR* sub)
{
    WCHAR root[MAX_PATH];
    GetExeDir(out, MAX_PATH);
    StringCchPrintfW(root, MAX_PATH, L"%s\\Backup", out);
    CreateDirectoryW(root, NULL);
    StringCchPrintfW(out, MAX_PATH, L"%s\\%s", root, sub);
    CreateDirectoryW(out, NULL);
}

static void LatestBackupSub(const WCHAR* sub, const WCHAR* filter, WCHAR* out, size_t cap)
{
    WCHAR root[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    FILETIME ftBest;
    BOOL has = FALSE;

    BkRoot(root, sub);
    StringCchPrintfW(pat, MAX_PATH, L"%s\\*", root);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                fd.cFileName[0] == L'.') continue;
            if (filter && filter[0] && !wcsstr(fd.cFileName, filter)) continue;
            if (!has || CompareFileTime(&fd.ftLastWriteTime, &ftBest) > 0) {
                ftBest = fd.ftLastWriteTime;
                StringCchPrintfW(out, cap, L"%s\\%s", root, fd.cFileName);
                has = TRUE;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (!has)
        StrCopy(out, cap, root);
}

static void BkBackupWorker(void* pv)
{
    BkParams* p = (BkParams*)pv;
    WCHAR ud[MAX_PATH], browserDir[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int files = 0, profiles = 0;

    GetUserdataPath(p->browser, ud, MAX_PATH);
    PostLog(L"—— 备份 %s 收藏夹与密码（%s）——", BROWSERS[p->browser].name, ud);

    StringCchPrintfW(browserDir, MAX_PATH, L"%s\\%s", p->path, BROWSERS[p->browser].shortName);
    CreateDirectoryW(p->path, NULL);
    CreateDirectoryW(browserDir, NULL);

    {
        WCHAR src[MAX_PATH];
        StringCchPrintfW(src, MAX_PATH, L"%s\\Local State", ud);
        if (CopyInto(src, browserDir)) {
            files++;
            PostLog(L"√ Local State（密码解密密钥）");
        } else {
            PostLog(L"× Local State 复制失败（%lu）——密码将无法还原！", GetLastError());
        }
    }

    StringCchPrintfW(pat, MAX_PATH, L"%s\\*", ud);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            WCHAR profSrc[MAX_PATH], profDst[MAX_PATH];
            int copied = 0, fi;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            StringCchPrintfW(profSrc, MAX_PATH, L"%s\\%s", ud, fd.cFileName);
            StringCchPrintfW(profDst, MAX_PATH, L"%s\\%s", browserDir, fd.cFileName);
            for (fi = 0; fi < (int)(sizeof(PROFILE_FILES) / sizeof(PROFILE_FILES[0])); fi++) {
                WCHAR src[MAX_PATH];
                StringCchPrintfW(src, MAX_PATH, L"%s\\%s", profSrc, PROFILE_FILES[fi]);
                if (GetFileAttributesW(src) != INVALID_FILE_ATTRIBUTES) {
                    if (CopyInto(src, profDst)) {
                        files++;
                        copied++;
                        PostLog(L"√ %s\\%s", fd.cFileName, PROFILE_FILES[fi]);
                    } else {
                        PostLog(L"× %s\\%s 复制失败（%lu）", fd.cFileName, PROFILE_FILES[fi], GetLastError());
                    }
                }
            }
            if (copied) profiles++;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    } else {
        PostLog(L"× 无法枚举数据目录（%lu）", GetLastError());
    }

    if (profiles == 0)
        PostLog(L"× 未找到包含收藏夹/密码的配置文件。");
    else
        PostLog(L"√ 备份完成：%d 个配置目录、%d 个文件，保存于：%s", profiles, files, p->path);
    if (profiles > 0) {
        WCHAR body[600];
        StringCchPrintfW(body, 600, L"备份目录：%s\r\n备份内容：%d 个配置目录、%d 个文件",
                         p->path, profiles, files);
        DeviceAppend(L"浏览器收藏夹与密码备份", body, NULL, 0);
    }
    PostDone(profiles > 0, profiles > 0 ? L"浏览器数据备份完成" : L"备份失败");
    HeapFree(GetProcessHeap(), 0, p);
}

static void BkRestoreWorker(void* pv)
{
    BkParams* p = (BkParams*)pv;
    WCHAR ud[MAX_PATH], browserDir[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int files = 0, fails = 0;
    BOOL haveKey;

    GetUserdataPath(p->browser, ud, MAX_PATH);
    StringCchPrintfW(browserDir, MAX_PATH, L"%s\\%s", p->path, BROWSERS[p->browser].shortName);
    PostLog(L"—— 从备份还原 %s 数据（来源：%s）——", BROWSERS[p->browser].name, browserDir);

    {
        WCHAR src[MAX_PATH];
        StringCchPrintfW(src, MAX_PATH, L"%s\\Local State", browserDir);
        if (CopyInto(src, ud)) {
            files++;
            PostLog(L"√ Local State");
        } else {
            fails++;
            PostLog(L"× Local State 复制失败（%lu）", GetLastError());
        }
        haveKey = (GetFileAttributesW(src) != INVALID_FILE_ATTRIBUTES);
        if (!haveKey)
            PostLog(L"● 备份中缺少 Local State：只还原收藏夹等数据，不动密码文件（Login Data）。");
    }

    StringCchPrintfW(pat, MAX_PATH, L"%s\\*", browserDir);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            WCHAR profSrc[MAX_PATH], profDst[MAX_PATH], fpat[MAX_PATH];
            WIN32_FIND_DATAW ffd;
            HANDLE fh;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            StringCchPrintfW(profSrc, MAX_PATH, L"%s\\%s", browserDir, fd.cFileName);
            StringCchPrintfW(profDst, MAX_PATH, L"%s\\%s", ud, fd.cFileName);
            CreateDirectoryW(profDst, NULL);
            StringCchPrintfW(fpat, MAX_PATH, L"%s\\*", profSrc);
            fh = FindFirstFileW(fpat, &ffd);
            if (fh != INVALID_HANDLE_VALUE) {
                do {
                    WCHAR src[MAX_PATH];
                    if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    if (!haveKey && wcsstr(ffd.cFileName, L"Login Data")) continue;
                    StringCchPrintfW(src, MAX_PATH, L"%s\\%s", profSrc, ffd.cFileName);
                    if (CopyInto(src, profDst)) {
                        files++;
                        PostLog(L"√ %s\\%s", fd.cFileName, ffd.cFileName);
                    } else {
                        fails++;
                        PostLog(L"× %s\\%s 失败（%lu）——文件可能被占用，请确认浏览器已退出",
                                fd.cFileName, ffd.cFileName, GetLastError());
                    }
                } while (FindNextFileW(fh, &ffd));
                FindClose(fh);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    } else {
        fails++;
        PostLog(L"× 备份目录结构不符（未找到 %s）", browserDir);
    }

    PostLog(L"还原结束：共 %d 个文件，%d 个失败。", files, fails);
    PostDone(fails == 0, fails ? L"还原存在失败项" : L"浏览器数据还原完成");
    HeapFree(GetProcessHeap(), 0, p);
}

static int WifiParseProfiles(const WCHAR* out, WCHAR names[][64], int max)
{
    int n = 0;
    const WCHAR* line = out;

    if (!out) return 0;
    while (*line && n < max) {
        const WCHAR* nl = wcschr(line, L'\n');
        size_t len = nl ? (size_t)(nl - line) : wcslen(line);
        WCHAR buf[512];
        const WCHAR* colon;
        size_t e;

        if (len >= 512) len = 511;
        memcpy(buf, line, len * sizeof(WCHAR));
        buf[len] = 0;
        if (len && buf[len - 1] == L'\r') buf[len - 1] = 0;

        if (wcsstr(buf, L"所有用户配置文件") || wcsstr(buf, L"All User Profile")) {
            colon = wcsrchr(buf, L':');
            if (colon) {
                colon++;
                while (*colon == L' ' || *colon == L'\t') colon++;
                e = wcslen(colon);
                while (e > 0 && (colon[e-1] == L' ' || colon[e-1] == L'\t')) e--;
                if (e > 0 && e < 64) {
                    memcpy(names[n], colon, e * sizeof(WCHAR));
                    names[n][e] = 0;
                    n++;
                }
            }
        }
        line = nl ? nl + 1 : (line + wcslen(line));
    }
    return n;
}

static void WifiExtractPassword(const WCHAR* out, WCHAR* pwd, size_t cap)
{
    const WCHAR* line = out;

    pwd[0] = 0;
    while (line && *line) {
        const WCHAR* nl = wcschr(line, L'\n');
        size_t len = nl ? (size_t)(nl - line) : wcslen(line);
        WCHAR buf[512];

        if (len >= 512) len = 511;
        memcpy(buf, line, len * sizeof(WCHAR));
        buf[len] = 0;
        if (len && buf[len - 1] == L'\r') buf[len - 1] = 0;

        if (wcsstr(buf, L"关键内容") || wcsstr(buf, L"Key Content")) {
            const WCHAR* colon = wcsrchr(buf, L':');
            size_t e;
            if (colon) {
                colon++;
                while (*colon == L' ' || *colon == L'\t') colon++;
                e = wcslen(colon);
                while (e > 0 && (colon[e-1] == L' ' || colon[e-1] == L'\t')) e--;
                if (e >= cap) e = cap - 1;
                memcpy(pwd, colon, e * sizeof(WCHAR));
                pwd[e] = 0;
                return;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
}

static int WifiEnumSaved(WCHAR names[][64], int max)
{
    WCHAR* out = NULL;
    int n = 0;

    if (RunCommandAsUserTimeout(L"netsh wlan show profiles", 120000, &out) == 0 && out)
        n = WifiParseProfiles(out, names, max);
    if (out) HeapFree(GetProcessHeap(), 0, out);
    return n;
}

static void WifiCurrentSsid(const WCHAR* out, WCHAR* ssid, size_t cap)
{
    const WCHAR* line = out;

    ssid[0] = 0;
    while (line && *line) {
        const WCHAR* nl = wcschr(line, L'\n');
        size_t len = nl ? (size_t)(nl - line) : wcslen(line);
        WCHAR buf[512];
        const WCHAR* p;
        const WCHAR* colon;
        size_t e;

        if (len >= 512) len = 511;
        memcpy(buf, line, len * sizeof(WCHAR));
        buf[len] = 0;
        if (len && buf[len - 1] == L'\r') buf[len - 1] = 0;

        p = buf;
        while (*p == L' ' || *p == L'\t') p++;
        if (wcsncmp(p, L"SSID", 4) == 0 && p[4] != L'B') {
            colon = wcsrchr(p, L':');
            if (colon) {
                colon++;
                while (*colon == L' ' || *colon == L'\t') colon++;
                e = wcslen(colon);
                while (e > 0 && (colon[e-1] == L' ' || colon[e-1] == L'\t')) e--;
                if (e > 0) {
                    if (e >= cap) e = cap - 1;
                    memcpy(ssid, colon, e * sizeof(WCHAR));
                    ssid[e] = 0;
                    return;
                }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
}

static void WifiListWorker(void* pv)
{
    WCHAR names[32][64];
    int n, i, got = 0;
    WCHAR* out = NULL;
    DWORD rc;

    (void)pv;
    PostLog(L"—— 已保存 WiFi 及密码（按登录用户口径枚举）——");
    rc = RunCommandAsUserTimeout(L"netsh wlan show profiles", 120000, &out);
    if (rc != 0 || !out) {
        PostLog(L"× 无法查询 WLAN 配置（%lu）——无无线网卡或 WLAN 服务未运行。", rc);
        PostDone(FALSE, L"WiFi 查询失败");
        if (out) HeapFree(GetProcessHeap(), 0, out);
        return;
    }
    n = WifiParseProfiles(out, names, 32);
    HeapFree(GetProcessHeap(), 0, out);
    if (n == 0) {
        PostLog(L"● 本机没有已保存的 WiFi 配置。");
        PostDone(TRUE, L"无已保存 WiFi");
        return;
    }
    for (i = 0; i < n; i++) {
        WCHAR cmd[512], pwd[256], *pout = NULL;

        StringCchPrintfW(cmd, 512, L"netsh wlan show profile name=\"%s\" key=clear", names[i]);
        rc = RunCommandAsUser(cmd, &pout);
        if (rc == 0 && pout) {
            WifiExtractPassword(pout, pwd, 256);
            PostLog(L"√ %s : %s", names[i], pwd[0] ? pwd : L"（开放网络/无密码）");
            got++;
        } else {
            PostLog(L"× %s : 密码查询失败（%lu）——可能不是本人登录账户的配置文件，或系统策略禁止显示密钥。",
                    names[i], rc);
        }
        if (pout) HeapFree(GetProcessHeap(), 0, pout);
    }
    PostLog(L"共 %d 个 WiFi。", got);
    PostDone(TRUE, L"WiFi 及密码查询完成");
}

static void WifiExportWorker(void* pv)
{
    WCHAR desktop[MAX_PATH], dir[MAX_PATH], cmd[1200], *pout = NULL;
    WCHAR host[64];
    DWORD hn = 64, rc;
    SYSTEMTIME st;
    WCHAR names[32][64];
    int n, i, ok = 0;

    (void)pv;
    GetExeDir(desktop, MAX_PATH);
    host[0] = 0;
    GetComputerNameExW(ComputerNamePhysicalDnsHostname, host, &hn);
    GetLocalTime(&st);
    BkRoot(desktop, L"WiFi");
    StringCchPrintfW(dir, MAX_PATH, L"%s\\%s_%04u%02u%02u_%02u%02u%02u",
                     desktop, host, st.wYear, st.wMonth, st.wDay,
                     st.wHour, st.wMinute, st.wSecond);

    n = WifiEnumSaved(names, 32);
    if (n <= 0) {
        PostLog(L"● 本机没有已保存的 WiFi 配置可导出。");
        PostDone(FALSE, L"无可导出的 WiFi");
        return;
    }
    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        WCHAR sys[512];
        SysErrText(GetLastError(), sys, 512);
        PostLog(L"× 无法创建导出目录：%s（%s）", dir, sys);
        PostDone(FALSE, L"WiFi 导出失败");
        return;
    }
    PostLog(L"—— 导出 WiFi 配置（含明文密码）到：%s ——", dir);
    for (i = 0; i < n; i++) {
        if (!CmdSafeStr(names[i])) {
            PostLog(L"× 跳过含特殊字符的 WiFi 名（命令行不安全）：%s", names[i]);
            continue;
        }
        StringCchPrintfW(cmd, 1200,
            L"netsh wlan export profile name=\"%s\" key=clear folder=\"%s\"",
            names[i], dir);
        rc = RunCommandAsUser(cmd, &pout);
        if (pout && pout[0]) PostLogRaw(pout);
        if (pout) HeapFree(GetProcessHeap(), 0, pout);
        pout = NULL;
        if (rc == 0) {
            ok++;
        } else {
            PostLog(L"× 导出失败（%lu）：%s——可能不是本人登录账户的配置文件。", rc, names[i]);
        }
    }
    PostLog(L"√ 完成：%d/%d 导出到 %s", ok, n, dir);
    {
        WCHAR body[1500];
        int k;
        StringCchPrintfW(body, 1500, L"导出目录：%s\r\n导出 %d/%d 个配置：\r\n", dir, ok, n);
        for (k = 0; k < n && lstrlenW(body) < 1200; k++) {
            WCHAR one[80];
            StringCchPrintfW(one, 80, L"· %s\r\n", names[k]);
            StringCchCatW(body, 1500, one);
        }
        DeviceAppend(L"WiFi 配置导出（XML 含明文密码）", body, NULL, 0);
    }
    PostDone(ok == n, ok == n ? L"WiFi 配置导出完成" : L"部分导出失败");
}

static void WifiImportWorker(void* pv)
{
    WCHAR* folder = (WCHAR*)pv;
    WCHAR pat[MAX_PATH], full[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int total = 0, ok = 0;

    StringCchPrintfW(pat, MAX_PATH, L"%s\\*.xml", folder);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        PostLog(L"× 该目录下没有 WiFi 配置文件（*.xml）：%s", folder);
        PostDone(FALSE, L"导入失败");
        HeapFree(GetProcessHeap(), 0, folder);
        return;
    }
    PostLog(L"—— 从 %s 导入 WiFi 配置 ——", folder);
    do {
        WCHAR cmd[1200], *pout = NULL;
        DWORD rc;

        StringCchPrintfW(full, MAX_PATH, L"%s\\%s", folder, fd.cFileName);
        StringCchPrintfW(cmd, 1200, L"netsh wlan add profile filename=\"%s\" user=all", full);
        rc = RunCommand(cmd, &pout);
        if (pout && pout[0]) PostLogRaw(pout);
        if (pout) HeapFree(GetProcessHeap(), 0, pout);
        total++;
        if (rc == 0) ok++;
        else         PostLog(L"× 导入失败（%lu）：%s", rc, fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    PostLog(L"—— 导入结束：%d/%d 成功（对所有用户生效）——", ok, total);
    PostDone(total > 0 && ok == total, ok == total ? L"WiFi 配置导入完成" : L"部分导入失败");
    HeapFree(GetProcessHeap(), 0, folder);
}

static void WifiXmlEscape(const WCHAR* src, WCHAR* dst, size_t cap)
{
    size_t di = 0;

    for (; *src && di + 7 < cap; src++) {
        const WCHAR* rep = NULL;
        if      (*src == L'&')  rep = L"&amp;";
        else if (*src == L'<')  rep = L"&lt;";
        else if (*src == L'>')  rep = L"&gt;";
        else if (*src == L'\"') rep = L"&quot;";
        else if (*src == L'\'') rep = L"&apos;";
        if (rep) {
            size_t rl = wcslen(rep);
            if (di + rl >= cap) break;
            memcpy(dst + di, rep, rl * sizeof(WCHAR));
            di += rl;
        } else {
            dst[di++] = *src;
        }
    }
    dst[di] = 0;
}

static void WifiConnectDefaultWorker(void* pv)
{
    AppConfig cfg;
    WCHAR xml[MAX_PATH], temp[MAX_PATH], cmd[1200], *out = NULL;
    WCHAR curSsid[64];
    DWORD rc, written;
    HANDLE fh;

    (void)pv;
    ConfigLoad(&cfg);
    if (StrEmpty(cfg.wifiSsid)) {
        PostLog(L"× config.ini [wifi] 未配置默认 WiFi（ssid/password）。");
        PostDone(FALSE, L"未配置默认 WiFi");
        return;
    }
    PostLog(L"—— 连接默认 WiFi：%s ——", cfg.wifiSsid);

    rc = RunCommand(L"netsh wlan show interfaces", &out);
    if (rc != 0 || !out) {
        PostLog(L"× 无法查询 WLAN 状态（%lu）——无无线网卡或 WLAN 服务未运行。", rc);
        PostDone(FALSE, L"WLAN 不可用");
        if (out) HeapFree(GetProcessHeap(), 0, out);
        return;
    }
    WifiCurrentSsid(out, curSsid, 64);
    HeapFree(GetProcessHeap(), 0, out);
    if (curSsid[0]) {
        PostLog(L"● 当前已连接 WiFi：%s，无需连接默认 WiFi。", curSsid);
        PostDone(TRUE, L"已连接 WiFi");
        return;
    }

    if (!LoggedTempPath(temp, MAX_PATH) || !temp[0])
        GetTempPathW(MAX_PATH, temp);
    StringCchPrintfW(xml, MAX_PATH, L"%s\\WinOpsDefaultWifi.xml", temp);
    {
        WCHAR escSsid[128], escPass[128], wxml[2048];
        char* utf8;
        int cp;

        WifiXmlEscape(cfg.wifiSsid, escSsid, 128);
        WifiXmlEscape(cfg.wifiPass, escPass, 128);
        StringCchPrintfW(wxml, 2048,
            L"<?xml version=\"1.0\"?>\r\n"
            L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">\r\n"
            L"  <name>%s</name>\r\n"
            L"  <SSIDConfig><SSID><name>%s</name></SSID></SSIDConfig>\r\n"
            L"  <connectionType>ESS</connectionType>\r\n"
            L"  <connectionMode>auto</connectionMode>\r\n"
            L"  <MSM><security>\r\n"
            L"    <authEncryption><authentication>WPA2PSK</authentication>"
            L"<encryption>AES</encryption><useOneX>false</useOneX></authEncryption>\r\n"
            L"    <sharedKey><keyType>passPhrase</keyType><protected>false</protected>"
            L"<keyMaterial>%s</keyMaterial></sharedKey>\r\n"
            L"  </security></MSM>\r\n"
            L"</WLANProfile>\r\n",
            escSsid, escSsid, escPass);
        cp = WideCharToMultiByte(CP_UTF8, 0, wxml, -1, NULL, 0, NULL, NULL);
        if (cp <= 0) {
            PostLog(L"× 配置 XML 编码失败。");
            PostDone(FALSE, L"连接失败");
            return;
        }
        utf8 = (char*)HeapAlloc(GetProcessHeap(), 0, (size_t)cp);
        if (!utf8) { PostDone(FALSE, L"内存不足"); return; }
        WideCharToMultiByte(CP_UTF8, 0, wxml, -1, utf8, cp, NULL, NULL);

        fh = CreateFileW(xml, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, NULL);
        if (fh == INVALID_HANDLE_VALUE) {
            PostLog(L"× 无法写临时配置文件（%lu）。", GetLastError());
            PostDone(FALSE, L"连接失败");
            HeapFree(GetProcessHeap(), 0, utf8);
            return;
        }
        WriteFile(fh, utf8, cp - 1, &written, NULL);
        CloseHandle(fh);
        HeapFree(GetProcessHeap(), 0, utf8);
    }

    if (!CmdSafeStr(cfg.wifiSsid)) {
        PostLog(L"× config.ini [wifi] ssid 含命令行特殊字符，拒绝连接：%s", cfg.wifiSsid);
        PostDone(FALSE, L"连接默认 WiFi 失败");
        HeapFree(GetProcessHeap(), 0, xml);
        return;
    }
    StringCchPrintfW(cmd, 1200, L"netsh wlan add profile filename=\"%s\" user=all", xml);
    RunCmdLog(cmd);
    StringCchPrintfW(cmd, 1200, L"netsh wlan connect name=\"%s\"", cfg.wifiSsid);
    RunCmdLog(cmd);
    DeleteFileW(xml);

    Sleep(4000);
    rc = RunCommand(L"netsh wlan show interfaces", &out);
    if (rc == 0 && out) {
        WifiCurrentSsid(out, curSsid, 64);
        HeapFree(GetProcessHeap(), 0, out);
    } else {
        curSsid[0] = 0;
        if (out) HeapFree(GetProcessHeap(), 0, out);
    }
    if (curSsid[0] && lstrcmpiW(curSsid, cfg.wifiSsid) == 0) {
        PostLog(L"√ 已连接到默认 WiFi：%s。", cfg.wifiSsid);
        PostDone(TRUE, L"已连接默认 WiFi");
    } else {
        PostLog(L"× 未能连接到 %s——请检查密码是否正确、信号是否在范围内。", cfg.wifiSsid);
        PostDone(FALSE, L"连接默认 WiFi 失败");
    }
}

static void EnvBroadcast(void)
{
    DWORD_PTR res = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        (LPARAM)L"Environment", SMTO_ABORTIFHUNG, 3000, &res);
}

#define PATH_BUF_LEN 16384

static BOOL PathReadSystem(WCHAR* cur, size_t cap, DWORD* type)
{
    HKEY k;
    DWORD sz = (DWORD)(cap * sizeof(WCHAR));
    BOOL ok;

    cur[0] = 0;
    *type = REG_EXPAND_SZ;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SYS_ENV_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
        return FALSE;
    ok = RegQueryValueExW(k, L"Path", NULL, type, (BYTE*)cur, &sz) == ERROR_SUCCESS;
    RegCloseKey(k);
    if (!ok) { cur[0] = 0; *type = REG_EXPAND_SZ; }
    if (*type != REG_EXPAND_SZ) *type = REG_SZ;
    return ok;
}

static int PathDedup(WCHAR* cur, WCHAR* removed, size_t removedCap)
{
    WCHAR src[PATH_BUF_LEN];
    WCHAR out[PATH_BUF_LEN];
    size_t outLen = 0, rmLen = 0;
    const WCHAR* seg;
    int dropped = 0;

    if (removed && removedCap) removed[0] = 0;
    StrCopy(src, PATH_BUF_LEN, cur);
    out[0] = 0;
    seg = src;
    while (*seg) {
        const WCHAR* sc = wcschr(seg, L';');
        size_t sl = sc ? (size_t)(sc - seg) : wcslen(seg);
        if (sl) {
            const WCHAR* chk = out;
            BOOL dup = FALSE;
            while (*chk) {
                const WCHAR* cc = wcschr(chk, L';');
                size_t cl = cc ? (size_t)(cc - chk) : wcslen(chk);
                if (cl == sl && _wcsnicmp(chk, seg, sl) == 0) { dup = TRUE; break; }
                chk = cc ? cc + 1 : chk + cl;
            }
            if (dup) {
                dropped++;
                if (removed && removedCap > rmLen + sl + 6) {
                    size_t i;
                    if (rmLen) removed[rmLen++] = L'\n';
                    removed[rmLen++] = L' ';
                    removed[rmLen++] = L'-';
                    removed[rmLen++] = L' ';
                    for (i = 0; i < sl; i++) removed[rmLen++] = seg[i];
                    removed[rmLen] = 0;
                }
            } else if (outLen + sl + 2 < PATH_BUF_LEN) {
                if (outLen) out[outLen++] = L';';
                memcpy(out + outLen, seg, sl * sizeof(WCHAR));
                outLen += sl;
                out[outLen] = 0;
            }
        }
        if (!sc) break;
        seg = sc + 1;
    }
    StrCopy(cur, PATH_BUF_LEN, out);
    return dropped;
}

static BOOL PathWriteBackup(const WCHAR* value, DWORD type)
{
    WCHAR dir[MAX_PATH], file[MAX_PATH];
    WCHAR* buf;
    size_t len = wcslen(value), cap, o = 0;
    SYSTEMTIME st;
    HANDLE h;
    DWORD written = 0;
    BOOL ok;
    int i;

    BkRoot(dir, L"Path");
    GetLocalTime(&st);
    StringCchPrintfW(file, MAX_PATH, L"%s\\Path-%04u%02u%02u-%02u%02u%02u.reg",
                     dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;

    cap = 2048 + len * 6;
    buf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, cap * sizeof(WCHAR));
    if (!buf) { CloseHandle(h); DeleteFileW(file); return FALSE; }
    o += (size_t)StringCchPrintfW(buf + o, cap - o,
            L"\xFEFFWindows Registry Editor Version 5.00\r\n\r\n"
            L"[HKEY_LOCAL_MACHINE\\%s]\r\n\"Path\"=", SYS_ENV_KEY);
    if (type == REG_SZ) {
        buf[o++] = L'"';
        for (i = 0; value[i]; i++) {
            if (value[i] == L'\\' || value[i] == L'"') buf[o++] = L'\\';
            buf[o++] = value[i];
        }
        buf[o++] = L'"';
    } else {
        int n = 0;
        o += (size_t)StringCchPrintfW(buf + o, cap - o, L"hex(2):");
        for (i = 0; i <= (int)len; i++) {
            unsigned c = (unsigned)value[i];
            o += (size_t)StringCchPrintfW(buf + o, cap - o, L"%02x,%02x,", c & 0xFF, (c >> 8) & 0xFF);
            if (++n % 12 == 0 && i < (int)len)
                o += (size_t)StringCchPrintfW(buf + o, cap - o, L"\\\r\n  ");
        }
        o--;                       
    }
    buf[o++] = L'\r';
    buf[o++] = L'\n';

    ok = WriteFile(h, buf, (DWORD)(o * sizeof(WCHAR)), &written, NULL) &&
         written == (DWORD)(o * sizeof(WCHAR));
    CloseHandle(h);
    HeapFree(GetProcessHeap(), 0, buf);
    if (ok)
        PostLog(L"● 原 Path 已备份到：%s（双击导入即可回滚）", file);
    else
        DeleteFileW(file);
    return ok;
}

static void AppendPathEntries(const WCHAR* list, BOOL cleanup)
{
    HKEY k;
    WCHAR cur[PATH_BUF_LEN];
    WCHAR* orig = NULL;
    DWORD type = REG_EXPAND_SZ, sz = sizeof(cur), rcq;
    const WCHAR* q = list;
    int added = 0, dedup = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SYS_ENV_KEY,
            0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k) != ERROR_SUCCESS) {
        PostLog(L"× 无法打开系统环境变量注册表键（%lu）", GetLastError());
        return;
    }
    cur[0] = 0;
    rcq = RegQueryValueExW(k, L"Path", NULL, &type, (BYTE*)cur, &sz);
    if (rcq == ERROR_FILE_NOT_FOUND) {
        cur[0] = 0;
        type = REG_EXPAND_SZ;
    } else if (rcq != ERROR_SUCCESS) {
        PostLog(L"× 无法读取当前系统 Path（%lu），已中止，未做任何修改。", rcq);
        RegCloseKey(k);
        return;
    }
    if (type != REG_EXPAND_SZ) type = REG_SZ;
    orig = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (wcslen(cur) + 1) * sizeof(WCHAR));
    if (orig) StringCchCopyW(orig, wcslen(cur) + 1, cur);

    if (cleanup) {
        dedup = PathDedup(cur, NULL, 0);
        if (dedup > 0)
            PostLog(L"√ 已清理 Path 中 %d 个末尾重复条目（保留首次出现）。", dedup);
        else
            PostLog(L"● Path 未发现重复条目，无需清理。");
    }

    while (*q) {
        WCHAR entry[512];
        const WCHAR* bar = wcschr(q, L'|');
        size_t n = bar ? (size_t)(bar - q) : wcslen(q);

        if (n && n < 512) {
            const WCHAR* seg = cur;
            BOOL exists = FALSE;

            memcpy(entry, q, n * sizeof(WCHAR));
            entry[n] = 0;

            while (*seg) {
                const WCHAR* sc = wcschr(seg, L';');
                size_t sl = sc ? (size_t)(sc - seg) : wcslen(seg);
                if (sl == n && _wcsnicmp(seg, entry, n) == 0) { exists = TRUE; break; }
                seg = sc ? sc + 1 : seg + sl;
            }

            if (exists) {
                PostLog(L"● Path 已包含 %s，跳过", entry);
            } else {
                size_t len = wcslen(cur);
                if (len + n + 2 < PATH_BUF_LEN) {
                    if (len) cur[len++] = L';';
                    memcpy(cur + len, entry, (n + 1) * sizeof(WCHAR));
                    PostLog(L"√ Path 追加：%s", entry);
                    added++;
                } else {
                    PostLog(L"× Path 过长（%lu 字符），无法追加：%s", (unsigned long)len, entry);
                }
            }
        }
        if (!bar) break;
        q = bar + 1;
    }

    if ((added || dedup) && orig && PathWriteBackup(orig, type)) {
        if (RegSetValueExW(k, L"Path", 0, type, (const BYTE*)cur,
                          (DWORD)((wcslen(cur) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS)
            PostLog(L"× Path 写回失败（%lu），原值未变。", GetLastError());
    } else if (added || dedup) {
        PostLog(L"× Path 备份失败，已放弃写回，原值未变。");
    }
    if (orig) HeapFree(GetProcessHeap(), 0, orig);
    RegCloseKey(k);
}

typedef struct {
    BOOL cleanup;
} EnvParams;

static void EnvDefaultWorker(void* pv)
{
    EnvParams* ep = (EnvParams*)pv;
    BOOL cleanup = ep ? ep->cleanup : FALSE;
    WCHAR* buf;
    WCHAR* p;
    WCHAR ini[MAX_PATH];
    HKEY k = NULL;
    int setVars = 0, pathOps = 0, fails = 0;

    PostLog(L"—— 应用公司默认系统环境变量（config.ini [env]）——");
    GetConfigPath(ini, MAX_PATH);
    buf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 32768 * sizeof(WCHAR));
    if (!buf) {
        PostDone(FALSE, L"内存不足");
        if (ep) HeapFree(GetProcessHeap(), 0, ep);
        return;
    }
    GetPrivateProfileSectionW(L"env", buf, 32768, ini);

    if (!buf[0]) {
        PostLog(L"× config.ini 中没有 [env] 配置节，请先由 IT 管理员配置。");
        PostDone(FALSE, L"无默认配置可应用");
        HeapFree(GetProcessHeap(), 0, buf);
        if (ep) HeapFree(GetProcessHeap(), 0, ep);
        return;
    }

    for (p = buf; *p; p += wcslen(p) + 1) {
        WCHAR* eq = wcschr(p, L'=');
        if (!eq || eq == p) continue;
        *eq = 0;

        if (lstrcmpiW(p, L"pathAppend") == 0) {
            AppendPathEntries(eq + 1, cleanup);
            pathOps++;
            continue;
        }

        if (lstrcmpiW(p, L"whereCheck") == 0)
            continue;

        {
            DWORD type = wcschr(eq + 1, L'%') ? REG_EXPAND_SZ : REG_SZ;
            if (!k &&
                RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                    L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment",
                    0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) {
                PostLog(L"× 无法打开系统环境变量注册表键（%lu）", GetLastError());
                break;
            }
            if (RegSetValueExW(k, p, 0, type, (const BYTE*)(eq + 1),
                              (DWORD)((wcslen(eq + 1) + 1) * sizeof(WCHAR))) == ERROR_SUCCESS) {
                PostLog(L"√ %s = %s", p, eq + 1);
                setVars++;
            } else {
                PostLog(L"× %s 写入失败（%lu）", p, GetLastError());
                fails++;
            }
        }
    }
    if (k) RegCloseKey(k);
    EnvBroadcast();
    PostLog(L"应用完成：设置 %d 个变量，Path 追加 %d 次%s。", setVars, pathOps,
            fails ? L"，失败项见上方" : L"");
    PostDone(fails == 0, fails ? L"部分环境变量未写入" : L"默认环境变量已应用");
    HeapFree(GetProcessHeap(), 0, buf);
    if (ep) HeapFree(GetProcessHeap(), 0, ep);
}

typedef struct {
    WCHAR name[64];
    WCHAR value[1024];
} EnvVar;

static int BuildEnvTable(EnvVar* vars, int maxVars)
{
    int n = 0;
    int s;

    for (s = 0; s < 2; s++) {
        HKEY k;
        DWORD vi = 0;
        if (s == 0) {
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SYS_ENV_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS)
                continue;
        } else {
            if (!LoggedHKOpen(USR_ENV_KEY, KEY_READ, &k))
                continue;
        }
        for (;;) {
            WCHAR name[64], data[4096];
            DWORD nameLen = 64, dataLen = sizeof(data), type = 0;
            int i, hit = -1;
            if (n >= maxVars) break;
            if (RegEnumValueW(k, vi++, name, &nameLen, NULL, &type, (BYTE*)data, &dataLen) != ERROR_SUCCESS)
                break;
            if ((type != REG_SZ && type != REG_EXPAND_SZ) || !name[0]) continue;
            for (i = 0; i < n; i++)
                if (lstrcmpiW(vars[i].name, name) == 0) { hit = i; break; }
            if (hit >= 0) {
                StrCopy(vars[hit].value, 1024, data);
            } else {
                StrCopy(vars[n].name, 64, name);
                StrCopy(vars[n].value, 1024, data);
                n++;
            }
        }
        RegCloseKey(k);
    }
    return n;
}

static const WCHAR* TableLookup(const EnvVar* vars, int n, const WCHAR* name)
{
    int i;
    for (i = 0; i < n; i++)
        if (lstrcmpiW(vars[i].name, name) == 0) return vars[i].value;
    return NULL;
}

static void ExpandWithTable(const WCHAR* src, WCHAR* dst, size_t cap, const EnvVar* vars, int n)
{
    size_t di = 0;
    const WCHAR* p = src;

    dst[0] = 0;
    while (*p && di < cap - 1) {
        if (*p == L'%') {
            const WCHAR* close = wcschr(p + 1, L'%');
            if (close && close > p + 1) {
                WCHAR name[64];
                size_t nl = (size_t)(close - p - 1);
                const WCHAR* val;
                if (nl < 64) {
                    memcpy(name, p + 1, nl * sizeof(WCHAR));
                    name[nl] = 0;
                    val = TableLookup(vars, n, name);
                    if (val) {
                        size_t vl = wcslen(val);
                        if (vl >= cap - di) vl = cap - di - 1;
                        memcpy(dst + di, val, vl * sizeof(WCHAR));
                        di += vl;
                        p = close + 1;
                        continue;
                    }
                }
            }
        }
        dst[di++] = *p++;
    }
    dst[di] = 0;
}

static BOOL ReadRawPath(int scope, WCHAR* buf, size_t cap)
{
    HKEY k;
    DWORD sz = (DWORD)(cap * sizeof(WCHAR)), type = 0;
    BOOL ok = FALSE;
    buf[0] = 0;
    if (scope == 0) {
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SYS_ENV_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS)
            return FALSE;
    } else {
        if (!LoggedHKOpen(USR_ENV_KEY, KEY_READ, &k))
            return FALSE;
    }
    if (RegQueryValueExW(k, L"Path", NULL, &type, (BYTE*)buf, &sz) == ERROR_SUCCESS && buf[0])
        ok = TRUE;
    RegCloseKey(k);
    return ok;
}

static int WhereSearchOne(const EnvVar* vars, int nVars, const WCHAR* name,
                          WCHAR (*hits)[MAX_PATH], int maxHits)
{
    WCHAR sysPath[4096], usrPath[2048], full[6144], exPan[6144];
    const WCHAR* exts[5];
    int nExt = 0, found = 0;
    const WCHAR* seg;
    WCHAR extBuf[256];
    const WCHAR* pathExt;
    BOOL hasDot = wcschr(name, L'.') != NULL;

    if (!ReadRawPath(0, sysPath, 4096)) sysPath[0] = 0;
    if (!ReadRawPath(1, usrPath, 2048)) usrPath[0] = 0;
    StringCchPrintfW(full, 6144, L"%s%s%s", sysPath, (sysPath[0] && usrPath[0]) ? L";" : L"", usrPath);
    ExpandWithTable(full, exPan, 6144, vars, nVars);

    pathExt = TableLookup(vars, nVars, L"PATHEXT");
    if (!pathExt) pathExt = L".COM;.EXE;.BAT;.CMD";
    ExpandWithTable(pathExt, extBuf, 256, vars, nVars);
    {
        const WCHAR* q = extBuf;
        while (*q && nExt < 4) {
            const WCHAR* sc = wcschr(q, L';');
            size_t l = sc ? (size_t)(sc - q) : wcslen(q);
            if (l && l < 16) {
                WCHAR e[16];
                memcpy(e, q, l * sizeof(WCHAR));
                e[l] = 0;
                exts[nExt] = NULL;
                {
                    WCHAR* heap = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 16 * sizeof(WCHAR));
                    if (heap) { StrCopy(heap, 16, e); exts[nExt] = heap; nExt++; }
                }
            }
            if (!sc) break;
            q = sc + 1;
        }
    }

    if (hasDot) exts[nExt++] = L"";

    seg = exPan;
    while (*seg && found < maxHits) {
        const WCHAR* sc = wcschr(seg, L';');
        size_t sl = sc ? (size_t)(sc - seg) : wcslen(seg);
        if (sl && sl < MAX_PATH - 64) {
            WCHAR dir[MAX_PATH];
            int e;
            memcpy(dir, seg, sl * sizeof(WCHAR));
            dir[sl] = 0;
            for (e = 0; e < nExt && found < maxHits; e++) {
                WCHAR cand[MAX_PATH];
                int h;
                BOOL dup = FALSE;
                StringCchPrintfW(cand, MAX_PATH, L"%s\\%s%s", dir, name, exts[e] ? exts[e] : L"");
                if (GetFileAttributesW(cand) != INVALID_FILE_ATTRIBUTES) {
                    for (h = 0; h < found; h++)            
                        if (lstrcmpiW(hits[h], cand) == 0) { dup = TRUE; break; }
                    if (!dup) {
                        StrCopy(hits[found], MAX_PATH, cand);
                        found++;
                    }
                }
            }
        }
        if (!sc) break;
        seg = sc + 1;
    }

    if (!found)
        PostLog(L"× 未找到 %s——当前环境变量配置下无此命令（检查 Path 是否包含其所在目录）。", name);

    {
        int e;
        for (e = 0; e < nExt; e++)
            if (exts[e] && exts[e][0]) HeapFree(GetProcessHeap(), 0, (void*)exts[e]);
    }
    return found;
}

static void WhereVerifyWorker(void* pv)
{
    WCHAR ini[MAX_PATH], list[512];
    EnvVar* vars;                       
    int nVars, okCount = 0, total = 0;

    (void)pv;
    PostLog(L"—— 验证变量 ——");
    GetConfigPath(ini, MAX_PATH);
    GetPrivateProfileStringW(L"env", L"whereCheck", L"java,adb,python",
                             list, 512, ini);
    if (StrEmpty(list)) {
        PostLog(L"× config.ini [env] 未配置 whereCheck（格式：whereCheck=java,adb,python）。");
        PostDone(FALSE, L"无验证项");
        return;
    }

    vars = (EnvVar*)HeapAlloc(GetProcessHeap(), 0, 150 * sizeof(EnvVar));
    if (!vars) {
        PostDone(FALSE, L"内存不足");
        return;
    }

    nVars = BuildEnvTable(vars, 150);
    {
        const WCHAR* q = list;
        while (*q) {
            const WCHAR* comma = wcschr(q, L',');
            size_t l = comma ? (size_t)(comma - q) : wcslen(q);
            WCHAR name[64];
            if (l && l < 64) {
                WCHAR hits[5][MAX_PATH];
                int nh, i;
                memcpy(name, q, l * sizeof(WCHAR));
                name[l] = 0;
                total++;
                nh = WhereSearchOne(vars, nVars, name, hits, 5);
                if (nh > 0) {
                    for (i = 0; i < nh; i++)
                        PostLog(L"%s = %s", name, hits[i]);
                    okCount++;
                } else {
                    PostLog(L"%s = 未找到（检查 Path 是否包含其所在目录）", name);
                }
            }
            if (!comma) break;
            q = comma + 1;
        }
    }
    PostLog(L"验证完成：%d/%d 项可找到。", okCount, total);
    PostDone(okCount > 0, okCount ? L"变量验证完成" : L"全部未找到");
    HeapFree(GetProcessHeap(), 0, vars);
}

static void PsSetWorker(void* pv)
{
    WCHAR* val = (WCHAR*)pv;
    HKEY k;
    PostLog(L"—— 设置 PowerShell 执行策略（LocalMachine）：%s ——", val);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, PS_REG_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) {
        PostLog(L"× 无法写入注册表（%lu）", GetLastError());
        PostDone(FALSE, L"设置失败");
        HeapFree(GetProcessHeap(), 0, val);
        return;
    }
    if (RegSetValueExW(k, L"ExecutionPolicy", 0, REG_SZ, (const BYTE*)val,
                   (DWORD)((wcslen(val) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS) {
        PostLog(L"× 写入失败（%lu）", GetLastError());
        RegCloseKey(k);
        PostDone(FALSE, L"设置失败");
        HeapFree(GetProcessHeap(), 0, val);
        return;
    }
    RegCloseKey(k);
    {
        WCHAR cur[64];
        DWORD sz = sizeof(cur);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, PS_REG_KEY, L"ExecutionPolicy",
                         RRF_RT_REG_SZ, NULL, cur, &sz) == ERROR_SUCCESS && cur[0])
            PostLog(L"√ 已设置，当前执行策略：%s。", cur);
        else
            PostLog(L"√ 已设置。");
    }
    PostDone(TRUE, L"执行策略已设置");
    HeapFree(GetProcessHeap(), 0, val);
}

typedef struct {
    DWORD consent;
    DWORD secure;
    BOOL  reset;
} UacParams;

static void UacWorker(void* pv)
{
    UacParams* p = (UacParams*)pv;
    HKEY k;
    DWORD consent = p->reset ? 5 : p->consent;
    DWORD secure  = p->reset ? 1 : p->secure;
    DWORD lua     = 1;

    PostLog(L"—— 应用 UAC 策略 ——");
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, UAC_REG_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) {
        PostLog(L"× 无法打开策略注册表键（%lu）", GetLastError());
        PostDone(FALSE, L"UAC 设置失败");
        HeapFree(GetProcessHeap(), 0, p);
        return;
    }
    if (RegSetValueExW(k, L"EnableLUA", 0, REG_DWORD, (const BYTE*)&lua, sizeof(lua)) != ERROR_SUCCESS ||
        RegSetValueExW(k, L"ConsentPromptBehaviorAdmin", 0, REG_DWORD, (const BYTE*)&consent, sizeof(consent)) != ERROR_SUCCESS ||
        RegSetValueExW(k, L"PromptOnSecureDesktop", 0, REG_DWORD, (const BYTE*)&secure, sizeof(secure)) != ERROR_SUCCESS) {
        PostLog(L"× UAC 策略写入失败（%lu），可能只写入了一部分，请检查。", GetLastError());
        RegCloseKey(k);
        PostDone(FALSE, L"UAC 设置失败");
        HeapFree(GetProcessHeap(), 0, p);
        return;
    }
    RegCloseKey(k);

    PostLog(L"√ UAC 策略已写入（提示级别 %lu，安全桌面 %lu）。", consent, secure);
    PostDone(TRUE, L"UAC 策略已更新");
    HeapFree(GetProcessHeap(), 0, p);
}

static void DefPolicySet(const WCHAR* keyPath, const WCHAR* valueName, DWORD val,
                         const WCHAR* desc, int* applied)
{
    HKEY k;
    DWORD cur = 0, sz = sizeof(cur);

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, keyPath, 0, NULL, 0,
                        KEY_SET_VALUE | KEY_QUERY_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) {
        PostLog(L"× %s：无法写入注册表键 %s（%lu）", desc, keyPath, GetLastError());
        return;
    }
    if (RegSetValueExW(k, valueName, 0, REG_DWORD, (const BYTE*)&val, sizeof(val)) != ERROR_SUCCESS) {
        PostLog(L"× %s：写入 %s 失败（%lu）", desc, valueName, GetLastError());
        RegCloseKey(k);
        return;
    }
    RegCloseKey(k);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, keyPath, valueName,
                     RRF_RT_REG_DWORD, NULL, &cur, &sz) == ERROR_SUCCESS)
        PostLog(L"√ %s：HKLM\\%s\\%s = %lu（已回读确认）", desc, keyPath, valueName, cur);
    else
        PostLog(L"√ %s：HKLM\\%s\\%s = %lu", desc, keyPath, valueName, (unsigned long)val);
    (*applied)++;
}

typedef struct {
    BOOL waitNet, firstAnim, hideWelcome, guestAuth;
} DefPolicyParams;

static void DefPolicyWorker(void* pv)
{
    DefPolicyParams* p = (DefPolicyParams*)pv;
    int applied = 0;

    PostLog(L"—— 推荐组策略 ——");

    if (p->waitNet)
        DefPolicySet(L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                     L"SyncForegroundPolicy", 0,
                     L"总是等待网络 -> 已禁用", &applied);

    if (p->firstAnim)
        DefPolicySet(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                     L"EnableFirstLogonAnimation", 0,
                     L"显示首次登录动画 -> 已禁用", &applied);

    if (p->hideWelcome)
        DefPolicySet(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer",
                     L"NoWelcomeScreen", 1,
                     L"登录时不显示欢迎屏幕 -> 已启用", &applied);

    if (p->guestAuth)
        DefPolicySet(L"SOFTWARE\\Microsoft\\Windows\\NetworkProvider\\LanmanWorkstations",
                     L"AllowInsecureGuestAuth", 1,
                     L"启用不安全的来宾登录 -> 已启用", &applied);

    PostLog(L"推荐组策略完成：%d 项已执行。", applied);
    if (applied > 0)
        RunCmdLog(L"gpupdate /force");
    else
        PostLog(L"本次无策略写入，跳过刷新组策略。");
    PostDone(applied > 0, applied > 0 ? L"推荐组策略已应用" : L"推荐组策略未执行");
    HeapFree(GetProcessHeap(), 0, p);
}

typedef struct {
    WCHAR drive[8];
    BOOL  restore;
} MigParams;

static const struct {
    int  csidl;
    const WCHAR* dir;
    const WCHAR* value;
} USER_FOLDERS[] = {
    { CSIDL_DESKTOPDIRECTORY, L"Desktop",    L"Desktop"     },
    { CSIDL_PERSONAL,         L"Documents",  L"Personal"    },
    { 0, L"Downloads", L"{374DE290-123F-4565-9164-39C4925E467B}" },
    { CSIDL_MYPICTURES,       L"Pictures",   L"My Pictures" },
    { CSIDL_MYMUSIC,          L"Music",      L"My Music"    },
    { CSIDL_MYVIDEO,          L"Videos",     L"My Video"    }
};
#define USER_FOLDER_COUNT  (sizeof(USER_FOLDERS) / sizeof(USER_FOLDERS[0]))

static BOOL MigReadShellFolder(const WCHAR* value, WCHAR* out, size_t cap)
{
    HKEY k;
    DWORD sz = (DWORD)(cap * sizeof(WCHAR)), type = 0;
    BOOL ok = FALSE;

    out[0] = 0;
    if (LoggedHKOpen(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                     KEY_READ, &k)) {
        if (RegQueryValueExW(k, value, NULL, &type, (BYTE*)out, &sz) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ) && out[0])
            ok = TRUE;
        RegCloseKey(k);
    }
    if (!ok) {
        if (LoggedHKOpen(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders",
                         KEY_READ, &k)) {
            sz = (DWORD)(cap * sizeof(WCHAR));
            if (RegQueryValueExW(k, value, NULL, &type, (BYTE*)out, &sz) == ERROR_SUCCESS && out[0])
                ok = TRUE;
            RegCloseKey(k);
        }
    }
    return ok;
}

static BOOL MigWriteShellFolder(const WCHAR* value, const WCHAR* path)
{
    HKEY k;
    DWORD type = wcschr(path, L'%') ? REG_EXPAND_SZ : REG_SZ;
    BOOL ok = FALSE;

    if (!LoggedHKCreate(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders", &k))
        return FALSE;
    if (RegSetValueExW(k, value, 0, type, (const BYTE*)path,
                       (DWORD)((wcslen(path) + 1) * sizeof(WCHAR))) == ERROR_SUCCESS)
        ok = TRUE;
    RegCloseKey(k);
    return ok;
}

static void MigExpand(const WCHAR* src, WCHAR* dst, size_t cap)
{
    ExpandUserEnvStr(src, dst, cap);
}

static BOOL MigMoveOne(const WCHAR* curPath, const WCHAR* dstDir, const WCHAR* name)
{
    WCHAR dstPath[MAX_PATH];
    SHFILEOPSTRUCTW op;
    WCHAR srcDouble[MAX_PATH + 2];
    WCHAR dstDouble[MAX_PATH + 2];

    StringCchPrintfW(dstPath, MAX_PATH, L"%s\\%s", dstDir, name);

    if (lstrcmpiW(curPath, dstPath) == 0) {
        PostLog(L"● %s 已在目标位置，跳过移动。", name);
        return TRUE;
    }

    if (GetFileAttributesW(curPath) == INVALID_FILE_ATTRIBUTES) {
        PostLog(L"● %s 原目录不存在，仅改注册表指向。", name);
        return TRUE;
    }

    if (GetFileAttributesW(dstDir) == INVALID_FILE_ATTRIBUTES) {
        if (!CreateDirectoryW(dstDir, NULL)) {
            PostLog(L"× 无法创建目标目录：%s（%lu）", dstDir, GetLastError());
            return FALSE;
        }
    }

    StringCchCopyW(srcDouble, MAX_PATH + 2, curPath);
    srcDouble[wcslen(curPath) + 1] = 0;
    StringCchCopyW(dstDouble, MAX_PATH + 2, dstPath);
    dstDouble[wcslen(dstPath) + 1] = 0;

    ZeroMemory(&op, sizeof(op));
    op.wFunc = FO_MOVE;
    op.pFrom = srcDouble;
    op.pTo = dstDouble;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR | FOF_SILENT;
    op.fAnyOperationsAborted = FALSE;
    op.hNameMappings = NULL;
    op.lpszProgressTitle = NULL;

    if (SHFileOperationW(&op) != 0) {
        PostLog(L"× 移动 %s 失败（目标 %s）。", name, dstPath);
        return FALSE;
    }
    PostLog(L"√ %s -> %s", curPath, dstPath);
    return TRUE;
}

static ULONGLONG MigDirSize(const WCHAR* dir)
{
    WCHAR pat[MAX_PATH], sub[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    ULONGLONG total = 0;

    StringCchPrintfW(pat, MAX_PATH, L"%s\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (StringCchPrintfW(sub, MAX_PATH, L"%s\\%s", dir, fd.cFileName) != S_OK) continue;
            total += MigDirSize(sub);
        } else {
            total += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return total;
}

static int MigOneDriveRoots(WCHAR out[][MAX_PATH], int max)
{
    static const WCHAR* names[] = { L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial" };
    HKEY k;
    int i, n = 0;

    if (!LoggedHKOpen(L"Environment", KEY_READ, &k)) return 0;
    for (i = 0; i < 3 && n < max; i++) {
        WCHAR raw[MAX_PATH], exp[MAX_PATH];
        DWORD type = 0, sz = sizeof(raw);
        if (RegQueryValueExW(k, names[i], NULL, &type, (BYTE*)raw, &sz) != ERROR_SUCCESS ||
            !(type == REG_SZ || type == REG_EXPAND_SZ) || !raw[0])
            continue;
        ExpandUserEnvStr(raw, exp, MAX_PATH);
        if (exp[0]) StrCopy(out[n++], MAX_PATH, exp);
    }
    RegCloseKey(k);
    return n;
}

static BOOL MigUnderOneDrive(const WCHAR* path)
{
    WCHAR roots[3][MAX_PATH];
    int n = MigOneDriveRoots(roots, 3), i;

    for (i = 0; i < n; i++) {
        size_t l = wcslen(roots[i]);
        while (l > 3 && roots[i][l - 1] == L'\\') l--;
        if (_wcsnicmp(path, roots[i], l) == 0 && (path[l] == 0 || path[l] == L'\\')) return TRUE;
    }
    return FALSE;
}

static BOOL MigCurrentPath(int i, WCHAR* curPath, size_t cap)
{
    WCHAR regVal[MAX_PATH];

    if (MigReadShellFolder(USER_FOLDERS[i].value, regVal, MAX_PATH)) {
        MigExpand(regVal, curPath, cap);
        return TRUE;
    }
    if (USER_FOLDERS[i].csidl == 0) {
        curPath[0] = 0;
        return FALSE;
    }
    return LoggedFolderPath(USER_FOLDERS[i].csidl, curPath, cap);
}

static void MigWorker(void* pv)
{
    MigParams* p = (MigParams*)pv;
    WCHAR profile[MAX_PATH];
    WCHAR dstRoot[MAX_PATH];
    WCHAR curPath[MAX_PATH];
    WCHAR cur[USER_FOLDER_COUNT][MAX_PATH];
    WCHAR tmp[MAX_PATH];
    BOOL toC = p->restore;
    int i, moved = 0, failed = 0;

    if (!toC) {
        WCHAR root[8];
        WCHAR drv = p->drive[0];
        if (drv >= L'a' && drv <= L'z') drv = (WCHAR)(drv - 32);
        if (drv != L'D' && drv != L'E' && drv != L'F') {
            PostLog(L"× 目标盘符仅支持 D、E、F 三个分区（恢复默认固定还原回 C 盘）。");
            PostDone(FALSE, L"盘符无效");
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
        StringCchPrintfW(root, 8, L"%c:\\", drv);
        if (GetDriveTypeW(root) != DRIVE_FIXED) {
            PostLog(L"× 目标盘 %s 不存在或不是固定硬盘，迁移已终止（请检查盘符或先插入/分区目标盘）。", root);
            PostDone(FALSE, L"目标盘不存在");
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
    }

    if (!LoggedFolderPath(CSIDL_PROFILE, profile, MAX_PATH) || StrEmpty(profile)) {
        PostLog(L"× 无法确定用户目录（%lu）。", GetLastError());
        PostDone(FALSE, L"迁移失败");
        HeapFree(GetProcessHeap(), 0, p);
        return;
    }
    if (toC) {
        StrCopy(dstRoot, MAX_PATH, profile);
    } else {
        WCHAR drv = p->drive[0];
        if (drv >= L'a' && drv <= L'z') drv = (WCHAR)(drv - 32);
        StringCchPrintfW(dstRoot, MAX_PATH, L"%c:%s", drv, profile + 2);
        if (GetFileAttributesW(dstRoot) == INVALID_FILE_ATTRIBUTES)
            CreateDirectoryW(dstRoot, NULL);
    }

    PostLog(L"—— 用户文件夹%s：%s ——", toC ? L"恢复默认" : L"迁移",
            toC ? profile : dstRoot);

    for (i = 0; i < (int)USER_FOLDER_COUNT; i++) {
        cur[i][0] = 0;
        if (!MigCurrentPath(i, cur[i], MAX_PATH) || !cur[i][0]) {
            cur[i][0] = 0;
            PostLog(L"● 跳过 %s（读不到当前路径）。", USER_FOLDERS[i].dir);
            continue;
        }
        if (MigUnderOneDrive(cur[i])) {
            PostLog(L"× %s 当前位于 OneDrive 目录内（已开启已知文件夹备份），"
                    L"迁移会导致同步冲突。请先在 OneDrive 设置中关闭该文件夹的备份。", USER_FOLDERS[i].dir);
            PostDone(FALSE, L"迁移已终止");
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
    }

    if (!toC) {
        ULARGE_INTEGER avail;
        ULONGLONG need = 0;
        StringCchPrintfW(tmp, MAX_PATH, L"%c:\\", dstRoot[0]);
        if (GetDiskFreeSpaceExW(tmp, &avail, NULL, NULL)) {
            for (i = 0; i < (int)USER_FOLDER_COUNT; i++) {
                if (!cur[i][0]) continue;
                StringCchPrintfW(tmp, MAX_PATH, L"%s\\%s", dstRoot, USER_FOLDERS[i].dir);
                if (lstrcmpiW(cur[i], tmp) != 0) need += MigDirSize(cur[i]);
            }
            PostLog(L"● 需要搬动约 %lu MB，目标盘剩余约 %lu MB。",
                    (unsigned long)(need / 1048576ull), (unsigned long)(avail.QuadPart / 1048576ull));
            if (need + need / 10 > avail.QuadPart) {
                PostLog(L"× 目标盘剩余空间不足（需预留 10%% 余量），迁移未开始，未改动任何文件与注册表。");
                PostDone(FALSE, L"目标盘空间不足");
                HeapFree(GetProcessHeap(), 0, p);
                return;
            }
        } else {
            PostLog(L"● 无法查询目标盘剩余空间（%lu），跳过空间检查。", GetLastError());
        }
    }

    for (i = 0; i < (int)USER_FOLDER_COUNT; i++) {
        const WCHAR* dir = USER_FOLDERS[i].dir;
        const WCHAR* vname = USER_FOLDERS[i].value;

        if (!cur[i][0]) continue;
        StrCopy(curPath, MAX_PATH, cur[i]);

        if (toC) {
            WCHAR defVal[MAX_PATH];
            StringCchPrintfW(defVal, MAX_PATH, L"%%USERPROFILE%%\\%s", dir);
            if (MigMoveOne(curPath, profile, dir) &&
                MigWriteShellFolder(vname, defVal)) {
                moved++;
                continue;
            }
            PostLog(L"× %s 未完成：未改动其注册表指向。", dir);
            failed++;
        } else {
            if (!MigMoveOne(curPath, dstRoot, dir)) {
                failed++;
                continue;
            }
            StringCchPrintfW(tmp, MAX_PATH, L"%s\\%s", dstRoot, dir);
            if (MigWriteShellFolder(vname, tmp)) moved++;
            else { PostLog(L"× %s 注册表更新失败（文件已在 %s）。", dir, tmp); failed++; }
        }
    }

    {
        DWORD_PTR res = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                            (LPARAM)L"Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                            SMTO_ABORTIFHUNG, 3000, &res);
    }

    if (failed == 0) {
        PostLog(L"√ 完成：%d 个文件夹已处理。%s", moved,
                toC ? L"注销后完全生效。" : L"新开窗口即见新位置。");
        PostDone(TRUE, toC ? L"已恢复默认位置" : L"迁移完成");
    } else {
        PostLog(L"完成：成功 %d，失败 %d。详见上方日志。", moved, failed);
        PostDone(FALSE, L"部分失败");
    }
    HeapFree(GetProcessHeap(), 0, p);
}

static BOOL StartNp(void (*fn)(void*), void* param)
{
    SetActiveLog(hLog);
    UiSetBusy(TRUE);
    SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)L"正在执行新机配置操作...");
    if (!RunWorker(fn, param)) {
        if (param) HeapFree(GetProcessHeap(), 0, param);
        UiSetBusy(FALSE);
        MessageBoxW(pnl, L"启动操作线程失败。", APP_TITLE, MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

void NewPcPage_Init(HWND panel)
{
    AppConfig cfg;
    int i;

    pnl = panel;
    ConfigLoad(&cfg);

    ghBrowser = GuiGroup(panel, 0, L"基础备份", 12, 8, 1010, 56);
    GuiLabel(panel, 0, L"浏览器：", 26, 32, 56, 18);
    cmbBrowser = GuiCombo(panel, CMB_NP_BROWSER, 86, 24, 116, 24);
    for (i = 0; i < 2; i++) ComboBox_AddString(cmbBrowser, BROWSERS[i].name);
    ComboBox_SetCurSel(cmbBrowser, 1);
    GuiButton(panel, IDC_NP_BK_BACKUP,  L"执行备份", 210, 24, 100, GUI_CTL_H);
    GuiButton(panel, IDC_NP_BK_RESTORE, L"备份还原", 318, 24, 100, GUI_CTL_H);
    GuiButton(panel, IDC_NP_WIFI_LIST,    L"查看 WiFi 及密码", 426, 24, 150, GUI_CTL_H);
    GuiButton(panel, IDC_NP_WIFI_EXPORT,  L"导出 WiFi 密码", 584, 24, 130, GUI_CTL_H);
    GuiButton(panel, IDC_NP_WIFI_IMPORT,  L"导入 WiFi 配置", 722, 24, 130, GUI_CTL_H);
    GuiButton(panel, IDC_NP_WIFI_CONNECT, L"连接默认WiFi", 860, 24, 130, GUI_CTL_H);

    ghPs = GuiGroup(panel, 0, L"策略调整", 12, 72, 1010, 56);
    GuiButton(panel, IDC_NP_UAC_DEF, L"默认提醒 UAC 权限", 26, 88, 165, GUI_CTL_H);
    GuiButton(panel, IDC_NP_PS_SET, L"修改 PowerShell 推荐策略", 205, 88, 190, GUI_CTL_H);
    GuiButton(panel, IDC_NP_DEFPOLICY, L"推荐组策略", 409, 88, 115, GUI_CTL_H);

    ghMigrate = GuiGroup(panel, 0, L"文件迁移", 12, 136, 1010, 56);
    GuiLabel(panel, 0, L"目标盘符：", 26, 160, 72, 18);
    cmbMigDrive = GuiCombo(panel, CMB_NP_MIG_DRIVE, 102, 154, 60, 200);
    for (i = 0; i < 3; i++) {
        WCHAR drv[2] = { (WCHAR)(L'D' + i), 0 };
        ComboBox_AddString(cmbMigDrive, drv);
    }
    ComboBox_SetCurSel(cmbMigDrive, 0);
    GuiButton(panel, IDC_NP_MIG_RUN,   L"迁移文件", 170, 152, 100, GUI_CTL_H);
    GuiButton(panel, IDC_NP_MIG_RESET, L"恢复默认", 278, 152, 100, GUI_CTL_H);

    ghEnv = GuiGroup(panel, 0, L"环境变量", 12, 200, 1010, 56);
    GuiButton(panel, IDC_NP_ENV_DEFAULT, L"配置变量", 26, 216, 120, GUI_CTL_H);
    GuiButton(panel, IDC_NP_ENV_VERIFY,  L"验证变量", 152, 216, 120, GUI_CTL_H);
    GuiButton(panel, IDC_NP_ENV_VIEW,    L"查看变量", 278, 216, 120, GUI_CTL_H);

    hLog = GuiLog(panel, 0, 12, 264, 1010, 120);

    RefreshBrowserState();
    SetActiveLog(hLog);
}

void NewPcPage_ActivateLog(void)
{
    SetActiveLog(hLog);
}

void NewPcPage_Layout(int w, int h)
{
    MoveWindow(ghBrowser,  GuiScale(12), GuiScale(8),   w - GuiScale(24), GuiScale(56),  TRUE);
    MoveWindow(ghPs,       GuiScale(12), GuiScale(72),  w - GuiScale(24), GuiScale(56),  TRUE);
    MoveWindow(ghMigrate,  GuiScale(12), GuiScale(136), w - GuiScale(24), GuiScale(56),  TRUE);
    MoveWindow(ghEnv,      GuiScale(12), GuiScale(200), w - GuiScale(24), GuiScale(56),  TRUE);
    MoveWindow(hLog,       GuiScale(12), GuiScale(264), w - GuiScale(24),
               h - GuiScale(276), TRUE);
}

void NewPcPage_Command(int id, int code)
{
    if (id == CMB_NP_BROWSER) {
        if (code == CBN_SELCHANGE) RefreshBrowserState();
        return;
    }
    if (code != BN_CLICKED) return;

    switch (id) {
    case IDC_NP_BK_BACKUP: {
        BkParams* p;
        int sel = ComboBox_GetCurSel(cmbBrowser);
        WCHAR dir[MAX_PATH], host[64], msg[900];
        DWORD hn = 64;
        SYSTEMTIME st;

        if (sel < 0) sel = 0;
        if (IsProcessRunning(BROWSERS[sel].procName)) {
            StringCchPrintfW(msg, 900,
                L"检测到 %s 正在运行（含后台进程）。\n"
                L"为保证数据完整，请先完全退出浏览器后重试。",
                BROWSERS[sel].name);
            MessageBoxW(pnl, msg, APP_TITLE, MB_ICONWARNING);
            return;
        }
        BkRoot(dir, L"Browser");
        GetComputerNameExW(ComputerNameNetBIOS, host, &hn);
        GetLocalTime(&st);
        p = (BkParams*)HeapAlloc(GetProcessHeap(), 0, sizeof(BkParams));
        if (!p) return;
        p->browser = sel;
        StringCchPrintfW(p->path, MAX_PATH, L"%s\\%s_%s_%04u%02u%02u_%02u%02u%02u",
                         dir, host, BROWSERS[sel].shortName,
                         st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        StringCchPrintfW(msg, 900,
            L"将备份 %s 的收藏夹与密码数据到：\n%s\n\n"
            L"注意：密码备份仅可在同一 Windows 用户账户下还原。\n确定继续吗？",
            BROWSERS[sel].name, p->path);
        if (MessageBoxW(pnl, msg, L"确认备份", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
        StartNp(BkBackupWorker, p);
        break;
    }

    case IDC_NP_BK_RESTORE: {
        BkParams* p;
        int sel = ComboBox_GetCurSel(cmbBrowser);
        WCHAR src[MAX_PATH], check[MAX_PATH], msg[900];
        DWORD attr;

        if (sel < 0) sel = 0;
        if (IsProcessRunning(BROWSERS[sel].procName)) {
            StringCchPrintfW(msg, 900,
                L"检测到 %s 正在运行（含后台进程）。\n"
                L"还原前必须完全退出浏览器，否则文件将被占用而失败。",
                BROWSERS[sel].name);
            MessageBoxW(pnl, msg, APP_TITLE, MB_ICONWARNING);
            return;
        }
        LatestBackupSub(L"Browser", BROWSERS[sel].shortName, src, MAX_PATH);
        if (!PickFolderTAt(pnl, L"选择备份所在的文件夹（含 Chrome/Edge 子目录）",
                           src, src, MAX_PATH)) return;
        StringCchPrintfW(check, MAX_PATH, L"%s\\%s", src, BROWSERS[sel].shortName);
        attr = GetFileAttributesW(check);
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            StringCchPrintfW(msg, 900,
                L"所选文件夹中未找到 %s 子目录，不是本工具的备份（或浏览器选择不符）。\n\n%s",
                BROWSERS[sel].shortName, src);
            MessageBoxW(pnl, msg, APP_TITLE, MB_ICONWARNING);
            return;
        }
        StringCchPrintfW(msg, 900,
            L"将从备份还原 %s 数据，当前浏览器中的收藏夹与密码将被覆盖且不可撤销！\n\n"
            L"备份来源：%s\n\n确定继续吗？",
            BROWSERS[sel].name, src);
        if (MessageBoxW(pnl, msg, L"确认还原", MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
        p = (BkParams*)HeapAlloc(GetProcessHeap(), 0, sizeof(BkParams));
        if (!p) return;
        p->browser = sel;
        StrCopy(p->path, MAX_PATH, src);
        StartNp(BkRestoreWorker, p);
        break;
    }

    case IDC_NP_WIFI_LIST:
        StartNp(WifiListWorker, NULL);
        break;

    case IDC_NP_WIFI_EXPORT:
        if (MessageBoxW(pnl,
                L"将把本机已保存的全部 WiFi 配置导出到程序目录下的 Backup\\WiFi\\，"
                L"其中的 XML 文件包含明文密码，任何拿到文件的人都能连入这些网络。\n\n"
                L"确定继续吗？", APP_TITLE, MB_OKCANCEL | MB_ICONWARNING) != IDOK)
            return;
        StartNp(WifiExportWorker, NULL);
        break;

    case IDC_NP_WIFI_IMPORT: {
        WCHAR* folder = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, MAX_PATH * sizeof(WCHAR));
        if (!folder) return;
        LatestBackupSub(L"WiFi", NULL, folder, MAX_PATH);
        if (!PickFolderTAt(pnl, L"选择 WiFi 配置所在的目录（含导出的 *.xml）",
                           folder, folder, MAX_PATH)) {
            HeapFree(GetProcessHeap(), 0, folder);
            return;
        }
        if (MessageBoxW(pnl,
                L"将导入该目录下的全部 WiFi 配置文件（*.xml，对所有用户生效）。\n确定继续吗？",
                APP_TITLE, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
            HeapFree(GetProcessHeap(), 0, folder);
            return;
        }
        StartNp(WifiImportWorker, folder);
        break;
    }

    case IDC_NP_WIFI_CONNECT:
        if (MessageBoxW(pnl,
                L"将按 config.ini [wifi] 配置连接默认 WiFi"
                L"（当前已连 WiFi 时仅提示、不切换）。\n确定执行吗？",
                APP_TITLE, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
        StartNp(WifiConnectDefaultWorker, NULL);
        break;

    case IDC_NP_ENV_DEFAULT: {
        EnvParams* ep;
        if (MessageBoxW(pnl,
                L"将按 config.ini 的 [env] 节配置系统环境变量：\n"
                L"  · 普通条目：直接设置（如 JAVA_HOME）\n"
                L"  · pathAppend：向系统 Path 安全追加（已存在的自动跳过，不覆盖其他内容）\n\n"
                L"确定应用吗？",
                APP_TITLE, MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
            break;
        ep = (EnvParams*)HeapAlloc(GetProcessHeap(), 0, sizeof(EnvParams));
        if (!ep) break;
        ep->cleanup = FALSE;
        {
            WCHAR cur[PATH_BUF_LEN], removed[1200];
            DWORD type;
            if (PathReadSystem(cur, PATH_BUF_LEN, &type) &&
                PathDedup(cur, removed, 1200) > 0) {
                WCHAR msg[1600];
                StringCchPrintfW(msg, 1600,
                    L"检测到系统 Path 中存在重复条目：\n%s\n\n"
                    L"重复项不影响使用，但会让 Path 冗余。\n"
                    L"确认后将保留每个路径首次出现的位置，删除末尾重复的部分，并继续应用配置。\n\n"
                    L"是否清理重复项？", removed);
                ep->cleanup = MessageBoxW(pnl, msg, APP_TITLE,
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON1) == IDYES;
            }
        }
        StartNp(EnvDefaultWorker, ep);
        break;
    }

    case IDC_NP_ENV_VERIFY:
        StartNp(WhereVerifyWorker, NULL);
        break;

    case IDC_NP_ENV_VIEW: {
        HINSTANCE h;
        SetActiveLog(hLog);
        h = ShellOpenSys(pnl, L"rundll32.exe", L"sysdm.cpl,EditEnvironmentVariables");
        if ((INT_PTR)h <= 32)
            PostLog(L"× 无法打开系统环境变量设置界面（%d）", (int)(INT_PTR)h);
        else
            PostLog(L"√ 已打开系统环境变量设置界面");
        break;
    }

    case IDC_NP_PS_SET: {
        WCHAR* val;
        if (MessageBoxW(pnl, L"将把 PowerShell 执行策略设为推荐值 RemoteSigned（LocalMachine），确定吗？",
                        APP_TITLE, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
        val = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 32 * sizeof(WCHAR));
        if (!val) return;
        StrCopy(val, 32, L"RemoteSigned");
        StartNp(PsSetWorker, val);
        break;
    }

    case IDC_NP_UAC_DEF:
        if (MessageBoxW(pnl, L"将把 UAC 恢复为系统默认提醒级别（推荐），确定吗？",
                        APP_TITLE, MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
            UacParams* p = (UacParams*)HeapAlloc(GetProcessHeap(), 0, sizeof(UacParams));
            if (!p) return;
            p->reset = TRUE;
            p->consent = 5;
            p->secure = 1;
            StartNp(UacWorker, p);
        }
        break;

    case IDC_NP_DEFPOLICY: {
        DefPolicyParams* dp;
        BOOL w  = (IniGetInt(L"policy", L"waitNetwork",         0) == 0);
        BOOL fa = (IniGetInt(L"policy", L"firstLogonAnimation", 0) == 0);
        BOOL hw = (IniGetInt(L"policy", L"hideWelcomeScreen",   0) == 0);
        BOOL ga = (IniGetInt(L"policy", L"insecureGuestAuth",   0) == 0);
        WCHAR msg[1200];

        if (!w && !fa && !hw && !ga) {
            MessageBoxW(pnl,
                L"config.ini [policy] 四项开关均为 1（全部跳过），无可执行项。\n"
                L"请将需要执行的项改为 0 后再试。",
                APP_TITLE, MB_ICONWARNING);
            return;
        }
        StringCchPrintfW(msg, 1200,
            L"将按 config.ini [policy] 开关执行以下本地组策略等效设置：\n\n"
            L"1. 计算机启动和登录时总是等待网络 → 已禁用%s\n"
            L"2. 显示首次登录动画 → 已禁用%s\n"
            L"3. 登录时不显示欢迎屏幕 → 已启用%s\n"
            L"4. Lanman 工作站·启用不安全的来宾登录 → 已启用%s\n\n"
            L"开关参数：0=执行该项，1=跳过该项（标记\"跳过\"的项不改动）。\n"
            L"登录类设置在下次登录生效。\n\n确定执行吗？",
            w  ? L"" : L"（waitNetwork=1，跳过）",
            fa ? L"" : L"（firstLogonAnimation=1，跳过）",
            hw ? L"" : L"（hideWelcomeScreen=1，跳过）",
            ga ? L"" : L"（insecureGuestAuth=1，跳过）");
        if (MessageBoxW(pnl, msg, L"确认应用推荐组策略",
                        MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
        dp = (DefPolicyParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DefPolicyParams));
        if (!dp) return;
        dp->waitNet = w; dp->firstAnim = fa; dp->hideWelcome = hw; dp->guestAuth = ga;
        StartNp(DefPolicyWorker, dp);
        break;
    }


    case IDC_NP_MIG_RUN:
    case IDC_NP_MIG_RESET: {
        MigParams* mp = (MigParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(MigParams));
        BOOL toC = (id == IDC_NP_MIG_RESET);

        if (!mp) return;
        mp->restore = toC;
        if (!toC) {
            {
                int drv = (int)SendMessageW(cmbMigDrive, CB_GETCURSEL, 0, 0);
                mp->drive[0] = (WCHAR)(L'D' + (drv > 0 ? drv : 0));
                mp->drive[1] = 0;
            }
            if (StrEmpty(mp->drive)) {
                HeapFree(GetProcessHeap(), 0, mp);
                MessageBoxW(pnl, L"请填写目标盘符。", APP_TITLE, MB_ICONWARNING);
                return;
            }
        }
        if (MessageBoxW(pnl,
                toC ?
                L"将把六个用户文件夹（桌面/文档/下载/图片/音乐/视频）迁回 C 盘默认位置，\n文件移动可能需要一些时间，确定继续吗？" :
                L"将把六个用户文件夹（桌面/文档/下载/图片/音乐/视频）迁到目标盘的 Users\\用户名\\ 下，\n目录名保持不变，可重复执行，确定继续吗？",
                toC ? L"确认恢复默认" : L"确认文件夹迁移",
                MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
            HeapFree(GetProcessHeap(), 0, mp);
            return;
        }
        StartNp(MigWorker, mp);
        break;
    }
    }
}
