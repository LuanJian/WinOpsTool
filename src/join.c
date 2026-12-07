#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <strsafe.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <ifdef.h>
#include <windns.h>
#include <dsgetdc.h>
#include <lm.h>
#include "util.h"
#include "config.h"
#include "gui.h"
#include "pages.h"

#ifndef NETSETUP_JOIN_WITH_NEW_NAME
#define NETSETUP_JOIN_WITH_NEW_NAME 0x00000400
#endif

enum {
    IDC_DOM_REFRESH = ID_DOMAIN_BASE,
    IDC_DOM_GPUPDATE,
    IDC_DOM_DEFPOLICY,
    IDC_DOM_JOIN,
    IDC_DOM_UNJOIN,
    IDC_DOM_ENABLEADMIN,
    IDC_DOM_COMPMGMT,
    EDT_DOM_DOMAIN,
    EDT_DOM_OU,
    EDT_DOM_NEWNAME,
    EDT_DOM_USER,
    EDT_DOM_PASS,
    CHK_DOM_REBOOT,
    CHK_DOM_DELACCT,
    IDC_DIAG_RUN,
    IDC_NET_TEST,
    IDC_NCFG_NCPA,
    IDC_NCFG_FIREWALL,
    IDC_NCFG_DNS,
    IDC_NCFG_FLUSH,
    IDC_NCFG_WINSOCK,
    IDC_NCFG_RENEW
};

typedef struct {
    WCHAR domain[256], ou[512], user[256], pass[256], newName[64];
    BOOL  autoReboot, delAcct;
} DomParams;

enum { OP_DNS, OP_FLUSH, OP_WINSOCK, OP_RENEW };

typedef struct {
    int  op;
    WCHAR dns1[64], dns2[64];
} NetParams;

static HWND pnl, hLog;
static HWND ghJoin, ghNet;
static HWND edtDomain, edtOu, edtNewName, edtUser, edtPass;

static void Ip4ToStr(ULONG ipNet, WCHAR* out, size_t cap)
{
    BYTE* b = (BYTE*)&ipNet;
    /* sin_addr.s_addr 为网络字节序（大端），内存中 b[0] 是最高位八位组 */
    StringCchPrintfW(out, cap, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

static const WCHAR* JoinErrText(DWORD rc)
{
    switch (rc) {
    case 5:    return L"拒绝访问：请确认以管理员身份运行，且账号具有加域权限";
    case 87:   return L"参数无效：请检查域名或 OU 的 DN 格式（如 OU=IT,DC=corp,DC=com）";
    case 1311: return L"当前没有可用的登录服务器（域控不可达）";
    case 1326: return L"登录失败：用户名或密码不正确";
    case 1355: return L"找不到域或域控制器：请检查网络连通性与 DNS 配置";
    case 1722: return L"RPC 服务器不可用：域控制器无法访问";
    case 1907: return L"指定的用户账户不存在";
    case 2224: return L"域中已存在同名计算机账户（可尝试联系管理员重置该账户）";
    case 2691: return L"此计算机已经加入了域";
    case 2692: return L"此计算机尚未加入域";
    default:   return NULL;
    }
}

static void LogJoinResult(DWORD rc, const WCHAR* action)
{
    const WCHAR* msg = JoinErrText(rc);
    if (rc == NERR_Success) {
        PostLog(L"√ %s成功。", action);
    } else {
        if (msg) PostLog(L"× %s失败：%s", action, msg);
        else {
            WCHAR sys[512];
            SysErrText(rc, sys, 512);
            PostLog(L"× %s失败：%s（%lu）", action, sys, rc);
        }
    }
}

static void GetLocalName(WCHAR* buf, size_t cap)
{
    DWORD n = (DWORD)cap;
    if (!n || !GetComputerNameExW(ComputerNamePhysicalDnsHostname, buf, &n))
        buf[0] = 0;
}

static BOOL InDomain(void)
{
    LPWSTR buf = NULL;
    NETSETUP_JOIN_STATUS t;
    BOOL in = FALSE;
    if (NetGetJoinInformation(NULL, &buf, &t) == NERR_Success) {
        in = (t == NetSetupDomainName);
        NetApiBufferFree(buf);
    }
    return in;
}

/* 内置管理员账户（RID 500）的当前名称：账户可能已被改名，不能写死 "Administrator"。
 * 按本机 SAM 里的账户 SID 末段查（NetUserEnum + NetUserGetInfo 4），查不到回退默认名 */
static const WCHAR* BuiltinAdminName(WCHAR* name, size_t cap)
{
    USER_INFO_0* list = NULL;
    DWORD read = 0, total = 0, i;
    NET_API_STATUS st;

    if (cap < 3) return L"Administrator";
    StringCchCopyW(name, cap, L"Administrator");
    st = NetUserEnum(NULL, 0, FILTER_NORMAL_ACCOUNT, (LPBYTE*)&list, MAX_PREFERRED_LENGTH,
                      &read, &total, NULL);
    if (st != NERR_Success && st != ERROR_MORE_DATA) return name;
    for (i = 0; i < read; i++) {
        USER_INFO_4* ui = NULL;
        if (NetUserGetInfo(NULL, list[i].usri0_name, 4, (LPBYTE*)&ui) == NERR_Success) {
            PSID sid = ui->usri4_user_sid;
            if (IsValidSid(sid) && *GetSidSubAuthorityCount(sid) > 0 &&
                *GetSidSubAuthority(sid, (DWORD)*GetSidSubAuthorityCount(sid) - 1) == DOMAIN_USER_RID_ADMIN)
                StrCopy(name, cap, ui->usri4_name);
            NetApiBufferFree(ui);
        }
    }
    NetApiBufferFree(list);
    return name;
}

static void RebootSystem(void)
{
    if (!EnableShutdownPrivilege()) {
        PostLog(L"× 无法取得关机特权，请手动重启。");
        return;
    }
    /* 留 30 秒给操作者保存工作 */
    if (InitiateSystemShutdownExW(NULL,
            L"计算机将在 30 秒后重启以完成域配置变更，请保存工作。",
            30, TRUE, TRUE,
            SHTDN_REASON_MAJOR_SOFTWARE | SHTDN_REASON_FLAG_PLANNED))
        PostLog(L"系统将在 30 秒后重启...");
    else
        PostLog(L"× 重启命令执行失败（%lu），请手动重启。", GetLastError());
}

static void StatusWorker(void* param)
{
    LPWSTR buf = NULL;
    NETSETUP_JOIN_STATUS t;
    WCHAR name[64];
    DWORD rc;

    (void)param;

    GetLocalName(name, 64);
    rc = NetGetJoinInformation(NULL, &buf, &t);
    if (rc == NERR_Success) {
        PostLog(L"计算机名：%s  加域状态：%s  所属：%s", name,
                t == NetSetupDomainName ? L"已加入域" : L"工作组", buf);
        NetApiBufferFree(buf);
    } else {
        PostLog(L"计算机名：%s  加域状态：查询失败(%lu)", name, rc);
    }

    {
        PDOMAIN_CONTROLLER_INFOW pdci = NULL;
        rc = DsGetDcNameW(NULL, NULL, NULL, NULL, 0, &pdci);
        if (rc == ERROR_SUCCESS && pdci) {
            PostLog(L"域控制器：%s（站点：%s）",
                    pdci->DomainControllerName,
                    pdci->DcSiteName ? pdci->DcSiteName : L"默认");
            NetApiBufferFree(pdci);
        }
    }
    PostDone(TRUE, L"状态已刷新");
}

static void GpUpdateWorker(void* pv)
{
    (void)pv;
    RunCmdLog(L"gpupdate /force");
    PostDone(TRUE, L"组策略刷新完成");
}

static void EnableAdminWorker(void* pv)
{
    AppConfig* cfg = (AppConfig*)pv;
    WCHAR* pass = cfg->adminPassword;
    WCHAR adminName[64];
    const WCHAR* account;
    NET_API_STATUS rc;
    USER_INFO_1008 u1008;
    USER_INFO_1003 u1003;
    BOOL hasPass = !StrEmpty(pass);

    PostLog(L"—— 启用本地管理员 ——");
    account = BuiltinAdminName(adminName, 64);

    u1008.usri1008_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
    rc = NetUserSetInfo(NULL, (LPWSTR)account, 1008, (LPBYTE)&u1008, NULL);
    if (rc != NERR_Success) {
        WCHAR sys[512];
        SysErrText(rc, sys, 512);
        if (rc == 5)
            PostLog(L"× 启用失败：%s（%lu），请确认以管理员身份运行本程序。", sys, rc);
        else
            PostLog(L"× 启用失败：%s（%lu）", sys, rc);
        PostDone(FALSE, L"启用本地管理员失败");
        SecureZeroMemory(cfg, sizeof(*cfg));
        HeapFree(GetProcessHeap(), 0, cfg);
        return;
    }

    if (hasPass) {
        u1003.usri1003_password = pass;
        rc = NetUserSetInfo(NULL, (LPWSTR)account, 1003, (LPBYTE)&u1003, NULL);
        if (rc == NERR_Success)
            PostLog(L"√ 本地管理员已启用，密码已按 config.ini 设置");
        else {
            WCHAR sys[512];
            SysErrText(rc, sys, 512);
            PostLog(L"√ 本地管理员已启用；× 密码设置失败：%s（%lu），请手动设置。", sys, rc);
            PostDone(FALSE, L"账户已启用，但密码未生效");
            SecureZeroMemory(cfg, sizeof(*cfg));
            HeapFree(GetProcessHeap(), 0, cfg);
            return;
        }
    } else {
        PostLog(L"√ 本地管理员已启用（未设置密码）");
    }

    PostDone(TRUE, hasPass ? L"本地管理员已启用并设置密码" : L"本地管理员已启用（未设密码）");
    SecureZeroMemory(cfg, sizeof(*cfg));
    HeapFree(GetProcessHeap(), 0, cfg);
}

/* ---- 域设备记录重排（v0.0.21）----
 * 记录文件按日期分组、最新在最前：加域成功后整文件重写，
 * 每个日期组前插入 "--- YYYY-MM-DD 星期X ---" 分隔行（组间以空行隔开）。
 * 临时文件 + MoveFileExW 替换，重写失败不动原文件。 */

static int DomWeekday(int y, int m, int d)   /* 0=星期日（Zeller 公式） */
{
    int k, j, h;
    if (m < 3) { m += 12; y--; }
    k = y % 100; j = y / 100;
    h = (d + 13 * (m + 1) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
    return (h + 6) % 7;
}

static BOOL DomIsDateLine(const WCHAR* s, WCHAR* ymd)  /* 行首是否 YYYY-MM-DD */
{
    int i;
    if (wcslen(s) < 10) return FALSE;
    for (i = 0; i < 10; i++) {
        WCHAR c = s[i];
        if (i == 4 || i == 7) { if (c != L'-') return FALSE; }
        else if (c < L'0' || c > L'9') return FALSE;
    }
    if (ymd) {
        for (i = 0; i < 10; i++) ymd[i] = s[i];
        ymd[10] = 0;
    }
    return TRUE;
}

static BOOL DomRecordRewrite(const WCHAR* file, const WCHAR* newline)
{
    static const WCHAR* WEEK[] = { L"星期日", L"星期一", L"星期二", L"星期三",
                                   L"星期四", L"星期五", L"星期六" };
    HANDLE fh;
    DWORD sz, rd = 0;
    char* raw = NULL;
    WCHAR* old = NULL;
    WCHAR** lines = NULL;
    WCHAR* outBuf = NULL;
    LPSTR utf8 = NULL;
    WCHAR tmpFile[MAX_PATH + 8];
    WCHAR curDate[16];
    size_t outLen = 0, outCap;
    int n = 0, cap = 32, i, cp;
    BOOL ok = FALSE;

    /* 1) 读旧文件（UTF-8 + BOM） */
    fh = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL,
                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh != INVALID_HANDLE_VALUE) {
        sz = GetFileSize(fh, NULL);
        if (sz != INVALID_FILE_SIZE && sz > 3 && sz < 16 * 1024 * 1024) {
            DWORD off = 0;
            int wneed;
            raw = (char*)HeapAlloc(GetProcessHeap(), 0, sz);
            if (raw && ReadFile(fh, raw, sz, &rd, NULL) && rd >= 3) {
                if ((BYTE)raw[0] == 0xEF && (BYTE)raw[1] == 0xBB && (BYTE)raw[2] == 0xBF)
                    off = 3;
                wneed = MultiByteToWideChar(CP_UTF8, 0, raw + off, (int)(rd - off), NULL, 0);
                if (wneed > 0) {
                    old = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (wneed + 1) * sizeof(WCHAR));
                    if (old) {
                        MultiByteToWideChar(CP_UTF8, 0, raw + off, (int)(rd - off), old, wneed);
                        old[wneed] = 0;
                    }
                }
            }
            if (raw) HeapFree(GetProcessHeap(), 0, raw);
        }
        CloseHandle(fh);
    }

    /* 2) 行收集：新行在最前，其后旧数据行（跳过分隔行/空行，保持相对顺序） */
    lines = (WCHAR**)HeapAlloc(GetProcessHeap(), 0, cap * sizeof(WCHAR*));
    if (!lines) { if (old) HeapFree(GetProcessHeap(), 0, old); return FALSE; }
    lines[n] = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (wcslen(newline) + 1) * sizeof(WCHAR));
    if (!lines[n]) goto rewrite_exit;
    lstrcpyW(lines[n], newline);
    n++;
    if (old) {
        WCHAR* q = old;
        while (q && *q) {
            WCHAR* e = wcschr(q, L'\n');
            size_t len;
            if (e) *e = 0;
            len = wcslen(q);
            while (len && (q[len - 1] == L'\r' || q[len - 1] == L'\t' || q[len - 1] == L' '))
                q[--len] = 0;
            if (q[0] && wcsncmp(q, L"---", 3) != 0) {
                if (n >= cap) {
                    WCHAR** t = (WCHAR**)HeapReAlloc(GetProcessHeap(), 0,
                                                     lines, (size_t)cap * 2 * sizeof(WCHAR*));
                    if (!t) goto rewrite_exit;
                    lines = t; cap *= 2;
                }
                lines[n] = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (len + 1) * sizeof(WCHAR));
                if (lines[n]) {
                    lstrcpyW(lines[n], q);
                    n++;
                }
            }
            q = e ? e + 1 : NULL;
        }
    }

    /* 2.5) 按日期降序稳定排序：旧行的组序也严格倒序（同日期保持相对顺序） */
    for (i = 1; i < n; i++) {
        WCHAR* key = lines[i];
        WCHAR kd[16];
        int j = i - 1;
        if (!DomIsDateLine(key, kd)) kd[0] = 0;
        while (j >= 0) {
            WCHAR kj[16];
            if (!DomIsDateLine(lines[j], kj)) kj[0] = 0;
            if (lstrcmpW(kd, kj) <= 0) break;   /* 降序：key 更小或同日则停 */
            lines[j + 1] = lines[j];
            j--;
        }
        lines[j + 1] = key;
    }

    /* 3) 渲染：日期切换处插入分隔行 "--- YYYY-MM-DD 星期X ---"，
     *    分隔行前加一空行（首个分隔行除外），视觉分组更直观 */
    outCap = (size_t)(n + 1) * (64 + 512 + 8);
    outBuf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, outCap * sizeof(WCHAR));
    if (!outBuf) goto rewrite_exit;
    curDate[0] = 0;
    for (i = 0; i < n; i++) {
        WCHAR d[16];
        if (DomIsDateLine(lines[i], d) && lstrcmpW(d, curDate) != 0) {
            int y, m, dd, wd;
            lstrcpynW(curDate, d, 11);
            y  = (d[0] - L'0') * 1000 + (d[1] - L'0') * 100 + (d[2] - L'0') * 10 + (d[3] - L'0');
            m  = (d[5] - L'0') * 10 + (d[6] - L'0');
            dd = (d[8] - L'0') * 10 + (d[9] - L'0');
            wd = DomWeekday(y, m, dd);
            if (wd < 0 || wd > 6) wd = 0;
            StringCchPrintfW(outBuf + outLen, outCap - outLen,
                             L"%s--- %s %s ---\r\n",
                             outLen == 0 ? L"" : L"\r\n", d, WEEK[wd]);
            outLen += lstrlenW(outBuf + outLen);
        }
        StringCchPrintfW(outBuf + outLen, outCap - outLen, L"%s\r\n", lines[i]);
        outLen += lstrlenW(outBuf + outLen);
    }

    /* 4) 写临时文件（BOM + UTF-8）再原子替换 */
    cp = WideCharToMultiByte(CP_UTF8, 0, outBuf, (int)outLen, NULL, 0, NULL, NULL);
    if (cp <= 0) goto rewrite_exit;
    utf8 = (LPSTR)HeapAlloc(GetProcessHeap(), 0, (size_t)cp + 3);
    if (!utf8) goto rewrite_exit;
    utf8[0] = (char)0xEF; utf8[1] = (char)0xBB; utf8[2] = (char)0xBF;
    if (WideCharToMultiByte(CP_UTF8, 0, outBuf, (int)outLen, utf8 + 3, cp, NULL, NULL) == 0)
        goto rewrite_exit;
    StringCchPrintfW(tmpFile, MAX_PATH + 8, L"%s.tmp", file);
    fh = CreateFileW(tmpFile, GENERIC_WRITE, 0, NULL,
                     CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh == INVALID_HANDLE_VALUE) goto rewrite_exit;
    ok = WriteFile(fh, utf8, (DWORD)cp + 3, &rd, NULL) && rd == (DWORD)cp + 3;
    CloseHandle(fh);
    if (ok) ok = MoveFileExW(tmpFile, file, MOVEFILE_REPLACE_EXISTING);
    if (!ok) DeleteFileW(tmpFile);

rewrite_exit:
    if (lines) {
        for (i = 0; i < n; i++)
            if (lines[i]) HeapFree(GetProcessHeap(), 0, lines[i]);
        HeapFree(GetProcessHeap(), 0, lines);
    }
    if (old)   HeapFree(GetProcessHeap(), 0, old);
    if (outBuf) HeapFree(GetProcessHeap(), 0, outBuf);
    if (utf8)  HeapFree(GetProcessHeap(), 0, utf8);
    return ok;
}

static void JoinWorker(void* pv)
{
    DomParams* p = (DomParams*)pv;
    DWORD flags, rc;
    BOOL renamed = FALSE;
    WCHAR oldName[64];

    if (!StrEmpty(p->newName)) {
        WCHAR cur[64];
        GetLocalName(cur, 64);
        if (lstrcmpiW(cur, p->newName) != 0) {
            PostLog(L"设置新计算机名：%s（重启后生效）", p->newName);
            if (!SetComputerNameExW(ComputerNamePhysicalDnsHostname, p->newName)) {
                DWORD err = GetLastError();
                WCHAR sys[512];
                SysErrText(err, sys, 512);
                PostLog(L"× 改名失败：%s（%lu）", sys, err);
                PostDone(FALSE, L"改名失败");
                goto cleanup;
            }
            renamed = TRUE;
            StrCopy(oldName, 64, cur);
        }
    }

    PostLog(L"正在加入域：%s ...", p->domain);
    flags = NETSETUP_JOIN_DOMAIN | NETSETUP_ACCT_CREATE;
    if (renamed) flags |= NETSETUP_JOIN_WITH_NEW_NAME;
    rc = NetJoinDomain(NULL, p->domain,
                       StrEmpty(p->ou)   ? NULL : p->ou,
                       StrEmpty(p->user) ? NULL : p->user,
                       StrEmpty(p->pass) ? NULL : p->pass,
                       flags);
    LogJoinResult(rc, L"加域");
    if (rc != NERR_Success && renamed) {
        /* 加域失败：回滚计算机名，保持原状（重启前改名未生效，再改回即取消） */
        if (SetComputerNameExW(ComputerNamePhysicalDnsHostname, oldName))
            PostLog(L"已还原原计算机名\"%s\"，本机保持未加域、未改名状态。", oldName);
        else
            PostLog(L"× 计算机名回滚失败（错误 %lu）：重启后仍将改名为\"%s\"，请手动改回。",
                    GetLastError(), p->newName);
    }
    if (rc == NERR_Success) {
        WCHAR dir[MAX_PATH], file[MAX_PATH], host[64];
        WCHAR line[512];
        DWORD hn = 64;
        SYSTEMTIME st;

        host[0] = 0;
        if (renamed && !StrEmpty(p->newName))
            StrCopy(host, 64, p->newName);
        else {
            GetComputerNameExW(ComputerNamePhysicalDnsHostname, host, &hn);
            if (StrEmpty(host)) StrCopy(host, 64, p->newName);
        }
        GetLocalTime(&st);

        GetExeSubDir(dir, MAX_PATH, L"Domain");
        StringCchPrintfW(file, MAX_PATH, L"%s\\DomainDevices.txt", dir);

        StringCchPrintfW(line, 512,
            L"%04u-%02u-%02u %02u:%02u:%02u\t%s\t%s\t%s\t%s\r\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            p->domain,
            StrEmpty(p->user) ? L"-" : p->user,
            StrEmpty(p->ou)   ? L"-" : p->ou,
            host);

        if (DomRecordRewrite(file, line))
            PostLog(L"√ 设备名称已记录：%s", file);
        else
            PostLog(L"× 设备记录写入失败（%lu）。", GetLastError());

        if (p->autoReboot) RebootSystem();
        else PostLog(renamed ? L"改名与加域已完成，一次重启即可生效。"
                             : L"请重启计算机使设置生效。");
        PostDone(TRUE, L"加域成功，请重启电脑");
        goto cleanup;
    }
    PostDone(FALSE, L"加域失败");

cleanup:
    SecureZeroMemory(p->pass, sizeof(p->pass));
    SecureZeroMemory(p, sizeof(*p));
    HeapFree(GetProcessHeap(), 0, p);
}

static void UnjoinWorker(void* pv)
{
    DomParams* p = (DomParams*)pv;
    DWORD rc;

    PostLog(L"正在退出域 ...");
    rc = NetUnjoinDomain(NULL,
                         StrEmpty(p->user) ? NULL : p->user,
                         StrEmpty(p->pass) ? NULL : p->pass,
                         p->delAcct ? NETSETUP_ACCT_DELETE : 0);
    LogJoinResult(rc, L"退域");
    if (rc == NERR_Success) {
        PostLog(L"计算机已退出域。");
        if (p->autoReboot) RebootSystem();
        else               PostLog(L"请重启计算机使设置生效（之后将回到工作组）。");
        PostDone(TRUE, L"退域成功，请重启电脑");
    } else {
        PostDone(FALSE, L"退域失败");
    }
    SecureZeroMemory(p->pass, sizeof(p->pass));
    SecureZeroMemory(p, sizeof(*p));
    HeapFree(GetProcessHeap(), 0, p);
}

static BOOL ResolveV4(const WCHAR* host, IN_ADDR* out)
{
    ADDRINFOW hints;
    ADDRINFOW* res = NULL;
    BOOL ok = FALSE;

    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (GetAddrInfoW(host, NULL, &hints, &res) == 0 && res) {
        *out = ((SOCKADDR_IN*)res->ai_addr)->sin_addr;
        ok = TRUE;
        FreeAddrInfoW(res);
    }
    return ok;
}

static BOOL PingHost(const WCHAR* host, int timeoutMs, DWORD* rtt)
{
    IN_ADDR addr;
    HANDLE hIcmp;
    static const char payload[9] = "pingping";
    struct { ICMP_ECHO_REPLY r; char pad[64]; } rep;
    DWORD n;

    *rtt = 0;
    if (!ResolveV4(host, &addr)) return FALSE;
    hIcmp = IcmpCreateFile();
    if (hIcmp == INVALID_HANDLE_VALUE) return FALSE;
    ZeroMemory(&rep, sizeof(rep));
    n = IcmpSendEcho(hIcmp, *(IPAddr*)&addr, (LPVOID)payload, sizeof(payload) - 1,
                     NULL, &rep, sizeof(rep), (UINT)timeoutMs);
    IcmpCloseHandle(hIcmp);
    if (n > 0 && rep.r.Status == IP_SUCCESS) {
        *rtt = rep.r.RoundTripTime;
        return TRUE;
    }
    return FALSE;
}

static const WCHAR* OperText(IF_OPER_STATUS s)
{
    switch (s) {
    case IfOperStatusUp:             return L"已连接";
    case IfOperStatusDown:           return L"未连接";
    case IfOperStatusTesting:        return L"测试中";
    case IfOperStatusDormant:        return L"挂起";
    case IfOperStatusNotPresent:     return L"设备不存在";
    case IfOperStatusLowerLayerDown: return L"底层链路断开";
    default:                         return L"未知";
    }
}

static int DiagAdapters(void)
{
    ULONG sz = 16 * 1024;
    DWORD ret = ERROR_SUCCESS;
    PIP_ADAPTER_ADDRESSES aa = NULL, p;
    int fails = 0, live = 0;

    for (;;) {
        aa = (PIP_ADAPTER_ADDRESSES)HeapAlloc(GetProcessHeap(), 0, sz);
        if (!aa) return 0;
        ret = GetAdaptersAddresses(AF_INET,
              GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
              NULL, aa, &sz);
        if (ret != ERROR_BUFFER_OVERFLOW) break;
        HeapFree(GetProcessHeap(), 0, aa);
        aa = NULL;
        if (sz > 1024 * 1024) break;
    }
    if (ret != NO_ERROR || !aa) {
        PostLog(L"[网卡] × 获取网络适配器信息失败（%lu）", ret);
        if (aa) HeapFree(GetProcessHeap(), 0, aa);
        return 1;
    }

    for (p = aa; p; p = p->Next) {
        WCHAR ip[64], gw[64], dns[64], mac[64];
        IP_ADAPTER_UNICAST_ADDRESS* u;
        IP_ADAPTER_GATEWAY_ADDRESS_LH* g;
        IP_ADAPTER_DNS_SERVER_ADDRESS* d;
        DWORD i;

        if (p->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;

        StringCchPrintfW(mac, 64, L"");
        for (i = 0; i < p->PhysicalAddressLength && i < 8; i++)
            StringCchPrintfW(mac + wcslen(mac), 64 - wcslen(mac), L"%02X-", p->PhysicalAddress[i]);
        if (wcslen(mac)) mac[wcslen(mac) - 1] = 0;

        PostLog(L"[网卡] %s（%s）%s  MAC：%s",
                p->FriendlyName, p->Description, OperText(p->OperStatus), mac);

        ip[0] = 0;
        for (u = p->FirstUnicastAddress; u; u = u->Next) {
            if (u->Address.lpSockaddr->sa_family == AF_INET) {
                Ip4ToStr(((SOCKADDR_IN*)u->Address.lpSockaddr)->sin_addr.s_addr, ip, 64);
                PostLog(L"  IPv4：%s /%u", ip, (unsigned)u->OnLinkPrefixLength);
            }
        }

        if (p->OperStatus == IfOperStatusUp) live++;

        gw[0] = 0;
        for (g = p->FirstGatewayAddress; g; g = g->Next) {
            if (g->Address.lpSockaddr->sa_family == AF_INET) {
                WCHAR one[64];
                Ip4ToStr(((SOCKADDR_IN*)g->Address.lpSockaddr)->sin_addr.s_addr, one, 64);
                if (!gw[0]) StrCopy(gw, 64, one);
                else        StrFmt(gw, 64, L"%s, %s", gw, one);
            }
        }

        dns[0] = 0;
        for (d = p->FirstDnsServerAddress; d; d = d->Next) {
            if (d->Address.lpSockaddr->sa_family == AF_INET) {
                WCHAR one[64];
                Ip4ToStr(((SOCKADDR_IN*)d->Address.lpSockaddr)->sin_addr.s_addr, one, 64);
                if (!dns[0]) StrCopy(dns, 64, one);
                else         StrFmt(dns, 64, L"%s, %s", dns, one);
            }
        }
        PostLog(L"  网关：%s  DNS：%s",
                gw[0] ? gw : L"（无）", dns[0] ? dns : L"（未设置）");

        if (p->OperStatus == IfOperStatusUp && !ip[0]) {
            PostLog(L"  × 网卡已连接但没有获取到 IPv4 地址（DHCP 可能异常）");
            fails++;
        }
    }
    HeapFree(GetProcessHeap(), 0, aa);
    if (!live) { PostLog(L"[网卡] × 没有处于连接状态的物理网卡"); fails++; }
    return fails;
}

static void DiagPingExt(const AppConfig* cfg, int* fails)
{
    DWORD rtt;
    if (PingHost(cfg->extPing, 2000, &rtt))
        PostLog(L"[外网] Ping %s √ 正常，延迟 %lu ms", cfg->extPing, rtt);
    else {
        PostLog(L"[外网] Ping %s × 不通（无法访问外网，或该地址被限制）", cfg->extPing);
        (*fails)++;
    }
}

static void DiagCorpDns(const AppConfig* cfg, int* fails)
{
    ADDRINFOW hints, *res = NULL;
    WCHAR ip[64];
    if (StrEmpty(cfg->corpDomain)) return;
    ZeroMemory(&hints, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (GetAddrInfoW(cfg->corpDomain, NULL, &hints, &res) == 0 && res) {
        Ip4ToStr(((SOCKADDR_IN*)res->ai_addr)->sin_addr.s_addr, ip, 64);
        PostLog(L"[DNS] 解析公司域名 %s √ -> %s", cfg->corpDomain, ip);
        FreeAddrInfoW(res);
    } else {
        PostLog(L"[DNS] 解析公司域名 %s × 失败（当前 DNS 无法解析公司域名，请检查 DNS 配置）",
                cfg->corpDomain);
        (*fails)++;
    }
}

static void DiagDomainEnv(const AppConfig* cfg, int* fails)
{
    DNS_STATUS st;
    PDNS_RECORD pr = NULL;
    WCHAR qname[300];
    int srvCount = 0;
    PDNS_RECORD r;
    PDOMAIN_CONTROLLER_INFOW pdci = NULL;
    DWORD rc;

    if (StrEmpty(cfg->domain)) {
        PostLog(L"[域环境] config.ini 未配置 domain，跳过域检查");
        return;
    }

    StringCchPrintfW(qname, 300, L"_ldap._tcp.dc._msdcs.%s", cfg->domain);
    st = DnsQuery_W(qname, DNS_TYPE_SRV, DNS_QUERY_STANDARD, NULL, &pr, NULL);
    if (st == 0 && pr) {
        for (r = pr; r; r = r->pNext)
            if (r->wType == DNS_TYPE_SRV) {
                PostLog(L"[域SRV] √ 域控制器：%s:%u",
                        r->Data.SRV.pNameTarget, (unsigned)r->Data.SRV.wPort);
                srvCount++;
            }
        DnsRecordListFree(pr, DnsFreeRecordList);
    }
    if (srvCount == 0) {
        PostLog(L"[域SRV] × 未查询到域控制器 SRV 记录（%s）——当前 DNS 无法定位域 %s",
                st == 0 ? L"无记录" : L"查询失败", cfg->domain);
        (*fails)++;
    }

    rc = DsGetDcNameW(NULL, cfg->domain, NULL, NULL, 0, &pdci);
    if (rc == ERROR_SUCCESS && pdci) {
        DWORD rtt;
        WCHAR dcHost[256];
        StrCopy(dcHost, 256, pdci->DomainControllerName);
        if (dcHost[0] == L'\\' && dcHost[1] == L'\\') memmove(dcHost, dcHost + 2, 254 * sizeof(WCHAR));
        if (PingHost(dcHost, 2000, &rtt))
            PostLog(L"[域控] %s（站点：%s）√ 可达，延迟 %lu ms",
                    pdci->DomainControllerName,
                    pdci->DcSiteName ? pdci->DcSiteName : L"默认", rtt);
        else {
            PostLog(L"[域控] %s（站点：%s）× 无法连通（Ping 失败）",
                    pdci->DomainControllerName,
                    pdci->DcSiteName ? pdci->DcSiteName : L"默认");
            (*fails)++;
        }
        NetApiBufferFree(pdci);
    } else {
        PostLog(L"[域控] × 无法定位域控制器（错误 %lu）", rc);
        (*fails)++;
    }
}

static void DiagPorts(const AppConfig* cfg, int* fails)
{
    const WCHAR* p = cfg->portTargets;

    if (StrEmpty(cfg->portTargets)) return;
    while (*p) {
        WCHAR item[256];
        const WCHAR* comma = wcschr(p, L',');
        size_t n = comma ? (size_t)(comma - p) : wcslen(p);
        WCHAR* colon;

        if (n == 0) { if (!comma) break; p = comma + 1; continue; }
        if (n >= 256) n = 255;
        memcpy(item, p, n * sizeof(WCHAR));
        item[n] = 0;
        p = comma ? comma + 1 : p + wcslen(p);

        colon = wcschr(item, L':');
        if (colon) {
            unsigned port = (unsigned)_wtoi(colon + 1);
            *colon = 0;
            if (port > 0 && !StrEmpty(item)) {
                if (DiagTcpOpen(item, port, 3000))
                    PostLog(L"[端口] %s:%u √ 可连接", item, port);
                else {
                    PostLog(L"[端口] %s:%u × 无法连接", item, port);
                    (*fails)++;
                }
            }
        }
    }
}

static WCHAR wLowerW(WCHAR c)
{
    return (c >= L'A' && c <= L'Z') ? (WCHAR)(c + 32) : c;
}

static BOOL StrContainsI(const WCHAR* s, const WCHAR* kw)
{
    size_t kl = wcslen(kw);
    size_t i;
    if (!kl) return FALSE;
    for (; *s; s++) {
        for (i = 0; i < kl; i++)
            if (wLowerW(s[i]) != wLowerW(kw[i])) break;
        if (i == kl) return TRUE;
    }
    return FALSE;
}

static void DiagVpn(void)
{
    static const WCHAR* kws[] = {
        L"vpn", L"tap-", L"tun", L"wireguard", L"openvpn",
        L"anyconnect", L"pulse", L"sangfor", L"easyconnect", L"深信服",
        L"fortinet", L"globalprotect", L"l2tp", L"sstp",
        L"clash", L"v2ray", L"shadowsocks"
    };
    ULONG sz = 16 * 1024;
    DWORD ret = ERROR_SUCCESS;
    PIP_ADAPTER_ADDRESSES aa = NULL, p;
    int found = 0;

    for (;;) {
        aa = (PIP_ADAPTER_ADDRESSES)HeapAlloc(GetProcessHeap(), 0, sz);
        if (!aa) return;
        ret = GetAdaptersAddresses(AF_INET,
              GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
              NULL, aa, &sz);
        if (ret != ERROR_BUFFER_OVERFLOW) break;
        HeapFree(GetProcessHeap(), 0, aa);
        aa = NULL;
        if (sz > 1024 * 1024) break;
    }
    if (ret != NO_ERROR || !aa) {
        if (aa) HeapFree(GetProcessHeap(), 0, aa);
        return;
    }

    for (p = aa; p; p = p->Next) {
        BOOL hit = FALSE;
        size_t i;
        WCHAR ip[64];
        IP_ADAPTER_UNICAST_ADDRESS* u;

        if (p->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        if (p->IfType == IF_TYPE_PPP) hit = TRUE;
        for (i = 0; i < sizeof(kws) / sizeof(kws[0]) && !hit; i++) {
            if (StrContainsI(p->FriendlyName, kws[i]) ||
                StrContainsI(p->Description,  kws[i]))
                hit = TRUE;
        }
        if (!hit) continue;

        ip[0] = 0;
        for (u = p->FirstUnicastAddress; u; u = u->Next) {
            if (u->Address.lpSockaddr->sa_family == AF_INET) {
                Ip4ToStr(((SOCKADDR_IN*)u->Address.lpSockaddr)->sin_addr.s_addr, ip, 64);
                break;
            }
        }
        PostLog(L"[VPN] %s现 VPN 虚拟网卡：%s（%s）状态：%s%s%s",
                found ? L"另发" : L"发", p->FriendlyName, p->Description,
                OperText(p->OperStatus), ip[0] ? L"   IPv4：" : L"", ip);
        found++;
    }
    HeapFree(GetProcessHeap(), 0, aa);

    if (!found) {
        PostLog(L"[VPN] 未检测到 VPN 虚拟网卡");
    }
}

static BOOL ProxyParse(const WCHAR* srv, WCHAR* host, size_t hostCap, unsigned* port)
{
    const WCHAR* seg = srv;
    WCHAR* colon;
    WCHAR buf[256];
    size_t n;

    if (wcschr(srv, L'=')) {
        const WCHAR* best = NULL;
        const WCHAR* s = srv;
        while (*s) {
            const WCHAR* eq   = wcschr(s, L'=');
            const WCHAR* semi = wcschr(s, L';');
            size_t sl = (eq ? eq : (semi ? semi : s + wcslen(s))) - s;
            if (eq) {
                if (_wcsnicmp(s, L"http", sl < 4 ? sl : 4) == 0) { best = eq + 1; break; }
                if (!best) best = eq + 1;
            }
            if (!semi) break;
            s = semi + 1;
        }
        if (!best) return FALSE;
        seg = best;
    }

    n = wcslen(seg);
    if (n == 0 || n >= 256) return FALSE;
    memcpy(buf, seg, n * sizeof(WCHAR)); buf[n] = 0;
    if (_wcsnicmp(buf, L"http://", 7) == 0)
        memmove(buf, buf + 7, (wcslen(buf + 7) + 1) * sizeof(WCHAR));
    else if (_wcsnicmp(buf, L"https://", 8) == 0)
        memmove(buf, buf + 8, (wcslen(buf + 8) + 1) * sizeof(WCHAR));

    colon = wcschr(buf, L':');
    if (!colon) {
        StrCopy(host, hostCap, buf);
        *port = 80;
        return host[0] != 0;
    }
    *port = (unsigned)_wtoi(colon + 1);
    *colon = 0;
    StrCopy(host, hostCap, buf);
    return host[0] != 0 && *port > 0;
}

static void DiagProxy(int* fails)
{
    HKEY k;
    (void)fails;
    if (!LoggedHKOpen(L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings",
                      KEY_READ, &k))
        return;
    {
        DWORD enable = 0, sz = sizeof(enable), type;
        WCHAR srv[512];
        if (RegQueryValueExW(k, L"ProxyEnable", NULL, &type, (BYTE*)&enable, &sz) == ERROR_SUCCESS && enable) {
            sz = sizeof(srv); srv[0] = 0;
            if (RegQueryValueExW(k, L"ProxyServer", NULL, &type, (BYTE*)srv, &sz) == ERROR_SUCCESS && srv[0]) {
                WCHAR host[256];
                unsigned port = 0;
                PostLog(L"[代理] 系统代理已启用：%s", srv);
                if (ProxyParse(srv, host, 256, &port)) {
                    if (DiagTcpOpen(host, port, 2000))
                        PostLog(L"[代理] √ 代理服务器 %s:%u 可连接", host, port);
                    else {
                        PostLog(L"[代理] × %s:%u 无法连接——代理已启用但代理进程未运行/端口已变，"
                                L"此时会导致所有网页都打不开", host, port);
                        (*fails)++;
                    }
                }
            } else {
                PostLog(L"[代理] 系统代理已启用（未取到地址）");
            }
            sz = sizeof(srv); srv[0] = 0;
            if (RegQueryValueExW(k, L"ProxyOverride", NULL, &type, (BYTE*)srv, &sz) == ERROR_SUCCESS && srv[0])
                PostLog(L"[代理] 例外列表（不走代理直连）：%s", srv);
        } else {
            PostLog(L"[代理] 未启用系统代理");
        }
        sz = sizeof(srv);
        srv[0] = 0;
        if (RegQueryValueExW(k, L"AutoConfigURL", NULL, &type, (BYTE*)srv, &sz) == ERROR_SUCCESS && srv[0])
            PostLog(L"  PAC 脚本：%s", srv);
    }
    RegCloseKey(k);
}

static void DiagServices(int* fails)
{
    static const struct { const WCHAR* svc; const WCHAR* name; } svcs[] = {
        { L"Dhcp",            L"Dhcp 客户端服务" },
        { L"Dnscache",        L"DNS Client 服务" },
        { L"LanmanWorkstation", L"工作站服务(访问共享/域)" },
        { L"NlaSvc",          L"网络位置感知服务" },
    };
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    int i;
    if (!scm) {
        PostLog(L"[服务] 无法打开服务管理器（%lu）", GetLastError());
        return;
    }
    for (i = 0; i < (int)(sizeof(svcs) / sizeof(svcs[0])); i++) {
        SC_HANDLE svc = OpenServiceW(scm, svcs[i].svc, SERVICE_QUERY_STATUS);
        if (svc) {
            SERVICE_STATUS st;
            if (QueryServiceStatus(svc, &st)) {
                BOOL run = (st.dwCurrentState == SERVICE_RUNNING);
                PostLog(L"[服务] %s：%s", svcs[i].name, run ? L"√ 运行中" : L"× 未运行");
                if (!run) (*fails)++;
            }
            CloseServiceHandle(svc);
        } else {
            PostLog(L"[服务] %s：不存在", svcs[i].name);
        }
    }
    CloseServiceHandle(scm);
}

static void DiagWorker(void* param)
{
    AppConfig cfg;
    int fails = 0;

    (void)param;
    ConfigLoad(&cfg);

    fails += DiagAdapters();
    DiagPingExt(&cfg, &fails);
    DiagCorpDns(&cfg, &fails);
    DiagDomainEnv(&cfg, &fails);
    DiagPorts(&cfg, &fails);
    DiagVpn();
    DiagProxy(&fails);
    DiagServices(&fails);

    if (fails == 0)
        PostLog(L"体检结论：√ 各项检查均正常");
    else
        PostLog(L"体检结论：× 发现 %d 项异常，请检查上方标记 × 的项目", fails);
    PostDone(fails == 0, fails == 0 ? L"体检完成：各项正常" : L"体检完成：存在异常项");
}

static BOOL ValidNetTarget(const WCHAR* s)
{
    for (; *s; s++) {
        WCHAR c = *s;
        if ((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') ||
            (c >= L'A' && c <= L'Z') || c == L'.' || c == L':' ||
            c == L'-' || c == L'_')
            continue;
        return FALSE;
    }
    return TRUE;
}

static BOOL RequireTarget(WCHAR* target, const WCHAR* action)
{
    if (!StrEmpty(target) && ValidNetTarget(target)) return TRUE;
    if (StrEmpty(target))
        PostLog(L"× 未填写目标地址。请先在\"目标地址\"中填入 IP 或域名，再执行%s。", action);
    else
        PostLog(L"× 目标地址含非法字符（仅允许字母数字与 . : - _）。");
    PostDone(FALSE, L"目标地址无效");
    HeapFree(GetProcessHeap(), 0, target);
    return FALSE;
}

static void TracertWorker(void* pv)
{
    WCHAR* target = (WCHAR*)pv;
    WCHAR cmd[512];

    if (!RequireTarget(target, L"路由跟踪")) return;
    StringCchPrintfW(cmd, 512, L"tracert -d -w 600 -h 15 %s", target);
    RunCmdLog(cmd);
    PostDone(TRUE, L"路由跟踪完成");
    HeapFree(GetProcessHeap(), 0, target);
}

static void PingWorker(void* pv)
{
    WCHAR* target = (WCHAR*)pv;
    WCHAR cmd[512];

    if (!RequireTarget(target, L"Ping")) return;
    StringCchPrintfW(cmd, 512, L"ping -n 4 -w 1500 %s", target);
    RunCmdLog(cmd);
    PostDone(TRUE, L"Ping 完成");
    HeapFree(GetProcessHeap(), 0, target);
}

static void NslookupWorker(void* pv)
{
    WCHAR* target = (WCHAR*)pv;
    WCHAR cmd[512];

    if (!RequireTarget(target, L"DNS 解析")) return;
    StringCchPrintfW(cmd, 512, L"nslookup %s", target);
    RunCmdLog(cmd);
    PostDone(TRUE, L"nslookup 完成");
    HeapFree(GetProcessHeap(), 0, target);
}

static void IpconfigWorker(void* pv)
{
    HeapFree(GetProcessHeap(), 0, pv);
    RunCmdLog(L"ipconfig /all");
    PostDone(TRUE, L"ipconfig 完成");
}

static void NetstatWorker(void* pv)
{
    HeapFree(GetProcessHeap(), 0, pv);
    RunCmdLog(L"netstat -ano");
    PostDone(TRUE, L"netstat 完成");
}

#define NT_W 640
#define NT_H 430

enum {
    NT_EDT_HOST = 200,
    NT_BTN_PING,
    NT_BTN_NSLOOKUP,
    NT_BTN_IPCONFIG,
    NT_BTN_NETSTAT,
    NT_BTN_TRACE,
    NT_BTN_PORTS
};

static HWND g_ntWnd, g_ntEdt, g_ntLog;

static void PortTestWorker(void* pv)
{
    WCHAR* target = (WCHAR*)pv;
    BOOL p445, p139;

    if (!RequireTarget(target, L"端口测试")) return;
    p445 = DiagTcpOpen(target, 445, 3000);
    p139 = DiagTcpOpen(target, 139, 3000);
    PostLog(L"[SMB] %s  TCP445（SMB over TCP）：%s  TCP139（NetBIOS）：%s", target,
            p445 ? L"√ 通" : L"× 不通", p139 ? L"√ 通" : L"× 不通");
    PostDone(p445 || p139, p445 || p139 ? L"端口测试通过" : L"SMB 端口不通");
    HeapFree(GetProcessHeap(), 0, target);
}

static void NetTestStart(WorkerFn fn, BOOL needTarget, const WCHAR* status)
{
    WCHAR host[256];
    WCHAR* heap;

    if (UiBusy()) { MessageBeep(MB_ICONEXCLAMATION); return; }
    GetWindowTextW(g_ntEdt, host, 256);
    if (needTarget && StrEmpty(host)) {
        MessageBoxW(g_ntWnd, L"请先填写目标地址（IP 或域名）。", APP_TITLE, MB_ICONWARNING);
        return;
    }
    heap = (WCHAR*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 256 * sizeof(WCHAR));
    if (!heap) return;
    StrCopy(heap, 256, host);
    SetActiveLog(g_ntLog);
    UiSetBusy(TRUE);
    SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)status);
    if (!RunWorker(fn, heap)) {
        HeapFree(GetProcessHeap(), 0, heap);
        UiSetBusy(FALSE);
        MessageBoxW(g_ntWnd, L"启动操作线程失败。", APP_TITLE, MB_ICONERROR);
    }
}

static LRESULT CALLBACK NetTestProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        static const struct {
            int id; const WCHAR* text; int x, w; BOOL needTarget; WorkerFn fn; const WCHAR* status;
        } btns[] = {
            { NT_BTN_PING,     L"Ping",             12,  80, TRUE,  PingWorker,     L"正在 Ping..." },
            { NT_BTN_NSLOOKUP, L"nslookup",        100,  90, TRUE,  NslookupWorker, L"正在解析 DNS..." },
            { NT_BTN_IPCONFIG, L"ipconfig",        198,  90, FALSE, IpconfigWorker, L"正在读取 IP 配置..." },
            { NT_BTN_NETSTAT,  L"netstat",         296,  90, FALSE, NetstatWorker,  L"正在读取连接状态..." },
            { NT_BTN_TRACE,    L"tracert",         394,  90, TRUE,  TracertWorker,  L"正在路由跟踪..." },
            { NT_BTN_PORTS,    L"端口测试 445/139", 492, 136, TRUE,  PortTestWorker, L"正在测试 SMB 端口..." }
        };
        AppConfig cfg;
        int i;

        GuiLabel(hwnd, 0, L"目标地址：", 12, 16, 64, 18);
        g_ntEdt = GuiEdit(hwnd, NT_EDT_HOST, 80, 12, NT_W - 92, GUI_CTL_H, 0);
        for (i = 0; i < 6; i++)
            GuiButton(hwnd, btns[i].id, btns[i].text, btns[i].x, 46, btns[i].w, 30);
        g_ntLog = GuiLog(hwnd, 0, 12, 84, NT_W - 24, NT_H - 96);
        SetActiveLog(g_ntLog);
        ConfigLoad(&cfg);
        SetWindowTextW(g_ntEdt, cfg.smbHost);
        LogDirect(g_ntLog, L"填写目标地址后点击对应测试按钮，结果输出到本日志区。");
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam), code = HIWORD(wParam);
        static const struct { int id; BOOL needTarget; WorkerFn fn; const WCHAR* status; } map[] = {
            { NT_BTN_PING,     TRUE,  PingWorker,     L"正在 Ping..." },
            { NT_BTN_NSLOOKUP, TRUE,  NslookupWorker, L"正在解析 DNS..." },
            { NT_BTN_IPCONFIG, FALSE, IpconfigWorker, L"正在读取 IP 配置..." },
            { NT_BTN_NETSTAT,  FALSE, NetstatWorker,  L"正在读取连接状态..." },
            { NT_BTN_TRACE,    TRUE,  TracertWorker,  L"正在路由跟踪..." },
            { NT_BTN_PORTS,    TRUE,  PortTestWorker, L"正在测试 SMB 端口..." }
        };
        int i;

        if (code != BN_CLICKED) return 0;
        for (i = 0; i < 6; i++) {
            if (map[i].id == id) {
                NetTestStart(map[i].fn, map[i].needTarget, map[i].status);
                return 0;
            }
        }
        return 0;
    }

    case WM_SIZE:
        if (g_ntEdt) MoveWindow(g_ntEdt, GuiScale(80), GuiScale(12),
                                LOWORD(lParam) - GuiScale(92), GuiScale(24), TRUE);
        if (g_ntLog) MoveWindow(g_ntLog, GuiScale(12), GuiScale(84),
                                LOWORD(lParam) - GuiScale(24),
                                HIWORD(lParam) - GuiScale(96), TRUE);
        return 0;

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

    case WM_CLOSE:
        if (UiBusy()) { MessageBeep(MB_ICONEXCLAMATION); return 0; }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_ntWnd = g_ntEdt = g_ntLog = NULL;
        SetActiveLog(hLog);
        EnableWindow(GetMainHwnd(), TRUE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void NetTest_Open(HWND main)
{
    WNDCLASSW wc;
    RECT r;
    static BOOL clsDone = FALSE;

    if (g_ntWnd) { SetForegroundWindow(g_ntWnd); return; }

    if (!clsDone) {
        ZeroMemory(&wc, sizeof(wc));
        wc.lpfnWndProc   = NetTestProc;
        wc.hInstance     = GetModuleHandleW(NULL);
        wc.hbrBackground = GuiPanelBrush();
        wc.lpszClassName = L"WinOpsNetTest";
        wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        clsDone = TRUE;
    }

    GetWindowRect(main, &r);
    g_ntWnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"WinOpsNetTest", L"网络测试",
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                              r.left + (r.right - r.left - GuiScale(NT_W)) / 2,
                              r.top  + (r.bottom - r.top - GuiScale(NT_H)) / 2,
                              GuiScale(NT_W), GuiScale(NT_H),
                              main, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_ntWnd) return;
    EnableWindow(main, FALSE);
    ShowWindow(g_ntWnd, SW_SHOW);
    UpdateWindow(g_ntWnd);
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

    PostLog(L"—— 默认策略 ——");

    /* 原「先删后写」代码删的是写错路径（Windows\NTCurrentVersion）下的值，实际不生效，已删除 */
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
        DefPolicySet(L"SOFTWARE\\Policies\\Microsoft\\Windows\\NetworkProvider\\LanmanWorkstations",
                     L"AllowInsecureGuestAuth", 1,
                     L"启用不安全的来宾登录 -> 已启用", &applied);

    PostLog(L"默认策略完成：%d 项已执行。", applied);
    if (applied > 0)
        RunCmdLog(L"gpupdate /force");
    else
        PostLog(L"本次无策略写入，跳过刷新组策略。");
    PostDone(applied > 0, applied > 0 ? L"默认策略已应用" : L"默认策略未执行");
    HeapFree(GetProcessHeap(), 0, p);
}

/* ncpa.cpl/firewall.cpl 经 control.exe 宿主启动：提权进程直接 ShellExecute .cpl
 * 在 Win11 上报错误 31（ERROR_GEN_FAILURE） */
static void OpenNcpa(void)
{
    HINSTANCE rc = ShellOpenSys(NULL, L"control.exe", L"ncpa.cpl");
    if ((INT_PTR)rc <= 32)
        MessageBoxW(pnl, L"无法打开\"网络连接\"（ncpa.cpl），请手动从控制面板进入。",
                    APP_TITLE, MB_ICONWARNING);
}

static void OpenFirewall(void)
{
    HINSTANCE rc = ShellOpenSys(NULL, L"control.exe", L"firewall.cpl");
    if ((INT_PTR)rc <= 32)
        MessageBoxW(pnl, L"无法打开\"防火墙\"（firewall.cpl），请手动从控制面板进入。",
                    APP_TITLE, MB_ICONWARNING);
}

static void OpenCompmgmt(void)
{
    HINSTANCE rc = ShellOpenSys(NULL, L"compmgmt.msc", NULL);
    if ((INT_PTR)rc <= 32)
        MessageBoxW(pnl, L"无法打开\"计算机管理\"（compmgmt.msc），请手动从开始菜单进入。",
                    APP_TITLE, MB_ICONWARNING);
}

static BOOL FindActiveAdapter(WCHAR* name, size_t cap)
{
    ULONG sz = 16 * 1024, ret;
    PIP_ADAPTER_ADDRESSES aa = NULL, p, best = NULL;

    for (;;) {
        aa = (PIP_ADAPTER_ADDRESSES)HeapAlloc(GetProcessHeap(), 0, sz);
        if (!aa) return FALSE;
        ret = GetAdaptersAddresses(AF_INET,
              GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, NULL, aa, &sz);
        if (ret != ERROR_BUFFER_OVERFLOW) break;
        HeapFree(GetProcessHeap(), 0, aa);
        aa = NULL;
        if (sz > 1024 * 1024) break;
    }
    if (ret != NO_ERROR || !aa) {
        if (aa) HeapFree(GetProcessHeap(), 0, aa);
        return FALSE;
    }

    for (p = aa; p; p = p->Next) {
        BOOL hasV4 = FALSE, hasGw = FALSE;
        PIP_ADAPTER_UNICAST_ADDRESS ua;
        PIP_ADAPTER_GATEWAY_ADDRESS gw;
        if (p->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        if (p->OperStatus != IfOperStatusUp) continue;
        for (ua = p->FirstUnicastAddress; ua; ua = ua->Next)
            if (ua->Address.lpSockaddr && ua->Address.lpSockaddr->sa_family == AF_INET)
                hasV4 = TRUE;
        for (gw = p->FirstGatewayAddress; gw; gw = gw->Next)
            if (gw->Address.lpSockaddr && gw->Address.lpSockaddr->sa_family == AF_INET)
                hasGw = TRUE;
        if (!hasV4) continue;
        if (hasGw) { best = p; break; }
        if (!best && p->IfType == IF_TYPE_ETHERNET_CSMACD) best = p;
        if (!best) best = p;
    }
    if (best) StrCopy(name, cap, best->FriendlyName);
    HeapFree(GetProcessHeap(), 0, aa);
    return best != NULL;
}

static DWORD DoCmd(const WCHAR* cmd)
{
    WCHAR* out = NULL;
    DWORD rc;
    PostLog(L"> %s", cmd);
    rc = RunCommand(cmd, &out);
    if (out) {
        if (out[0]) PostLogRaw(out);
        HeapFree(GetProcessHeap(), 0, out);
    }
    if (rc == 0)
        PostLog(L"√ 成功");
    else
        PostLog(L"× 失败（退出码 %lu）", rc);
    return rc;
}

static void NetWorker(void* pv)
{
    NetParams* p = (NetParams*)pv;
    WCHAR cmd[2048];
    BOOL ok;

    switch (p->op) {
    case OP_DNS: {
        WCHAR adapter[256] = L"";
        if (StrEmpty(p->dns1)) {
            PostLog(L"× config.ini 的 dns1 为空，请先填写主 DNS 再执行。");
            PostDone(FALSE, L"DNS 配置失败：dns1 未配置");
            break;
        }
        if (!FindActiveAdapter(adapter, 256)) {
            PostLog(L"× 未找到已联网的网卡（状态 Up 且有 IPv4 地址）。");
            PostDone(FALSE, L"DNS 配置失败：无联网网卡");
            break;
        }
        if (!CmdSafeStr(adapter) || !CmdSafeStr(p->dns1) ||
            (!StrEmpty(p->dns2) && !CmdSafeStr(p->dns2))) {
            PostLog(L"× DNS 值或网卡名含命令行特殊字符，拒绝执行（配置不安全）。");
            PostDone(FALSE, L"DNS 配置失败：配置不安全");
            break;
        }
        PostLog(L"—— 配置 DNS（网卡：%s）——", adapter);
        StringCchPrintfW(cmd, 2048,
            L"netsh interface ipv4 set dnsservers name=\"%s\" source=static address=%s primary",
            adapter, p->dns1);
        ok = (DoCmd(cmd) == 0);
        if (!StrEmpty(p->dns2)) {
            StringCchPrintfW(cmd, 2048,
                L"netsh interface ipv4 add dnsservers name=\"%s\" address=%s index=2",
                adapter, p->dns2);
            if (DoCmd(cmd) != 0) ok = FALSE;
        }
        if (ok)
            PostLog(L"√ DNS 已设置：主 %s%s%s", p->dns1,
                    StrEmpty(p->dns2) ? L"" : L"  备 ",
                    StrEmpty(p->dns2) ? L"" : p->dns2);
        PostDone(ok, ok ? L"DNS 已配置" : L"DNS 配置失败，详见日志");
        break;
    }

    case OP_FLUSH:
        DoCmd(L"ipconfig /flushdns");
        PostDone(TRUE, L"DNS 缓存已刷新");
        break;

    case OP_WINSOCK:
        ok = (DoCmd(L"netsh winsock reset") == 0);
        if (DoCmd(L"netsh interface ipv4 reset") != 0) ok = FALSE;
        if (ok) PostLog(L"网络栈已重置，需重启计算机后生效。");
        PostDone(ok, ok ? L"网络栈已重置，请重启电脑" : L"网络栈重置失败，详见日志");
        break;

    case OP_RENEW:
        DoCmd(L"ipconfig /release");
        ok = (DoCmd(L"ipconfig /renew") == 0);
        PostDone(ok, ok ? L"IP 已重新获取" : L"重新获取 IP 失败，详见日志");
        break;
    }

    SecureZeroMemory(p, sizeof(*p));
    HeapFree(GetProcessHeap(), 0, p);
}

static BOOL StartNetOp(int op, BOOL dnsFromCfg, const WCHAR* confirm)
{
    NetParams* p = (NetParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(NetParams));
    if (!p) return FALSE;
    p->op = op;

    if (dnsFromCfg) {
        AppConfig cfg;
        ConfigLoad(&cfg);
        StrCopy(p->dns1, 64, cfg.dns1);
        StrCopy(p->dns2, 64, cfg.dns2);
    }

    if (confirm) {
        if (MessageBoxW(pnl, confirm, APP_TITLE, MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            HeapFree(GetProcessHeap(), 0, p);
            return FALSE;
        }
    }

    SetActiveLog(hLog);
    UiSetBusy(TRUE);
    SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)L"正在执行网络操作...");
    if (!RunWorker(NetWorker, p)) {
        HeapFree(GetProcessHeap(), 0, p);
        UiSetBusy(FALSE);
        MessageBoxW(pnl, L"启动操作线程失败。", APP_TITLE, MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

static DomParams* CollectParams(void)
{
    DomParams* p = (DomParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DomParams));
    if (!p) return NULL;
    GetDlgItemTextW(pnl, EDT_DOM_DOMAIN,  p->domain,   256);
    GetDlgItemTextW(pnl, EDT_DOM_OU,      p->ou,       512);
    GetDlgItemTextW(pnl, EDT_DOM_NEWNAME, p->newName,  64);
    GetDlgItemTextW(pnl, EDT_DOM_USER,    p->user,     256);
    GetDlgItemTextW(pnl, EDT_DOM_PASS,    p->pass,     256);
    p->autoReboot = (Button_GetCheck(GetDlgItem(pnl, CHK_DOM_REBOOT)) == BST_CHECKED);
    p->delAcct    = (Button_GetCheck(GetDlgItem(pnl, CHK_DOM_DELACCT)) == BST_CHECKED);
    return p;
}

static BOOL StartDom(void (*fn)(void*), void* param, const WCHAR* statusText)
{
    SetActiveLog(hLog);
    UiSetBusy(TRUE);
    SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)statusText);
    if (!RunWorker(fn, param)) {
        HeapFree(GetProcessHeap(), 0, param);
        UiSetBusy(FALSE);
        MessageBoxW(pnl, L"启动操作线程失败。", APP_TITLE, MB_ICONERROR);
        return FALSE;
    }
    return TRUE;
}

void JoinPage_Init(HWND panel)
{
    AppConfig cfg;

    pnl = panel;
    ConfigLoad(&cfg);

    ghJoin = GuiGroup(panel, 0, L"系统加域", 12, 8, 1010, 160);

    GuiLabel(panel, 0, L"域名：", 26, 42, 40, 18);
    edtDomain = GuiEdit(panel, EDT_DOM_DOMAIN, 68, 36, 200, GUI_CTL_H, ES_READONLY);
    GuiLabel(panel, 0, L"计算机名：", 282, 42, 62, 18);
    edtNewName = GuiEdit(panel, EDT_DOM_NEWNAME, 348, 36, 180, GUI_CTL_H, 0);
    GuiLabel(panel, 0, L"OU：", 542, 42, 34, 18);
    edtOu = GuiEdit(panel, EDT_DOM_OU, 578, 36, 390, GUI_CTL_H, 0);

    GuiLabel(panel, 0, L"账号：", 26, 80, 40, 18);
    edtUser = GuiEdit(panel, EDT_DOM_USER, 68, 74, 200, GUI_CTL_H, ES_READONLY);
    GuiLabel(panel, 0, L"密码：", 282, 80, 40, 18);
    edtPass = GuiEdit(panel, EDT_DOM_PASS, 348, 74, 180, GUI_CTL_H, ES_PASSWORD | ES_READONLY);
    GuiCheck(panel, CHK_DOM_REBOOT, L"完成后自动重启", 578, 77, 160, 22);
    GuiCheck(panel, CHK_DOM_DELACCT, L"退域时同时删除域内计算机账户", 748, 77, 220, 22);

    GuiButton(panel, IDC_DOM_REFRESH, L"当前状态", 26, 116, 105, 30);
    GuiButtonPrimary(panel, IDC_DOM_JOIN, L"加入域", 141, 116, 110, 30);
    GuiButton(panel, IDC_DOM_UNJOIN, L"退出域", 261, 116, 110, 30);
    GuiButton(panel, IDC_DOM_ENABLEADMIN, L"启用本地管理员", 381, 116, 140, 30);
    GuiButton(panel, IDC_DOM_COMPMGMT, L"计算机管理", 531, 116, 125, 30);
    GuiButton(panel, IDC_DOM_DEFPOLICY, L"默认策略", 666, 116, 105, 30);
    GuiButton(panel, IDC_DOM_GPUPDATE, L"刷新组策略", 781, 116, 115, 30);

    ghNet = GuiGroup(panel, 0, L"网络体检", 12, 176, 1010, 78);
    GuiButtonPrimary(panel, IDC_DIAG_RUN, L"网络体检", 26, 202, 105, 30);
    GuiButton(panel, IDC_NET_TEST,        L"网络测试", 139, 202, 105, 30);
    GuiButton(panel, IDC_NCFG_NCPA, L"网络连接", 252, 202, 105, 30);
    GuiButton(panel, IDC_NCFG_FIREWALL,   L"防火墙", 367, 202, 90, 30);
    GuiButton(panel, IDC_NCFG_DNS, L"配置 DNS 地址", 467, 202, 145, 30);
    GuiButton(panel, IDC_NCFG_FLUSH, L"刷新 DNS 缓存", 622, 202, 115, 30);
    GuiButton(panel, IDC_NCFG_WINSOCK, L"网络栈重置", 747, 202, 95, 30);
    GuiButton(panel, IDC_NCFG_RENEW, L"重新获取 IP", 852, 202, 110, 30);

    SendMessageW(edtNewName, EM_SETLIMITTEXT, 15, 0);
    /* 加域/退域后的自动重启默认不勾选：重启会结束所有程序，应由操作者明确选择 */
    Button_SetCheck(GetDlgItem(panel, CHK_DOM_REBOOT), BST_UNCHECKED);

    SetDlgItemTextW(panel, EDT_DOM_DOMAIN, cfg.domain);
    SetDlgItemTextW(panel, EDT_DOM_OU, cfg.ou);
    SetDlgItemTextW(panel, EDT_DOM_USER, cfg.adminUser);
    SetDlgItemTextW(panel, EDT_DOM_PASS, cfg.adminPass);

    hLog = GuiLog(panel, 0, 12, 262, 1010, 294);
    SetActiveLog(hLog);
}

void JoinPage_ActivateLog(void)
{
    /* 启动期提醒等需要定向到系统加域页日志（默认活跃日志）时调用 */
    SetActiveLog(hLog);
}

void JoinPage_Layout(int w, int h)
{
    MoveWindow(ghJoin, GuiScale(12), GuiScale(8),   w - GuiScale(24), GuiScale(160), TRUE);
    MoveWindow(ghNet,  GuiScale(12), GuiScale(176), w - GuiScale(24), GuiScale(78),  TRUE);
    MoveWindow(hLog,   GuiScale(12), GuiScale(262), w - GuiScale(24), h - GuiScale(274), TRUE);
}

void JoinPage_Command(int id, int code)
{
    if (code != BN_CLICKED) return;

    switch (id) {
    case IDC_DOM_REFRESH:
        StartDom(StatusWorker, NULL, L"正在查询域状态...");
        break;

    case IDC_DOM_GPUPDATE:
        StartDom(GpUpdateWorker, NULL, L"正在刷新组策略...");
        break;

    case IDC_DOM_DEFPOLICY: {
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
        if (MessageBoxW(pnl, msg, L"确认应用默认策略",
                        MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
        dp = (DefPolicyParams*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DefPolicyParams));
        if (!dp) return;
        dp->waitNet = w; dp->firstAnim = fa; dp->hideWelcome = hw; dp->guestAuth = ga;
        StartDom(DefPolicyWorker, dp, L"正在应用默认策略...");
        break;
    }

    case IDC_DOM_ENABLEADMIN: {
        AppConfig* cfg = (AppConfig*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(AppConfig));
        WCHAR msg[512];
        if (!cfg) return;
        ConfigLoad(cfg);
        StrFmt(msg, 512,
               L"将启用本地管理员。\n\n  密码配置：%s\n\n"
               L"该操作会修改系统账户状态，确定继续吗？",
               StrEmpty(cfg->adminPassword)
                   ? L"config.ini 未填 adminPassword，只启用不设密码"
                   : L"config.ini 已填 adminPassword，启用时同时设置密码");
        if (MessageBoxW(pnl, msg, L"确认启用本地管理员",
                        MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            SecureZeroMemory(cfg, sizeof(*cfg));
            HeapFree(GetProcessHeap(), 0, cfg);
            return;
        }
        if (!StartDom(EnableAdminWorker, cfg, L"正在启用本地管理员...")) {
            SecureZeroMemory(cfg, sizeof(*cfg));
            HeapFree(GetProcessHeap(), 0, cfg);
        }
        break;
    }

    case IDC_DOM_COMPMGMT:
        OpenCompmgmt();
        break;

    case IDC_DOM_JOIN: {
        DomParams* p;
        WCHAR msg[512];
        p = CollectParams();
        if (!p) return;
        if (StrEmpty(p->domain)) {
            MessageBoxW(pnl, L"请填写要加入的域名。", APP_TITLE, MB_ICONWARNING);
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
        if (StrEmpty(p->newName)) {
            /* 计算机名留空 = 不改名，直接以当前计算机名加域 */
            GetLocalName(p->newName, 64);
            if (StrEmpty(p->newName)) {
                MessageBoxW(pnl,
                    L"无法获取当前计算机名，请手动填写“计算机名”（设备名称）再加域。",
                    APP_TITLE, MB_ICONWARNING);
                HeapFree(GetProcessHeap(), 0, p);
                return;
            }
        }
        {
            WCHAR cur[64];
            GetLocalName(cur, 64);
            if (!StrEmpty(cur) && lstrcmpiW(cur, p->newName) == 0)
                StrFmt(msg, 512,
                       L"将把计算机 [%s] 加入域 [%s]\n不改变计算机名，域内账户沿用当前名称。\n确定继续吗？",
                       p->newName, p->domain);
            else
                StrFmt(msg, 512,
                       L"将把计算机加入域 [%s]\n并改名为：%s\n此操作会创建/使用域内计算机账户，确定继续吗？",
                       p->domain, p->newName);
        }
        if (MessageBoxW(pnl, msg, L"确认加域", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            SecureZeroMemory(p->pass, sizeof(p->pass));
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
        if (!StartDom(JoinWorker, p, L"正在加域...")) {
            SecureZeroMemory(p->pass, sizeof(p->pass));
            HeapFree(GetProcessHeap(), 0, p);
        }
        break;
    }

    case IDC_DOM_UNJOIN: {
        DomParams* p;
        if (!InDomain()) {
            MessageBoxW(pnl, L"当前计算机未加入域，无需退域。", APP_TITLE, MB_ICONINFORMATION);
            return;
        }
        p = CollectParams();
        if (!p) return;
        if (MessageBoxW(pnl,
                L"确定将计算机退出当前域吗？\n退域后需要管理员账号重新登录本机。",
                L"确认退域", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            SecureZeroMemory(p->pass, sizeof(p->pass));
            HeapFree(GetProcessHeap(), 0, p);
            return;
        }
        if (!StartDom(UnjoinWorker, p, L"正在退域...")) {
            SecureZeroMemory(p->pass, sizeof(p->pass));
            HeapFree(GetProcessHeap(), 0, p);
        }
        break;
    }

    case IDC_DIAG_RUN:
        SetActiveLog(hLog);
        UiSetBusy(TRUE);
        SendMessageW(GetMainHwnd(), SB_SETTEXTW, 0, (LPARAM)L"正在体检，请稍候...");
        if (!RunWorker(DiagWorker, NULL)) {
            UiSetBusy(FALSE);
            MessageBoxW(pnl, L"启动体检线程失败。", APP_TITLE, MB_ICONERROR);
        }
        break;

    case IDC_NET_TEST:
        SetActiveLog(hLog);
        NetTest_Open(GetMainHwnd());
        break;

    case IDC_NCFG_NCPA:
        OpenNcpa();
        break;

    case IDC_NCFG_FIREWALL:
        OpenFirewall();
        break;

    case IDC_NCFG_DNS: {
        AppConfig cfg;
        WCHAR msg[512];
        ConfigLoad(&cfg);
        if (StrEmpty(cfg.dns1)) {
            MessageBoxW(pnl,
                L"config.ini 的 [network] dns1 为空。\n请先填写主 DNS（可选填 dns2）再执行。",
                APP_TITLE, MB_ICONWARNING);
            return;
        }
        StringCchPrintfW(msg, 512,
            L"将为\"当前联网的网卡\"配置 DNS：\n\n  主 DNS：%s\n  备 DNS：%s\n\n确定继续吗？",
            cfg.dns1, StrEmpty(cfg.dns2) ? L"（未配置）" : cfg.dns2);
        StartNetOp(OP_DNS, TRUE, msg);
        break;
    }

    case IDC_NCFG_FLUSH:
        StartNetOp(OP_FLUSH, FALSE, NULL);
        break;

    case IDC_NCFG_WINSOCK:
        StartNetOp(OP_WINSOCK, FALSE,
            L"将重置 Winsock 与 IP 协议栈（需要重启电脑生效）。\n"
            L"已保存的静态 IP、代理等设置可能被清除，确定继续吗？");
        break;

    case IDC_NCFG_RENEW:
        StartNetOp(OP_RENEW, FALSE,
            L"将释放当前 IP 并重新向 DHCP 服务器申请。\n"
            L"执行中网络会短暂中断；若本机使用静态 IP，\n"
            L"重新获取可能失败，需手动恢复设置。确定继续吗？");
        break;
    }
}
