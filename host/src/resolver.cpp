#include "resolver.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <fcntl.h>
#include <cstring>
#include <fstream>
#include <netdb.h>
#include <poll.h>
#include <random>
#include <sys/socket.h>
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
	if (!job.reverse && dnsAddr_) {
		r.error = queryDns(job, &r.addr);
		return r;
	}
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

// ---- HOST-52: one DNS A query over UDP ------------------------------------------

// Skips a name (labels or a compression pointer) at p. Returns the offset after it, or 0.
static size_t skip_name(const uint8_t *msg, size_t len, size_t p) {
	while (p < len) {
		const uint8_t n = msg[p];
		if (n == 0) return p + 1;
		if ((n & 0xC0) == 0xC0) return p + 2 <= len ? p + 2 : 0;
		if (n & 0xC0) return 0;
		p += 1 + n;
	}
	return 0;
}

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

uint32_t Resolver::queryDns(const ResolveJob &job, uint32_t *addr) const {
	in_addr literal;
	if (inet_pton(AF_INET, job.name.c_str(), &literal) == 1) {
		*addr = literal.s_addr;  // an address: no query (getaddrinfo() does the same)
		return 0;
	}
	static thread_local std::mt19937 rng{std::random_device{}()};
	const uint16_t id = (uint16_t)rng();
	std::vector<uint8_t> q = { (uint8_t)(id >> 8), (uint8_t)id, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0 };  // RD, 1 question
	std::string label;
	std::istringstream parts(job.name);
	while (std::getline(parts, label, '.')) {
		if (label.empty()) continue;
		if (label.size() > 63) return PNOU_RES_ERR_INVALID_HOST;
		q.push_back((uint8_t)label.size());
		q.insert(q.end(), label.begin(), label.end());
	}
	if (q.size() == 12 || q.size() > 12 + 255) return PNOU_RES_ERR_INVALID_HOST;
	q.insert(q.end(), { 0, 0, 1, 0, 1 });  // end of name, type A, class IN

	const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return PNOU_RES_ERR_INVALID_HOST;
	sockaddr_in to{};
	to.sin_family = AF_INET;
	to.sin_addr.s_addr = dnsAddr_;
	to.sin_port = htons(dnsPort_);
	if (connect(fd, (sockaddr *)&to, sizeof(to)) != 0) {  // only replies from the server arrive
		close(fd);
		return PNOU_RES_ERR_INVALID_HOST;
	}
	const int tries = (int)std::max<uint32_t>(job.retries, 1);
	const int waitMs = (int)std::min<uint32_t>(std::max<uint32_t>(job.timeoutS, 1), 30) * 1000;
	uint32_t error = PNOU_RES_ERR_INVALID_HOST;
	for (int t = 0; t < tries; t++) {
		if (send(fd, q.data(), q.size(), 0) != (ssize_t)q.size()) break;
		pollfd pfd = { fd, POLLIN, 0 };
		uint8_t m[1500];
		ssize_t n = -1;
		while (poll(&pfd, 1, waitMs) > 0) {
			n = recv(fd, m, sizeof(m), 0);
			if (n >= 12 && be16(m) == id && (m[2] & 0x80)) break;  // the reply to this query
			n = -1;
		}
		if (n < 12) continue;  // no reply in this try
		const unsigned rcode = m[3] & 0x0F;
		if (rcode != 0) {
			LOGD("resolver: %s: DNS rcode %u", job.name.c_str(), rcode);
			break;  // NXDOMAIN, SERVFAIL...: PPSSPP gives INVALID_HOST for each (HOST-55)
		}
		size_t p = 12;
		for (unsigned i = 0, qd = be16(m + 4); i < qd && p; i++) {
			p = skip_name(m, (size_t)n, p);
			p = p && p + 4 <= (size_t)n ? p + 4 : 0;
		}
		for (unsigned i = 0, an = be16(m + 6); i < an && p; i++) {
			p = skip_name(m, (size_t)n, p);
			if (!p || p + 10 > (size_t)n) break;
			const uint16_t type = be16(m + p), cls = be16(m + p + 2), rdlen = be16(m + p + 8);
			p += 10;
			if (p + rdlen > (size_t)n) break;
			if (type == 1 && cls == 1 && rdlen == 4) {  // the first A record (after any CNAME)
				memcpy(addr, m + p, 4);
				close(fd);
				LOGD("resolver: %s -> %s (DNS %s)", job.name.c_str(), ip_to_string(*addr).c_str(),
				     ip_to_string(dnsAddr_).c_str());
				return 0;
			}
			p += rdlen;
		}
		LOGD("resolver: %s: no A record from DNS", job.name.c_str());
		break;
	}
	close(fd);
	return error;
}
