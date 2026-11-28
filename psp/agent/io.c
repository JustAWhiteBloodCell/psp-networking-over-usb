/*
 * The host0: I/O driver of the dev agent (DOC-66 section 5). Each driver function sends one IO
 * request to D and waits for the reply (agent_call). The functions run in the caller's thread,
 * never in the rx thread (AGT-25).
 */
#include <pspkernel.h>
#include <pspiofilemgr_kernel.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "agent.h"

static SceUID g_ioLock = -1;  /* AGT-22: a split read or write stays one call sequence */
static u8 g_reply[AGENT_PAYLOAD];
static char g_path[2 * PNOU_AGENT_PATH_MAX];
static int g_added;

static volatile u32 g_ioCalls, g_ioOp;
static void lock(void) { sceKernelWaitSema(g_ioLock, 1, NULL); g_ioCalls++; }
static void unlock(void) { g_ioOp = 0; sceKernelSignalSema(g_ioLock, 1); }

static int32_t reply_ret(u32 len) {
	int32_t r;
	if (len < sizeof(r)) return PNOU_A_EIO;
	memcpy(&r, g_reply, sizeof(r));
	return r;
}

/* AGT-12: "/" + the path after host0:, NUL-terminated, in g_path + off. Returns its size with the
 * NUL, or 0 if it is too long. */
static u32 put_path(u32 off, const char *name) {
	if (!name) name = "";
	const u32 slash = name[0] != '/';
	const u32 n = (u32)strlen(name);
	if (slash + n + 1 > PNOU_AGENT_PATH_MAX) return 0;
	if (slash) g_path[off] = '/';
	memcpy(g_path + off + slash, name, n + 1);
	return slash + n + 1;
}

/* One call with a fixed part and a path. Returns the reply ret. Holds the lock. */
static int32_t path_call(u8 type, const void *fixed, u32 flen, const char *name, u32 *len) {
	g_ioOp = type;
	const u32 plen = put_path(0, name);
	if (!plen) return PNOU_SCE_ERRNO(PNOU_PSP_ENAMETOOLONG);
	u32 rlen = 0;
	const int s = agent_call(type, fixed, flen, g_path, plen, g_reply, sizeof(g_reply), &rlen);
	if (len) *len = rlen;
	return s < 0 ? s : reply_ret(rlen);
}

static u32 handle_of(PspIoDrvFileArg *arg) {
	return (u32)(uintptr_t)arg->arg;
}

static int io_init(PspIoDrvArg *arg) { return 0; }
static int io_exit(PspIoDrvArg *arg) { return 0; }

static int io_open(PspIoDrvFileArg *arg, char *file, int flags, SceMode mode) {
	pnou_io_open req = { (u32)flags, (u32)mode };
	lock();
	const int32_t r = path_call(PNOU_IO_OPEN, &req, sizeof(req), file, NULL);
	unlock();
	if (r >= 0) arg->arg = (void *)(uintptr_t)(u32)r;
	return r < 0 ? r : 0;
}

static int close_call(u8 type, PspIoDrvFileArg *arg) {
	pnou_io_handle req = { handle_of(arg) };
	u32 rlen = 0;
	lock();
	const int s = agent_call(type, &req, sizeof(req), NULL, 0, g_reply, sizeof(g_reply), &rlen);
	const int32_t r = s < 0 ? s : reply_ret(rlen);
	unlock();
	return r;
}

static int io_close(PspIoDrvFileArg *arg) {
	return close_call(PNOU_IO_CLOSE, arg);
}

/* AGT-14: one message carries AGENT_IO_CHUNK bytes or less. */
static int io_read(PspIoDrvFileArg *arg, char *data, int len) {
	if (len < 0) return PNOU_SCE_ERRNO(PNOU_EINVAL);
	int done = 0;
	lock();
	while (done < len) {
		const u32 want = (u32)(len - done) < AGENT_IO_CHUNK ? (u32)(len - done) : AGENT_IO_CHUNK;
		pnou_io_read req = { handle_of(arg), want };
		u32 rlen = 0;
		const int s = agent_call(PNOU_IO_READ, &req, sizeof(req), NULL, 0, g_reply, sizeof(g_reply), &rlen);
		const int32_t r = s < 0 ? s : reply_ret(rlen);
		if (r < 0) {
			unlock();
			return done ? done : r;
		}
		u32 got = (u32)r;
		if (got > want || got > rlen - sizeof(int32_t)) got = 0;  /* a bad reply ends the read */
		memcpy(data + done, g_reply + sizeof(int32_t), got);
		done += (int)got;
		if (got < want) break;  /* end of file */
	}
	unlock();
	return done;
}

static int io_write(PspIoDrvFileArg *arg, const char *data, int len) {
	if (len < 0) return PNOU_SCE_ERRNO(PNOU_EINVAL);
	int done = 0;
	lock();
	do {
		const u32 n = (u32)(len - done) < AGENT_IO_CHUNK ? (u32)(len - done) : AGENT_IO_CHUNK;
		pnou_io_write req = { handle_of(arg) };
		u32 rlen = 0;
		const int s = agent_call(PNOU_IO_WRITE, &req, sizeof(req), data + done, n, g_reply, sizeof(g_reply), &rlen);
		const int32_t r = s < 0 ? s : reply_ret(rlen);
		if (r < 0) {
			unlock();
			return done ? done : r;
		}
		done += r;
		if ((u32)r < n) break;
	} while (done < len);
	unlock();
	return done;
}

static SceOff io_lseek(PspIoDrvFileArg *arg, SceOff ofs, int whence) {
	pnou_io_lseek req;
	memset(&req, 0, sizeof(req));
	req.handle = handle_of(arg);
	req.whence = (u32)whence;
	req.offset = ofs;
	u32 rlen = 0;
	lock();
	const int s = agent_call(PNOU_IO_LSEEK, &req, sizeof(req), NULL, 0, g_reply, sizeof(g_reply), &rlen);
	SceOff r;
	if (s < 0) {
		r = s;
	} else if (rlen < sizeof(pnou_io_lseek_reply)) {
		r = reply_ret(rlen);
	} else {
		pnou_io_lseek_reply rep;
		memcpy(&rep, g_reply, sizeof(rep));
		r = rep.ret < 0 ? rep.ret : rep.position;
	}
	unlock();
	return r;
}

static void to_stat(const pnou_agent_stat *a, SceIoStat *s) {
	memset(s, 0, sizeof(*s));
	s->st_mode = a->mode;
	s->st_attr = a->attr;
	s->st_size = a->size;
	memcpy(&s->sce_st_ctime, &a->ctime, sizeof(a->ctime));
	memcpy(&s->sce_st_atime, &a->atime, sizeof(a->atime));
	memcpy(&s->sce_st_mtime, &a->mtime, sizeof(a->mtime));
}

static int io_dopen(PspIoDrvFileArg *arg, const char *dirname) {
	lock();
	const int32_t r = path_call(PNOU_IO_DOPEN, NULL, 0, dirname, NULL);
	unlock();
	if (r >= 0) arg->arg = (void *)(uintptr_t)(u32)r;
	return r < 0 ? r : 0;
}

static int io_dread(PspIoDrvFileArg *arg, SceIoDirent *dir) {
	pnou_io_handle req = { handle_of(arg) };
	u32 rlen = 0;
	lock();
	const int s = agent_call(PNOU_IO_DREAD, &req, sizeof(req), NULL, 0, g_reply, sizeof(g_reply), &rlen);
	int32_t r = s < 0 ? s : reply_ret(rlen);
	if (r > 0) {
		if (rlen < sizeof(pnou_io_stat_reply) + 1) {
			r = PNOU_A_EIO;
		} else {
			pnou_io_stat_reply rep;
			memcpy(&rep, g_reply, sizeof(rep));
			to_stat(&rep.stat, &dir->d_stat);
			u32 n = rlen - sizeof(rep);
			if (n > sizeof(dir->d_name)) n = sizeof(dir->d_name);
			memcpy(dir->d_name, g_reply + sizeof(rep), n);
			dir->d_name[sizeof(dir->d_name) - 1] = 0;
			dir->d_name[n - 1] = 0;
		}
	}
	unlock();
	return r;
}

static int io_dclose(PspIoDrvFileArg *arg) {
	return close_call(PNOU_IO_DCLOSE, arg);
}

static int io_getstat(PspIoDrvFileArg *arg, const char *file, SceIoStat *stat) {
	u32 rlen = 0;
	lock();
	int32_t r = path_call(PNOU_IO_GETSTAT, NULL, 0, file, &rlen);
	if (r >= 0) {
		if (rlen < sizeof(pnou_io_stat_reply)) {
			r = PNOU_A_EIO;
		} else {
			pnou_io_stat_reply rep;
			memcpy(&rep, g_reply, sizeof(rep));
			to_stat(&rep.stat, stat);
		}
	}
	unlock();
	return r;
}

static int io_remove(PspIoDrvFileArg *arg, const char *name) {
	lock();
	const int32_t r = path_call(PNOU_IO_REMOVE, NULL, 0, name, NULL);
	unlock();
	return r;
}

static int io_mkdir(PspIoDrvFileArg *arg, const char *name, SceMode mode) {
	pnou_io_mkdir req = { (u32)mode };
	lock();
	const int32_t r = path_call(PNOU_IO_MKDIR, &req, sizeof(req), name, NULL);
	unlock();
	return r;
}

static int io_rmdir(PspIoDrvFileArg *arg, const char *name) {
	lock();
	const int32_t r = path_call(PNOU_IO_RMDIR, NULL, 0, name, NULL);
	unlock();
	return r;
}

static int io_rename(PspIoDrvFileArg *arg, const char *oldname, const char *newname) {
	if (newname && strncmp(newname, "host0:", 6) == 0) newname += 6;  /* with or without the device */
	lock();
	int32_t r;
	const u32 l1 = put_path(0, oldname);
	const u32 l2 = l1 ? put_path(l1, newname) : 0;
	if (!l1 || !l2) {
		r = PNOU_SCE_ERRNO(PNOU_PSP_ENAMETOOLONG);
	} else {
		u32 rlen = 0;
		const int s = agent_call(PNOU_IO_RENAME, g_path, l1 + l2, NULL, 0, g_reply, sizeof(g_reply), &rlen);
		r = s < 0 ? s : reply_ret(rlen);
	}
	unlock();
	return r;
}

/* AGT-20: not supported. The first calls go to the host log, to find what the PSP needs. */
static void log_unsupported(const char *what, unsigned int cmd) {
	static int count;
	if (count++ < 16) {
		char text[80];
		snprintf(text, sizeof(text), "pnou_agent: host0: %s 0x%08X not supported", what, cmd);
		agent_log(text);
	}
}

static int io_ioctl(PspIoDrvFileArg *arg, unsigned int cmd, void *in, int inlen, void *out, int outlen) {
	log_unsupported("ioctl", cmd);
	return PNOU_A_ENOTSUP;
}

static int io_devctl(PspIoDrvFileArg *arg, const char *dev, unsigned int cmd, void *in, int inlen, void *out, int outlen) {
	log_unsupported("devctl", cmd);
	return PNOU_A_ENOTSUP;
}

static int io_chstat(PspIoDrvFileArg *arg, const char *file, SceIoStat *stat, int bits) {
	log_unsupported("chstat", (unsigned int)bits);
	return PNOU_A_ENOTSUP;
}

static int io_chdir(PspIoDrvFileArg *arg, const char *dir) {
	log_unsupported("chdir", 0);
	return PNOU_A_ENOTSUP;
}

static int io_none(PspIoDrvFileArg *arg) {
	return PNOU_A_ENOTSUP;
}

/* AGT-09: g_ioCalls counts the started calls, g_ioOp is the message type that runs. */

int agent_io_diag(char *out, int max) {
	SceKernelSemaInfo info;
	memset(&info, 0, sizeof(info));
	info.size = sizeof(info);
	if (g_ioLock < 0 || sceKernelReferSemaStatus(g_ioLock, &info) < 0) info.currentCount = -1;
	return snprintf(out, max, "io lock=%d/%d calls=%u running=0x%02x\n", info.currentCount, info.numWaitThreads,
		(unsigned)g_ioCalls, (unsigned)g_ioOp);
}

static PspIoDrvFuncs g_funcs = {
	io_init, io_exit, io_open, io_close, io_read, io_write, io_lseek, io_ioctl,
	io_remove, io_mkdir, io_rmdir, io_dopen, io_dclose, io_dread, io_getstat, io_chstat,
	io_rename, io_chdir, io_none, io_none, io_devctl, io_none,
};

/* The usbhostfs values: "host", type 0x10 (file system), 0x800. */
static PspIoDrv g_driver = { "host", 0x10, 0x800, "HOST", &g_funcs };

int agent_io_init(void) {
	g_ioLock = sceKernelCreateSema("pnou_agent_io", 0, 1, 1, NULL);
	if (g_ioLock < 0) return -1;
	if (sceIoAddDrv(&g_driver) < 0) {
		sceKernelDeleteSema(g_ioLock);
		g_ioLock = -1;
		return -1;
	}
	g_added = 1;
	return 0;
}

void agent_io_exit(void) {
	if (g_added) sceIoDelDrv("host");
	g_added = 0;
	if (g_ioLock >= 0) sceKernelDeleteSema(g_ioLock);
	g_ioLock = -1;
}
