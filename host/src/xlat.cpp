#include "xlat.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "Core/HLE/NetInetConstants.h"
#include "log.h"

int xlat_errno(int hostErrno) {
	if (hostErrno == 0) {
		return 0;
	}
	const int psp = convertInetErrnoHost2PSP(hostErrno);
	if (psp != hostErrno) {
		return psp;
	}
	// The table returns its input for a value that it does not know. But many errnos have the same
	// number on the host and the PSP (EAGAIN 11, ECONNREFUSED 111 on Linux), and the table also
	// returns those unchanged. Thus, accept the value if the PSP has an errno with that number.
	if (strcmp(convertInetErrno2str(psp), "(unknown!)") != 0) {
		return psp;
	}
	LOGW("xlat: host errno %d (%s) has no PSP value, using EINVAL", hostErrno, strerror(hostErrno));
	return ERROR_INET_EINVAL;
}

int xlat_msg_flags_to_host(int pspFlags) {
	return convertMSGFlagsPSP2Host(pspFlags & ~PSP_NET_INET_MSG_DONTWAIT);
}

int xlat_msg_flags_to_psp(int hostFlags) {
	return convertMSGFlagsHost2PSP(hostFlags);
}

int xlat_sockaddr_to_host(const pnou_sockaddr &psp, int32_t pspLen, sockaddr_in *host) {
	memset(host, 0, sizeof(*host));
	// sin_len (byte 0) is ignored. PSP AF_INET (2) is also AF_INET on the hosts psp-nou runs on.
	host->sin_family = psp.sin_family;
	host->sin_port = psp.sin_port;
	host->sin_addr.s_addr = psp.sin_addr;
	return std::clamp<int32_t>(pspLen, 0, (int32_t)sizeof(sockaddr_in));
}

pnou_sockaddr xlat_sockaddr_to_psp(const sockaddr_in &host) {
	pnou_sockaddr psp{};
	psp.sin_len = (uint8_t)sizeof(pnou_sockaddr);
	psp.sin_family = (uint8_t)convertSocketDomainHost2PSP(host.sin_family);
	psp.sin_port = host.sin_port;
	psp.sin_addr = host.sin_addr.s_addr;
	return psp;
}

bool xlat_protocol_option_known(int level, int name) {
	if (level == PSP_NET_INET_IPPROTO_IP) {
		switch (name) {
		case PSP_NET_INET_IP_OPTIONS:
		case PSP_NET_INET_IP_HDRINCL:
		case PSP_NET_INET_IP_TOS:
		case PSP_NET_INET_IP_TTL:
		case PSP_NET_INET_IP_MULTICAST_IF:
		case PSP_NET_INET_IP_MULTICAST_TTL:
		case PSP_NET_INET_IP_MULTICAST_LOOP:
		case PSP_NET_INET_IP_ADD_MEMBERSHIP:
		case PSP_NET_INET_IP_DROP_MEMBERSHIP:
			return true;
		default:
			return false;
		}
	}
	if (level == PSP_NET_INET_IPPROTO_TCP) {
		return name == PSP_NET_INET_TCP_NODELAY || name == PSP_NET_INET_TCP_MAXSEG;
	}
	return false;
}

int xlat_sockopt_level_to_host(int level) {
	return convertSockoptLevelPSP2Host(level);
}

int xlat_sockopt_name_to_host(int name, int level) {
	return convertSockoptNamePSP2Host(name, level);
}
