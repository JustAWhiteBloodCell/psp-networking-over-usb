/*
 * L2s test of the dev agent host0: driver (DOC-66 section 5): the agent (G) compiled for the
 * host, against pnou-agentd (D). tests/wire/test_agent_sim.py makes the root folder and starts D.
 *
 *   agent_io_sim         file calls. Prints "ok <name>" or "FAIL <name> ...". Exit code = failures.
 *   agent_io_sim loss    AGT-11, AGT-21, AGT-24: waits for the host to stop and start again.
 *   agent_io_sim serve [args]  starts the agent with the start arguments, then waits for the host
 *                        commands (section 6). sim_modules.c prints module starts and stops.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "agent.h"
#include "pspiofilemgr_kernel.h"

int agent_module_start(SceSize args, void *argp);
int agent_module_stop(SceSize args, void *argp);

static int g_fails;

#define CHECK(name, cond, ...) do { \
		if (cond) { \
			printf("ok %s\n", name); \
		} else { \
			printf("FAIL %s: ", name); \
			printf(__VA_ARGS__); \
			printf("\n"); \
			g_fails++; \
		} \
		fflush(stdout); \
	} while (0)

static int wait_session(int up, int ms) {
	for (int t = 0; t < ms; t += 20) {
		if (agent_session_up() == up) return 1;
		usleep(20000);
	}
	return 0;
}

static void test_files(void) {
	char buf[256];
	SceUID fd = sceIoOpen("host0:/hello.txt", PSP_O_RDONLY, 0);
	CHECK("open", fd >= 0, "fd 0x%08x", fd);
	int n = sceIoRead(fd, buf, sizeof(buf) - 1);
	buf[n > 0 ? n : 0] = 0;
	CHECK("read", n == 12 && strcmp(buf, "hello agent\n") == 0, "n %d '%s'", n, buf);
	CHECK("read eof", sceIoRead(fd, buf, sizeof(buf)) == 0, "not 0");
	CHECK("close", sceIoClose(fd) == 0, "close");

	/* AGT-14: one call larger than a message. */
	enum { BIG = 100000 };
	unsigned char *big = malloc(BIG + 16);
	fd = sceIoOpen("host0:big.bin", PSP_O_RDONLY, 0);  /* no leading slash, as some callers do */
	n = sceIoRead(fd, big, BIG + 16);
	int good = n == BIG;
	for (int i = 0; good && i < BIG; i++) good = big[i] == (unsigned char)(i * 7);
	CHECK("read split", good, "n %d", n);
	CHECK("lseek end", sceIoLseek(fd, 0, PSP_SEEK_END) == BIG, "pos");
	CHECK("lseek set", sceIoLseek(fd, 50000, PSP_SEEK_SET) == 50000, "pos");
	n = sceIoRead(fd, buf, 3);
	CHECK("read at", n == 3 && (unsigned char)buf[0] == (unsigned char)(50000 * 7) && (unsigned char)buf[2] == (unsigned char)(50002 * 7), "n %d", n);
	CHECK("lseek cur", sceIoLseek(fd, -3, PSP_SEEK_CUR) == 50000, "pos");
	sceIoClose(fd);

	/* Write 40000 bytes in one call, then read them back. */
	for (int i = 0; i < 40000; i++) big[i] = (unsigned char)(i * 13 + 1);
	fd = sceIoOpen("host0:/out/new.bin", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0644);
	CHECK("create", fd >= 0, "fd 0x%08x", fd);
	n = sceIoWrite(fd, big, 40000);
	CHECK("write split", n == 40000, "n %d", n);
	sceIoClose(fd);
	SceIoStat st;
	memset(&st, 0, sizeof(st));
	CHECK("getstat file", sceIoGetstat("host0:/out/new.bin", &st) == 0 && st.st_size == 40000 &&
		(st.st_mode & FIO_S_IFMT) == FIO_S_IFREG, "size %lld mode 0x%x", (long long)st.st_size, st.st_mode);
	CHECK("getstat dir", sceIoGetstat("host0:/out", &st) == 0 && (st.st_mode & FIO_S_IFMT) == FIO_S_IFDIR, "mode 0x%x", st.st_mode);
	unsigned char *back = malloc(40000);
	fd = sceIoOpen("host0:/out/new.bin", PSP_O_RDONLY, 0);
	n = sceIoRead(fd, back, 40000);
	sceIoClose(fd);
	CHECK("write back", n == 40000 && memcmp(big, back, 40000) == 0, "n %d", n);
	free(back);
	free(big);

	/* Folder list: the order is the host order. */
	SceUID d = sceIoDopen("host0:/");
	CHECK("dopen", d >= 0, "0x%08x", d);
	int seen = 0, entries = 0, r;
	SceIoDirent e;
	while ((r = sceIoDread(d, &e)) > 0) {
		entries++;
		if (strcmp(e.d_name, "hello.txt") == 0 && e.d_stat.st_size == 12) seen |= 1;
		if (strcmp(e.d_name, "big.bin") == 0) seen |= 2;
		if (strcmp(e.d_name, "out") == 0 && (e.d_stat.st_mode & FIO_S_IFMT) == FIO_S_IFDIR) seen |= 4;
	}
	CHECK("dread", r == 0 && seen == 7, "r 0x%08x seen %d entries %d", r, seen, entries);
	CHECK("dclose", sceIoDclose(d) == 0, "dclose");

	CHECK("mkdir", sceIoMkdir("host0:/d1", 0777) == 0, "mkdir");
	CHECK("rename", sceIoRename("host0:/out/new.bin", "host0:/d1/moved.bin") == 0 &&
		sceIoGetstat("host0:/d1/moved.bin", &st) == 0, "rename");
	r = sceIoRmdir("host0:/d1");
	CHECK("rmdir not empty", r == (int)0x8001005A, "0x%08x", r);  /* ENOTEMPTY 90 (AGT-13) */
	CHECK("remove", sceIoRemove("host0:/d1/moved.bin") == 0, "remove");
	CHECK("rmdir", sceIoRmdir("host0:/d1") == 0, "rmdir");

	/* Errors (AGT-13, AGT-23). */
	fd = sceIoOpen("host0:/missing.txt", PSP_O_RDONLY, 0);
	CHECK("enoent", fd == (int)0x80010002, "0x%08x", fd);
	fd = sceIoOpen("host0:/../etc/passwd", PSP_O_RDONLY, 0);
	CHECK("dotdot", fd == (int)0x8001000D, "0x%08x", fd);
	fd = sceIoOpen("host0:/link_out/passwd", PSP_O_RDONLY, 0);
	CHECK("link out", fd == (int)0x8001000D, "0x%08x", fd);
	fd = sceIoOpen("host0:/link_out/missing.txt", PSP_O_RDONLY, 0);
	CHECK("link out missing", fd == (int)0x8001000D, "0x%08x", fd);
	fd = sceIoOpen("host0:/link_out/new.txt", PSP_O_WRONLY | PSP_O_CREAT, 0644);
	CHECK("link out create", fd == (int)0x8001000D, "0x%08x", fd);
	r = sceIoGetstat("host0:/link_out", &st);
	CHECK("link out stat", r == (int)0x8001000D, "0x%08x", r);
	fd = sceIoOpen("host0:/out", PSP_O_RDONLY, 0);
	CHECK("open dir", fd == (int)0x80010015, "0x%08x", fd);  /* EISDIR 21 */
	char longp[300];
	memcpy(longp, "host0:/", 7);
	memset(longp + 7, 'a', 270);
	longp[277] = 0;
	fd = sceIoOpen(longp, PSP_O_RDONLY, 0);
	CHECK("name too long", fd == (int)0x8001005B, "0x%08x", fd);  /* ENAMETOOLONG 91 */
}

static void test_loss(void) {
	SceUID fd = sceIoOpen("host0:/hello.txt", PSP_O_RDONLY, 0);
	CHECK("open before", fd >= 0, "0x%08x", fd);
	printf("ready\n");
	fflush(stdout);
	CHECK("session down", wait_session(0, 6000), "still up");
	SceUID fd2 = sceIoOpen("host0:/hello.txt", PSP_O_RDONLY, 0);
	CHECK("eio without session", fd2 == PNOU_A_EIO, "0x%08x", fd2);  /* AGT-21 */
	CHECK("session again", wait_session(1, 8000), "no session");
	char buf[16];
	CHECK("old handle closed", sceIoRead(fd, buf, sizeof(buf)) == (int)0x80010009, "read worked");  /* AGT-24: EBADF */
	fd2 = sceIoOpen("host0:/hello.txt", PSP_O_RDONLY, 0);
	CHECK("open after", fd2 >= 0 && sceIoRead(fd2, buf, 5) == 5, "0x%08x", fd2);
}

int main(int argc, char **argv) {
	if (argc > 1 && strcmp(argv[1], "serve") == 0) {
		const char *a = argc > 2 ? argv[2] : "";
		if (agent_module_start((SceSize)strlen(a) + 1, (void *)a) != 0) return 1;
		printf("serving\n");
		fflush(stdout);
		for (;;) sleep(1);  /* The test stops the process, or a reset ends it (exit 70 + op). */
	}
	if (agent_module_start(0, NULL) != 0) {
		printf("FAIL start\n");
		return 1;
	}
	if (!wait_session(1, 5000)) {
		printf("FAIL no session\n");
		return 1;
	}
	if (argc > 1 && strcmp(argv[1], "loss") == 0) {
		test_loss();
	} else {
		test_files();
	}
	agent_module_stop(0, NULL);
	printf("done %d failed\n", g_fails);
	return g_fails;
}
