#ifndef CONFIG_H
#define CONFIG_H

#include <windows.h>

typedef struct {
    WCHAR domain[256];
    WCHAR ou[512];
    WCHAR adminUser[256];
    WCHAR adminPass[256];
    WCHAR adminPassword[256];
    WCHAR dns1[64];
    WCHAR dns2[64];
    WCHAR extPing[64];
    WCHAR corpDomain[256];
    WCHAR portTargets[1024];
    WCHAR reportDir[MAX_PATH];
    WCHAR smbHost[256];
    WCHAR fixNtpServer[200];
    WCHAR fixNtpList[1024];
    WCHAR wifiSsid[64];
    WCHAR wifiPass[128];
} AppConfig;

void ConfigLoad(AppConfig* c);

BOOL ConfigEnsureDefault(void);

#endif
