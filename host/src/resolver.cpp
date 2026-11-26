#include "resolver.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <fcntl.h>
#include <fstream>
#include <netdb.h>
#include <sstream>
#include <unistd.h>

#include "log.h"
#include "netinfo.h"
#include "pnou_proto.h"

static std::string lower(std::string s) {
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
	return s;
}

Resolver::Resolver(int workers) {
	if (pipe(pipe_) == 0) {
		fcntl(pipe_[0], F_SETFL, O_NONBLOCK);
		fcntl(pipe_[1], F_SETFL, O_NONBLOCK);
	}
	for (int i = 0; i < workers; i++) {
		threads_.emplace_back([this] { workerLoop(); });
	}
}

Resolver::~Resolver() {
	{
		std::lock_guard<std::mutex> guard(mutex_);
		stop_ = true;
	}
	cv_.notify_all();
	// A worker in a slow getaddrinfo() delays this until the lookup ends. The workers use members,
	// so they must stop before the object goes away.
	for (auto &t : threads_) {
		t.join();
	}
	close(pipe_[0]);
	close(pipe_[1]);
}

bool Resolver::loadHosts(const std::string &path, std::string *error) {
	std::ifstream f(path);
	if (!f) {
		*error = "cannot read hosts file " + path;
		return false;
	}
	std::string line;
	while (std::getline(f, line)) {
		const size_t hash = line.find('#');
		if (hash != std::string::npos) {
			line.resize(hash);
		}
		std::istringstream ss(line);
		std::string addrText, name;
		uint32_t addr;
		if (!(ss >> addrText) || !ip_from_string(addrText, &addr)) {
			continue;
		}
		while (ss >> name) {
			hosts_[lower(name)] = addr;
		}
	}
	LOGI("resolver: %zu names from %s", hosts_.size(), path.c_str());
	return true;
}

bool Resolver::lookupOverride(const std::string &name, uint32_t *addr) const {
	auto it = hosts_.find(lower(name));
	if (it == hosts_.end()) {
		return false;
	}
	*addr = it->second;
	return true;
}

void Resolver::submit(const ResolveJob &job) {
	{
		std::lock_guard<std::mutex> guard(mutex_);
		jobs_.push_back(job);
	}
	cv_.notify_one();
}

std::vector<ResolveResult> Resolver::takeResults() {
	char drain[64];
	while (read(pipe_[0], drain, sizeof(drain)) > 0) {
	}
	std::lock_guard<std::mutex> guard(mutex_);
	std::vector<ResolveResult> out;
	out.swap(results_);
	return out;
}

void Resolver::workerLoop() {
	for (;;) {
		ResolveJob job;
		{
			std::unique_lock<std::mutex> lock(mutex_);
			cv_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
			if (stop_) {
				return;
			}
			job = jobs_.front();
			jobs_.pop_front();
		}
		ResolveResult result = run(job);
		{
			std::lock_guard<std::mutex> guard(mutex_);
			if (stop_) {
				return;
			}
			results_.push_back(result);
		}
		const char one = 1;
		(void)!write(pipe_[1], &one, 1);
	}
}

ResolveResult Resolver::run(const ResolveJob &job) const {
	ResolveResult r;
	r.seq = job.seq;
	r.reverse = job.reverse;
	if (!job.reverse) {
		addrinfo hints{}, *res = nullptr;
		hints.ai_family = AF_INET;
		const int e = getaddrinfo(job.name.c_str(), nullptr, &hints, &res);
		if (e != 0 || !res) {
			// PPSSPP returns INVALID_HOST for each failure (sceNetResolver.cpp, HOST-55).
			LOGD("resolver: %s: %s", job.name.c_str(), gai_strerror(e));
			r.error = PNOU_RES_ERR_INVALID_HOST;
			return r;
		}
		r.addr = ((sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
		freeaddrinfo(res);
		return r;
	}
	sockaddr_in sa{};
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = job.addr;
	char host[NI_MAXHOST];
	const int e = getnameinfo((sockaddr *)&sa, sizeof(sa), host, sizeof(host), nullptr, 0, NI_NAMEREQD);
	if (e != 0) {
		r.error = PNOU_RES_ERR_NO_RECORD;
		return r;
	}
	r.name = host;
	return r;
}
