#ifndef PAGES_H
#define PAGES_H

#include <windows.h>

void JoinPage_Init(HWND panel);
void JoinPage_Layout(int w, int h);
void JoinPage_Command(int id, int code);
void JoinPage_ActivateLog(void);

void FixPage_Init(HWND panel);
void FixPage_Layout(int w, int h);
void FixPage_Command(int id, int code);
void FixPage_ActivateLog(void);
void PcIcon_Open(HWND main);

void SysMgmtPage_Init(HWND panel);
void SysMgmtPage_Layout(int w, int h);
void SysMgmtPage_Command(int id, int code);
void SysMgmtPage_DrawItem(const DRAWITEMSTRUCT* di);

void ReportPage_Init(HWND panel);
void ReportPage_Layout(int w, int h);
void ReportPage_Command(int id, int code);
void About_Open(HWND main);
void About_CleanupOldExe(void);

void DrvPage_Init(HWND panel);
void DrvPage_Layout(int w, int h);
void DrvPage_Command(int id, int code);
void DrvPage_DrawItem(const DRAWITEMSTRUCT* di);

void NewPcPage_Init(HWND panel);
void NewPcPage_Layout(int w, int h);
void NewPcPage_Command(int id, int code);
void NewPcPage_ActivateLog(void);

void SoftMgrPage_Init(HWND panel);
void SoftMgrPage_Layout(int w, int h);
void SoftMgrPage_Command(int id, int code);
struct PkgListMsg;
void SoftMgrPage_OnPkgList(struct PkgListMsg* m);


#endif
