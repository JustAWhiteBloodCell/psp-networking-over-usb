// PSP socket table (part C3, DOC-40 section 6). Modelled on PPSSPP's SocketManager and InetSocket.
#pragma once

#include <cstdint>

struct InetSocket {
	bool used = false;
	int host = -1;           // Host socket, always non-blocking (HOST-07).
	// PSP values from SOCKET.
	int domain = 0;
	int type = 0;
	int protocol = 0;
	// Options as the PSP sees them (DOC-50 section 3.3).
	bool nonblocking = false;
	uint32_t recvTimeoutUs = 0;  // 0 = no timeout
	uint32_t sendTimeoutUs = 0;
	uint32_t soOptions = 0;      // PSP_NET_INET_SO_* flag bits
	int lingerTime = 0;
	int sndBuf = 0;
	int rcvBuf = 0;
	int sndLowat = 0;
	int rcvLowat = 0;
	int ipTtl = 64;
	// What the PSP bound, for EADDRINUSE checks. boundAddr is in network order.
	uint32_t boundAddr = 0;
	uint16_t boundPort = 0;
	// 4.4BSD threw the TCP control block away (as InetSocket::tcpClosed in PPSSPP).
	bool tcpClosed = false;
	bool listening = false;
};

class SocketTable {
public:
	enum { MIN_FD = 1, COUNT = 256 };  // PSP fds 1..255 (HOST-30)

	// Takes a free fd round-robin after the last one (HOST-30). Returns 0 if all are in use.
	int allocate();
	InetSocket *get(int fd);
	// Closes the host socket and frees the fd.
	void release(int fd);
	void releaseAll();
	InetSocket &at(int fd) { return sockets_[fd]; }

private:
	InetSocket sockets_[COUNT];
	int lastSlot_ = 0;
};
