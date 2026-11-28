/* Host simulation: module records (psploadcore.h). sim_modules.c keeps them. */
#pragma once
#include "psp_sim.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SceModule {
	struct SceModule *next;
	u16 attribute;
	u8 version[2];
	char modname[27];
	char terminal;
	u16 unknown1;
	u16 unknown2;
	SceUID modid;
} SceModule;

SceModule *sceKernelFindModuleByName(const char *modname);
SceModule *sceKernelFindModuleByUID(SceUID modid);

#ifdef __cplusplus
}
#endif
