// psp-nou-host: the host bridge (component C, DOC-40).
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <poll.h>

#include "bridge.h"
#include "ctl_server.h"
#include "link.h"
#include "link_usb.h"
#include "log.h"
#include "netinfo.h"
#include "resolver.h"

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int) { g_stop = 1; }

static void usage() {
	fprintf(stderr,
		"usage: psp-nou-host [options]\n"
		"  --link <spec>      usb                (psp-nou USB device, DOC-40 4)\n"
		"                     tcp:<host>:<port>  (PSPLINK usbhostfs_pc channel, DEV-08)\n"
		"                     tcp-listen:<port>  (test link, TEST-01)\n"
		"                     default: tcp:127.0.0.1:10005\n"
		"  --pid <hex>        USB PID for --link usb (default %04x)\n"
		"  --device <b>:<a>   USB bus and address for --link usb (default: first found)\n"
		"  --ip <a.b.c.d>     IP address that the PSP reports (default: host primary IP)\n"
		"  --dns <a.b.c.d>    DNS address that the PSP reports; resolver lookups go to it (HOST-52)\n"
		"  --dns-port <n>     UDP port of the --dns server (default 53, for tests)\n"
		"  --ssid <text>      fake SSID (default psp-nou)\n"
		"  --hosts <file>     extra name-to-address table for the resolver\n"
		"  --max-payload <n>  largest payload this host accepts (4096..65536)\n"
		"  --log <level>      error, warn, info, debug, trace (default info)\n"
		"  --ctl-port <n>     control port on 127.0.0.1 for restart commands (DOC-40 8.1).\n"
		"                     0 = any free port (printed in the log). Default: off\n", PNOU_USB_PID_DEFAULT);
}

int main(int argc, char **argv) {
	std::string linkSpec = "tcp:127.0.0.1:10005";
	std::string hostsFile;
	long dnsPort = 53;
	BridgeConfig config;
	long ctlPort = -1;
	UsbLinkOptions usb;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		auto value = [&]() -> std::string {
			if (i + 1 >= argc) {
				fprintf(stderr, "%s needs a value\n", a.c_str());
				exit(2);
			}
			return argv[++i];
		};
		if (a == "--link") {
			linkSpec = value();
		} else if (a == "--ip") {
			config.hasIpOverride = ip_from_string(value(), &config.ipOverride);
			if (!config.hasIpOverride) { fprintf(stderr, "bad --ip\n"); return 2; }
		} else if (a == "--dns") {
			config.hasDnsOverride = ip_from_string(value(), &config.dnsOverride);
			if (!config.hasDnsOverride) { fprintf(stderr, "bad --dns\n"); return 2; }
		} else if (a == "--dns-port") {
			dnsPort = strtol(value().c_str(), nullptr, 10);
			if (dnsPort < 1 || dnsPort > 65535) { fprintf(stderr, "bad --dns-port\n"); return 2; }
		} else if (a == "--ssid") {
			config.ssid = value();
		} else if (a == "--hosts") {
			hostsFile = value();
		} else if (a == "--max-payload") {
			const long v = strtol(value().c_str(), nullptr, 10);
			if (v < (long)PNOU_MIN_PAYLOAD || v > (long)PNOU_MAX_PAYLOAD) { fprintf(stderr, "bad --max-payload\n"); return 2; }
			config.maxPayload = (uint32_t)v;
		} else if (a == "--log") {
			LogLevel lvl;
			if (!log_parse_level(value().c_str(), &lvl)) { fprintf(stderr, "bad --log\n"); return 2; }
			log_set_level(lvl);
		} else if (a == "--pid") {
			char *end = nullptr;
			const std::string v = value();
			const unsigned long pid = strtoul(v.c_str(), &end, 16);
			if (v.empty() || *end || pid == 0 || pid > 0xFFFF || pid == 0x01C9) { fprintf(stderr, "bad --pid (not 01c9: WIRE-03)\n"); return 2; }
			usb.pid = (uint16_t)pid;
		} else if (a == "--device") {
			if (sscanf(value().c_str(), "%d:%d", &usb.bus, &usb.address) != 2) { fprintf(stderr, "bad --device\n"); return 2; }
		} else if (a == "--ctl-port") {
			ctlPort = strtol(value().c_str(), nullptr, 10);
			if (ctlPort < 0 || ctlPort > 65535) { fprintf(stderr, "bad --ctl-port\n"); return 2; }
		} else if (a == "-h" || a == "--help") {
			usage();
			return 0;
		} else {
			fprintf(stderr, "unknown option %s\n", a.c_str());
			usage();
			return 2;
		}
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGPIPE, SIG_IGN);
	// SIGINT and SIGTERM come only inside ppoll(): a signal between the g_stop check and the wait
	// would otherwise be lost, and the wait could have no time limit.
	sigset_t stopSignals, waitMask;
	sigemptyset(&stopSignals);
	sigaddset(&stopSignals, SIGINT);
	sigaddset(&stopSignals, SIGTERM);
	sigprocmask(SIG_BLOCK, &stopSignals, &waitMask);
	sigdelset(&waitMask, SIGINT);
	sigdelset(&waitMask, SIGTERM);

	std::string error;
	std::unique_ptr<Link> link = make_link(linkSpec, usb, &error);
	if (!link) {
		fprintf(stderr, "psp-nou-host: %s\n", error.c_str());
		return 1;
	}
	Resolver resolver;
	if (config.hasDnsOverride) {
		resolver.setDnsServer(config.dnsOverride, (uint16_t)dnsPort);  // HOST-52
	}
	if (!hostsFile.empty() && !resolver.loadHosts(hostsFile, &error)) {
		fprintf(stderr, "psp-nou-host: %s\n", error.c_str());
		return 1;
	}
	Bridge bridge(link.get(), &resolver, config);
	CtlServer ctl(&bridge);
	if (ctlPort >= 0 && !ctl.listen((uint16_t)ctlPort, &error)) {
		fprintf(stderr, "psp-nou-host: %s\n", error.c_str());
		return 1;
	}

	bool linkWentDown = false;
	link->onUp = [&] { bridge.onLinkUp(); };
	link->onDown = [&] { linkWentDown = true; };  // Handled in the loop, not inside a send.

	LOGI("psp-nou-host: link %s", link->describe().c_str());
	std::vector<Message> msgs;
	while (!g_stop) {
		const int tickMs = link->tick();
		std::vector<pollfd> fds;
		if (link->pollFd() >= 0) {
			fds.push_back({ link->pollFd(), link->pollEvents(), 0 });
		}
		const size_t resolverIdx = fds.size();
		fds.push_back({ resolver.wakeFd(), POLLIN, 0 });
		const size_t ctlFirst = ctl.addPollFds(&fds);
		const size_t ctlCount = fds.size() - ctlFirst;
		const size_t first = bridge.addPollFds(&fds);

		int timeoutMs = -1;
		const int64_t us = bridge.usUntilNextDeadline();
		if (us >= 0) timeoutMs = (int)((us + 999) / 1000);
		if (tickMs >= 0 && (timeoutMs < 0 || tickMs < timeoutMs)) timeoutMs = tickMs;

		timespec ts{ timeoutMs / 1000, (long)(timeoutMs % 1000) * 1000000L };
		const int n = ppoll(fds.data(), fds.size(), timeoutMs < 0 ? nullptr : &ts, &waitMask);
		if (n < 0 && errno != EINTR) {
			LOGE("poll: %s", strerror(errno));
			break;
		}
		if (n > 0) {
			if (resolverIdx > 0 && fds[0].revents) {
				msgs.clear();
				link->onReady(fds[0].revents, &msgs);
				for (const Message &m : msgs) {
					bridge.handle(m);
				}
			}
			if (fds[resolverIdx].revents) {
				bridge.onResolverReady();
			}
			ctl.afterPoll(fds, ctlFirst, ctlCount);
			bridge.afterPoll(fds, first);
		}
		bridge.processDeadlines();
		if (linkWentDown) {
			linkWentDown = false;
			bridge.onLinkDown();
		}
	}
	LOGI("psp-nou-host: stopped");
	return 0;
}
