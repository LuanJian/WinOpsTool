/* 驱动管理页（v0.0.39，参考 DriverPE DrvMgr 的本机驱动管理思路）：
 * 1) 设备/驱动枚举：SetupDi* 遍历在用设备，按类筛选，读设备驱动注册表键取
 *    驱动版本/日期/来源（oemXX.inf），异常设备（CM_Get_DevNode_Status 的
 *    DN_HAS_PROBLEM）红色显示；选中的设备经 System32 的 rundll32 直接弹属性。
 * 2) 第三方驱动包：枚举 %WINDIR%\INF\oem*.inf（oem 前缀即第三方包），Setup API
 *    读 Version 节取提供程序/版本/日期；卸载走 pnputil /delete-driver，
 *    卸载前先用 pnputil /export-driver 备份到 Backup\Drv\，备份失败不卸载。
 */
#include <windows.h>
#include <commctrl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <strsafe.h>
#include "util.h"
#include "config.h"
#include "gui.h"
#include "pages.h"

enum {
    IDC_DRV_REFRESH = ID_DRV_BASE,
    IDC_DRV_PACKAGES,
    IDC_DRV_PROPS,
    IDC_DRV_UNINSTALL,
    IDC_DRV_CLASS,
    IDC_DRV_EXPORT = ID_DRV_BASE + 6,   /* +5 是 LBX_DRV_LIST（util.h） */
    IDC_DRV_IMPORT
};
/* LBX_DRV_LIST 定义在 util.h（ID_DRV_BASE + 5，main.c 自绘分发用） */

static HWND pnl, lbxDrv, cmbClass;
static int  g_mode;   /* 0=设备列表 1=驱动包列表 */

typedef struct {
    int   isPkg;
    int   problem;          /* 设备状态异常（DN_HAS_PROBLEM） */
    DWORD problemCode;
    WCHAR dev[160];         /* 设备名 / 包提供程序 */
    WCHAR cls[64];          /* 设备类 / 包类描述 */
    WCHAR ver[64];
    WCHAR date[40];
    WCHAR inf[64];          /* 来源 oemXX.inf */
    WCHAR instance[300];    /* 设备实例 ID（打开属性用） */
} DrvItem;

/* 类别筛选：与下拉框一一对应 */
static const struct { const WCHAR* label; const WCHAR* classes; int problemOnly; } DRV_CLASSES[] = {
    { L"全部设备",   NULL,                              0 },
    { L"仅异常设备", NULL,                              1 },
    { L"显示",       L"Display",                        0 },
    { L"网络",       L"Net",                            0 },
    { L"存储",       L"DiskDrive;SCSIAdapter",          0 },
    { L"音频",       L"Media",                          0 },
    { L"蓝牙",       L"Bluetooth",                      0 },
    { L"HID 输入",   L"HIDClass;Keyboard;Mouse",        0 },
    { L"USB",        L"USB",                            0 },
    { L"其他",       L"",                               0 }
};

static BOOL ClassInList(const WCHAR* cls, const WCHAR* list)
{
    const WCHAR* p = list;
    size_t len;
    if (!list || !list[0]) return FALSE;
    len = wcslen(cls);
    while (*p) {
        const WCHAR* sep = wcschr(p, L';');
        size_t seg = sep ? (size_t)(sep - p) : wcslen(p);
        if (seg == len && _wcsnicmp(p, cls, len) == 0) return TRUE;
        if (!sep) break;
        p = sep + 1;
    }
    return FALSE;
}

static void DrvClearList(void)
{
    int i, n = (int)SendMessageW(lbxDrv, LB_GETCOUNT, 0, 0);
    for (i = 0; i < n; i++) {
        DrvItem* it = (DrvItem*)(INT_PTR)SendMessageW(lbxDrv, LB_GETITEMDATA, i, 0);
        if (it) HeapFree(GetProcessHeap(), 0, it);
    }
    SendMessageW(lbxDrv, LB_RESETCONTENT, 0, 0);
}

static void DrvAddItem(DrvItem* it, const WCHAR* line)
{
    int idx;
    if (!it) return;
    idx = (int)SendMessageW(lbxDrv, LB_ADDSTRING, 0, (LPARAM)line);
    if (idx >= 0)
        SendMessageW(lbxDrv, LB_SETITEMDATA, idx, (LPARAM)(INT_PTR)it);
    else
        HeapFree(GetProcessHeap(), 0, it);
}

static const WCHAR* ProblemText(DWORD code, WCHAR* buf, size_t cap)
{
    switch (code) {
    case 22: StrCopy(buf, cap, L"已禁用");      break;
    case 28: StrCopy(buf, cap, L"驱动未安装");  break;
    case 31: StrCopy(buf, cap, L"驱动工作异常"); break;
    case 45: StrCopy(buf, cap, L"设备未连接");  break;
    default: StringCchPrintfW(buf, cap, L"错误码 %lu", (unsigned long)code); break;
    }
    return buf;
}

static BOOL DevPropStr(HDEVINFO h, SP_DEVINFO_DATA* dd, DWORD prop, WCHAR* out, size_t cap)
{
    WCHAR buf[512];
    DWORD type = 0, need = sizeof(buf);
    out[0] = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(h, dd, prop, &type, (BYTE*)buf, need, &need))
        return FALSE;
    if (type != REG_SZ && type != REG_EXPAND_SZ) return FALSE;
    StrCopy(out, cap, buf);
    return out[0] != 0;
}

static BOOL DevDateStr(const BYTE* raw, DWORD sz, WCHAR* out, size_t cap)
{
    FILETIME ft;
    SYSTEMTIME st;
    if (sz != sizeof(ft)) return FALSE;
    memcpy(&ft, raw, sizeof(ft));
    if (!FileTimeToSystemTime(&ft, &st)) return FALSE;
    StringCchPrintfW(out, cap, L"%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
    return TRUE;
}

static BOOL DevRegStr(HKEY k, const WCHAR* name, WCHAR* out, size_t cap)
{
    DWORD sz = (DWORD)(cap * sizeof(WCHAR)), type = 0;
    out[0] = 0;
    if (RegQueryValueExW(k, name, NULL, &type, (BYTE*)out, &sz) != ERROR_SUCCESS)
        return FALSE;
    return (type == REG_SZ || type == REG_EXPAND_SZ) && out[0] != 0;
}

static void EnumDevicesWorker(void* pv)
{
    int filter = *(int*)pv;
    HeapFree(GetProcessHeap(), 0, pv);

    DrvClearList();
    g_mode = 0;
    PostLog(L"—— 枚举本机设备（类别：%s）——", DRV_CLASSES[filter].label);

    {
        HDEVINFO h = SetupDiGetClassDevsW(NULL, NULL, NULL,
                                          DIGCF_PRESENT | DIGCF_ALLCLASSES);
        SP_DEVINFO_DATA dd;
        int idx = 0, shown = 0, problems = 0;

        if (h == INVALID_HANDLE_VALUE) {
            PostLog(L"× 枚举失败（错误 %lu）。", GetLastError());
            PostDone(FALSE, L"设备枚举失败");
            return;
        }
        dd.cbSize = sizeof(dd);
        while (SetupDiEnumDeviceInfo(h, idx, &dd) && idx < 4000) {
            DrvItem* it;
            WCHAR line[560];
            WCHAR cls[80], guid[80], inst[300], name[160], mfg[160];
            DWORD status = 0, problem = 0;
            BOOL hasProblem = FALSE;
            HKEY dk;

            idx++;
            if (!DevPropStr(h, &dd, SPDRP_CLASS, cls, 80)) cls[0] = 0;
            DevPropStr(h, &dd, SPDRP_CLASSGUID, guid, 80);
            if (!DevPropStr(h, &dd, SPDRP_FRIENDLYNAME, name, 160))
                DevPropStr(h, &dd, SPDRP_DEVICEDESC, name, 160);
            DevPropStr(h, &dd, SPDRP_MFG, mfg, 160);
            inst[0] = 0;
            SetupDiGetDeviceInstanceIdW(h, &dd, inst, 300, NULL);
            if (!name[0]) StrCopy(name, 160, L"（未知设备）");

            if (CM_Get_DevNode_Status(&status, &problem, dd.DevInst, 0) == CR_SUCCESS)
                hasProblem = (status & DN_HAS_PROBLEM) != 0;

            /* 类别筛选 */
            if (DRV_CLASSES[filter].problemOnly) {
                if (!hasProblem) continue;
            } else if (DRV_CLASSES[filter].classes) {
                if (!cls[0] || !ClassInList(cls, DRV_CLASSES[filter].classes)) continue;
            } else if (filter == (int)(sizeof(DRV_CLASSES) / sizeof(DRV_CLASSES[0])) - 1) {
                /* 其他：不属于前面任何常用类 */
                static const WCHAR* KNOWN[] = { L"Display", L"Net", L"DiskDrive",
                    L"SCSIAdapter", L"Media", L"Bluetooth", L"HIDClass",
                    L"Keyboard", L"Mouse", L"USB" };
                int ki, hit = 0;
                for (ki = 0; ki < (int)(sizeof(KNOWN) / sizeof(KNOWN[0])); ki++)
                    if (cls[0] && _wcsicmp(cls, KNOWN[ki]) == 0) { hit = 1; break; }
                if (hit) continue;
            }

            it = (DrvItem*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DrvItem));
            if (!it) break;
            it->problem = hasProblem;
            it->problemCode = problem;
            StrCopy(it->dev, 160, name);
            StrCopy(it->cls, 64, cls[0] ? cls : L"?");
            StrCopy(it->instance, 300, inst);

            /* 驱动信息（设备驱动键：Control\Class\{guid}\00xx） */
            dk = SetupDiOpenDevRegKey(h, &dd, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
            if (dk != INVALID_HANDLE_VALUE) {
                DWORD dsz = 8, dtype = 0;
                BYTE dateRaw[8];
                WCHAR prov[128], ver[64], inf[64], date[40];
                prov[0] = ver[0] = inf[0] = date[0] = 0;
                DevRegStr(dk, L"ProviderName", prov, 128);
                DevRegStr(dk, L"DriverVersion", ver, 64);
                DevRegStr(dk, L"InfPath", inf, 64);
                if (RegQueryValueExW(dk, L"DriverDate", NULL, &dtype, dateRaw, &dsz)
                        == ERROR_SUCCESS && dtype == REG_BINARY)
                    DevDateStr(dateRaw, dsz, date, 40);
                StrCopy(it->ver, 64, ver);
                StrCopy(it->date, 40, date);
                StrCopy(it->inf, 64, inf);
                RegCloseKey(dk);
            }

            if (it->problem) problems++;
            if (hasProblem) {
                WCHAR pt[40];
                StringCchPrintfW(line, 560, L"[异常-%s] %s（%s）%s%s",
                                 ProblemText(problem, pt, 40), name, it->cls,
                                 it->ver[0] ? L"｜驱动：" : L"｜无驱动",
                                 it->ver[0] ? it->ver : L"");
            } else {
                StringCchPrintfW(line, 560, L"%s（%s）%s%s%s%s",
                                 name, it->cls,
                                 it->ver[0] ? L"｜驱动：" : L"｜无驱动",
                                 it->ver[0] ? it->ver : L"",
                                 it->date[0] ? L"（" : L"",
                                 it->date[0] ? it->date : L"");
                if (it->date[0]) StringCchCatW(line, 560, L"）");
            }
            if (it->inf[0]) {
                StringCchCatW(line, 560, L"｜");
                StringCchCatW(line, 560, it->inf);
            }
            (void)mfg;
            DrvAddItem(it, line);
            shown++;
        }
        SetupDiDestroyDeviceInfoList(h);
        PostLog(L"√ 共 %d 个设备，其中异常 %d 个。", shown, problems);
        PostLog(L"● 选中设备后点【设备属性】可查看详情。");
        PostDone(TRUE, L"设备枚举完成");
    }
}

/* oem*.inf 的 Version 节读取：Provider / DriverVer（"MM/DD/YYYY,ver"）/ ClassGUID */
static void PkgReadInf(const WCHAR* path, WCHAR* provider, size_t provCap,
                       WCHAR* ver, size_t verCap, WCHAR* date, size_t dateCap,
                       WCHAR* clsDesc, size_t clsCap)
{
    HINF h = SetupOpenInfFileW(path, NULL, INF_STYLE_OLDNT | INF_STYLE_WIN4, NULL);
    DWORD need = 0;

    provider[0] = ver[0] = date[0] = clsDesc[0] = 0;
    if (h == INVALID_HANDLE_VALUE) return;

    {
        WCHAR buf[256];
        if (SetupGetLineTextW(NULL, h, L"Version", L"Provider", buf, 256, &need))
            StrCopy(provider, provCap, buf);
        if (SetupGetLineTextW(NULL, h, L"Version", L"DriverVer", buf, 256, &need) && buf[0]) {
            /* 格式 "MM/DD/YYYY,ver"：逗号前日期重排为 YYYY-MM-DD */
            const WCHAR* comma = wcschr(buf, L',');
            WCHAR dpart[32];
            size_t dlen = comma ? (size_t)(comma - buf) : wcslen(buf);
            if (dlen > 31) dlen = 31;
            memcpy(dpart, buf, dlen * sizeof(WCHAR));
            dpart[dlen] = 0;
            {
                WCHAR* t1, *t2, *t3, *state = NULL;
                t1 = wcstok(dpart, L"/", &state);
                t2 = t1 ? wcstok(NULL, L"/", &state) : NULL;
                t3 = t2 ? wcstok(NULL, L"/", &state) : NULL;
                if (t1 && t2 && t3)
                    StringCchPrintfW(date, dateCap, L"%s-%02s-%02s", t3, t1, t2);
                else
                    StrCopy(date, dateCap, dpart);
            }
            if (comma && comma[1])
                StrCopy(ver, verCap, comma + 1);
        }
        if (SetupGetLineTextW(NULL, h, L"Version", L"ClassGUID", buf, 256, &need) &&
            buf[0] == L'{') {
            GUID g;
            if (CLSIDFromString(buf, &g) == S_OK) {
                if (!SetupDiGetClassDescriptionW(&g, clsDesc, (DWORD)clsCap, &need))
                    StrCopy(clsDesc, clsCap, buf);
            }
        }
    }
    SetupCloseInfFile(h);
}

static void EnumPackagesWorker(void* pv)
{
    WCHAR winDir[MAX_PATH], infDir[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int shown = 0;

    (void)pv;
    DrvClearList();
    g_mode = 1;
    PostLog(L"—— 枚举第三方驱动包（Driver Store / oem*.inf）——");

    GetWindowsDirectoryW(winDir, MAX_PATH);
    StringCchPrintfW(infDir, MAX_PATH, L"%s\\INF", winDir);
    StringCchPrintfW(pat, MAX_PATH, L"%s\\oem*.inf", infDir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        PostLog(L"× 未找到任何第三方驱动包（%s）。", pat);
        PostDone(TRUE, L"没有第三方驱动包");
        return;
    }
    do {
        DrvItem* it;
        WCHAR line[560], full[MAX_PATH];
        StringCchPrintfW(full, MAX_PATH, L"%s\\%s", infDir, fd.cFileName);
        it = (DrvItem*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DrvItem));
        if (!it) break;
        it->isPkg = 1;
        StrCopy(it->inf, 64, fd.cFileName);
        PkgReadInf(full, it->dev, 160, it->ver, 64, it->date, 40, it->cls, 64);
        StringCchPrintfW(line, 560, L"%s ｜ %s%s%s%s%s%s%s",
                         fd.cFileName,
                         it->dev[0] ? it->dev : L"（提供程序未知）",
                         it->cls[0] ? L" ｜ " : L"", it->cls,
                         it->ver[0] ? L" ｜ 驱动版本 " : L"", it->ver,
                         it->date[0] ? L"（" : L"", it->date);
        if (it->date[0]) StringCchCatW(line, 560, L"）");
        DrvAddItem(it, line);
        shown++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    PostLog(L"√ 共 %d 个第三方驱动包（微软自带驱动不带 oem 前缀，不在列表中）。", shown);
    PostLog(L"● 选中驱动包后点【卸载选中驱动包】——卸载前会自动备份到 Backup\\Drv\\。");
    PostDone(TRUE, L"驱动包枚举完成");
}

static int DrvSelItem(void)
{
    int sel = (int)SendMessageW(lbxDrv, LB_GETCURSEL, 0, 0);
    if (sel < 0) return -1;
    return sel;
}

static void UninstallWorker(void* pv)
{
    WCHAR* inf = (WCHAR*)pv;   /* 仅 oemXX.inf 文件名 */
    WCHAR base[MAX_PATH], dir[MAX_PATH], cmd[2 * MAX_PATH], stamp[40];
    WCHAR* out = NULL;
    DWORD rc;
    SYSTEMTIME st;
    BOOL ok = FALSE;

    GetLocalTime(&st);
    StringCchPrintfW(stamp, 40, L"%04u%02u%02u-%02u%02u%02u",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    GetExeSubDir(base, MAX_PATH, L"Backup\\Drv");
    StringCchPrintfW(dir, MAX_PATH, L"%s\\%s-%s", base, inf, stamp);

    if (!CreateDirectoryW(base, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        PostLog(L"× 无法创建备份目录 %s。", base);
        PostDone(FALSE, L"卸载已中止（备份失败）");
        HeapFree(GetProcessHeap(), 0, inf);
        return;
    }
    if (!CreateDirectoryW(dir, NULL)) {
        PostLog(L"× 无法创建备份目录 %s。", dir);
        PostDone(FALSE, L"卸载已中止（备份失败）");
        HeapFree(GetProcessHeap(), 0, inf);
        return;
    }

    PostLog(L"—— 卸载驱动包 %s ——", inf);
    StringCchPrintfW(cmd, 2 * MAX_PATH, L"pnputil /export-driver \"%s\" \"%s\"", inf, dir);
    rc = RunCommandTimeout(cmd, 600000, &out);
    if (out) {
        if (out[0]) PostLogRaw(out);
        HeapFree(GetProcessHeap(), 0, out);
        out = NULL;
    }
    if (rc != 0) {
        PostLog(L"× 驱动包备份失败（退出码 %lu），已中止卸载。未删除任何驱动。", rc);
        PostDone(FALSE, L"卸载已中止（备份失败）");
        HeapFree(GetProcessHeap(), 0, inf);
        return;
    }
    {
        /* INF 目录里的 oemXX.inf 一并留底，便于还原时核对 */
        WCHAR winDir[MAX_PATH], src[MAX_PATH], dst[MAX_PATH];
        GetWindowsDirectoryW(winDir, MAX_PATH);
        StringCchPrintfW(src, MAX_PATH, L"%s\\INF\\%s", winDir, inf);
        StringCchPrintfW(dst, MAX_PATH, L"%s\\%s", dir, inf);
        if (!CopyFileW(src, dst, TRUE))
            PostLog(L"● INF 目录的 %s 复制留底失败（错误 %lu），驱动包本体已备份。", inf, GetLastError());
    }
    PostLog(L"√ 已备份到：%s", dir);

    StringCchPrintfW(cmd, 2 * MAX_PATH, L"pnputil /delete-driver \"%s\" /uninstall /force", inf);
    rc = RunCommandTimeout(cmd, 600000, &out);
    if (out) {
        if (out[0]) PostLogRaw(out);
        HeapFree(GetProcessHeap(), 0, out);
    }
    if (rc != 0) {
        PostLog(L"× 卸载失败（退出码 %lu）。驱动包仍保留，可重试或改用设备管理器。", rc);
        PostDone(FALSE, L"驱动包卸载失败");
    } else {
        ok = TRUE;
        PostLog(L"√ 卸载完成。相关设备将在重新插拔/重启后使用默认驱动。");
        PostLog(L"● 如需还原：重新安装 %s 目录下的驱动包即可。", dir);
        PostDone(TRUE, L"驱动包卸载完成");
    }
    (void)ok;
    HeapFree(GetProcessHeap(), 0, inf);
}

static void DrvExportWorker(void* pv)
{
    WCHAR* dir = (WCHAR*)pv;
    WCHAR cmd[2 * MAX_PATH];
    WCHAR* out = NULL;
    DWORD rc;

    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        WCHAR sys[512];
        SysErrText(GetLastError(), sys, 512);
        PostLog(L"× 无法创建导出目录：%s（%s）", dir, sys);
        PostDone(FALSE, L"驱动导出失败");
        HeapFree(GetProcessHeap(), 0, dir);
        return;
    }

    PostLog(L"—— 导出第三方驱动到：%s ——", dir);
    StringCchPrintfW(cmd, 2 * MAX_PATH, L"pnputil /export-driver * \"%s\"", dir);
    rc = RunCommandTimeout(cmd, 600000, &out);
    if (out) {
        if (out[0]) PostLogRaw(out);
        HeapFree(GetProcessHeap(), 0, out);
    }
    if (rc != 0) {
        PostLog(L"× 导出失败（退出码 %lu）。pnputil 需 Win10 1607 以上版本。", rc);
        PostDone(FALSE, L"驱动导出失败");
    } else {
        WCHAR body[600];
        PostLog(L"√ 导出完成。");
        StringCchPrintfW(body, 600, L"驱动备份目录：%s", dir);
        DeviceAppend(L"驱动导出（第三方驱动包）", body, NULL, 0);
        PostDone(TRUE, L"驱动导出完成");
    }
    HeapFree(GetProcessHeap(), 0, dir);
}

/* 递归统计目录（含子目录）中的 .inf 数量：pnputil /export-driver 为每个驱动建一个子目录 */
static int DrvCountInf(const WCHAR* dir, int depth)
{
    WCHAR pat[MAX_PATH], sub[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int n = 0;

    if (depth > 16) return 0;
    StringCchPrintfW(pat, MAX_PATH, L"%s\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        const WCHAR* ext;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            if (StringCchPrintfW(sub, MAX_PATH, L"%s\\%s", dir, fd.cFileName) != S_OK) continue;
            n += DrvCountInf(sub, depth + 1);
            continue;
        }
        ext = wcsrchr(fd.cFileName, L'.');
        if (ext && !_wcsicmp(ext, L".inf")) n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

/* 目录安装核心：顶层有 .inf 直接装，否则查子目录加 /subdirs（兼容“驱动导出”目录结构）
 * 返回 0=成功，1=无驱动包，2=安装失败 */
static int DrvInstallFromDir(const WCHAR* dir)
{
    WCHAR cmd[2 * MAX_PATH];
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE hFind;
    int topInf, subInf;
    WCHAR* out = NULL;
    DWORD rc;

    StringCchPrintfW(pattern, MAX_PATH, L"%s\\*.inf", dir);
    hFind = FindFirstFileW(pattern, &fd);
    topInf = (hFind != INVALID_HANDLE_VALUE);
    if (topInf) FindClose(hFind);
    /* 顶层无 .inf 时查子目录：有则加 /subdirs 递归安装 */
    subInf = topInf ? 0 : DrvCountInf(dir, 0);
    if (!topInf && subInf <= 0) {
        PostLog(L"× 该目录及其子目录下没有驱动包（.inf 文件）：%s", dir);
        return 1;
    }

    if (!topInf) {
        PostLog(L"● 顶层无 .inf，子目录中找到 %d 个驱动包，递归安装。", subInf);
        PostLog(L"—— 安装驱动包（来源：%s，含子目录）——", dir);
        StringCchPrintfW(cmd, 2 * MAX_PATH, L"pnputil /add-driver \"%s\\*.inf\" /subdirs /install", dir);
    } else {
        PostLog(L"—— 安装驱动包（来源：%s）——", dir);
        StringCchPrintfW(cmd, 2 * MAX_PATH, L"pnputil /add-driver \"%s\\*.inf\" /install", dir);
    }
    rc = RunCommandTimeout(cmd, 600000, &out);
    if (out) {
        if (out[0]) PostLogRaw(out);
        HeapFree(GetProcessHeap(), 0, out);
    }
    if (rc != 0) {
        PostLog(L"× 部分驱动安装失败（退出码 %lu），详见上方输出。", rc);
        return 2;
    }
    return 0;
}

static void DrvImportWorker(void* pv)
{
    WCHAR* dir = (WCHAR*)pv;
    int rc = DrvInstallFromDir(dir);
    if (rc == 0) {
        PostLog(L"√ 安装完成。");
        PostDone(TRUE, L"驱动导入完成");
    } else {
        PostDone(FALSE, rc == 1 ? L"驱动导入失败（无驱动包）" : L"驱动导入失败");
    }
    HeapFree(GetProcessHeap(), 0, dir);
}

/* 递归删除目录树（仅用于本程序 Temp 目录下的驱动解压临时目录，跳过 reparse 点） */
static BOOL DrvDelTree(const WCHAR* dir, int depth)
{
    WCHAR sub[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    BOOL ok = TRUE;

    if (depth > 16) return FALSE;
    StringCchPrintfW(sub, MAX_PATH, L"%s\\*", dir);
    h = FindFirstFileW(sub, &fd);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (StringCchPrintfW(sub, MAX_PATH, L"%s\\%s", dir, fd.cFileName) != S_OK) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                ok &= RemoveDirectoryW(sub);
            else
                ok &= DrvDelTree(sub, depth + 1);
            continue;
        }
        ok &= DeleteFileW(sub);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    ok &= RemoveDirectoryW(dir);
    return ok;
}

/* 压缩包导入：zip 用系统自带 PowerShell Expand-Archive，cab 用 expand.exe（均为系统自带，
 * 不引入 7z/rar 依赖）；解压到 exe 目录 Temp\DrvImport-时间戳 后走目录安装流程 */
static void DrvImportArchiveWorker(void* pv)
{
    WCHAR* arc = (WCHAR*)pv;
    WCHAR base[MAX_PATH], dir[MAX_PATH], stamp[40], cmd[1200];
    const WCHAR* ext = wcsrchr(arc, L'.');
    BOOL isZip = ext && !_wcsicmp(ext, L".zip");
    BOOL isCab = ext && !_wcsicmp(ext, L".cab");
    SYSTEMTIME st;
    WCHAR* out = NULL;
    DWORD rc;
    int inf, inst;
    BOOL ok;

    if (!isZip && !isCab) {
        PostLog(L"× 仅支持 .zip / .cab 压缩包（7z/rar 请先解压成目录再导入）：%s", arc);
        PostDone(FALSE, L"驱动导入失败");
        HeapFree(GetProcessHeap(), 0, arc);
        return;
    }

    GetLocalTime(&st);
    StringCchPrintfW(stamp, 40, L"%04u%02u%02u-%02u%02u%02u",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    GetExeSubDir(base, MAX_PATH, L"Temp");
    CreateDirectoryW(base, NULL);
    /* 清理上次残留的临时目录（尽力而为） */
    {
        WCHAR old[MAX_PATH];
        WIN32_FIND_DATAW fd;
        HANDLE h;
        StringCchPrintfW(old, MAX_PATH, L"%s\\DrvImport-*", base);
        h = FindFirstFileW(old, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
                if (StringCchPrintfW(old, MAX_PATH, L"%s\\%s", base, fd.cFileName) == S_OK)
                    DrvDelTree(old, 0);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    StringCchPrintfW(dir, MAX_PATH, L"%s\\DrvImport-%s", base, stamp);
    if (!CreateDirectoryW(dir, NULL)) {
        PostLog(L"× 无法创建解压临时目录：%s", dir);
        PostDone(FALSE, L"驱动导入失败");
        HeapFree(GetProcessHeap(), 0, arc);
        return;
    }

    PostLog(L"—— 解压驱动压缩包：%s ——", arc);
    if (isZip) {
        WCHAR qArc[2 * MAX_PATH], qDir[2 * MAX_PATH];
        PsQuote(arc, qArc, 2 * MAX_PATH);
        PsQuote(dir, qDir, 2 * MAX_PATH);
        StringCchPrintfW(cmd, 1200,
            L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
            L"\"Expand-Archive -LiteralPath '%s' -DestinationPath '%s' -Force\"",
            qArc, qDir);
    } else {
        WCHAR expand[MAX_PATH];
        if (!SysDirFile(L"expand.exe", expand, MAX_PATH)) {
            PostLog(L"× 未找到系统自带 expand.exe。");
            PostDone(FALSE, L"驱动导入失败");
            HeapFree(GetProcessHeap(), 0, arc);
            return;
        }
        StringCchPrintfW(cmd, 1200, L"\"%s\" -F:* \"%s\" \"%s\"", expand, arc, dir);
    }
    rc = RunCommandTimeout(cmd, 600000, &out);
    if (out) {
        if (out[0]) PostLogRaw(out);
        HeapFree(GetProcessHeap(), 0, out);
        out = NULL;
    }
    if (rc != 0) {
        PostLog(L"× 解压失败（退出码 %lu）。zip 解压需系统自带 PowerShell 5.0 以上版本。", rc);
        PostDone(FALSE, L"驱动导入失败");
        HeapFree(GetProcessHeap(), 0, arc);
        return;
    }

    inf = DrvCountInf(dir, 0);
    if (inf <= 0) {
        PostLog(L"× 解压完成但没有找到 .inf 驱动包，请确认压缩包内容。");
        PostDone(FALSE, L"驱动导入失败（无驱动包）");
        HeapFree(GetProcessHeap(), 0, arc);
        return;
    }
    PostLog(L"√ 解压出 %d 个驱动包，开始安装。", inf);
    inst = DrvInstallFromDir(dir);
    ok = (inst == 0);
    if (ok) PostLog(L"√ 安装完成。");

    /* 清理临时目录（尽力而为，失败不影响结果） */
    if (!DrvDelTree(dir, 0))
        PostLog(L"● 临时目录清理失败（不影响导入结果）：%s", dir);

    PostDone(ok, ok ? L"驱动导入完成" : L"驱动导入失败");
    HeapFree(GetProcessHeap(), 0, arc);
}

/* 选驱动压缩包（zip/cab）；取消返回 FALSE，调用方回退到目录选择 */
static BOOL DrvPickArchive(HWND parent, WCHAR* buf, int cap)
{
    OPENFILENAMEW ofn;
    WCHAR file[MAX_PATH];
    static const WCHAR filter[] =
        L"驱动压缩包（.zip / .cab）\0*.zip;*.cab\0所有文件\0*.*\0";

    ZeroMemory(&ofn, sizeof(ofn));
    file[0] = 0;
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = parent;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) return FALSE;
    StringCchCopyW(buf, cap, file);
    return TRUE;
}

/* 备份根目录：exe 目录 Backup\<sub>，不存在则创建（与其它备份功能同一约定） */
static void DrvBkRoot(WCHAR* out, const WCHAR* sub)
{
    WCHAR root[MAX_PATH];
    GetExeDir(out, MAX_PATH);
    StringCchPrintfW(root, MAX_PATH, L"%s\\Backup", out);
    CreateDirectoryW(root, NULL);
    StringCchPrintfW(out, MAX_PATH, L"%s\\%s", root, sub);
    CreateDirectoryW(out, NULL);
}

/* 备份选择对话框初始目录：DrvBkRoot\<sub> 下最新的时间戳子目录，
 * 没有子目录时落在 DrvBkRoot\<sub> 本身。 */
static void DrvLatestBackupSub(const WCHAR* sub, WCHAR* out, size_t cap)
{
    WCHAR root[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    FILETIME ftBest;
    BOOL has = FALSE;

    DrvBkRoot(root, sub);
    StringCchPrintfW(pat, MAX_PATH, L"%s\\*", root);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                fd.cFileName[0] == L'.') continue;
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

void DrvPage_Init(HWND panel)
{
    int i;
    pnl = panel;
    g_mode = 0;

    cmbClass = GuiCombo(panel, IDC_DRV_CLASS, 70, 24, 140, GUI_CTL_H);
    for (i = 0; i < (int)(sizeof(DRV_CLASSES) / sizeof(DRV_CLASSES[0])); i++)
        SendMessageW(cmbClass, CB_ADDSTRING, 0, (LPARAM)DRV_CLASSES[i].label);
    SendMessageW(cmbClass, CB_SETCURSEL, 0, 0);
    GuiLabel(panel, 0, L"类别：", 28, 28, 40, GUI_CTL_H);

    GuiButton(panel, IDC_DRV_REFRESH,   L"刷新设备列表",     224, 24, 110, GUI_CTL_H);
    GuiButton(panel, IDC_DRV_PACKAGES,  L"枚举驱动包",       344, 24, 110, GUI_CTL_H);
    GuiButton(panel, IDC_DRV_PROPS,     L"设备属性",         464, 24, 100, GUI_CTL_H);
    GuiButton(panel, IDC_DRV_UNINSTALL, L"卸载选中驱动包",   574, 24, 140, GUI_CTL_H);
    GuiButton(panel, IDC_DRV_EXPORT,    L"导出本机驱动",     724, 24, 110, GUI_CTL_H);
    GuiButton(panel, IDC_DRV_IMPORT,    L"导入驱动包",       844, 24, 110, GUI_CTL_H);
    GuiLabel(panel, 0,
             L"设备状态异常以红色显示；驱动包=第三方 oem*.inf，卸载前自动备份到 Backup\\Drv\\，备份失败不卸载",
             224, 28, 0, GUI_CTL_H);

    lbxDrv = GuiList(panel, LBX_DRV_LIST, 12, 66, 1010, 250);
    /* 无独立日志区（v0.0.40）：操作日志统一输出到新机配置页日志区（驱动导出/导入同页） */
}

void DrvPage_Layout(int w, int h)
{
    MoveWindow(lbxDrv, GuiScale(12), GuiScale(66),
               w - GuiScale(24), h - GuiScale(78), TRUE);
}

static BOOL DrvStartWorker(WorkerFn fn, void* param)
{
    UiSetBusy(TRUE);
    SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)L"正在执行驱动管理操作...");
    if (!RunWorker(fn, param)) {
        if (param) HeapFree(GetProcessHeap(), 0, param);
        UiSetBusy(FALSE);
        MessageBoxW(pnl, L"启动操作线程失败。", APP_TITLE, MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

void DrvPage_Command(int id, int code)
{
    int sel;

    switch (id) {
    case IDC_DRV_REFRESH: {
        int* p;
        NewPcPage_ActivateLog();
        p = (int*)HeapAlloc(GetProcessHeap(), 0, sizeof(int));
        if (!p) return;
        *p = (int)SendMessageW(cmbClass, CB_GETCURSEL, 0, 0);
        if (*p < 0) *p = 0;
        DrvStartWorker(EnumDevicesWorker, p);
        break;
    }

    case IDC_DRV_PACKAGES:
        NewPcPage_ActivateLog();
        DrvStartWorker(EnumPackagesWorker, NULL);
        break;

    case IDC_DRV_PROPS: {
        DrvItem* it;
        WCHAR params[400];
        HINSTANCE h;
        NewPcPage_ActivateLog();
        sel = DrvSelItem();
        if (sel < 0) {
            MessageBoxW(pnl, L"请先在列表中选中一个设备。", APP_TITLE, MB_ICONINFORMATION);
            break;
        }
        it = (DrvItem*)(INT_PTR)SendMessageW(lbxDrv, LB_GETITEMDATA, sel, 0);
        if (!it || it->isPkg || !it->instance[0]) {
            MessageBoxW(pnl, L"该条目不是本机设备（或无设备实例 ID）。", APP_TITLE, MB_ICONINFORMATION);
            break;
        }
        StringCchPrintfW(params, 400,
                         L"devmgr.dll,DeviceProperties_RunDLL /DeviceID \"%s\"", it->instance);
        h = ShellOpenSys(pnl, L"rundll32.exe", params);
        if ((INT_PTR)h <= 32)
            PostLog(L"× 无法打开设备属性（错误 %d）。", (int)(INT_PTR)h);
        break;
    }

    case IDC_DRV_UNINSTALL: {
        DrvItem* it;
        WCHAR* inf;
        WCHAR msg[600];
        NewPcPage_ActivateLog();
        sel = DrvSelItem();
        if (sel < 0) {
            MessageBoxW(pnl, L"请先在列表中选中一个驱动包（先点【枚举驱动包】）。", APP_TITLE, MB_ICONINFORMATION);
            break;
        }
        it = (DrvItem*)(INT_PTR)SendMessageW(lbxDrv, LB_GETITEMDATA, sel, 0);
        if (!it || !it->isPkg) {
            MessageBoxW(pnl, L"选中的不是驱动包。请先点【枚举驱动包】再选择。", APP_TITLE, MB_ICONINFORMATION);
            break;
        }
        StringCchPrintfW(msg, 600,
            L"将卸载驱动包：%s\n\n"
            L"卸载前会先备份到 Backup\\Drv\\（备份失败则中止）。\n"
            L"正在使用该驱动的设备会退回系统默认驱动，可能需要重启。\n\n"
            L"确定继续吗？", it->inf);
        if (MessageBoxW(pnl, msg, L"确认卸载驱动包", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            PostLog(L"● 已取消卸载。");
            break;
        }
        inf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 64 * sizeof(WCHAR));
        if (!inf) return;
        StrCopy(inf, 64, it->inf);
        DrvStartWorker(UninstallWorker, inf);
        break;
    }

    case IDC_DRV_CLASS:
        if (code == CBN_SELCHANGE) {
            /* 换类别即刷新设备列表 */
            int* p = (int*)HeapAlloc(GetProcessHeap(), 0, sizeof(int));
            if (!p) return;
            *p = (int)SendMessageW(cmbClass, CB_GETCURSEL, 0, 0);
            if (*p < 0) *p = 0;
            DrvStartWorker(EnumDevicesWorker, p);
        }
        break;

    case IDC_DRV_EXPORT: {
        WCHAR dir[MAX_PATH], host[64], msg[MAX_PATH + 300];
        WCHAR* p;
        DWORD hn = 64;
        SYSTEMTIME st;

        NewPcPage_ActivateLog();
        DrvBkRoot(dir, L"Driver");
        GetComputerNameExW(ComputerNameNetBIOS, host, &hn);
        GetLocalTime(&st);
        StringCchPrintfW(dir, MAX_PATH, L"%s\\%s_%04u%02u%02u_%02u%02u%02u",
                         dir, host, st.wYear, st.wMonth, st.wDay,
                         st.wHour, st.wMinute, st.wSecond);
        StringCchPrintfW(msg, MAX_PATH + 300,
            L"将导出本机的全部第三方驱动到：\n%s\n\n"
            L"微软签名驱动不导出（体积可控），目录可整个拷到 U 盘。\n确定继续吗？", dir);
        if (MessageBoxW(pnl, msg, L"确认驱动导出", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
            return;
        p = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (wcslen(dir) + 1) * sizeof(WCHAR));
        if (!p) return;
        StrCopy(p, wcslen(dir) + 1, dir);
        DrvStartWorker(DrvExportWorker, p);
        break;
    }

    case IDC_DRV_IMPORT: {
        WCHAR sel[MAX_PATH];
        WCHAR dir[MAX_PATH];
        WCHAR* p;

        NewPcPage_ActivateLog();
        /* 先尝试选压缩包（zip/cab），取消则回退到目录选择流程 */
        if (DrvPickArchive(pnl, sel, MAX_PATH)) {
            const WCHAR* ext = wcsrchr(sel, L'.');
            if (ext && (!_wcsicmp(ext, L".zip") || !_wcsicmp(ext, L".cab"))) {
                p = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (wcslen(sel) + 1) * sizeof(WCHAR));
                if (!p) return;
                StrCopy(p, wcslen(sel) + 1, sel);
                if (MessageBoxW(pnl,
                        L"将解压该压缩包并安装其中的全部驱动包（.inf），\n"
                        L"安装过程会自动匹配已连接的设备。\n确定继续吗？",
                        L"确认驱动导入（压缩包）", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
                    HeapFree(GetProcessHeap(), 0, p);
                    return;
                }
                DrvStartWorker(DrvImportArchiveWorker, p);
                break;
            }
            MessageBoxW(pnl, L"仅支持 .zip / .cab 压缩包（7z/rar 请先解压成目录再导入）。",
                        APP_TITLE, MB_ICONINFORMATION);
            return;
        }

        DrvLatestBackupSub(L"Driver", dir, MAX_PATH);
        if (!PickFolderTAt(pnl, L"选择驱动备份所在的文件夹（含 .inf 驱动包，可含子目录）",
                           dir, dir, MAX_PATH)) return;
        p = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (wcslen(dir) + 1) * sizeof(WCHAR));
        if (!p) return;
        StrCopy(p, wcslen(dir) + 1, dir);
        if (MessageBoxW(pnl,
                L"将安装该目录下的全部驱动包（.inf），并自动匹配已连接的设备。\n确定继续吗？",
                L"确认驱动导入", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
        DrvStartWorker(DrvImportWorker, p);
        break;
    }
    }
}

void DrvPage_DrawItem(const DRAWITEMSTRUCT* di)
{
    DrvItem* it = (DrvItem*)(INT_PTR)di->itemData;
    BOOL selected = (di->itemState & ODS_SELECTED) != 0;
    COLORREF bg = selected ? RGB(0, 120, 215) : RGB(255, 255, 255);
    COLORREF fg;
    WCHAR txt[600];
    HBRUSH br;
    HFONT of;

    if (it && it->problem)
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
}
