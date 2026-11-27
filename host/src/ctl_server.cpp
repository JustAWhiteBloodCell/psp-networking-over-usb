#include "ctl_server.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bridge.h"
#include "log.h"

CtlServer::~CtlServer() {
	for (const Client &c : clients_) close(c.fd);
	if (listenFd_ >= 0) close(listenFd_);
}

bool CtlServer::listen(uint16_t port, std::string *error) {
	listenFd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (listenFd_ < 0) {
		*error = std::string("control port: ") + strerror(errno);
		return false;
	}
	const int one = 1;
	setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons(port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // HOST-70, WIRE-96
	if (bind(listenFd_, (sockaddr *)&a, sizeof(a)) < 0 || ::listen(listenFd_, 4) < 0) {
		*error = "control port " + std::to_string(port) + ": " + strerror(errno);
		return false;
	}
	socklen_t len = sizeof(a);
	getsockname(listenFd_, (sockaddr *)&a, &len);
	port_ = ntohs(a.sin_port);
	LOGI("ctl: control port 127.0.0.1:%u", port_);
	return true;
}

size_t CtlServer::addPollFds(std::vector<pollfd> *fds) {
	const size_t first = fds->size();
	if (listenFd_ >= 0) fds->push_back({ listenFd_, POLLIN, 0 });
	for (const Client &c : clients_) fds->push_back({ c.fd, POLLIN, 0 });
	return first;
}

void CtlServer::afterPoll(const std::vector<pollfd> &fds, size_t first, size_t count) {
	if (listenFd_ < 0 || count == 0) return;
	// Clients first, by fd: command() can add or drop clients.
	std::vector<int> readable;
	for (size_t i = first + 1; i < first + count; i++) {
		if (fds[i].revents) readable.push_back(fds[i].fd);
	}
	for (int fd : readable) {
		size_t i = 0;
		while (i < clients_.size() && clients_[i].fd != fd) i++;
		if (i == clients_.size()) continue;
		char buf[512];
		const ssize_t n = recv(fd, buf, sizeof(buf), 0);
		if (n <= 0) {
			if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
			drop(i);
			continue;
		}
		clients_[i].in.append(buf, (size_t)n);
		const uint64_t id = clients_[i].id;
		for (;;) {
			auto c = std::find_if(clients_.begin(), clients_.end(), [&](const Client &x) { return x.id == id; });
			if (c == clients_.end()) break;
			const size_t nl = c->in.find('\n');
			if (nl == std::string::npos) {
				if (c->in.size() > 1024) drop((size_t)(c - clients_.begin()));
				break;
			}
			std::string line = c->in.substr(0, nl);
			c->in.erase(0, nl + 1);
			if (!line.empty() && line.back() == '\r') line.pop_back();
			command(id, line);
		}
	}
	if (fds[first].revents & POLLIN) {
		const int fd = accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
		if (fd >= 0) clients_.push_back({ fd, nextId_++, {} });
	}
}

void CtlServer::drop(size_t i) {
	close(clients_[i].fd);
	clients_.erase(clients_.begin() + (long)i);
}

void CtlServer::reply(uint64_t id, const std::string &line) {
	for (const Client &c : clients_) {
		if (c.id == id) {
			const std::string out = line + "\n";
			if (send(c.fd, out.data(), out.size(), MSG_NOSIGNAL) < 0) {
				LOGW("ctl: reply lost: %s", strerror(errno));
			}
			return;
		}
	}
}

void CtlServer::command(uint64_t id, const std::string &line) {
	const size_t sp = line.find(' ');
	const std::string cmd = line.substr(0, sp);
	const std::string arg = sp == std::string::npos ? "" : line.substr(sp + 1);
	if (cmd.empty()) return;
	if (cmd == "status") {
		std::string ops;
		const uint16_t f = bridge_->ctlOps();
		if (f & PNOU_HELLO_F_CTL_EXIT_VSH) ops += "exit-vsh,";
		if (f & PNOU_HELLO_F_CTL_LOADEXEC) ops += "loadexec,";
		if (f & PNOU_HELLO_F_CTL_COLD_RESET) ops += "cold-reset,";
		if (ops.empty()) ops = "none,";
		ops.pop_back();
		char idText[24];
		snprintf(idText, sizeof(idText), "%016llx", (unsigned long long)bridge_->sessionId());
		reply(id, std::string("ok session=") + (bridge_->hasSession() ? "1" : "0") + " id=" + idText + " ctl=" + ops);
		return;
	}
	uint32_t op = 0;
	if (cmd == "exit-vsh") op = PNOU_CTL_EXIT_VSH;
	else if (cmd == "loadexec") op = PNOU_CTL_LOADEXEC;
	else if (cmd == "cold-reset") op = PNOU_CTL_COLD_RESET;
	if (!op) {
		reply(id, "error unknown command (status, exit-vsh, loadexec <path>, cold-reset)");
		return;
	}
	if (op == PNOU_CTL_LOADEXEC && arg.empty()) {
		reply(id, "error loadexec needs a path");
		return;
	}
	bridge_->ctl(op, op == PNOU_CTL_LOADEXEC ? arg : "", [this, id](bool ok, const std::string &text) {
		reply(id, ok ? "ok" : "error " + text);
	});
}
