#include "netinfo.h"

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

std::string ip_to_string(uint32_t netOrder) {
	in_addr a{};
	a.s_addr = netOrder;
	char buf[INET_ADDRSTRLEN];
	inet_ntop(AF_INET, &a, buf, sizeof(buf));
	return buf;
}

bool ip_from_string(const std::string &s, uint32_t *netOrder) {
	in_addr a{};
	if (inet_pton(AF_INET, s.c_str(), &a) != 1) {
		return false;
	}
	*netOrder = a.s_addr;
	return true;
}

static uint32_t primary_ip() {
	// connect() on a UDP socket only selects a route and a source address. It sends nothing.
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		return 0;
	}
	sockaddr_in dst{};
	dst.sin_family = AF_INET;
	dst.sin_port = htons(53);
	inet_pton(AF_INET, "192.0.2.1", &dst.sin_addr);  // TEST-NET-1: only the route matters.
	uint32_t ip = 0;
	if (connect(fd, (sockaddr *)&dst, sizeof(dst)) == 0) {
		sockaddr_in local{};
		socklen_t len = sizeof(local);
		if (getsockname(fd, (sockaddr *)&local, &len) == 0) {
			ip = local.sin_addr.s_addr;
		}
	}
	close(fd);
	return ip;
}

static uint32_t netmask_of(uint32_t ip) {
	ifaddrs *list = nullptr;
	uint32_t mask = 0;
	if (getifaddrs(&list) != 0) {
		return 0;
	}
	for (ifaddrs *i = list; i; i = i->ifa_next) {
		if (i->ifa_addr && i->ifa_netmask && i->ifa_addr->sa_family == AF_INET &&
			((sockaddr_in *)i->ifa_addr)->sin_addr.s_addr == ip) {
			mask = ((sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr;
			break;
		}
	}
	freeifaddrs(list);
	return mask;
}

static uint32_t default_gateway() {
	// Linux: the default route in /proc/net/route. The values there are in network order, as hex.
	std::ifstream f("/proc/net/route");
	std::string line;
	std::getline(f, line);
	while (std::getline(f, line)) {
		char iface[64];
		unsigned dest = 0, gw = 0;
		if (sscanf(line.c_str(), "%63s %x %x", iface, &dest, &gw) == 3 && dest == 0 && gw != 0) {
			return gw;
		}
	}
	return 0;
}

static void dns_servers(uint32_t *dns1, uint32_t *dns2) {
	std::ifstream f("/etc/resolv.conf");
	std::string line;
	int n = 0;
	while (std::getline(f, line) && n < 2) {
		std::istringstream ss(line);
		std::string key, value;
		ss >> key >> value;
		uint32_t a;
		if (key == "nameserver" && ip_from_string(value, &a)) {
			*(n == 0 ? dns1 : dns2) = a;
			n++;
		}
	}
}

HostNetInfo netinfo_query() {
	HostNetInfo info;
	info.ip = primary_ip();
	if (info.ip == 0) {
		ip_from_string("127.0.0.1", &info.ip);
	}
	info.netmask = netmask_of(info.ip);
	info.gateway = default_gateway();
	dns_servers(&info.dns1, &info.dns2);
	char name[64] = {};
	gethostname(name, sizeof(name) - 1);
	info.hostName = name;
	return info;
}
