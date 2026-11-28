// The USB link (part C1, DOC-40 section 4): libusb bulk transfers to the psp-nou device.
//
// libusb runs in its own thread. The main loop sees one eventfd (Link::pollFd). Events go to the
// main loop in order: UP, DATA (one IN transfer each), DOWN. send() queues the message; the USB
// thread keeps one OUT transfer active (HOST-10).
#include "link_usb.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include <libusb.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include "log.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr int RX_TRANSFERS = 2;                        // DOC-40 4 step 4
constexpr int RX_SIZE = PNOU_HDR_SIZE + PNOU_MAX_PAYLOAD;
constexpr auto OPEN_RETRY = std::chrono::milliseconds(500);
// HOST-16: a device that is lost soon after the open (the PSP during a LoadExec: still listed, but
// each transfer fails) is opened again only after a delay that doubles up to REOPEN_MAX.
constexpr auto QUICK_LOSS = std::chrono::seconds(1);
constexpr auto REOPEN_FIRST = std::chrono::milliseconds(100);
constexpr auto REOPEN_MAX = std::chrono::seconds(2);
constexpr int QUIET_AFTER = 2;  // quick losses in sequence before the open/lost lines go to debug
constexpr auto PING_IDLE = std::chrono::seconds(2);    // HOST-13
constexpr int PING_LIMIT = 3;
constexpr uint32_t PING_SEQ_BASE = 0x7F000000;         // The host's own seq space for PING

class UsbLink : public Link {
public:
	explicit UsbLink(const UsbLinkOptions &o) : opt_(o) {}

	~UsbLink() override {
		stop_ = true;
		if (ctx_) libusb_interrupt_event_handler(ctx_);
		cv_.notify_all();
		if (thread_.joinable()) thread_.join();
		if (ctx_) libusb_exit(ctx_);
		if (efd_ >= 0) close(efd_);
	}

	bool init(std::string *error) {
		const int r = libusb_init(&ctx_);
		if (r != 0) {
			*error = std::string("libusb_init: ") + libusb_error_name(r);
			return false;
		}
		efd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
		if (efd_ < 0) {
			*error = std::string("eventfd: ") + strerror(errno);
			return false;
		}
		thread_ = std::thread([this] { run(); });
		LOGI("link: waiting for USB device %04x:%04x%s", opt_.vid, opt_.pid, deviceText().c_str());
		return true;
	}

	// ---- Link, main thread ----

	int pollFd() const override { return efd_; }
	short pollEvents() const override { return POLLIN; }

	void onReady(short, std::vector<Message> *out) override {
		uint64_t v;
		while (read(efd_, &v, sizeof(v)) > 0) {
		}
		std::deque<Event> events;
		{
			std::lock_guard<std::mutex> g(m_);
			events.swap(events_);
		}
		for (Event &e : events) {
			switch (e.kind) {
			case Event::Up:
				connected_ = true;
				framer_.reset();
				framer_.setMaxPayload(PNOU_MAX_PAYLOAD);
				lastRx_ = Clock::now();
				pingsOut_ = 0;
				if (e.quiet) {
					// HOST-16: logged at info level by tick() if it stays open for QUICK_LOSS.
					LOGD("link: USB device open (%s)", e.text.c_str());
					quietOpenText_ = e.text;
					quietOpenAt_ = Clock::now();
				} else {
					LOGI("link: USB device open (%s)", e.text.c_str());
					quietOpenText_.clear();
				}
				quietDown_ = e.quiet;
				if (onUp) onUp();
				break;
			case Event::Data: {
				lastRx_ = Clock::now();
				pingsOut_ = 0;
				framer_.feed(e.data.data(), e.data.size());  // WIRE-05: one message; the framer also checks it
				Message m;
				while (framer_.next(&m)) {
					if (m.isReply() && m.baseType() == PNOU_PING && m.hdr.seq >= PING_SEQ_BASE) {
						continue;  // Reply to our own PING (HOST-13)
					}
					out->push_back(std::move(m));
				}
				break;
			}
			case Event::Down:
				if (connected_) {
					connected_ = false;
					setCreditWindow(0);
					quietOpenText_.clear();
					if (quietDown_) {
						LOGD("link: USB device lost: %s", e.text.c_str());
					} else {
						LOGI("link: USB device lost: %s", e.text.c_str());
					}
					if (onDown) onDown();  // HOST-12
				}
				break;
			}
		}
	}

	int tick() override {
		if (!connected_) return -1;
		const auto now = Clock::now();
		if (!quietOpenText_.empty() && now - quietOpenAt_ >= QUICK_LOSS) {
			LOGI("link: USB device open (%s)", quietOpenText_.c_str());
			quietOpenText_.clear();
			quietDown_ = false;
		}
		if (now - lastRx_ >= PING_IDLE && now - lastPing_ >= PING_IDLE) {
			if (pingsOut_ >= PING_LIMIT) {
				LOGW("link: %d PINGs with no reply (HOST-13)", PING_LIMIT);
				disconnect();
				return -1;
			}
			lastPing_ = now;
			pingsOut_++;
			MessageBuilder b(PNOU_PING, PING_SEQ_BASE + (pingSeq_++ & 0xFFFFFF));
			const uint64_t stamp = 0;
			b.add(stamp);
			write(b.finish());
		}
		return 1000;
	}

	bool connected() const override { return connected_; }

	bool send(const std::vector<uint8_t> &bytes) override {
		if (!connected_) return false;
		return sendWithCredit(bytes);
	}

	void disconnect() override {
		{
			std::lock_guard<std::mutex> g(m_);
			resetRequested_ = true;
		}
		libusb_interrupt_event_handler(ctx_);
	}

	std::string describe() const override {
		char b[64];
		snprintf(b, sizeof(b), "usb %04x:%04x%s", opt_.vid, opt_.pid, deviceText().c_str());
		return b;
	}

	void setMaxPayload(uint32_t maxPayload) override { framer_.setMaxPayload(maxPayload); }

protected:
	bool write(const std::vector<uint8_t> &bytes) override {
		std::lock_guard<std::mutex> g(m_);
		if (!handle_ || lost_) return false;
		txq_.push_back(bytes);
		if (!txBusy_) submitTx();
		return true;
	}

private:
	struct Event {
		enum Kind { Up, Data, Down } kind;
		std::vector<uint8_t> data;
		std::string text;
		bool quiet = false;  // HOST-16: part of a series of quick losses; log at debug level
	};

	std::string deviceText() const {
		if (opt_.bus < 0) return "";
		return " at bus " + std::to_string(opt_.bus) + " address " + std::to_string(opt_.address);
	}

	void post(Event e) {  // m_ held
		events_.push_back(std::move(e));
		const uint64_t one = 1;
		(void)!::write(efd_, &one, sizeof(one));
	}

	// ---- USB thread ----

	void run() {
		while (!stop_) {
			bool open;
			{
				std::lock_guard<std::mutex> g(m_);
				open = handle_ != nullptr;
			}
			if (!open) {
				if (!tryOpen()) {
					std::unique_lock<std::mutex> lk(m_);
					cv_.wait_for(lk, OPEN_RETRY, [this] { return stop_.load(); });
				}
				continue;
			}
			timeval tv{ 0, 200000 };
			libusb_handle_events_timeout_completed(ctx_, &tv, nullptr);
			Closing c;
			{
				std::lock_guard<std::mutex> g(m_);
				if (resetRequested_ && !lost_) {
					loseLocked("reset by the host");
				}
				resetRequested_ = false;
				if (lost_ && inflight_ == 0) {
					c = takeLocked();
				}
			}
			const bool closed = c.handle != nullptr;
			c.close();  // Not under m_: libusb_close takes the libusb event lock (lock order).
			if (closed && !stop_) waitAfterLoss();
		}
		// Stop: cancel and drain.
		{
			std::lock_guard<std::mutex> g(m_);
			if (handle_ && !lost_) loseLocked("host stops");
		}
		for (int i = 0; i < 50; i++) {
			{
				std::lock_guard<std::mutex> g(m_);
				if (!handle_ || inflight_ == 0) break;
			}
			timeval tv{ 0, 20000 };
			libusb_handle_events_timeout_completed(ctx_, &tv, nullptr);
		}
		Closing c;
		{
			std::lock_guard<std::mutex> g(m_);
			if (handle_) c = takeLocked();
		}
		c.close();
	}

	// HOST-16: after a loss, wait before the next open. Quick losses double the wait.
	void waitAfterLoss() {
		const auto lived = Clock::now() - openedAt_;
		std::chrono::milliseconds wait = REOPEN_FIRST;
		if (lived < QUICK_LOSS) {
			quickLosses_++;
			for (int i = 1; i < quickLosses_ && wait < REOPEN_MAX; i++) wait *= 2;
			if (wait > REOPEN_MAX) wait = std::chrono::duration_cast<std::chrono::milliseconds>(REOPEN_MAX);
		} else {
			quickLosses_ = 0;
		}
		std::unique_lock<std::mutex> lk(m_);
		cv_.wait_for(lk, wait, [this] { return stop_.load(); });
	}

	bool matches(libusb_device *d) {
		libusb_device_descriptor dd;
		if (libusb_get_device_descriptor(d, &dd) != 0) return false;
		if (dd.idVendor != opt_.vid || dd.idProduct != opt_.pid) return false;
		if (opt_.bus >= 0 && (libusb_get_bus_number(d) != opt_.bus || libusb_get_device_address(d) != opt_.address)) return false;
		return true;
	}

	// DOC-40 4 steps 2 to 4. Returns true if the device is open.
	bool tryOpen() {
		libusb_device **list = nullptr;
		const ssize_t n = libusb_get_device_list(ctx_, &list);
		libusb_device *dev = nullptr;
		for (ssize_t i = 0; i < n; i++) {
			if (matches(list[i])) {
				dev = libusb_ref_device(list[i]);
				break;
			}
		}
		libusb_free_device_list(list, 1);
		if (!dev) return false;

		std::string why;
		libusb_device_handle *h = nullptr;
		int r = libusb_open(dev, &h);
		uint8_t epIn = 0, epOut = 0;
		uint16_t mpsIn = 0;
		if (r != 0) {
			why = std::string("open: ") + libusb_error_name(r) + (r == LIBUSB_ERROR_ACCESS ? " (install the udev rule, HOST-03)" : "");
		} else {
			libusb_set_auto_detach_kernel_driver(h, 1);
			r = libusb_claim_interface(h, 0);
			if (r != 0) {
				why = std::string("claim interface 0: ") + libusb_error_name(r);
			} else if (!findEndpoints(dev, &epIn, &epOut, &mpsIn)) {
				why = "interface 0 has no bulk IN and bulk OUT endpoint (WIRE-02)";
			}
		}
		const int bus = libusb_get_bus_number(dev), addr = libusb_get_device_address(dev);
		const int speed = libusb_get_device_speed(dev);
		libusb_unref_device(dev);
		if (!why.empty()) {
			if (why != lastOpenError_) LOGW("link: USB device %d:%d: %s", bus, addr, why.c_str());
			lastOpenError_ = why;
			if (h) {
				libusb_release_interface(h, 0);
				libusb_close(h);
			}
			return false;
		}
		lastOpenError_.clear();

		std::lock_guard<std::mutex> g(m_);
		handle_ = h;
		epIn_ = epIn;
		epOut_ = epOut;
		lost_ = false;
		txBusy_ = false;
		txq_.clear();
		for (int i = 0; i < RX_TRANSFERS; i++) {
			rxBuf_[i].resize(RX_SIZE);
			rx_[i] = libusb_alloc_transfer(0);
			libusb_fill_bulk_transfer(rx_[i], h, epIn_, rxBuf_[i].data(), RX_SIZE, &UsbLink::rxDone, this, 0);
			if (libusb_submit_transfer(rx_[i]) == 0) {
				inflight_++;
			} else {
				loseLocked("cannot post IN transfer");
				return true;
			}
		}
		tx_ = libusb_alloc_transfer(0);
		char text[96];
		snprintf(text, sizeof(text), "bus %d address %d, %s speed, IN 0x%02x max packet %u, OUT 0x%02x", bus, addr,
			speed == LIBUSB_SPEED_HIGH ? "high" : speed == LIBUSB_SPEED_FULL ? "full" : "other", epIn_, mpsIn, epOut_);
		openedAt_ = Clock::now();
		const std::string after = quickLosses_ ? ", after " + std::to_string(quickLosses_) + " quick losses" : "";
		post({ Event::Up, {}, text + after, quickLosses_ >= QUIET_AFTER });
		return true;
	}

	static bool findEndpoints(libusb_device *dev, uint8_t *in, uint8_t *out, uint16_t *mpsIn) {
		libusb_config_descriptor *cfg = nullptr;
		if (libusb_get_active_config_descriptor(dev, &cfg) != 0) return false;
		bool ok = false;
		if (cfg->bNumInterfaces > 0 && cfg->interface[0].num_altsetting > 0) {
			const libusb_interface_descriptor &id = cfg->interface[0].altsetting[0];
			for (int i = 0; i < id.bNumEndpoints; i++) {
				const libusb_endpoint_descriptor &e = id.endpoint[i];
				if ((e.bmAttributes & 3) != LIBUSB_TRANSFER_TYPE_BULK) continue;
				if (e.bEndpointAddress & LIBUSB_ENDPOINT_IN) {
					*in = e.bEndpointAddress;
					*mpsIn = e.wMaxPacketSize;
				} else {
					*out = e.bEndpointAddress;
				}
			}
			ok = *in && *out;
		}
		libusb_free_config_descriptor(cfg);
		return ok;
	}

	void submitTx() {  // m_ held
		if (txq_.empty() || lost_) return;
		txCur_ = std::move(txq_.front());
		txq_.pop_front();
		libusb_fill_bulk_transfer(tx_, handle_, epOut_, txCur_.data(), (int)txCur_.size(), &UsbLink::txDone, this, 5000);
		tx_->flags = LIBUSB_TRANSFER_ADD_ZERO_PACKET;  // WIRE-06, HOST-11
		if (libusb_submit_transfer(tx_) == 0) {
			txBusy_ = true;
			inflight_++;
		} else {
			loseLocked("cannot post OUT transfer");
		}
	}

	static void LIBUSB_CALL rxDone(libusb_transfer *t) { static_cast<UsbLink *>(t->user_data)->onRx(t); }
	static void LIBUSB_CALL txDone(libusb_transfer *t) { static_cast<UsbLink *>(t->user_data)->onTx(t); }

	void onRx(libusb_transfer *t) {
		std::lock_guard<std::mutex> g(m_);
		inflight_--;
		if (lost_) return;
		if (t->status == LIBUSB_TRANSFER_COMPLETED) {
			if (t->actual_length > 0) {
				post({ Event::Data, std::vector<uint8_t>(t->buffer, t->buffer + t->actual_length), {} });
			}
			if (libusb_submit_transfer(t) == 0) {
				inflight_++;
			} else {
				loseLocked("cannot post IN transfer");
			}
			return;
		}
		loseLocked(std::string("IN transfer: ") + transferStatus(t->status));
	}

	void onTx(libusb_transfer *t) {
		std::lock_guard<std::mutex> g(m_);
		inflight_--;
		txBusy_ = false;
		if (lost_) return;
		if (t->status != LIBUSB_TRANSFER_COMPLETED || t->actual_length != t->length) {
			loseLocked(std::string("OUT transfer: ") + transferStatus(t->status));
			return;
		}
		submitTx();
	}

	static const char *transferStatus(int s) {
		switch (s) {
		case LIBUSB_TRANSFER_COMPLETED: return "short";
		case LIBUSB_TRANSFER_ERROR: return "error";
		case LIBUSB_TRANSFER_TIMED_OUT: return "timeout";
		case LIBUSB_TRANSFER_CANCELLED: return "cancelled";
		case LIBUSB_TRANSFER_STALL: return "stall";
		case LIBUSB_TRANSFER_NO_DEVICE: return "no device";
		case LIBUSB_TRANSFER_OVERFLOW: return "overflow";
		default: return "?";
		}
	}

	// Starts the teardown: cancel the transfers. takeLocked() and Closing::close() run when all have come back.
	void loseLocked(const std::string &why) {
		if (lost_) return;
		lost_ = true;
		txq_.clear();
		for (libusb_transfer *t : rx_) {
			if (t) libusb_cancel_transfer(t);
		}
		if (tx_ && txBusy_) libusb_cancel_transfer(tx_);
		post({ Event::Down, {}, why });
	}

	// The device and transfers to free, taken from the shared state under m_ and freed after.
	struct Closing {
		libusb_device_handle *handle = nullptr;
		libusb_transfer *transfers[RX_TRANSFERS + 1] = {};
		void close() {
			for (libusb_transfer *t : transfers) {
				if (t) libusb_free_transfer(t);
			}
			if (handle) {
				libusb_release_interface(handle, 0);
				libusb_close(handle);
			}
			handle = nullptr;
		}
	};

	Closing takeLocked() {
		Closing c;
		for (int i = 0; i < RX_TRANSFERS; i++) {
			c.transfers[i] = rx_[i];
			rx_[i] = nullptr;
		}
		c.transfers[RX_TRANSFERS] = tx_;
		tx_ = nullptr;
		c.handle = handle_;
		handle_ = nullptr;
		lost_ = false;
		txBusy_ = false;
		return c;
	}

	UsbLinkOptions opt_;
	libusb_context *ctx_ = nullptr;
	int efd_ = -1;
	std::thread thread_;
	std::atomic<bool> stop_{ false };
	std::condition_variable cv_;

	// Shared with the USB thread (m_).
	std::mutex m_;
	std::deque<Event> events_;
	libusb_device_handle *handle_ = nullptr;
	uint8_t epIn_ = 0, epOut_ = 0;
	libusb_transfer *rx_[RX_TRANSFERS] = {};
	std::vector<uint8_t> rxBuf_[RX_TRANSFERS];
	libusb_transfer *tx_ = nullptr;
	std::vector<uint8_t> txCur_;
	std::deque<std::vector<uint8_t>> txq_;
	bool txBusy_ = false;
	bool lost_ = false;
	bool resetRequested_ = false;
	int inflight_ = 0;
	std::string lastOpenError_;
	Clock::time_point openedAt_{};
	int quickLosses_ = 0;         // USB thread: quick losses in sequence (HOST-16)
	bool quietDown_ = false;      // main thread: the open was quiet, so the loss is too
	std::string quietOpenText_;   // main thread: a quiet open, not logged at info level yet
	Clock::time_point quietOpenAt_{};

	// Main thread only.
	bool connected_ = false;
	StreamFramer framer_;
	Clock::time_point lastRx_{}, lastPing_{};
	int pingsOut_ = 0;
	uint32_t pingSeq_ = 0;
};

}  // namespace

std::unique_ptr<Link> make_usb_link(const UsbLinkOptions &options, std::string *error) {
	auto link = std::make_unique<UsbLink>(options);
	if (!link->init(error)) return nullptr;
	return link;
}
