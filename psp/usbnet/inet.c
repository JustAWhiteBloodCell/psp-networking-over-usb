/*
 * sceNetInet (DOC-30 section 5.1). Each socket call is one RPC (or a few, for a split send).
 * Address parsers and printers are local (DEC-08) and follow PPSSPP / 4.4BSD (UNET-30).
 */
#include <pspkernel.h>

#include "mini.h"
#include "usbnet.h"

static int g_inetInited;
static SceUID g_splitLock = -1;  /* UNET-34: a split send holds it, so bytes of two threads do not mix */

static int fail(int err) {
	usbnet_set_errno(err);
	return -1;
}

int sceNetInetInit(void) {
	if (g_inetInited) {
		return (int)SCE_NET_INET_ERROR_ALREADY_INIT;
	}
	usbnet_clear_all_errno();
	if (g_splitLock < 0) {
		g_splitLock = sceKernelCreateSema("usbnet_split", 0, 1, 1, NULL);
	}
	g_inetInited = 1;
	return 0;
}

int sceNetInetTerm(void) {
	usbnet_result r;
	usbnet_rpc(PNOU_INET_TERM, NULL, 0, NULL, 0, 0, NULL, 0, &r);
	usbnet_clear_all_errno();
	g_inetInited = 0;
	return 0;
}

int sceNetInetSocket(int domain, int type, int protocol) {
	pnou_socket_req q = { domain, type, protocol };
	usbnet_result r;
	return usbnet_rpc(PNOU_SOCKET, &q, sizeof(q), NULL, 0, 0, NULL, 0, &r);
}

static int addr_call(u8 type, int s, const void *addr, int addrlen) {
	if (!usbnet_uptr(addr, sizeof(pnou_sockaddr)) || !addr) {
		return fail(PSP_EFAULT);
	}
	pnou_addr_req q;
	q.fd = s;
	q.addrlen = (u32)addrlen;
	memcpy(&q.addr, addr, sizeof(q.addr));
	usbnet_result r;
	return usbnet_rpc(type, &q, sizeof(q), NULL, 0, 0, NULL, 0, &r);
}

int sceNetInetBind(int s, const void *addr, int addrlen) {
	return addr_call(PNOU_BIND, s, addr, addrlen);
}

int sceNetInetConnect(int s, const void *addr, int addrlen) {
	return addr_call(PNOU_CONNECT, s, addr, addrlen);
}

int sceNetInetListen(int s, int backlog) {
	pnou_listen_req q = { s, backlog };
	usbnet_result r;
	return usbnet_rpc(PNOU_LISTEN, &q, sizeof(q), NULL, 0, 0, NULL, 0, &r);
}

/* The PSP writes a whole sockaddr (sin_len 16) and copies as much as namelen allows, then sets
 * namelen to the bytes copied (PPSSPP WriteSockaddrToPSP, pspautotests net/inet/poll). */
static void write_sockaddr(const pnou_sockaddr *sa, void *name, int *namelen) {
	if (!name || !namelen) {
		return;
	}
	int n = *namelen;
	if (sa->sin_len == 0) n = 0;  /* No address (DOC-10 5.4) */
	if (n < 0) n = 0;
	if (n > (int)sizeof(*sa)) n = sizeof(*sa);
	memcpy(name, sa, n);
	*namelen = n;
}

int sceNetInetAccept(int s, void *addr, int *addrlen) {
	if ((addr && !usbnet_uptr(addr, sizeof(pnou_sockaddr))) || (addrlen && !usbnet_uptr(addrlen, 4))) {
		return fail(PSP_EFAULT);
	}
	const int want = addr && addrlen;
	pnou_accept_req q = { s, (u32)want };
	usbnet_result r;
	const int ret = usbnet_rpc(PNOU_ACCEPT, &q, sizeof(q), NULL, 0, want ? sizeof(pnou_sockaddr) : 0, NULL, 0, &r);
	if (ret >= 0 && want && r.head_len >= sizeof(pnou_reply) + sizeof(pnou_sockaddr)) {
		pnou_sockaddr sa;
		memcpy(&sa, r.head + sizeof(pnou_reply), sizeof(sa));
		write_sockaddr(&sa, addr, addrlen);
	}
	return ret;
}

static int sendto_impl(int s, const void *buf, int len, int flags, const void *to, int tolen) {
	if (len < 0 || !usbnet_uptr(buf, (u32)len) || (to && !usbnet_uptr(to, sizeof(pnou_sockaddr)))) {
		return fail(PSP_EFAULT);
	}
	pnou_sendto_req q;
	memset(&q, 0, sizeof(q));
	q.fd = s;
	q.flags = flags;
	if (to) {
		q.addrlen = (u32)tolen;
		memcpy(&q.addr, to, sizeof(q.addr));
	}
	const u32 chunk = usbnet_max_payload() - sizeof(q);
	const u8 *p = buf;
	u32 left = (u32)len;
	const int split = left > chunk;
	if (split) {
		sceKernelWaitSema(g_splitLock, 1, NULL);
	}
	int total = 0;
	int ret;
	for (;;) {
		const u32 n = left < chunk ? left : chunk;
		usbnet_result r;
		ret = usbnet_rpc(PNOU_SENDTO, &q, sizeof(q), p, n, sizeof(pnou_sendto_rep), NULL, 0, &r);
		if (ret < 0) {
			/* UNET-33: report the bytes that were sent. errno is the host's. */
			if (total > 0) ret = total;
			break;
		}
		total += ret;
		p += ret;
		left -= (u32)ret;
		pnou_sendto_rep rep = { 0 };
		if (r.head_len >= sizeof(pnou_reply) + sizeof(rep)) {
			memcpy(&rep, r.head + sizeof(pnou_reply), sizeof(rep));
		}
		/* DOC-30 5.1 caution: continue only for a blocking stream socket with a whole part sent. */
		if (left == 0 || (u32)ret < n || !rep.may_continue) {
			ret = total;
			break;
		}
	}
	if (split) {
		sceKernelSignalSema(g_splitLock, 1);
	}
	return ret;
}

int sceNetInetSend(int s, const void *buf, int len, int flags) {
	return sendto_impl(s, buf, len, flags, NULL, 0);
}

int sceNetInetSendto(int s, const void *buf, int len, int flags, const void *to, int tolen) {
	return sendto_impl(s, buf, len, flags, to, tolen);
}

static int recvfrom_impl(int s, void *buf, int len, int flags, void *from, int *fromlen) {
	if (len < 0 || (from && !usbnet_uptr(from, sizeof(pnou_sockaddr))) || (fromlen && !usbnet_uptr(fromlen, 4))) {
		return fail(PSP_EFAULT);
	}
	const int want = from && fromlen;
	/* UNET-32: ask for the limit only; a short read is correct. */
	const u32 limit = usbnet_max_payload() - sizeof(pnou_reply) - sizeof(pnou_sockaddr);
	const u32 n = (u32)len < limit ? (u32)len : limit;
	pnou_recvfrom_req q = { s, flags, n, (u32)want };
	usbnet_result r;
	/* The data goes straight to buf (B-k checks it, UNET-62). */
	const int ret = usbnet_rpc(PNOU_RECVFROM, &q, sizeof(q), NULL, 0, want ? sizeof(pnou_sockaddr) : 0, buf, n, &r);
	if (ret >= 0 && want && r.head_len >= sizeof(pnou_reply) + sizeof(pnou_sockaddr)) {
		pnou_sockaddr sa;
		memcpy(&sa, r.head + sizeof(pnou_reply), sizeof(sa));
		write_sockaddr(&sa, from, fromlen);
	}
	return ret;
}

int sceNetInetRecv(int s, void *buf, int len, int flags) {
	return recvfrom_impl(s, buf, len, flags, NULL, NULL);
}

int sceNetInetRecvfrom(int s, void *buf, int len, int flags, void *from, int *fromlen) {
	return recvfrom_impl(s, buf, len, flags, from, fromlen);
}

int sceNetInetSendmsg(int s, const void *msg, int flags) {
	return fail(PSP_EOPNOTSUPP);  /* Not done yet (DOC-01 section 4). */
}

int sceNetInetRecvmsg(int s, void *msg, int flags) {
	return fail(PSP_EOPNOTSUPP);
}

int sceNetInetSetsockopt(int s, int level, int name, const void *optval, int optlen) {
	if (optlen < 0 || optlen > 256) {
		return fail(PSP_EINVAL);
	}
	if (!usbnet_uptr(optval, (u32)optlen) || (optlen > 0 && !optval)) {
		return fail(PSP_EFAULT);
	}
	pnou_sockopt_req q = { s, level, name, (u32)optlen };
	usbnet_result r;
	return usbnet_rpc(PNOU_SETSOCKOPT, &q, sizeof(q), optval, (u32)optlen, 0, NULL, 0, &r);
}

int sceNetInetGetsockopt(int s, int level, int name, void *optval, int *optlen) {
	if (!optlen || !usbnet_uptr(optlen, 4)) {
		return fail(PSP_EFAULT);
	}
	u32 bufLen = (u32)*optlen;
	if (bufLen > 40) bufLen = 40;  /* The longest value: IP_OPTIONS */
	if (!usbnet_uptr(optval, bufLen) || (bufLen && !optval)) {
		return fail(PSP_EFAULT);
	}
	pnou_sockopt_req q = { s, level, name, (u32)*optlen };
	usbnet_result r;
	const int ret = usbnet_rpc(PNOU_GETSOCKOPT, &q, sizeof(q), NULL, 0, 4, optval, bufLen, &r);
	if (ret >= 0) {
		*optlen = (int)r.tail_len;  /* Copies as much as fits, and says how much (PPSSPP). */
	}
	return ret;
}

static int getname(int s, void *name, int *namelen, u32 which) {
	if (!name || !namelen || !usbnet_uptr(namelen, 4) || !usbnet_uptr(name, 1)) {
		return fail(PSP_EFAULT);
	}
	pnou_getname_req q = { s, which };
	usbnet_result r;
	const int ret = usbnet_rpc(PNOU_GETNAME, &q, sizeof(q), NULL, 0, sizeof(pnou_sockaddr), NULL, 0, &r);
	if (ret >= 0 && r.head_len >= sizeof(pnou_reply) + sizeof(pnou_sockaddr)) {
		pnou_sockaddr sa;
		memcpy(&sa, r.head + sizeof(pnou_reply), sizeof(sa));
		const int n = *namelen;
		if (!usbnet_uptr(name, n > 16 ? 16 : (n < 0 ? 0 : (u32)n))) {
			return fail(PSP_EFAULT);
		}
		write_sockaddr(&sa, name, namelen);
	}
	return ret;
}

int sceNetInetGetsockname(int s, void *name, int *namelen) {
	return getname(s, name, namelen, 0);
}

int sceNetInetGetpeername(int s, void *name, int *namelen) {
	return getname(s, name, namelen, 1);
}

int sceNetInetShutdown(int s, int how) {
	pnou_shutdown_req q = { s, how };
	usbnet_result r;
	return usbnet_rpc(PNOU_SHUTDOWN, &q, sizeof(q), NULL, 0, 0, NULL, 0, &r);
}

static int close_impl(int s, u32 rst) {
	pnou_close_req q = { s, rst };
	usbnet_result r;
	return usbnet_rpc(PNOU_CLOSE, &q, sizeof(q), NULL, 0, 0, NULL, 0, &r);
}

int sceNetInetClose(int s) {
	return close_impl(s, 0);
}

int sceNetInetCloseWithRST(int s) {
	return close_impl(s, 1);
}

int sceNetInetSocketAbort(int s) {
	pnou_fd_req q = { s };
	usbnet_result r;
	return usbnet_rpc(PNOU_ABORT, &q, sizeof(q), NULL, 0, 0, NULL, 0, &r);
}

/* SceNetInetPollfd is { s32 fd; s16 events; s16 revents; }: the same bytes as pnou_pollfd, so the
 * array goes to the host as it is. The host ignores revents (its "pad"). */
int sceNetInetPoll(void *fds, unsigned int nfds, int timeout) {
	const u32 max = (usbnet_max_payload() - sizeof(pnou_poll_req)) / sizeof(pnou_pollfd);
	if (nfds > 256) nfds = 256;
	if (nfds > max) nfds = max;
	if (!usbnet_uptr(fds, nfds * sizeof(pnou_pollfd)) || (nfds && !fds)) {
		return fail(PSP_EFAULT);
	}
	pnou_poll_req q = { timeout, nfds };
	s16 revents[256];
	usbnet_result r;
	const int ret = usbnet_rpc(PNOU_POLL, &q, sizeof(q), fds, nfds * sizeof(pnou_pollfd), 0, revents, nfds * 2, &r);
	if (ret >= 0) {
		pnou_pollfd *pf = fds;
		for (u32 i = 0; i < nfds; i++) {
			pf[i].pad = i * 2 < r.tail_len ? revents[i] : 0;
		}
	}
	return ret;
}

int sceNetInetSelect(int nfds, void *readfds, void *writefds, void *exceptfds, void *timeout) {
	void *sets[3] = { readfds, writefds, exceptfds };
	pnou_select_req q;
	memset(&q, 0, sizeof(q));
	for (int i = 0; i < 3; i++) {
		if (sets[i]) {
			if (!usbnet_uptr(sets[i], PNOU_FDSET_BYTES)) return fail(PSP_EFAULT);
			memcpy(q.sets[i], sets[i], PNOU_FDSET_BYTES);
			q.present_mask |= 1u << i;
		}
	}
	if (timeout) {
		if (!usbnet_uptr(timeout, 8)) return fail(PSP_EFAULT);
		const u32 *tv = timeout;
		q.has_timeout = 1;
		q.tv_sec = tv[0];
		q.tv_usec = tv[1];
	}
	q.nfds = nfds;
	u8 out[3][PNOU_FDSET_BYTES];
	usbnet_result r;
	const int ret = usbnet_rpc(PNOU_SELECT, &q, sizeof(q), NULL, 0, 0, out, sizeof(out), &r);
	if (ret >= 0 && r.tail_len >= sizeof(out)) {
		for (int i = 0; i < 3; i++) {
			if (sets[i]) memcpy(sets[i], out[i], PNOU_FDSET_BYTES);
		}
	}
	return ret;
}

int sceNetInetGetErrno(void) {
	int found;
	const int err = usbnet_get_errno(&found);
	return found ? err : (int)ERROR_NET_NO_SPACE;  /* PPSSPP: no call on this thread yet */
}

int sceNetInetGetPspError(void) {
	int found;
	const int err = usbnet_get_errno(&found);
	const u32 e = found ? (u32)err : ERROR_NET_NO_SPACE;
	return e == 0 ? 0 : (int)(0x80010000u | (e & 0xFFFF));  /* PPSSPP, pspautotests net/inet/errnothread */
}

int sceNetInetAddArp(void) { return 0; }
int sceNetInetDelArp(void) { return 0; }

/* ---- address parsers (PPSSPP InetParseAton / InetParsePton4, 4.4BSD) ---- */

static int is_digit(int c) { return c >= '0' && c <= '9'; }
static int is_xdigit(int c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static int is_space(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static u32 to_netorder(u32 v) { return ((v & 0xFF) << 24) | ((v & 0xFF00) << 8) | ((v >> 8) & 0xFF00) | (v >> 24); }

u32 usbnet_parse_aton(const char *str, int *ok) {
	u32 parts[4];
	int count = 0;
	const char *p = str;
	*ok = 0;
	for (;;) {
		if (!is_digit((unsigned char)*p)) return 0;
		int base = 10;
		if (*p == '0') {
			p++;
			base = 8;
			if (*p == 'x' || *p == 'X') {
				p++;
				base = 16;
			}
		}
		u64 value = 0;
		for (;;) {
			const int c = (unsigned char)*p;
			int digit;
			if (is_digit(c)) {
				digit = c - '0';
				if (digit >= base) return 0;
			} else if (base == 16 && is_xdigit(c)) {
				digit = (c | 0x20) - 'a' + 10;
			} else {
				break;
			}
			value = value * base + digit;
			if (value > 0xFFFFFFFFull) return 0;
			p++;
		}
		parts[count++] = (u32)value;
		if (*p != '.') break;
		if (count == 4) return 0;
		p++;
	}
	if (*p != '\0' && !is_space((unsigned char)*p)) return 0;
	static const u32 lastMax[4] = { 0xFFFFFFFF, 0xFFFFFF, 0xFFFF, 0xFF };
	u32 value = 0;
	for (int i = 0; i < count - 1; i++) {
		if (parts[i] > 0xFF) return 0;
		value |= parts[i] << (24 - 8 * i);
	}
	if (parts[count - 1] > lastMax[count - 1]) return 0;
	value |= parts[count - 1];
	*ok = 1;
	return to_netorder(value);
}

static int parse_pton4(const char *str, u8 out[4]) {
	const char *p = str;
	for (int i = 0; i < 4; i++) {
		if (i > 0) {
			if (*p != '.') return 0;
			p++;
		}
		if (!is_digit((unsigned char)*p)) return 0;
		if (*p == '0' && is_digit((unsigned char)p[1])) return 0;
		int value = 0;
		while (is_digit((unsigned char)*p)) {
			value = value * 10 + (*p - '0');
			if (value > 255) return 0;
			p++;
		}
		out[i] = (u8)value;
	}
	return *p == '\0' || is_space((unsigned char)*p);
}

u32 sceNetInetInetAddr(const char *cp) {
	int ok = 0;
	const u32 a = cp ? usbnet_parse_aton(cp, &ok) : 0;
	return ok ? a : 0xFFFFFFFF;  /* INADDR_NONE */
}

int sceNetInetInetAton(const char *cp, u32 *inp) {
	if (!usbnet_uptr(inp, 4) || !inp) return 0;
	int ok = 0;
	const u32 a = cp ? usbnet_parse_aton(cp, &ok) : 0;
	if (!ok) return 0;
	*inp = a;
	return 1;
}

int sceNetInetInetPton(int af, const char *src, void *dst) {
	if (af != PSP_AF_INET) {
		return fail(PSP_EAFNOSUPPORT);  /* INET6 too (pspautotests net/inet/addr) */
	}
	if (!dst || !usbnet_uptr(dst, 4)) return 0;
	u8 b[4];
	if (!src || !parse_pton4(src, b)) return 0;
	memcpy(dst, b, 4);
	return 1;
}

/* Returns dst, or 0 with errno ENOSPC (it does not fit) or EAFNOSUPPORT (pspautotests net/inet/addr). */
uintptr_t sceNetInetInetNtop(int af, const void *src, char *dst, u32 size) {
	if (af != PSP_AF_INET) {
		usbnet_set_errno(PSP_EAFNOSUPPORT);
		return 0;
	}
	if (!src || !usbnet_uptr(src, 4)) return 0;
	const u8 *b = src;
	char str[16];
	int len = 0;
	for (int i = 0; i < 4; i++) {
		u32 v = b[i];
		char tmp[4];
		int n = 0;
		do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
		while (n) str[len++] = tmp[--n];
		if (i < 3) str[len++] = '.';
	}
	str[len] = 0;
	if ((u32)len + 1 > size) {
		usbnet_set_errno(PSP_ENOSPC);
		return 0;
	}
	if (!dst || !usbnet_uptr(dst, (u32)len + 1)) return 0;
	memcpy(dst, str, (u32)len + 1);
	return (uintptr_t)dst;
}
