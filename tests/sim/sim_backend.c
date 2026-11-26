/*
 * The B1 backend for the host simulation: a TCP stream to psp-nou-host (--link tcp-listen:PORT).
 * It has the same properties as the PSPLINK backend: a byte stream, credit flow control,
 * max_payload 2048. The port is $PNOU_SIM_PORT.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include "backend.h"
#include "pnou_proto.h"

static int g_fd = -1;

static int sim_open(void) {
	const char *p = getenv("PNOU_SIM_PORT");
	if (!p) return -1;
	g_fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = { 0 };
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)atoi(p));
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	for (int i = 0; i < 100; i++) {
		if (connect(g_fd, (struct sockaddr *)&a, sizeof(a)) == 0) {
			int one = 1;
			setsockopt(g_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
			return 0;
		}
		usleep(20000);
	}
	return -1;
}

static void sim_close(void) {
	if (g_fd >= 0) close(g_fd);
	g_fd = -1;
}

static int sim_write(const void *data, int len) {
	const char *p = data;
	while (len > 0) {
		const ssize_t n = send(g_fd, p, (size_t)len, MSG_NOSIGNAL);
		if (n <= 0) return -1;
		p += n;
		len -= (int)n;
	}
	return 0;
}

static int sim_read(void *buf, int max, int timeout_us) {
	struct pollfd pf = { g_fd, POLLIN, 0 };
	if (poll(&pf, 1, timeout_us / 1000) <= 0) return 0;
	const ssize_t n = recv(g_fd, buf, (size_t)max, 0);
	if (n <= 0) {
		usleep(100000);
		return 0;  /* As PSPLINK: a stopped host shows only as missed PINGs (DEV-09). */
	}
	return (int)n;
}

const pnou_backend pnou_backend_psplink = {
	"sim-tcp", 1, PNOU_PSPLINK_PAYLOAD, 1,
	sim_open, sim_close, sim_write, sim_read,
};

int pnou_psplink_present(void) { return 1; }
