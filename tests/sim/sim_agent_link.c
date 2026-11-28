/*
 * The dev agent's USB driver in the host simulation (DOC-66, L2s): a TCP connection to
 * pnou-agentd --link tcp-listen:$PNOU_AGENT_SIM_PORT. It has the NATIVE behavior: a closed
 * connection is a detach (read returns -1), and the next read connects again (attach).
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
static int g_port;

static int try_connect(void) {
	const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in a = { 0 };
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)g_port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
		close(fd);
		return -1;
	}
	int one = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	g_fd = fd;
	return 0;
}

static int sim_open(void) {
	const char *p = getenv("PNOU_AGENT_SIM_PORT");
	if (!p) return -1;
	g_port = atoi(p);
	return 0;  /* As sceUsbActivate: the host can attach later. */
}

static void sim_close(void) {
	const int fd = g_fd;
	g_fd = -1;  /* first: the tx thread then sees "not attached" */
	if (fd >= 0) close(fd);
}

static int sim_write(const void *data, int len) {
	const char *p = data;
	if (g_fd < 0) return -1;
	while (len > 0) {
		const ssize_t n = send(g_fd, p, (size_t)len, MSG_NOSIGNAL);
		if (n <= 0) return -1;
		p += n;
		len -= (int)n;
	}
	return 0;
}

static int sim_read(void *buf, int max, int timeout_us) {
	if (g_fd < 0 && try_connect() < 0) {
		usleep((useconds_t)timeout_us);
		return -1;  /* not attached */
	}
	struct pollfd pf = { g_fd, POLLIN, 0 };
	if (poll(&pf, 1, timeout_us / 1000) <= 0) return 0;
	const ssize_t n = recv(g_fd, buf, (size_t)max, 0);
	if (n <= 0) {
		sim_close();
		return -1;  /* detach (UNET-15) */
	}
	return (int)n;
}

const pnou_backend pnou_agent_sim_link = {
	"sim-agent", 0, PNOU_NATIVE_PAYLOAD, 0,
	sim_open, sim_close, sim_write, sim_read,
};
