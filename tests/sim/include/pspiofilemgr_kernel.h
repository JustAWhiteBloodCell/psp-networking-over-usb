/* Host simulation: the I/O driver API (pspiofilemgr_kernel.h). psp_sim.c gives host0: to an added
 * "host" driver (the dev agent, DOC-66 section 5). */
#pragma once
#include "psp_sim.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int SceMode;
typedef int64_t SceOff;

typedef struct ScePspDateTime {
	unsigned short year, month, day, hour, minute, second;
	unsigned int microsecond;
} ScePspDateTime;

typedef struct SceIoStat {
	SceMode st_mode;
	unsigned int st_attr;
	SceOff st_size;
	ScePspDateTime sce_st_ctime;
	ScePspDateTime sce_st_atime;
	ScePspDateTime sce_st_mtime;
	unsigned int st_private[6];
} SceIoStat;

typedef struct SceIoDirent {
	SceIoStat d_stat;
	char d_name[256];
	void *d_private;
	int dummy;
} SceIoDirent;

#define FIO_S_IFMT   0xF000
#define FIO_S_IFDIR  0x1000
#define FIO_S_IFREG  0x2000

struct PspIoDrv;
typedef struct PspIoDrvArg {
	struct PspIoDrv *drv;
	void *arg;
} PspIoDrvArg;

typedef struct PspIoDrvFileArg {
	u32 flags;
	u32 fs_num;
	PspIoDrvArg *drv;
	u32 dev_attr;
	void *arg;
} PspIoDrvFileArg;

typedef struct PspIoDrvFuncs {
	int (*IoInit)(PspIoDrvArg *arg);
	int (*IoExit)(PspIoDrvArg *arg);
	int (*IoOpen)(PspIoDrvFileArg *arg, char *file, int flags, SceMode mode);
	int (*IoClose)(PspIoDrvFileArg *arg);
	int (*IoRead)(PspIoDrvFileArg *arg, char *data, int len);
	int (*IoWrite)(PspIoDrvFileArg *arg, const char *data, int len);
	SceOff (*IoLseek)(PspIoDrvFileArg *arg, SceOff ofs, int whence);
	int (*IoIoctl)(PspIoDrvFileArg *arg, unsigned int cmd, void *indata, int inlen, void *outdata, int outlen);
	int (*IoRemove)(PspIoDrvFileArg *arg, const char *name);
	int (*IoMkdir)(PspIoDrvFileArg *arg, const char *name, SceMode mode);
	int (*IoRmdir)(PspIoDrvFileArg *arg, const char *name);
	int (*IoDopen)(PspIoDrvFileArg *arg, const char *dirname);
	int (*IoDclose)(PspIoDrvFileArg *arg);
	int (*IoDread)(PspIoDrvFileArg *arg, SceIoDirent *dir);
	int (*IoGetstat)(PspIoDrvFileArg *arg, const char *file, SceIoStat *stat);
	int (*IoChstat)(PspIoDrvFileArg *arg, const char *file, SceIoStat *stat, int bits);
	int (*IoRename)(PspIoDrvFileArg *arg, const char *oldname, const char *newname);
	int (*IoChdir)(PspIoDrvFileArg *arg, const char *dir);
	int (*IoMount)(PspIoDrvFileArg *arg);
	int (*IoUmount)(PspIoDrvFileArg *arg);
	int (*IoDevctl)(PspIoDrvFileArg *arg, const char *devname, unsigned int cmd, void *indata, int inlen, void *outdata, int outlen);
	int (*IoUnk21)(PspIoDrvFileArg *arg);
} PspIoDrvFuncs;

typedef struct PspIoDrv {
	const char *name;
	u32 dev_type;
	u32 unk2;
	const char *name2;
	PspIoDrvFuncs *funcs;
} PspIoDrv;

int sceIoAddDrv(PspIoDrv *drv);
int sceIoDelDrv(const char *drv_name);

/* With an added "host" driver, these go to it for "host0:" paths. */
SceOff sceIoLseek(SceUID fd, SceOff offset, int whence);
SceUID sceIoDopen(const char *dirname);
int sceIoDread(SceUID fd, SceIoDirent *dir);
int sceIoDclose(SceUID fd);
int sceIoGetstat(const char *file, SceIoStat *stat);
int sceIoRemove(const char *file);
int sceIoMkdir(const char *dir, SceMode mode);
int sceIoRmdir(const char *path);
int sceIoRename(const char *oldname, const char *newname);

#ifdef __cplusplus
}
#endif
