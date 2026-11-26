#include "sockets.h"

#include <unistd.h>

int SocketTable::allocate() {
	for (int n = 0; n < COUNT - MIN_FD; n++) {
		int i = lastSlot_ + 1 + n;
		if (i >= COUNT) {
			i -= COUNT - MIN_FD;
		}
		if (!sockets_[i].used) {
			lastSlot_ = i;
			sockets_[i] = InetSocket{};
			sockets_[i].used = true;
			return i;
		}
	}
	return 0;
}

InetSocket *SocketTable::get(int fd) {
	if (fd < MIN_FD || fd >= COUNT || !sockets_[fd].used) {
		return nullptr;
	}
	return &sockets_[fd];
}

void SocketTable::release(int fd) {
	InetSocket *s = get(fd);
	if (!s) {
		return;
	}
	if (s->host >= 0) {
		close(s->host);
	}
	*s = InetSocket{};
}

void SocketTable::releaseAll() {
	for (int i = MIN_FD; i < COUNT; i++) {
		release(i);
	}
}
