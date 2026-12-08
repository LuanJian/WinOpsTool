#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <strsafe.h>
#include <shellapi.h>
#include <shlobj.h>
#include <iphlpapi.h>
#include <dsgetdc.h>
#include <lm.h>
#include "util.h"
#include "config.h"
#include "gui.h"
#include "pages.h"

enum {
    IDC_TL_REPORT = ID_TOOL_BASE,
    IDC_TL_EVENTVWR,
    IDC_TL_ABOUT
};

static HWND pnl, hLog, hAboutBtn;

typedef struct {
    WCHAR* s;
    size_t len, cap;
} SB;

static BOOL SB_Init(SB* b, size_t cap)
{
    b->s = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, cap * sizeof(WCHAR));
    b->len = 0;
    b->cap = cap;
    if (b->s) b->s[0] = 0;
    return b->s != NULL;
}

static void SB_AppendV(SB* b, const WCHAR* fmt, va_list ap)
{
    WCHAR tmp[2048];
    size_t need;
    StringCchVPrintfW(tmp, 2048, fmt, ap);
    need = b->len + wcslen(tmp) + 1;
    if (need > b->cap) {
        WCHAR* bigger;
        while (need > b->cap) b->cap *= 2;
        bigger = (WCHAR*)HeapReAlloc(GetProcessHeap(), 0, b->s, b->cap * sizeof(WCHAR));
        if (!bigger) return;
        b->s = bigger;
    }
    StringCchCatW(b->s, b->cap, tmp);
    b->len = wcslen(b->s);
}

static void SB_Append(SB* b, const WCHAR* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    SB_AppendV(b, fmt, ap);
    va_end(ap);
}

static void SB_Line(SB* b, const WCHAR* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    SB_AppendV(b, fmt, ap);
    va_end(ap);
    SB_Append(b, L"\r\n");
}

static void SB_Free(SB* b)
{
    if (b->s) HeapFree(GetProcessHeap(), 0, b->s);
    b->s = NULL;
}

static const WCHAR* OsName(void)
{
    typedef LONG (WINAPI *RtlGetVersionFn)(PRTL_OSVERSIONINFOW);
    static WCHAR name[128];
    RTL_OSVERSIONINFOW vi;
    RtlGetVersionFn fn;

    vi.dwOSVersionInfoSize = sizeof(vi);
    fn = (RtlGetVersionFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (!fn || fn(&vi) != 0)
        return L"Windows (版本未知)";

    if (vi.dwMajorVersion == 10 && vi.dwBuildNumber >= 22000)
        StrCopy(name, 128, L"Windows 11");
    else if (vi.dwMajorVersion == 10)
        StrCopy(name, 128, L"Windows 10");
    else if (vi.dwMajorVersion == 6 && vi.dwMinorVersion == 3)
        StrCopy(name, 128, L"Windows 8.1");
    else if (vi.dwMajorVersion == 6 && vi.dwMinorVersion == 2)
        StrCopy(name, 128, L"Windows 8");
    else if (vi.dwMajorVersion == 6 && vi.dwMinorVersion == 1)
        StrCopy(name, 128, L"Windows 7");
    else
        StrCopy(name, 128, L"Windows");

    StringCchPrintfW(name + wcslen(name), 128 - wcslen(name),
                     L"（%lu.%lu Build %lu）",
                     vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber);
    return name;
}

static void Ip4ToStr(ULONG ipNet, WCHAR* out, size_t cap)
{
    BYTE* b = (BYTE*)&ipNet;
    /* sin_addr.s_addr 为网络字节序（大端），内存中 b[0] 是最高位八位组 */
    StringCchPrintfW(out, cap, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

static void ReportAdapters(SB* sb)
{
    ULONG sz = 16 * 1024;
    DWORD ret = ERROR_SUCCESS;
    PIP_ADAPTER_ADDRESSES aa = NULL, p;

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
        SB_Line(sb, L"获取网卡信息失败（%lu）", ret);
        if (aa) HeapFree(GetProcessHeap(), 0, aa);
        return;
    }
    for (p = aa; p; p = p->Next) {
        WCHAR ip[64], gw[64], dns[64];
        IP_ADAPTER_UNICAST_ADDRESS* u;
        IP_ADAPTER_GATEWAY_ADDRESS_LH* g;
        IP_ADAPTER_DNS_SERVER_ADDRESS* d;
        const WCHAR* kind;

        /* 仅显示物理有线/无线网卡（v0.0.13），过滤回环/隧道/虚拟交换机等 */
        if (p->IfType == IF_TYPE_ETHERNET_CSMACD)      kind = L"有线";
        else if (p->IfType == IF_TYPE_IEEE80211)       kind = L"无线";
        else continue;
        SB_Line(sb, L"■ %s网卡：%s（%s）", kind, p->FriendlyName, p->Description);
        SB_Line(sb, L"  状态: %s   速率: %lu Mbps",
                p->OperStatus == IfOperStatusUp ? L"已连接" : L"未连接",
                (unsigned long)(p->TransmitLinkSpeed / 1000000ull));
        ip[0] = 0;
        for (u = p->FirstUnicastAddress; u; u = u->Next)
            if (u->Address.lpSockaddr->sa_family == AF_INET) {
                WCHAR one[64];
                Ip4ToStr(((SOCKADDR_IN*)u->Address.lpSockaddr)->sin_addr.s_addr, one, 64);
                if (!ip[0]) StrCopy(ip, 64, one);
                else        StrFmt(ip, 64, L"%s / %s", ip, one);
            }
        SB_Line(sb, L"  IPv4: %s", ip[0] ? ip : L"（无）");
        gw[0] = 0;
        for (g = p->FirstGatewayAddress; g; g = g->Next)
            if (g->Address.lpSockaddr->sa_family == AF_INET) {
                WCHAR one[64];
                Ip4ToStr(((SOCKADDR_IN*)g->Address.lpSockaddr)->sin_addr.s_addr, one, 64);
                if (!gw[0]) StrCopy(gw, 64, one);
                else        StrFmt(gw, 64, L"%s / %s", gw, one);
            }
        SB_Line(sb, L"  网关: %s", gw[0] ? gw : L"（无）");
        dns[0] = 0;
        for (d = p->FirstDnsServerAddress; d; d = d->Next)
            if (d->Address.lpSockaddr->sa_family == AF_INET) {
                WCHAR one[64];
                Ip4ToStr(((SOCKADDR_IN*)d->Address.lpSockaddr)->sin_addr.s_addr, one, 64);
                if (!dns[0]) StrCopy(dns, 64, one);
                else         StrFmt(dns, 64, L"%s / %s", dns, one);
            }
        SB_Line(sb, L"  DNS: %s", dns[0] ? dns : L"（无）");
        if (p->Dhcpv4Enabled) SB_Line(sb, L"  DHCP: 启用");
    }
    HeapFree(GetProcessHeap(), 0, aa);
}

static void ReportDomain(SB* sb)
{
    LPWSTR buf = NULL;
    NETSETUP_JOIN_STATUS t;
    PDOMAIN_CONTROLLER_INFOW pdci = NULL;

    if (NetGetJoinInformation(NULL, &buf, &t) == NERR_Success && buf) {
        SB_Line(sb, L"加域状态: %s（%s）",
                t == NetSetupDomainName ? L"已加入域" : L"工作组", buf);
        NetApiBufferFree(buf);
    }
    if (DsGetDcNameW(NULL, NULL, NULL, NULL, 0, &pdci) == ERROR_SUCCESS && pdci) {
        SB_Line(sb, L"域控制器: %s", pdci->DomainControllerName);
        SB_Line(sb, L"域站点: %s",
                pdci->DcSiteName ? pdci->DcSiteName : L"默认");
        NetApiBufferFree(pdci);
    }
}

static void ReportProxy(SB* sb)
{
    HKEY k;
    if (!LoggedHKOpen(L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings",
                      KEY_READ, &k))
        return;
    {
        DWORD enable = 0, sz = sizeof(enable), type;
        WCHAR srv[512];
        if (RegQueryValueExW(k, L"ProxyEnable", NULL, &type, (BYTE*)&enable, &sz) == ERROR_SUCCESS && enable) {
            sz = sizeof(srv);
            if (RegQueryValueExW(k, L"ProxyServer", NULL, &type, (BYTE*)srv, &sz) == ERROR_SUCCESS)
                SB_Line(sb, L"系统代理: 已启用（%s）", srv);
            else
                SB_Line(sb, L"系统代理: 已启用");
        } else {
            SB_Line(sb, L"系统代理: 未启用");
        }
        sz = sizeof(srv); srv[0] = 0;
        if (RegQueryValueExW(k, L"AutoConfigURL", NULL, &type, (BYTE*)srv, &sz) == ERROR_SUCCESS && srv[0])
            SB_Line(sb, L"PAC 脚本: %s", srv);
    }
    RegCloseKey(k);
}

static void ReportServices(SB* sb)
{
    static const struct { const WCHAR* svc; const WCHAR* name; } svcs[] = {
        { L"Dhcp",              L"Dhcp 客户端" },
        { L"Dnscache",          L"DNS Client" },
        { L"LanmanWorkstation", L"工作站" },
        { L"NlaSvc",            L"网络位置感知" },
    };
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    int i;
    if (!scm) return;
    for (i = 0; i < (int)(sizeof(svcs) / sizeof(svcs[0])); i++) {
        SC_HANDLE svc = OpenServiceW(scm, svcs[i].svc, SERVICE_QUERY_STATUS);
        if (svc) {
            SERVICE_STATUS st;
            if (QueryServiceStatus(svc, &st))
                SB_Line(sb, L"服务 %-14s: %s", svcs[i].name,
                        st.dwCurrentState == SERVICE_RUNNING ? L"运行中" : L"未运行");
            CloseServiceHandle(svc);
        }
    }
    CloseServiceHandle(scm);
}

static void ReportSystem(SB* sb)
{
    WCHAR name[64], user[256];
    DWORD n = 64, un = 256;
    ULONGLONG up = GetTickCount64();
    MEMORYSTATUSEX mem;
    SYSTEM_INFO si;
    WCHAR cpu[128];
    DWORD csz = sizeof(cpu);

    GetComputerNameExW(ComputerNamePhysicalDnsHostname, name, &n);
    LoggedUserName(user, 256);
    if (!user[0] && !GetUserNameW(user, &un)) user[0] = 0;

    SB_Line(sb, L"计算机名: %s", name);
    SB_Line(sb, L"登录用户: %s", user);
    SB_Line(sb, L"操作系统: %s", OsName());

    /* 启动模式（v0.0.39）：Win8+ 用 GetFirmwareType，读不到再看 PEFirmwareType */
    {
        typedef BOOL (WINAPI *GetFirmwareTypeFn)(PBOOLEAN);
        GetFirmwareTypeFn gft =
            (GetFirmwareTypeFn)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                              "GetFirmwareType");
        BOOLEAN ft = 0;
        const WCHAR* mode = NULL;
        if (gft && gft(&ft) && ft >= 1 && ft <= 2)
            mode = (ft == 1) ? L"Legacy BIOS" : L"UEFI";
        else {
            DWORD v = 0, sz = sizeof(v);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control",
                             L"PEFirmwareType", RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS)
                mode = (v == 1) ? L"UEFI" : (v == 2) ? L"UEFI（兼容 CSM）" : L"Legacy BIOS";
        }
        SB_Line(sb, L"启动模式: %s", mode ? mode : L"未知");
    }
    {
        DWORD v = 0, sz = sizeof(v);
        if (RegGetValueW(HKEY_LOCAL_MACHINE,
                         L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State",
                         L"UEFISecureBootEnabled", RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS)
            SB_Line(sb, L"安全启动 (Secure Boot): %s", v ? L"开启" : L"关闭");
        else
            SB_Line(sb, L"安全启动 (Secure Boot): 不适用（传统 BIOS 或无相关支持）");
    }
    {
        WCHAR* out = NULL;
        DWORD rc = RunCommandTimeout(
            L"powershell.exe -NoProfile -Command \"[Console]::OutputEncoding="
            L"[Text.Encoding]::UTF8; "
            L"$t = Get-CimInstance -Namespace root\\cimv2\\security\\microsofttpm "
            L"-ClassName Win32_Tpm -ErrorAction SilentlyContinue; "
            L"if ($t) { 'TPM: 存在（规格 ' + $t.SpecVersion + '）' } "
            L"else { 'TPM: 未检测到' }\"", 60000, &out);
        if (rc == 0 && out && out[0]) {
            size_t ln = wcslen(out);
            while (ln && (out[ln - 1] == L'\r' || out[ln - 1] == L'\n')) out[--ln] = 0;
            SB_Line(sb, L"%s", out);
        } else {
            SB_Line(sb, L"TPM: 查询失败");
        }
        if (out) HeapFree(GetProcessHeap(), 0, out);
    }

    GetSystemInfo(&si);
    SB_Line(sb, L"CPU 核心数: %lu", si.dwNumberOfProcessors);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, NULL, cpu, &csz) == ERROR_SUCCESS)
        SB_Line(sb, L"CPU 型号: %s", cpu);

    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem))
        SB_Line(sb, L"内存: 总计 %lu MB / 可用 %lu MB",
                (unsigned long)(mem.ullTotalPhys / 1048576ull),
                (unsigned long)(mem.ullAvailPhys / 1048576ull));

    SB_Line(sb, L"开机时长: %u 天 %u 小时 %u 分钟",
            (unsigned)(up / 86400000ull),
            (unsigned)((up / 3600000ull) % 24ull),
            (unsigned)((up / 60000ull) % 60ull));
}

static void AssetCollect(SB* sb);
static void BaselineCollect(SB* sb);
static void BatteryCollect(SB* sb);

static void ReportWorker(void* param)
{
    SB sb;
    SYSTEMTIME st;
    WCHAR ts[64];
    BOOL ok;

    (void)param;
    if (!SB_Init(&sb, 65536)) { PostDone(FALSE, L"内存不足"); return; }

    SB_Line(&sb, L"WinOpsTool 运维信息报告");
    GetLocalTime(&st);
    SB_Line(&sb, L"生成时间: %04u-%02u-%02u %02u:%02u:%02u",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    SB_Line(&sb, L"");
    SB_Line(&sb, L"【资产信息】");
    AssetCollect(&sb);
    SB_Line(&sb, L"");
    SB_Line(&sb, L"【基础信息】");
    ReportSystem(&sb);
    SB_Line(&sb, L"");
    SB_Line(&sb, L"【域环境】");
    ReportDomain(&sb);
    SB_Line(&sb, L"");
    SB_Line(&sb, L"【电池健康】");
    BatteryCollect(&sb);
    SB_Line(&sb, L"");
    SB_Line(&sb, L"【网络配置】");
    ReportAdapters(&sb);
    SB_Line(&sb, L"");
    SB_Line(&sb, L"【代理与服务】");
    ReportProxy(&sb);
    ReportServices(&sb);
    SB_Line(&sb, L"");
    SB_Line(&sb, L"【安全基线体检】");
    BaselineCollect(&sb);

    PostLog(L"—— 运维报告 ——");
    PostLogRaw(sb.s);

    StringCchPrintfW(ts, 64, L"运维报告");
    ok = DeviceAppend(ts, sb.s, NULL, 0);
    if (!ok)
        PostLog(L"× 报告写入设备档案失败。");
    SB_Free(&sb);

    PostDone(ok, ok ? L"报告已生成并写入设备档案" : L"报告写入失败");
}

static void AssetCollect(SB* sb)
{
    WCHAR cmd[1200], *out = NULL;
    DWORD rc;

    PostLog(L"—— 本机资产信息 ——");
    StringCchPrintfW(cmd, 1200,
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
        L"\"[Console]::OutputEncoding=[Text.Encoding]::UTF8; "
        L"$cs = Get-CimInstance Win32_ComputerSystem; "
        L"$bios = Get-CimInstance Win32_BIOS; "
        L"'制造商: {0}' -f $cs.Manufacturer; "
        L"'型号: {0}' -f $cs.Model; "
        L"'内存: {1:N0} MB（{0:N2} GB）' -f ($cs.TotalPhysicalMemory/1GB), ($cs.TotalPhysicalMemory/1MB); "
        L"'序列号: {0}' -f $bios.SerialNumber\"");
    rc = RunCommand(cmd, &out);
    if (out && out[0]) {
        PostLogRaw(out);
        SB_Append(sb, L"%s\r\n", out);
    } else {
        PostLog(L"× 资产信息查询失败（退出码 %lu）。", rc);
        SB_Line(sb, L"资产信息：查询失败（退出码 %lu）", rc);
    }
    if (out) HeapFree(GetProcessHeap(), 0, out);
}

static BOOL PowerServiceCheckAndRestore(void)
{
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    SC_HANDLE svc = NULL;
    QUERY_SERVICE_CONFIGW* qc = NULL;
    DWORD need = 0;
    BOOL ok = FALSE;

    if (!scm) return FALSE;
    svc = OpenServiceW(scm, L"Power",
                       SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_START);
    if (!svc) goto done;
    if (!QueryServiceConfigW(svc, NULL, 0, &need) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        goto done;
    qc = (QUERY_SERVICE_CONFIGW*)HeapAlloc(GetProcessHeap(), 0, need);
    if (!qc) goto done;
    if (!QueryServiceConfigW(svc, qc, need, &need)) goto done;

    if (qc->dwStartType == SERVICE_DISABLED) {
        if (!ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, SERVICE_AUTO_START,
                                  SERVICE_NO_CHANGE, NULL, NULL, NULL,
                                  NULL, NULL, NULL, NULL))
            goto done;
        PostLog(L"● Power 服务启动类型为\"已禁用\"（常见于优化软件），已恢复为自动启动。");
    }
    StartServiceW(svc, 0, NULL);
    ok = TRUE;
done:
    if (qc) HeapFree(GetProcessHeap(), 0, qc);
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

static BOOL BatteryFindValue(const WCHAR* html, const WCHAR* key, double* out)
{
    const WCHAR* p = wcsstr(html, key);
    if (!p) return FALSE;
    p += wcslen(key);
    for (;;) {
        while (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n') p++;
        if (!*p) return FALSE;
        if (*p == L'<') {
            p = wcschr(p, L'>');
            if (!p) return FALSE;
            p++;
            continue;
        }
        break;
    }
    {
        double v = 0;
        BOOL dig = FALSE;
        while (*p && *p != L'<') {
            if (*p >= L'0' && *p <= L'9') { v = v * 10 + (*p - L'0'); dig = TRUE; }
            else if (*p != L',' && *p != L'.' && *p != L' ' && *p != 0xA0 &&
                     *p != L'\r' && *p != L'\n')
                break;
            p++;
        }
        if (!dig) return FALSE;
        *out = v;
        return TRUE;
    }
}

static BOOL BatteryWmiQuery(double* design, double* full)
{
    WCHAR* out = NULL;
    DWORD rc;
    BOOL okD = FALSE, okF = FALSE;

    rc = RunCommandTimeout(
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
        L"\"[Console]::OutputEncoding=[Text.Encoding]::UTF8; "
        L"$d=0; $f=0; "
        L"Get-CimInstance -Namespace root\\wmi -ClassName BatteryStaticData -ErrorAction SilentlyContinue | "
        L"ForEach-Object { $d = $d + $_.DesignedCapacity }; "
        L"Get-CimInstance -Namespace root\\wmi -ClassName BatteryFullChargedCapacity -ErrorAction SilentlyContinue | "
        L"ForEach-Object { $f = $f + $_.FullChargedCapacity }; "
        L"Write-Output ('DESIGN=' + $d); Write-Output ('FULL=' + $f)\"",
        90000, &out);
    if (rc == 0 && out) {
        const WCHAR* p = wcsstr(out, L"DESIGN=");
        const WCHAR* q = wcsstr(out, L"FULL=");
        if (p) { *design = wcstod(p + 7, NULL); okD = *design > 0; }
        if (q) { *full = wcstod(q + 5, NULL); okF = *full > 0; }
    }
    if (out) HeapFree(GetProcessHeap(), 0, out);
    return okD && okF;
}

static void BatteryCollect(SB* sb)
{
    WCHAR repDir[MAX_PATH], report[MAX_PATH];
    WCHAR cmd[2 * MAX_PATH];
    WCHAR* html = NULL;
    DWORD rc, sz = 0, read;
    HANDLE fh;
    double design = 0, full = 0;
    BOOL hasDesign = FALSE, hasFull = FALSE, viaWmi = FALSE;

    PostLog(L"—— 电池健康检测 ——");

    GetExeSubDir(repDir, MAX_PATH, L"Report");
    {
        WCHAR legacy[MAX_PATH];
        StringCchPrintfW(legacy, MAX_PATH, L"%s\\battery-report.html", repDir);
        DeleteFileW(legacy);
    }
    StringCchPrintfW(report, MAX_PATH, L"%s\\Battery", repDir);
    CreateDirectoryW(report, NULL);
    StringCchPrintfW(report, MAX_PATH, L"%s\\Battery\\battery-report.html", repDir);
    DeleteFileW(report);

    StringCchPrintfW(cmd, 2 * MAX_PATH,
        L"powercfg /batteryreport /output \"%s\"", report);
    {
        WCHAR* out = NULL;
        int attempt;

        for (attempt = 0; attempt < 2; attempt++) {
            BOOL svcErr = FALSE;
            rc = RunCommandTimeout(cmd, 60000, &out);
            if (out) {
                if (out[0]) PostLogRaw(out);
                svcErr = wcsstr(out, L"0x422") != NULL &&
                         (wcsstr(out, L"无法启动服务") != NULL ||
                          wcsstr(out, L"An unexpected error") != NULL);
                HeapFree(GetProcessHeap(), 0, out);
                out = NULL;
            }
            if (rc == 0 && !svcErr) break;
            if (attempt == 1 || !svcErr) break;
            PostLog(L"● 错误 0x422 = 服务被禁用（常见于优化软件关闭了 Power 服务）。"
                    L"尝试恢复 Power 服务启动类型后重试 ...");
            if (!PowerServiceCheckAndRestore()) {
                PostLog(L"× Power 服务恢复失败，请用 services.msc 手动将 "
                        L"\"Power\" 启动类型改为\"自动\"后重试。");
                break;
            }
        }
        if (out) HeapFree(GetProcessHeap(), 0, out);
    }

    if (rc == 0) {
        fh = CreateFileW(report, GENERIC_READ, FILE_SHARE_READ, NULL,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (fh != INVALID_HANDLE_VALUE) {
            sz = GetFileSize(fh, NULL);
            if (sz == INVALID_FILE_SIZE || sz > 8 * 1024 * 1024) sz = 0;
            if (sz > 4) {
                char* raw = (char*)HeapAlloc(GetProcessHeap(), 0, sz);
                if (raw && ReadFile(fh, raw, sz, &read, NULL) && read == sz) {
                    size_t off = (raw[0] == (char)0xFF && raw[1] == (char)0xFE) ? 2 : 0;
                    size_t nchar = (read - off) / 2;
                    html = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, (nchar + 1) * sizeof(WCHAR));
                    if (html) {
                        memcpy(html, raw + off, nchar * sizeof(WCHAR));
                        html[nchar] = 0;
                    }
                }
                if (raw) HeapFree(GetProcessHeap(), 0, raw);
            }
            CloseHandle(fh);
        }
        if (!html)
            PostLog(L"● 电池报告生成成功但读取失败（%lu），转入兜底查询。", GetLastError());
    }

    if (html) {
        hasDesign = BatteryFindValue(html, L"DESIGN CAPACITY", &design);
        hasFull = BatteryFindValue(html, L"FULL CHARGE CAPACITY", &full);
        HeapFree(GetProcessHeap(), 0, html);
    }

    if (!hasDesign || !hasFull) {
        PostLog(L"● 电池报告未解析出容量数据，改用 WMI 兜底查询（root\\wmi 电池类）...");
        if (BatteryWmiQuery(&design, &full)) {
            hasDesign = TRUE;
            hasFull = TRUE;
            viaWmi = TRUE;
        }
    }

    if (!hasDesign || !hasFull) {
        if (rc != 0) {
            PostLog(L"× 生成电池报告失败（退出码 %lu），WMI 兜底也未查询到电池数据。", rc);
            SB_Line(sb, L"电池：检测失败（powercfg 退出码 %lu，WMI 无数据）", rc);
            return;
        }
        PostLog(L"● 未检测到电池（台式机或未安装电池），报告已保存：%s", report);
        SB_Line(sb, L"电池：未检测到电池（台式机或未安装电池）");
        SB_Line(sb, L"完整报告：%s", report);
        return;
    }

    {
        double health = full / design * 100.0;
        double loss = 100.0 - health;
        PostLog(L"设计容量（Design Capacity）  ：%.0f mWh", design);
        PostLog(L"完全充电容量（Full Charge）  ：%.0f mWh", full);
        PostLog(L"电池健康度：%.1f%%（损耗 %.1f%%）", health, loss);
        if (loss < 20) {
            PostLog(L"√ 损耗 %.1f%%，低于 20%%，属正常使用范围，无需更换。", loss);
            SB_Line(sb, L"更换建议：正常（损耗 %.1f%%，低于 20%%，无需更换）", loss);
        } else if (loss < 30) {
            PostLog(L"● 损耗 %.1f%%，已有一定老化，续航缩短时注意观察，暂无需更换。", loss);
            SB_Line(sb, L"更换建议：观察（损耗 %.1f%%，已有老化，暂无需更换）", loss);
        } else {
            PostLog(L"× 损耗 %.1f%%，电池明显老化，建议评估更换（在保设备可走保修渠道）。", loss);
            SB_Line(sb, L"更换建议：建议评估更换（损耗 %.1f%%，在保设备可走保修渠道）", loss);
        }
        if (!viaWmi)
            PostLog(L"完整报告（浏览器打开）：%s", report);
        SB_Line(sb, L"设计容量：%.0f mWh", design);
        SB_Line(sb, L"完全充电容量：%.0f mWh", full);
        SB_Line(sb, L"健康度：%.1f%%（损耗 %.1f%%）", health, loss);
        SB_Line(sb, L"数据来源：%s", viaWmi ? L"WMI 兜底查询" : L"系统电池报告");
        if (!viaWmi)
            SB_Line(sb, L"完整报告：%s", report);
    }
}

static void CheckDword(HKEY root, const WCHAR* path, const WCHAR* name, DWORD defVal, DWORD* val)
{
    DWORD v = 0, sz = sizeof(v);
    *val = defVal;
    if (RegGetValueW(root, path, name, RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS)
        *val = v;
}

static void BlBoth(SB* sb, const WCHAR* fmt, ...)
{
    va_list ap;
    WCHAR line[512];

    va_start(ap, fmt);
    StringCchVPrintfW(line, 512, fmt, ap);
    va_end(ap);
    PostLog(L"%s", line);
    SB_Line(sb, L"%s", line);
}

static void BaselineCollect(SB* sb)
{
    DWORD v;
    int fails = 0;
    WCHAR* out = NULL;
    DWORD rc;

    PostLog(L"—— 安全基线体检 ——");

    CheckDword(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\StandardProfile",
        L"EnableFirewall", 1, &v);
    BlBoth(sb, L"[%s] 防火墙（专用网络）", v ? L"√ 开启" : L"× 关闭");
    if (!v) fails++;

    CheckDword(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\PublicProfile",
        L"EnableFirewall", 1, &v);
    BlBoth(sb, L"[%s] 防火墙（公用网络）", v ? L"√ 开启" : L"× 关闭");
    if (!v) fails++;

    CheckDword(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
               L"EnableLUA", 1, &v);
    BlBoth(sb, L"[%s] UAC 用户账户控制", v ? L"√ 开启" : L"× 关闭");
    if (!v) fails++;

    CheckDword(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server",
               L"fDenyTSConnections", 1, &v);
    BlBoth(sb, L"[%s] 远程桌面 (RDP)",
           v ? L"√ 关闭（安全）" : L"● 已开启，请确认是否必需");
    if (!v) fails++;

    CheckDword(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer",
               L"NoDriveTypeAutoRun", 0, &v);
    BlBoth(sb, L"[%s] 自动播放",
           v == 0xFF ? L"√ 已禁用" : L"● 未禁用（U 盘插入会自动运行）");

    rc = RunCommand(L"powershell.exe -NoProfile -Command \"[Console]::OutputEncoding="
                    L"[Text.Encoding]::UTF8; "
                    L"$s = Get-MpComputerStatus; "
                    L"'实时保护：{0}' -f $(if ($s.RealTimeProtectionEnabled) {'开启'} else {'关闭'}); "
                    L"'病毒库更新：{0}' -f $s.AntivirusSignatureLastUpdated\"", &out);
    if (rc == 0 && out && out[0]) {
        PostLogRaw(out);
        SB_Append(sb, L"%s\r\n", out);
        if (wcsstr(out, L"实时保护：关闭")) {
            BlBoth(sb, L"× Defender 实时保护未开启");
            fails++;
        } else if (wcsstr(out, L"实时保护：开启")) {
            BlBoth(sb, L"√ Defender 实时保护运行中（病毒库日期见上）");
        }
    } else {
        BlBoth(sb, L"● Defender 状态无法查询（可能被第三方安全软件接管）");
    }
    if (out) { HeapFree(GetProcessHeap(), 0, out); out = NULL; }

    rc = RunCommand(L"powershell.exe -NoProfile -Command \"[Console]::OutputEncoding="
                    L"[Text.Encoding]::UTF8; "
                    L"'已安装补丁：{0} 个' -f (Get-HotFix | Measure-Object).Count; "
                    L"'最新补丁：{0}' -f (Get-HotFix | Sort-Object InstalledOn | "
                    L"Select-Object -Last 1).HotFixID\"", &out);
    if (rc == 0 && out && out[0]) {
        PostLogRaw(out);
        SB_Append(sb, L"%s\r\n", out);
    }
    if (out) HeapFree(GetProcessHeap(), 0, out);

    BlBoth(sb, L"—— 基线结论：%s ——",
           fails ? L"存在需要处理的安全项" : L"各项安全设置正常");
}


void ReportPage_Init(HWND panel)
{
    pnl = panel;

    GuiButtonPrimary(panel, IDC_TL_REPORT, L"生成运维报告", 12, 12, 170, 30);
    GuiButton(panel, IDC_TL_EVENTVWR, L"事件查看器", 192, 12, 130, 30);
    hAboutBtn = GuiButton(panel, IDC_TL_ABOUT, L"关于工具", 332, 12, 100, 30);

    hLog = GuiLog(panel, 0, 12, 54, 1010, 120);
    SetActiveLog(hLog);
}

void ReportPage_Layout(int w, int h)
{
    /* 「关于工具」按钮始终贴按钮行右缘（随窗口宽度移动） */
    MoveWindow(hAboutBtn, w - GuiScale(112), GuiScale(12), GuiScale(100), GuiScale(30), TRUE);
    MoveWindow(hLog, GuiScale(12), GuiScale(54), w - GuiScale(24),
               h - GuiScale(66), TRUE);
}

void ReportPage_Command(int id, int code)
{
    switch (id) {
    case IDC_TL_REPORT:
        SetActiveLog(hLog);
        UiSetBusy(TRUE);
        if (!RunWorker(ReportWorker, NULL)) {
            UiSetBusy(FALSE);
            MessageBoxW(pnl, L"启动线程失败。", APP_TITLE, MB_ICONERROR);
        }
        break;

    case IDC_TL_EVENTVWR: {
        HINSTANCE h = ShellOpenSys(pnl, L"eventvwr.msc", NULL);
        SetActiveLog(hLog);
        if ((INT_PTR)h <= 32)
            PostLog(L"× 无法打开\"事件查看器\"（eventvwr.msc，错误 %d）。", (int)(INT_PTR)h);
        else
            PostLog(L"√ 已打开\"事件查看器\"（eventvwr.msc）");
        break;
    }

    case IDC_TL_ABOUT:
        SetActiveLog(hLog);
        About_Open(pnl);
        break;
    }
}
