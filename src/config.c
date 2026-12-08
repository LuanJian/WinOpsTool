#include <windows.h>
#include "config.h"
#include "util.h"

void ConfigLoad(AppConfig* c)
{
    WCHAR raw[512];

    ZeroMemory(c, sizeof(*c));

    IniGetStr(L"domain", L"domain",   L"",     c->domain,     256);
    IniGetStr(L"domain", L"ou",       L"",     c->ou,         512);
    IniGetStr(L"domain", L"user",     L"",     c->adminUser,  256);
    IniGetStr(L"domain", L"password", L"",     raw,           512);
    PwDecode(raw, c->adminPass, 256);

    IniGetStr(L"domain", L"adminPassword", L"", raw,           512);
    PwDecode(raw, c->adminPassword, 256);

    IniGetStr(L"network", L"dns1",  L"",     c->dns1,       64);
    IniGetStr(L"network", L"dns2",  L"",     c->dns2,       64);

    IniGetStr(L"diagnostic", L"extPing",    L"223.5.5.5", c->extPing,     64);
    IniGetStr(L"diagnostic", L"corpDomain", c->domain,    c->corpDomain, 256);
    IniGetStr(L"diagnostic", L"portTargets", L"",         c->portTargets, 1024);

    IniGetStr(L"report", L"reportDir", L"", c->reportDir, MAX_PATH);

    IniGetStr(L"smb", L"defaultHost", L"", c->smbHost, 256);

    IniGetStr(L"fix", L"ntpServer", L"", c->fixNtpServer, 200);
    IniGetStr(L"fix", L"ntpServers", L"ntp.aliyun.com,ntp.tencent.com", c->fixNtpList, 1024);

    IniGetStr(L"wifi", L"ssid",     L"", c->wifiSsid, 64);
    IniGetStr(L"wifi", L"password", L"", raw,         512);
    PwDecode(raw, c->wifiPass, 128);
}

BOOL ConfigEnsureDefault(void)
{
    static const WCHAR* const LINES[] = {
        L"; ============================================================",
        L";  WinOpsTool 桌面运维工具 配置文件",
        L"; ------------------------------------------------------------",
        L";  · 位置：程序目录下的 Config 子目录，文件名固定 config.ini",
        L";  · 编码：UTF-16 LE（记事本\"另存为-Unicode\"）；文件缺失时",
        L";    程序首次运行会自动生成",
        L";  · 生效：修改保存后无需重启程序，下次操作自动读取",
        L";  · 安全：本文件含部署凭据，仅限内部使用，勿外发",
        L"; ============================================================",
        L"",
        L"; ---------- 系统加域页 · 系统加域 ----------",
        L"[domain]",
        L"; 要加入的 AD 域（完整域名），加域前自动预填到界面",
        L"domain=corp.example.com",
        L"; 域管理员账号：加域/退域共用",
        L"; 格式：域\\user（如 corp\\itadmin）或 user@域名",
        L"; 留空则需在界面手动输入",
        L"user=corp\\itadmin",
        L"; 上述账号的密码（仅限自用，请勿外发此文件）",
        L"password=",
        L"; 启用本地管理员：界面按钮执行，无需在界面输入",
        L"; 留空 = 只启用账户不设密码；填写 = 启用并同时设置该密码",
        L"; 未配置时界面按钮仍可用，默认不设密码",
        L"adminPassword=",
        L"; 可选：计算机账户加入域后存放的目标 OU（LDAP DN 格式）",
        L"; 留空 = 域默认容器（Computers）",
        L"; 示例：OU=Workstations,DC=corp,DC=example,DC=com",
        L"ou=",
        L"; 说明：界面\"计算机名\"留空表示保持当前名称；填写则在加域时",
        L"; 一并改名（最长 15 字符，一次重启同时生效）",
        L"",
        L"; ---------- 系统加域页 · 配置 DNS 地址 ----------",
        L"[network]",
        L"; 界面\"配置 DNS 地址\"使用：只改当前联网的那块网卡，不动 IP",
        L"; 主 DNS（必填，留空则无法执行一键配置；示例：192.168.1.10）",
        L"; 建议填域控/公司 DNS，保证域内名称解析正常",
        L"dns1=",
        L"; 备 DNS（可空）；留空则只配置主 DNS",
        L"dns2=",
        L"; 说明：需要改 IP/网关请点界面\"网络连接\"手动设置",
        L"",
        L"; ---------- 系统加域页 · 网络体检 ----------",
        L"[diagnostic]",
        L"; 界面\"网络体检\"的检查项由以下键决定（改完保存即生效）",
        L"; 外网连通性探测地址（建议用公司信任的公共 DNS）",
        L"extPing=223.5.5.5",
        L"; 公司域名解析测试；留空则使用 [domain] 的 domain",
        L"corpDomain=",
        L"; 端口连通性检测列表，格式 host:port，多条用英文逗号分隔",
        L"; 示例：portTargets=10.0.0.1:389,10.0.0.1:88,mail.corp.com:443",
        L"portTargets=",
        L"",
        L"; ---------- 运维报告页 · 生成运维报告 ----------",
        L"[report]",
        L"; 已不生效：报告固定写入设备档案 <计算机名>.txt；保留供未来扩展",
        L"reportDir=",
        L"",
        L"; ---------- 系统加域页 · 网络测试弹窗 ----------",
        L"[smb]",
        L"; 点\"网络测试\"按钮弹出的测试窗口中\"目标地址\"输入框的预填值",
        L"; 留空 = 打开弹窗时为空，每次手动填写",
        L"; 填写后弹窗内 ping / nslookup / tracert / 端口测试均使用该地址",
        L"; 连接使用当前登录的 Windows 凭据，不接受单独填写账号",
        L"defaultHost=",
        L"",
        L"; ---------- 新机配置页 · 推荐组策略一键应用 ----------",
        L"[policy]",
        L"; \"推荐组策略\"按钮按开关执行本地组策略等效注册表设置；开关参数：0=执行该项，1=跳过该项",
        L"; 点击按钮时弹窗列出将执行/跳过的项，确认后写入注册表（登录类设置下次登录生效）",
        L"; 1) 计算机启动和登录时总是等待网络 -> 已禁用（开机不等待网络就绪，加快启动登录）",
        L"waitNetwork=0",
        L"; 2) 显示首次登录动画 -> 已禁用（减少新员工首次登录设备的等待时间）",
        L"firstLogonAnimation=0",
        L"; 3) 登录时不显示欢迎屏幕 -> 已启用（配合上一项提升登录体验）",
        L"hideWelcomeScreen=0",
        L"; 4) Lanman 工作站·启用不安全的来宾登录 -> 已启用（访问匿名/来宾 SMB 共享时需要）",
        L"insecureGuestAuth=0",
        L"",
        L"; ---------- 故障修复页 · 时间同步 ----------",
        L"[fix]",
        L"; NTP 服务器：时间同步使用；直接同步失败时自动改用此处服务器重试",
        L"; ntpServer = 默认选中的服务器（直接编辑此项切换，界面不回写）",
        L"; ntpServers = 界面下拉框的候选清单，英文逗号分隔，可新增或修改",
        L"; 时间偏差过大会导致域登录认证失败，优先用域时间源",
        L"ntpServer=ntp.aliyun.com",
        L"ntpServers=ntp.aliyun.com,ntp.tencent.com",
        L"; 说明：hosts\"恢复默认\"前会自动按时间戳备份原文件；",
        L"; 网址打不开/被劫持时可先恢复默认再排查",
        L"",
        L"; ---------- 故障修复页 · 系统服务 ----------",
        L"[services]",
        L"; 故障修复页\"系统服务\"下拉框的清单，格式：服务内部名=中文介绍",
        L"; 服务内部名可在服务属性里查（如打印服务是 Spooler）",
        L"; 按钮语义：「启用」=启动服务、「停用」=停止服务（先停用再启用即等价重启）、",
        L";           「刷新状态」=只查询；选中服务时介绍与操作结果均输出到日志",
        L"Spooler=打印后台处理程序，管理本地打印队列；无法打印时先重启它",
        L"Dnscache=DNS 客户端缓存，域名解析异常时重启",
        L"LanmanWorkstation=工作站服务，访问共享文件夹/加域依赖它",
        L"NlaSvc=网络位置感知服务，网络识别异常时重启",
        L"",
        L"; ---------- 新机配置页 · 连接默认 WiFi ----------",
        L"[wifi]",
        L"; 默认 WiFi：电脑未连 WiFi 时，\"连接默认 WiFi\"按钮用它直接连接",
        L"; ssid = WiFi 名称；password = WiFi 密码",
        L"ssid=",
        L"password=",
        L"",
        L"; ---------- 新机配置页 · 环境变量 ----------",
        L"[env]",
        L"; \"新机配置\"页\"配置变量\"按钮一键应用的系统变量：",
        L"; 1) 普通条目：变量名=值，可加任意多个；值可引用其他变量",
        L";    （如 %JAVA_HOME%），自动按可展开类型写入注册表",
        L"; 2) 特殊键 pathAppend：追加到系统 Path 的条目，| 分隔多条；",
        L";    已存在自动跳过，不覆盖 Path 其他内容（幂等，可重复执行）",
        L"; 3) 特殊键 whereCheck：\"验证变量\"按钮要 where 查询的命令名，",
        L";    英文逗号分隔；格式 whereCheck=java,adb,python",
        L"; 4) 修改变量也可点\"查看变量\"打开系统环境变量界面操作",
        L"JAVA_HOME=C:\\Program Files\\Java\\jdk-21.0.10",
        L"pathAppend=%JAVA_HOME%|%JAVA_HOME%\\bin|C:\\#\\platform-tools\\",
        L"whereCheck=java,adb,python",
        L"",
        L"; ---------- 软件管理页 · 卸载 Appx 应用 ----------",
        L"[appx]",
        L"; \"卸载 Appx 应用\"按钮按本清单批量卸载当前登录用户的 Appx 应用",
        L"; 英文或中文逗号分隔；支持通配符（如 Microsoft.News*）；未安装的自动跳过",
        L"; 应用名可用 PowerShell 命令 Get-AppxPackage | select Name 查看",
        L"; 示例：apps=Microsoft.549981C3F71F6,Microsoft.BingWeather,Microsoft.ZuneMusic",
        L"apps=",
        L"",
        L"; ---------- 系统管理页 · 自定义清理路径清单 ----------",
        L"; \"扫描可清理\"与\"开始清理\"自动包含本节路径（无独立按钮）；每行一条：显示名=路径",
        L"; 支持环境变量（%TEMP%、%USERNAME%、%APPDATA% 等）与通配符（* ?）",
        L"; 路径为目录时清空内容保留目录本身；为文件时直接删除",
        L"; 清理中被占用/权限不足的项自动静默跳过；24 小时内的新文件自动保留（防误删正在使用的文件）",
        L"; 安全防护（默认拒绝、白名单放行；命中即拒绝该条并在扫描日志标注）：盘根与共享根、任意盘的",
        L"; Windows / Program Files / ProgramData / Users 整棵子树（仅放行常见缓存、日志位置与当前登录用户",
        L"; 自己的主目录）、系统安装/恢复目录、其他用户主目录、$RECYCLE.BIN、System Volume Information、",
        L"; 8.3 短名段与尾部点号段；符号链接/junction 指向上述位置同样拒绝",
        L"; 路径删除后不可恢复，请确认后分发",
        L"[cleanup]",
        L"; 示例（去掉行首分号即可启用，按需增删）：",
        L"; 用户Chrome缓存=C:\\Users\\%USERNAME%\\AppData\\Local\\Google\\Chrome\\User Data\\Default\\Cache\\*",
        L"; 系统临时压缩包=%TEMP%\\*.tmp",
        L"; 腾讯会议日志=%APPDATA%\\Tencent\\WeMeet\\log\\",
        NULL
    };

    WCHAR path[MAX_PATH];
    HANDLE h;
    DWORD written;
    int i;
    BOOL ok = TRUE;

    GetConfigPath(path, MAX_PATH);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
        return FALSE;

    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;

    {
        const USHORT bom = 0xFEFF;
        if (!WriteFile(h, &bom, sizeof(bom), &written, NULL))
            ok = FALSE;
    }
    for (i = 0; ok && LINES[i]; i++) {
        if (!WriteFile(h, LINES[i], (DWORD)(wcslen(LINES[i]) * sizeof(WCHAR)), &written, NULL)
            || !WriteFile(h, L"\r\n", 2 * sizeof(WCHAR), &written, NULL))
            ok = FALSE;
    }
    CloseHandle(h);
    if (!ok) DeleteFileW(path);
    return ok;
}
