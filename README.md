# WinOpsTool — Windows 桌面运维工具

面向企业 IT 支持的**绿色单文件运维工具**（纯 C + Win32 API，零第三方库、零运行时依赖），覆盖员工电脑日常支持的高频场景：系统加域、网络体检与修复、故障排查、系统管理、安全基线与标准化配置。

| | |
|---|---|
| 最后更新 | 2026-12-08 |
| 当前版本 | **0.0.53**（标题栏显示，版本规则与更新日志见 [CHANGELOG.md](CHANGELOG.md)） |
| 体积 | 单 exe 约 **259KB**（src/ 共 18 个源文件，约 12000 行） |
| 依赖 | 无（仅调用 Windows 系统自带 DLL） |
| 权限 | 双击即提权（内嵌管理员 UAC 清单） |
| 兼容 | Windows 10 / 11 x64（Win7 SP1 需已装 UCRT 更新） |
| 配置 | `Config\config.ini`（exe 同级 Config 子目录），缺失自动生成，修改即时生效，无需重编译 |

---

## 一、功能总览（7 个页签）

### 1. 系统加域（上下两块：系统加域 + 网络体检）
页面为上下结构：上方整行"系统加域"分组框，下方整行"网络体检"分组框（含网络设置），底部日志区。

- **系统加域**：
  - **状态信息在日志区显示**（v0.0.10，无独立状态标签）：点"当前状态"后日志输出 `—— 当前状态 ——` + 计算机名 / 加域状态 / 当前所属 / 域控制器（含站点）
  - 输入区两行：第一行 **域名 → 计算机名 → OU**（v0.0.10 调序），第二行 **账号 → 密码**（密码输入框宽度与计算机名一致）；**域名/账号/密码三个输入框只读**（v0.0.13，仅从 config.ini 读取显示，改配置需编辑 config.ini），OU 与计算机名可编辑
  - **勾选框对齐（v0.0.13）**："完成后自动重启"与 OU 输入框**左对齐**（同一起点），"退域时同时删除域内计算机账户"与 OU 输入框**右端对齐**
  - 加入域（可同时改名，**一次重启生效**，可选 OU）、退出域（可选删除计算机账户）
  - 计算机名输入框限 15 字符（NetBIOS 上限）；**留空 = 不改名**：以当前计算机名直接加域（无法获取当前名时才要求手动填写）；填写则在加域时一并改名，一次重启同时生效
  - **加域成功自动记录设备名称**：在 exe 同级 `Domain\` 子目录生成 `DomainDevices.txt`（UTF-8 BOM，Excel/记事本均不乱码），每成功加域一台追加一行 `时间 | 域 | 操作账号 | OU | 计算机名`（计算机名在末列，制表符分隔），方便后续系统做设备绑定时直接导入；**加域同时改名时记录的是新计算机名**（重启后进域的名字，避免绑定按旧名匹配失败）；**按日期分组展示（v0.0.21）**：最新记录置顶、日期降序，每个日期组前插入分隔行 `--- 日期 星期几 ---`（如 `--- 2026-11-13 星期五 ---`，v0.0.23 起分隔行前加一空行，组间视觉隔开），数据量增大后无需滚动即可看到最新记录；旧格式文件首次写入时自动重排；写入经临时文件原子替换，失败不动原文件
  - **完成后自动重启默认不勾选**（v0.0.38 起）；勾选后重启倒计时 30 秒（期间可用 `shutdown /a` 取消）；"退域时同时删除域内计算机账户"位于其右侧
  - **启用本地管理员**：一键启用本机内置管理员（v0.0.38 起按本机账户 SID 末段 500 查出真实账户名，账户被改名时不再写死 Administrator；`NetUserSetInfo` 清除禁用标志）；密码取自 config.ini `[domain] adminPassword`，**留空 = 只启用不设密码**；执行结果与"配置中是否存在密码、是否生效"均输出到日志区
  - **计算机管理**（v0.0.30 由"本地用户和组"更名，改开 compmgmt.msc；本地用户和组子节点含在内）
  - 按钮行顺序（v0.0.10 调整，v0.0.53 移除"默认策略"）：**当前状态** · **加入域**（主按钮）· **退出域** · **启用本地管理员** · 计算机管理 · **刷新组策略**（`gpupdate /force`）；「默认策略」已移至新机配置页并更名「推荐组策略」
- **网络体检**（单行按钮 + 整页日志，组高为单行标准 56）：
  - 一键体检：网卡/IP/网关/DNS、Ping 外网、公司域名解析、**域 SRV 记录**、域控定位与连通性、端口连通性、**VPN 虚拟网卡识别**、代理、关键服务
  - **VPN/代理原因定位**：体检自动识别常见 VPN 虚拟网卡（WireGuard/OpenVPN/AnyConnect/Pulse/深信服/EasyConnect/Fortinet/GlobalProtect/L2TP/SSTP/PPP 拨号等，按网卡名/描述关键字与适配器类型匹配，发现时列出名称、状态与 IP）；系统代理启用时**测试代理服务器 TCP 连通性**（解析 `host:port` 与 `http=host:port;…` 两种格式，代理进程未运行会明确标 × 并说明"所有网页都打不开"的原因），并输出 **ProxyOverride 例外列表**；体检结论处：检测到代理或 VPN 时追加提示——"部分网站打不开"多与代理/VPN 分流规则、代理进程未运行或证书拦截有关，可先关闭后重试对比
  - **网络测试弹窗（按钮在"网络体检"右侧）**：目标地址输入框（预填 `[smb] defaultHost`）+ 六个测试按钮 `ping -n 4 -w 1500` / `nslookup`（DNS 解析）/ `ipconfig /all` / `netstat -ano`（含 PID）/ `tracert -d -w 600 -h 15` / **端口测试 445/139**；**弹窗自带日志区**——打开时切换全局活跃日志，测试结果直接输出到弹窗内（关闭弹窗恢复主页日志）；目标留空时拒绝执行并提示填写（ipconfig/netstat 不需目标）；测试进行中禁止关闭弹窗（防止结果写入已销毁控件）
  - **网络连接**（v0.0.31 替换原"打开网络和共享中心"，`control.exe ncpa.cpl` 直开网卡列表，改 IP/网关更直达）+ **防火墙**（v0.0.31 自故障修复页快捷入口移入，`control.exe firewall.cpl`）
  - **配置 DNS 地址**：主/备 DNS 取自 config.ini，只改当前联网的那块网卡，不动 IP；config.ini 模板的 `dns1`/`dns2` 默认留空（v0.0.38），需现场填写后该按钮才可用
  - 刷新 DNS 缓存、Winsock/网络栈重置；netsh 输出中文无乱码
  - **重新获取 IP**（网络栈重置右侧，v0.0.16）：`ipconfig /release` + `ipconfig /renew`，用于 DHCP 取址异常（如获取不到 IP/地址冲突后需重新申请）；执行中网络短暂中断，**有确认弹窗**（静态 IP 环境重新获取可能失败，需手动恢复）
  - **SMB 签名功能已整体移除**：开关与状态显示全部删除（启动日志不再输出 `[SMB 签名] 当前状态：…`）；需要查看/修改时用管理员 PowerShell 执行 `Get-SmbClientConfiguration | Select RequireSecuritySignature` 或 `Set-SmbClientConfiguration -RequireSecuritySignature $false/$true -Force`
  - **已移除待重开发**：SMB 枚举共享（`net view \\host`）、SMB 连接详情（`Get-SmbConnection`）、本机映射与会话（`net use`）三项（无界面入口）
- 加域与网络诊断共享页面底部日志区，上下文连贯


### 2. 新机配置（重装系统后标准化，单页平铺）

把新机/重装后最常连着做的一组操作集中到一页，每项功能独占一行、行内控件横向排列，底部整行日志区。

- **基础备份**（单行七个控件，结果均输出到日志，无状态标签）：浏览器下拉框（默认 **Microsoft Edge**，宽度仅容纳名称）+ "执行备份 / 备份还原"（Chrome / Edge 收藏夹与密码，**按登录用户口径**定位数据目录，备份存 `工具所在目录\Backup\Browser\主机名_时间戳`；**备份还原的目录选择框自动定位到 `Backup\Browser\` 下最新的备份子目录**，v0.0.11）；WiFi 四项同行——**查看 WiFi 及密码**（**以登录用户身份枚举**全部已存 WiFi（含仅该用户可见的个人配置文件）并逐一 `netsh wlan show profile key=clear` 显示明文密码，兼容中英文系统）、**导出 WiFi 密码**（同口径枚举后含密码导出到 `工具所在目录\Backup\WiFi\主机名_时间戳`，v0.0.11 修复：导出前自动创建时间戳子目录——旧版目录不存在导致 netsh 全部失败；管理员导不出的"仅登录用户可见个人配置文件"自 v0.0.38 起密码查询与导出统一**以登录用户身份**执行，不再有管理员→用户的二次重试）；**导出前弹确认**（XML 含明文密码，v0.0.38）、**导入 WiFi 配置**（选目录批量导入 *.xml，目录选择框自动定位到 `Backup\WiFi\` 最新备份，v0.0.11）、**连接默认WiFi**（未连 WiFi 时按 `[wifi]` ssid/password 直连；已连则仅提示）

> 原"安全基线与加密"已迁到"运维报告"页（v0.0.11 起全部并入"生成运维报告"，无独立按钮）。
- **策略调整**（单行）：**"默认提醒 UAC 权限"**一键按钮（v0.0.51 移除原"从不通知"，仅保留系统默认提醒级别；注册表直写、有确认弹窗，结果进日志）+ **"修改 PowerShell 推荐策略"**（v0.0.51 移除原级别下拉框，点击直接将执行策略设为推荐值 `RemoteSigned`（LocalMachine），确认后注册表直写、回读确认，结果进日志）。v0.0.52 移除两按钮前的"UAC 权限："/"PowerShell 策略："文字标签，按钮名已自说明）+ **"推荐组策略"**（v0.0.53 自系统加域页迁入并按 `[policy]` 开关执行，原「默认策略」更名，日志写本页）。组标题「文件迁移」（v0.0.53 由「用户文件迁移」更名）
- **文件迁移**（v0.0.53 由「用户文件迁移」更名；单行）：目标盘符**下拉框**（仅 `D`/`E`/`F` 三个分区，默认 `D`）+ **迁移文件**（六文件夹迁到目标盘 `Users\用户名\`，目录名不变，目标盘不存在时日志报错终止，可恢复默认；**v0.0.38 校验**：迁移前先算六个文件夹的数据量，目标盘剩余空间不足（需留 10% 余量）时不开始；原位置被 OneDrive「已知文件夹备份」接管时终止并提示先关闭备份；先搬文件，全部搬动成功才改注册表指向）+ **恢复默认**（迁回 C 盘）。**驱动导出/导入已移入「驱动管理」页（v0.0.41）**
- **环境变量**：**配置变量**（一键应用 config.ini `[env]`：普通变量直设 + `pathAppend` 向 Path 安全追加、已存在自动跳过；应用前检测系统 Path 已有重复条目并弹窗提醒，确认后**保留首次出现、删除末尾重复**；v0.0.38 起改 Path 前自动把原值备份为 `Backup\Path\Path-年月日-时分秒.reg`（双击可导入还原），备份失败则不改 Path；应用条目与清理结果输出到日志）、**验证变量**（按 `[env] whereCheck` 逐项查询，默认 java/adb/python；统一 `命令名 = 路径` 排版，多命中输出多行，日志不再用 `— where X —` 分隔；v0.0.38 起验证为只读，不再去重或改写 Path（原先每次验证都会写回注册表，不点确认也会动系统配置）；查询结果路径同样去重显示，v0.0.25）、**查看变量**（直接打开系统"环境变量"设置界面）

> 本页= 原故障修复的"浏览器备份/WiFi" + 原系统管理·环境与策略的"环境变量/where/PowerShell 策略/组策略开关" + 原系统管理·系统维护的"安全基线与加密"。where 命令清单改为配置驱动：在 `[env]` 加 `whereCheck=java,adb,python` 即可，后续按需增删。


### 3. 软件管理（winget + Appx）

一行功能按钮 + 结果大列表 + 操作日志。**v0.0.27 起保留四个功能**：卸载 Appx 应用 / 解除文件锁定 / 列出已装软件 / 导出软件列表（软件查找、安装 Appx 应用、本地软件库、升级卸载、软件安装等均已移除）；**v0.0.30 起追加第五个按钮"程序和功能"**（自故障修复页快捷入口移入）。

- **卸载 Appx 应用**（**v0.0.28 改配置驱动**）：读取 config.ini `[appx] apps` 应用清单（英文/中文逗号分隔，支持通配符如 `Microsoft.News*`），确认弹窗逐行列出待卸载应用后**按应用名以登录用户身份执行 `Get-AppxPackage -Name 'X' | Remove-AppxPackage`** 批量卸载（逐项记日志，未安装的自动跳过并在汇总中标出）；**卸载完成后自动重新查询刷新列表**（结果进结果列表：名称 | PackageFullName | 版本 | Appx；**v0.0.11 修复"查不到应用"的根因**——PS **单引号字符串里反引号不转义**，`'{0}`t{1}'` 输出的是字面 `` `t `` 而非制表符，改用 `[char]9` 拼接）；清单未配置时弹窗提示填写 `[appx] apps`
- **解除文件锁定**：选目录递归 `Unblock-File` 去除下载文件的 NTFS 网络来源标记（Zone.Identifier），文件内容不变，结果汇总到状态栏
- **列出已装软件**：`winget list` 解析为已安装列表（名称/ID/版本/来源四列）；依赖 winget 的操作在 worker 内先经 `SmEnsureWinget` 检测（`winget --version`，**以登录用户身份探测**），未检测到时**弹窗确认后**才安装（先补 VCLibs 依赖再装 App Installer 主包，aka.ms/getwinget；v0.0.38 起不再静默自动下载安装，取消则中止操作），确认后**装好自动继续原操作**；**以登录用户身份执行**（v0.0.7）
- **导出软件列表**：不用 `winget list`（管道列宽 120 会截断，官方已知问题）——改 HKLM 64/32 位 + 登录用户 HKCU 三处 Uninstall 键按 DisplayName 去重合并，写入设备档案 `主机名.txt`（UTF-8 BOM，名称/版本两列），状态栏显示导出数；不依赖 winget
- **程序和功能**（v0.0.30 自快捷入口移入）：`control.exe appwiz.cpl` 直开传统"程序和功能"卸载界面（**经 control.exe 宿主启动**——提权进程直接 ShellExecute .cpl 在 Win11 上报错误 31），打开结果记入本页日志

> winget 表格按 `---` 分隔线定位列起点切分，名称含空格也不会拆断。跨线程列表填充经自定义消息 `WM_APP_PKGLIST` 回主线程执行。


### 4. 系统管理（两行布局）

- **第一行 · 磁盘空间与清理（空间体检 → 扫描可清理 → 开始清理 → 含回收站复选框，横向排列）**：**空间体检**（各分区容量/剩余告警 <10GB 或 <10%）· **扫描可清理**（清理分类：用户/系统临时目录（**按登录用户口径取 TEMP**）、Windows 更新缓存、**WER 错误报告队列+归档**、**Prefetch 预读取**、**DirectX 着色器缓存**、**缩略图/图标缓存**、**回收站体积逐盘累计**；另含**社交与浏览器缓存**：微信缓存[FileStorage\Cache，不碰聊天记录]、微信临时图片[MessageTemp]、企业微信缓存[WXWork\*\Cache]、QQ 缓存[QQ\Temp]、Chrome/Edge 浏览器缓存[User Data\*\Cache，按账号目录 `*` 通配展开]——路径不存在自动计 0 无害；**config.ini `[cleanup]` 自定义路径自动纳入扫描**并计入合计体积）· **开始清理**（上述分类目标直删 + **传递优化缓存** `Delete-DeliveryOptimizationCache` + **`[cleanup]` 自定义路径一并清理**（确认弹窗列出条数）；**24 小时内的新文件自动保留**防误删正在使用的安装包、被占用项静默跳过，日志逐类报告清理/保留数；勾选"含回收站"时一并清空回收站）· 紧随其右的**"含回收站（清空后不可恢复）"复选框**
- **自定义清理路径（config.ini `[cleanup]` 节统一配置，v0.0.6 起无独立按钮）**：待清理缓存路径来自 **config.ini** 的 `[cleanup]` 节，每行一条 `显示名=路径`，支持**多条路径**、**环境变量**（`%TEMP%`/`%USERNAME%`/`%APPDATA%`，均按**登录用户**展开）与**通配符**（`* ?`）；路径为目录时清空内容保留目录本身，为文件时直接删除；**"扫描可清理"会逐条列出体积**（含安全黑名单拒绝提示），**"开始清理"把它们与内置分类一起清理**（确认弹窗显示自定义条数）；清理中**文件/文件夹被占用或权限不足时静默跳过**，继续处理下一项并汇总；`[cleanup]` 为空时两按钮仅处理内置分类
- **第二行 · 开机启动项（组名无括号后缀；功能按钮单行 + 列表）**：扫描注册表 Run 键（HKCU/HKLM/32 位视图）+ 启动文件夹，**同时枚举 `WinOpsDisabled` 子键/文件夹中的已禁用项**（禁用项保留在列表中，否则无法恢复）；**已禁用项在列表中标红显示且名称后缀"（已禁用）"**（列表为 owner-draw ListBox）；对已禁用项点"禁用"或对正常项点"恢复"会被拦截并提示；**扫描启动项 / 禁用选中项 / 恢复选中项** 三按钮单行排列，下方列表（约 7 行可视，超出滚动）；禁用可随时恢复（存入 `WinOpsDisabled`，不破坏原配置）；操作后自动重扫
- 底部日志区（约 370 逻辑高，与加域/新机/故障修复页日志口径一致）：清理/启动项操作详情与汇总

### 5. 故障修复
- **系统服务**（单行：服务下拉 + 五按钮，无状态标签，介绍与提示均进日志）：服务清单来自 config.ini `[services]`（格式 `服务名=中文介绍`，可配任意多个）；**下拉框默认为空**，选中服务时介绍输出到日志；**系统服务**（v0.0.30 自快捷入口移入，位于"启用服务"左侧，直开 services.msc）/**启用服务 / 停用服务 / 刷新状态 / 清空打印队列** 一行排列（停用+启用即等价于重启，不单独提供重启按钮），操作前后状态与结果全部输出到日志（运行中/已停止/正在启动等中文状态），便于确认是否真正操作成功；停用需二次确认；**清空打印队列**（v0.0.38）：Spooler 未运行时不再执行停止/启动，文件删除失败数计入结果并如实报告
- **时间同步**：先执行 `w32tm /resync`，失败自动改用下拉框选中的 NTP 重试并以最终结果判定成败（失败时日志提示确认 W32Time 服务与 NTP 可达）；**兜底结束后把 W32Time 的 Type/NtpServer 恢复为同步前的配置**（v0.0.38；原先域内机器被永久改成外部 NTP，脱离域时间层次）；前后时间对比（时间不准会导致域认证失败）。**NTP 下拉框**候选来自 config.ini `[fix] ntpServers`（默认 `ntp.aliyun.com,ntp.tencent.com`，英文逗号分隔，可新增或修改），选中即用于本次同步（**界面不回写配置**，切换默认服务器直接编辑 `ntpServer`）；**立即同步时间 / 更改日期和时间**（timedate.cpl，改时区/日期）两个按钮位于下拉框右侧
- **hosts 文件**：查看地址 / 更改地址（记事本打开） / 恢复默认（**弹出已保存配置清单**——首项默认内容 + 各备份的保存时间——选择后还原，当前文件按时间戳自动备份）
- **常见问题**（hosts 分组下方，v0.0.17 新增分组）：
  - **此电脑图标管理**（v0.0.33 新增）：点击打开独立弹窗——扫描"此电脑"与侧边栏全部命名空间图标项（HKCU/HKLM 的 `Explorer\{MyComputer,Desktop}\NameSpace` 含 `NameSpaceDisabled` 与 `DelegateFolders` 子组），名称经 HKCU→HKLM Classes 解析，按 CLSID 注册位置分类**第三方/系统**并列出 CLSID、位置、状态；**登录用户口径（v0.0.38）**：提权运行时 HKCU 分支按 `HKEY_USERS\<登录用户SID>` 访问，位置列显示 HKCU/HKLM，隐藏/恢复/添加自定义项均落在登录用户的配置单元；**隐藏/恢复** = CLSID 子键在 `NameSpace` ↔ `NameSpaceDisabled` 间整树搬运（`RegCopyTree`+删除源，**可逆不删除**），完成后 `SHChangeNotify` 让"此电脑"立即变化；**添加自定义项**（独立弹窗：名称/目标/图标/描述）——生成新 GUID 在 **HKCU Classes** 建 CLSID（`DefaultIcon` 图标可留空：exe 用自带图标、文件夹用系统默认；`Shell\Open\Command` 支持命令行参数）并登记到 HKCU `MyComputer\NameSpace`，仅用户级注册表，不需要时扫描选中隐藏即可移除
  - **重建图标缓存**（对应图标变白/变通用图标但程序能正常打开）：**确认弹窗**（提示桌面任务栏会短暂消失、先保存正在编辑的内容，并指明快捷方式失效不属于本问题）后按文章流程四步执行：① `taskkill /f /im explorer.exe` 结束资源管理器（退出码 128 = 无 explorer 属正常）；② 删除注册表 **Shell Icons 图标覆盖项**（`HKLM\SOFTWARE\...\Explorer\Shell Icons` 与**登录用户** `HKCU\Software\...\Explorer\Shell Icons`，v0.0.22 新增——该项存在时用自定义图标覆盖系统默认映射，残留损坏项会导致图标异常；经 `LoggedHKOpen(DELETE)` 直开登录用户配置单元，`RegDeleteTreeW` 整项删除，不存在则跳过）；③ 删除**登录用户** LocalAppData 下的 `IconCache.db` 与 `Microsoft\Windows\Explorer\iconcache_*.db`（路径由 `LoggedFolderPath(CSIDL_LOCAL_APPDATA)` 定位，枚举删除，不存在则跳过）；④ **以登录用户身份** `start "" explorer.exe` 重启资源管理器（避免启动出管理员权限的桌面）；完成后日志说明图标会在几秒到十几秒内自动重建，并附"桌面未恢复时任务管理器→运行新任务→explorer.exe"的兜底提示
- **快捷入口分组已移除**（v0.0.29 新增、v0.0.31 撤销）：四项全部分配到位——网络连接/防火墙移入加域页网络体检行、事件查看器移入运维报告页、设备管理器移除；页内日志区高度恢复

### 6. 驱动管理（v0.0.39 新增）

单页布局：顶部工具行（类别下拉 + 六按钮）+ 设备/驱动包列表（异常设备红字显示），列表占页高余下全部空间；**无独立日志区（v0.0.40）**——操作日志统一输出到「新机配置」页日志区（v0.0.41 起驱动导出/导入也在本页，同样写入该日志区）。

- **刷新设备列表**：SetupDi* 枚举所有在用设备（`DIGCF_PRESENT | DIGCF_ALLCLASSES`），列表显示设备名（类别）｜驱动版本（日期）｜来源 oemXX.inf（无驱动时标"无驱动"）；**类别筛选**：全部设备 / 仅异常设备 / 显示 / 网络 / 存储（DiskDrive+SCSIAdapter）/ 音频 / 蓝牙 / HID 输入 / USB / 其他；**异常设备**（`CM_Get_DevNode_Status` 的 `DN_HAS_PROBLEM`）红色显示并标状态（已禁用/驱动未安装/错误码 N）；换类别即自动刷新
- **枚举驱动包**：枚举 `%WINDIR%\INF\oem*.inf`（oem 前缀即第三方包，微软自带驱动不在列表），Setup API 读 Version 节显示提供程序 / 类描述 / 驱动版本（日期）
- **设备属性**：选中设备后点击，经 System32 的 rundll32 `devmgr.dll,DeviceProperties_RunDLL` 直开该设备的属性页
- **卸载选中驱动包**：仅驱动包模式可用；卸载前**先用 `pnputil /export-driver` 把驱动包备份到 `Backup\Drv\oemXX.inf-时间戳\`**（INF 目录的 oemXX.inf 一并留底），**备份失败则中止卸载**；卸载执行 `pnputil /delete-driver <oem>.inf /uninstall /force`（弹确认，提示可能需重启）
- **导出本机驱动（v0.0.41 自新机配置页移入）**：`pnputil /export-driver` 导出到 `工具所在目录\Backup\Driver\主机名_时间戳`，微软签名驱动不导出，导出前弹确认
- **导入驱动包（v0.0.41 自新机配置页移入）**：先弹文件选择框选 .zip/.cab——zip 用系统自带 PowerShell Expand-Archive 解压、cab 用 expand.exe，解压到 `Temp\DrvImport-时间戳` 后按目录流程安装，用完自动清理；7z/rar 不支持，日志提示先解压成目录；取消文件选择则回退到目录选择流程，选目录一次装回全部 .inf 驱动包，可跨机器拷贝；目录选择框自动定位到 `Backup\Driver\` 最新备份

### 7. 运维报告

页面顶部：主按钮**生成运维报告**（资产信息/安全基线检查/电池健康/BitLocker 状态均已并入或移除）+ **事件查看器**按钮（v0.0.31 自故障修复页快捷入口移入，直开 eventvwr.msc 供对照报告排查系统日志，结果记入本页日志）；**「关于工具」按钮在页签栏「运维报告」右侧、所有页面常驻**（v0.0.44 自报告页内移出，弹出「关于工具」窗口：应用图标 + 「当前版本 vX」/「最新版本 vY」两行真实信息（打开即自动检测、行距压至图标高度内）+ 功能简介 + 两行右侧「下载更新」按钮（仅"可更新"时可用，已是最新或检测失败时禁用；点击后自动下载并替换本机 exe，提示重启生效，旧版备份为 `WinOpsTool-old.exe`，下次启动自动清理），右上角 × 关闭，无独立关闭按钮与项目地址行），下方整页日志区——报告全文在日志里输出，无独立状态标签。

- **生成运维报告**（v0.0.13 排版定稿）：报告头部为**顶格主标题** `WinOpsTool 运维信息报告` + 生成时间，各分类以**【分类名】子项标题**依次展开（不再使用居中长横线分隔，消除撕裂感），生成 UTF-8 BOM 报告**写入设备档案 `<工具目录>\Report\<计算机名>.txt`**（段落追加不覆盖，报告全文在日志区输出）。子项顺序：**【资产信息】**（制造商/型号/内存/序列号，CIM 查询）→ **【基础信息】**（版本/主机名/登录用户/**启动模式/SecureBoot/TPM（v0.0.39）**/开机时长/内存/CPU）→ **【域环境】** → **【电池健康】**（powercfg 报告解析 + WMI 兜底 + 更换建议三档；`Report\Battery\` 保留 battery-report.html；无电池记"未检测到电池"；0x422 自动恢复 Power 服务重试）→ **【网络配置】**（**仅显示物理有线网卡与无线网卡**（v0.0.13 过滤隧道/虚拟交换机/回环等），每卡标注 [有线]/[无线] 与状态/IP/网关/DNS/DHCP）→ **【代理与服务】** → **【安全基线体检】**（防火墙双配置文件/UAC/RDP/自动播放/Defender/补丁概况 + 结论）
- **BitLocker 状态已移至系统管理·空间体检**（v0.0.13）：空间体检时检测各分区加密状态——**未加密不输出任何内容**，已加密则标注卷与百分比并提示解密方式；**运维报告不再包含 BitLocker 分节**，报告后的移除加密弹窗随之移除（解密请以管理员执行 `manage-bde -off`）

---

## 二、快速开始

**部署**：把 `dist/` 下的文件放任意目录（本地或共享盘 `\\it\tools\`）：

```
任意目录/
├── WinOpsTool.exe        主程序（双击运行，自动请求管理员权限）
└── Config\config.ini     环境配置（IT 管理员按下节说明修改，含 [cleanup] 自定义清理路径）
```

> **只分发 exe 也可以**：首次运行检测到 Config 子目录下没有 config.ini 时，会自动生成带中文注释的默认配置文件（UTF-16 编码）并弹窗提示；IT 也可预先编辑好 config.ini 放入 exe 的 Config 目录随程序分发，程序检测到文件存在则不会覆盖。

**首次使用建议流程**：
1. IT 管理员编辑 `config.ini`，填入公司域名、DNS、标准环境变量等
2. 员工电脑运行 exe → "系统加域"页先一键体检确认网络正常
3. 同页确认预填的域/账号无误 → 加入域 → 自动重启
4. 重启后到"新机配置"页：配置变量 → 验证变量确认 java/adb/python 可找到 → 导入 WiFi/浏览器备份；需要清空打印队列时用"故障修复"页（重启 Spooler 用"系统服务"的停用+启用组合）
5. 需要求助时到"运维报告"页生成运维报告发给 IT

**注意**：`config.ini` 手工编辑请用记事本另存为 **Unicode（UTF-16 LE）** 编码；`make dist` 出包时已自动转换。

---

## 三、config.ini 配置参考

| 节 | 键 | 说明 |
|----|----|------|
| `[domain]` | `domain` | 要加入的 AD 域，如 `corp.example.com` |
| | `user` / `password` | 域管理员账号密码（加域/退域共用；自动预填界面；**密码仅支持 Base64 编码存储**（UTF-8，明文无效），勿外发此文件） |
| | `adminPassword` | "启用本地管理员"按钮使用的密码（**仅支持 Base64 编码存储，明文无效**）；**留空 = 只启用账户不设密码**；界面不显示此配置 |
| | `ou` | 计算机账户目标 OU（LDAP DN），留空用默认容器 |
| `[network]` | `dns1` | 主 DNS（必填），配置 DNS 地址时写入当前联网网卡；**模板默认留空**，需现场填写（留空时按钮弹窗提示） |
| | `dns2` | 备 DNS（可空），填写时作为备用 DNS 下发 |
| `[diagnostic]` | `extPing` | 外网探测地址（默认 223.5.5.5） |
| | `corpDomain` | DNS 解析测试域名，留空用 domain |
| | `portTargets` | 端口检测列表 `host:port` 逗号分隔 |
| `[report]` | `reportDir` | （运维报告改写设备档案，此键暂不生效；保留供未来扩展） |
| `[smb]` | `defaultHost` | **网络测试弹窗"目标地址"输入框**预填值；**留空 = 打开弹窗时输入框为空，每次手动填写**；ping/nslookup/tracert/端口测试 目标为空时拒绝执行并提示填写 |
| `[cleanup]` | `显示名=路径`（任意多条） | **自定义清理路径清单**：v0.0.6 起无独立按钮，由"扫描可清理"（列体积）与"开始清理"（一并清理，确认弹窗显示条数）自动包含；支持环境变量（`%TEMP%`/`%USERNAME%`/`%APPDATA%`，按登录用户展开）与通配符（`* ?`）；目录清空内容保留目录本身，文件直接删除；占用/权限不足自动静默跳过；删除不可恢复，确认后分发 |
| `[policy]` | `waitNetwork` / `firstLogonAnimation` / `hideWelcomeScreen` / `insecureGuestAuth` | **"推荐组策略"按钮**（v0.0.53 自系统加域页迁入新机配置页「策略调整」，原「默认策略」更名）逐项开关，**0=执行该项，1=跳过该项**；点击时弹窗列出将执行/跳过的项，确认后写注册表：①总是等待网络→已禁用（`Policies\Microsoft\Windows NT\CurrentVersion\Winlogon\SyncForegroundPolicy=0`）②首次登录动画→已禁用（`EnableFirstLogonAnimation=0`）③登录时不显示欢迎屏幕→已启用（`Policies\Explorer\NoWelcomeScreen=1`）④不安全来宾登录→已启用（`LanmanWorkstations\AllowInsecureGuestAuth=1`）；**有策略写入时末尾自动执行 `gpupdate /force` 刷新组策略**（v0.0.32，无写入则跳过）；登录类设置下次登录生效 |
| `[services]` | `服务名=中文介绍` | 故障修复页"系统服务"清单，可配任意多个（如 `Spooler=打印后台处理程序…`）；**未配置时下拉框为空**（提示进日志），选中服务时介绍输出到日志 |
| `[fix]` | `ntpServer` | 默认选中的 NTP（直接编辑此项切换，界面不回写） |
| | `ntpServers` | NTP 下拉框候选清单，逗号分隔（默认 `ntp.aliyun.com,ntp.tencent.com`），可新增或修改 |
| `[wifi]` | `ssid` / `password` | 默认 WiFi：未连 WiFi 时"连接默认WiFi"一键连接（**密码仅支持 Base64 编码存储，明文无效**） |
| `[appx]` | `apps` | "卸载 Appx 应用"按钮的清单：英文/中文逗号分隔，支持通配符（如 `Microsoft.News*`，最多 100 项），未安装的自动跳过；应用名可经 `Get-AppxPackage \| select Name` 查看 |
| `[browser]` / `[driver]` | ~~backupDir / exportDir~~ | 已移除：所有备份统一输出到 `工具所在目录\Backup\<功能>\`（Browser / WiFi / Driver），不再支持自定义目录 |
| `[env]` | `变量名=值` | 公司标准系统变量（如 `JAVA_HOME=...`），"配置变量"一键应用 |
| | `pathAppend=条目1\|条目2` | 向系统 Path 安全追加（`\|` 分隔多条，已存在自动跳过）；配置时额外检测已有重复条目，弹窗确认后清理——保留首次出现、删除末尾重复；**v0.0.38：改 Path 前自动备份原值为 `Backup\Path\Path-年月日-时分秒.reg`**，备份失败不改 Path |
| | `whereCheck=java,adb,python` | "验证变量"按钮要 where 查询的命令名（英文逗号分隔，可增删） |

**[env] 示例**（当前默认值）：

```ini
[env]
JAVA_HOME=C:\Program Files\Java\jdk-21.0.10
pathAppend=%JAVA_HOME%|%JAVA_HOME%\bin|C:\#\platform-tools\
whereCheck=java,adb,python
```

---

## 四、构建

依赖：MinGW-w64（GCC）+ GNU Make，无其他第三方依赖。

### macOS / Linux 交叉编译

```bash
brew install mingw-w64     # 仅首次
make                       # 编译 dist/WinOpsTool.exe（要求零警告）
make dist                  # 出包 dist/：exe + Config\config.ini(UTF-16)
```

### Windows 本机构建

1. 安装 MinGW-w64（MSYS2 或独立发行版均可，x86_64 架构），把 `bin` 目录加入 PATH，并保证 `make`（或给 `mingw32-make` 建别名）可用
2. 双击项目根目录 `build.bat`，或在终端执行 `make dist`

**产物**：`dist/` = `WinOpsTool.exe` + `Config/config.ini`（UTF-16 LE）。`build.bat` 只负责设置 PATH 后调用 `make dist`，Makefile 是唯一构建定义；构建参数 `-Os -s -municode -mwindows -static -static-libgcc`，仅动态链接系统 DLL（comctl32/comdlg32/shell32/advapi32/ws2_32/iphlpapi/netapi32/dnsapi/gdi32/ole32/setupapi/cfgmgr32/winhttp）。

**build.bat 环境变量**：工具链/MSYS 目录用 `WINOPS_TOOLCHAIN` / `WINOPS_MSYS` 覆盖；目录不存在时不改 PATH，改用系统 PATH 中的 MinGW-w64。文件须保持 **CRLF 换行**（LF 会让 cmd 解析错乱、直接报错退出）。

**已知问题（GCC 16）**：GCC 16 的 specs 会自动链接 `default-manifest.o`，与项目自带 UAC manifest 叠成两份（`.rsrc merge failure: multiple non-default manifests`）。需把工具链 `x86_64-w64-mingw32/lib/default-manifest.o` 改名（如加 `.disabled` 后缀）后重编，否则出现多 manifest 警告。

**其他**：`make dist` 在 `dist/Config/config.ini` **已存在时不覆盖**（保护已填写的现场配置，需按模板重新生成请先删除）；Makefile 的 exe 依赖包含全部头文件（改头文件后增量构建也会重编）。

---

## 五、项目结构

```
WinOpsTool/
├── src/
│   ├── main.c        主窗口、7 页签框架、固定尺寸路由、跨线程消息
│   ├── gui.c/.h      控件辅助（DPI 缩放、粗体分组框、主按钮、主题画刷）
│   ├── util.c/.h     线程封装、命令执行、TCP端口检测、提权、错误文案
│   ├── config.c/.h   config.ini 读取与首次运行自动生成
│   ├── join.c        系统加域页（系统加域 + 网络体检，上下结构）
│   ├── fix.c         故障修复（系统服务含清空打印队列 / 时间同步 / hosts 文件 / 常见问题）
│   ├── pcicon.c      此电脑图标管理（扫描/隐藏/恢复/添加自定义项，弹窗交互）
│   ├── drvpage.c     驱动管理页（设备枚举/驱动包列表/设备属性/驱动包卸载）
│   ├── about.c       关于工具弹窗（自动检测最新版本 / 直接下载 exe，WinHTTP）
│   ├── sysmgmt.c     系统管理页（系统维护：启动项 / 磁盘清理，单页）
│   ├── newpc.c       新机配置页（基础备份[浏览器+WiFi]/策略调整[UAC+执行策略+推荐组策略]/文件迁移/环境变量）
│   ├── report.c      运维报告页（报告/资产/电池/基线/BitLocker，统一写入设备档案）
│   ├── softmgr.c     软件管理页（卸载 Appx 应用 / 解除文件锁定 / 列出已装软件 / 导出软件列表）
│   └── resource.rc   清单(管理员+通用控件+DPI)、版本信息、图标
├── config/
│   └── config.ini    配置模板（出包时转 UTF-16 LE）
├── Makefile          唯一构建定义（build/ 中间产物 → dist/ 交付三件套）
├── build.bat         Windows 一键构建出包（设 PATH 后调用 make dist，唯一脚本）
├── LICENSE           MIT 许可证
├── CHANGELOG.md      版本规则与更新日志
└── README.md
```

### 五·A 源码实现说明（源码不含注释，设计与演进信息统一记录于此及 CHANGELOG）

> src/ 不含注释，设计与实现要点按文件收录如下，版本演进见 [CHANGELOG.md](CHANGELOG.md)，修改代码前请先对照本章。

**main.c（主框架）**
- 固定窗口：布局按 1040×724 客户区设计，`WM_GETMINMAXINFO` 锁定最小=最大并去掉 `WS_THICKFRAME`/`WS_MAXIMIZEBOX`，从根本上避免拉伸错位。
- ID 段路由：每页连续区间——加域 200~499（SMB 900~999 已并入）、运维报告 500~599、系统管理 600~799、故障修复 800~899、新机配置 1000~1199、软件管理 1200~1399、驱动管理 1400~1499；`WM_COMMAND` 按区间分发（`PanelForId`、`WM_APP_SETTEXT`/`WM_APP_SETENABLE` 与 `PostSetText` 已删除——控件文本/状态一律在创建时确定，不再跨线程改控件）。
- 跨线程协议 `WM_APP_LOG/LOG_RAW/DONE/PKGLIST/ACTIVATE`（WM_APP+1/+2/+4/+5/+7）：lParam 字符串/结构由主线程 `HeapFree` 归属；`WM_APP_APPX` 处理 Appx 缺依赖 0x80073CF3（主线程弹依赖选择框、装完自动续装主包）；文件夹选择等 Shell 对话框要求 STA COM。
- 首次运行在 Config 子目录自动生成 UTF-16 LE 默认 config.ini（exe 同目录的旧 config.ini 首次启动自动移入 Config）。

**gui.c / gui.h（控件库）**
- 控件坐标全部是 96dpi 逻辑值，经 `GuiScale` 缩放；`GuiInit` 必须先于任何控件创建。
- 主题 = 白色内容区 + 深色终端日志框（GUI_COLOR_PANEL/LOG/TEXT 三宏）。
- `GuiList`（仅系统管理页使用）为 owner-draw ListBox（`LBS_OWNERDRAWFIXED|LBS_HASSTRINGS`）+ `GuiListMeasure` 行高（字体高+8）；宿主 main.c 的 `WM_MEASUREITEM/WM_DRAWITEM` 按类名（ComboBox/ListBox）分发——新 owner-draw 控件照此挂接，绘制着色由对应页面实现（如 `SysMgmtPage_DrawItem`）。
- `GuiCombo` 是 owner-draw（`CBS_OWNERDRAWFIXED|CBS_HASSTRINGS`）：宿主窗口过程必须把 `WM_MEASUREITEM/WM_DRAWITEM` 转发给 `GuiComboMeasure/GuiComboDraw`（居中/高亮/置灰）；无 HASSTRINGS 时 `CB_GETLBTEXT` 取回的是 itemdata 而非字符串。下拉框高度语义：CreateWindowExW 的高=收起态+列表总高，内部在收起态（调用方传 24）上加 200 逻辑像素。

**util.c / util.h（基础库）**
- 子进程输出解码（BOM 嗅探）：`FF FE`→去 BOM 按 UTF-16 LE；`FE FF`→逐字节交换；无 BOM 先 `MB_ERR_INVALID_CHARS` 严格按 UTF-8，失败回落 OEM。配套 PowerShell 调用强制 `[Console]::OutputEncoding=UTF8`（输出为带 BOM UTF-8，嗅探可可靠识别）。解码逻辑抽为 `DecodeChildBytes`（管道与文件中转两条路径共用）。
- **子进程加固（v0.0.38）**：`HardenCmdline` 把命令行首段裸程序名解析为绝对路径（System32→Windows→PATH，只认绝对路径项、跳过程序自身目录），子进程工作目录设为 System32（CWE-427）；`AttachKillJob` 把子进程挂到 Job Object，超时 `TerminateJobObject` 连孙进程一起结束（本程序已在 Job 内时退回原行为）；匿名管道 DACL 显式限定 SYSTEM + Administrators。`CreateChildAsUser` 统一登录用户启动（`CreateProcessWithTokenW` + 环境块 + 工作目录），`RunChildRelayAsUser` 的 `started` 标志保证「以登录用户启动失败才回退管理员」，同一条命令不会执行两次。
- 辅助函数：`SysDirFile`/`ShellOpenSys`（System32 绝对路径启动系统工具）、`ComboSelText`（先 `CB_GETLBTEXTLEN` 再取文本，防溢出）、`PsQuote`（PowerShell 单引号转义）、`LoggedUserSidText`（登录用户 SID 文本，供需要直接拼 `HKEY_USERS\<SID>` 的调用方）。
- `AppendLogText` 日志控件超过 40 万字符时丢弃最旧的一半并清空撤销缓冲（原无上限，长会话内存持续增长）。
- 管道读取三要点：父进程必须先关闭管道写端才能读到 EOF；累计 32MB 上限后继续读但丢弃（不读会阻塞子进程）；进程退出后再排空剩余输出。
- `RunCommand` 默认 120 秒超时；`RunCmdLog` 仅限工作线程调用；`RunCmdLogAsUser/RunPsLogAsUser`（v0.0.7）为登录用户口径变体，日志行带 `[登录用户]` 标记便于验收区分执行通道。
- **以登录用户身份执行命令（v0.0.6）**：`RunCommandAsUserTimeout`——用 explorer 主令牌副本经 `CreateProcessWithTokenW`（需 SeImpersonate，提权管理员默认持有；注意它与 CreateProcessAsUser 参数不同、**没有句柄继承参数**）启动 `cmd.exe /c <原命令> > <登录用户Temp>\WinOps<tick>.tmp 2>&1`，等待（超时 Terminate）后读取该临时文件并按同一套 BOM 嗅探解码，再删除临时文件；环境块由 userenv.dll `CreateEnvironmentBlock`（动态加载）按用户令牌生成；启动失败自动回落提权口径（与旧行为一致）。Appx 查询/安装、WiFi 枚举、winget 系列（v0.0.7）走此通道。
- **以登录用户身份运行安装器（v0.0.7）**：`RunShellAsUser(file, params, &err)`——ShellExecute 语义的 AsUser 版：主令牌 + CreateEnvironmentBlock + `CreateProcessWithTokenW`；`.msi` 包装 `msiexec.exe /i`，`.bat/.cmd` 包装 `cmd.exe /c ""<路径>" 参数"`（引号配对坑），其余整体加引号直启；STARTUPINFO 用 `SW_SHOWNORMAL` 且不加 CREATE_NO_WINDOW——安装器窗口落在登录用户桌面（令牌来自同会话 explorer，天然同桌面站）；不等待进程结束（LibDispatch 在 GUI 线程调用也只 CreateProcess 即返回）；失败回传 GetLastError 供弹框。**v0.0.41 删除**（全部调用点退役，env 块与令牌基建由 `CreateChildAsUser`/`RunCommandAsUserTimeout` 沿用）。
- **登录用户路径的确定性实现（v0.0.6）**：`LoggedFolderPath` 不再仅依赖 SHGetFolderPath 传令牌（实测在提权场景不可靠），改为**主路径**：令牌 SID（`ConvertSidToStringSidW` 缓存）→ `HKLM\...\ProfileList\<SID>\ProfileImagePath` 取用户主目录 → `HKU\<SID>\...\User Shell Folders`（回落 Shell Folders）取各已知文件夹值，经 `ExpandUserEnvStr` 展开；CSIDL_PROFILE 直取 ProfileList；COMMON_* 为机器级仍走 SHGetFolderPath；全部失败才回落令牌/进程口径。`LoggedTempPath`：优先 `HKU\<SID>\Environment` 的 TEMP/TMP（手动展开 %USERPROFILE% 前缀防递归），否则登录用户 `AppData\Local\Temp`。`ExpandUserEnvStr` 的用户变量表新增 TEMP/TMP/USERNAME（此前 %TEMP%/%USERNAME% 会展开成提权管理员的值）。
- `DeviceAppend` 设备档案契约：追加 `<exeDir>\Report\<计算机名>.txt`，格式=框线+■段落名（时间戳）+正文+框线；首写 UTF-8 BOM。
- WM_APP 消息族与 ID 段定义集中在 util.h（`ID_ADV_BASE` 已删除）；`WM_CLOSE` 时有任务进行中（`UiBusy`）弹确认（默认“否”），避免工作线程写入已销毁控件。

**config.c / config.h（配置）**
- `ConfigEnsureDefault` 首次运行在 Config 子目录生成 config.ini（UTF-16 LE BOM，内容与 config/ 模板一致）；已存在则不动；写坏即删除待重试。
- `ConfigLoad` 每次操作前重载，改配置即时生效。`adminPassword` 留空=只启用本地管理员不设密码；`ntpServer` 界面不回写，直接编辑配置切换。

**join.c（系统加域 + 网络体检）**
- 日志路由：`PostLog` 按"活跃日志"（`SetActiveLog`）路由——Init 期未激活必须用 `LogDirect` 直写；网络测试弹窗打开时切活跃日志到弹窗、worker 结果直写弹窗，关闭恢复；测试进行中禁止关闭弹窗（防写入已销毁控件）。
- DomainDevices.txt（`Domain\` 子目录）：加域成功追加设备绑定记录；UTF-8 首写 BOM；`WideCharToMultiByte` 探测与转换必须同用 `wcslen(line)`（不含 \0 口径），否则转换失败且写未初始化内存；改名加域时记新名（改名后重启前查询仍返回旧名）。
- 改名+加域一次完成依赖 `NETSETUP_JOIN_WITH_NEW_NAME`（0x400，mingw 头缺失需手动 #define）；改名经 `SetComputerNameExW` 持久化，**加域失败时自动回滚原计算机名**（重启前再改回原名即取消待生效改名；回滚失败时日志提示手动改回），v0.0.34 起。
- **加域后重启与本地管理员（v0.0.38）**：`RebootSystem` 复用 util 的 `EnableShutdownPrivilege`，倒计时 30 秒（原 10 秒）；「完成后自动重启」**默认不勾选**。启用本地管理员经 `BuiltinAdminName` 解析真实账户名（`NetUserEnum` + `NetUserGetInfo(4)`，取 SID 末段为 500 的账户）——**不能用机器账户 `NAME$` 的 SID 推算**：实测机器账户 SID 末段并非 1001，推得的 `-500` SID `LookupAccountSid` 失败。`DefPolicySet` 检查 `RegSetValueExW` 返回值，失败不计入已执行项；原「先删后写」删的是写错路径下的值，已删除。
- 系统工具打开（v0.0.38）：`services.msc`/`compmgmt.msc` 经 `ShellOpenSys`（System32 绝对路径），`ncpa.cpl`/`firewall.cpl` 经 `control.exe`。
- 网络体检：DiagVpn 按网卡名/描述关键字与 IF_TYPE_PPP 识别 VPN（按网卡实时判定，不保留跨轮状态）；DiagProxy 解析 `host:port` 与 `http=host:port;…` 格式并 TCP 实测连通性（DiagTcpOpen）。

**fix.c（故障修复）**
- hosts 还原事务性：「恢复默认」先在 UI 线程弹出备份清单（首项=默认内容，其余为 `<路径>.WinOpsBackup-时间戳` 备份、显示保存时间）；无论写默认内容还是还原所选备份，都先把当前 hosts 改名备份再写入，写失败把备份移回，避免系统处于"无 hosts"状态。
- hosts 查看编码：剥 UTF-8 BOM 后 `MB_ERR_INVALID_CHARS` 严格校验；非法回落 CP_ACP——且回落后的转换也必须用 CP_ACP（回落后仍按 UTF-8 转换是历史 bug）。
- SCM 服务操作：错误码必须在失败点立即捕获（外层再取会被中间调用覆盖）；`SvcStop` 轮询等真正停止（20 秒），`SvcStart` 等 START_PENDING 约 15 秒；停用是破坏性操作需二次确认；服务介绍存 itemdata 堆拷贝、重载前释放旧项。
- **服务状态与打印队列（v0.0.38）**：`SvcQueryState` 失败时 `SetLastError` 还原错误码（`CloseServiceHandle` 会覆盖）；`SpoolerCleanWorker` 先查 Spooler 是否运行，未运行则不执行 `net stop/start`，删除失败数计入结果，失败时任务状态如实报错。
- **时间同步兜底后恢复时间源（v0.0.38）**：`TimeReadCfg` 读 W32Time 的 Type/NtpServer；直接 `resync` 失败、改用手动 NTP 重试后，把配置恢复为同步前的值（NT5DS → `/syncfromflags:domhier /update`，否则按原 NtpServer），读不到原配置时日志提示手动核对。

**sysmgmt.c（系统管理：启动项/磁盘清理）**
- 启动项禁用机制：kind 0-4 = HKCU Run / HKLM Run / HKLM(Wow64) Run / 用户启动文件夹 / 公共启动文件夹；禁用=移入 `WinOpsDisabled` 子键/子文件夹（不会被执行），kind+100 表示恢复；**HKCU 分支（kind 0）经 `LoggedHKOpen` 直开 `HKU\<登录用户SID>`**（v0.0.9，替代旧的 ImpersonateLoggedUser 模拟——模拟曾是 HKLM 分支误模拟 ACCESS_DENIED 的根源，v0.0.7 收窄、v0.0.9 彻底退役）；坑点：cmd 拷贝上限必须 1024（StrCopy 残留 600 会截断长命令值）、恢复**写回原键成功后才删除禁用副本**（打开/写回失败仍删副本会导致启动项永久丢失）、枚举遇 ERROR_MORE_DATA 跳过该值继续（原先中断整个键的枚举）、恢复时 dis 句柄先置 NULL（|| 短路未赋值时关闭未初始化句柄是 UB）；**禁用副本记录原值类型（`StartupItem.type`，v0.0.38），恢复按原类型写回**（原为 REG_EXPAND_SZ 的命令被降成 REG_SZ 后不再展开、启动项失效；旧版已存成 REG_SZ 且含 `%变量%` 的按 REG_EXPAND_SZ 恢复）；禁用时 `RegSetValueExW` 成功才删原值，失败报“禁用未完成”；操作后自动重扫。
- 启动项禁用项可见性：`StartupEnumItems` 同时枚举 `WinOpsDisabled` 子键值与 `WinOpsDisabled\*.lnk`——禁用项保留在列表中才能被"恢复选中项"再次选中；已禁用项显示为 `名称（已禁用）` 并标红（owner-draw，见 gui 段）；对已禁用项点禁用/对活跃项点恢复会被 Command 拦截提示。
- 自定义清理安全防护 `CleanGuardReject`（v0.0.37 重写，默认拒绝、白名单放行）：`GetFullPathName` 重解析+小写化后，对**字面路径**和**解析 junction/符号链接/8.3 短名后的真实路径**（`GetFinalPathNameByHandle`）各判一次。拒绝——盘根、共享根（`\\主机\共享`）、管理共享根（`\\主机\C$`）、设备命名空间路径；任意盘符下 `Windows`/`Program Files`/`Program Files (x86)`/`ProgramData`/`Users`/`EFI` 及盘根下 `$WINDOWS.~BT`、`$Windows.~WS`、`$SysReset`、`$WinREAgent`、`Windows.old`、`Recovery`、`Boot`、`Config.Msi` **整棵子树**；盘根下 `bootmgr`、`pagefile.sys` 等引导/交换文件；当前用户主目录本身；其他用户/系统账户的主目录（`ProfileList\*\ProfileImagePath`，含子目录）；段为 `$RECYCLE.BIN`/`System Volume Information`、8.3 短名段、尾部点号/空格段。白名单（含子目录）：`Windows` 下的 `Temp`、`Prefetch`、`Logs`、`SoftwareDistribution\Download`、`Minidump`、`LiveKernelReports`、`Downloaded Program Files`；`ProgramData` 下的 `Microsoft\Windows\WER`、`Microsoft\Windows\DeliveryOptimization\Cache`、`USOShared\Logs`；当前登录用户主目录下的路径。通配条目先判通配所在目录，再逐项判匹配到的每一项；通配到的文件同样受 24 小时保护。
- 清理安全策略：24h 内新文件跳过（`CLEAN_SKIP_RECENT_SECONDS`，FILETIME 100ns）；被占用/权限不足静默跳过；REPARSE_POINT 不深入；内置目标含社交应用缓存（微信 Cache/MessageTemp、企业微信、QQ——只清纯缓存不碰聊天记录/用户文件）与 Chrome/Edge 按 profile 通配；路径仅支持一段 `*` 通配（FindFirstFile 对中间段通配不可靠，由 CleanExpandGlob 手动枚举展开）。
- **自定义清理并入（v0.0.6）**：独立按钮与 CustomCleanWorker 删除；`CleanLoadCustom`（读 [cleanup] 节为 name/path 数组）+ `CleanCustomEntryScan`（扫描：先过安全黑名单再计体积，单文件按文件大小、通配走 CleanExpandGlob）+ `CleanCustomEntryRun`（清理：逐条调 CleanCustomPath，复用黑名单/24h/静默跳过语义）分别挂入 DiskScanWorker/DiskCleanWorker；"开始清理"确认弹窗在有自定义条目时显示条数；用户临时目录改用 `LoggedTempPath`（登录用户口径）。
- **空间体检 BitLocker 标注（v0.0.13 自运维报告页移入）**：`BitLockerScanNote` 解析 `manage-bde -status`——卷行（"卷 "/"Volume "）更新/清空当前盘符（无盘符卷行清空防误归属），同卷多行百分比取最大（兼容中文"加密百分比"/英文 "Percentage Encrypted"）；**未加密不输出任何内容**，已加密标注卷与百分比并提示以管理员执行 `manage-bde -off` 解密；命令无输出（退出码异常）= 系统无 BitLocker 组件（家庭版/部分专业版），明确报错不静默。

**newpc.c（新机配置）**
- 登录账户识别（util 层 LoggedUser，**v0.0.9 重写、v0.0.10 真机实证二次修正**）：提权运行时进程令牌属管理员。**定位算法=候选集交集**——①候选集 R：枚举 `HKEY_USERS`（跳过 `_Classes` 后缀与 S-1-5-18/19/20/.DEFAULT），把**带 `<SID>\Volatile Environment\USERNAME` 值**的 hive 记为登录用户候选；**实证关键**：域环境 Win11 的 Volatile Environment **不含 SessionId/SESSIONNAME**（v0.0.9 按会话匹配因此必败回落），且仅被 UAC 部分加载的提权账户 hive 只有 `_Classes`、无 Volatile Environment——"有无 USERNAME"即为可靠的登录判据，无特权、不依赖 explorer；②同会话 explorer 令牌（ProcessIdToSessionId 过滤）取 SID 与 R 求交：**命中→选定并复制令牌**；R 为空→采信令牌；令牌不属于任何候选→放弃该令牌；③explorer 全败时 R 唯一直接采信（单用户场景必然命中），多用户取第一个。explorer 令牌（模拟令牌+主令牌副本）仅供命令执行通道；**HKCU 操作一律 `LoggedHKOpen`/`LoggedHKCreate` 直开 `HKU\<SID>\<子键>`**（ImpersonateLoggedUser/RevertLoggedUser 机制 v0.0.41 已删除）。`LoggedFolderPath`/`LoggedTempPath`（HKU\<SID>+ProfileList）、`RunCommandAsUserTimeout`、`ExpandUserEnvStr` 口径不变。HKU 直访覆盖：文件迁移（User Shell Folders 读写）、HKCU Run/WinOpsDisabled 启动项、环境变量表与 Path 读取、代理（报告/网络体检的 Internet Settings）、Uninstall 导出；explorer 令牌覆盖：浏览器备份/还原、RunCommandAsUser 命令族。
- **WiFi 枚举按登录用户口径（v0.0.6）**：`netsh wlan show profiles` 改经 RunCommandAsUser 执行——提权为管理员账户时可见"仅登录用户可见的个人配置文件"（旧口径只能看到管理员+全机配置，正是"WiFi 备份结果不对"的根因）；自 v0.0.38 起密码查询与导出统一以登录用户身份执行（不再有管理员→用户的二次重试），导出前弹确认。
- **连接默认 WiFi 的 XML 落点（v0.0.7）**：`WinOpsDefaultWifi.xml` 改写入**登录用户 TEMP**（LoggedTempPath，失败兜底 GetTempPathW）——注意 LoggedTempPath 不带尾反斜杠，拼接必须自带 `\`；`netsh wlan add profile user=all` 与 connect 保持管理员执行（写全机配置需要）。
- 备份集中存放：`BkRoot(out, sub)` 统一构造 `工具所在目录\Backup\<sub>\` 并逐级建目录（CreateDirectoryW 一次只建一级），三个备份功能共用，目录名统一 `主机名_年月日_时分秒`（路径已按功能分子目录，不再带功能前缀）——浏览器=`Backup\Browser\`、WiFi=`Backup\WiFi\`、驱动=`Backup\Driver\`；原 `[browser] backupDir` / `[driver] exportDir` 配置键已随此变更移除（旧配置文件里的残留键被读取器忽略，无害）。hosts 原位时间戳备份与启动项 `WinOpsDisabled` 属内部回滚机制，不走 Backup 目录。
- 本地组策略=约定位置的注册表值（`*\Policies` 键；UAC：EnableLUA/ConsentPromptBehaviorAdmin/PromptOnSecureDesktop），直接读写等效组策略编辑器；UAC 一键恢复系统默认提醒级别，PowerShell 一键设推荐值 RemoteSigned。
- where 验证环境变量：刚写入的变量对本进程不可见（进程环境块已固定），直接跑 where.exe 用旧 PATH 误报——按注册表最新值模拟"新开程序"搜索：合并系统+用户变量（用户覆盖）、展开 %引用%、按 PATHEXT 逐目录查找。
- 浏览器备份必须连同 `Local State` 一起复制（含密码解密密钥），按 profile 目录（Default、Profile 1…）枚举；密码仅同一 Windows 用户有效；迁移盘符仅 D/E/F 固定硬盘，User Shell Folders 只替换盘符不改后缀（可逆）；Downloads 无 CSIDL 仅走注册表。
- Path 重复项清理：`PathReadSystem` 只读 HKLM 系统 Path；`PathDedup` 按分号分段遍历，与**已保留段**做忽略大小写比较，首现保留、后续重复丢弃——即删末尾重复、不动开头。UI 线程在应用确认框之后调用它生成重复项清单并弹 YESNO 提醒，确认标志经 `EnvParams` 传入 worker；去重与原追加共用一次 `RegSetValueExW`（有 added 或 dedup 才写回），避免重复广播。追加仍按首现判断跳过。**v0.0.38**：`WhereVerifyWorker` 改为只读，不再去重 Path（`DedupeOnePath` 删除）；`AppendPathEntries` 读取 Path 失败时中止不清空，写回前把原值导出为 `Backup\Path\Path-年月日-时分秒.reg`（UTF-16 LE BOM，REG_SZ 按 `"..."`、REG_EXPAND_SZ 按 `hex(2)` 导出），备份失败或写入失败均如实报错。
- **用户文件夹迁移校验（v0.0.38）**：`MigWorker` 先取六个文件夹当前路径；任一位于 OneDrive 目录内（已知文件夹备份）即终止；迁移前 `MigDirSize` 累计需搬动的数据量，目标盘剩余不足（需留 10% 余量）时不开始；`MigMoveOne` 搬动成功才 `MigWriteShellFolder` 改注册表。
- 浏览器备份还原（v0.0.38）：备份目录缺 `Local State`（密码解密密钥）时跳过 `Login Data*`，不用无法解密的登录数据文件覆盖当前浏览器。
- **驱动导入支持压缩包（v0.0.39；v0.0.41 起整块移入 drvpage.c）**：导入按钮先弹文件选择框（`GetOpenFileNameW`，filter zip/cab）——选中压缩包走 `DrvImportArchiveWorker`（zip 用系统自带 PowerShell `Expand-Archive`、cab 用 `expand.exe -F:*` 解压到 exe 目录 `Temp\DrvImport-时间戳`，先清理旧残留再解压；`DrvCountInf` 确认有驱动包后复用 `DrvInstallFromDir` 安装，用完 `DrvDelTree` 清理临时目录，仅允许删自己 Temp 下的目录、跳过 reparse 点）；取消文件框则回退原目录选择流程。7z/rar 不支持（避免引入 7z.dll 依赖，保持零依赖单 exe）。原目录安装逻辑抽为 `DrvInstallFromDir`（返回 0/1/2 = 成功/无包/安装失败）。

**drvpage.c（驱动管理，v0.0.39 新增）**
- **驱动导出/导入迁入（v0.0.41）**：新机配置页的驱动导出/导入整块（`DrvExportWorker`/`DrvImportWorker`/`DrvImportArchiveWorker`/`DrvInstallFromDir`/`DrvCountInf`/`DrvDelTree`/`DrvPickArchive`）移到本页，工具行加“导出本机驱动”“导入驱动包”两按钮（ID_DRV_BASE+6/+7，避开 LBX_DRV_LIST 的 +5）；备份定位 helper 改为本页私有的 `DrvBkRoot`/`DrvLatestBackupSub`（与 newpc 的 `BkRoot`/`LatestBackupSub` 同逻辑，仅去掉浏览器过滤参数）；case 入口先 `NewPcPage_ActivateLog()` 再 `DrvStartWorker`，日志仍写新机配置页。
- 设备枚举：`SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES)` 逐个 `SetupDiEnumDeviceInfo`；设备名取 FriendlyName、无则 DeviceDesc；异常状态经 `CM_Get_DevNode_Status`（`DN_HAS_PROBLEM` + 问题码，22=已禁用、28=驱动未安装、45=未连接）红字显示；**驱动信息从设备驱动注册表键读**（`SetupDiOpenDevRegKey(DIREG_DRV)` → ProviderName/DriverVersion/InfPath/DriverDate）而非构建兼容驱动列表——后者每设备都要建驱动信息列表，慢一个数量级；`DriverDate` 是 8 字节 FILETIME 二进制；设备实例 ID 经 `SetupDiGetDeviceInstanceIdW` 保存，供“设备属性”拼 rundll32 命令。
- 类别筛选在枚举时按 `SPDRP_CLASS` 匹配；“其他”= 排除法（不在常用类清单中的设备）；换下拉框选项即自动刷新。
- 驱动包枚举：`%WINDIR%\INF\oem*.inf`（oem 前缀即第三方包）逐个 `SetupOpenInfFileW` 读 Version 节的 Provider/DriverVer/ClassGUID（`SetupGetLineTextW`），ClassGUID 经 `SetupDiGetClassDescriptionW` 转类描述；`DriverVer` 格式 "MM/DD/YYYY,ver"，重排为 YYYY-MM-DD（`wcstok` 需三参版本，MSVCRT 要求传入 state 指针）。
- 卸载：pnputil `/export-driver oemXX.inf <备份目录>` 成功才执行 `/delete-driver oemXX.inf /uninstall /force`（备份=卸载前提，`pnputil /export-driver` 需 Win10 1607+）；INF 目录里的 oemXX.inf 一并留底。
- 列表为自绘 ListBox（`DrvPage_DrawItem`），itemData 指向 `DrvItem`（设备与包同构，`isPkg` 区分）；主窗口 `WM_DRAWITEM` 按 `di->CtlID == LBX_DRV_LIST`（util.h 定义，ID_DRV_BASE+5）分发，其余 ListBox 仍走系统管理的启动项自绘。

**pcicon.c（此电脑图标管理，v0.0.33）**
- 名称解析 `PciClsName`：HKCU Classes（第三方）→ HKLM Classes 64/32 位（系统）逐个尝试，键存在即定论（无名按 CLSID 显示）。
- **登录用户口径（v0.0.38）**：提权运行时 HKCU 分支按 `HKEY_USERS\<登录用户SID>` 访问（`LoggedUserSidText`），隐藏/恢复搬运与添加自定义项（`LoggedHKCreate`）都落在登录用户配置单元；位置列显示 HKCU/HKLM。
- 搬运 `PciMoveItem`：打开源键与源子键 → 在目标父键（NameSpace↔NameSpaceDisabled 互换）创建子键 → `RegCopyTreeW` → 删除源；任一步失败关闭句柄并返回，日志报错。

**report.c（运维报告）**
- **启动模式/SecureBoot/TPM（v0.0.39）**：启动模式优先 `GetFirmwareType`（Win8+，`GetProcAddress` 取——`_WIN32_WINNT=0x0601` 下头文件不声明），读不到再看注册表 `PEFirmwareType`（0=BIOS/1=UEFI/2=UEFI CSM）；SecureBoot 读 `SecureBoot\State\UEFISecureBootEnabled`（键不存在=传统 BIOS 或不支持）；TPM 经 PowerShell `root\cimv2\security\microsofttpm` 的 `Win32_Tpm.SpecVersion`（唯一需要 PS 的原因：TPM 无轻量注册表口径，WMI 直连 COM 复杂度不值）。Windows build 号已含在 OsName 的版本串里，不单列。
- 电池健康（v0.0.6 重写）：报告输出到 **`Report\Battery\battery-report.html`**（顺手清理旧版 Report 根下的同名文件）；HTML 为 UTF-16 LE（跳 FF FE BOM 解析）。**旧版不可用的根因**：解析器找到容量键后只跳过**一个**闭合标签，而报告结构是 `键</td><td>数值`——跳完一个标签后停在 `<td>` 上，取数循环立即结束、永远返回失败，于是所有机器一律误报"未检测到电池"；新解析器逐个跳过键后的全部标签与空白直到文本段再取数（容错 `<b>/<span>` 嵌套与 `&nbsp;` 位置）。健康度=实际/设计×100%；**WMI 兜底**：报告生成失败/读取失败/解析不到容量时改查 `root\wmi`（BatteryStaticData.DesignedCapacity 与 BatteryFullChargedCapacity，多电池累加，输出 DESIGN=/FULL= 标记行后解析）；数据来源（报告/WMI）在日志与档案注明；0x422=Power 服务被禁用时自动恢复启动类型并重试一次。
- 安全基线（v0.0.6）：检查项逐条经 `BlBoth`（日志+档案双写）与 `BlBodyRaw`（Defender/补丁原始输出）累积到正文，结论后整段 `DeviceAppend(L"安全基线体检", ...)` 写入设备档案。

**about.c（关于工具 + 自动检测 + 直接下载）**
- 入口 `About_Open(main)`：按钮在主窗口页签栏右端（`IDC_MAIN_ABOUT`=1600），弹窗为自建模态窗口（类 `WinOpsAbout`，禁主窗 + 局部消息循环，风格同 pcicon.c），单例防重开；内容 = 应用图标 + 「当前版本 vX」（`version.h` 三段宏）+「最新版本 vY」两行 + 功能简介 + 两行右侧「下载更新」按钮，右上角 × 关闭（无独立关闭按钮与项目地址行）。
- **打开即自动检测**（无手动触发按钮）：`WM_CREATE` 起 worker 线程经 WinHTTP 同步请求 GitHub API `releases/latest`（UA `WinOpsTool/x.y.z`——GitHub API 必需，超时 10s，HTTPS，动态链接系统 winhttp.dll），从响应体定位 `"tag_name":"vX.Y.Z"` 提取远端版本号（无 JSON 库），与本地版本逐段数字比较。
- 检测结果经 `WM_APP_UPDATE`（`WM_APP+8`）回传并写入「最新版本」行：已是最新 `vX（已是最新）` / 有新版 `vY（可更新）` / 失败 `检测失败：<原因>`；无独立状态行。结果串为 HeapAlloc，接收方释放；弹窗提前关闭时 PostMessage 失败则由发送方自行释放（无泄漏）。
- **下载更新**（v0.0.50 改造）：按钮仅在检测结果为「可更新」时启用，「已是最新」或「检测失败」时禁用。点按钮后 worker 线程 WinHTTP GET `github.com/LuanJian/WinOpsTool/releases/latest/download/WinOpsTool.exe`（开启重定向策略跟随 GitHub 跳转，超时 30s），校验响应首字节为 `MZ`（非 exe 报「发布包可能未上传 exe」），下载到程序目录临时文件后**自动换名替换**：当前 exe 改名 `WinOpsTool-old.exe`、新文件落位正式名（任一步失败自动回滚原程序），下一启动由 `About_CleanupOldExe()` 清理备份；`WM_APP_DOWNLOAD`（`WM_APP+9`）回传：成功弹「更新完成」提示重启生效（**不打开文件夹**），失败弹原因并删除残留临时文件。按钮期间显示「下载中…」并禁用。

**softmgr.c（软件管理）**
- 依赖 winget 的操作统一经 `SmEnsureWinget` 前置：未装则弹窗确认后补装（先 VCLibs、再 aka.ms/getwinget 侧载；v0.0.38 起需用户确认，取消则中止），成功后继续原操作；**探测（winget --version）与补装（v0.0.7）均以登录用户身份执行**——winget 别名在用户 PATH 的 WindowsApps 下，提权管理员环境未必可见，且探测口径必须与执行口径一致；补装 PowerShell 中的下载目录为 C 侧 LoggedTempPath 拼入的单引号字面量（PS 内字符串一律单引号，路径含空格安全）。
- **winget 以登录用户执行（v0.0.7）**：`list` 经 `RunCommandAsUserTimeout`——已装清单包含登录用户的 per-user 软件；winget 别名在用户 PATH 的 WindowsApps 下，提权管理员环境未必可见，探测（winget --version）与执行口径一致。
- winget 表格解析：列起点=仅含 '-' 与空格的分隔行中每段 '-' 起点（避免名称含空格拆断）；分隔线连片时退化为按表头单词起点分列。
- 导出软件列表不用 `winget list`（管道列宽 120 会截断，官方已知问题）——改 HKLM 64/32 位+HKCU 三处 Uninstall 键按 DisplayName 去重合并；HKCU 一支经 `LoggedHKOpen` 直开登录用户 `HKU\<SID>\...\Uninstall`（v0.0.9）。
- Appx 查询（v0.0.6）：`Get-AppxPackage` 经 `RunCommandAsUserTimeout` **以登录用户身份执行**——旧口径在"普通用户登录+管理员凭据提权"时查询的是管理员账户的应用（正是"查询结果不准确"的根因），且 Appx 是每用户应用。
- **Appx 卸载（v0.0.28 配置驱动）**：IDC_SM_APPX_QUERY 点击时主线程读 config.ini `[appx] apps`（`IniGetStr`，英文/中文逗号分隔、支持通配符，最多 100 项）→ 确认弹窗逐项列出 → AppxUninstallWorker 逐项以登录用户身份执行 `Get-AppxPackage -Name 'X' | Remove-AppxPackage`（按应用名而非 PackageFullName，通配符交 PS 展开；单引号注入防护=剔除 `'`）；输出 `APPX_NONE`（未安装跳过）/`APPX_OK`/`APPX_ERR` 三态判定，卸载完调 AppxQueryWorker 刷新列表。

## 六、技术要点

- **零依赖小体积**：纯 C + Win32，`-Os -s -static`，约 259KB
- **UI 不卡顿**：所有耗时操作（ping/加域/netsh/安装）在工作线程执行，经 `WM_APP+n` 消息回传日志/进度/结果
- **固定窗口 + 统一网格**：窗口锁定 1040×724（禁用边框拖拽与最大化按钮），布局按 96dpi 逻辑值统一缩放，每行控件横向等距排列、整页日志区，控件不随窗口变形而错位
- **运维报告独立页**：电池健康由系统维护迁入；系统管理页退化为单页（启动项/磁盘清理），不再使用 `TabCtrl` 子页签机制
- **新机配置单页平铺**：重装后标准化操作集中一页，四个分组单列纵排（基础备份[浏览器+WiFi 同行] / 策略调整[UAC 一键+执行策略+推荐组策略] / 文件迁移 / 环境变量），底部整行日志区；环境变量三按钮（配置变量/验证变量/查看变量）全部配置驱动或委托系统界面，不在页内重复实现变量编辑功能
- **日志统一样式**：离散事件一律 `[HH:MM:SS] 内容`（PostLog）；小节标题 `—— 标题 ——`；状态前缀 `√ 成功 / × 失败 / ● 提示`；命令输出块以 `> 命令行` 引入后原样转储；模块标签（如 [浏览器]）保留。**启动期日志必须用 `LogDirect(hLog, ...)` 直写本页日志框**——页面初始化阶段各页 Init 依次覆盖"全局活跃日志页"，此时经 PostLog 排队的消息（如浏览器安装状态）会错路由到最后初始化的页面（运维报告）；运行期操作仍走 PostLog（操作前已 SetActiveLog）
- **统一视觉主题**：白色内容区 + 深色终端风格日志框 + 粗体分组标题，页签项等宽排列；**界面只保留字段标签与操作结果类状态（加域状态/报告路径），说明性小字一律不放**——提示写进 config.ini 注释，执行状态与检测结果输出到日志区（如浏览器"未检测到安装"在切换浏览器与启动时写入日志）
- **中文处理**：源码 UTF-8 + 全宽字符 API；子进程输出**三层解码**——① 带 UTF-16 LE/BE BOM 的（新版 Win11 的 `netsh wlan show profiles` 等）直接按 wchar 解析；② 无 BOM 的先按 UTF-8 **严格校验**（`MB_ERR_INVALID_CHARS`，winget / PowerShell 输出多为 UTF-8）；③ 非法 UTF-8 才回落 OEM 代码页（936）。所有 PowerShell 调用统一前置 `[Console]::OutputEncoding=[Text.Encoding]::UTF8`，锁定输出编码不随控制台/PS 版本漂移；hosts 查看支持 UTF-8（含剥 BOM）与 ANSI/GBK 两种保存格式；ini 以 UTF-16 LE 分发；报告/设备日志以 UTF-8 BOM 输出。**PowerShell 脚本内的字符串一律用单引号**——外层命令行已用 `"..."` 包裹，内层双引号会截断命令行
- **改名加域合一**：`SetComputerNameEx` + `NetJoinDomain(NETSETUP_JOIN_WITH_NEW_NAME)`，一次重启同时生效
- **DNS 一键配置**：`GetAdaptersAddresses` 自动挑出当前联网网卡（Up + 有 IPv4，优先带默认网关），仅对该网卡执行 `netsh` 设置主/备 DNS，不改 IP 与其他网卡
- **IP 设置交给系统**：界面提供"网络连接"入口（`control.exe ncpa.cpl`，v0.0.31 前为网络和共享中心），避免重复实现系统已有的功能
- **Path 安全追加**：按分号拆分比对去重后追加，保持 `REG_EXPAND_SZ` 类型，广播 `WM_SETTINGCHANGE`；**v0.0.38：改 Path 前先把原值备份为 `.reg`，读取失败中止不清空；“验证变量”只读不改 Path**
- **子进程安全（v0.0.38）**：命令行首段裸程序名一律解析为绝对路径、工作目录设为 System32（防同目录同名程序劫持）；超时用 Job Object 整树结束；管道 DACL 限定 SYSTEM+Administrators；系统工具（.msc/.cpl/记事本）一律从 System32 绝对路径启动
- **where 验证模拟**：读注册表合并系统+用户环境变量并展开 `%引用%`，模拟新开程序的 PATH 搜索——刚写入的变量立即可验证，规避本进程旧环境块的误报
- **可逆的启动项禁用**：注册表移入 `WinOpsDisabled` 子键 / 文件移入子文件夹，随时恢复
- **DPI 适配**：全部控件坐标经 96dpi 逻辑值缩放，高分屏清晰；下拉框与输入框统一 24 逻辑高（`GuiCombo` 内部另加 200 逻辑像素的列表区，收起态与输入框齐高、展开仍可显示多条）
- **输入框/下拉框文本居中**：输入框统一 `ES_CENTER`；下拉框 Win32 无居中样式，`GuiCombo` 改为 `CBS_OWNERDRAWFIXED|CBS_HASSTRINGS` 自绘——`GuiComboMeasure`（行高跟全局字体）+ `GuiComboDraw`（水平+垂直居中，选中项高亮蓝、禁用置灰），宿主窗口过程（PanelProc/LibProc）转发 `WM_MEASUREITEM`/`WM_DRAWITEM` 即可，全项目下拉框一处封装全局生效
- **单实例运行（v0.0.36）**：`main.c` 以 `Local\` 会话级命名互斥体判定重复启动；第二实例用 `FindWindowW(MAIN_CLASS)` 找到已有窗口，`AllowSetForegroundWindow` 授予前台权限后 `PostMessage(WM_APP_ACTIVATE)`，由已有实例自行 `ShowWindow(SW_RESTORE)` + `SetForegroundWindow`（失败则 `AttachThreadInput` 借前台线程输入队列置前）；互斥体已存在但 5 秒内找不到窗口时照常启动，避免被同名对象占位

## 七、安全说明与已知限制

1. **ini 中的域账号密码仅为 Base64 编码存储（非加密，等同明文）**——部署时请自行评估：不建议把填了真实凭据的 config.ini 提交进版本库或对外分发；运行数据（`Backup\`、`Report\`、`dist\Config\config.ini`）已列入 `.gitignore`，含浏览器密码库/主机名/资产信息，勿上传
2. **命令拼接注入防护（v0.0.42）**：外部来源值（WiFi SSID、config/GUI 输入的 NTP/DNS）拼入 cmd.exe 命令行前经 `CmdSafeStr` 校验（拒绝 `& \| <> " ^ % !` 与控制字符），不安全值拒绝执行并在日志说明；其余命令行变量来自工具自身生成路径或系统 API 枚举（oemXX.inf 等格式受限）
3. **浏览器密码还原仅在同一 Windows 用户账户下有效**（Chrome/Edge 的 DPAPI + 应用绑定加密）；跨机器迁移密码请用浏览器自带导出或账号同步。收藏夹（Bookmarks）不受此限制
4. **域组策略（域 GPO）不可由本工具修改**——"组策略快捷开关"操作的是本地策略；域策略下发后本工具的本地设置可能被域策略覆盖（属预期行为）
5. 破坏性操作（加域/退域/网络栈重置/卸载/还原浏览器数据/整体覆盖 Path）均有二次确认；v0.0.38 新增：**导出 WiFi 密码**、**未装 winget 时自动补装**、**任务进行中关闭主窗口**
6. WiFi 导出的 XML 含**明文密码**，用后建议删除
7. **在线下载**：未装 winget 时可从 aka.ms（Microsoft 官方短链）下载 VCLibs 与 App Installer 侧载，无哈希校验（依赖 HTTPS 与微软官方源），介意者可离线安装 winget 后使用
8. **界面不再有灰色小字说明**——所有提示都写在 `config.ini` 的注释里；改配置时对照注释即可理解每个键的作用

---

## 八、许可证

本项目基于 [MIT License](LICENSE) 发布：**免费使用，允许商用、修改与再分发**，仅需在软件副本中保留版权与许可声明。

- 版本历史见 [CHANGELOG.md](CHANGELOG.md)
- 源码不含注释，设计与实现要点见上文「五·A 源码实现说明」，版本演进见 [CHANGELOG.md](CHANGELOG.md)

> 本工具面向企业 IT 运维场景设计，涉及加域、注册表、服务与驱动等系统级操作，请在测试环境验证后再投入生产使用。


