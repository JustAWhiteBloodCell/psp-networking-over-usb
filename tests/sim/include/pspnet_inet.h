/* Host simulation: the sceNetInet calls the test modules use, as in PSPSDK pspnet_inet.h. */
#pragma once
#include "psp_sim.h"
struct sockaddr;
int sceNetInetInit(void);
int sceNetInetTerm(void);
int sceNetInetGetErrno(void);
int sceNetInetSocket(int domain, int type, int protocol);
int sceNetInetBind(int s, const struct sockaddr *my_addr, socklen_t addrlen);
int sceNetInetConnect(int s, const struct sockaddr *serv_addr, socklen_t addrlen);
int sceNetInetListen(int s, int backlog);
int sceNetInetAccept(int s, struct sockaddr *addr, socklen_t *addrlen);
size_t sceNetInetRecv(int s, void *buf, size_t len, int flags);
size_t sceNetInetSend(int s, const void *buf, size_t len, int flags);
int sceNetInetSetsockopt(int s, int level, int optname, const void *optval, socklen_t optlen);
int sceNetInetGetsockopt(int s, int level, int optname, void *optval, socklen_t *optlen);
int sceNetInetShutdown(int s, int how);
int sceNetInetClose(int s);
