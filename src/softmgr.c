#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <strsafe.h>
#include <shellapi.h>
#include <shlobj.h>
#include "util.h"
#include "config.h"
#include "gui.h"
#include "pages.h"

enum {
    LV_SM_RESULTS = ID_SOFTMGMT_BASE,
    IDC_SM_APPX_UNINSTALL,
    IDC_SM_UNBLOCK,
    IDC_SM_LIST_INSTALLED,
    IDC_SM_EXPORT_LIST,
    IDC_SM_APPWIZ
};

typedef struct {
    WCHAR name[128];
    WCHAR id[128];
    WCHAR version[64];
    WCHAR source[32];
} PkgItem;

typedef struct PkgListMsg PkgListMsg;
struct PkgListMsg {
    PkgItem* items;
    int count;
};

static HWND pnl;
static HWND lvResults;

static void* SmItemData(int i)
{
    LVITEMW vi;
    ZeroMemory(&vi, sizeof(vi));
    vi.mask = LVIF_PARAM;
    vi.iItem = i;
    ListView_GetItem(lvResults, &vi);
    return (void*)(INT_PTR)vi.lParam;
}

static int SmAddRow(const WCHAR* c1, const WCHAR* c2, const WCHAR* c3, const WCHAR* c4, void* data)
{
    LVITEMW vi;
    int idx;

    ZeroMemory(&vi, sizeof(vi));
    vi.mask = LVIF_TEXT | LVIF_PARAM;
    vi.iItem = ListView_GetItemCount(lvResults);
    vi.pszText = (LPWSTR)c1;
    vi.lParam = (LPARAM)data;
    idx = (int)SendMessageW(lvResults, LVM_INSERTITEM, 0, (LPARAM)&vi);
    if (idx >= 0) {
        if (c2) ListView_SetItemText(lvResults, idx, 1, (LPWSTR)c2);
        if (c3) ListView_SetItemText(lvResults, idx, 2, (LPWSTR)c3);
        if (c4) ListView_SetItemText(lvResults, idx, 3, (LPWSTR)c4);
    }
    return idx;
}

static void SmSetColumns(void)
{
    static const struct { const WCHAR* t[4]; int w[4]; } cols = {
        { L"名称", L"ID", L"版本", L"来源" }, { 260, 440, 110, 100 }
    };
    const WCHAR* const* titles = cols.t;
    int i;

    while (ListView_DeleteColumn(lvResults, 0)) {}
    for (i = 0; i < 4; i++) {
        LVCOLUMNW vc;
        ZeroMemory(&vc, sizeof(vc));
        vc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        vc.iSubItem = i;
        vc.pszText = (LPWSTR)titles[i];
        vc.cx = GuiScale(cols.w[i]);
        ListView_InsertColumn(lvResults, i, &vc);
    }
    ListView_SetExtendedListViewStyle(lvResults,
                                      LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
}
static HWND ghSearch, ghResult;
static HWND hLogSm;

static void SmClearList(void);
static void SmFillPkgList(const PkgItem* items, int count);
static BOOL StartSm(void (*fn)(void*), void* param);

static void PostPkgList(const PkgItem* items, int count)
{
    PkgListMsg* m = (PkgListMsg*)HeapAlloc(GetProcessHeap(), 0, sizeof(PkgListMsg));
    if (!m) return;
    m->items = (PkgItem*)HeapAlloc(GetProcessHeap(), 0, count * sizeof(PkgItem));
    if (!m->items) {
        HeapFree(GetProcessHeap(), 0, m);
        return;
    }
    memcpy(m->items, items, count * sizeof(PkgItem));
    m->count = count;
    PostMessageW(GetMainHwnd(), WM_APP_PKGLIST, 0, (LPARAM)m);
}

static void SmClearList(void)
{
    int i, n = ListView_GetItemCount(lvResults);
    for (i = 0; i < n; i++) {
        void* p = SmItemData(i);
        if (p) HeapFree(GetProcessHeap(), 0, p);
    }
    ListView_DeleteAllItems(lvResults);
}

static BOOL WingetCheck(DWORD rc, const WCHAR* out)
{
    if (rc == 0) return TRUE;
    if (out && (wcsstr(out, L"无法将") || wcsstr(out, L"is not recognized") ||
                wcsstr(out, L"找不到") || wcsstr(out, L"not found"))) {
        PostLog(L"× 未检测到 winget（可在 Microsoft Store 搜索\"应用安装程序\"获取）。");
    } else {
        PostLog(L"× 命令失败（退出码 %lu），详见上方输出。", rc);
    }
    return FALSE;
}

static int ParseWingetTable(const WCHAR* out, PkgItem* items, int maxItems)
{
    int n = 0;
    const WCHAR* line = out;
    int colX[8] = {0};
    int nCols = 0;
    BOOL headerDone = FALSE;
    WCHAR prevLine[1024];

    if (!out) return 0;
    prevLine[0] = 0;

    while (*line && n < maxItems) {
        const WCHAR* nl = wcschr(line, L'\n');
        size_t len = nl ? (size_t)(nl - line) : wcslen(line);
        WCHAR buf[1024];
        int i;

        if (len >= 1024) len = 1023;
        memcpy(buf, line, len * sizeof(WCHAR));
        buf[len] = 0;
        if (len && buf[len - 1] == L'\r') { buf[len - 1] = 0; len--; }

        if (!headerDone) {
            int dashes = 0, other = 0, runStart = -1;
            nCols = 0;
            for (i = 0; buf[i]; i++) {
                if (buf[i] == L'-') {
                    dashes++;
                    if (runStart < 0) runStart = i;
                } else {
                    if (runStart >= 0) { if (nCols < 8) colX[nCols++] = runStart; runStart = -1; }
                    if (buf[i] != L' ') other++;
                }
            }
            if (runStart >= 0 && nCols < 8) colX[nCols++] = runStart;

            if (dashes >= 10 && other == 0) {
                if (nCols < 2) {
                    int hStart = -1, hCols = 0;
                    for (i = 0; prevLine[i] && hCols < 8; i++) {
                        if (prevLine[i] != L' ') {
                            if (hStart < 0) hStart = i;
                        } else {
                            if (hStart >= 0) { colX[hCols++] = hStart; hStart = -1; }
                        }
                    }
                    if (hStart >= 0 && hCols < 8) colX[hCols++] = hStart;
                    nCols = hCols;
                }
                if (nCols >= 2) headerDone = TRUE;
            }
            if (!headerDone)
                StringCchCopyW(prevLine, 1024, buf);
        } else if (buf[0]) {
            PkgItem* it = &items[n];
            int k;

            ZeroMemory(it, sizeof(*it));
            for (k = 0; k < 4 && k < nCols; k++) {
                int start = colX[k];
                int end = (k + 1 < nCols) ? colX[k + 1] : (int)wcslen(buf);
                int slen, blen = (int)wcslen(buf);
                WCHAR* dst;

                if (start >= blen) break;
                if (end > blen) end = blen;
                dst = (k == 0) ? it->name : (k == 1) ? it->id :
                      (k == 2) ? it->version : it->source;
                slen = end - start;
                if (slen <= 0) continue;
                if (slen > 127) slen = 127;
                memcpy(dst, buf + start, slen * sizeof(WCHAR));
                dst[slen] = 0;
            }
            for (k = 0; k < 4; k++) {
                WCHAR* s = (k == 0) ? it->name : (k == 1) ? it->id :
                           (k == 2) ? it->version : it->source;
                size_t L = wcslen(s);
                while (L && s[L - 1] == L' ') s[--L] = 0;
            }
            if (it->id[0] && it->name[0]) n++;
        }
        line = nl ? nl + 1 : line + wcslen(line);
    }
    return n;
}

static void SmPostOut(const WCHAR* out)
{
    if (out && out[0]) PostLogRaw(out);
}

static BOOL SmWingetInstalled(void)
{
    WCHAR* out = NULL;
    DWORD rc = RunCommandAsUserTimeout(L"winget --version", 15000, &out);
    BOOL ok = (rc == 0 && out && out[0]);
    if (out) HeapFree(GetProcessHeap(), 0, out);
    return ok;
}

static BOOL SmInstallWinget(void)
{
    WCHAR d[MAX_PATH], dq[2 * MAX_PATH], script[1100 + MAX_PATH];

    PostLog(L"—— 安装 winget（Microsoft App Installer，以登录用户身份）——");
    if (!LoggedTempPath(d, MAX_PATH) || !d[0]) {
        PostLog(L"× 无法定位登录用户临时目录，安装中止。");
        return FALSE;
    }
    PsQuote(d, dq, 2 * MAX_PATH);
    StringCchPrintfW(script, 1100 + MAX_PATH,
        L"$ErrorActionPreference='SilentlyContinue';"
        L"$ProgressPreference='SilentlyContinue';"
        L"$d='%s\\WinOpsWinget';"
        L"New-Item -ItemType Directory -Force -Path $d|Out-Null;"
        L"Invoke-WebRequest -UseBasicParsing 'https://aka.ms/Microsoft.VCLibs.x64.14.00.Desktop.appx' -OutFile \"$d\\vclibs.appx\";"
        L"Add-AppxPackage \"$d\\vclibs.appx\";"
        L"$ErrorActionPreference='SilentlyContinue';"
        L"Invoke-WebRequest -UseBasicParsing 'https://aka.ms/getwinget' -OutFile \"$d\\winget.msixbundle\";"
        L"Add-AppxPackage \"$d\\winget.msixbundle\";"
        L"Write-Output 'winget 安装流程结束'",
        dq);
    RunPsLogAsUser(script);

    if (SmWingetInstalled()) {
        PostLog(L"√ winget 已安装成功。");
        return TRUE;
    }
    PostLog(L"× winget 安装未成功（常见原因：无网络、系统策略禁止侧载；可从 Microsoft Store 安装\"应用安装程序\"或访问 aka.ms/getwinget）。");
    return FALSE;
}

static BOOL SmEnsureWinget(void)
{
    if (SmWingetInstalled()) return TRUE;
    PostLog(L"[winget] 未检测到 winget。");
    /* 联网下载安装前先确认，不再静默进行 */
    if (MessageBoxW(GetMainHwnd(),
            L"未检测到 winget（Microsoft\"应用安装程序\"）。\n\n"
            L"将联网从微软官方站点（aka.ms）下载并安装 winget，需要联网且耗时数分钟。\n\n"
            L"是否立即下载安装？", APP_TITLE, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
        PostLog(L"● 已取消安装 winget，当前操作未执行。");
        return FALSE;
    }
    if (SmInstallWinget()) {
        PostLog(L"√ winget 已就绪，继续执行 ...");
        return TRUE;
    }
    return FALSE;
}

typedef struct {
    WCHAR path[MAX_PATH];
} UnblockParams;

static void UnblockWorker(void* pv)
{
    UnblockParams* p = (UnblockParams*)pv;
    WCHAR ps[1100 + MAX_PATH], q[2 * MAX_PATH], cmd[1200 + MAX_PATH], *out = NULL;
    DWORD rc;
    int unlocked = -1;

    PsQuote(p->path, q, 2 * MAX_PATH);
    StringCchPrintfW(ps, 1100 + MAX_PATH,
        L"$ErrorActionPreference='SilentlyContinue'; "
        L"$files = @(Get-ChildItem -Path '%s' -Recurse -File); "
        L"$n = 0; foreach ($f in $files) { if (Get-Item $f.FullName -Stream "
        L"Zone.Identifier -ErrorAction SilentlyContinue) { Unblock-File "
        L"-LiteralPath $f.FullName; $n++ } }; "
        L"Write-Output ('已扫描 {0} 个文件，解除锁定 {1} 个' -f $files.Count, $n)",
        q);
    StringCchPrintfW(cmd, 1200 + MAX_PATH,
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
        L"\"[Console]::OutputEncoding=[Text.Encoding]::UTF8; %s\"", ps);
    rc = RunCommandTimeout(cmd, 300000, &out);
    SmPostOut(out);
    if (out) {
        const WCHAR* hit = wcsstr(out, L"解除锁定 ");
        if (hit) unlocked = (int)wcstoul(hit + 5, NULL, 10);
        HeapFree(GetProcessHeap(), 0, out);
    }
    if (rc != 0) {
        PostDone(FALSE, L"解除锁定执行失败");
        HeapFree(GetProcessHeap(), 0, p);
        return;
    }
    if (unlocked > 0) {
        WCHAR sum[64];
        StringCchPrintfW(sum, 64, L"解除锁定完成：%d 个", unlocked);
        PostDone(TRUE, sum);
    } else {
        PostDone(TRUE, unlocked == 0 ? L"完成：无带锁文件" : L"解除锁定完成");
    }
    HeapFree(GetProcessHeap(), 0, p);
}

static void ListInstalledWorker(void* pv)
{
    WCHAR* out = NULL;
    DWORD rc;
    PkgItem* items = NULL;
    int n = 0;

    (void)pv;
    if (!SmEnsureWinget()) {
        PostDone(FALSE, L"winget 不可用");
        return;
    }
    PostLog(L"—— 列出已安装软件（winget list，以登录用户身份）——");
    rc = RunCommandAsUserTimeout(L"winget list --accept-source-agreements", 180000, &out);
    SmPostOut(out);
    if (!WingetCheck(rc, out)) {
        PostDone(FALSE, L"列表获取失败");
        goto done;
    }

    items = (PkgItem*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 300 * sizeof(PkgItem));
    if (!items) { PostDone(FALSE, L"内存不足"); goto done; }
    n = ParseWingetTable(out, items, 300);
    PostLog(L"已安装软件 %d 个%s。", n, n >= 300 ? L"（已达 300 条显示上限，列表可能不完整）" : L"");
    if (n > 0) PostPkgList(items, n);
    PostDone(TRUE, L"列表获取完成");

done:
    if (out) HeapFree(GetProcessHeap(), 0, out);
    if (items) HeapFree(GetProcessHeap(), 0, items);
}

static void AppxQueryWorker(void* pv)
{
    WCHAR cmd[460], *out = NULL;
    PkgItem* items = NULL;
    int n = 0;
    DWORD rc;
    const WCHAR* line;

    (void)pv;
    PostLog(L"—— 查询 Appx 应用（当前登录用户）——");
    StringCchPrintfW(cmd, 460,
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
        L"\"[Console]::OutputEncoding=[Text.Encoding]::UTF8; "
        L"Get-AppxPackage | ForEach-Object { "
        L"$_.Name + [char]9 + $_.Version + [char]9 + $_.PackageFullName }\"");
    rc = RunCommandAsUserTimeout(cmd, 120000, &out);
    if (rc != 0 || !out || !out[0]) {
        PostLog(L"× Appx 查询失败（退出码 %lu）。", rc);
        PostDone(FALSE, L"Appx 查询失败");
        if (out) HeapFree(GetProcessHeap(), 0, out);
        return;
    }
    items = (PkgItem*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 500 * sizeof(PkgItem));
    if (!items) {
        PostDone(FALSE, L"内存不足");
        HeapFree(GetProcessHeap(), 0, out);
        return;
    }
    line = out;
    while (*line && n < 500) {
        const WCHAR* nl = wcschr(line, L'\n');
        size_t len = nl ? (size_t)(nl - line) : wcslen(line);
        WCHAR buf[512];
        WCHAR* t1, *t2;

        if (len >= 512) len = 511;
        memcpy(buf, line, len * sizeof(WCHAR));
        buf[len] = 0;
        if (len && buf[len - 1] == L'\r') buf[len - 1] = 0;

        t1 = wcschr(buf, L'\t');
        if (t1) {
            *t1 = 0;
            t2 = wcschr(t1 + 1, L'\t');
            if (t2) {
                *t2 = 0;
                if (buf[0] && t2[1]) {
                    StrCopy(items[n].name,    128, buf);
                    StrCopy(items[n].version, 64,  t1 + 1);
                    StrCopy(items[n].id,      128, t2 + 1);
                    StrCopy(items[n].source,  32,  L"Appx");
                    n++;
                }
            }
        }
        line = nl ? nl + 1 : line + wcslen(line);
    }
    HeapFree(GetProcessHeap(), 0, out);
    PostPkgList(items, n);
    {
        WCHAR sum[64];
        StringCchPrintfW(sum, 64, L"Appx 查询完成：%d 个", n);
        PostDone(TRUE, sum);
    }
}

/* 配置驱动卸载（v0.0.28）：应用清单来自 config.ini [appx] apps */
#define APPX_NAME_CAP 128
#define APPX_MAX_ITEMS 100

typedef struct {
    int count;
    WCHAR names[APPX_MAX_ITEMS][APPX_NAME_CAP];
} AppxUninstallParams;

static int AppxParseConfigList(const WCHAR* val, AppxUninstallParams* p)
{
    const WCHAR* s = val;

    p->count = 0;
    while (*s && p->count < APPX_MAX_ITEMS) {
        WCHAR name[APPX_NAME_CAP];
        int n = 0;

        while (*s == L' ' || *s == L'\t') s++;
        while (*s && *s != L',' && *s != L'，' && n < APPX_NAME_CAP - 1)
            name[n++] = *s++;
        name[n] = 0;
        while (n > 0 && (name[n - 1] == L' ' || name[n - 1] == L'\t'))
            name[--n] = 0;
        if (name[0]) {
            memcpy(p->names[p->count], name, (n + 1) * sizeof(WCHAR));
            p->count++;
        }
        if (*s == L',' || *s == L'，') s++;
    }
    return p->count;
}

static void AppxUninstallWorker(void* pv)
{
    AppxUninstallParams* p = (AppxUninstallParams*)pv;
    int i, ok = 0, missing = 0;

    PostLog(L"—— 按 Config 清单卸载 %d 个 Appx 应用（以登录用户身份执行 Remove-AppxPackage）——",
            p->count);
    for (i = 0; i < p->count; i++) {
        WCHAR safe[APPX_NAME_CAP], cmd[700], *out = NULL;
        DWORD rc;
        int k;

        StrCopy(safe, APPX_NAME_CAP, p->names[i]);
        for (k = 0; safe[k]; k++)
            if (safe[k] == L'\'') safe[k] = L'_';   /* 防 PS 单引号注入 */

        StringCchPrintfW(cmd, 700,
            L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
            L"\"[Console]::OutputEncoding=[Text.Encoding]::UTF8; "
            L"$pkgs = Get-AppxPackage -Name '%s' -ErrorAction SilentlyContinue; "
            L"if (-not $pkgs) { Write-Output 'APPX_NONE' } else { "
            L"try { $pkgs | Remove-AppxPackage -ErrorAction Stop; "
            L"Write-Output 'APPX_OK' } catch { "
            L"Write-Output ('APPX_ERR ' + $_.Exception.Message) } }\"",
            safe);
        PostLog(L"[%d/%d] 卸载 %s ...", i + 1, p->count, p->names[i]);
        rc = RunCommandAsUserTimeout(cmd, 300000, &out);
        SmPostOut(out);
        if (out) {
            if (wcsstr(out, L"APPX_NONE")) {
                PostLog(L"－ %s 未安装，自动跳过。", p->names[i]);
                missing++;
            } else if (wcsstr(out, L"APPX_ERR")) {
                PostLog(L"× %s 卸载失败，详见上方输出。", p->names[i]);
            } else if (rc == 0) {
                PostLog(L"√ %s 已卸载。", p->names[i]);
                ok++;
            } else {
                PostLog(L"× %s 卸载失败（退出码 %lu）。", p->names[i], rc);
            }
            HeapFree(GetProcessHeap(), 0, out);
        } else {
            PostLog(L"× %s 卸载失败（无输出，退出码 %lu）。", p->names[i], rc);
        }
    }
    if (missing > 0)
        PostLog(L"—— 卸载结束：%d/%d 成功，%d 个未安装跳过 ——", ok, p->count, missing);
    else
        PostLog(L"—— 卸载结束：%d/%d 成功 ——", ok, p->count);
    AppxQueryWorker(NULL);
    HeapFree(GetProcessHeap(), 0, p);
}

static void ExportListWorker(void* pv)
{
    WCHAR host[64], cmd[1200], *out = NULL;
    DWORD hn = 64, rc;
    int n = 0;
    const WCHAR* line;

    (void)pv;
    PostLog(L"—— 导出软件列表（注册表卸载清单）——");
    GetComputerNameExW(ComputerNamePhysicalNetBIOS, host, &hn);
    if (!host[0]) StrCopy(host, 64, L"ThisPC");

    StringCchPrintfW(cmd, 1200,
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
        L"\"[Console]::OutputEncoding=[Text.Encoding]::UTF8; "
        L"$p='HKLM:\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\*',"
        L"'HKLM:\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\*'; "
        L"Get-ItemProperty $p -ErrorAction SilentlyContinue | "
        L"Where-Object { $_.DisplayName } | "
        L"Sort-Object DisplayName -Unique | "
        L"ForEach-Object { $_.DisplayName + [char]9 + $_.DisplayVersion }\"");
    rc = RunCommandTimeout(cmd, 180000, &out);
    if (rc != 0 || !out || !out[0]) {
        PostLog(L"× 读取已安装软件清单失败（退出码 %lu）。", rc);
        PostDone(FALSE, L"导出失败");
        if (out) HeapFree(GetProcessHeap(), 0, out);
        return;
    }

    {
        HKEY k;
        WCHAR acc[16384];
        size_t alen = 0;
        acc[0] = 0;
        if (LoggedHKOpen(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
                         KEY_READ, &k)) {
            DWORD vi = 0;
            for (;;) {
                WCHAR sk[256], disp[256], ver[128];
                DWORD skLen = 256;
                LONG qr = RegEnumKeyExW(k, vi++, sk, &skLen, NULL, NULL, NULL, NULL);
                HKEY ks;
                if (qr != ERROR_SUCCESS) {
                    if (qr == ERROR_MORE_DATA) continue;
                    break;
                }
                if (RegOpenKeyExW(k, sk, 0, KEY_QUERY_VALUE, &ks) != ERROR_SUCCESS)
                    continue;
                {
                    DWORD sz = sizeof(disp), t;
                    disp[0] = 0; ver[0] = 0;
                    if (RegQueryValueExW(ks, L"DisplayName", NULL, &t, (BYTE*)disp, &sz) == ERROR_SUCCESS &&
                        disp[0] && !wcsstr(out, disp)) {
                        sz = sizeof(ver);
                        RegQueryValueExW(ks, L"DisplayVersion", NULL, &t, (BYTE*)ver, &sz);
                        {
                            WCHAR ln[512];
                            size_t ll;
                            StringCchPrintfW(ln, 512, L"%s\t%s\r\n", disp, ver);
                            ll = wcslen(ln);
                            if (alen + ll < 16383) {
                                memcpy(acc + alen, ln, (ll + 1) * sizeof(WCHAR));
                                alen += ll;
                            }
                        }
                    }
                }
                RegCloseKey(ks);
            }
            RegCloseKey(k);
        }
        if (alen) {
            size_t ol = wcslen(out);
            WCHAR* nb = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (ol + alen + 1) * sizeof(WCHAR));
            if (nb) {
                memcpy(nb, out, ol * sizeof(WCHAR));
                memcpy(nb + ol, acc, (alen + 1) * sizeof(WCHAR));
                HeapFree(GetProcessHeap(), 0, out);
                out = nb;
            }
        }
    }

    for (line = out; *line; line++)
        if (*line == L'\n') n++;
    if (out[wcslen(out) - 1] != L'\n') n++;

    {
        WCHAR title[96];
        StringCchPrintfW(title, 96, L"已安装软件清单（共 %d 个）", n);
        if (DeviceAppend(title, out, NULL, 0)) {
            WCHAR sum[128];
            StringCchPrintfW(sum, 128, L"已导出 %d 个软件（写入设备档案 %s.txt）", n, host);
            PostDone(TRUE, sum);
        } else {
            PostDone(FALSE, L"导出失败");
        }
    }
    HeapFree(GetProcessHeap(), 0, out);
}

void SoftMgrPage_OnPkgList(struct PkgListMsg* mm)
{
    if (!mm) return;
    SmFillPkgList(mm->items, mm->count);
    HeapFree(GetProcessHeap(), 0, mm->items);
    HeapFree(GetProcessHeap(), 0, mm);
}

static void SmFillPkgList(const PkgItem* items, int count)
{
    int i;

    SmClearList();
    SmSetColumns();
    for (i = 0; i < count; i++) {
        PkgItem* it = (PkgItem*)HeapAlloc(GetProcessHeap(), 0, sizeof(PkgItem));
        if (!it) continue;
        *it = items[i];
        if (SmAddRow(it->name, it->id, it->version, it->source, it) < 0)
            HeapFree(GetProcessHeap(), 0, it);
    }
}

static BOOL StartSm(void (*fn)(void*), void* param)
{
    SetActiveLog(hLogSm);
    UiSetBusy(TRUE);
    SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)L"正在执行软件管理操作...");
    if (!RunWorker(fn, param)) {
        if (param) HeapFree(GetProcessHeap(), 0, param);
        UiSetBusy(FALSE);
        MessageBoxW(pnl, L"启动操作线程失败。", APP_TITLE, MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

void SoftMgrPage_Init(HWND panel)
{
    pnl = panel;

    ghSearch = GuiGroup(panel, 0, L"软件管理", 12, 8, 1010, 64);
    GuiButton(panel, IDC_SM_APPX_UNINSTALL,     L"卸载 Appx 应用",  26, 26, 130, 30);
    GuiButton(panel, IDC_SM_UNBLOCK,        L"解除文件锁定",   186, 26, 130, 30);
    GuiButton(panel, IDC_SM_LIST_INSTALLED, L"列出已装软件",   346, 26, 130, 30);
    GuiButton(panel, IDC_SM_EXPORT_LIST,    L"导出软件列表",   506, 26, 130, 30);
    GuiButton(panel, IDC_SM_APPWIZ,         L"程序和功能",     666, 26, 130, 30);

    ghResult = GuiGroup(panel, 0, L"结果列表", 12, 82, 1010, 300);
    lvResults = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL,
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT |
                                LVS_SHOWSELALWAYS,
                                GuiScale(26), GuiScale(108), GuiScale(982), GuiScale(258),
                                panel, (HMENU)(INT_PTR)LV_SM_RESULTS, NULL, NULL);
    SendMessageW(lvResults, WM_SETFONT, (WPARAM)GuiFont(), TRUE);
    ListView_SetExtendedListViewStyle(lvResults,
                                      LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    SmSetColumns();

    /* 操作日志（v0.0.18）：winget/Appx 过程输出；精简后扩展填补至页底 */
    hLogSm = GuiLog(panel, 0, 12, 390, 1010, 244);
}

void SoftMgrPage_Layout(int w, int h)
{
    MoveWindow(ghSearch,  GuiScale(12), GuiScale(8),   w - GuiScale(24), GuiScale(64),  TRUE);
    MoveWindow(ghResult,  GuiScale(12), GuiScale(82),  w - GuiScale(24), GuiScale(300), TRUE);
    MoveWindow(lvResults, GuiScale(26), GuiScale(108), w - GuiScale(52), GuiScale(258), TRUE);
    MoveWindow(hLogSm,    GuiScale(12), GuiScale(390), w - GuiScale(24), GuiScale(244), TRUE);
}

void SoftMgrPage_Command(int id, int code)
{
    if (code != BN_CLICKED) return;

    switch (id) {
    case IDC_SM_LIST_INSTALLED:
        StartSm(ListInstalledWorker, NULL);
        break;

    case IDC_SM_APPX_UNINSTALL: {
        /* 配置驱动（v0.0.28）：读取 config.ini [appx] apps 清单批量卸载 */
        WCHAR list[4096], msg[2048];
        AppxUninstallParams* up;
        int i, len;

        IniGetStr(L"appx", L"apps", L"", list, 4096);
        up = (AppxUninstallParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                             sizeof(AppxUninstallParams));
        if (!up) return;
        AppxParseConfigList(list, up);
        if (up->count == 0) {
            HeapFree(GetProcessHeap(), 0, up);
            MessageBoxW(pnl,
                L"未配置要卸载的 Appx 应用。\n"
                L"请在 Config\\config.ini 的 [appx] 节 apps= 中填写应用清单，\n"
                L"多个名称用逗号分隔（如 apps=Microsoft.BingWeather,Microsoft.News），\n"
                L"保存后重新点击本按钮。",
                APP_TITLE, MB_ICONINFORMATION);
            break;
        }
        StringCchPrintfW(msg, 2048,
            L"将按 Config 清单卸载以下 %d 个 Appx 应用（对当前登录用户生效，未安装的自动跳过）：\r\n\r\n",
            up->count);
        len = (int)wcslen(msg);
        for (i = 0; i < up->count; i++) {
            WCHAR line[160];
            StringCchPrintfW(line, 160, L"· %s\r\n", up->names[i]);
            if (len + wcslen(line) >= 2000) {
                StringCchCatW(msg, 2048, L"· ……\r\n");
                break;
            }
            StringCchCatW(msg, 2048, line);
            len = (int)wcslen(msg);
        }
        StringCchCatW(msg, 2048, L"\r\n删除后不可恢复，确定执行吗？");
        if (MessageBoxW(pnl, msg, L"确认卸载", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            HeapFree(GetProcessHeap(), 0, up);
            return;
        }
        StartSm(AppxUninstallWorker, up);
        break;
    }

    case IDC_SM_UNBLOCK: {
        UnblockParams* up;
        WCHAR dir[MAX_PATH];

        if (!PickFolderT(pnl, L"选择要解除锁定的目录（含子目录，如共享盘\\软件包 或 本地下载目录）",
                         dir, MAX_PATH)) return;
        if (MessageBoxW(pnl,
                L"将递归解除该目录（含子目录）全部文件的 NTFS 网络来源标记，"
                L"文件内容不变，确定吗？",
                L"确认解除锁定", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) { return; }
        up = (UnblockParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(UnblockParams));
        if (!up) return;
        StrCopy(up->path, MAX_PATH, dir);
        StartSm(UnblockWorker, up);
        break;
    }

    case IDC_SM_EXPORT_LIST:
        StartSm(ExportListWorker, NULL);
        break;

    case IDC_SM_APPWIZ: {
        /* appwiz.cpl 经 control.exe 宿主启动：提权进程直接 ShellExecute .cpl 在 Win11 上报错误 31 */
        HINSTANCE h = ShellOpenSys(pnl, L"control.exe", L"appwiz.cpl");
        SetActiveLog(hLogSm);
        if ((INT_PTR)h <= 32)
            PostLog(L"× 无法打开\"程序和功能\"（appwiz.cpl，错误 %d）。", (int)(INT_PTR)h);
        else
            PostLog(L"√ 已打开\"程序和功能\"（appwiz.cpl）");
        break;
    }
    }
}
