#ifndef UTIL_H
#define UTIL_H

#include <windows.h>
#include "version.h"

#define APP_TITLE        L"WinOpsTool 桌面运维工具"
#define APP_TITLE_MAIN   APP_TITLE L" v" APP_VER_STR
#define CONFIG_FILE_NAME L"config.ini"

#define WM_APP_LOG     (WM_APP + 1)
#define WM_APP_LOG_RAW (WM_APP + 2)
#define WM_APP_DONE    (WM_APP + 4)
#define WM_APP_PKGLIST (WM_APP + 5)
#define WM_APP_ACTIVATE  (WM_APP + 7)   /* 单实例：唤醒已运行实例（从最小化恢复并置前） */
#define WM_APP_UPDATE    (WM_APP + 8)   /* 检查更新结果回传关于弹窗（wp=0 最新/1 新版/2 失败，lp=HeapAlloc 串） */

#define ID_DOMAIN_BASE 200
#define ID_TOOL_BASE   500
#define ID_SYSM_BASE   600
#define ID_FIX_BASE    800
#define ID_SMB_BASE    900
#define ID_NEWPC_BASE     1000
#define ID_SOFTMGMT_BASE  1200
#define ID_DRV_BASE       1400

#define PAGE_COUNT 7

/* 驱动管理页列表控件 ID（main.c 分发自绘消息用，须与 drvpage.c 的枚举一致） */
#define LBX_DRV_LIST (ID_DRV_BASE + 5)

void SetMainHwnd(HWND h);
HWND GetMainHwnd(void);
void SetActiveLog(HWND hLog);
HWND ActiveLog(void);
BOOL UiBusy(void);
void UiSetBusy(BOOL busy);

void   StrCopy(WCHAR* dst, size_t cap, const WCHAR* src);
void   StrCat (WCHAR* dst, size_t cap, const WCHAR* src);
void   StrFmt (WCHAR* dst, size_t cap, const WCHAR* fmt, ...);
BOOL   StrEmpty(const WCHAR* s);

void GetExeDir(WCHAR* buf, size_t cap);
void GetExeSubDir(WCHAR* buf, size_t cap, const WCHAR* sub);
void GetConfigPath(WCHAR* buf, size_t cap);
void MigrateLegacyDataFiles(void);
BOOL IsAdmin(void);

HANDLE LoggedUserToken(void);
void   LoggedUserName(WCHAR* buf, size_t cap);
BOOL   LoggedFolderPath(int csidl, WCHAR* buf, size_t cap);
BOOL   LoggedUserSidText(WCHAR* buf, size_t cap);
BOOL   LoggedHKOpen(const WCHAR* sub, REGSAM sam, HKEY* phk);
BOOL   LoggedHKCreate(const WCHAR* sub, HKEY* phk);
BOOL   LoggedTempPath(WCHAR* buf, size_t cap);
void   ExpandUserEnvStr(const WCHAR* src, WCHAR* dst, size_t cap);
BOOL EnableShutdownPrivilege(void);
BOOL PickFolderT(HWND owner, const WCHAR* title, WCHAR* buf, size_t cap);
BOOL PickFolderTAt(HWND owner, const WCHAR* title, const WCHAR* initDir, WCHAR* buf, size_t cap);
void SysErrText(DWORD err, WCHAR* buf, size_t cap);
BOOL SysDirFile(const WCHAR* name, WCHAR* out, size_t cap);
HINSTANCE ShellOpenSys(HWND owner, const WCHAR* sysFile, const WCHAR* params);
BOOL ComboSelText(HWND cmb, WCHAR* buf, size_t cap);
void PsQuote(const WCHAR* in, WCHAR* out, size_t cap);
BOOL  CmdSafeStr(const WCHAR* v);   /* 命令行参数校验：拒绝 cmd 元字符，防拼接注入 */

BOOL DeviceAppend(const WCHAR* title, const WCHAR* body, WCHAR* pathOut, size_t pathCap);

BOOL DiagTcpOpen(const WCHAR* host, unsigned port, int timeoutMs);

int  IniGetInt(const WCHAR* sec, const WCHAR* key, int def);
void IniGetStr(const WCHAR* sec, const WCHAR* key, const WCHAR* def, WCHAR* buf, size_t cap);
void PwDecode(const WCHAR* stored, WCHAR* out, size_t cap);

DWORD RunCommandTimeout(const WCHAR* cmdline, DWORD timeoutMs, WCHAR** output);
DWORD RunCommandAsUserTimeout(const WCHAR* cmdline, DWORD timeoutMs, WCHAR** output);
#define RunCommand(cmdline, output) RunCommandTimeout((cmdline), 120000, (output))
#define RunCommandAsUser(cmdline, output) RunCommandAsUserTimeout((cmdline), 120000, (output))
void  RunCmdLog(const WCHAR* cmd);
void  RunCmdLogAsUser(const WCHAR* cmd);
void  RunPsLogAsUser(const WCHAR* ps);

void AppendLogText(HWND hLog, const WCHAR* text);
void LogDirect(HWND hLog, const WCHAR* fmt, ...);

typedef void (*WorkerFn)(void* param);
BOOL RunWorker(WorkerFn fn, void* param);

void PostLog(const WCHAR* fmt, ...);
void PostLogRaw(const WCHAR* text);
void PostDone(BOOL ok, const WCHAR* summary);

#endif
