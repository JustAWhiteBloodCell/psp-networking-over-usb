# DOC-50: Translation rules

Component C translates all PSP values to host values and back (DEC-04).
This document gives the rules. Most rules are already code in PPSSPP.

## 1. Source of the rules

| ID      | Requirement                                                                                              |
|---------|----------------------------------------------------------------------------------------------------------|
| XLAT-01 | C must use the PPSSPP functions in table 2 for the translation. Do not write new tables for these values.|
| XLAT-02 | If a PPSSPP function returns an unknown value, C must reply ret -1 with the errno in table 2.             |
| XLAT-03 | Behavior that PPSSPP verified with pspautotests has priority over the BSD manual pages.                   |

## 2. Value translation

| Value                    | PSP to host                        | Host to PSP                      | Unknown value result     |
|--------------------------|------------------------------------|----------------------------------|--------------------------|
| Address family           | `convertSocketDomainPSP2Host`      | `convertSocketDomainHost2PSP`    | EAFNOSUPPORT (106)       |
| Socket type and flags    | `convertSocketTypePSP2Host`        | `convertSocketTypeHost2PSP`      | ESOCKTNOSUPPORT (124)    |
| Protocol                 | `convertSocketProtoPSP2Host`       | `convertSocketProtoHost2PSP`     | EPROTONOSUPPORT (123)    |
| MSG_* flags              | `convertMSGFlagsPSP2Host`          | `convertMSGFlagsHost2PSP`        | Drop the unknown bits    |
| Sockopt level            | `convertSockoptLevelPSP2Host`      | `convertSockoptLevelHost2PSP`    | ENOPROTOOPT (109)        |
| Sockopt name             | `convertSockoptNamePSP2Host`       | `convertSockoptNameHost2PSP`     | ENOPROTOOPT (109)        |
| Cmsg type                | `convertCMsgTypePSP2Host`          | `convertCMsgTypeHost2PSP`        | Drop the cmsg            |
| errno                    | (not used)                         | `convertInetErrnoHost2PSP`       | EINVAL (22)              |
| Poll events              | INET_POLL* constants               | INET_POLL* constants             | Drop the unknown bits    |
| Shutdown how             | PSP_NET_INET_SHUT_* to SHUT_*      | (not used)                       | EINVAL (22)              |

Note: PSP SOL_SOCKET is 0xFFFF. Linux SOL_SOCKET is 1. Thus, the level
translation is necessary.

## 3. Structures

### 3.1 sockaddr

| ID      | Requirement                                                                                       |
|---------|---------------------------------------------------------------------------------------------------|
| XLAT-10 | C must read `sin_family` from byte 1. Byte 0 (`sin_len`) is the BSD length. Ignore it on input.   |
| XLAT-11 | C must write `sin_len` = 16 and `sin_family` = 2 on output.                                       |
| XLAT-12 | C must copy `sin_port` and `sin_addr` without a byte order change (both are network order).       |
| XLAT-13 | If addrlen is less than 8 or the family is not AF_INET, reply ret -1, errno EAFNOSUPPORT (106).   |

### 3.2 Addresses

| ID      | Requirement                                                                                       |
|---------|---------------------------------------------------------------------------------------------------|
| XLAT-20 | BIND to the PSP IP must bind the host socket to `--bind`, or to INADDR_ANY if `--bind` is not set.|
| XLAT-21 | If `--ip` is set, GETNAME (sock) must replace the host primary address with the PSP IP. It must not replace INADDR_ANY: 4.4BSD also returns 0.0.0.0 for a socket bound to any. |
| XLAT-22 | If `--ip` is set, CONNECT and SENDTO to the PSP IP must go to 127.0.0.1.                          |
| XLAT-23 | Before a SENDTO to 255.255.255.255 or a subnet broadcast, C must set SO_BROADCAST on the host socket if the PSP set it. |

Note: With DEC-10, the PSP IP is the host primary address. Then XLAT-20 and
XLAT-21 change almost nothing. They are necessary for `--ip`.

### 3.3 Socket options

Some PSP options do not agree with a host option. Keep them in the socket
table, as `sceNetInet.cpp` does (4.4BSD `sosetopt` and `sogetopt` model).

| PSP option                 | Host action                                                            |
|----------------------------|------------------------------------------------------------------------|
| SO_NBIO (0x1009)           | Set `nbio` = (optval != 0). Host socket stays non-blocking. GET returns 0x80 or 0. |
| SO_BIO (0x100A)            | Set `nbio` = 0.                                                        |
| SO_RCVTIMEO, SO_SNDTIMEO   | SET: one u32 in microseconds. Keep in table. Do not set on host. GET: value in 10 ms ticks (250000 gives 25). |
| SO_RCVLOWAT, SO_SNDLOWAT   | Keep in table. Use for readiness checks as PPSSPP does.                |
| SO_ERROR                   | Read from host and clear. Return an SCE code: 0x80010000 OR the PSP errno (ECONNREFUSED gives 0x8001006F, pspautotests net/inet/tcp). |
| SO_TYPE                    | Return the PSP type from the table.                                    |
| SO_NOSIGPIPE (0x1022)      | Keep in table. Host always uses MSG_NOSIGNAL or SO_NOSIGPIPE.          |
| SO_REUSEADDR, SO_REUSEPORT | Set on host.                                                           |
| SO_LINGER                  | Set on host. Convert the PSP struct (2 x s32) to host `struct linger`. |
| SO_SNDBUF, SO_RCVBUF       | Keep the PSP value in table. Set on host. Return the PSP value.        |
| TCP_NODELAY                | Set on host.                                                           |
| IP_TTL, IP_TOS, IP_MULTICAST_*, IP_ADD/DROP_MEMBERSHIP | Set on host. Same layout.                  |
| Other                      | Reply ret -1, errno ENOPROTOOPT (109).                                 |

| ID      | Requirement                                                                              |
|---------|------------------------------------------------------------------------------------------|
| XLAT-25 | GETSOCKOPT for a kept option must return the kept value, not the host value.              |
| XLAT-26 | The default values must agree with PPSSPP (`SocketManager::CreateSocket`).                |

### 3.4 Control messages (SENDMSG, RECVMSG)

| ID      | Requirement                                                                                   |
|---------|-----------------------------------------------------------------------------------------------|
| XLAT-30 | C must translate each `InetCmsghdr` (s32 len, s32 level, s32 type, data) to a host cmsghdr.   |
| XLAT-31 | C must use 4-byte alignment for PSP cmsg data, as PPSSPP does.                                |
| XLAT-32 | C must drop SCM_RIGHTS and SCM_CREDS. They have no meaning for the PSP.                       |

### 3.5 fd sets and timeval

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| XLAT-40 | C must read the 256-bit PSP fd set as 8 x u32 (bit n of word n/32).                            |
| XLAT-41 | SELECT with an fd that is not in the socket table must fail with EBADF and no sets. POLL must give POLLNVAL for that entry and count it (pspautotests net/inet/poll, polledge). |
| XLAT-42 | C must convert the PSP timeval (u32 sec, u32 usec) to a deadline.                              |
| XLAT-43 | A POLL timeout below 0 means no deadline. 0 means one try with no wait.                         |
| XLAT-44 | SO_RCVTIMEO and SO_SNDTIMEO count in whole 10 ms ticks. A value below 10000 us means no timeout (PPSSPP SocketWaitUs, pspautotests net/inet/limits). |
| XLAT-45 | A datagram longer than SO_SNDBUF must fail with EMSGSIZE, as 4.4BSD sosend() does.              |

## 4. Errno

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| XLAT-50 | Each failed host call must give `err` = `convertInetErrnoHost2PSP(host errno)`.                  |
| XLAT-51 | A successful call must give `err` = 0, except where PPSSPP keeps the old errno. Use PPSSPP.     |
| XLAT-52 | On Windows, C must convert WSA errors to POSIX errno values before XLAT-50.                     |

## 5. PSP errno values used in this design

| Name         | Value | Use in this design                                  |
|--------------|-------|-----------------------------------------------------|
| EINTR        | 4     | ABORT completes parked operations (HOST-42)         |
| EINPROGRESS  | 119   | Non-blocking CONNECT, or CONNECT deadline           |
| EDESTADDRREQ | 121   | UDP send with no address on an unconnected socket   |
| EBADF        | 9     | Unknown fd, closed fd, old session                  |
| EAGAIN       | 11    | Non-blocking call, timeout                          |
| EFAULT       | 14    | Bad user pointer (UNET-61)                          |
| EINVAL       | 22    | Bad payload or argument                             |
| EMFILE       | 24    | No free fd (HOST-31)                                |
| EOPNOTSUPP   | 95    | Unknown message type                                |
| EAFNOSUPPORT | 106   | Family not AF_INET                                  |
| ENOPROTOOPT  | 109   | Unknown socket option                               |
| ENETDOWN     | 115   | No session, link loss                               |
| EMSGSIZE     | 122   | Datagram larger than the message limit              |
| EPROTONOSUPPORT | 123 | Unknown protocol                                   |
| ESOCKTNOSUPPORT | 124 | Unknown socket type                                |

The values come from `NetInetConstants.h` (ERROR_INET_*). Some PSP errno values
are not the same as the Linux values. For example, EAFNOSUPPORT is 106 on the PSP
and 97 on Linux.
