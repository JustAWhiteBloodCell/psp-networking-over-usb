// TCP stream links: tcp-listen (test link, TEST-01) and tcp client (PSPLINK usbhostfs_pc, DEV-08).
#include "link.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "link_usb.h"
#include "log.h"

namespace {

using Clock = std::chrono::steady_clock;

void set_nonblocking(int fd) {
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

class TcpLink : public Link {
public:
	TcpLink(bool listenMode, std::string host, int port) : listen_(listenMode), host_(std::move(host)), port_(port) {}
	~TcpLink() override {
		closeConn();
		if (listenFd_ >= 0) {
			close(listenFd_);
		}
	}

	bool init(std::string *error) {
		if (!listen_) {
			return true;
		}
		listenFd_ = socket(AF_INET, SOCK_STREAM, 0);
		int one = 1;
		setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_port = htons((uint16_t)port_);
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (bind(listenFd_, (sockaddr *)&a, sizeof(a)) < 0 || ::listen(listenFd_, 1) < 0) {
			*error = std::string("cannot listen on 127.0.0.1:") + std::to_string(port_) + ": " + strerror(errno);
			return false;
		}
		set_nonblocking(listenFd_);
		LOGI("link: listening on 127.0.0.1:%d", port_);
		return true;
	}

	int pollFd() const override {
		if (connFd_ >= 0) return connFd_;
		if (listen_) return listenFd_;
		return -1;
	}
	short pollEvents() const override { return (short)(connecting_ ? POLLOUT : POLLIN); }

	void onReady(short revents, std::vector<Message> *out) override {
		if (connFd_ < 0 && listen_) {
			int fd = accept(listenFd_, nullptr, nullptr);
			if (fd >= 0) {
				setupConn(fd);
				LOGI("link: test client connected");
				up();
			}
			return;
		}
		if (connecting_) {
			int err = 0;
			socklen_t len = sizeof(err);
			getsockopt(connFd_, SOL_SOCKET, SO_ERROR, &err, &len);
			if (err != 0) {
				LOGD("link: connect to %s:%d failed: %s", host_.c_str(), port_, strerror(err));
				closeConn();
				return;
			}
			connecting_ = false;
			LOGI("link: connected to %s:%d", host_.c_str(), port_);
			up();
			return;
		}
		uint8_t buf[16384];
		for (;;) {
			ssize_t n = recv(connFd_, buf, sizeof(buf), 0);
			if (n > 0) {
				framer_.feed(buf, (size_t)n);
				continue;
			}
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				break;
			}
			if (n < 0 && errno == EINTR) {
				continue;
			}
			LOGI("link: connection closed");
			disconnect();
			return;
		}
		Message m;
		while (framer_.next(&m)) {
			out->push_back(std::move(m));
		}
		(void)revents;
	}

	int tick() override {
		if (listen_ || connFd_ >= 0) {
			return -1;
		}
		const auto now = Clock::now();
		if (now < nextAttempt_) {
			return (int)std::chrono::duration_cast<std::chrono::milliseconds>(nextAttempt_ - now).count() + 1;
		}
		nextAttempt_ = now + std::chrono::seconds(1);
		startConnect();
		return 1000;
	}

	bool connected() const override { return connFd_ >= 0 && !connecting_; }

	bool send(const std::vector<uint8_t> &bytes) override {
		if (!connected()) {
			return false;
		}
		return sendWithCredit(bytes);
	}

	bool write(const std::vector<uint8_t> &bytes) override {
		if (!connected()) {
			return false;
		}
		size_t off = 0;
		while (off < bytes.size()) {
			ssize_t n = ::send(connFd_, bytes.data() + off, bytes.size() - off, MSG_NOSIGNAL);
			if (n > 0) {
				off += (size_t)n;
				continue;
			}
			if (n < 0 && errno == EINTR) {
				continue;
			}
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				pollfd p{ connFd_, POLLOUT, 0 };
				if (poll(&p, 1, 2000) > 0) {
					continue;
				}
			}
			LOGW("link: send failed: %s", strerror(errno));
			disconnect();
			return false;
		}
		return true;
	}

	void disconnect() override {
		const bool wasUp = connected();
		closeConn();
		setCreditWindow(0);
		if (wasUp && onDown) {
			onDown();
		}
	}

	std::string describe() const override {
		return listen_ ? "tcp-listen:" + std::to_string(port_) : "tcp:" + host_ + ":" + std::to_string(port_);
	}

	void setMaxPayload(uint32_t maxPayload) override { framer_.setMaxPayload(maxPayload); }

private:
	void setupConn(int fd) {
		connFd_ = fd;
		set_nonblocking(fd);
		int one = 1;
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		framer_.reset();
		framer_.setMaxPayload(PNOU_MAX_PAYLOAD);
	}

	void startConnect() {
		addrinfo hints{}, *res = nullptr;
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_STREAM;
		if (getaddrinfo(host_.c_str(), std::to_string(port_).c_str(), &hints, &res) != 0 || !res) {
			LOGW("link: cannot resolve %s", host_.c_str());
			return;
		}
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		setupConn(fd);
		int r = connect(fd, res->ai_addr, res->ai_addrlen);
		freeaddrinfo(res);
		if (r == 0) {
			LOGI("link: connected to %s:%d", host_.c_str(), port_);
			up();
		} else if (errno == EINPROGRESS) {
			connecting_ = true;
		} else {
			closeConn();
		}
	}

	void up() {
		if (onUp) {
			onUp();
		}
	}

	void closeConn() {
		if (connFd_ >= 0) {
			close(connFd_);
		}
		connFd_ = -1;
		connecting_ = false;
		framer_.reset();
	}

	bool listen_;
	std::string host_;
	int port_;
	int listenFd_ = -1;
	int connFd_ = -1;
	bool connecting_ = false;
	Clock::time_point nextAttempt_{};
	StreamFramer framer_;
};

}  // namespace

void Link::setCreditWindow(uint32_t window) {
	window_ = window;
	available_ = window;
	queue_.clear();
}

void Link::addCredit(uint32_t bytes) {
	if (window_ == 0) {
		return;
	}
	available_ = (uint32_t)std::min<uint64_t>((uint64_t)available_ + bytes, window_);
	flushQueue();
}

bool Link::sendWithCredit(const std::vector<uint8_t> &bytes) {
	if (window_ == 0) {
		return write(bytes);
	}
	if (bytes.size() > window_) {
		LOGE("link: message of %zu bytes is larger than the credit window %u. Dropped.", bytes.size(), window_);
		return false;
	}
	queue_.push_back(bytes);
	flushQueue();
	return true;
}

void Link::flushQueue() {
	while (!queue_.empty() && queue_.front().size() <= available_) {
		available_ -= (uint32_t)queue_.front().size();
		std::vector<uint8_t> m = std::move(queue_.front());
		queue_.pop_front();
		if (!write(m)) {
			return;
		}
	}
	if (!queue_.empty()) {
		LOGT("link: %zu messages wait for credit (%u bytes available)", queue_.size(), available_);
	}
}

std::unique_ptr<Link> make_link(const std::string &spec, const UsbLinkOptions &usb, std::string *error) {
	auto parsePort = [&](const std::string &s, int *port) {
		char *end = nullptr;
		long v = strtol(s.c_str(), &end, 10);
		if (s.empty() || *end != 0 || v <= 0 || v > 65535) {
			*error = "bad port in --link " + spec;
			return false;
		}
		*port = (int)v;
		return true;
	};
	int port = 0;
	if (spec.rfind("tcp-listen:", 0) == 0) {
		if (!parsePort(spec.substr(11), &port)) return nullptr;
		auto link = std::make_unique<TcpLink>(true, "127.0.0.1", port);
		if (!link->init(error)) return nullptr;
		return link;
	}
	if (spec.rfind("tcp:", 0) == 0) {
		const std::string rest = spec.substr(4);
		const size_t colon = rest.rfind(':');
		if (colon == std::string::npos) {
			*error = "--link tcp needs <host>:<port>";
			return nullptr;
		}
		if (!parsePort(rest.substr(colon + 1), &port)) return nullptr;
		auto link = std::make_unique<TcpLink>(false, rest.substr(0, colon), port);
		if (!link->init(error)) return nullptr;
		return link;
	}
	if (spec == "usb") {
#ifdef PNOU_HAVE_LIBUSB
		return make_usb_link(usb, error);
#else
		(void)usb;
		*error = "this psp-nou-host has no USB link: build it with libusb-1.0 (libusb-1.0-0-dev)";
		return nullptr;
#endif
	}
	*error = "unknown --link value: " + spec;
	return nullptr;
}
