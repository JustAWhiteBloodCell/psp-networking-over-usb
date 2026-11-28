// pnou-agentd channel ports (DOC-66 section 8).
#include "agent_channels.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include "agent_server.h"
#include "log.h"
#include "pnou_agent.h"

AgentChannels::AgentChannels(AgentServer *server) : server_(server) {
	server_->onSession = [this] { onSession(); };
	server_->onSessionEnd = [this] { onSessionEnd(); };
	server_->onChanData = [this](uint32_t ch, const uint8_t *d, size_t n) { onData(ch, d, n); };
	server_->onChanCredit = [this](uint32_t ch, uint32_t bytes) {
		if (ch < kFirst || ch > kLast) return;
		chans_[ch].creditGot += bytes;
		chans_[ch].pspCredit += bytes;
		if (chans_[ch].pspCredit > server_->pspChanWindow()) chans_[ch].pspCredit = server_->pspChanWindow();
	};
}

AgentChannels::~AgentChannels() {
	server_->onSession = nullptr;
	server_->onSessionEnd = nullptr;
	server_->onChanData = nullptr;
	server_->onChanCredit = nullptr;
	for (Chan &c : chans_) {
		if (c.clientFd >= 0) close(c.clientFd);
		if (c.listenFd >= 0) close(c.listenFd);
	}
}

bool AgentChannels::listen(uint16_t base, std::string *error) {
	for (uint32_t ch = kFirst; ch <= kLast; ch++) {
		Chan &c = chans_[ch];
		c.listenFd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
		int one = 1;
		setsockopt(c.listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_port = htons(base ? (uint16_t)(base + ch) : 0);
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (bind(c.listenFd, (sockaddr *)&a, sizeof(a)) < 0 || ::listen(c.listenFd, 2) < 0) {
			*error = "channel " + std::to_string(ch) + " port: " + strerror(errno);
			return false;
		}
		socklen_t len = sizeof(a);
		getsockname(c.listenFd, (sockaddr *)&a, &len);
		c.port = ntohs(a.sin_port);
	}
	LOGI("agentd: channels 1 to 7 on 127.0.0.1:%u to %u", chans_[kFirst].port, chans_[kLast].port);
	return true;
}

size_t AgentChannels::addPollFds(std::vector<pollfd> *fds) const {
	const size_t first = fds->size();
	for (uint32_t ch = kFirst; ch <= kLast; ch++) {
		const Chan &c = chans_[ch];
		fds->push_back({ c.listenFd, POLLIN, 0 });
		short ev = 0;
		// Read from the client only within the credit of G (AGT-52).
		if (c.clientFd >= 0 && server_->sessionUp() && c.pspCredit > 0) ev |= POLLIN;
		if (c.clientFd >= 0 && !c.out.empty()) ev |= POLLOUT;
		fds->push_back({ c.clientFd >= 0 && ev ? c.clientFd : -1, ev, 0 });
	}
	return first;
}

void AgentChannels::afterPoll(const std::vector<pollfd> &fds, size_t first, size_t count) {
	if (count < 2 * kLast) return;
	for (uint32_t ch = kFirst; ch <= kLast; ch++) {
		const pollfd &l = fds[first + 2 * (ch - kFirst)];
		const pollfd &c = fds[first + 2 * (ch - kFirst) + 1];
		if (c.fd >= 0 && c.fd == chans_[ch].clientFd && c.revents) {
			if (c.revents & POLLOUT) flush(ch);
			if (chans_[ch].clientFd >= 0 && (c.revents & (POLLIN | POLLHUP | POLLERR))) readClient(ch);
		}
		if (l.revents & POLLIN) {
			const int fd = accept4(chans_[ch].listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
			if (fd < 0) continue;
			if (chans_[ch].clientFd >= 0) {
				LOGI("agentd: channel %u: a new client replaces the old one", ch);
				dropClient(ch);
			}
			int one = 1;
			setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
			chans_[ch].clientFd = fd;
			LOGD("agentd: channel %u: client connected", ch);
		}
	}
}

void AgentChannels::onSession() {
	for (uint32_t ch = kFirst; ch <= kLast; ch++) {
		chans_[ch].pspCredit = server_->pspChanWindow();  // G empties its rings (AGT-52)
		chans_[ch].out.clear();
	}
}

void AgentChannels::onSessionEnd() {
	for (uint32_t ch = kFirst; ch <= kLast; ch++) chans_[ch].pspCredit = 0;
}

void AgentChannels::onData(uint32_t ch, const uint8_t *data, size_t len) {
	if (ch < kFirst || ch > kLast || len == 0) return;
	Chan &c = chans_[ch];
	c.fromPsp += len;
	if (c.clientFd < 0) {
		// As usbhostfs_pc: no client, the data is lost. G gets its credit back.
		pnou_chan_credit cr{ ch, (uint32_t)len };
		server_->sendToPsp(PNOU_CHAN_CREDIT, &cr, sizeof(cr));
		return;
	}
	c.out.append((const char *)data, len);
	flush(ch);
}

void AgentChannels::flush(uint32_t ch) {
	Chan &c = chans_[ch];
	if (c.clientFd < 0 || c.out.empty()) return;
	const ssize_t n = send(c.clientFd, c.out.data(), c.out.size(), MSG_NOSIGNAL);
	if (n < 0) {
		if (errno == EAGAIN || errno == EINTR) return;
		dropClient(ch);
		return;
	}
	c.out.erase(0, (size_t)n);
	if (n > 0) {
		pnou_chan_credit cr{ ch, (uint32_t)n };
		server_->sendToPsp(PNOU_CHAN_CREDIT, &cr, sizeof(cr));
	}
}

void AgentChannels::readClient(uint32_t ch) {
	Chan &c = chans_[ch];
	// AGT-14: one CHAN_DATA fits in the PSP max payload.
	const uint32_t room = server_->pspMaxPayload() > 16 + sizeof(pnou_chan_hdr) ? server_->pspMaxPayload() - 16 - sizeof(pnou_chan_hdr) : 0;
	size_t want = std::min<size_t>(c.pspCredit, room);
	if (want == 0 || !server_->sessionUp()) {
		uint8_t probe;
		if (recv(c.clientFd, &probe, 1, MSG_PEEK) == 0) dropClient(ch);  // closed
		return;
	}
	std::vector<uint8_t> buf(want);
	const ssize_t n = recv(c.clientFd, buf.data(), want, 0);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		dropClient(ch);
		return;
	}
	if (n < 0) return;
	pnou_chan_hdr h{ ch };
	if (server_->sendToPsp(PNOU_CHAN_DATA, &h, sizeof(h), buf.data(), (size_t)n)) {
		c.pspCredit -= (uint32_t)n;
		c.toPsp += (uint64_t)n;
	}
}

std::string AgentChannels::describe() const {
	std::string out;
	for (uint32_t ch = kFirst; ch <= kLast; ch++) {
		const Chan &c = chans_[ch];
		if (c.clientFd < 0 && !c.fromPsp && !c.toPsp) continue;
		char b[128];
		snprintf(b, sizeof(b), " ch%u=%u/%zu/%llu/%llu/%llu%s", ch, c.pspCredit, c.out.size(),
			(unsigned long long)c.fromPsp, (unsigned long long)c.toPsp, (unsigned long long)c.creditGot,
			c.clientFd >= 0 ? "" : "(no client)");
		out += b;
	}
	return out;
}

void AgentChannels::dropClient(uint32_t ch) {
	Chan &c = chans_[ch];
	if (c.clientFd >= 0) close(c.clientFd);
	c.clientFd = -1;
	if (!c.out.empty()) {
		// The data is lost. G gets its credit back.
		pnou_chan_credit cr{ ch, (uint32_t)c.out.size() };
		server_->sendToPsp(PNOU_CHAN_CREDIT, &cr, sizeof(cr));
		c.out.clear();
	}
	LOGD("agentd: channel %u: client gone", ch);
}
