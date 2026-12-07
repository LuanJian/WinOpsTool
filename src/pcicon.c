#ifndef _WIN32_IE
#define _WIN32_IE 0x0501   /* 启用 SHChangeNotify 等高版本 Shell API 声明 */
#endif
#include <windows.h>
#include <commctrl.h>
#include <strsafe.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <objbase.h>
#include "util.h"
#include "gui.h"
#include "pages.h"

/* 此电脑图标管理（v0.0.33，复刻开源工具 MyComputerManager 的注册表机制，代码自写）：
 * ① 扫描 HKCU/HKLM ...Explorer\{MyComputer,Desktop}\NameSpace（含 NameSpaceDisabled
 *    与 DelegateFolders 子组）下的 CLSID 项，名称经 HKCU→HKLM Classes 解析，
 *    经 Classes 所在位置区分第三方/系统；
 * ② 隐藏 = CLSID 子键移入 NameSpaceDisabled（Explorer 只读 NameSpace，移走即消失）；
 *    恢复 = 移回；全程可逆不删除；
 * ③ 添加自定义项 = HKCU Classes 新建 CLSID（DefaultIcon + Shell\Open\Command）
 *    并在 HKCU MyComputer\NameSpace 登记，仅用户级注册表，安全可删。 */

#define PCI_W 660
#define PCI_H 500

enum {
    PCI_LST = 100,
    PCI_BTN_SCAN,
    PCI_BTN_HIDE,
    PCI_BTN_SHOW,
    PCI_BTN_ADD,
    PCI_LOG
};

enum {
    PCA_EDT_NAME = 200,
    PCA_EDT_TARGET,
    PCA_EDT_ICON,
    PCA_EDT_DESC,
    PCA_BTN_TARGET,
    PCA_BTN_ICON,
    PCA_BTN_OK,
    PCA_BTN_CANCEL
};

typedef struct {
    WCHAR clsid[80];
    WCHAR name[128];
    HKEY  root;          /* Namespace 项所在 hive（HKCU/HKLM） */
    WCHAR parent[320];   /* Namespace(Disabled) 父键相对路径（登录用户项含 HKEY_USERS\\<SID> 前缀） */
    BOOL  desktop;       /* TRUE=侧边栏（Desktop），FALSE=此电脑 */
    BOOL  disabled;      /* 当前在 NameSpaceDisabled 中 */
    BOOL  third;         /* CLSID 注册在 HKCU Classes（第三方） */
} PciItem;

static PciItem* g_items = NULL;
static int g_count = 0, g_cap = 0;
static HWND g_wnd, g_lst, g_log;

static const WCHAR* PCI_TYPE_MYPC = L"MyComputer";
static const WCHAR* PCI_TYPE_DESK = L"Desktop";

static void PciFreeItems(void)
{
    if (g_items) HeapFree(GetProcessHeap(), 0, g_items);
    g_items = NULL;
    g_count = g_cap = 0;
}

static void PciLog(const WCHAR* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    {
        WCHAR buf[1024];
        StringCchVPrintfW(buf, 1024, fmt, ap);
        LogDirect(g_log, L"%s", buf);
    }
    va_end(ap);
}

/* 解析 CLSID 显示名称：HKCU Classes（第三方）→ HKLM Classes（64/32 位，系统） */
static BOOL PciClsName(const WCHAR* clsid, WCHAR* out, int cap, BOOL* third)
{
    static const struct { HKEY root; DWORD wow; BOOL third; } tries[] = {
        { HKEY_CURRENT_USER, 0,                  TRUE  },
        { HKEY_LOCAL_MACHINE, 0,                 FALSE },
        { HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY,   FALSE }
    };
    int i;

    for (i = 0; i < 3; i++) {
        HKEY k, ck;
        WCHAR sz[256];
        DWORD t, n = sizeof(sz);
        if (        RegOpenKeyExW(tries[i].root, L"Software\\Classes\\CLSID", 0,
                          KEY_QUERY_VALUE | tries[i].wow, &ck) != ERROR_SUCCESS)
            continue;
        if (RegOpenKeyExW(ck, clsid, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            LONG r = RegQueryValueExW(k, NULL, NULL, &t, (BYTE*)sz, &n);
            RegCloseKey(k);
            RegCloseKey(ck);
            if ((r == ERROR_SUCCESS) && (t == REG_SZ || t == REG_EXPAND_SZ) && sz[0]) {
                StrCopy(out, cap, sz);
                *third = tries[i].third;
                return TRUE;
            }
            *third = tries[i].third;
            return TRUE;   /* 键存在但无名：调用方按 CLSID 显示 */
        }
        RegCloseKey(ck);
    }
    return FALSE;
}

static void PciAddItem(const WCHAR* clsid, const WCHAR* name, HKEY root,
                       const WCHAR* parent, BOOL desktop, BOOL disabled, BOOL third)
{
    PciItem* it;

    if (g_count >= g_cap) {
        int ncap = g_cap ? g_cap * 2 : 32;
        PciItem* nb = (PciItem*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                          ncap * sizeof(PciItem));
        if (!nb) return;
        if (g_items) {
            memcpy(nb, g_items, g_count * sizeof(PciItem));
            HeapFree(GetProcessHeap(), 0, g_items);
        }
        g_items = nb;
        g_cap = ncap;
    }
    it = &g_items[g_count++];
    ZeroMemory(it, sizeof(*it));
    StrCopy(it->clsid, 80, clsid);
    StrCopy(it->name, 128, name);
    it->root = root;
    StrCopy(it->parent, 320, parent);
    it->desktop = desktop;
    it->disabled = disabled;
    it->third = third;
}

static void PciScanOne(HKEY root, const WCHAR* type, const WCHAR* sub,
                       BOOL desktop, BOOL disabled)
{
    WCHAR path[320], parent[320], sid[64];
    HKEY k;
    DWORD vi = 0;

    StringCchPrintfW(parent, 320,
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\%s\\NameSpace%s",
        type, disabled ? L"Disabled" : L"");
    StringCchPrintfW(path, 320, L"%s%s", parent, sub);
    if (root == HKEY_CURRENT_USER) {
        /* 提权运行时 HKCU 可能是管理员账户而非登录用户：登录用户的项按 HKEY_USERS\\<SID> 访问 */
        WCHAR full[320];
        if (LoggedUserSidText(sid, 64) &&
            StringCchPrintfW(full, 320, L"%s\\%s", sid, path) == S_OK) {
            root = HKEY_USERS;
            StringCchCopyW(path, 320, full);
            StringCchCopyW(parent, 320, full);
        }
    }
    if (RegOpenKeyExW(root, path, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return;

    for (;;) {
        WCHAR clsid[80], name[128], shown[128];
        DWORD sz = 80;
        LONG r = RegEnumKeyExW(k, vi++, clsid, &sz, NULL, NULL, NULL, NULL);
        BOOL third = FALSE;

        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r == ERROR_MORE_DATA) { StringCchPrintfW(clsid, 80, L"?"); }
        else if (r != ERROR_SUCCESS) break;
        if (clsid[0] != L'{') continue;   /* 只认 CLSID 项（跳过 DelegateFolders 等容器） */

        if (!PciClsName(clsid, name, 128, &third)) continue;
        if (!name[0]) StringCchCopyW(name, 128, clsid);
        StrCopy(shown, 128, name);
        PciAddItem(clsid, shown, root, path, desktop, disabled, third);
    }
    RegCloseKey(k);
}

static void PciScan(void)
{
    static const struct { const WCHAR* type; const WCHAR* sub; } sweeps[] = {
        { NULL, L"" },
        { NULL, L"\\DelegateFolders" }
    };
    int i, sysCnt = 0, thirdCnt = 0, hideCnt = 0;
    static const HKEY roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };

    ListView_DeleteAllItems(g_lst);
    PciFreeItems();

    for (i = 0; i < 2; i++) {
        const WCHAR* type = (i == 0) ? PCI_TYPE_MYPC : PCI_TYPE_DESK;
        BOOL desktop = (i == 1);
        int j;
        for (j = 0; j < 2; j++) {
            /* 侧边栏（Desktop）按原工具口径仅扫 HKCU */
            if (desktop && roots[j] == HKEY_LOCAL_MACHINE) continue;
            PciScanOne(roots[j], type, sweeps[0].sub, desktop, FALSE);
            PciScanOne(roots[j], type, sweeps[1].sub, desktop, FALSE);
            PciScanOne(roots[j], type, sweeps[0].sub, desktop, TRUE);
        }
    }

    for (i = 0; i < g_count; i++) {
        LVITEMW vi;
        PciItem* it = &g_items[i];
        WCHAR csSource[16], csWhere[16], csState[16];

        ZeroMemory(&vi, sizeof(vi));
        vi.mask = LVIF_TEXT | LVIF_PARAM;
        vi.iItem = ListView_GetItemCount(g_lst);
        vi.pszText = it->name;
        vi.lParam = (LPARAM)i;
        {
            int idx = (int)SendMessageW(g_lst, LVM_INSERTITEM, 0, (LPARAM)&vi);
            if (idx < 0) continue;
            StringCchPrintfW(csSource, 16, it->third ? L"第三方" : L"系统");
            ListView_SetItemText(g_lst, idx, 1, (LPWSTR)it->clsid);
            ListView_SetItemText(g_lst, idx, 2, csSource);
            StringCchPrintfW(csWhere, 16, L"%s/%s",
                             it->desktop ? L"侧边栏" : L"此电脑",
                             it->root == HKEY_LOCAL_MACHINE ? L"HKLM" : L"HKCU");
            ListView_SetItemText(g_lst, idx, 3, csWhere);
            StringCchPrintfW(csState, 16, it->disabled ? L"已隐藏" : L"显示中");
            ListView_SetItemText(g_lst, idx, 4, csState);
        }
        if (it->disabled) hideCnt++;
        else if (it->third) thirdCnt++;
        else sysCnt++;
    }
    PciLog(L"—— 扫描完成：共 %d 项（系统 %d / 第三方 %d / 已隐藏 %d）——",
           g_count, sysCnt, thirdCnt, hideCnt);
    PciLog(L"隐藏 = 图标从\"此电脑\"消失但可随时恢复；确认无碍后无删除需求即保持隐藏即可。");
}

/* 把 {clsid} 子键在 NameSpace 与 NameSpaceDisabled 之间搬运（RegCopyTree 后删源） */
static BOOL PciMoveItem(PciItem* it, BOOL toDisabled)
{
    /* 源父键 = it->parent（含当前 NameSpace/Disabled 与 DelegateFolders 实际位置） */
    WCHAR dstParent[320];
    HKEY kSrc, kSrcItem, kDstParent, kDstItem;
    DWORD disp;

    if (it->disabled == toDisabled) return TRUE;

    if (RegOpenKeyExW(it->root, it->parent, 0, KEY_READ, &kSrc) != ERROR_SUCCESS) {
        PciLog(L"× 打开源键失败：%s", it->parent);
        return FALSE;
    }
    if (RegOpenKeyExW(kSrc, it->clsid, 0, KEY_READ, &kSrcItem) != ERROR_SUCCESS) {
        PciLog(L"× 打开 %s 失败（可能已被清理）。", it->clsid);
        RegCloseKey(kSrc);
        return FALSE;
    }

    /* 目标父键 = 源父键中 NameSpace↔NameSpaceDisabled 互换（DelegateFolders 后缀保留） */
    StringCchCopyW(dstParent, 320, it->parent);
    {
        WCHAR* ns = wcsstr(dstParent, L"NameSpace");
        WCHAR tail[64];
        if (wcsstr(ns, L"Disabled")) {
            StringCchCopyW(tail, 64, ns + wcslen(L"NameSpaceDisabled"));
            StringCchPrintfW(ns, 320 - (int)(ns - dstParent), L"NameSpace%s", tail);
        } else {
            StringCchCopyW(tail, 64, ns + wcslen(L"NameSpace"));
            StringCchPrintfW(ns, 320 - (int)(ns - dstParent), L"NameSpaceDisabled%s", tail);
        }
    }

    if (RegCreateKeyExW(it->root, dstParent, 0, NULL, 0,
                        KEY_CREATE_SUB_KEY, NULL, &kDstParent, NULL) != ERROR_SUCCESS) {
        PciLog(L"× 创建目标键失败：%s（%lu）", dstParent, GetLastError());
        RegCloseKey(kSrcItem);
        RegCloseKey(kSrc);
        return FALSE;
    }
    if (RegCreateKeyExW(kDstParent, it->clsid, 0, NULL, 0,
                        KEY_SET_VALUE | KEY_CREATE_SUB_KEY, NULL, &kDstItem, &disp)
        != ERROR_SUCCESS) {
        PciLog(L"× 创建 %s 失败（%lu）。", it->clsid, GetLastError());
        RegCloseKey(kDstParent);
        RegCloseKey(kSrcItem);
        RegCloseKey(kSrc);
        return FALSE;
    }
    if (RegCopyTreeW(kSrcItem, NULL, kDstItem) != ERROR_SUCCESS) {
        PciLog(L"× 复制 %s 内容失败（%lu）。", it->clsid, GetLastError());
        RegCloseKey(kDstItem);
        RegDeleteKeyW(kDstParent, it->clsid);
        RegCloseKey(kDstParent);
        RegCloseKey(kSrcItem);
        RegCloseKey(kSrc);
        return FALSE;
    }
    RegCloseKey(kDstItem);
    RegCloseKey(kDstParent);
    RegCloseKey(kSrcItem);
    RegCloseKey(kSrc);

    {
        HKEY kDel;
        if (RegOpenKeyExW(it->root, it->parent, 0, DELETE, &kDel) == ERROR_SUCCESS) {
            RegDeleteTreeW(kDel, it->clsid);
            RegCloseKey(kDel);
        }
    }

    StrCopy(it->parent, 320, dstParent);
    it->disabled = toDisabled;
    return TRUE;
}

static void PciToggleSel(BOOL toDisabled)
{
    int i, n = ListView_GetItemCount(g_lst), done = 0, fail = 0, ask = 0;

    for (i = 0; i < n; i++)
        if (ListView_GetItemState(g_lst, i, LVIS_SELECTED) & LVIS_SELECTED) ask++;

    if (ask == 0) {
        MessageBoxW(g_wnd, L"请先在列表中选中要处理的项目（可 Ctrl/Shift 多选）。",
                    APP_TITLE, MB_ICONINFORMATION);
        return;
    }
    if (toDisabled &&
        MessageBoxW(g_wnd,
            L"选中的图标将从\"此电脑\"/侧边栏消失（注册表项移入 NameSpaceDisabled，"
            L"可随时恢复，不删除任何文件）。\n\n确定继续吗？",
            L"确认隐藏", MB_OKCANCEL | MB_ICONWARNING) != IDOK)
        return;

    for (i = 0; i < n; i++) {
        if (ListView_GetItemState(g_lst, i, LVIS_SELECTED) & LVIS_SELECTED) {
            PciItem* it = &g_items[i];
            if (it->disabled == toDisabled) continue;
            if (PciMoveItem(it, toDisabled)) {
                PciLog(L"%s %s（%s）%s。", toDisabled ? L"●" : L"√",
                       it->name, it->clsid, toDisabled ? L"已隐藏" : L"已恢复");
                done++;
            } else
                fail++;
        }
    }
    PciLog(L"—— %s结束：%d 项成功%s ——", toDisabled ? L"隐藏" : L"恢复",
           done, fail ? L"，失败见上" : L"");

    /* 通知资源管理器重扫命名空间，"此电脑"图标立即变化 */
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSH, NULL, NULL);
    PciScan();
}

/* ---------------- 添加自定义项 ---------------- */

static WCHAR g_adName[128], g_adTarget[MAX_PATH * 2], g_adIcon[MAX_PATH], g_adDesc[256];
static HWND g_adWnd, g_adNameE, g_adTargetE, g_adIconE, g_adDescE;
static BOOL g_adDone, g_adOk;

static BOOL PciPickFile(HWND parent, const WCHAR* filter, WCHAR* buf, int cap)
{
    OPENFILENAMEW ofn;
    WCHAR file[MAX_PATH];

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

static void PciTrimSpace(WCHAR* s)
{
    size_t n = wcslen(s);
    size_t b = 0, e = n;
    while (b < n && (s[b] == L' ' || s[b] == L'\t')) b++;
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t')) e--;
    if (b > 0 || e < n) memmove(s, s + b, (e - b + 1) * sizeof(WCHAR));
}

static void PciAddWrite(void)
{
    GUID gd;
    WCHAR guid[64];
    WCHAR clsPath[160], nsPath[220];
    HKEY k;
    WCHAR icon[MAX_PATH + 8];
    BOOL okAll = TRUE;
    HRESULT hr = CoCreateGuid(&gd);

    if (FAILED(hr) || StringFromGUID2(&gd, guid, 64) <= 0) {
        MessageBoxW(g_adWnd, L"生成 GUID 失败。", APP_TITLE, MB_ICONERROR);
        return;
    }

    /* 图标：未填时 exe 用自带图标，文件夹用系统默认 */
    if (g_adIcon[0])
        StringCchPrintfW(icon, MAX_PATH + 8, L"%s,0", g_adIcon);
    else {
        const WCHAR* dot = wcsrchr(g_adTarget, L'.');
        if (dot && lstrcmpiW(dot, L".exe") == 0)
            StringCchPrintfW(icon, MAX_PATH + 8, L"\"%s\",0", g_adTarget);
        else
            StringCchPrintfW(icon, MAX_PATH + 8,
                             L"%%SystemRoot%%\\System32\\shell32.dll,3");
    }

    StringCchPrintfW(clsPath, 160, L"Software\\Classes\\CLSID\\%s", guid);
    /* 写入登录用户的配置单元（提权运行时 HKCU 可能是管理员账户） */
    if (!LoggedHKCreate(clsPath, &k)) {
        MessageBoxW(g_adWnd, L"创建 CLSID 键失败。", APP_TITLE, MB_ICONERROR);
        return;
    }
    if (RegSetValueExW(k, NULL, 0, REG_SZ, (BYTE*)g_adName,
                   (DWORD)((wcslen(g_adName) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS ||
        RegSetValueExW(k, L"LocalizedString", 0, REG_SZ, (BYTE*)g_adName,
                   (DWORD)((wcslen(g_adName) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS)
        okAll = FALSE;
    if (g_adDesc[0] &&
        RegSetValueExW(k, L"InfoTip", 0, REG_SZ, (BYTE*)g_adDesc,
                       (DWORD)((wcslen(g_adDesc) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS)
        okAll = FALSE;
    {
        HKEY di;
        if (RegCreateKeyExW(k, L"DefaultIcon", 0, NULL, 0,
                            KEY_SET_VALUE, NULL, &di, NULL) == ERROR_SUCCESS) {
            if (RegSetValueExW(di, NULL, 0, REG_EXPAND_SZ, (BYTE*)icon,
                           (DWORD)((wcslen(icon) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS)
                okAll = FALSE;
            RegCloseKey(di);
        } else
            okAll = FALSE;
    }
    {
        HKEY sh;
        if (RegCreateKeyExW(k, L"Shell\\Open\\Command", 0, NULL, 0,
                            KEY_SET_VALUE, NULL, &sh, NULL) == ERROR_SUCCESS) {
            if (RegSetValueExW(sh, NULL, 0, REG_SZ, (BYTE*)g_adTarget,
                           (DWORD)((wcslen(g_adTarget) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS)
                okAll = FALSE;
            RegCloseKey(sh);
        } else
            okAll = FALSE;
    }
    RegCloseKey(k);

    /* 登记到"此电脑"命名空间（登录用户级，安全可删） */
    StringCchPrintfW(nsPath, 220,
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\MyComputer\\NameSpace\\%s",
        guid);
    if (!LoggedHKCreate(nsPath, &k)) {
        MessageBoxW(g_adWnd, L"登记到\"此电脑\"命名空间失败。", APP_TITLE, MB_ICONERROR);
        return;
    }
    if (RegSetValueExW(k, NULL, 0, REG_SZ, (BYTE*)g_adName,
                   (DWORD)((wcslen(g_adName) + 1) * sizeof(WCHAR))) != ERROR_SUCCESS)
        okAll = FALSE;
    RegCloseKey(k);
    if (!okAll)
        PciLog(L"× 自定义项 %s 部分注册表值写入失败，图标可能显示或启动异常。", g_adName);

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSH, NULL, NULL);
    PciLog(L"√ 已添加自定义项：%s（%s），打开\"此电脑\"即可看到。", g_adName, guid);
    PciLog(L"  不需要时在本列表选中后点\"隐藏选中\"即可移除。");
}

static LRESULT CALLBACK PciAddProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        GuiLabel(hwnd, 0, L"名称：",   12, 17,  56, 18);
        g_adNameE   = GuiEdit(hwnd, PCA_EDT_NAME,   76, 12, 300, GUI_CTL_H, 0);
        GuiLabel(hwnd, 0, L"目标：",   12, 51,  56, 18);
        g_adTargetE = GuiEdit(hwnd, PCA_EDT_TARGET, 76, 46, 300, GUI_CTL_H, 0);
        GuiButton(hwnd, PCA_BTN_TARGET, L"浏览...", 388, 46, 84, 30);
        GuiLabel(hwnd, 0, L"图标：",   12, 85,  56, 18);
        g_adIconE   = GuiEdit(hwnd, PCA_EDT_ICON,   76, 80, 300, GUI_CTL_H, 0);
        GuiButton(hwnd, PCA_BTN_ICON, L"浏览...", 388, 80, 84, 30);
        GuiLabel(hwnd, 0, L"描述：",   12, 119, 56, 18);
        g_adDescE   = GuiEdit(hwnd, PCA_EDT_DESC,   76, 114, 300, GUI_CTL_H, 0);
        GuiLabel(hwnd, 0, L"目标支持 exe/文件夹/命令行（含参数）；图标可留空", 12, 156, 460, 18);
        GuiButton(hwnd, PCA_BTN_OK,     L"添加",     76, 184, 100, 30);
        GuiButton(hwnd, PCA_BTN_CANCEL, L"取消",     190, 184, 100, 30);
        SetFocus(g_adNameE);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam), code = HIWORD(wParam);
        if (code != BN_CLICKED) return 0;
        switch (id) {
        case PCA_BTN_TARGET:
            if (PciPickFile(hwnd,
                    L"程序\0*.exe;*.cmd;*.bat\0所有文件\0*.*\0", g_adTarget, MAX_PATH * 2))
                SetWindowTextW(g_adTargetE, g_adTarget);
            break;
        case PCA_BTN_ICON:
            if (PciPickFile(hwnd,
                    L"图标文件\0*.ico;*.dll;*.exe\0所有文件\0*.*\0", g_adIcon, MAX_PATH))
                SetWindowTextW(g_adIconE, g_adIcon);
            break;
        case PCA_BTN_OK:
            GetWindowTextW(g_adNameE, g_adName, 128);
            GetWindowTextW(g_adTargetE, g_adTarget, MAX_PATH * 2);
            GetWindowTextW(g_adIconE, g_adIcon, MAX_PATH);
            GetWindowTextW(g_adDescE, g_adDesc, 256);
            PciTrimSpace(g_adName);
            PciTrimSpace(g_adTarget);
            PciTrimSpace(g_adIcon);
            PciTrimSpace(g_adDesc);
            if (!g_adName[0] || !g_adTarget[0]) {
                MessageBoxW(hwnd, L"名称与目标路径为必填项。", APP_TITLE, MB_ICONWARNING);
                return 0;
            }
            PciAddWrite();
            g_adOk = TRUE;
            g_adDone = TRUE;
            DestroyWindow(hwnd);
            break;
        case PCA_BTN_CANCEL:
            g_adDone = TRUE;
            DestroyWindow(hwnd);
            break;
        }
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wParam;
        SetBkColor(dc, GUI_COLOR_PANEL);
        SetTextColor(dc, GUI_COLOR_TEXT);
        return (LRESULT)GuiPanelBrush();
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wParam, TRANSPARENT);
        SetTextColor((HDC)wParam, GUI_COLOR_TEXT);
        return (LRESULT)GuiPanelBrush();
    case WM_CLOSE:
        g_adDone = TRUE;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void PciAddDialog(HWND owner)
{
    static BOOL clsDone = FALSE;
    WNDCLASSW wc;
    RECT ro, rw;
    HWND w;
    MSG msg;
    int vw, vh;

    if (!clsDone) {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc   = PciAddProc;
        wc.hInstance     = GetModuleHandleW(NULL);
        wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
        wc.hbrBackground = GuiPanelBrush();
        wc.lpszClassName = L"WinOpsPciAdd";
        RegisterClassW(&wc);
        clsDone = TRUE;
    }
    rw.left = 0; rw.top = 0; rw.right = 500; rw.bottom = 232;
    AdjustWindowRect(&rw, WS_CAPTION | WS_SYSMENU, FALSE);
    vw = rw.right - rw.left;
    vh = rw.bottom - rw.top;
    GetWindowRect(g_wnd, &ro);
    rw.left = ro.left + ((ro.right - ro.left) - vw) / 2;
    rw.top  = ro.top  + ((ro.bottom - ro.top) - vh) / 2;

    g_adDone = FALSE;
    g_adOk = FALSE;
    EnableWindow(g_wnd, FALSE);
    w = CreateWindowExW(WS_EX_DLGMODALFRAME, L"WinOpsPciAdd", L"添加自定义项",
                        WS_CAPTION | WS_SYSMENU, rw.left, rw.top, vw, vh,
                        g_wnd, NULL, GetModuleHandleW(NULL), NULL);
    if (!w) { EnableWindow(g_wnd, TRUE); return; }
    ShowWindow(w, SW_SHOW);
    UpdateWindow(w);
    while (!g_adDone && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_QUIT) { g_adDone = TRUE; PostQuitMessage((int)msg.wParam); break; }
        if (!IsDialogMessageW(w, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(g_wnd, TRUE);
    SetForegroundWindow(g_wnd);
}

/* ---------------- 主弹窗 ---------------- */

static LRESULT CALLBACK PciIconProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        GuiButton(hwnd, PCI_BTN_SCAN, L"扫描",       12, 12, 80, 30);
        GuiButton(hwnd, PCI_BTN_HIDE, L"隐藏选中",  100, 12, 100, 30);
        GuiButton(hwnd, PCI_BTN_SHOW, L"恢复选中",  208, 12, 100, 30);
        GuiButton(hwnd, PCI_BTN_ADD,  L"添加自定义项", 316, 12, 130, 30);

        g_lst = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL,
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT |
                                LVS_SHOWSELALWAYS,
                                GuiScale(12), GuiScale(50), GuiScale(PCI_W - 24),
                                GuiScale(240),
                                hwnd, (HMENU)(INT_PTR)PCI_LST, NULL, NULL);
        SendMessageW(g_lst, WM_SETFONT, (WPARAM)GuiFont(), TRUE);
        {
            static const struct { const WCHAR* t; int w; } cols[] = {
                { L"名称", 190 }, { L"CLSID", 150 }, { L"类别", 56 },
                { L"位置", 90 }, { L"状态", 60 }
            };
            int i;
            for (i = 0; i < 5; i++) {
                LVCOLUMNW vc;
                ZeroMemory(&vc, sizeof(vc));
                vc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
                vc.iSubItem = i;
                vc.pszText = (LPWSTR)cols[i].t;
                vc.cx = GuiScale(cols[i].w);
                ListView_InsertColumn(g_lst, i, &vc);
            }
            ListView_SetExtendedListViewStyle(g_lst,
                                              LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
        }

        g_log = GuiLog(hwnd, 0, 12, 298, PCI_W - 24, PCI_H - 310);
        SetActiveLog(g_log);
        LogDirect(g_log, L"先点\"扫描\"列出\"此电脑\"与侧边栏的图标项（第三方/系统分类标注）。");
        LogDirect(g_log, L"隐藏/恢复均为注册表项在 NameSpace 与 NameSpaceDisabled 间搬运，可逆不删除。");
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam), code = HIWORD(wParam);
        if (code != BN_CLICKED) return 0;
        switch (id) {
        case PCI_BTN_SCAN:
            SetActiveLog(g_log);
            PciScan();
            break;
        case PCI_BTN_HIDE:
            SetActiveLog(g_log);
            PciToggleSel(TRUE);
            break;
        case PCI_BTN_SHOW:
            SetActiveLog(g_log);
            PciToggleSel(FALSE);
            break;
        case PCI_BTN_ADD:
            SetActiveLog(g_log);
            PciAddDialog(hwnd);
            break;
        }
        return 0;
    }

    case WM_SIZE:
        if (g_lst) MoveWindow(g_lst, GuiScale(12), GuiScale(50),
                              LOWORD(lParam) - GuiScale(24), GuiScale(240), TRUE);
        if (g_log) MoveWindow(g_log, GuiScale(12), GuiScale(298),
                              LOWORD(lParam) - GuiScale(24),
                              HIWORD(lParam) - GuiScale(310), TRUE);
        return 0;

    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wParam;
        SetBkColor(dc, GUI_COLOR_PANEL);
        SetTextColor(dc, GUI_COLOR_TEXT);
        return (LRESULT)GuiPanelBrush();
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wParam, TRANSPARENT);
        SetTextColor((HDC)wParam, GUI_COLOR_TEXT);
        return (LRESULT)GuiPanelBrush();

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PciFreeItems();
        g_wnd = g_lst = g_log = NULL;
        FixPage_ActivateLog();
        EnableWindow(GetMainHwnd(), TRUE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void PcIcon_Open(HWND main)
{
    static BOOL clsDone = FALSE;
    WNDCLASSW wc;
    RECT r;

    if (g_wnd) { SetForegroundWindow(g_wnd); return; }

    if (!clsDone) {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc   = PciIconProc;
        wc.hInstance     = GetModuleHandleW(NULL);
        wc.hbrBackground = GuiPanelBrush();
        wc.lpszClassName = L"WinOpsPcIcon";
        wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        clsDone = TRUE;
    }

    GetWindowRect(main, &r);
    g_wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"WinOpsPcIcon", L"此电脑图标管理",
                            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                            r.left + (r.right - r.left - GuiScale(PCI_W)) / 2,
                            r.top  + (r.bottom - r.top - GuiScale(PCI_H)) / 2,
                            GuiScale(PCI_W), GuiScale(PCI_H),
                            main, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_wnd) return;
    EnableWindow(main, FALSE);
    ShowWindow(g_wnd, SW_SHOW);
    UpdateWindow(g_wnd);
    PciScan();
}
