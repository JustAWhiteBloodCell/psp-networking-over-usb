// The control port (DOC-40 section 8.1): restart commands for the harness, one per line.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <poll.h>

class Bridge;

class CtlServer {
public:
	explicit CtlServer(Bridge *bridge) : bridge_(bridge) {}
	~CtlServer();

	// Listens on 127.0.0.1:port only (HOST-70).
	bool listen(uint16_t port, std::string *error);
	uint16_t port() const { return port_; }

	// Adds the listen socket and the clients. Returns the first index it used.
	size_t addPollFds(std::vector<pollfd> *fds);
	void afterPoll(const std::vector<pollfd> &fds, size_t first, size_t count);

private:
	struct Client {
		int fd;
		uint64_t id;
		std::string in;
	};
	void command(uint64_t id, const std::string &line);
	void reply(uint64_t id, const std::string &line);
	void drop(size_t i);

	Bridge *bridge_;
	int listenFd_ = -1;
	uint16_t port_ = 0;
	uint64_t nextId_ = 1;
	std::vector<Client> clients_;
};
