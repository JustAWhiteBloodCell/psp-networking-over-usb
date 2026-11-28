# DOC-10: Wire protocol

This document specifies the protocol between Component B (PSP) and Component C
(host). The protocol has two layers: the USB transport and the messages.

## 1. USB transport

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| WIRE-01 | The PSP must show one vendor-specific interface (class 0xFF, subclass 0x00, protocol 0x00).          |
| WIRE-02 | The interface must have one bulk IN endpoint and one bulk OUT endpoint.                              |
| WIRE-03 | The device must use VID 0x054C. The PID must not be 0x01C9 (PSPLINK usbhostfs). See Q-01.            |
| WIRE-04 | The device must operate at USB 2.0 high speed (512-byte packets). Full speed (64-byte) must also work.|
| WIRE-05 | One message must be one bulk transfer.                                                               |
| WIRE-06 | A transfer must not end on a packet boundary with no end mark. A host sender sends a zero-length packet. The PSP cannot (UNET-17): it splits such a message in two transfers. The receiver must join transfers by the header length (WIRE-70). |
| WIRE-07 | The receiver must post a read buffer of `16 + max_payload` bytes or more.                            |

The PSP is the USB device. The host is the USB host. The host always has one
read posted on the IN endpoint. Thus, the PSP can send a message at any time.

## 2. Byte order and alignment

| ID      | Requirement                                                                          |
|---------|--------------------------------------------------------------------------------------|
| WIRE-10 | All integer fields must be little-endian.                                            |
| WIRE-11 | All fields must have natural alignment in the message. Use padding fields for this.  |
| WIRE-12 | All values in RPC messages must be PSP values (PSP constants, PSP errno, PSP structs).|

Note: WIRE-12 is the base of DEC-04. Component B does not translate any value.

## 3. Message header

Each message starts with a header of 16 bytes.

| Offset | Size | Name     | Description                                                                 |
|--------|------|----------|-----------------------------------------------------------------------------|
| 0      | 4    | magic    | 0x554F4E50 ("PNOU" in memory).                                              |
| 4      | 1    | version  | Protocol version. This document specifies version 1.                        |
| 5      | 1    | type     | Message type (section 4). Bit 7 = 1 for a reply.                            |
| 6      | 2    | flags    | Bit 0: ERROR (the reply has only `ret` and `err`). Other bits must be 0.    |
| 8      | 4    | seq      | Sequence number. A reply has the seq of its request.                        |
| 12     | 4    | length   | Payload length in bytes. It does not include the header.                    |

| ID      | Requirement                                                                                        |
|---------|----------------------------------------------------------------------------------------------------|
| WIRE-20 | The receiver must discard a message with a bad magic or a bad length. It must count the error.     |
| WIRE-21 | The receiver must discard a message with an unknown version, except HELLO.                         |
| WIRE-22 | `length` must not be more than the `max_payload` agreed in HELLO.                                  |
| WIRE-23 | Component B must not use one seq for two requests that wait at the same time.                      |
| WIRE-24 | seq 0 is reserved for messages that have no reply (EVENT, BYE).                                    |

## 4. Message types

### 4.1 Control messages

| Type | Name      | Direction   | Reply | Payload                                       |
|------|-----------|-------------|-------|-----------------------------------------------|
| 0x01 | HELLO     | PSP to host | Yes   | section 5.1                                   |
| 0x02 | PING      | Both        | Yes   | 8 bytes, opaque. The reply has the same bytes.|
| 0x03 | BYE       | Both        | No    | u32 reason                                    |
| 0x04 | EVENT     | Host to PSP | No    | section 5.3                                   |
| 0x05 | CANCEL    | PSP to host | No    | u32 seq of the request to cancel              |
| 0x06 | LOG       | PSP to host | No    | u32 level, u32 source, text (not NUL-terminated) |
| 0x07 | CREDIT    | PSP to host | No    | u32 bytes: the PSP has read this many bytes more |
| 0x08 | CTL       | Host to PSP | Yes   | section 10. Restart commands (development builds). |

### 4.2 Socket messages (RPC)

Each socket message agrees with one sceNetInet function. The request contains
the arguments. The reply contains the return value, the errno, and output data.

| Type | Name        | PSP function(s)                               | Can block |
|------|-------------|-----------------------------------------------|-----------|
| 0x10 | SOCKET      | sceNetInetSocket                              | No        |
| 0x11 | BIND        | sceNetInetBind                                | No        |
| 0x12 | LISTEN      | sceNetInetListen                              | No        |
| 0x13 | ACCEPT      | sceNetInetAccept                              | Yes       |
| 0x14 | CONNECT     | sceNetInetConnect                             | Yes       |
| 0x15 | SENDTO      | sceNetInetSend, sceNetInetSendto              | Yes       |
| 0x16 | RECVFROM    | sceNetInetRecv, sceNetInetRecvfrom            | Yes       |
| 0x17 | SENDMSG     | sceNetInetSendmsg                             | Yes       |
| 0x18 | RECVMSG     | sceNetInetRecvmsg                             | Yes       |
| 0x19 | SETSOCKOPT  | sceNetInetSetsockopt                          | No        |
| 0x1A | GETSOCKOPT  | sceNetInetGetsockopt                          | No        |
| 0x1B | GETNAME     | sceNetInetGetsockname, sceNetInetGetpeername  | No        |
| 0x1C | SHUTDOWN    | sceNetInetShutdown                            | No        |
| 0x1D | CLOSE       | sceNetInetClose, sceNetInetCloseWithRST       | No (Q-06) |
| 0x1E | ABORT       | sceNetInetSocketAbort                         | No        |
| 0x1F | POLL        | sceNetInetPoll                                | Yes       |
| 0x20 | SELECT      | sceNetInetSelect                              | Yes       |
| 0x21 | INET_TERM   | sceNetInetTerm                                | No        |
| 0x22 | CBSTAT      | sceNetInetGetTcpcbstat, sceNetInetGetUdpcbstat| No        |

### 4.3 Resolver messages (RPC)

| Type | Name        | PSP function(s)                                         | Can block |
|------|-------------|---------------------------------------------------------|-----------|
| 0x30 | RES_NTOA    | sceNetResolverStartNtoA, sceNetResolverStartNtoAAsync   | Yes       |
| 0x31 | RES_ATON    | sceNetResolverStartAtoN, sceNetResolverStartAtoNAsync   | Yes       |

Component B keeps the resolver IDs. The host does not know resolver IDs. See
[DOC-30](30-psp-usbnet.md) section 5.

## 5. Payloads

In this section, `sockaddr` is the 16-byte PSP `SceNetInetSockaddrIn`:
u8 sin_len, u8 sin_family, u16 sin_port (network order), u32 sin_addr (network
order), u8 sin_zero[8]. The port and address are in network order, as on the PSP.

### 5.1 HELLO

Request (PSP to host), 48 bytes:

| Offset | Size | Name          | Description                                      |
|--------|------|---------------|--------------------------------------------------|
| 0      | 2    | min_version   | Lowest version that B accepts.                   |
| 2      | 2    | max_version   | Highest version that B accepts.                  |
| 4      | 4    | max_payload   | Largest payload that B can receive.              |
| 8      | 6    | mac           | PSP WLAN MAC address (from sceWlanGetEtherAddr). |
| 14     | 2    | flags         | Bit 0: credit flow control (WIRE-80). Bits 1 to 3: CTL operations that B accepts (WIRE-91). |
| 16     | 4    | fw_version    | sceKernelDevkitVersion().                        |
| 20     | 4    | psp_model     | sceKernelGetModel().                             |
| 24     | 8    | boot_id       | Random value made at module start.               |
| 32     | 16   | game_id       | Disc or homebrew ID, for example "ULUS10029". NUL-padded. Empty if not known. |

Note: The host uses `game_id` to select DNS overrides (HOST-50).

Reply (host to PSP), 112 bytes:

| Offset | Size | Name          | Description                                                  |
|--------|------|---------------|--------------------------------------------------------------|
| 0      | 2    | version       | Selected version.                                            |
| 2      | 2    | pad           | 0.                                                           |
| 4      | 4    | max_payload   | Agreed max payload = min(B value, C value).                  |
| 8      | 8    | session_id    | New random value for each HELLO.                             |
| 16     | 4    | ip            | PSP IP address (network order). See DEC-10.                  |
| 20     | 4    | netmask       | Network order.                                               |
| 24     | 4    | gateway       | Network order.                                               |
| 28     | 4    | dns1          | Network order. Information only (the host resolves).         |
| 32     | 4    | dns2          | Network order.                                               |
| 36     | 6    | bssid         | Fake BSSID for apctl.                                        |
| 42     | 2    | pad           | 0.                                                           |
| 44     | 33   | ssid          | Fake SSID for apctl, NUL-terminated. Default "psp-nou".      |
| 77     | 3    | pad           | 0.                                                           |
| 80     | 32   | host_name     | Host name, NUL-terminated. Information only.                 |

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| WIRE-30 | Component B must send HELLO after each USB connection. B must not send RPC before the reply.    |
| WIRE-31 | When the host receives HELLO, it must close all sockets of the earlier session.                 |
| WIRE-32 | `max_payload` must be 65536 or less. Component C must accept 4096 or more.                       |

### 5.2 RPC request and reply common part

Each RPC reply payload starts with 8 bytes:

| Offset | Size | Name | Description                                                         |
|--------|------|------|---------------------------------------------------------------------|
| 0      | 4    | ret  | The value that the PSP function must return.                        |
| 4      | 4    | err  | The PSP errno for sceNetInetGetErrno. -1 (PNOU_ERR_KEEP): do not change the errno. |

| ID      | Requirement                                                                                       |
|---------|---------------------------------------------------------------------------------------------------|
| WIRE-40 | The host must set `ret` and `err` to the exact PSP values. Component B must not change them.      |
| WIRE-41 | Output data must follow `ret` and `err`. The layout is in the table for each message.             |
| WIRE-42 | If `err` is -1, B must not change the thread errno. The host sends -1 for a successful call, except SOCKET, SETSOCKOPT and CLOSE (they set 0), as PPSSPP does. |
| WIRE-43 | If `ret` is less than 0, the host must send the reply with flag ERROR and with no output data.    |

### 5.3 EVENT

| Offset | Size | Name   | Description                                                      |
|--------|------|--------|------------------------------------------------------------------|
| 0      | 4    | code   | 1 = LINK_DOWN, 2 = LINK_UP, 3 = HOST_SHUTDOWN, 4 = IP_CHANGED.    |
| 4      | 4    | arg    | Code-specific. For IP_CHANGED: new IP (network order).           |

### 5.4 Socket payloads

All fd values are PSP socket numbers (1 to 255). The host allocates them.

| Message    | Request payload                                                       | Reply data after ret, err                         |
|------------|-----------------------------------------------------------------------|---------------------------------------------------|
| SOCKET     | s32 domain, s32 type, s32 protocol                                    | (none). ret = fd or -1.                           |
| BIND       | s32 fd, u32 addrlen, sockaddr                                         | (none)                                            |
| LISTEN     | s32 fd, s32 backlog                                                   | (none)                                            |
| ACCEPT     | s32 fd, u32 want_addr (0 or 1)                                        | sockaddr (if want_addr). ret = new fd or -1.      |
| CONNECT    | s32 fd, u32 addrlen, sockaddr                                         | (none)                                            |
| SENDTO     | s32 fd, s32 flags, u32 addrlen (0 = no address), sockaddr, data       | u32 may_continue. ret = bytes sent.               |
| RECVFROM   | s32 fd, s32 flags, u32 len, u32 want_addr                             | sockaddr (if want_addr), data. ret = data bytes. sin_len 0 = no address (B writes namelen 0). |
| SENDMSG    | s32 fd, s32 flags, u32 namelen, u32 controllen, name, control, data   | (none)                                            |
| RECVMSG    | s32 fd, s32 flags, u32 len, u32 namelen, u32 controllen               | u32 namelen, u32 controllen, u32 msg_flags, name, control, data |
| SETSOCKOPT | s32 fd, s32 level, s32 name, u32 optlen, optval                       | (none)                                            |
| GETSOCKOPT | s32 fd, s32 level, s32 name, u32 optlen                               | u32 optlen, optval                                |
| GETNAME    | s32 fd, u32 which (0 = sock, 1 = peer)                                | sockaddr                                          |
| SHUTDOWN   | s32 fd, s32 how                                                       | (none)                                            |
| CLOSE      | s32 fd, u32 rst (0 or 1)                                              | (none)                                            |
| ABORT      | s32 fd                                                                | (none)                                            |
| POLL       | s32 timeout_ms, u32 nfds, then nfds x {s32 fd, s16 events, s16 pad}    | nfds x s16 revents                                |
| SELECT     | s32 nfds, u32 has_timeout, u32 tv_sec, u32 tv_usec, u32 present_mask, readfds[32], writefds[32], exceptfds[32] | readfds[32], writefds[32], exceptfds[32] |
| INET_TERM  | (none)                                                                | (none)                                            |
| CBSTAT     | u32 which (0 = TCP, 1 = UDP), u32 max_bytes                            | u32 size, records (PSP layout, Q-08)              |

Notes:

- SELECT `present_mask` bit 0, 1, 2 = readfds, writefds, exceptfds is present.
  A set that is not present is all zero bytes in the request and in the reply.
- The fd sets are the 32-byte `SceNetInetFdSet` of the PSP (256 bits).
- For SENDMSG and RECVMSG, Component B flattens the iovec array into one data
  block. B scatters the received data into the iovec array.
- `control` is the raw PSP cmsg area. The host translates it (XLAT-30).

| ID      | Requirement                                                                                         |
|---------|-----------------------------------------------------------------------------------------------------|
| WIRE-50 | For SENDTO, `data` must be max_payload - 32 bytes or less. B splits a larger stream send (UNET-31). |
| WIRE-51 | For RECVFROM, the host must return min(len, max_payload - 24) bytes or less.                         |
| WIRE-52 | A datagram larger than the SENDTO limit must fail with errno EMSGSIZE (122).                         |

### 5.5 Resolver payloads

| Message  | Request payload                                       | Reply data after ret, err                  |
|----------|-------------------------------------------------------|--------------------------------------------|
| RES_NTOA | u32 timeout_s, u32 retries, u32 name_len, name bytes  | u32 addr (network order)                   |
| RES_ATON | u32 timeout_s, u32 retries, u32 addr, u32 buf_len     | u32 name_len, name bytes (NUL-terminated)  |

For resolver replies, `ret` is 0 or an SCE resolver error code (for example
SCE_NET_RESOLVER_ERROR_TIMEOUT = 0x80410410). `err` is 0.

## 6. Cancel and link loss

| ID      | Requirement                                                                                      |
|---------|--------------------------------------------------------------------------------------------------|
| WIRE-60 | When the host receives CANCEL, it must stop the request. It must not send a reply for it.        |
| WIRE-61 | When the USB link stops, the host must close all sockets of the session.                         |
| WIRE-62 | When the USB link stops, B must complete all waits with ret -1 and errno ENETDOWN (115).        |
| WIRE-63 | For a resolver wait, B must use ret SCE_NET_RESOLVER_ERROR_INTERNAL (0x80410417) on link loss.  |
| WIRE-64 | After a new HELLO, the session_id changes. Old fds are not valid. Calls on them must get EBADF. |

## 7. Stream links and log messages

The PSPLINK link mode and the TCP test link carry the messages in a byte stream
(DOC-65 section 3). There, one message is not one USB transfer.

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| WIRE-70 | On a stream link, the receiver must read the header, then `length` bytes. If the magic is bad, it must discard bytes until it finds the magic. |
| WIRE-71 | LOG `level` is 0 = error, 1 = warn, 2 = info, 3 = debug. `source` is 0 = B, 1 = A, 2 = test module.  |
| WIRE-72 | Component C must write each LOG message to its log with the PSP time of arrival.                     |
| WIRE-73 | Component B must not send LOG messages above the level set by `log_level=` in `psp-nou.ini`.         |

## 8. Credit flow control

The PSPLINK async channel puts host data in a ring buffer of 4096 bytes on the
PSP. It drops the bytes that do not fit, with no error. Thus, in PSPLINK mode
the host must not send more than the PSP can hold.

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| WIRE-80 | If HELLO has flag bit 0, the host must not have more than 3072 bytes (PNOU_PSPLINK_WINDOW) sent and not given back by CREDIT. The window starts full at the HELLO reply. |
| WIRE-81 | The host must keep the order of its messages. A message that does not fit waits, and the next messages wait behind it. |
| WIRE-82 | With credit, max_payload must be 3072 - 16 or less. B-k sends 2048 (PNOU_PSPLINK_PAYLOAD).           |
| WIRE-83 | B-k must send CREDIT when it has read 512 bytes or more, and when no data arrives for 100 ms.        |

## 9. Example sequence

```
PSP (B)                                   Host (C)
  | HELLO seq=1                              |
  |----------------------------------------->|
  |               HELLO|0x80 seq=1 (ip, ...) |
  |<-----------------------------------------|
  | SOCKET seq=2 (2, 1, 0)                   |
  |----------------------------------------->|  socket(AF_INET, SOCK_STREAM, 0)
  |         SOCKET|0x80 seq=2 ret=1 err=0    |
  |<-----------------------------------------|
  | CONNECT seq=3 (fd=1, 93.184.216.34:80)   |
  |----------------------------------------->|  connect() -> EINPROGRESS, park
  | RECVFROM seq=4 (fd=7, len=512)           |   (other thread, other socket)
  |----------------------------------------->|  ...
  |        CONNECT|0x80 seq=3 ret=0 err=0    |  socket writable, SO_ERROR = 0
  |<-----------------------------------------|
```

## 10. Restart commands (CTL)

The host can tell the PSP to restart. This is necessary in NATIVE mode, where
PSPLINK and `pspsh reset` are not available (DOC-65 section 7). CTL also
operates in PSPLINK mode and on the TCP test link.

Request (host to PSP), 136 bytes (`pnou_ctl_req`):

| Offset | Size | Name | Description                                                    |
|--------|------|------|----------------------------------------------------------------|
| 0      | 4    | op   | 1 EXIT_VSH, 2 LOADEXEC, 3 COLD_RESET.                         |
| 4      | 4    | arg  | 0. Reserved.                                                   |
| 8      | 128  | path | LOADEXEC only: the EBOOT path, NUL-terminated. Else all 0.     |

Reply: `ret`, `err` (section 5.2). ret 0: B accepted the operation and does it
after the reply. ret -1: B did not accept it (`err` EOPNOTSUPP or EINVAL).

| Op | Name       | Function on the PSP                                    | HELLO flag | Define in B-k                |
|----|------------|--------------------------------------------------------|------------|------------------------------|
| 1  | EXIT_VSH   | `sctrlKernelExitVSH(NULL)`. Stops the game. Shows the XMB. | 0x0002 | `PNOU_ENABLE_CTL_EXIT_VSH`   |
| 2  | LOADEXEC   | `sctrlKernelLoadExecVSHMs2(path)`. Starts an EBOOT, for example PSPLINK. | 0x0004 | `PNOU_ENABLE_CTL_LOADEXEC`   |
| 3  | COLD_RESET | `scePowerRequestColdReset(0)`. Full reboot. The cIPL starts the CFW again. | 0x0008 | `PNOU_ENABLE_CTL_COLD_RESET` |

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| WIRE-90 | Each CTL operation must be in B-k only if its define is 1. `PNOU_ENABLE_CTL` sets the default of the three defines. Its default is 1. A release build must use `make CTL=0`. |
| WIRE-91 | HELLO `flags` must have the bit of each operation that is in B-k, and no other CTL bit.               |
| WIRE-92 | The host must not send a CTL operation that HELLO did not show. It must tell the operator that the PSP does not accept it. |
| WIRE-93 | B-k must reply to CTL before it does the operation. Then it must send BYE (reason 1, PNOU_BYE_CTL). Then it must wait 100 ms. Then it must do the operation. |
| WIRE-94 | For LOADEXEC, B-k must accept only a path that starts with `ms0:/` or `ef0:/`, ends with `.PBP` (any case), and has fewer than 128 bytes. Else it must reply EINVAL. |
| WIRE-95 | B-k must reply EOPNOTSUPP to an unknown op, and to an op that its build does not contain.             |
| WIRE-96 | The host must give the CTL commands only on its control port (`--ctl-port`, HOST-70). The port must listen on 127.0.0.1 only. |

Note: CTL cannot recover a PSP that does not run B-k code (a kernel deadlock,
or interrupts off). Then a power cycle is necessary (DEV-12).
