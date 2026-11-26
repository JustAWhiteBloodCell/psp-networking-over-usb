// Resolver worker pool and name overrides (part C6, DOC-40 section 7).
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ResolveJob {
	uint32_t seq = 0;
	bool reverse = false;   // false: name to address (NTOA). true: address to name (ATON).
	std::string name;       // NTOA input
	uint32_t addr = 0;      // ATON input, network order
};

struct ResolveResult {
	uint32_t seq = 0;
	bool reverse = false;
	uint32_t error = 0;     // 0 or an SCE resolver error code
	uint32_t addr = 0;      // NTOA output, network order
	std::string name;       // ATON output
};

class Resolver {
public:
	explicit Resolver(int workers = 4);
	~Resolver();

	// Reads a hosts file ("address name [name...]" lines). Returns false if the file cannot be read.
	bool loadHosts(const std::string &path, std::string *error);
	// Returns true and sets addr if the name is in the hosts table (HOST-51).
	bool lookupOverride(const std::string &name, uint32_t *addr) const;

	void submit(const ResolveJob &job);
	// The read end of the wake pipe. It is readable when results are ready.
	int wakeFd() const { return pipe_[0]; }
	std::vector<ResolveResult> takeResults();

private:
	void workerLoop();
	ResolveResult run(const ResolveJob &job) const;

	std::map<std::string, uint32_t> hosts_;
	std::mutex mutex_;
	std::condition_variable cv_;
	std::deque<ResolveJob> jobs_;
	std::vector<ResolveResult> results_;
	std::vector<std::thread> threads_;
	bool stop_ = false;
	int pipe_[2] = { -1, -1 };
};
