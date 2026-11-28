/*
 * pnou_agent.h - the dev agent protocol (DOC-66 section 4), between pnou_agent.prx (G) and
 * pnou-agentd (D). The header, PING, BYE and LOG are those of DOC-10 (pnou_proto.h).
 *
 * All fields are little-endian, with natural alignment (WIRE-10, WIRE-11). Each reply payload
 * starts with s32 ret. A negative ret is a PSP error code.
 */
#ifndef PNOU_AGENT_H
#define PNOU_AGENT_H

#include "pnou_proto.h"

#define PNOU_AGENT_PID        0x01CA      /* AGT-02, Q-01 */
#define PNOU_AGENT_VERSION    1
#define PNOU_AGENT_PATH_MAX   256         /* AGT-12: with the NUL */
#define PNOU_AGENT_NAME_MAX   32
#define PNOU_AGENT_BASE_PORT  10100       /* AGT-51 */
#define PNOU_AGENT_RUNNER     "ms0:/PSP/GAME/PNOURUN/EBOOT.PBP"  /* AGT-40 */
#define PNOU_AGENT_SELF       "ms0:/seplugins/psp-nou/pnou_agent.prx"  /* AGT-08, tools/agent_install.py */
#define PNOU_AGENT_UPDATE_SRC "host0:/psp/pnou_agent.prx"
#define PNOU_AGENT_SIZE_MAX   (256 * 1024)

enum pnou_agent_type {
	PNOU_A_HELLO     = 0x40,
	PNOU_IO_OPEN     = 0x41,
	PNOU_IO_CLOSE    = 0x42,
	PNOU_IO_READ     = 0x43,
	PNOU_IO_WRITE    = 0x44,
	PNOU_IO_LSEEK    = 0x45,
	PNOU_IO_DOPEN    = 0x46,
	PNOU_IO_DREAD    = 0x47,
	PNOU_IO_DCLOSE   = 0x48,
	PNOU_IO_GETSTAT  = 0x49,
	PNOU_IO_REMOVE   = 0x4A,
	PNOU_IO_MKDIR    = 0x4B,
	PNOU_IO_RMDIR    = 0x4C,
	PNOU_IO_RENAME   = 0x4D,
	PNOU_CHAN_DATA   = 0x50,
	PNOU_CHAN_CREDIT = 0x51,
	PNOU_MOD_LDSTART = 0x58,
	PNOU_MOD_STUN    = 0x59,
	PNOU_MOD_LIST    = 0x5A,
	PNOU_A_RESET     = 0x5B,
	PNOU_EXC         = 0x5C,
	PNOU_A_UPDATE    = 0x5D,   /* dev: copy host0:/psp/pnou_agent.prx over the own file (AGT-08) */
	PNOU_A_DIAG      = 0x5E,   /* dev: state text, answered by the rx thread (AGT-09) */
	PNOU_A_NATIVE    = 0x5F,   /* dev: give USB to B-k NATIVE mode for one test run (AGT-60) */
};

/* PSP error codes (DOC-66 section 4). I/O errors are 0x80010000 | PSP errno. */
#define PNOU_SCE_ERRNO(e)     ((int32_t)(0x80010000u | (uint32_t)(e)))
#define PNOU_A_EIO            PNOU_SCE_ERRNO(5)           /* AGT-11, AGT-21 */
#define PNOU_A_ENOTSUP        PNOU_SCE_ERRNO(PNOU_EOPNOTSUPP)  /* AGT-20 */
#define PNOU_A_TIMEOUT        ((int32_t)0x800201A8u)      /* SCE_KERNEL_ERROR_WAIT_TIMEOUT, AGT-33 */
#define PNOU_A_EBUSY          PNOU_SCE_ERRNO(16)          /* AGT-32: a command runs */
#define PNOU_A_NOMOD          ((int32_t)0x8002012Eu)      /* SCE_KERNEL_ERROR_UNKNOWN_MODULE */

/* PSP (newlib) errno numbers that differ from Linux (AGT-13). */
#define PNOU_PSP_ENOTEMPTY    90
#define PNOU_PSP_ENAMETOOLONG 91

/* A_HELLO flags */
#define PNOU_A_HELLO_F_GAME   0x0001      /* G runs in a game, not in the XMB (AGT-43) */

typedef struct pnou_agent_hello {
	uint16_t min_version;
	uint16_t max_version;
	uint32_t max_payload;   /* largest payload that G can receive */
	uint32_t firmware;      /* sceKernelDevkitVersion */
	uint32_t flags;         /* PNOU_A_HELLO_F_* and the PNOU_HELLO_F_CTL_* bits of A_RESET */
	uint32_t chan_window;   /* start credit of each channel (AGT-52) */
	uint32_t reserved;
} pnou_agent_hello;

typedef struct pnou_agent_hello_reply {
	int32_t  ret;
	uint32_t max_payload;   /* largest payload that D can receive */
	uint32_t chan_window;
	uint32_t reserved;
} pnou_agent_hello_reply;

/* IO_OPEN request: then the path, NUL-terminated. */
typedef struct pnou_io_open {
	uint32_t flags;         /* PSP_O_* */
	uint32_t mode;
} pnou_io_open;

/* IO_CLOSE, IO_DREAD, IO_DCLOSE request. */
typedef struct pnou_io_handle {
	uint32_t handle;
} pnou_io_handle;

/* IO_READ request. The reply is ret = count, then count bytes. */
typedef struct pnou_io_read {
	uint32_t handle;
	uint32_t len;
} pnou_io_read;

/* IO_WRITE request: then the data. */
typedef struct pnou_io_write {
	uint32_t handle;
} pnou_io_write;

typedef struct pnou_io_lseek {
	uint32_t handle;
	uint32_t whence;        /* PSP_SEEK_SET 0, CUR 1, END 2 */
	int64_t  offset;
} pnou_io_lseek;

typedef struct pnou_io_lseek_reply {
	int32_t  ret;
	uint32_t pad;
	int64_t  position;
} pnou_io_lseek_reply;

/* IO_MKDIR request: then the path, NUL-terminated. */
typedef struct pnou_io_mkdir {
	uint32_t mode;
} pnou_io_mkdir;

/* ScePspDateTime */
typedef struct pnou_agent_time {
	uint16_t year, month, day, hour, minute, second;
	uint32_t microsecond;
} pnou_agent_time;

/* SceIoStat, the same layout (88 bytes). */
typedef struct pnou_agent_stat {
	int32_t  mode;          /* FIO_S_IF* | permission bits */
	uint32_t attr;          /* FIO_SO_IF* */
	int64_t  size;
	pnou_agent_time ctime, atime, mtime;
	uint32_t priv[6];
} pnou_agent_stat;

/* IO_GETSTAT reply, and IO_DREAD reply (then the name, NUL-terminated). */
typedef struct pnou_io_stat_reply {
	int32_t  ret;
	uint32_t pad;
	pnou_agent_stat stat;
} pnou_io_stat_reply;

/* PSP stat mode and attribute bits (pspiofilemgr_stat.h). */
#define PNOU_FIO_S_IFDIR      0x1000
#define PNOU_FIO_S_IFREG      0x2000
#define PNOU_FIO_SO_IFDIR     0x0010
#define PNOU_FIO_SO_IFREG     0x0020

typedef struct pnou_chan_hdr {
	uint32_t channel;
} pnou_chan_hdr;

typedef struct pnou_chan_credit {
	uint32_t channel;
	uint32_t bytes;
} pnou_chan_credit;

/* MOD_LDSTART request: then arglen bytes of start arguments (path NUL arg NUL ..., as PSPLINK). */
typedef struct pnou_mod_ldstart {
	char     path[PNOU_AGENT_PATH_MAX];
	uint32_t arglen;
	uint32_t reserved;
} pnou_mod_ldstart;

typedef struct pnou_mod_stun {
	uint32_t uid;           /* 0: select by name */
	char     name[PNOU_AGENT_NAME_MAX];
} pnou_mod_stun;

/* A_NATIVE (AGT-60): G closes its USB, loads and starts the modules from the storage in order, waits
 * for the finish file or the time limit, stops and unloads them in the reverse order, then opens its
 * USB again. It writes a result text next to the finish file: "__native.txt". */
#define PNOU_NATIVE_MODS     4
#define PNOU_NATIVE_PATH_MAX 128
#define PNOU_NATIVE_ARGS_MAX 96
typedef struct pnou_native_mod {
	char path[PNOU_NATIVE_PATH_MAX];
	char args[PNOU_NATIVE_ARGS_MAX];  /* space-separated, as ldstart */
} pnou_native_mod;

typedef struct pnou_native_req {
	uint32_t timeout_ms;
	uint32_t count;
	char     finish[PNOU_NATIVE_PATH_MAX];
	pnou_native_mod mods[PNOU_NATIVE_MODS];
} pnou_native_req;

/* MOD_LDSTART and MOD_STUN reply. */
typedef struct pnou_mod_reply {
	int32_t  ret;           /* LDSTART: the UID or the load error. STUN: the unload result. */
	int32_t  status;        /* the module_start or module_stop result */
	int32_t  start_ret;     /* the sceKernelStartModule or sceKernelStopModule result */
	uint32_t reserved;
} pnou_mod_reply;

/* MOD_LIST reply: ret = count, then count entries. */
typedef struct pnou_mod_entry {
	uint32_t uid;
	char     name[PNOU_AGENT_NAME_MAX];
} pnou_mod_entry;

PNOU_STATIC_ASSERT(sizeof(pnou_agent_hello) == 24, "pnou_agent_hello");
PNOU_STATIC_ASSERT(sizeof(pnou_agent_hello_reply) == 16, "pnou_agent_hello_reply");
PNOU_STATIC_ASSERT(sizeof(pnou_io_lseek) == 16, "pnou_io_lseek");
PNOU_STATIC_ASSERT(sizeof(pnou_agent_stat) == 88, "pnou_agent_stat");
PNOU_STATIC_ASSERT(sizeof(pnou_io_stat_reply) == 96, "pnou_io_stat_reply");
PNOU_STATIC_ASSERT(sizeof(pnou_mod_ldstart) == 264, "pnou_mod_ldstart");
PNOU_STATIC_ASSERT(sizeof(pnou_mod_entry) == 36, "pnou_mod_entry");
PNOU_STATIC_ASSERT(sizeof(pnou_mod_reply) == 16, "pnou_mod_reply");
PNOU_STATIC_ASSERT(sizeof(pnou_native_req) == 8 + 128 + 4 * 224, "pnou_native_req");

#endif
