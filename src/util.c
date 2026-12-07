#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <sddl.h>
#include <shlobj.h>
#include <strsafe.h>
#include <tlhelp32.h>
#include "util.h"

static HWND  g_hMain     = NULL;
static HWND  g_activeLog = NULL;
static BOOL  g_busy      = FALSE;

void SetMainHwnd(HWND h)      { g_hMain = h; }
HWND GetMainHwnd(void)        { return g_hMain; }
void SetActiveLog(HWND hLog)  { g_activeLog = hLog; }
HWND ActiveLog(void)          { return g_activeLog; }
BOOL UiBusy(void)             { return g_busy; }
void UiSetBusy(BOOL busy)     { g_busy = busy; }

void StrCopy(WCHAR* dst, size_t cap, const WCHAR* src)
{
    if (cap) { StringCchCopyW(dst, cap, src ? src : L""); }
}

void StrCat(WCHAR* dst, size_t cap, const WCHAR* src)
{
    if (cap) { StringCchCatW(dst, cap, src ? src : L""); }
}

void StrFmt(WCHAR* dst, size_t cap, const WCHAR* fmt, ...)
{
    va_list ap;
    if (!cap) return;
    va_start(ap, fmt);
    StringCchVPrintfW(dst, cap, fmt, ap);
    va_end(ap);
}

BOOL StrEmpty(const WCHAR* s)
{
    return (!s || !s[0]);
}

void GetExeDir(WCHAR* buf, size_t cap)
{
    WCHAR path[MAX_PATH];
    WCHAR* slash;
    GetModuleFileNameW(NULL, path, MAX_PATH);
    slash = wcsrchr(path, L'\\');
    if (slash) *slash = 0;
    StrCopy(buf, cap, path);
}

void GetExeSubDir(WCHAR* buf, size_t cap, const WCHAR* sub)
{
    WCHAR root[MAX_PATH];
    WCHAR dir[MAX_PATH];
    GetExeDir(root, MAX_PATH);
    StringCchPrintfW(dir, MAX_PATH, L"%s\\%s", root, sub);
    CreateDirectoryW(dir, NULL);
    StrCopy(buf, cap, dir);
}

void GetConfigPath(WCHAR* buf, size_t cap)
{
    WCHAR dir[MAX_PATH];
    GetExeSubDir(dir, MAX_PATH, L"Config");
    StringCchPrintfW(buf, cap, L"%s\\%s", dir, CONFIG_FILE_NAME);
}

void MigrateLegacyDataFiles(void)
{
    static const WCHAR* const files[] = { L"config.ini" };
    int i;
    for (i = 0; i < (int)(sizeof(files) / sizeof(files[0])); i++) {
        WCHAR oldp[MAX_PATH], newp[MAX_PATH];
        GetExeDir(oldp, MAX_PATH);
        StringCchPrintfW(oldp, MAX_PATH, L"%s\\%s", oldp, files[i]);
        GetExeSubDir(newp, MAX_PATH, L"Config");
        StringCchPrintfW(newp, MAX_PATH, L"%s\\%s", newp, files[i]);
        if (GetFileAttributesW(oldp) != INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(newp) == INVALID_FILE_ATTRIBUTES)
            MoveFileW(oldp, newp);
    }
}

static HANDLE g_userTok     = NULL;
static HANDLE g_userPrimary = NULL;
static WCHAR  g_userName[64] = L"";
static WCHAR  g_userSid[64]  = L"";
static BOOL   g_userTried   = FALSE;

static BOOL TokenSidStr(HANDLE tok, WCHAR* sidOut, size_t sidCap, WCHAR* nameOut, size_t nameCap)
{
    BYTE buf[256];
    DWORD ret = 0;
    TOKEN_USER* tu;
    LPWSTR s = NULL;
    WCHAR dom[64];
    DWORD nlen = 64, dlen = 64;
    SID_NAME_USE use;

    if (!GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &ret)) return FALSE;
    tu = (TOKEN_USER*)buf;
    if (!ConvertSidToStringSidW(tu->User.Sid, &s)) return FALSE;
    StrCopy(sidOut, sidCap, s);
    LocalFree(s);
    if (nameOut && nameCap) {
        nlen = 64; dlen = 64;
        if (!LookupAccountSidW(NULL, tu->User.Sid, nameOut, &nlen, dom, &dlen, &use))
            nameOut[0] = 0;
    }
    return TRUE;
}

static void LoggedUserInit(void)
{
    HANDLE snap;
    DWORD mySess = 0;

    if (g_userTried) return;
    g_userTried = TRUE;

    /* 候选集 R：HKEY_USERS 中带 Volatile Environment\USERNAME 的用户 hive。
     * 实证（域环境 Win11）：登录用户 hive 必有该值；仅被 UAC 部分加载的
     * 提权账户 hive 只有 _Classes、无 Volatile Environment——据此可无特权、
     * 不依赖 explorer 地确定实际登录用户。 */
    {
        struct { WCHAR sid[64]; WCHAR name[64]; } cand[8];
        int ncand = 0;
        HKEY u;

        ProcessIdToSessionId(GetCurrentProcessId(), &mySess);

        if (RegOpenKeyExW(HKEY_USERS, NULL, 0, KEY_READ, &u) == ERROR_SUCCESS) {
            WCHAR sid[100];
            DWORD idx = 0, len = 100;
            while (RegEnumKeyExW(u, idx++, sid, &len, NULL, NULL, NULL, NULL) == ERROR_SUCCESS) {
                HKEY ve;
                WCHAR vekey[160], uname[64];
                DWORD sz, type;
                size_t sl = wcslen(sid);
                len = 100;
                if (sl < 5 || sl >= 64 || ncand >= 8) continue;
                if (sl > 8 && lstrcmpiW(sid + sl - 8, L"_Classes") == 0) continue;
                if (lstrcmpiW(sid, L"S-1-5-18") == 0 ||
                    lstrcmpiW(sid, L"S-1-5-19") == 0 ||
                    lstrcmpiW(sid, L"S-1-5-20") == 0 ||
                    lstrcmpiW(sid, L".DEFAULT") == 0) continue;
                StringCchPrintfW(vekey, 160, L"%s\\Volatile Environment", sid);
                if (RegOpenKeyExW(u, vekey, 0, KEY_READ, &ve) != ERROR_SUCCESS) continue;
                sz = sizeof(uname); type = 0;
                if (RegQueryValueExW(ve, L"USERNAME", NULL, &type, (BYTE*)uname, &sz) == ERROR_SUCCESS &&
                    type == REG_SZ && uname[0]) {
                    StrCopy(cand[ncand].sid, 64, sid);
                    StrCopy(cand[ncand].name, 64, uname);
                    ncand++;
                }
                RegCloseKey(ve);
            }
            RegCloseKey(u);
        }

        /* explorer 令牌（同会话）：与候选集求交——命中即选定并复制令牌 */
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe;
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    DWORD psess = 0;
                    WCHAR tsid[100], tname[64];
                    int k, hit = -1;

                    if (lstrcmpiW(pe.szExeFile, L"explorer.exe") != 0) continue;
                    if (!ProcessIdToSessionId(pe.th32ProcessID, &psess) || psess != mySess) continue;
                    {
                        HANDLE proc = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION,
                                                  FALSE, pe.th32ProcessID);
                        HANDLE tok;
                        if (!proc) continue;
                        if (!OpenProcessToken(proc, TOKEN_DUPLICATE | TOKEN_QUERY, &tok)) {
                            CloseHandle(proc);
                            continue;
                        }
                        if (!TokenSidStr(tok, tsid, 100, tname, 64)) {
                            CloseHandle(tok);
                            CloseHandle(proc);
                            continue;
                        }
                        for (k = 0; k < ncand; k++)
                            if (lstrcmpiW(cand[k].sid, tsid) == 0) { hit = k; break; }
                        if (hit < 0 && ncand == 0) {
                            /* 候选集为空（极少见）：采信同会话 explorer 令牌 */
                            StrCopy(g_userSid, 64, tsid);
                            if (tname[0]) StrCopy(g_userName, 64, tname);
                        } else if (hit >= 0) {
                            StrCopy(g_userSid, 64, cand[hit].sid);
                            if (!g_userName[0] && cand[hit].name[0]) StrCopy(g_userName, 64, cand[hit].name);
                        } else {
                            /* explorer 令牌不属于任何登录用户候选：放弃该令牌 */
                            CloseHandle(tok);
                            CloseHandle(proc);
                            continue;
                        }
                        DuplicateTokenEx(tok, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL,
                                         SecurityImpersonation, TokenImpersonation, &g_userTok);
                        DuplicateTokenEx(tok,
                                         TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY |
                                         TOKEN_IMPERSONATE | STANDARD_RIGHTS_REQUIRED,
                                         NULL, SecurityImpersonation, TokenPrimary, &g_userPrimary);
                        CloseHandle(tok);
                        CloseHandle(proc);
                        break;
                    }
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }

        /* explorer 全败时：唯一候选直接采信（普通单用户场景必然命中） */
        if (!g_userSid[0] && ncand == 1) {
            StrCopy(g_userSid, 64, cand[0].sid);
            StrCopy(g_userName, 64, cand[0].name);
        } else if (!g_userSid[0] && ncand > 1) {
            /* 多用户同时登录且 explorer 不可得：取第一个候选（尽力而为） */
            StrCopy(g_userSid, 64, cand[0].sid);
            StrCopy(g_userName, 64, cand[0].name);
        }
    }
}

HANDLE LoggedUserToken(void)
{
    LoggedUserInit();
    return g_userTok;
}

static HANDLE LoggedUserPrimary(void)
{
    LoggedUserInit();
    return g_userPrimary;
}

void LoggedUserName(WCHAR* buf, size_t cap)
{
    WCHAR tmp[64];
    DWORD n = 64;
    LoggedUserInit();
    if (g_userName[0]) {
        StrCopy(buf, cap, g_userName);
        return;
    }
    if (GetUserNameW(tmp, &n)) StrCopy(buf, cap, tmp);
    else if (cap) buf[0] = 0;
}

static BOOL LoggedUserProfileRoot(WCHAR* buf, size_t cap)
{
    HKEY k;
    DWORD sz = MAX_PATH * sizeof(WCHAR), type = 0;
    WCHAR raw[MAX_PATH], exp[MAX_PATH], key[192];
    BOOL ok = FALSE;

    if (cap) buf[0] = 0;
    if (!g_userSid[0]) return FALSE;
    StringCchPrintfW(key, 192,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\%s", g_userSid);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(k, L"ProfileImagePath", NULL, &type, (BYTE*)raw, &sz) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && raw[0]) {
        if (ExpandEnvironmentStringsW(raw, exp, MAX_PATH) && exp[0]) {
            StrCopy(buf, cap, exp);
            ok = TRUE;
        }
    }
    RegCloseKey(k);
    return ok;
}

static BOOL LoggedUserRegValue(const WCHAR* sub, const WCHAR* value, WCHAR* buf, size_t cap)
{
    HKEY k;
    DWORD sz, type = 0;
    WCHAR key[256];
    BOOL ok = FALSE;

    if (cap) buf[0] = 0;
    if (!g_userSid[0]) return FALSE;
    sz = (DWORD)(cap * sizeof(WCHAR));
    if (sz > MAX_PATH * sizeof(WCHAR)) sz = MAX_PATH * sizeof(WCHAR);
    StringCchPrintfW(key, 256, L"%s\\%s", g_userSid, sub);
    if (RegOpenKeyExW(HKEY_USERS, key, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return FALSE;
    ok = (RegQueryValueExW(k, value, NULL, &type, (BYTE*)buf, &sz) == ERROR_SUCCESS &&
          (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0]);
    RegCloseKey(k);
    if (!ok && cap) buf[0] = 0;
    return ok;
}

BOOL LoggedHKOpen(const WCHAR* sub, REGSAM sam, HKEY* phk)
{
    WCHAR key[600];

    LoggedUserInit();
    *phk = NULL;
    if (g_userSid[0]) {
        if (sub && sub[0])
            StringCchPrintfW(key, 600, L"%s\\%s", g_userSid, sub);
        else
            StrCopy(key, 600, g_userSid);
        if (RegOpenKeyExW(HKEY_USERS, key, 0, sam, phk) == ERROR_SUCCESS)
            return TRUE;
    }
    return RegOpenKeyExW(HKEY_CURRENT_USER, sub ? sub : L"", 0, sam, phk) == ERROR_SUCCESS;
}

BOOL LoggedHKCreate(const WCHAR* sub, HKEY* phk)
{
    WCHAR key[600];
    DWORD disp;

    LoggedUserInit();
    *phk = NULL;
    if (g_userSid[0] && sub && sub[0]) {
        StringCchPrintfW(key, 600, L"%s\\%s", g_userSid, sub);
        if (RegCreateKeyExW(HKEY_USERS, key, 0, NULL, 0, KEY_SET_VALUE, NULL, phk, &disp)
            == ERROR_SUCCESS)
            return TRUE;
    }
    return RegCreateKeyExW(HKEY_CURRENT_USER, sub ? sub : L"", 0, NULL, 0,
                           KEY_SET_VALUE, NULL, phk, &disp) == ERROR_SUCCESS;
}

static const struct {
    int          csidl;
    const WCHAR* value;
    const WCHAR* rel;
} FOLDER_MAP[] = {
    { CSIDL_LOCAL_APPDATA,    L"Local AppData", L"AppData\\Local"  },
    { CSIDL_APPDATA,          L"AppData",       L"AppData\\Roaming"},
    { CSIDL_PERSONAL,         L"Personal",      L"Documents"      },
    { CSIDL_DESKTOPDIRECTORY, L"Desktop",       L"Desktop"        },
    { CSIDL_MYPICTURES,       L"My Pictures",   L"Pictures"       },
    { CSIDL_MYMUSIC,          L"My Music",      L"Music"          },
    { CSIDL_MYVIDEO,          L"My Video",      L"Videos"         },
    { CSIDL_STARTUP,          L"Startup",
      L"AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup" },
};

/* 登录用户的 SID 字符串（取不到时返回 FALSE） */
BOOL LoggedUserSidText(WCHAR* buf, size_t cap)
{
    LoggedUserInit();
    if (cap) buf[0] = 0;
    if (!g_userSid[0]) return FALSE;
    StrCopy(buf, cap, g_userSid);
    return TRUE;
}

BOOL LoggedFolderPath(int csidl, WCHAR* buf, size_t cap)
{
    int i;

    LoggedUserInit();
    if (cap) buf[0] = 0;
    if (g_userSid[0]) {
        WCHAR root[MAX_PATH];

        if (csidl == CSIDL_PROFILE) {
            if (LoggedUserProfileRoot(root, MAX_PATH) && root[0]) {
                StrCopy(buf, cap, root);
                return TRUE;
            }
        } else if (csidl != CSIDL_COMMON_APPDATA && csidl != CSIDL_COMMON_STARTUP) {
            for (i = 0; i < (int)(sizeof(FOLDER_MAP) / sizeof(FOLDER_MAP[0])); i++) {
                if (FOLDER_MAP[i].csidl != csidl) continue;
                if (LoggedUserProfileRoot(root, MAX_PATH) && root[0]) {
                    WCHAR raw[MAX_PATH];
                    if (LoggedUserRegValue(
                            L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                            FOLDER_MAP[i].value, raw, MAX_PATH) ||
                        LoggedUserRegValue(
                            L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders",
                            FOLDER_MAP[i].value, raw, MAX_PATH)) {
                        ExpandUserEnvStr(raw, buf, cap);
                    } else {
                        StringCchPrintfW(buf, cap, L"%s\\%s", root, FOLDER_MAP[i].rel);
                    }
                    if (buf[0]) return TRUE;
                }
                break;
            }
        }
    }

    {
        HANDLE t = LoggedUserToken();
        if (t && SHGetFolderPathW(NULL, csidl, t, 0, buf) == S_OK && buf[0])
            return TRUE;
    }
    return SHGetFolderPathW(NULL, csidl, NULL, 0, buf) == S_OK && buf[0];
}

BOOL LoggedTempPath(WCHAR* buf, size_t cap)
{
    WCHAR raw[MAX_PATH], root[MAX_PATH];

    LoggedUserInit();
    if (cap) buf[0] = 0;
    if (g_userSid[0] &&
        (LoggedUserRegValue(L"Environment", L"TEMP", raw, MAX_PATH) ||
         LoggedUserRegValue(L"Environment", L"TMP", raw, MAX_PATH)) && raw[0]) {
        if (LoggedUserProfileRoot(root, MAX_PATH) && root[0] &&
            _wcsnicmp(raw, L"%USERPROFILE%", 13) == 0)
            StringCchPrintfW(buf, cap, L"%s%s", root, raw + 13);
        else if (raw[1] == L':')
            StrCopy(buf, cap, raw);
        if (buf[0]) return TRUE;
    }
    {
        WCHAR lad[MAX_PATH];
        if (LoggedFolderPath(CSIDL_LOCAL_APPDATA, lad, MAX_PATH) && lad[0]) {
            StringCchPrintfW(buf, cap, L"%s\\Temp", lad);
            return TRUE;
        }
    }
    return GetTempPathW((DWORD)cap, buf) != 0;
}

void ExpandUserEnvStr(const WCHAR* src, WCHAR* dst, size_t cap)
{
    static const struct { const WCHAR* name; int csidl; } USER_VARS[] = {
        { L"USERPROFILE",  CSIDL_PROFILE },
        { L"APPDATA",      CSIDL_APPDATA },
        { L"LOCALAPPDATA", CSIDL_LOCAL_APPDATA },
        { L"TEMP",         -1 },
        { L"TMP",          -1 },
        { L"USERNAME",     -2 },
        { NULL, 0 }
    };
    WCHAR tmp[2 * MAX_PATH];
    size_t di = 0;
    const WCHAR* p = src;

    tmp[0] = 0;
    while (*p) {
        if (*p == L'%') {
            const WCHAR* close = wcschr(p + 1, L'%');
            if (close && close > p + 1) {
                WCHAR name[32];
                size_t nl = (size_t)(close - p - 1);
                BOOL hit = FALSE;
                if (nl < 32) {
                    int i;
                    memcpy(name, p + 1, nl * sizeof(WCHAR));
                    name[nl] = 0;
                    for (i = 0; USER_VARS[i].name; i++) {
                        if (_wcsicmp(name, USER_VARS[i].name) == 0) {
                            WCHAR val[MAX_PATH];
                            if (USER_VARS[i].csidl == -1)
                                LoggedTempPath(val, MAX_PATH);
                            else if (USER_VARS[i].csidl == -2)
                                LoggedUserName(val, MAX_PATH);
                            else
                                LoggedFolderPath(USER_VARS[i].csidl, val, MAX_PATH);
                            if (val[0]) {
                                size_t vl = wcslen(val);
                                if (vl < sizeof(tmp) / sizeof(WCHAR) - di - 1) {
                                    memcpy(tmp + di, val, vl * sizeof(WCHAR));
                                    di += vl;
                                }
                                hit = TRUE;
                            }
                            break;
                        }
                    }
                }
                if (hit) { p = close + 1; continue; }
            }
        }
        if (di < sizeof(tmp) / sizeof(WCHAR) - 1) tmp[di++] = *p;
        p++;
    }
    tmp[di] = 0;
    if (ExpandEnvironmentStringsW(tmp, dst, (DWORD)cap) == 0 || !dst[0])
        StrCopy(dst, cap, tmp);
}

BOOL IsAdmin(void)
{
    BOOL isAdmin = FALSE;
    PSID group = NULL;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &group)) {
        CheckTokenMembership(NULL, group, &isAdmin);
        FreeSid(group);
    }
    return isAdmin;
}

BOOL EnableShutdownPrivilege(void)
{
    HANDLE tok = NULL;
    TOKEN_PRIVILEGES tp;
    DWORD err;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
        return FALSE;
    ZeroMemory(&tp, sizeof(tp));
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)) {
        CloseHandle(tok);
        return FALSE;
    }
    AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), NULL, NULL);
    err = GetLastError();
    CloseHandle(tok);
    return (err == ERROR_SUCCESS);
}

BOOL PickFolderT(HWND owner, const WCHAR* title, WCHAR* buf, size_t cap)
{
    BROWSEINFOW bi;
    LPITEMIDLIST pidl;
    WCHAR tmp[MAX_PATH];

    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return FALSE;
    if (!SHGetPathFromIDListW(pidl, tmp)) {
        CoTaskMemFree(pidl);
        return FALSE;
    }
    CoTaskMemFree(pidl);
    StrCopy(buf, cap, tmp);
    return TRUE;
}

/* 带初始目录的文件夹选择（IFileDialog FOS_PICKFOLDERS，精确落在 initDir）；
 * COM/对话框失败时回落 SHBrowseForFolder 版本。 */
BOOL PickFolderTAt(HWND owner, const WCHAR* title, const WCHAR* initDir,
                   WCHAR* buf, size_t cap)
{
    static const GUID CLSID_FileOpenDialogL =
        { 0xDC1C5A9C, 0xE88A, 0x4DDE, { 0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7 } };
    static const GUID IID_IFileOpenDialogL =
        { 0xD57C7288, 0xD4AD, 0x4768, { 0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60 } };
    static const GUID IID_IShellItemL =
        { 0x43826D1E, 0xE718, 0x42EE, { 0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE } };

    IFileDialog* dlg = NULL;
    IShellItem* si = NULL;
    IShellItem* res = NULL;
    WCHAR dir0[MAX_PATH], tmp[MAX_PATH];
    BOOL ok = FALSE;

    /* 调用点常把同一缓冲区既当 initDir 又当 buf，先复制，避免 buf 清空后 initDir 失效 */
    dir0[0] = 0;
    if (initDir && initDir[0]) StrCopy(dir0, MAX_PATH, initDir);

    buf[0] = 0;
    if (dir0[0] &&
        SUCCEEDED(CoCreateInstance(&CLSID_FileOpenDialogL, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_IFileOpenDialogL, (void**)&dlg))) {
        if (SUCCEEDED(SHCreateItemFromParsingName(dir0, NULL, &IID_IShellItemL,
                                                  (void**)&si)) && si) {
            dlg->lpVtbl->SetFolder(dlg, si);
            si->lpVtbl->Release(si);
        } /* 目录定位项创建失败（initDir 不存在）时仍弹对话框，落默认位置 */
        {
            DWORD opts = 0;
            if (SUCCEEDED(dlg->lpVtbl->GetOptions(dlg, &opts)))
                dlg->lpVtbl->SetOptions(dlg, opts | FOS_PICKFOLDERS);
            dlg->lpVtbl->SetTitle(dlg, title);
            if (SUCCEEDED(dlg->lpVtbl->Show(dlg, owner)) &&
                SUCCEEDED(dlg->lpVtbl->GetResult(dlg, &res)) && res) {
                LPWSTR path = NULL;
                if (SUCCEEDED(res->lpVtbl->GetDisplayName(res, SIGDN_FILESYSPATH, &path)) && path) {
                    StrCopy(tmp, MAX_PATH, path);
                    CoTaskMemFree(path);
                    StrCopy(buf, cap, tmp);
                    ok = TRUE;
                }
                res->lpVtbl->Release(res);
            }
        }
        dlg->lpVtbl->Release(dlg);
        /* IFileDialog 已成功创建即以它为准：用户取消返回 FALSE，
         * 不再回落 SHBrowseForFolder（否则取消会弹出第二个对话框） */
        return ok;
    }
    return PickFolderT(owner, title, buf, cap);
}

BOOL DeviceAppend(const WCHAR* title, const WCHAR* body, WCHAR* pathOut, size_t pathCap)
{
    WCHAR dir[MAX_PATH], host[64], path[MAX_PATH + 64];
    WCHAR head[256], sep[64];
    DWORD hn = 64, written = 0;
    SYSTEMTIME st;
    int len = 0, cap, cp, conv, total;
    WCHAR* wbuf = NULL;
    char* utf8 = NULL;
    HANDLE fh;
    DWORD attr;
    BOOL ok = FALSE;

    host[0] = 0;
    GetComputerNameExW(ComputerNamePhysicalNetBIOS, host, &hn);
    if (!host[0]) StrCopy(host, 64, L"ThisPC");
    GetExeSubDir(dir, MAX_PATH, L"Report");
    StringCchPrintfW(path, MAX_PATH + 64, L"%s\\%s.txt", dir, host);

    GetLocalTime(&st);
    StringCchCopyW(sep, 64, L"================================================\r\n");
    StringCchPrintfW(head, 256, L"■ %s（%04u-%02u-%02u %02u:%02u:%02u）\r\n",
                     title, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    cap = 300 + (int)wcslen(head) + (int)wcslen(sep) * 2 + (int)wcslen(body) + 8;
    wbuf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, cap * sizeof(WCHAR));
    if (!wbuf) return FALSE;

    StringCchCopyW(wbuf, cap, sep);
    len = lstrlenW(wbuf);
    StringCchCatW(wbuf + len, cap - len, head);
    len += lstrlenW(wbuf + len);
    StringCchCatW(wbuf + len, cap - len, body);
    len += lstrlenW(wbuf + len);
    if (len == 0 || wbuf[len - 1] != L'\n') { StringCchCatW(wbuf + len, cap - len, L"\r\n"); len += 2; }
    StringCchCatW(wbuf + len, cap - len, sep);
    len += lstrlenW(wbuf + len);
    StringCchCatW(wbuf + len, cap - len, L"\r\n");
    len += 2;

    cp = WideCharToMultiByte(CP_UTF8, 0, wbuf, len, NULL, 0, NULL, NULL);
    if (cp <= 0) { HeapFree(GetProcessHeap(), 0, wbuf); return FALSE; }
    utf8 = (char*)HeapAlloc(GetProcessHeap(), 0, (size_t)cp + 3);
    if (!utf8) { HeapFree(GetProcessHeap(), 0, wbuf); return FALSE; }

    attr = GetFileAttributesW(path);
    total = cp;
    if (attr == INVALID_FILE_ATTRIBUTES) {
        utf8[0] = (char)0xEF; utf8[1] = (char)0xBB; utf8[2] = (char)0xBF;
        conv = WideCharToMultiByte(CP_UTF8, 0, wbuf, len, utf8 + 3, cp, NULL, NULL);
        total = cp + 3;
    } else {
        conv = WideCharToMultiByte(CP_UTF8, 0, wbuf, len, utf8, cp, NULL, NULL);
    }
    if (conv > 0) {
        fh = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (fh != INVALID_HANDLE_VALUE) {
            SetFilePointer(fh, 0, NULL, FILE_END);
            ok = (WriteFile(fh, utf8, total, &written, NULL) && written == (DWORD)total);
            CloseHandle(fh);
        }
    }
    HeapFree(GetProcessHeap(), 0, utf8);
    HeapFree(GetProcessHeap(), 0, wbuf);

    if (ok) {
        PostLog(L"√ 已写入设备档案：%s（段落：%s）", path, title);
        if (pathOut && pathCap) StrCopy(pathOut, pathCap, path);
    } else {
        PostLog(L"× 设备档案写入失败（%lu）：%s", GetLastError(), path);
    }
    return ok;
}

void SysErrText(DWORD err, WCHAR* buf, size_t cap)
{    HMODULE hNet = NULL;
    DWORD n;
    if (!cap) return;
    hNet = LoadLibraryExW(L"netapi32.dll", NULL, LOAD_LIBRARY_AS_DATAFILE);
    n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | (hNet ? FORMAT_MESSAGE_FROM_HMODULE : 0),
                       hNet, err, 0, buf, (DWORD)cap, NULL);
    if (hNet) FreeLibrary(hNet);
    if (!n) {
        StrFmt(buf, cap, L"错误代码 %lu", err);
    } else {
        size_t len = wcslen(buf);
        while (len && (buf[len-1] == L'\r' || buf[len-1] == L'\n' || buf[len-1] == L' '))
            buf[--len] = 0;
    }
}

static void IniFull(WCHAR* buf, size_t cap)
{
    GetConfigPath(buf, cap);
}

int IniGetInt(const WCHAR* sec, const WCHAR* key, int def)
{
    WCHAR ini[MAX_PATH];
    IniFull(ini, MAX_PATH);
    return GetPrivateProfileIntW(sec, key, def, ini);
}

void IniGetStr(const WCHAR* sec, const WCHAR* key, const WCHAR* def, WCHAR* buf, size_t cap)
{
    WCHAR ini[MAX_PATH];
    IniFull(ini, MAX_PATH);
    GetPrivateProfileStringW(sec, key, def ? def : L"", buf, (DWORD)cap, ini);
}

/* 配置文件密码统一 Base64（UTF-8）编码存储，读取时在此解码。
 * v0.0.19 起仅支持 Base64：含任何非 Base64 字符的值视为非法配置，返回空——
 * 不再按明文回退，杜绝明文密码直接写入配置文件；
 * 配置文件内不做任何编码提示。 */
void PwDecode(const WCHAR* stored, WCHAR* out, size_t cap)
{
    static const WCHAR AL[] =
        L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char bytes[512];
    size_t nb = 0;
    int val = 0, valb = -8;
    int need;
    const WCHAR* p;

    if (cap) out[0] = 0;
    if (!stored || !stored[0]) return;

    for (p = stored; *p; p++) {
        const WCHAR* hit;
        if (*p == L'=') break;
        if (*p == L'\r' || *p == L'\n' || *p == L' ' || *p == L'\t') continue;
        hit = wcschr(AL, *p);
        if (!hit) return;                       /* 非 Base64：不支持明文 */
        val = (val << 6) + (int)(hit - AL);
        valb += 6;
        if (valb >= 0) {
            if (nb >= sizeof(bytes)) return;    /* 超长：非法 */
            bytes[nb++] = (char)((val >> valb) & 0xFF);
            valb -= 8;
        }
    }
    if (nb == 0) return;                        /* 空内容 */
    need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, (int)nb, NULL, 0);
    if (need <= 0 || (size_t)need >= cap) return; /* 解码结果非合法 UTF-8：非法 */
    MultiByteToWideChar(CP_UTF8, 0, bytes, (int)nb, out, need);
    out[need] = 0;
}

#define CMD_TIMEOUT_MS 120000

static WCHAR* DecodeChildBytes(const CHAR* acc, size_t len);

/* 把子进程放进一个 Job：超时后用 TerminateJobObject 连同它派生的孙进程一起结束。
 * 不设 KILL_ON_JOB_CLOSE——子进程正常结束后不牵连它有意留下的后台进程。 */
static HANDLE AttachKillJob(HANDLE proc)
{
    HANDLE job = CreateJobObjectW(NULL, NULL);

    if (!job) return NULL;
    /* 本程序自身已在 Job 内时（Win8 以前不支持嵌套 Job）会加入失败，此时退回只结束子进程 */
    if (!AssignProcessToJobObject(job, proc)) {
        CloseHandle(job);
        return NULL;
    }
    return job;
}

/* PATH 里的目录是否就是本程序所在目录（不信任该目录下的同名程序） */
static BOOL IsAppDir(const WCHAR* dir)
{
    WCHAR exe[MAX_PATH], full[MAX_PATH], *slash;
    size_t n;

    if (!GetFullPathNameW(dir, MAX_PATH, full, NULL)) return FALSE;
    n = wcslen(full);
    while (n > 3 && full[n - 1] == L'\\') full[--n] = 0;
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) return FALSE;
    slash = wcsrchr(exe, L'\\');
    if (!slash) return FALSE;
    *slash = 0;
    return _wcsicmp(full, exe) == 0;
}

static BOOL FileExistsW(const WCHAR* path)
{
 return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL TryDirFile(const WCHAR* dir, const WCHAR* name, WCHAR* out, size_t cap)
{
    WCHAR try[MAX_PATH], ext[280];

    StringCchPrintfW(try, MAX_PATH, L"%s\\%s", dir, name);
    if (FileExistsW(try)) { StringCchCopyW(out, cap, try); return TRUE; }
    StringCchPrintfW(ext, 280, L"%s.exe", name);
    StringCchPrintfW(try, MAX_PATH, L"%s\\%s", dir, ext);
    if (FileExistsW(try)) { StringCchCopyW(out, cap, try); return TRUE; }
    StringCchPrintfW(ext, 280, L"%s.com", name);
    StringCchPrintfW(try, MAX_PATH, L"%s\\%s", dir, ext);
    if (FileExistsW(try)) { StringCchCopyW(out, cap, try); return TRUE; }
    return FALSE;
}

/* 按可信顺序解析裸程序名：System32 → Windows → PATH（只认绝对路径项，跳过程序目录自身） */
static BOOL FindOnTrustedPath(const WCHAR* name, WCHAR* out, size_t cap)
{
    WCHAR sysdir[MAX_PATH], windir[MAX_PATH], dir[MAX_PATH];
    WCHAR* path = NULL;
    const WCHAR* p;
    BOOL ok = FALSE;

    GetSystemDirectoryW(sysdir, MAX_PATH);
    GetWindowsDirectoryW(windir, MAX_PATH);
    if (TryDirFile(sysdir, name, out, cap)) return TRUE;
    if (TryDirFile(windir, name, out, cap)) return TRUE;

    path = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 32768 * sizeof(WCHAR));
    if (!path) return FALSE;
    if (!GetEnvironmentVariableW(L"PATH", path, 32768)) goto out;
    p = path;
    while (*p && !ok) {
        const WCHAR* q = wcschr(p, L';');
        size_t dl = q ? (size_t)(q - p) : wcslen(p);
        if (dl > 0 && dl < MAX_PATH) {
            memcpy(dir, p, dl * sizeof(WCHAR));
            dir[dl] = 0;
            if (dir[0] == L'\"') {
                memmove(dir, dir + 1, dl * sizeof(WCHAR));
                dl--;
            }
            while (dl > 0 && dir[dl - 1] == L' ' ) dir[--dl] = 0;
            if (dl > 0 && dir[dl - 1] == L'\"') dir[--dl] = 0;
            if (((dir[1] == L':' && dir[2] == L'\\') || (dir[0] == L'\\' && dir[1] == L'\\')) &&
                !IsAppDir(dir))
                ok = TryDirFile(dir, name, out, cap);
        }
        if (!q) break;
        p = q + 1;
    }
out:
    HeapFree(GetProcessHeap(), 0, path);
    return ok;
}

/* 命令行首段若是裸程序名（netsh、powershell.exe …），解析成绝对路径后再交给 CreateProcess，
 * 避免从程序所在目录或当前目录捡到同名程序（CWE-427）；其余部分原样保留 */
static BOOL HardenCmdline(const WCHAR* in, WCHAR* out, size_t cap)
{
    const WCHAR* s = in;
    const WCHAR* tok, * e;
    size_t tl;
    WCHAR name[260], full[MAX_PATH];

    while (*s == L' ' || *s == L'\t') s++;
    if (*s == L'\"') {
        tok = s + 1;
        e = wcschr(tok, L'\"');
        if (!e) return (StringCchCopyW(out, cap, in) == S_OK);
        tl = (size_t)(e - tok);
    } else {
        tok = s;
        e = s;
        while (*e && *e != L' ' && *e != L'\t') e++;
        tl = (size_t)(e - s);
    }
    {
        BOOL hasSlash = FALSE;
        size_t k;
        for (k = 0; k < tl; k++) if (tok[k] == L'\\') { hasSlash = TRUE; break; }
        if (tl == 0 || tl >= 260 || tok[1] == L':' || hasSlash)
            return (StringCchCopyW(out, cap, in) == S_OK);
    }

    memcpy(name, tok, tl * sizeof(WCHAR));
    name[tl] = 0;
    if (!FindOnTrustedPath(name, full, MAX_PATH))
        return (StringCchCopyW(out, cap, in) == S_OK);
    return (StringCchPrintfW(out, cap, L"\"%s\"%s", full, tok + tl) == S_OK);
}

static DWORD RunPipedProcess(PROCESS_INFORMATION pi, HANDLE rd, DWORD timeoutMs, WCHAR** output)
{
    CHAR* acc = NULL;
    size_t len = 0, cap = 65536;
    DWORD exitCode = (DWORD)-1;
    ULONGLONG start;
    BOOL processExited = FALSE;
    HANDLE job = AttachKillJob(pi.hProcess);

    *output = NULL;

    acc = (CHAR*)HeapAlloc(GetProcessHeap(), 0, cap);
    if (!acc) { CloseHandle(rd); CloseHandle(pi.hProcess); CloseHandle(pi.hThread); return (DWORD)-1; }

    start = GetTickCount64();
    for (;;) {
        DWORD avail = 0, n;
        if (!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL)) break;
        if (avail > 0) {
            if (cap >= 32 * 1024 * 1024) {
                char sink[4096];
                DWORD sn;
                if (!ReadFile(rd, sink, (DWORD)sizeof(sink), &sn, NULL) || sn == 0) break;
                continue;
            }
            if (!ReadFile(rd, acc + len, (DWORD)(cap - len - 1), &n, NULL) || n == 0) break;
            len += n;
            acc[len] = 0;
            if (len + 4096 >= cap) {
                CHAR* bigger;
                cap *= 2;
                bigger = (CHAR*)HeapReAlloc(GetProcessHeap(), 0, acc, cap);
                if (!bigger) break;
                acc = bigger;
            }
        } else {
            if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) {
                processExited = TRUE;
                while (PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) && avail > 0) {
                    if (!ReadFile(rd, acc + len, (DWORD)(cap - len - 1), &n, NULL) || n == 0) break;
                    len += n;
                    acc[len] = 0;
                    if (len + 4096 >= cap) {
                        CHAR* bigger;
                        cap *= 2;
                        bigger = (CHAR*)HeapReAlloc(GetProcessHeap(), 0, acc, cap);
                        if (!bigger) break;
                        acc = bigger;
                    }
                }
                break;
            }
            if (GetTickCount64() - start > timeoutMs) {
                /* 优先结束整个 Job（含孙进程）；建不了 Job 时退回只结束子进程 */
                if (job) TerminateJobObject(job, 1);
                else TerminateProcess(pi.hProcess, 1);
                break;
            }
        }
    }
    acc[len] = 0;
    CloseHandle(rd);
    if (!processExited)
        WaitForSingleObject(pi.hProcess, 5000);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (job) CloseHandle(job);

    {
        WCHAR* wout = DecodeChildBytes(acc, len);
        if (wout) *output = wout;
    }
    HeapFree(GetProcessHeap(), 0, acc);
    return exitCode;
}

static WCHAR* DecodeChildBytes(const CHAR* acc, size_t len)
{
    WCHAR* wout = NULL;
    if (len >= 2 && (unsigned char)acc[0] == 0xFF && (unsigned char)acc[1] == 0xFE) {
        size_t nchar = (len - 2) / 2;
        wout = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (nchar + 1) * sizeof(WCHAR));
        if (wout) {
            memcpy(wout, acc + 2, nchar * sizeof(WCHAR));
            wout[nchar] = 0;
        }
    } else if (len >= 2 && (unsigned char)acc[0] == 0xFE && (unsigned char)acc[1] == 0xFF) {
        size_t nchar = (len - 2) / 2, k;
        wout = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (nchar + 1) * sizeof(WCHAR));
        if (wout) {
            for (k = 0; k < nchar; k++) {
                unsigned char* p2 = (unsigned char*)acc + 2 + k * 2;
                unsigned char t = p2[0];
                ((unsigned char*)wout)[k * 2]     = p2[1];
                ((unsigned char*)wout)[k * 2 + 1] = t;
            }
            wout[nchar] = 0;
        }
    } else {
        int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, acc, (int)len, NULL, 0);
        if (need > 0) {
            wout = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (size_t)(need + 1) * sizeof(WCHAR));
            if (wout) {
                MultiByteToWideChar(CP_UTF8, 0, acc, (int)len, wout, need);
                wout[need] = 0;
            }
        } else {
            UINT cp = GetOEMCP();
            need = MultiByteToWideChar(cp, 0, acc, (int)len, NULL, 0);
            if (need > 0) {
                wout = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (size_t)(need + 1) * sizeof(WCHAR));
                if (wout) {
                    MultiByteToWideChar(cp, 0, acc, (int)len, wout, need);
                    wout[need] = 0;
                }
            }
        }
    }
    return wout;
}

/* 管道仅允许 SYSTEM 与 Administrators 访问（原为 NULL DACL：所有账户完全控制） */
static BOOL InitPipeSa(SECURITY_ATTRIBUTES* sa, SECURITY_DESCRIPTOR* sd,
                       ACL* acl, size_t aclCap)
{
    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    PSID sysSid = NULL, admSid = NULL;
    BOOL ok = FALSE;

    if (!AllocateAndInitializeSid(&ntAuth, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &sysSid))
        goto out;
    if (!AllocateAndInitializeSid(&ntAuth, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &admSid))
        goto out;
    if (!InitializeAcl(acl, (DWORD)aclCap, ACL_REVISION)) goto out;
    if (!AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_ALL, sysSid) ||
        !AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_ALL, admSid))
        goto out;
    if (!InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION)) goto out;
    if (!SetSecurityDescriptorDacl(sd, TRUE, acl, FALSE)) goto out;
    sa->nLength = sizeof(*sa);
    sa->bInheritHandle = TRUE;
    sa->lpSecurityDescriptor = sd;
    ok = TRUE;
out:
    if (sysSid) FreeSid(sysSid);
    if (admSid) FreeSid(admSid);
    return ok;
}

typedef BOOL (WINAPI *CreateEnvBlockFn)(LPVOID*, HANDLE, BOOL);
typedef BOOL (WINAPI *DestroyEnvBlockFn)(LPVOID);

static BOOL CreateChildAsUser(const WCHAR* cmdline, const WCHAR* workDir, PROCESS_INFORMATION* pi)
{
    HMODULE uv;
    CreateEnvBlockFn ce;
    DestroyEnvBlockFn de;
    LPVOID env = NULL;
    HANDLE tok = LoggedUserPrimary();
    STARTUPINFOW si;
    WCHAR cmd[2560];
    BOOL ok;

    if (!tok) return FALSE;
    StrCopy(cmd, 2560, cmdline);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    uv = LoadLibraryW(L"userenv.dll");
    ce = uv ? (CreateEnvBlockFn)GetProcAddress(uv, "CreateEnvironmentBlock") : NULL;
    de = uv ? (DestroyEnvBlockFn)GetProcAddress(uv, "DestroyEnvironmentBlock") : NULL;
    if (ce) ce(&env, tok, FALSE);
    ok = CreateProcessWithTokenW(tok, 0, NULL, cmd,
                                 CREATE_NO_WINDOW | (env ? CREATE_UNICODE_ENVIRONMENT : 0),
                                 env, workDir, &si, pi) != 0;
    if (env && de) de(env);
    if (uv) FreeLibrary(uv);
    return ok;
}

static DWORD RunChildRelayAsUser(const WCHAR* cmdline, DWORD timeoutMs, WCHAR** output,
                                 BOOL* started)
{
    WCHAR dir[MAX_PATH], pat[MAX_PATH], sysdir[MAX_PATH], cmd[2560 + MAX_PATH];
    CHAR* acc = NULL;
    HANDLE fh, job;
    DWORD exitCode = (DWORD)-1, read = 0, sz = 0;
    PROCESS_INFORMATION pi;

    *output = NULL;
    *started = FALSE;
    if (!LoggedTempPath(dir, MAX_PATH) || !dir[0]) return (DWORD)-1;
    if (dir[wcslen(dir) - 1] == L'\\') dir[wcslen(dir) - 1] = 0;
    StringCchPrintfW(pat, MAX_PATH, L"%s\\WinOps%llu.tmp", dir, GetTickCount64());
    DeleteFileW(pat);
    StringCchPrintfW(cmd, 2560, L"cmd.exe /d /c %s > \"%s\" 2>&1", cmdline, pat);
    HardenCmdline(cmd, cmd, sizeof(cmd) / sizeof(cmd[0]));
    GetSystemDirectoryW(sysdir, MAX_PATH);

    if (!CreateChildAsUser(cmd, sysdir, &pi)) {
        DeleteFileW(pat);
        return (DWORD)-1;
    }
    *started = TRUE;
    job = AttachKillJob(pi.hProcess);
    if (WaitForSingleObject(pi.hProcess, timeoutMs) != WAIT_OBJECT_0) {
        if (job) TerminateJobObject(job, 1);
        else TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 3000);
    }
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (job) CloseHandle(job);

    fh = CreateFileW(pat, GENERIC_READ, FILE_SHARE_READ, NULL,
                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh == INVALID_HANDLE_VALUE) {
        DeleteFileW(pat);
        return exitCode;
    }
    sz = GetFileSize(fh, NULL);
    if (sz != INVALID_FILE_SIZE && sz > 0 && sz <= 32 * 1024 * 1024) {
        acc = (CHAR*)HeapAlloc(GetProcessHeap(), 0, sz);
        if (acc && ReadFile(fh, acc, sz, &read, NULL) && read == sz)
            *output = DecodeChildBytes(acc, read);
    }
    if (acc) HeapFree(GetProcessHeap(), 0, acc);
    CloseHandle(fh);
    DeleteFileW(pat);
    return exitCode;
}

static DWORD RunChildPipedSelf(const WCHAR* cmdline, DWORD timeoutMs, WCHAR** output)
{
    SECURITY_ATTRIBUTES sa;
    SECURITY_DESCRIPTOR sd;
    ACL* acl;
    BYTE aclBuf[256];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE rd = NULL, wr = NULL;
    WCHAR sysdir[MAX_PATH], cmd[2048 + MAX_PATH];

    *output = NULL;

    acl = (ACL*)aclBuf;
    if (!InitPipeSa(&sa, &sd, acl, sizeof(aclBuf))) return (DWORD)-1;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return (DWORD)-1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError  = wr;
    si.hStdInput  = NULL;

    if (!HardenCmdline(cmdline, cmd, sizeof(cmd) / sizeof(cmd[0]))) return (DWORD)-1;
    /* 工作目录设为 System32：子进程再按名字调用其他程序时，不会先从程序目录/当前目录命中 */
    GetSystemDirectoryW(sysdir, MAX_PATH);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, sysdir, &si, &pi)) {
        CloseHandle(rd); CloseHandle(wr);
        return (DWORD)-1;
    }
    CloseHandle(wr);

    return RunPipedProcess(pi, rd, timeoutMs, output);
}

static DWORD RunCommandImpl(const WCHAR* cmdline, DWORD timeoutMs, BOOL asLoggedUser, WCHAR** output)
{
    *output = NULL;

    if (asLoggedUser && LoggedUserPrimary()) {
        BOOL started = FALSE;
        DWORD rc = RunChildRelayAsUser(cmdline, timeoutMs, output, &started);
        /* 进程已启动就以其结果为准；只有根本没能启动才回退，避免同一条命令执行两次 */
        if (started) return rc;
        PostLog(L"● 无法以登录用户身份启动，改用当前身份执行：%s", cmdline);
    }
    return RunChildPipedSelf(cmdline, timeoutMs, output);
}

/* 取系统目录下程序的完整路径（cmd.exe、control.exe、notepad.exe、*.msc 等），
 * 供 ShellExecute 使用，避免按搜索顺序捡到同名程序（CWE-427） */
BOOL SysDirFile(const WCHAR* name, WCHAR* out, size_t cap)
{
    WCHAR dir[MAX_PATH];
    if (!GetSystemDirectoryW(dir, MAX_PATH) || !dir[0]) return FALSE;
    return StringCchPrintfW(out, cap, L"%s\\%s", dir, name) == S_OK;
}

/* 用系统目录下的程序（绝对路径）经 ShellExecute 打开系统工具 */
HINSTANCE ShellOpenSys(HWND owner, const WCHAR* sysFile, const WCHAR* params)
{
    WCHAR full[MAX_PATH];
    if (!SysDirFile(sysFile, full, MAX_PATH)) return (HINSTANCE)(INT_PTR)2;   /* SE_ERR_FILE_NOT_FOUND */
    return ShellExecuteW(owner, L"open", full, params, NULL, SW_SHOWNORMAL);
}

/* PowerShell 单引号字符串内的单引号需写成两个（路径含 ' 时否则会断串） */
void PsQuote(const WCHAR* in, WCHAR* out, size_t cap)
{
    size_t o = 0;

    if (cap == 0) return;
    for (; *in && o + 2 < cap; in++) {
        if (*in == L'\'' && o + 3 >= cap) break;
        if (*in == L'\'') out[o++] = L'\'';
        out[o++] = *in;
    }
    out[o] = 0;
}

/* 命令行参数安全校验：拒绝 cmd.exe 元字符（& | < > " ^ % !）与控制字符，
 * 防止 config.ini、GUI 输入或外部来源值（如 WiFi SSID）经 cmd /c 拼接注入命令。
 * 中文等宽字符放行（SSID/NTP 常见）；值来自管理员配置时是纵深防御，
 * 值来自环境枚举（SSID）时是主要防线。返回 FALSE 时调用方应拒绝执行并日志说明。 */
BOOL CmdSafeStr(const WCHAR* v)
{
    const WCHAR* p;

    if (!v || !v[0]) return FALSE;
    for (p = v; *p; p++) {
        if (*p < 0x20) return FALSE;
        if (wcschr(L"&|<>\"^%!;", *p)) return FALSE;
    }
    return TRUE;
}

/* 取下拉框当前项文本，过长则截断（CB_GETLBTEXT 自身不检查缓冲长度） */
BOOL ComboSelText(HWND cmb, WCHAR* buf, size_t cap)
{
    int sel = (int)SendMessageW(cmb, CB_GETCURSEL, 0, 0);
    int len;
    WCHAR* tmp;
    BOOL ok;

    if (cap) buf[0] = 0;
    if (sel < 0 || cap == 0) return FALSE;
    len = (int)SendMessageW(cmb, CB_GETLBTEXTLEN, sel, 0);
    if (len <= 0) return FALSE;
    tmp = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (size_t)(len + 1) * sizeof(WCHAR));
    if (!tmp) return FALSE;
    tmp[0] = 0;
    SendMessageW(cmb, CB_GETLBTEXT, sel, (LPARAM)tmp);
    StrCopy(buf, cap, tmp);
    ok = buf[0] != 0;
    HeapFree(GetProcessHeap(), 0, tmp);
    return ok;
}

DWORD RunCommandTimeout(const WCHAR* cmdline, DWORD timeoutMs, WCHAR** output)
{
    return RunCommandImpl(cmdline, timeoutMs, FALSE, output);
}

DWORD RunCommandAsUserTimeout(const WCHAR* cmdline, DWORD timeoutMs, WCHAR** output)
{
    return RunCommandImpl(cmdline, timeoutMs, TRUE, output);
}

BOOL DiagTcpOpen(const WCHAR* host, unsigned port, int timeoutMs)
{
    ADDRINFOW hints, *res = NULL;
    WCHAR ps[8];
    SOCKET s;
    u_long nb = 1;
    int r;
    BOOL ok = FALSE;

    StringCchPrintfW(ps, 8, L"%u", port);
    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (GetAddrInfoW(host, ps, &hints, &res) != 0 || !res) return FALSE;

    s = socket(res->ai_family, SOCK_STREAM, 0);
    if (s != INVALID_SOCKET) {
        ioctlsocket(s, FIONBIO, &nb);
        r = connect(s, res->ai_addr, (int)res->ai_addrlen);
        if (r == 0) {
            ok = TRUE;
        } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wset;
            struct timeval tv;
            FD_ZERO(&wset);
            FD_SET(s, &wset);
            tv.tv_sec  = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            if (select(0, NULL, &wset, NULL, &tv) > 0) {
                int so = 0, len = sizeof(so);
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&so, &len);
                ok = (so == 0);
            }
        }
        closesocket(s);
    }
    FreeAddrInfoW(res);
    return ok;
}

void AppendLogText(HWND hLog, const WCHAR* text)
{
    int len;
    if (!hLog || !text || !text[0]) return;
    len = GetWindowTextLengthW(hLog);
    /* 日志控件文本无上限：超过 40 万字符时丢弃最旧的一半，避免长时间运行内存持续增长 */
    if (len > 400000) {
        SendMessageW(hLog, EM_SETSEL, 0, len - 200000);
        SendMessageW(hLog, EM_REPLACESEL, FALSE, (LPARAM)L"");
        SendMessageW(hLog, EM_EMPTYUNDOBUFFER, 0, 0);
        len = 200000;
    }
    SendMessageW(hLog, EM_SETSEL, len, len);
    SendMessageW(hLog, EM_REPLACESEL, FALSE, (LPARAM)text);
}

static void RunCmdLogImpl(const WCHAR* cmd, BOOL asUser)
{
    WCHAR* out = NULL;
    DWORD rc = asUser ? RunCommandAsUser(cmd, &out) : RunCommand(cmd, &out);
    PostLog(L"%s %s", asUser ? L"> [登录用户]" : L">", cmd);
    if (out) {
        if (out[0]) PostLogRaw(out);
        HeapFree(GetProcessHeap(), 0, out);
    }
    if (rc == 0)
        PostLog(L"√ 成功");
    else
        PostLog(L"× 失败（退出码 %lu）", rc);
}

void RunCmdLog(const WCHAR* cmd)
{
    RunCmdLogImpl(cmd, FALSE);
}

void RunCmdLogAsUser(const WCHAR* cmd)
{
    RunCmdLogImpl(cmd, TRUE);
}

void RunPsLogAsUser(const WCHAR* ps)
{
    WCHAR cmd[2048];
    StringCchPrintfW(cmd, 2048,
                     L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
                     L"\"[Console]::OutputEncoding=[Text.Encoding]::UTF8; %s\"", ps);
    RunCmdLogAsUser(cmd);
}

typedef struct {
    WorkerFn fn;
    void*    param;
} WorkerCtx;

static DWORD WINAPI WorkerProc(LPVOID p)
{
    WorkerCtx* ctx = (WorkerCtx*)p;
    ctx->fn(ctx->param);
    HeapFree(GetProcessHeap(), 0, ctx);
    return 0;
}

BOOL RunWorker(WorkerFn fn, void* param)
{
    WorkerCtx* ctx;
    HANDLE t;
    ctx = (WorkerCtx*)HeapAlloc(GetProcessHeap(), 0, sizeof(WorkerCtx));
    if (!ctx) return FALSE;
    ctx->fn = fn;
    ctx->param = param;
    t = CreateThread(NULL, 0, WorkerProc, ctx, 0, NULL);
    if (!t) { HeapFree(GetProcessHeap(), 0, ctx); return FALSE; }
    CloseHandle(t);
    return TRUE;
}

static void PostHeapStr(UINT msg, WPARAM wp, const WCHAR* s)
{
    size_t n;
    WCHAR* heap;
    if (!g_hMain || !s) return;
    n = wcslen(s);
    heap = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(WCHAR));
    if (!heap) return;
    memcpy(heap, s, (n + 1) * sizeof(WCHAR));
    if (!PostMessageW(g_hMain, msg, wp, (LPARAM)heap))
        HeapFree(GetProcessHeap(), 0, heap);
}

void PostLog(const WCHAR* fmt, ...)
{
    WCHAR buf[2048], line[2112];
    SYSTEMTIME st;
    va_list ap;
    va_start(ap, fmt);
    StringCchVPrintfW(buf, 2048, fmt, ap);
    va_end(ap);
    GetLocalTime(&st);
    StringCchPrintfW(line, 2112, L"[%02u:%02u:%02u] %s",
                     st.wHour, st.wMinute, st.wSecond, buf);
    PostHeapStr(WM_APP_LOG, 0, line);
}

void PostLogRaw(const WCHAR* text)
{
    PostHeapStr(WM_APP_LOG_RAW, 0, text);
}

void LogDirect(HWND hLog, const WCHAR* fmt, ...)
{
    WCHAR buf[2048], line[2112];
    SYSTEMTIME st;
    va_list ap;
    va_start(ap, fmt);
    StringCchVPrintfW(buf, 2048, fmt, ap);
    va_end(ap);
    GetLocalTime(&st);
    StringCchPrintfW(line, 2112, L"[%02u:%02u:%02u] %s\r\n",
                     st.wHour, st.wMinute, st.wSecond, buf);
    AppendLogText(hLog, line);
}

void PostDone(BOOL ok, const WCHAR* summary)
{
    PostHeapStr(WM_APP_DONE, (WPARAM)(ok ? 1 : 0), summary);
}
