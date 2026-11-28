// pnou-agentd command port (DOC-66 section 9).
#include "agent_commands.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "agent_channels.h"
#include "agent_server.h"
#include "log.h"

namespace {

std::string hex(int32_t v) {
	char b[16];
	snprintf(b, sizeof(b), "0x%08X", (uint32_t)v);
	return b;
}

std::vector<std::string> split(const std::string &line) {
	std::vector<std::string> w;
	size_t i = 0;
	while (i < line.size()) {
		while (i < line.size() && line[i] == ' ') i++;
		size_t j = i;
		while (j < line.size() && line[j] != ' ') j++;
		if (j > i) w.push_back(line.substr(i, j - i));
		i = j;
	}
	return w;
}

template <typename T>
std::vector<uint8_t> bytes_of(const T &v) {
	const uint8_t *p = (const uint8_t *)&v;
	return std::vector<uint8_t>(p, p + sizeof(T));
}

const char *const kHelp =
	"ERROR: commands: ldstart <path> [args], modstun <uid|@name>, modlist, "
	"reset [runner|exit-vsh|cold-reset|loadexec <path>], status, diag, agent-update, native <ms> <finish> <path> [args] | ...";

}  // namespace

AgentCommands::~AgentCommands() {
	for (const Client &c : clients_) close(c.fd);
	if (listenFd_ >= 0) close(listenFd_);
}

bool AgentCommands::listen(uint16_t port, std::string *error) {
	listenFd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	int one = 1;
	setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons(port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // as WIRE-96
	if (bind(listenFd_, (sockaddr *)&a, sizeof(a)) < 0 || ::listen(listenFd_, 4) < 0) {
		*error = "command port " + std::to_string(port) + ": " + strerror(errno);
		return false;
	}
	socklen_t len = sizeof(a);
	getsockname(listenFd_, (sockaddr *)&a, &len);
	port_ = ntohs(a.sin_port);
	LOGI("agentd: command port 127.0.0.1:%u", port_);
	return true;
}

size_t AgentCommands::addPollFds(std::vector<pollfd> *fds) const {
	const size_t first = fds->size();
	if (listenFd_ >= 0) fds->push_back({ listenFd_, POLLIN, 0 });
	for (const Client &c : clients_) fds->push_back({ c.fd, POLLIN, 0 });
	return first;
}

void AgentCommands::afterPoll(const std::vector<pollfd> &fds, size_t first, size_t count) {
	if (listenFd_ < 0 || count == 0) return;
	std::vector<int> readable;
	for (size_t i = first + 1; i < first + count; i++) {
		if (fds[i].revents) readable.push_back(fds[i].fd);
	}
	for (int fd : readable) {
		auto c = std::find_if(clients_.begin(), clients_.end(), [&](const Client &x) { return x.fd == fd; });
		if (c == clients_.end()) continue;
		char buf[1024];
		const ssize_t n = recv(fd, buf, sizeof(buf), 0);
		if (n <= 0) {
			if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
			drop((size_t)(c - clients_.begin()));
			continue;
		}
		c->in.append(buf, (size_t)n);
		size_t nl;
		while ((nl = c->in.find('\n')) != std::string::npos) {
			std::string line = c->in.substr(0, nl);
			c->in.erase(0, nl + 1);
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (!line.empty()) queue_.push_back({ c->id, line });
		}
		if (c->in.size() > 4096) drop((size_t)(c - clients_.begin()));
	}
	if (fds[first].revents & POLLIN) {
		const int fd = accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
		if (fd >= 0) clients_.push_back({ fd, nextId_++, {} });
	}
	startNext();
}

void AgentCommands::drop(size_t i) {
	const uint64_t id = clients_[i].id;
	close(clients_[i].fd);
	clients_.erase(clients_.begin() + (long)i);
	queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const Queued &q) { return q.client == id; }), queue_.end());
}

void AgentCommands::write(uint64_t client, const std::string &text) {
	for (const Client &c : clients_) {
		if (c.id == client) {
			if (send(c.fd, text.data(), text.size(), MSG_NOSIGNAL) < 0) LOGW("agentd: answer lost: %s", strerror(errno));
			return;
		}
	}
}

void AgentCommands::finish(uint64_t client, const std::string &text) {
	write(client, text + (text.empty() || text.back() == '\n' ? "" : "\n") + ".\n");
	busy_ = false;
	startNext();
}

void AgentCommands::startNext() {
	while (!busy_ && !queue_.empty()) {
		Queued q = queue_.front();
		queue_.pop_front();
		busy_ = true;
		run(q.client, q.line);  // can finish at once
	}
}

void AgentCommands::run(uint64_t client, const std::string &line) {
	const std::vector<std::string> w = split(line);
	const std::string &cmd = w[0];
	if (cmd == "status") {
		char text[160];
		std::string ops;
		const uint32_t f = server_->resetFlags();
		if (f & PNOU_HELLO_F_CTL_LOADEXEC) ops += "runner,loadexec,";
		if (f & PNOU_HELLO_F_CTL_EXIT_VSH) ops += "exit-vsh,";
		if (f & PNOU_HELLO_F_CTL_COLD_RESET) ops += "cold-reset,";
		if (ops.empty()) ops = "none,";
		ops.pop_back();
		snprintf(text, sizeof(text), "session=%d firmware=%08x mode=%s reset=%s handles=%zu",
			server_->sessionUp() ? 1 : 0, server_->firmware(), server_->gameMode() ? "game" : "xmb", ops.c_str(),
			server_->openHandles());
		return finish(client, std::string(text) + (channels_ ? channels_->describe() : ""));
	}
	if (!server_->sessionUp() && (cmd == "ldstart" || cmd == "modstun" || cmd == "modlist" || cmd == "reset" ||
		cmd == "diag" || cmd == "agent-update" || cmd == "native")) {
		return finish(client, "ERROR: no session");
	}
	if (cmd == "ldstart") {
		if (w.size() < 2 || w[1].size() >= PNOU_AGENT_PATH_MAX) return finish(client, "ERROR: ldstart <path> [args]");
		pnou_mod_ldstart q{};
		memcpy(q.path, w[1].data(), w[1].size());
		// As PSPLINK: the path, then each argument, each with a NUL.
		std::string args;
		for (size_t i = 1; i < w.size(); i++) args += w[i] + '\0';
		q.arglen = (uint32_t)args.size();
		std::vector<uint8_t> payload = bytes_of(q);
		payload.insert(payload.end(), args.begin(), args.end());
		const std::string path = w[1];
		server_->request(PNOU_MOD_LDSTART, payload, kTimeoutMs, [this, client, path](const Message *m) {
			pnou_mod_reply r{};
			if (!m) return finish(client, "ERROR: Load/Start " + path + " timed out (no reply)");
			if (!m->read(0, &r)) {
				int32_t ret = 0;
				m->read(0, &ret);
				return finish(client, "ERROR: Load/Start " + path + " failed: " + hex(ret));
			}
			if (r.ret < 0) return finish(client, "ERROR: Load/Start " + path + " failed: " + hex(r.ret));
			if (r.start_ret < 0) {
				return finish(client, "ERROR: Load/Start " + path + " UID: " + hex(r.ret) + " start failed: " +
					hex(r.start_ret) + " status " + hex(r.status));
			}
			const int32_t uid = r.ret;
			// The name comes from MOD_LIST, as pspsh shows it.
			server_->request(PNOU_MOD_LIST, {}, kTimeoutMs, [this, client, path, uid](const Message *l) {
				std::string name = "?";
				int32_t n = 0;
				if (l && l->read(0, &n)) {
					for (int32_t i = 0; i < n; i++) {
						pnou_mod_entry e{};
						if (!l->read(sizeof(n) + (size_t)i * sizeof(e), &e)) break;
						if ((int32_t)e.uid == uid) name.assign(e.name, strnlen(e.name, sizeof(e.name)));
					}
				}
				finish(client, "Load/Start " + path + " UID: " + hex(uid) + " Name: " + name);
			});
		});
		return;
	}
	if (cmd == "modstun") {
		if (w.size() != 2) return finish(client, "ERROR: modstun <uid|@name>");
		pnou_mod_stun q{};
		if (w[1][0] == '@') {
			if (w[1].size() - 1 >= sizeof(q.name)) return finish(client, "ERROR: Invalid argument " + w[1]);
			memcpy(q.name, w[1].data() + 1, w[1].size() - 1);
		} else {
			char *end = nullptr;
			q.uid = (uint32_t)strtoul(w[1].c_str(), &end, 0);
			if (*end || q.uid == 0) return finish(client, "ERROR: Invalid argument " + w[1]);
		}
		const std::string arg = w[1];
		server_->request(PNOU_MOD_STUN, bytes_of(q), kTimeoutMs, [this, client, arg](const Message *m) {
			pnou_mod_reply r{};
			if (!m) return finish(client, "ERROR: modstun " + arg + " timed out (no reply)");
			if (!m->read(0, &r)) {
				int32_t ret = 0;
				m->read(0, &ret);
				return finish(client, "ERROR: modstun " + arg + ": " + hex(ret));
			}
			if (r.start_ret < 0) return finish(client, "ERROR: Invalid argument " + arg + " (" + hex(r.start_ret) + ")");
			finish(client, "Module Stop/Unload " + hex(r.start_ret) + "/" + hex(r.ret) + " Status " + hex(r.status));
		});
		return;
	}
	if (cmd == "modlist") {
		server_->request(PNOU_MOD_LIST, {}, kTimeoutMs, [this, client](const Message *m) {
			int32_t n = 0;
			if (!m || !m->read(0, &n)) return finish(client, "ERROR: modlist timed out (no reply)");
			if (n < 0) return finish(client, "ERROR: modlist: " + hex(n));
			std::string text;
			for (int32_t i = 0; i < n; i++) {
				pnou_mod_entry e{};
				if (!m->read(sizeof(n) + (size_t)i * sizeof(e), &e)) break;
				text += "UID: " + hex((int32_t)e.uid) + " Name: " + std::string(e.name, strnlen(e.name, sizeof(e.name))) + "\n";
			}
			finish(client, text);
		});
		return;
	}
	if (cmd == "reset") {
		pnou_ctl_req q{};
		const std::string op = w.size() > 1 ? w[1] : "runner";
		uint32_t need = 0;
		if (op == "runner") {
			q.op = 0;
			need = PNOU_HELLO_F_CTL_LOADEXEC;
		} else if (op == "exit-vsh") {
			q.op = PNOU_CTL_EXIT_VSH;
			need = PNOU_HELLO_F_CTL_EXIT_VSH;
		} else if (op == "cold-reset") {
			q.op = PNOU_CTL_COLD_RESET;
			need = PNOU_HELLO_F_CTL_COLD_RESET;
		} else if (op == "loadexec" && w.size() == 3 && w[2].size() < sizeof(q.path)) {
			q.op = PNOU_CTL_LOADEXEC;
			need = PNOU_HELLO_F_CTL_LOADEXEC;
			memcpy(q.path, w[2].data(), w[2].size());
		} else {
			return finish(client, "ERROR: reset [runner|exit-vsh|cold-reset|loadexec <path>]");
		}
		if (!(server_->resetFlags() & need)) return finish(client, "ERROR: the agent does not have reset " + op);  // WIRE-92
		server_->request(PNOU_A_RESET, bytes_of(q), kTimeoutMs, [this, client, op](const Message *m) {
			int32_t ret = 0;
			if (!m || !m->read(0, &ret)) return finish(client, "ERROR: reset " + op + " timed out (no reply)");
			finish(client, ret == 0 ? std::string("OK") : "ERROR: reset " + op + ": " + hex(ret));
		});
		return;
	}
	if (cmd == "diag") {
		// AGT-09: the rx thread of G answers, also while the work thread is busy.
		server_->request(PNOU_A_DIAG, {}, 3000, [this, client](const Message *m) {
			int32_t ret = 0;
			if (!m || !m->read(0, &ret)) return finish(client, "ERROR: diag timed out (no reply): the agent rx thread or the link is stuck");
			finish(client, std::string(m->payload.begin() + sizeof(ret), m->payload.end()));
		});
		return;
	}
	if (cmd == "native") {
		// AGT-60: native <timeout ms> <finish file> <path> [args] | <path> [args] | ...
		pnou_native_req q{};
		if (w.size() < 4) return finish(client, "ERROR: native <timeout ms> <finish file> <path> [args] | <path> [args] ...");
		q.timeout_ms = (uint32_t)strtoul(w[1].c_str(), nullptr, 10);
		if (w[2].size() >= sizeof(q.finish)) return finish(client, "ERROR: native: finish path too long");
		memcpy(q.finish, w[2].data(), w[2].size());
		std::vector<std::vector<std::string>> mods(1);
		for (size_t i = 3; i < w.size(); i++) {
			if (w[i] == "|") {
				mods.emplace_back();
			} else {
				mods.back().push_back(w[i]);
			}
		}
		if (mods.size() > PNOU_NATIVE_MODS) return finish(client, "ERROR: native: at most 4 modules");
		for (const auto &m : mods) {
			if (m.empty()) return finish(client, "ERROR: native: an empty module entry");
			pnou_native_mod &e = q.mods[q.count++];
			if (m[0].size() >= sizeof(e.path)) return finish(client, "ERROR: native: path too long: " + m[0]);
			memcpy(e.path, m[0].data(), m[0].size());
			std::string args;
			for (size_t i = 1; i < m.size(); i++) args += (i > 1 ? " " : "") + m[i];
			if (args.size() >= sizeof(e.args)) return finish(client, "ERROR: native: arguments too long");
			memcpy(e.args, args.data(), args.size());
		}
		server_->request(PNOU_A_NATIVE, bytes_of(q), kTimeoutMs, [this, client](const Message *m) {
			int32_t ret = 0;
			if (!m || !m->read(0, &ret)) return finish(client, "ERROR: native timed out (no reply)");
			finish(client, ret == 0 ? std::string("OK the agent gives USB to the run, then comes back") : "ERROR: native: " + hex(ret));
		});
		return;
	}
	if (cmd == "agent-update") {
		// AGT-08: G copies host0:/psp/pnou_agent.prx over its own file. "reset runner" starts it.
		server_->request(PNOU_A_UPDATE, {}, 30000, [this, client](const Message *m) {
			int32_t ret = 0;
			if (!m || !m->read(0, &ret)) return finish(client, "ERROR: agent-update timed out (no reply)");
			if (ret < 0) return finish(client, "ERROR: agent-update: " + hex(ret));
			finish(client, "OK " + std::to_string(ret) + " bytes written to " PNOU_AGENT_SELF ". Do 'reset runner' to start it.");
		});
		return;
	}
	finish(client, kHelp);
}
