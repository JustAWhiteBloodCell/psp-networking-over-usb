/* Host simulation: the sceNetApctl calls the test modules use, as in PSPSDK pspnet_apctl.h. */
#pragma once
#include "psp_sim.h"
#define PSP_NET_APCTL_INFO_IP 8
#define PSP_NET_APCTL_INFO_SECURITY_TYPE 4
union SceNetApctlInfo {
	char name[64];
	unsigned char bssid[6];
	char ssid[32];
	unsigned int ssidLength;
	unsigned int securityType;
	char ip[16];
	char proxyUrl[128];
};
typedef void (*sceNetApctlHandler)(int oldState, int newState, int event, int error, void *pArg);
int sceNetApctlInit(int stackSize, int initPriority);
int sceNetApctlTerm(void);
int sceNetApctlGetInfo(int code, union SceNetApctlInfo *pInfo);
int sceNetApctlAddHandler(sceNetApctlHandler handler, void *pArg);
int sceNetApctlDelHandler(int handlerId);
int sceNetApctlConnect(int connIndex);
int sceNetApctlDisconnect(void);
int sceNetApctlGetState(int *pState);
