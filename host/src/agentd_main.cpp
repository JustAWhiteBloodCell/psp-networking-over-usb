// pnou-agentd: the host side of the dev agent (component D, DOC-66).
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>
#include <vector>

#include "agent_channels.h"
#include "agent_commands.h"
#include "agent_server.h"
#include "link.h"
#include "link_usb.h"
#include "log.h"

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int) { g_stop = 1; }

static void usage() {
	fprintf(stderr,
		"usage: pnou-agentd [options]\n"
		"  --link <spec>      usb                (the dev agent USB device, AGT-02; default)\n"
		"                     tcp-listen:<port>  (the simulated agent, tests/sim)\n"
		"  --root <dir>       the folder that the PSP sees as host0:/ (default: .)\n"
		"  --pid <hex>        USB PID for --link usb (default %04x)\n"
		"  --device <b>:<a>   USB bus and address for --link usb (default: first found)\n"
		"  --base <port>      command port on 127.0.0.1 (default %d). Channel N is <port> + N.\n"
		"  --log <level>      error, warn, info, debug, trace (default info)\n", PNOU_AGENT_PID, PNOU_AGENT_BASE_PORT);
}

int main(int argc, char **argv) {
	std::string linkSpec = "usb";
	std::string root = ".";
	UsbLinkOptions usb;
	usb.pid = PNOU_AGENT_PID;
	long base = PNOU_AGENT_BASE_PORT;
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
		} else if (a == "--root") {
			root = value();
		} else if (a == "--base") {
			base = strtol(value().c_str(), nullptr, 10);
			if (base < 0 || base > 65535) { fprintf(stderr, "bad --base\n"); return 2; }
		} else if (a == "--log") {
			LogLevel lvl;
			if (!log_parse_level(value().c_str(), &lvl)) { fprintf(stderr, "bad --log\n"); return 2; }
			log_set_level(lvl);
		} else if (a == "--pid") {
			char *end = nullptr;
			const std::string v = value();
			const unsigned long pid = strtoul(v.c_str(), &end, 16);
			if (v.empty() || *end || pid == 0 || pid > 0xFFFF || pid == 0x01C9) { fprintf(stderr, "bad --pid\n"); return 2; }
			usb.pid = (uint16_t)pid;
		} else if (a == "--device") {
			if (sscanf(value().c_str(), "%d:%d", &usb.bus, &usb.address) != 2) { fprintf(stderr, "bad --device\n"); return 2; }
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
		fprintf(stderr, "pnou-agentd: %s\n", error.c_str());
		return 1;
	}
	link->setMaxPayload(PNOU_NATIVE_PAYLOAD);
	AgentServer server(link.get(), root);
	AgentCommands commands(&server);
	AgentChannels channels(&server);
	commands.setChannels(&channels);
	if (!commands.listen((uint16_t)base, &error) || !channels.listen((uint16_t)base, &error)) {
		fprintf(stderr, "pnou-agentd: %s\n", error.c_str());
		return 1;
	}
	bool linkWentDown = false;
	link->onDown = [&] { linkWentDown = true; };

	LOGI("pnou-agentd: link %s, host0: = %s", link->describe().c_str(), root.c_str());
	std::vector<Message> msgs;
	while (!g_stop) {
		const int tickMs = link->tick();
		std::vector<pollfd> fds;
		fds.push_back({ link->pollFd(), link->pollEvents(), 0 });  // fd -1 is ignored by poll
		const size_t cmdFirst = commands.addPollFds(&fds);
		const size_t cmdCount = fds.size() - cmdFirst;
		const size_t chFirst = channels.addPollFds(&fds);
		const size_t chCount = fds.size() - chFirst;
		int timeoutMs = tickMs;
		const int dl = server.msUntilDeadline();
		if (dl >= 0 && (timeoutMs < 0 || dl < timeoutMs)) timeoutMs = dl;
		timespec ts{ timeoutMs / 1000, (long)(timeoutMs % 1000) * 1000000L };
		const int n = ppoll(fds.data(), fds.size(), timeoutMs < 0 ? nullptr : &ts, &waitMask);
		if (n < 0 && errno != EINTR) {
			LOGE("poll: %s", strerror(errno));
			break;
		}
		if (n > 0 && fds[0].fd >= 0 && fds[0].revents) {
			msgs.clear();
			link->onReady(fds[0].revents, &msgs);
			for (const Message &m : msgs) server.handle(m);
		}
		if (n > 0) commands.afterPoll(fds, cmdFirst, cmdCount);
		if (n > 0) channels.afterPoll(fds, chFirst, chCount);
		server.processDeadlines();
		if (linkWentDown) {
			linkWentDown = false;
			server.onLinkDown();
		}
	}
	LOGI("pnou-agentd: stopped");
	return 0;
}
