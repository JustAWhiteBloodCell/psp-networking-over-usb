// The dispatcher and socket handlers (parts C2, C3, C5 of DOC-40).
//
// All socket semantics follow PPSSPP's sceNetInet.cpp, which is verified against pspautotests
// (XLAT-03). The bridge owns all socket state (DEC-03) and does all blocking (DEC-05): a call that
// must wait is parked until its host socket is ready or its deadline expires.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <poll.h>

#include "link.h"
#include "netinfo.h"
#include "resolver.h"
#include "sockets.h"
#include "wire.h"

struct BridgeConfig {
	bool hasIpOverride = false;
	uint32_t ipOverride = 0;     // --ip (network order)
	bool hasDnsOverride = false;
	uint32_t dnsOverride = 0;    // --dns
	std::string ssid = "psp-nou";
	uint32_t maxPayload = PNOU_MAX_PAYLOAD;
};

class Bridge {
public:
	Bridge(Link *link, Resolver *resolver, const BridgeConfig &config);

	void onLinkUp();
	void onLinkDown();
	void handle(const Message &msg);

	// Adds the host sockets that parked calls wait for. Returns the first index it used.
	size_t addPollFds(std::vector<pollfd> *fds);
	// Retries the parked calls whose sockets are ready. fds[first..] are the ones from addPollFds.
	void afterPoll(const std::vector<pollfd> &fds, size_t first);
	void onResolverReady();
	// Microseconds until the next deadline, or -1 if there is none.
	int64_t usUntilNextDeadline() const;
	void processDeadlines();

	// CTL restart commands (DOC-10 section 10). done runs once: ok, or not ok with a reason.
	using CtlDone = std::function<void(bool ok, const std::string &text)>;
	void ctl(uint32_t op, const std::string &path, CtlDone done);
	// The PNOU_HELLO_F_CTL_* bits of the session (WIRE-91).
	uint16_t ctlOps() const { return session_ ? (uint16_t)(helloFlags_ & PNOU_HELLO_F_CTL_MASK) : 0; }
	static const char *ctlOpName(uint32_t op);

	bool hasSession() const { return session_; }
	uint64_t sessionId() const { return sessionId_; }
	SocketTable &sockets() { return sockets_; }
	size_t parkedCount() const { return parked_.size(); }

private:
	enum class Try { Done, WouldBlock };

	struct Parked {
		uint32_t seq = 0;
		uint8_t type = 0;
		Message req;
		int64_t deadline = -1;  // steady-clock us, -1 = no deadline
		uint32_t sent = 0;      // bytes already sent by a blocking stream send (HOST-46)
		std::vector<pollfd> waits;
	};

	// Handlers
	void handleHello(const Message &m);
	void handleRpc(const Message &m);
	void doSocket(const Message &m);
	void doBind(const Message &m);
	void doListen(const Message &m);
	void doSetsockopt(const Message &m);
	void doGetsockopt(const Message &m);
	void doGetname(const Message &m);
	void doShutdown(const Message &m);
	void doClose(const Message &m);
	void doAbort(const Message &m);
	void doInetTerm(const Message &m);
	void doResolve(const Message &m);
	// Calls that can block. The first try runs at once; then the call can be parked.
	void startBlocking(const Message &m);
	Try tryOp(Parked &p, std::vector<uint8_t> *reply);
	Try tryAccept(Parked &p, std::vector<uint8_t> *reply);
	Try tryConnect(Parked &p, std::vector<uint8_t> *reply, bool first);
	Try trySendto(Parked &p, std::vector<uint8_t> *reply);
	Try tryRecvfrom(Parked &p, std::vector<uint8_t> *reply);
	Try tryPoll(Parked &p, std::vector<uint8_t> *reply);
	Try trySelect(Parked &p, std::vector<uint8_t> *reply);
	// The reply when the call still blocks at its deadline, or must not wait.
	std::vector<uint8_t> wouldBlockReply(const Parked &p);
	// How long the call may wait: 0 = not at all, -1 = no limit (PPSSPP SocketWaitUs).
	int64_t waitUsFor(const Parked &p);
	void retryAll();
	void completeParkedForFd(int fd, int32_t err);

	// Replies
	void send(const std::vector<uint8_t> &bytes);
	void reply(const Message &m, int32_t ret, int32_t err, const void *data = nullptr, size_t len = 0);
	std::vector<uint8_t> buildReply(uint8_t type, uint32_t seq, int32_t ret, int32_t err, const void *data = nullptr, size_t len = 0);
	void replyBadLength(const Message &m);

	void closeSession(const char *why);
	uint16_t hostPort(const InetSocket *s) const;
	bool hostConnected(const InetSocket *s) const;
	bool portInUse(const InetSocket *s, uint32_t addr, uint16_t port);
	uint32_t pspIp() const;

	struct PendingCtl {
		int64_t deadline;
		CtlDone done;
	};
	void onCtlReply(const Message &m);

	Link *link_;
	Resolver *resolver_;
	BridgeConfig config_;
	HostNetInfo net_;
	SocketTable sockets_;
	std::deque<Parked> parked_;
	std::map<uint32_t, int64_t> resolving_;  // seq -> deadline
	std::map<uint32_t, uint32_t> atonBufLen_;  // seq -> buf_len for RES_ATON
	bool session_ = false;
	uint64_t sessionId_ = 0;
	uint32_t maxPayload_ = PNOU_MAX_PAYLOAD;
	bool needRetryAll_ = false;
	uint16_t helloFlags_ = 0;
	std::map<uint32_t, PendingCtl> ctl_;  // seq -> pending CTL (HOST-72)
	uint32_t ctlSeq_ = 0x40000000;        // The host's own seq space for CTL
};

int64_t now_us();
