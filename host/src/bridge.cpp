#include "bridge.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <random>
#include <sys/socket.h>
#include <unistd.h>

#include "Core/HLE/NetInetConstants.h"
#include "log.h"
#include "xlat.h"

// 4.4BSD's sb_max as sbreserve() scales it, with 256-byte mbufs (PPSSPP, pspautotests net/inet/limits).
static const int INET_MAX_SOCKET_BUFFER = 262144 * 2048 / (256 + 2048);

int64_t now_us() {
	using namespace std::chrono;
	return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

static bool would_block(int e) { return e == EAGAIN || e == EWOULDBLOCK; }
static bool connect_in_progress(int e) { return e == EINPROGRESS || e == EALREADY || would_block(e); }
static bool is_tcp(const InetSocket *s) { return s->type == PSP_NET_INET_SOCK_STREAM; }

Bridge::Bridge(Link *link, Resolver *resolver, const BridgeConfig &config)
	: link_(link), resolver_(resolver), config_(config) {}

// ---- Session ---------------------------------------------------------------

void Bridge::onLinkUp() {
	LOGI("bridge: link up (%s). Waiting for HELLO.", link_->describe().c_str());
}

void Bridge::onLinkDown() {
	closeSession("link down");  // WIRE-61
}

void Bridge::closeSession(const char *why) {
	if (session_) {
		LOGI("bridge: session %016llx closed: %s", (unsigned long long)sessionId_, why);
	}
	sockets_.releaseAll();
	parked_.clear();
	resolving_.clear();
	atonBufLen_.clear();
	session_ = false;
	helloFlags_ = 0;
	std::map<uint32_t, PendingCtl> pending;
	pending.swap(ctl_);
	for (auto &kv : pending) {
		kv.second.done(false, std::string("session closed: ") + why);
	}
}

// ---- CTL restart commands (DOC-10 section 10) ------------------------------

const char *Bridge::ctlOpName(uint32_t op) {
	switch (op) {
	case PNOU_CTL_EXIT_VSH: return "exit-vsh";
	case PNOU_CTL_LOADEXEC: return "loadexec";
	case PNOU_CTL_COLD_RESET: return "cold-reset";
	default: return "?";
	}
}

static uint16_t ctl_flag(uint32_t op) {
	switch (op) {
	case PNOU_CTL_EXIT_VSH: return PNOU_HELLO_F_CTL_EXIT_VSH;
	case PNOU_CTL_LOADEXEC: return PNOU_HELLO_F_CTL_LOADEXEC;
	case PNOU_CTL_COLD_RESET: return PNOU_HELLO_F_CTL_COLD_RESET;
	default: return 0;
	}
}

void Bridge::ctl(uint32_t op, const std::string &path, CtlDone done) {
	if (!session_) {
		done(false, "no session");  // HOST-71
		return;
	}
	const uint16_t flag = ctl_flag(op);
	if (!flag || !(helloFlags_ & flag)) {
		done(false, std::string("the PSP build does not have ") + ctlOpName(op));  // WIRE-92
		return;
	}
	pnou_ctl_req q{};
	q.op = op;
	if (path.size() >= sizeof(q.path)) {
		done(false, "path too long");
		return;
	}
	memcpy(q.path, path.data(), path.size());
	uint32_t seq = ctlSeq_++;
	if (ctlSeq_ == 0) ctlSeq_ = 0x40000000;
	ctl_[seq] = PendingCtl{ now_us() + 3000000, std::move(done) };  // HOST-72
	LOGI("bridge: CTL %s %s", ctlOpName(op), path.c_str());
	MessageBuilder b(PNOU_CTL, seq);
	b.add(q);
	send(b.finish());
}

void Bridge::onCtlReply(const Message &m) {
	auto it = ctl_.find(m.hdr.seq);
	if (it == ctl_.end()) return;
	PendingCtl p = std::move(it->second);
	ctl_.erase(it);
	pnou_reply r{};
	if (!m.read(0, &r)) {
		p.done(false, "bad reply");
	} else if (r.ret == 0) {
		LOGI("bridge: CTL accepted. The PSP restarts.");
		p.done(true, "");
	} else if (r.err == PNOU_EINVAL) {
		p.done(false, "the PSP refused the request (EINVAL: path must be ms0:/ or ef0:/ and end in .PBP)");
	} else if (r.err == PNOU_EOPNOTSUPP) {
		p.done(false, "the PSP does not support this operation (EOPNOTSUPP)");
	} else {
		p.done(false, "PSP error " + std::to_string(r.err));
	}
}

uint32_t Bridge::pspIp() const {
	return config_.hasIpOverride ? config_.ipOverride : net_.ip;
}

void Bridge::handleHello(const Message &m) {
	pnou_hello_req req{};
	if (!m.read(0, &req)) {
		replyBadLength(m);
		return;
	}
	if (req.min_version > PNOU_VERSION || req.max_version < PNOU_VERSION) {
		LOGE("bridge: HELLO wants versions %u..%u, this host has %u", req.min_version, req.max_version, PNOU_VERSION);
		send(make_error_reply(PNOU_HELLO, m.hdr.seq, -1, PNOU_EINVAL));
		return;
	}
	closeSession("new HELLO");  // WIRE-31

	net_ = netinfo_query();
	std::random_device rd;
	sessionId_ = ((uint64_t)rd() << 32) | rd();
	maxPayload_ = std::min<uint32_t>(req.max_payload, config_.maxPayload);
	link_->setMaxPayload(PNOU_MAX_PAYLOAD);
	if (req.flags & PNOU_HELLO_F_CREDIT) {
		// WIRE-80: the PSPLINK ring buffer drops data that it has no room for.
		link_->setCreditWindow(PNOU_PSPLINK_WINDOW);
		maxPayload_ = std::min<uint32_t>(maxPayload_, PNOU_PSPLINK_WINDOW - PNOU_HDR_SIZE);
	} else {
		link_->setCreditWindow(0);
	}
	session_ = true;
	helloFlags_ = req.flags;

	char gameId[17] = {};
	memcpy(gameId, req.game_id, 16);
	LOGI("bridge: HELLO from PSP model %u, firmware %08x, MAC %02x:%02x:%02x:%02x:%02x:%02x, game '%s'",  // HOST-21
		req.psp_model, req.fw_version, req.mac[0], req.mac[1], req.mac[2], req.mac[3], req.mac[4], req.mac[5], gameId);

	pnou_hello_rep rep{};
	rep.version = PNOU_VERSION;
	rep.max_payload = maxPayload_;
	rep.session_id = sessionId_;
	rep.ip = pspIp();
	rep.netmask = net_.netmask;
	rep.gateway = net_.gateway;
	rep.dns1 = config_.hasDnsOverride ? config_.dnsOverride : net_.dns1;
	rep.dns2 = config_.hasDnsOverride ? 0 : net_.dns2;
	// A fixed, locally administered BSSID.
	const uint8_t bssid[6] = { 0x02, 0x50, 0x4E, 0x4F, 0x55, 0x01 };
	memcpy(rep.bssid, bssid, 6);
	strncpy(rep.ssid, config_.ssid.c_str(), sizeof(rep.ssid) - 1);
	strncpy(rep.host_name, net_.hostName.c_str(), sizeof(rep.host_name) - 1);
	MessageBuilder b(PNOU_HELLO | PNOU_TYPE_REPLY, m.hdr.seq);
	b.add(rep);
	send(b.finish());
	LOGI("bridge: session %016llx open. PSP IP %s, max payload %u%s", (unsigned long long)sessionId_,
		ip_to_string(rep.ip).c_str(), maxPayload_, (req.flags & PNOU_HELLO_F_CREDIT) ? ", credit flow control" : "");
}

// ---- Dispatch --------------------------------------------------------------

void Bridge::handle(const Message &m) {
	if (m.hdr.version != PNOU_VERSION && m.baseType() != PNOU_HELLO) {
		LOGW("bridge: dropped %s with version %u", pnou_type_name(m.hdr.type), m.hdr.version);  // WIRE-21
		return;
	}
	if (m.isReply()) {
		if (m.baseType() == PNOU_CTL) {
			onCtlReply(m);
		}
		// Else replies to host PINGs. Nothing else is expected.
		return;
	}
	LOGT("bridge: <- %s seq=%u len=%u", pnou_type_name(m.hdr.type), m.hdr.seq, m.hdr.length);
	switch (m.hdr.type) {
	case PNOU_HELLO:
		handleHello(m);
		return;
	case PNOU_PING: {
		MessageBuilder b(PNOU_PING | PNOU_TYPE_REPLY, m.hdr.seq);
		b.append(m.payload.data(), m.payload.size());
		send(b.finish());
		return;
	}
	case PNOU_BYE:
		closeSession("BYE from PSP");
		return;
	case PNOU_CREDIT: {
		uint32_t bytes;
		if (m.read(0, &bytes)) {
			link_->addCredit(bytes);
		}
		return;
	}
	case PNOU_CANCEL: {
		uint32_t seq;
		if (m.read(0, &seq)) {
			// WIRE-60, HOST-44: remove with no reply.
			parked_.erase(std::remove_if(parked_.begin(), parked_.end(), [&](const Parked &p) { return p.seq == seq; }), parked_.end());
			resolving_.erase(seq);
			atonBufLen_.erase(seq);
		}
		return;
	}
	case PNOU_LOG: {
		pnou_log_hdr lh{};
		if (m.read(0, &lh)) {
			static const char *src[] = { "B", "A", "test" };
			const std::string text(m.payload.begin() + sizeof(lh), m.payload.end());
			const LogLevel lvl = lh.level <= 3 ? (LogLevel)lh.level : LogLevel::Info;
			log_msg(lvl, "PSP[%s] %s", lh.source < 3 ? src[lh.source] : "?", text.c_str());  // WIRE-72
		}
		return;
	}
	default:
		handleRpc(m);
		return;
	}
}

void Bridge::handleRpc(const Message &m) {
	const uint8_t t = m.hdr.type;
	const bool known = (t >= PNOU_SOCKET && t <= PNOU_CBSTAT) || t == PNOU_RES_NTOA || t == PNOU_RES_ATON;
	if (!known) {
		send(make_error_reply(t, m.hdr.seq, -1, PNOU_EOPNOTSUPP));  // HOST-24
		return;
	}
	if (!session_) {
		send(make_error_reply(t, m.hdr.seq, -1, PNOU_ENETDOWN));
		return;
	}
	switch (t) {
	case PNOU_SOCKET: doSocket(m); break;
	case PNOU_BIND: doBind(m); break;
	case PNOU_LISTEN: doListen(m); break;
	case PNOU_SETSOCKOPT: doSetsockopt(m); break;
	case PNOU_GETSOCKOPT: doGetsockopt(m); break;
	case PNOU_GETNAME: doGetname(m); break;
	case PNOU_SHUTDOWN: doShutdown(m); break;
	case PNOU_CLOSE: doClose(m); break;
	case PNOU_ABORT: doAbort(m); break;
	case PNOU_INET_TERM: doInetTerm(m); break;
	case PNOU_ACCEPT:
	case PNOU_CONNECT:
	case PNOU_SENDTO:
	case PNOU_RECVFROM:
	case PNOU_POLL:
	case PNOU_SELECT:
		startBlocking(m);
		break;
	case PNOU_RES_NTOA:
	case PNOU_RES_ATON:
		doResolve(m);
		break;
	default:
		// SENDMSG, RECVMSG and CBSTAT are not built yet (DOC-01).
		send(make_error_reply(t, m.hdr.seq, -1, PNOU_EOPNOTSUPP));
		break;
	}
	if (needRetryAll_) {
		needRetryAll_ = false;
		retryAll();
	}
}

// ---- Replies ---------------------------------------------------------------

void Bridge::send(const std::vector<uint8_t> &bytes) {
	if (log_level() >= LogLevel::Trace && bytes.size() >= sizeof(pnou_hdr) + 8) {
		pnou_hdr h;
		pnou_reply r;
		memcpy(&h, bytes.data(), sizeof(h));
		memcpy(&r, bytes.data() + sizeof(h), sizeof(r));
		LOGT("bridge: -> %s seq=%u ret=%d err=%d len=%u", pnou_type_name(h.type), h.seq, r.ret, r.err, h.length);
	}
	link_->send(bytes);
}

std::vector<uint8_t> Bridge::buildReply(uint8_t type, uint32_t seq, int32_t ret, int32_t err, const void *data, size_t len) {
	if (ret < 0) {
		return make_error_reply(type, seq, ret, err);  // WIRE-43
	}
	MessageBuilder b(type | PNOU_TYPE_REPLY, seq);
	pnou_reply r{ ret, err };
	b.add(r);
	if (data && len) {
		b.append(data, len);
	}
	return b.finish();
}

void Bridge::reply(const Message &m, int32_t ret, int32_t err, const void *data, size_t len) {
	send(buildReply(m.hdr.type, m.hdr.seq, ret, err, data, len));
}

void Bridge::replyBadLength(const Message &m) {
	LOGW("bridge: %s seq=%u has a bad payload length %u", pnou_type_name(m.hdr.type), m.hdr.seq, m.hdr.length);
	send(make_error_reply(m.hdr.type, m.hdr.seq, -1, PNOU_EINVAL));
}

// ---- Socket helpers --------------------------------------------------------

uint16_t Bridge::hostPort(const InetSocket *s) const {
	sockaddr_in a{};
	socklen_t len = sizeof(a);
	if (getsockname(s->host, (sockaddr *)&a, &len) < 0) {
		return 0;
	}
	return ntohs(a.sin_port);
}

bool Bridge::hostConnected(const InetSocket *s) const {
	sockaddr_in a{};
	socklen_t len = sizeof(a);
	return getpeername(s->host, (sockaddr *)&a, &len) == 0;
}

// 4.4BSD in_pcbbind() rules, as PPSSPP IsInetPortInUse (pspautotests net/inet/reuse).
bool Bridge::portInUse(const InetSocket *s, uint32_t addr, uint16_t port) {
	const bool wildcard = (s->soOptions & (PSP_NET_INET_SO_REUSEADDR | PSP_NET_INET_SO_REUSEPORT)) == 0;
	for (int i = SocketTable::MIN_FD; i < SocketTable::COUNT; i++) {
		const InetSocket &o = sockets_.at(i);
		if (&o == s || !o.used || o.boundPort != port || is_tcp(&o) != is_tcp(s) || o.tcpClosed) {
			continue;
		}
		if (o.boundAddr != addr && (!wildcard || (o.boundAddr != INADDR_ANY && addr != INADDR_ANY))) {
			continue;
		}
		if ((s->soOptions & o.soOptions & PSP_NET_INET_SO_REUSEPORT) == 0) {
			return true;
		}
	}
	return false;
}

// ---- SOCKET, BIND, LISTEN --------------------------------------------------

void Bridge::doSocket(const Message &m) {
	pnou_socket_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	// As PPSSPP: anything but an AF_INET TCP, UDP or raw socket with a matching protocol is
	// EPROTONOSUPPORT (pspautotests net/inet/errors).
	const bool typeOk = r.type == PSP_NET_INET_SOCK_STREAM || r.type == PSP_NET_INET_SOCK_DGRAM || r.type == PSP_NET_INET_SOCK_RAW;
	const bool protoOk = r.protocol == 0 || r.type == PSP_NET_INET_SOCK_RAW ||
		(r.type == PSP_NET_INET_SOCK_STREAM && r.protocol == PSP_NET_INET_IPPROTO_TCP) ||
		(r.type == PSP_NET_INET_SOCK_DGRAM && r.protocol == PSP_NET_INET_IPPROTO_UDP);
	if (r.domain != PSP_NET_INET_AF_INET || !typeOk || !protoOk) {
		return reply(m, -1, ERROR_INET_EPROTONOSUPPORT);
	}
	const int host = socket(AF_INET, convertSocketTypePSP2Host(r.type) | SOCK_NONBLOCK | SOCK_CLOEXEC,
		convertSocketProtoPSP2Host(r.protocol));
	if (host < 0) {
		return reply(m, -1, xlat_errno(errno));
	}
	const int fd = sockets_.allocate();
	if (fd == 0) {
		close(host);
		return reply(m, -1, ERROR_INET_EMFILE);  // HOST-31
	}
	InetSocket &s = sockets_.at(fd);
	s.host = host;
	s.domain = r.domain;
	s.type = r.type;
	s.protocol = r.protocol;
	// TCP and UDP defaults from pspautotests net/inet/options (PPSSPP SocketManager::CreateSocket).
	const bool stream = r.type == PSP_NET_INET_SOCK_STREAM;
	s.sndBuf = stream ? 16384 : 9216;
	s.rcvBuf = stream ? 16384 : 41600;
	s.sndLowat = 2048;
	s.rcvLowat = 1;
	s.ipTtl = 64;
	// As PPSSPP: the host socket always has SO_REUSEADDR and SO_REUSEPORT. The PSP rules are in portInUse().
	int one = 1;
	setsockopt(host, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	setsockopt(host, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
	if (stream) {
		const int sndBuf = 65536;
		setsockopt(host, SOL_SOCKET, SO_SNDBUF, &sndBuf, sizeof(sndBuf));
	}
	LOGD("bridge: SOCKET %s/%s -> fd %d", inetSocketType2str(r.type).c_str(), inetSocketProto2str(r.protocol).c_str(), fd);
	reply(m, fd, 0);
}

void Bridge::doBind(const Message &m) {
	pnou_addr_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	InetSocket *s = sockets_.get(r.fd);
	if (!s) return reply(m, -1, ERROR_INET_EBADF);
	if (is_tcp(s) && s->tcpClosed) return reply(m, -1, ERROR_INET_EINVAL);
	// In 4.4BSD in_pcbbind() order (pspautotests net/inet/errors and reuse).
	if (s->boundPort != 0 || hostPort(s) != 0 || r.addrlen < sizeof(pnou_sockaddr)) {
		return reply(m, -1, ERROR_INET_EINVAL);
	}
	const uint32_t reqAddr = r.addr.sin_addr;
	const uint16_t reqPort = ntohs(r.addr.sin_port);
	if (r.addr.sin_family != PSP_NET_INET_AF_INET && reqAddr != INADDR_ANY) {
		return reply(m, -1, ERROR_INET_EADDRNOTAVAIL);
	}
	if (reqPort != 0 && portInUse(s, reqAddr, reqPort)) {
		return reply(m, -1, ERROR_INET_EADDRINUSE);
	}
	sockaddr_in a;
	const int len = xlat_sockaddr_to_host(r.addr, (int32_t)r.addrlen, &a);
	if (config_.hasIpOverride && a.sin_addr.s_addr == config_.ipOverride) {
		a.sin_addr.s_addr = INADDR_ANY;  // XLAT-20
	}
	if (bind(s->host, (sockaddr *)&a, len) < 0) {
		return reply(m, -1, xlat_errno(errno));
	}
	s->boundAddr = reqAddr;
	s->boundPort = reqPort;
	reply(m, 0, PNOU_ERR_KEEP);
}

void Bridge::doListen(const Message &m) {
	pnou_listen_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	InetSocket *s = sockets_.get(r.fd);
	if (!s) return reply(m, -1, ERROR_INET_EBADF);
	if (is_tcp(s)) {
		if (s->tcpClosed) return reply(m, -1, ERROR_INET_EINVAL);
		if (hostConnected(s)) {
			// 4.4BSD makes a listener of it, which the host will not (pspautotests net/inet/states).
			return reply(m, 0, PNOU_ERR_KEEP);
		}
		if (hostPort(s) == 0) {
			sockaddr_in any{};
			any.sin_family = AF_INET;
			bind(s->host, (sockaddr *)&any, sizeof(any));
		}
	}
	if (::listen(s->host, r.backlog == PSP_NET_INET_SOMAXCONN ? SOMAXCONN : r.backlog) < 0) {
		return reply(m, -1, xlat_errno(errno));
	}
	s->listening = true;
	reply(m, 0, PNOU_ERR_KEEP);
}

// ---- SETSOCKOPT, GETSOCKOPT (PPSSPP InetSetsockopt / sceNetInetGetsockopt) --

static bool is_flag_option(int name) {
	switch (name) {
	case PSP_NET_INET_SO_DEBUG:
	case PSP_NET_INET_SO_REUSEADDR:
	case PSP_NET_INET_SO_KEEPALIVE:
	case PSP_NET_INET_SO_DONTROUTE:
	case PSP_NET_INET_SO_BROADCAST:
	case PSP_NET_INET_SO_USELOOPBACK:
	case PSP_NET_INET_SO_OOBINLINE:
	case PSP_NET_INET_SO_REUSEPORT:
	case PSP_NET_INET_SO_TIMESTAMP:
		return true;
	default:
		return false;
	}
}

static bool is_host_flag_option(int name) {
	return name == PSP_NET_INET_SO_KEEPALIVE || name == PSP_NET_INET_SO_DONTROUTE ||
		name == PSP_NET_INET_SO_BROADCAST || name == PSP_NET_INET_SO_OOBINLINE;
}

static bool is_protocol_level(const InetSocket *s, int level) {
	return level == PSP_NET_INET_IPPROTO_IP || (level == PSP_NET_INET_IPPROTO_TCP && s->type == PSP_NET_INET_SOCK_STREAM);
}

void Bridge::doSetsockopt(const Message &m) {
	pnou_sockopt_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	const uint8_t *optval = m.payload.data() + sizeof(r);
	const size_t have = m.payload.size() - sizeof(r);
	if (r.optlen > have) return replyBadLength(m);
	InetSocket *s = sockets_.get(r.fd);
	if (!s) return reply(m, -1, ERROR_INET_EBADF);
	uint32_t v = 0;
	if (r.optlen >= 4) memcpy(&v, optval, 4);

	if (r.level != PSP_NET_INET_SOL_SOCKET) {
		if (!is_protocol_level(s, r.level)) return reply(m, -1, ERROR_INET_EINVAL);
		if (!xlat_protocol_option_known(r.level, r.name)) return reply(m, -1, ERROR_INET_ENOPROTOOPT);  // XLAT-02
		if (setsockopt(s->host, xlat_sockopt_level_to_host(r.level), xlat_sockopt_name_to_host(r.name, r.level), optval, r.optlen) < 0) {
			return reply(m, -1, xlat_errno(errno));
		}
		if (r.level == PSP_NET_INET_IPPROTO_IP && r.name == PSP_NET_INET_IP_TTL && r.optlen >= 4) {
			s->ipTtl = (int)v;
		}
		return reply(m, 0, 0);
	}

	switch (r.name) {
	case PSP_NET_INET_SO_NOSIGPIPE:
	case PSP_NET_INET_SO_ONESBCAST:
		// PPSSPP ignores both and reports success.
		return reply(m, 0, 0);
	default:
		break;
	}
	const uint32_t need = r.name == PSP_NET_INET_SO_LINGER ? 8 : 4;
	if (r.optlen < need) return reply(m, -1, ERROR_INET_EINVAL);

	switch (r.name) {
	case PSP_NET_INET_SO_LINGER: {
		int32_t onoff, secs;
		memcpy(&onoff, optval, 4);
		memcpy(&secs, optval + 4, 4);
		s->soOptions = onoff ? (s->soOptions | PSP_NET_INET_SO_LINGER) : (s->soOptions & ~PSP_NET_INET_SO_LINGER);
		s->lingerTime = secs;
		linger l{ onoff ? 1 : 0, secs };
		setsockopt(s->host, SOL_SOCKET, SO_LINGER, &l, sizeof(l));
		return reply(m, 0, 0);
	}
	case PSP_NET_INET_SO_SNDBUF:
	case PSP_NET_INET_SO_RCVBUF:
		if ((int32_t)v < 1) return reply(m, -1, ERROR_INET_EINVAL);
		if ((int32_t)v > INET_MAX_SOCKET_BUFFER) return reply(m, -1, ERROR_INET_ENOBUFS);
		(r.name == PSP_NET_INET_SO_SNDBUF ? s->sndBuf : s->rcvBuf) = (int)v;
		setsockopt(s->host, SOL_SOCKET, r.name == PSP_NET_INET_SO_SNDBUF ? SO_SNDBUF : SO_RCVBUF, &v, sizeof(v));
		return reply(m, 0, 0);
	case PSP_NET_INET_SO_SNDLOWAT:
	case PSP_NET_INET_SO_RCVLOWAT:
		if ((int32_t)v < 1) return reply(m, -1, ERROR_INET_EINVAL);
		(r.name == PSP_NET_INET_SO_SNDLOWAT ? s->sndLowat : s->rcvLowat) = (int)v;
		return reply(m, 0, 0);
	case PSP_NET_INET_SO_SNDTIMEO:
	case PSP_NET_INET_SO_RCVTIMEO:
		// One u32 in microseconds (PPSSPP). Kept here; the host socket stays non-blocking.
		(r.name == PSP_NET_INET_SO_RCVTIMEO ? s->recvTimeoutUs : s->sendTimeoutUs) = v;
		return reply(m, 0, 0);
	case PSP_NET_INET_SO_NBIO:
		s->nonblocking = v != 0;
		return reply(m, 0, 0);
	default:
		break;
	}
	if (!is_flag_option(r.name)) return reply(m, -1, ERROR_INET_ENOPROTOOPT);
	s->soOptions = v ? (s->soOptions | r.name) : (s->soOptions & ~(uint32_t)r.name);
	if (is_host_flag_option(r.name)) {
		const int hv = v ? 1 : 0;
		setsockopt(s->host, SOL_SOCKET, xlat_sockopt_name_to_host(r.name, r.level), &hv, sizeof(hv));
	}
	reply(m, 0, 0);
}

void Bridge::doGetsockopt(const Message &m) {
	pnou_sockopt_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	InetSocket *s = sockets_.get(r.fd);
	if (!s) return reply(m, -1, ERROR_INET_EBADF);

	alignas(4) uint8_t value[40] = {};  // Room for IP_OPTIONS (40 bytes).
	uint32_t valueLen = 4;
	if (r.level != PSP_NET_INET_SOL_SOCKET) {
		if (!is_protocol_level(s, r.level)) return reply(m, -1, ERROR_INET_EINVAL);
		if (!xlat_protocol_option_known(r.level, r.name)) return reply(m, -1, ERROR_INET_ENOPROTOOPT);
		socklen_t hostLen = sizeof(value);
		if (r.level == PSP_NET_INET_IPPROTO_IP && r.name == PSP_NET_INET_IP_TTL) {
			memcpy(value, &s->ipTtl, 4);
		} else if (getsockopt(s->host, xlat_sockopt_level_to_host(r.level), xlat_sockopt_name_to_host(r.name, r.level), value, &hostLen) < 0) {
			return reply(m, -1, xlat_errno(errno));
		} else {
			valueLen = hostLen;
		}
		if (r.level == PSP_NET_INET_IPPROTO_TCP && r.name == PSP_NET_INET_TCP_NODELAY) {
			// BSD's TF_NODELAY flag as an int (pspautotests net/inet/options).
			uint32_t on = 0;
			memcpy(&on, value, std::min<uint32_t>(valueLen, 4));
			const uint32_t out = on ? 4 : 0;
			memcpy(value, &out, 4);
			valueLen = 4;
		}
	} else {
		uint32_t w[2] = { 0, 0 };
		switch (r.name) {
		case PSP_NET_INET_SO_LINGER:
			w[0] = s->soOptions & PSP_NET_INET_SO_LINGER;
			w[1] = (uint32_t)s->lingerTime;
			valueLen = 8;
			break;
		case PSP_NET_INET_SO_SNDBUF: w[0] = s->sndBuf; break;
		case PSP_NET_INET_SO_RCVBUF: w[0] = s->rcvBuf; break;
		case PSP_NET_INET_SO_SNDLOWAT: w[0] = s->sndLowat; break;
		case PSP_NET_INET_SO_RCVLOWAT: w[0] = s->rcvLowat; break;
		// Read back in 10 ms ticks: 250000 reads as 25 (pspautotests net/inet/options).
		case PSP_NET_INET_SO_SNDTIMEO: w[0] = s->sendTimeoutUs / 10000; break;
		case PSP_NET_INET_SO_RCVTIMEO: w[0] = s->recvTimeoutUs / 10000; break;
		case PSP_NET_INET_SO_TYPE: w[0] = s->type; break;
		case PSP_NET_INET_SO_NBIO: w[0] = s->nonblocking ? 0x80 : 0; break;
		case PSP_NET_INET_SO_NOSIGPIPE: w[0] = 0; break;
		case PSP_NET_INET_SO_ERROR: {
			int he = 0;
			socklen_t hl = sizeof(he);
			if (getsockopt(s->host, SOL_SOCKET, SO_ERROR, &he, &hl) < 0) return reply(m, -1, xlat_errno(errno));
			// An SCE error code, not an errno: ECONNREFUSED reads as 0x8001006F (pspautotests net/inet/tcp).
			w[0] = he ? (0x80010000u | (uint32_t)xlat_errno(he)) : 0;
			break;
		}
		default:
			if (!is_flag_option(r.name)) return reply(m, -1, ERROR_INET_ENOPROTOOPT);
			w[0] = s->soOptions & (uint32_t)r.name;
			break;
		}
		memcpy(value, w, sizeof(w));
	}
	// Copies as much as fits, and says how much that was (pspautotests net/inet/options).
	const uint32_t copyLen = std::min(valueLen, r.optlen);
	std::vector<uint8_t> out(sizeof(uint32_t) + copyLen);
	memcpy(out.data(), &copyLen, 4);
	memcpy(out.data() + 4, value, copyLen);
	reply(m, 0, PNOU_ERR_KEEP, out.data(), out.size());
}

// ---- GETNAME, SHUTDOWN, CLOSE, ABORT, INET_TERM -----------------------------

void Bridge::doGetname(const Message &m) {
	pnou_getname_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	InetSocket *s = sockets_.get(r.fd);
	if (!s) return reply(m, -1, ERROR_INET_EBADF);
	sockaddr_in a{};
	socklen_t len = sizeof(a);
	const int res = r.which ? getpeername(s->host, (sockaddr *)&a, &len) : getsockname(s->host, (sockaddr *)&a, &len);
	if (res < 0) {
		int e = errno;
		if (r.which && e == EINVAL) e = ENOTCONN;  // 4.4BSD checks the connection first (pspautotests net/inet/errors)
		return reply(m, -1, xlat_errno(e));
	}
	if (!r.which && config_.hasIpOverride && a.sin_addr.s_addr == net_.ip) {
		a.sin_addr.s_addr = config_.ipOverride;  // XLAT-21
	}
	const pnou_sockaddr psp = xlat_sockaddr_to_psp(a);
	reply(m, 0, PNOU_ERR_KEEP, &psp, sizeof(psp));
}

void Bridge::doShutdown(const Message &m) {
	pnou_shutdown_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	InetSocket *s = sockets_.get(r.fd);
	if (!s) return reply(m, -1, ERROR_INET_EBADF);
	int how;
	switch (r.how) {
	case PSP_NET_INET_SHUT_RD: how = SHUT_RD; break;
	case PSP_NET_INET_SHUT_WR: how = SHUT_WR; break;
	case PSP_NET_INET_SHUT_RDWR: how = SHUT_RDWR; break;
	default: return reply(m, -1, ERROR_INET_EINVAL);
	}
	if (is_tcp(s)) {
		if (s->tcpClosed) return reply(m, -1, ERROR_INET_EINVAL);
		if (r.how != PSP_NET_INET_SHUT_RD && !hostConnected(s)) {
			s->tcpClosed = true;  // As 4.4BSD (PPSSPP sceNetInetShutdown).
		}
	}
	shutdown(s->host, how);
	needRetryAll_ = true;  // A parked accept or recv can complete now.
	reply(m, 0, PNOU_ERR_KEEP);
}

void Bridge::doClose(const Message &m) {
	pnou_close_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	InetSocket *s = sockets_.get(r.fd);
	if (!s) return reply(m, -1, ERROR_INET_EBADF);
	if (r.rst) {
		linger l{ 1, 0 };
		setsockopt(s->host, SOL_SOCKET, SO_LINGER, &l, sizeof(l));
	}
	sockets_.release(r.fd);
	completeParkedForFd(r.fd, ERROR_INET_EBADF);  // HOST-43
	needRetryAll_ = true;  // POLL and SELECT that include the fd.
	reply(m, 0, 0);
}

void Bridge::doAbort(const Message &m) {
	pnou_fd_req r{};
	if (!m.read(0, &r)) return replyBadLength(m);
	InetSocket *s = sockets_.get(r.fd);
	if (!s) return reply(m, -1, ERROR_INET_EBADF);
	// PPSSPP does shutdown(SHUT_RDWR). The bridge also completes the parked calls of the fd, because
	// they do not wait in the host kernel (HOST-42, Q-06).
	shutdown(s->host, SHUT_RDWR);
	completeParkedForFd(r.fd, ERROR_INET_EINTR);
	reply(m, 0, PNOU_ERR_KEEP);
}

void Bridge::doInetTerm(const Message &m) {
	for (int fd = SocketTable::MIN_FD; fd < SocketTable::COUNT; fd++) {
		if (sockets_.get(fd)) {
			completeParkedForFd(fd, ERROR_INET_EBADF);
		}
	}
	sockets_.releaseAll();
	needRetryAll_ = true;
	reply(m, 0, 0);
}

void Bridge::completeParkedForFd(int fd, int32_t err) {
	for (auto it = parked_.begin(); it != parked_.end();) {
		int32_t pfd = -1;
		if (it->type != PNOU_POLL && it->type != PNOU_SELECT) {
			it->req.read(0, &pfd);
		}
		if (pfd == fd) {
			send(make_error_reply(it->type, it->seq, -1, err));
			it = parked_.erase(it);
		} else {
			++it;
		}
	}
}

// ---- Blocking calls ----------------------------------------------------------

int64_t Bridge::waitUsFor(const Parked &p) {
	int32_t fd = -1;
	int32_t flags = 0;
	switch (p.type) {
	case PNOU_POLL: {
		pnou_poll_req r{};
		p.req.read(0, &r);
		// In milliseconds, as POSIX poll(). Negative waits with no limit (pspautotests net/inet/blocking).
		return r.timeout_ms < 0 ? -1 : (int64_t)r.timeout_ms * 1000;
	}
	case PNOU_SELECT: {
		pnou_select_req r{};
		p.req.read(0, &r);
		return r.has_timeout ? (int64_t)r.tv_sec * 1000000 + r.tv_usec : -1;
	}
	case PNOU_SENDTO:
	case PNOU_RECVFROM: {
		p.req.read(0, &fd);
		p.req.read(4, &flags);
		break;
	}
	default:
		p.req.read(0, &fd);
		break;
	}
	InetSocket *s = sockets_.get(fd);
	if (!s) return 0;
	if (s->nonblocking || (flags & PSP_NET_INET_MSG_DONTWAIT)) {
		return 0;
	}
	const bool sending = p.type == PNOU_SENDTO || p.type == PNOU_CONNECT;
	// Whole 10 ms ticks. Less than one tick is no timeout (PPSSPP SocketWaitUs, pspautotests net/inet/limits).
	const uint32_t ticks = (sending ? s->sendTimeoutUs : s->recvTimeoutUs) / 10000;
	return ticks == 0 ? -1 : (int64_t)ticks * 10000;
}

void Bridge::startBlocking(const Message &m) {
	Parked p;
	p.seq = m.hdr.seq;
	p.type = m.hdr.type;
	p.req = m;
	std::vector<uint8_t> out;
	Try t = p.type == PNOU_CONNECT ? tryConnect(p, &out, true) : tryOp(p, &out);
	if (t == Try::Done) {
		send(out);
		return;
	}
	const int64_t waitUs = waitUsFor(p);
	if (waitUs == 0) {
		send(wouldBlockReply(p));
		return;
	}
	p.deadline = waitUs < 0 ? -1 : now_us() + waitUs;
	LOGD("bridge: parked %s seq=%u wait=%lld us", pnou_type_name(p.type), p.seq, (long long)waitUs);
	parked_.push_back(std::move(p));
}

Bridge::Try Bridge::tryOp(Parked &p, std::vector<uint8_t> *reply) {
	p.waits.clear();
	switch (p.type) {
	case PNOU_ACCEPT: return tryAccept(p, reply);
	case PNOU_CONNECT: return tryConnect(p, reply, false);
	case PNOU_SENDTO: return trySendto(p, reply);
	case PNOU_RECVFROM: return tryRecvfrom(p, reply);
	case PNOU_POLL: return tryPoll(p, reply);
	case PNOU_SELECT: return trySelect(p, reply);
	default:
		*reply = make_error_reply(p.type, p.seq, -1, PNOU_EOPNOTSUPP);
		return Try::Done;
	}
}

std::vector<uint8_t> Bridge::wouldBlockReply(const Parked &p) {
	switch (p.type) {
	case PNOU_POLL: {
		pnou_poll_req r{};
		p.req.read(0, &r);
		std::vector<int16_t> revents(r.nfds, 0);
		return buildReply(p.type, p.seq, 0, PNOU_ERR_KEEP, revents.data(), revents.size() * 2);
	}
	case PNOU_SELECT: {
		uint8_t sets[3][PNOU_FDSET_BYTES] = {};
		return buildReply(p.type, p.seq, 0, PNOU_ERR_KEEP, sets, sizeof(sets));
	}
	case PNOU_CONNECT:
		return make_error_reply(p.type, p.seq, -1, ERROR_INET_EINPROGRESS);
	case PNOU_SENDTO:
		if (p.sent > 0) {
			const pnou_sendto_rep rep{ 0 };
			return buildReply(p.type, p.seq, (int32_t)p.sent, PNOU_ERR_KEEP, &rep, sizeof(rep));
		}
		return make_error_reply(p.type, p.seq, -1, ERROR_INET_EAGAIN);
	default:
		return make_error_reply(p.type, p.seq, -1, ERROR_INET_EAGAIN);
	}
}

Bridge::Try Bridge::tryAccept(Parked &p, std::vector<uint8_t> *reply) {
	pnou_accept_req r{};
	if (!p.req.read(0, &r)) {
		*reply = make_error_reply(p.type, p.seq, -1, PNOU_EINVAL);
		return Try::Done;
	}
	InetSocket *s = sockets_.get(r.fd);
	if (!s) { *reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EBADF); return Try::Done; }
	if (is_tcp(s) && s->tcpClosed) { *reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EINVAL); return Try::Done; }
	sockaddr_in a{};
	socklen_t len = sizeof(a);
	const int nh = accept4(s->host, (sockaddr *)&a, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (nh < 0) {
		if (would_block(errno)) {
			p.waits.push_back({ s->host, POLLIN, 0 });
			return Try::WouldBlock;
		}
		*reply = make_error_reply(p.type, p.seq, -1, xlat_errno(errno));
		return Try::Done;
	}
	const int nfd = sockets_.allocate();
	if (nfd == 0) {
		close(nh);
		*reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EMFILE);
		return Try::Done;
	}
	// Options and all, like BSD's sonewconn() (PPSSPP SocketManager::AdoptSocket).
	InetSocket &ns = sockets_.at(nfd);
	ns = *sockets_.get(r.fd);
	ns.host = nh;
	ns.boundPort = 0;
	ns.tcpClosed = false;
	ns.listening = false;
	const pnou_sockaddr psp = xlat_sockaddr_to_psp(a);
	*reply = buildReply(p.type, p.seq, nfd, PNOU_ERR_KEEP, r.want_addr ? &psp : nullptr, r.want_addr ? sizeof(psp) : 0);
	return Try::Done;
}

Bridge::Try Bridge::tryConnect(Parked &p, std::vector<uint8_t> *reply, bool first) {
	pnou_addr_req r{};
	if (!p.req.read(0, &r)) {
		*reply = make_error_reply(p.type, p.seq, -1, PNOU_EINVAL);
		return Try::Done;
	}
	InetSocket *s = sockets_.get(r.fd);
	if (!s) { *reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EBADF); return Try::Done; }

	if (!first) {
		// PPSSPP TryConnectDone: writable means done. SO_ERROR has the result.
		pollfd pf{ s->host, POLLOUT, 0 };
		if (poll(&pf, 1, 0) == 0) {
			p.waits.push_back({ s->host, POLLOUT, 0 });
			return Try::WouldBlock;
		}
		int se = 0;
		socklen_t sl = sizeof(se);
		if (getsockopt(s->host, SOL_SOCKET, SO_ERROR, &se, &sl) < 0) se = errno;
		if (se != 0) {
			s->tcpClosed = is_tcp(s);
			*reply = make_error_reply(p.type, p.seq, -1, xlat_errno(se));
			return Try::Done;
		}
		*reply = buildReply(p.type, p.seq, 0, PNOU_ERR_KEEP);
		return Try::Done;
	}

	if (is_tcp(s) && s->tcpClosed) { *reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EINVAL); return Try::Done; }
	if (s->listening) {
		// PPSSPP decides this itself: Linux says EISCONN (pspautotests net/inet/states).
		*reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EOPNOTSUPP);
		return Try::Done;
	}
	sockaddr_in a;
	const int len = xlat_sockaddr_to_host(r.addr, (int32_t)r.addrlen, &a);
	if (config_.hasIpOverride && a.sin_addr.s_addr == config_.ipOverride) {
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // XLAT-22
	}
	int res = connect(s->host, (sockaddr *)&a, len);
	int e = res < 0 ? errno : 0;
	if (res < 0 && e == EALREADY && hostConnected(s)) {
		e = EISCONN;  // As PPSSPP (pspautotests net/inet/states).
	}
	if (res < 0 && connect_in_progress(e) && e != EALREADY) {
		p.waits.push_back({ s->host, POLLOUT, 0 });
		return Try::WouldBlock;  // startBlocking() parks it, or gives EINPROGRESS for a non-blocking socket.
	}
	if (res < 0) {
		if (is_tcp(s) && !connect_in_progress(e) && e != EISCONN) {
			s->tcpClosed = true;  // A failed connect throws the TCP state away (pspautotests net/inet/errors).
		}
		*reply = make_error_reply(p.type, p.seq, -1, xlat_errno(e));
		return Try::Done;
	}
	*reply = buildReply(p.type, p.seq, 0, PNOU_ERR_KEEP);
	return Try::Done;
}

Bridge::Try Bridge::trySendto(Parked &p, std::vector<uint8_t> *reply) {
	pnou_sendto_req r{};
	if (!p.req.read(0, &r)) {
		*reply = make_error_reply(p.type, p.seq, -1, PNOU_EINVAL);
		return Try::Done;
	}
	InetSocket *s = sockets_.get(r.fd);
	if (!s) { *reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EBADF); return Try::Done; }
	const uint8_t *data = p.req.payload.data() + sizeof(r);
	const uint32_t len = (uint32_t)(p.req.payload.size() - sizeof(r));
	const bool stream = is_tcp(s);
	const bool blocking = !s->nonblocking && !(r.flags & PSP_NET_INET_MSG_DONTWAIT);

	if (!stream && len > (uint32_t)s->sndBuf) {
		// 4.4BSD sosend(): an atomic send larger than the send buffer is EMSGSIZE (WIRE-52).
		*reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EMSGSIZE);
		return Try::Done;
	}
	sockaddr_in a{};
	int alen = 0;
	if (r.addrlen > 0) {
		alen = xlat_sockaddr_to_host(r.addr, (int32_t)r.addrlen, &a);
		if (config_.hasIpOverride && a.sin_addr.s_addr == config_.ipOverride) {
			a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // XLAT-22
		}
	}
	const int hflags = xlat_msg_flags_to_host(r.flags) | MSG_NOSIGNAL;
	for (;;) {
		const ssize_t n = sendto(s->host, data + p.sent, len - p.sent, hflags, alen ? (sockaddr *)&a : nullptr, alen);
		if (n < 0) {
			const int e = errno;
			if (would_block(e)) {
				p.waits.push_back({ s->host, POLLOUT, 0 });
				return Try::WouldBlock;
			}
			if (p.sent > 0) break;  // UNET-33: report what was sent.
			// An unconnected UDP socket with no address is EDESTADDRREQ (PPSSPP SetSendErrno).
			const int32_t pe = (!stream && e == ENOTCONN) ? ERROR_INET_EDESTADDRREQ : xlat_errno(e);
			*reply = make_error_reply(p.type, p.seq, -1, pe);
			return Try::Done;
		}
		p.sent += (uint32_t)n;
		// HOST-46: a blocking stream send sends all its bytes before the reply.
		if (!stream || !blocking || p.sent >= len) break;
	}
	const pnou_sendto_rep rep{ (stream && blocking) ? 1u : 0u };
	*reply = buildReply(p.type, p.seq, (int32_t)p.sent, PNOU_ERR_KEEP, &rep, sizeof(rep));
	return Try::Done;
}

Bridge::Try Bridge::tryRecvfrom(Parked &p, std::vector<uint8_t> *reply) {
	pnou_recvfrom_req r{};
	if (!p.req.read(0, &r)) {
		*reply = make_error_reply(p.type, p.seq, -1, PNOU_EINVAL);
		return Try::Done;
	}
	InetSocket *s = sockets_.get(r.fd);
	if (!s) { *reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EBADF); return Try::Done; }
	// WIRE-51: the reply must fit in max_payload.
	const uint32_t limit = maxPayload_ - (uint32_t)(sizeof(pnou_reply) + sizeof(pnou_sockaddr));
	const uint32_t want = std::min(r.len, limit);
	std::vector<uint8_t> out(sizeof(pnou_sockaddr) + want);
	sockaddr_in a{};
	socklen_t alen = sizeof(a);
	const ssize_t n = recvfrom(s->host, out.data() + sizeof(pnou_sockaddr), want,
		xlat_msg_flags_to_host(r.flags) | MSG_NOSIGNAL, (sockaddr *)&a, &alen);
	if (n < 0) {
		if (would_block(errno)) {
			p.waits.push_back({ s->host, POLLIN, 0 });
			return Try::WouldBlock;
		}
		*reply = make_error_reply(p.type, p.seq, -1, xlat_errno(errno));
		return Try::Done;
	}
	const uint32_t got = std::min<uint32_t>((uint32_t)n, want);  // MSG_TRUNC can give more than want.
	pnou_sockaddr psp{};
	if (alen >= sizeof(sockaddr_in) && a.sin_family == AF_INET) {
		psp = xlat_sockaddr_to_psp(a);
	}  // Else sin_len 0: no address (DOC-10 5.4).
	memcpy(out.data(), &psp, sizeof(psp));
	const uint8_t *data = r.want_addr ? out.data() : out.data() + sizeof(pnou_sockaddr);
	const size_t dlen = (r.want_addr ? sizeof(pnou_sockaddr) : 0) + got;
	*reply = buildReply(p.type, p.seq, (int32_t)n, PNOU_ERR_KEEP, data, dlen);
	return Try::Done;
}

// Readiness of one host socket, as PPSSPP CheckHostSockets maps poll() for select(): a hung-up
// socket also counts as readable and writable.
struct Ready { bool read, write, except; };
static bool check_host(int host, bool r, bool w, bool x, Ready *out, int *err) {
	pollfd pf{ host, (short)((r ? POLLIN : 0) | (w ? POLLOUT : 0) | (x ? POLLPRI : 0)), 0 };
	if (poll(&pf, 1, 0) < 0) {
		*err = errno;
		return false;
	}
	if (pf.revents & POLLNVAL) {
		*err = EBADF;
		return false;
	}
	out->read = r && (pf.revents & (POLLIN | POLLHUP | POLLERR));
	out->write = w && (pf.revents & (POLLOUT | POLLERR | POLLHUP));
	out->except = x && (pf.revents & POLLPRI) && !(pf.revents & POLLHUP);
	return true;
}

Bridge::Try Bridge::tryPoll(Parked &p, std::vector<uint8_t> *reply) {
	pnou_poll_req r{};
	if (!p.req.read(0, &r)) {
		*reply = make_error_reply(p.type, p.seq, -1, PNOU_EINVAL);
		return Try::Done;
	}
	const uint32_t nfds = std::min<uint32_t>(r.nfds, 256);
	if (p.req.payload.size() < sizeof(r) + nfds * sizeof(pnou_pollfd)) {
		*reply = make_error_reply(p.type, p.seq, -1, PNOU_EINVAL);
		return Try::Done;
	}
	std::vector<int16_t> revents(r.nfds, 0);
	int ready = 0;
	for (uint32_t i = 0; i < nfds; i++) {
		pnou_pollfd pf;
		p.req.read(sizeof(r) + i * sizeof(pnou_pollfd), &pf);
		InetSocket *s = sockets_.get(pf.fd);
		if (!s) {
			revents[i] = INET_POLLNVAL;  // As on hardware (pspautotests net/inet/poll).
			ready++;
			continue;
		}
		const bool wr = pf.events & (INET_POLLRDNORM | INET_POLLIN);
		const bool ww = pf.events & (INET_POLLWRNORM | INET_POLLOUT);
		const bool wx = pf.events & (INET_POLLRDBAND | INET_POLLPRI);
		Ready rd{};
		int e = 0;
		if (!check_host(s->host, wr, ww, wx, &rd, &e)) {
			*reply = make_error_reply(p.type, p.seq, -1, xlat_errno(e));
			return Try::Done;
		}
		// Only what was asked for: no POLLHUP or POLLERR (pspautotests net/inet/polledge).
		int16_t rv = 0;
		if (rd.read) rv |= INET_POLLRDNORM | INET_POLLIN;
		if (rd.write) rv |= INET_POLLWRNORM | INET_POLLOUT;
		if (rd.except) rv |= INET_POLLRDBAND | INET_POLLPRI;
		rv &= pf.events;
		revents[i] = rv;
		if (rv) ready++;
		p.waits.push_back({ s->host, (short)((wr ? POLLIN : 0) | (ww ? POLLOUT : 0) | (wx ? POLLPRI : 0)), 0 });
	}
	if (ready == 0) {
		return Try::WouldBlock;
	}
	*reply = buildReply(p.type, p.seq, ready, PNOU_ERR_KEEP, revents.data(), revents.size() * 2);
	return Try::Done;
}

Bridge::Try Bridge::trySelect(Parked &p, std::vector<uint8_t> *reply) {
	pnou_select_req r{};
	if (!p.req.read(0, &r)) {
		*reply = make_error_reply(p.type, p.seq, -1, PNOU_EINVAL);
		return Try::Done;
	}
	if (r.has_timeout && r.tv_usec >= 1000000) {
		// Rejected before the sets are read (pspautotests net/inet/blocking).
		*reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EINVAL);
		return Try::Done;
	}
	const int nfds = std::min(r.nfds, 256);
	auto isset = [&](int set, int fd) {
		return (r.present_mask & (1u << set)) && (r.sets[set][fd >> 3] & (1u << (fd & 7)));
	};
	uint8_t out[3][PNOU_FDSET_BYTES] = {};
	int ready = 0;
	for (int fd = SocketTable::MIN_FD; fd < nfds; fd++) {
		const bool want[3] = { isset(0, fd), isset(1, fd), isset(2, fd) };
		if (!want[0] && !want[1] && !want[2]) continue;
		InetSocket *s = sockets_.get(fd);
		if (!s) {
			// Fails, and the sets stay as they are (pspautotests net/inet/polledge).
			*reply = make_error_reply(p.type, p.seq, -1, ERROR_INET_EBADF);
			return Try::Done;
		}
		Ready rd{};
		int e = 0;
		if (!check_host(s->host, want[0], want[1], want[2], &rd, &e)) {
			*reply = make_error_reply(p.type, p.seq, -1, xlat_errno(e));
			return Try::Done;
		}
		const bool got[3] = { rd.read, rd.write, rd.except };
		for (int set = 0; set < 3; set++) {
			if (got[set]) {
				out[set][fd >> 3] |= (uint8_t)(1u << (fd & 7));
				ready++;
			}
		}
		p.waits.push_back({ s->host, (short)((want[0] ? POLLIN : 0) | (want[1] ? POLLOUT : 0) | (want[2] ? POLLPRI : 0)), 0 });
	}
	if (ready == 0) {
		return Try::WouldBlock;  // Also a select() with nothing in its sets: a sleep.
	}
	*reply = buildReply(p.type, p.seq, ready, PNOU_ERR_KEEP, out, sizeof(out));
	return Try::Done;
}

// ---- Event loop support --------------------------------------------------------

size_t Bridge::addPollFds(std::vector<pollfd> *fds) {
	const size_t first = fds->size();
	for (const Parked &p : parked_) {
		for (const pollfd &w : p.waits) {
			fds->push_back({ w.fd, w.events, 0 });
		}
	}
	return first;
}

void Bridge::afterPoll(const std::vector<pollfd> &fds, size_t first) {
	std::map<int, short> ready;
	for (size_t i = first; i < fds.size(); i++) {
		if (fds[i].revents) ready[fds[i].fd] |= fds[i].revents;
	}
	if (ready.empty()) return;
	for (auto it = parked_.begin(); it != parked_.end();) {
		bool any = false;
		for (const pollfd &w : it->waits) {
			if (ready.count(w.fd)) { any = true; break; }
		}
		if (!any) { ++it; continue; }
		std::vector<uint8_t> out;
		if (tryOp(*it, &out) == Try::Done) {
			send(out);
			it = parked_.erase(it);
		} else {
			++it;
		}
	}
}

void Bridge::retryAll() {
	for (auto it = parked_.begin(); it != parked_.end();) {
		std::vector<uint8_t> out;
		if (tryOp(*it, &out) == Try::Done) {
			send(out);
			it = parked_.erase(it);
		} else {
			++it;
		}
	}
}

int64_t Bridge::usUntilNextDeadline() const {
	int64_t next = -1;
	for (const Parked &p : parked_) {
		if (p.deadline >= 0 && (next < 0 || p.deadline < next)) next = p.deadline;
	}
	for (const auto &kv : resolving_) {
		if (next < 0 || kv.second < next) next = kv.second;
	}
	for (const auto &kv : ctl_) {
		if (next < 0 || kv.second.deadline < next) next = kv.second.deadline;
	}
	if (next < 0) return -1;
	return std::max<int64_t>(0, next - now_us());
}

void Bridge::processDeadlines() {
	const int64_t now = now_us();
	for (auto it = parked_.begin(); it != parked_.end();) {
		if (it->deadline >= 0 && now >= it->deadline) {
			// One last try: the socket can be ready with no poll event yet (HOST-41).
			std::vector<uint8_t> out;
			if (tryOp(*it, &out) == Try::Done) {
				send(out);
			} else {
				send(wouldBlockReply(*it));
			}
			it = parked_.erase(it);
		} else {
			++it;
		}
	}
	for (auto it = resolving_.begin(); it != resolving_.end();) {
		if (now >= it->second) {
			const uint8_t type = atonBufLen_.count(it->first) ? PNOU_RES_ATON : PNOU_RES_NTOA;
			send(make_error_reply(type, it->first, (int32_t)PNOU_RES_ERR_TIMEOUT, 0));
			atonBufLen_.erase(it->first);
			it = resolving_.erase(it);
		} else {
			++it;
		}
	}
	for (auto it = ctl_.begin(); it != ctl_.end();) {
		if (now >= it->second.deadline) {
			CtlDone done = std::move(it->second.done);
			it = ctl_.erase(it);
			done(false, "timeout");  // HOST-72
		} else {
			++it;
		}
	}
}

// ---- Resolver ----------------------------------------------------------------

void Bridge::doResolve(const Message &m) {
	ResolveJob job;
	job.seq = m.hdr.seq;
	uint32_t timeoutS = 0, retries = 0;
	if (m.hdr.type == PNOU_RES_NTOA) {
		pnou_res_ntoa_req r{};
		if (!m.read(0, &r) || m.payload.size() - sizeof(r) < r.name_len) return replyBadLength(m);
		const char *name = (const char *)m.payload.data() + sizeof(r);
		job.name.assign(name, strnlen(name, r.name_len));
		timeoutS = r.timeout_s;
		retries = r.retries;
		job.timeoutS = timeoutS;
		job.retries = retries;
		uint32_t addr;
		if (resolver_->lookupOverride(job.name, &addr)) {
			LOGD("bridge: RES_NTOA %s -> %s (hosts file)", job.name.c_str(), ip_to_string(addr).c_str());
			return reply(m, 0, 0, &addr, sizeof(addr));
		}
	} else {
		pnou_res_aton_req r{};
		if (!m.read(0, &r)) return replyBadLength(m);
		job.reverse = true;
		job.addr = r.addr;
		timeoutS = r.timeout_s;
		retries = r.retries;
		atonBufLen_[job.seq] = r.buf_len;
	}
	// HOST-54: the total wait is not more than timeout x retries.
	const int64_t limitUs = (int64_t)std::max<uint32_t>(timeoutS, 1) * std::max<uint32_t>(retries, 1) * 1000000;
	resolving_[job.seq] = now_us() + limitUs;
	resolver_->submit(job);
}

void Bridge::onResolverReady() {
	for (const ResolveResult &r : resolver_->takeResults()) {
		if (!resolving_.count(r.seq)) {
			continue;  // Cancelled, timed out, or from an earlier session.
		}
		resolving_.erase(r.seq);
		if (!r.reverse) {
			if (r.error) {
				send(make_error_reply(PNOU_RES_NTOA, r.seq, (int32_t)r.error, 0));
			} else {
				send(buildReply(PNOU_RES_NTOA, r.seq, 0, 0, &r.addr, sizeof(r.addr)));
			}
			continue;
		}
		const uint32_t bufLen = atonBufLen_[r.seq];
		atonBufLen_.erase(r.seq);
		if (r.error) {
			send(make_error_reply(PNOU_RES_ATON, r.seq, (int32_t)r.error, 0));
			continue;
		}
		const uint32_t nameLen = (uint32_t)r.name.size() + 1;
		if (nameLen > bufLen) {
			send(make_error_reply(PNOU_RES_ATON, r.seq, (int32_t)0x8041040Cu, 0));  // BUF_NO_SPACE
			continue;
		}
		std::vector<uint8_t> out(4 + nameLen);
		memcpy(out.data(), &nameLen, 4);
		memcpy(out.data() + 4, r.name.c_str(), nameLen);
		send(buildReply(PNOU_RES_ATON, r.seq, 0, 0, out.data(), out.size()));
	}
}
