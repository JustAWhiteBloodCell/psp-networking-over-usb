// Translation between PSP values and host values (part C4, DOC-50).
// The constant tables are PPSSPP's NetInetConstants.cpp (XLAT-01). This file adds the checks that
// psp-nou needs before it calls them (XLAT-02) and the structure conversions.
#pragma once

#include <cstdint>
#include <netinet/in.h>

#include "pnou_proto.h"

// A host errno as a PSP errno (XLAT-50). An errno that the PPSSPP table does not know becomes EINVAL.
int xlat_errno(int hostErrno);

// PSP MSG_* flags to host flags, without MSG_DONTWAIT (the bridge does non-blocking mode itself).
int xlat_msg_flags_to_host(int pspFlags);
int xlat_msg_flags_to_psp(int hostFlags);

// PSP sockaddr to host sockaddr_in (XLAT-10, XLAT-12). Copies family, port and address as they are,
// as PPSSPP does. Returns the length to give the host call: min(pspLen, 16), and 0 for a negative one.
int xlat_sockaddr_to_host(const pnou_sockaddr &psp, int32_t pspLen, sockaddr_in *host);
// Host sockaddr_in to a full PSP sockaddr with sin_len 16 (XLAT-11).
pnou_sockaddr xlat_sockaddr_to_psp(const sockaddr_in &host);

// Whether a PSP protocol-level option (level IPPROTO_IP or IPPROTO_TCP) has a host equivalent.
bool xlat_protocol_option_known(int level, int name);
int xlat_sockopt_level_to_host(int level);
int xlat_sockopt_name_to_host(int name, int level);
