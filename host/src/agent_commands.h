// The command port of pnou-agentd (DOC-66 section 9). One text line in, text lines out, then ".".
// The answers use the pspsh text, so the harness can use the agent or PSPLINK with the same checks.
#pragma once

#include <cstdint>
#include <deque>
#include <poll.h>
#include <string>
#include <vector>

class AgentServer;
class AgentChannels;

class AgentCommands {
public:
	explicit AgentCommands(AgentServer *server) : server_(server) {}
	// status shows the channel counters (credit / out / from PSP / to PSP / credit got).
	void setChannels(const AgentChannels *channels) { channels_ = channels; }
	~AgentCommands();

	// Listens on 127.0.0.1:port (0 = any). Returns false and sets error on failure.
	bool listen(uint16_t port, std::string *error);
	uint16_t port() const { return port_; }

	size_t addPollFds(std::vector<pollfd> *fds) const;
	void afterPoll(const std::vector<pollfd> &fds, size_t first, size_t count);

	// The time limit of one PSP command (AGT-33).
	static constexpr int kTimeoutMs = 10000;

private:
	struct Client {
		int fd;
		uint64_t id;
		std::string in;
	};
	struct Queued {
		uint64_t client;
		std::string line;
	};

	void drop(size_t i);
	void write(uint64_t client, const std::string &text);
	// The answer ends with the "." line. Then the next queued command starts (AGT-32).
	void finish(uint64_t client, const std::string &text);
	void startNext();
	void run(uint64_t client, const std::string &line);

	AgentServer *server_;
	const AgentChannels *channels_ = nullptr;
	int listenFd_ = -1;
	uint16_t port_ = 0;
	uint64_t nextId_ = 1;
	std::vector<Client> clients_;
	std::deque<Queued> queue_;
	bool busy_ = false;
};
