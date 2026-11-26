// L1 host unit tests (DOC-60). No PSP and no network needed.
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "Core/HLE/NetInetConstants.h"
#include "sockets.h"
#include "wire.h"
#include "xlat.h"

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_failures++; fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { g_checks++; auto _a = (a); auto _b = (b); if (!(_a == _b)) { g_failures++; \
	fprintf(stderr, "  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, (long long)_a, (long long)_b); } } while (0)

struct TestCase { const char *name; const char *req; std::function<void()> fn; };
static std::vector<TestCase> &tests() { static std::vector<TestCase> t; return t; }
struct Reg { Reg(const char *n, const char *r, std::function<void()> f) { tests().push_back({ n, r, f }); } };
#define TEST(name, req) static void name(); static Reg reg_##name(#name, req, name); static void name()

// ---- TEST-20: constant translation round trips ----

TEST(test20_domain_type_proto_round_trip, "TEST-20 XLAT-01") {
	CHECK_EQ(convertSocketDomainHost2PSP(convertSocketDomainPSP2Host(PSP_NET_INET_AF_INET)), PSP_NET_INET_AF_INET);
	for (int t : { PSP_NET_INET_SOCK_STREAM, PSP_NET_INET_SOCK_DGRAM, PSP_NET_INET_SOCK_RAW }) {
		CHECK_EQ(convertSocketTypeHost2PSP(convertSocketTypePSP2Host(t)), t);
	}
	for (int p : { PSP_NET_INET_IPPROTO_TCP, PSP_NET_INET_IPPROTO_UDP, PSP_NET_INET_IPPROTO_ICMP }) {
		CHECK_EQ(convertSocketProtoHost2PSP(convertSocketProtoPSP2Host(p)), p);
	}
	CHECK_EQ(convertSocketTypePSP2Host(PSP_NET_INET_SOCK_STREAM), (int)SOCK_STREAM);
	CHECK_EQ(convertSocketTypePSP2Host(PSP_NET_INET_SOCK_DGRAM), (int)SOCK_DGRAM);
}

TEST(test20_sockopt_round_trip, "TEST-20 XLAT-01") {
	CHECK_EQ(convertSockoptLevelPSP2Host(PSP_NET_INET_SOL_SOCKET), (int)SOL_SOCKET);
	CHECK_EQ(convertSockoptLevelHost2PSP(SOL_SOCKET), PSP_NET_INET_SOL_SOCKET);
	const int level = PSP_NET_INET_SOL_SOCKET;
	for (int o : { PSP_NET_INET_SO_REUSEADDR, PSP_NET_INET_SO_KEEPALIVE, PSP_NET_INET_SO_BROADCAST,
		PSP_NET_INET_SO_SNDBUF, PSP_NET_INET_SO_RCVBUF, PSP_NET_INET_SO_ERROR, PSP_NET_INET_SO_TYPE }) {
		const int h = convertSockoptNamePSP2Host(o, level);
		CHECK_EQ(convertSockoptNameHost2PSP(h, convertSockoptLevelPSP2Host(level)), o);
	}
	for (int o : { PSP_NET_INET_IP_TTL, PSP_NET_INET_IP_TOS, PSP_NET_INET_IP_MULTICAST_IF,
		PSP_NET_INET_IP_MULTICAST_TTL, PSP_NET_INET_IP_ADD_MEMBERSHIP }) {
		CHECK(xlat_protocol_option_known(PSP_NET_INET_IPPROTO_IP, o));
		const int hl = xlat_sockopt_level_to_host(PSP_NET_INET_IPPROTO_IP);
		CHECK_EQ(convertSockoptNameHost2PSP(xlat_sockopt_name_to_host(o, PSP_NET_INET_IPPROTO_IP), hl), o);
	}
	CHECK_EQ(xlat_sockopt_name_to_host(PSP_NET_INET_IP_MULTICAST_IF, PSP_NET_INET_IPPROTO_IP), (int)IP_MULTICAST_IF);
	CHECK(!xlat_protocol_option_known(PSP_NET_INET_IPPROTO_IP, 99));
}

TEST(test20_msg_flags, "TEST-20 XLAT-01") {
	CHECK_EQ(xlat_msg_flags_to_host(PSP_NET_INET_MSG_PEEK), (int)MSG_PEEK);
	CHECK_EQ(xlat_msg_flags_to_host(PSP_NET_INET_MSG_WAITALL | PSP_NET_INET_MSG_OOB), (int)(MSG_WAITALL | MSG_OOB));
	// MSG_DONTWAIT is the bridge's job, not the host's.
	CHECK_EQ(xlat_msg_flags_to_host(PSP_NET_INET_MSG_DONTWAIT), 0);
}

TEST(test20_errno, "TEST-20 XLAT-50") {
	CHECK_EQ(xlat_errno(0), 0);
	CHECK_EQ(xlat_errno(EAGAIN), ERROR_INET_EAGAIN);
	CHECK_EQ(xlat_errno(ECONNREFUSED), ERROR_INET_ECONNREFUSED);
	CHECK_EQ(xlat_errno(EAFNOSUPPORT), ERROR_INET_EAFNOSUPPORT);  // 97 on Linux, 106 on the PSP
	CHECK_EQ(xlat_errno(EINPROGRESS), ERROR_INET_EINPROGRESS);
	CHECK_EQ(xlat_errno(ETIMEDOUT), ERROR_INET_ETIMEDOUT);
	// An errno with no PSP value becomes EINVAL (XLAT-02).
	CHECK_EQ(xlat_errno(EDOM), ERROR_INET_EINVAL);
}

TEST(test20_sockaddr, "XLAT-10 XLAT-11 XLAT-12") {
	pnou_sockaddr psp{};
	psp.sin_len = 99;  // Ignored on input.
	psp.sin_family = PSP_NET_INET_AF_INET;
	psp.sin_port = htons(7000);
	psp.sin_addr = htonl(0x0A000102);
	sockaddr_in h;
	CHECK_EQ(xlat_sockaddr_to_host(psp, 16, &h), 16);
	CHECK_EQ(h.sin_family, AF_INET);
	CHECK_EQ(ntohs(h.sin_port), 7000);
	CHECK_EQ(ntohl(h.sin_addr.s_addr), 0x0A000102u);
	CHECK_EQ(xlat_sockaddr_to_host(psp, -5, &h), 0);
	CHECK_EQ(xlat_sockaddr_to_host(psp, 64, &h), (int)sizeof(sockaddr_in));
	const pnou_sockaddr back = xlat_sockaddr_to_psp(h);
	CHECK_EQ(back.sin_len, 16);
	CHECK_EQ(back.sin_family, PSP_NET_INET_AF_INET);
	CHECK_EQ(back.sin_port, psp.sin_port);
	CHECK_EQ(back.sin_addr, psp.sin_addr);
}

// ---- TEST-21: fd allocation ----

TEST(test21_fd_round_robin, "TEST-21 HOST-30 HOST-31") {
	SocketTable t;
	for (int i = 1; i <= 255; i++) {
		CHECK_EQ(t.allocate(), i);
	}
	CHECK_EQ(t.allocate(), 0);  // All in use: EMFILE in the bridge.
	t.release(7);
	CHECK_EQ(t.allocate(), 7);
	t.release(3);
	t.release(200);
	// Round-robin: the next free one after the last given (7), wrapping from 255 to 1.
	CHECK_EQ(t.allocate(), 200);
	CHECK_EQ(t.allocate(), 3);
	CHECK(t.get(0) == nullptr);
	CHECK(t.get(256) == nullptr);
}

TEST(test21_fd_first_after_wrap, "TEST-21 HOST-30") {
	SocketTable t;
	CHECK_EQ(t.allocate(), 1);
	CHECK_EQ(t.allocate(), 2);
	t.release(1);
	// Not 1: the next one after the last given (2).
	CHECK_EQ(t.allocate(), 3);
}

// ---- Framing (WIRE-20, WIRE-70) ----

static std::vector<uint8_t> make_msg(uint8_t type, uint32_t seq, const std::string &body) {
	MessageBuilder b(type, seq);
	b.append(body.data(), body.size());
	return b.finish();
}

TEST(framer_split_and_join, "WIRE-70") {
	StreamFramer f;
	auto a = make_msg(PNOU_PING, 1, "abcdefgh");
	auto b = make_msg(PNOU_PING, 2, "");
	std::vector<uint8_t> all = a;
	all.insert(all.end(), b.begin(), b.end());
	Message m;
	// One byte at a time.
	int got = 0;
	for (uint8_t c : all) {
		f.feed(&c, 1);
		while (f.next(&m)) {
			got++;
			CHECK_EQ(m.hdr.seq, (uint32_t)got);
		}
	}
	CHECK_EQ(got, 2);
}

TEST(framer_resync_after_garbage, "WIRE-20 WIRE-70") {
	StreamFramer f;
	const std::string junk = "garbage-with-no-magic-in-it!!";
	f.feed((const uint8_t *)junk.data(), junk.size());
	auto a = make_msg(PNOU_PING, 42, "x");
	f.feed(a.data(), a.size());
	Message m;
	CHECK(f.next(&m));
	CHECK_EQ(m.hdr.seq, 42u);
	CHECK_EQ(m.payload.size(), (size_t)1);
	CHECK(f.badBytes() >= junk.size() - 3);
}

TEST(framer_rejects_too_long, "WIRE-22") {
	StreamFramer f(4096);
	auto big = make_msg(PNOU_PING, 1, std::string(5000, 'z'));
	f.feed(big.data(), big.size());
	auto ok = make_msg(PNOU_PING, 2, "ok");
	f.feed(ok.data(), ok.size());
	Message m;
	CHECK(f.next(&m));
	CHECK_EQ(m.hdr.seq, 2u);
}

int main() {
	int failedTests = 0;
	for (const TestCase &t : tests()) {
		const int before = g_failures;
		t.fn();
		const bool ok = g_failures == before;
		printf("[%s] %s (%s)\n", ok ? "PASS" : "FAIL", t.name, t.req);
		failedTests += ok ? 0 : 1;
	}
	printf("%zu tests, %d checks, %d failed\n", tests().size(), g_checks, failedTests);
	return failedTests ? 1 : 0;
}
