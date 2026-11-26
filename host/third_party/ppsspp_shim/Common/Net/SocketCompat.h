// psp-nou shim for PPSSPP's Common/Net/SocketCompat.h (HOST-04). POSIX only for now.
#pragma once
#include "ppsspp_config.h"
#include <cstdint>
#if defined(_WIN32)
#error "Windows support is not done yet (HOST-02). Port the WSA error defines from PPSSPP SocketCompat.h."
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <fcntl.h>
#include <errno.h>
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
