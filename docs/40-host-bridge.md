# DOC-40: Component C, host bridge (psp-nou-host)

## 1. Function

Component C is a user-mode program on the host computer. It finds the PSP on
USB with libusb. It receives socket messages from the PSP. It does the socket
calls on host sockets. It translates all values (DEC-04).

Component C keeps all socket state (DEC-03). It also does all blocking and all
timeouts (DEC-05).

## 2. General requirements

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| HOST-01 | C must be written in C++17. C must use libusb-1.0. C must not use other runtime libraries.          |
| HOST-02 | C must compile and run on Linux. C must also compile for macOS and Windows.                          |
| HOST-03 | C must run without root on Linux. Install a udev rule for VID 0x054C and the psp-nou PID.            |
| HOST-04 | C must use the PPSSPP files `NetInetConstants.h` and `NetInetConstants.cpp` for translation.        |
| HOST-05 | C must serve one PSP. A second PSP needs a second C process (`--device` option).                     |
| HOST-06 | C must keep operating when the PSP disconnects. It must wait for the PSP again.                      |
| HOST-07 | All host sockets must be non-blocking.                                                               |

Note on HOST-04: `NetInetConstants.cpp` uses only `hleLogError`, `Log::` and
`StringFromFormat` from PPSSPP. Supply them in one shim header,
`host/third_party/ppsspp/ppsspp_shim.h`. Do not change the PPSSPP files.

PPSSPP uses the GPL version 2 or later. All of psp-nou, with Component C, uses
the GPL version 3 or later. See DEC-12 and DEC-27.

## 3. Structure

| Part | Name            | Thread       | Function                                                         |
|------|-----------------|--------------|------------------------------------------------------------------|
| C1   | USB link        | usb thread   | Find, open, claim. Async bulk transfers. Reconnect.              |
| C2   | Dispatcher      | net thread   | Parse messages. Call the handler for each type.                  |
| C3   | Socket table    | net thread   | PSP fd 1..255 to host socket. Options. Parked operations.        |
| C4   | Translation     | net thread   | PSP values to host values and back (DOC-50).                     |
| C5   | Event loop      | net thread   | poll() on host sockets and a wake pipe. Timers.                  |
| C6   | Resolver pool   | 4 workers    | getaddrinfo and getnameinfo. DNS overrides.                      |
| C7   | Config and log  | all          | Command line options. Log. Statistics.                           |

```
usb thread                          net thread                              resolver workers
+-----------------+   rx queue    +----------------------------------+    +----------------+
| libusb async IN |-------------->| C2 dispatch -> C3/C4 handlers    |--->| getaddrinfo    |
| libusb async OUT|<--------------| C5 poll(host sockets, wake pipe) |<---| result queue   |
+-----------------+   tx queue    +----------------------------------+    +----------------+
```

Only the net thread touches the socket table. Thus, the socket table needs no lock.

## 4. Part C1: USB link

Do the procedure that follows at start and after each disconnect:

1. Wait for a device with VID 0x054C and the psp-nou PID. Use hotplug if available.
2. Open the device. Claim interface 0.
3. Find the bulk IN and bulk OUT endpoints.
4. Post 2 reads on the IN endpoint. Each read buffer is 16 + 65536 bytes.
5. Wait for HELLO. Send the HELLO reply (section 5.1).

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| HOST-10 | C1 must send messages in queue order. Only one OUT transfer can be active.                      |
| HOST-11 | C1 must add a zero-length packet when required (WIRE-06).                                        |
| HOST-12 | On a transfer error or LIBUSB_ERROR_NO_DEVICE, C1 must report link loss to C2 (WIRE-61).        |
| HOST-13 | C1 must send PING each 2 s with no traffic. 3 PINGs with no reply mean link loss.               |
| HOST-14 | C1 must use seq 0x7F000000 and up for its PINGs. It must not give their replies to C2.          |
| HOST-15 | C1 must ignore an IN transfer of 0 bytes (UNET-17).                                              |
| HOST-16 | After a device loss, C1 must wait before it opens the device again: 100 ms, doubled after each loss that comes less than 1 s after the open, up to 2 s. After 2 such losses in sequence, the open and loss lines must go to the debug level. An open that then stays up for 1 s must give one info line with the count of quick losses. |

Implementation notes (`host/src/link_usb.cpp`):
- libusb runs in a thread of C1. The main loop polls one eventfd. Events go to C2 in order: up,
  data (one IN transfer each), down.
- Step 1 checks the device list each 500 ms. It does not use hotplug: that is the same on all
  platforms. A device that is in the list but cannot be claimed (for example during a detach) is
  tried again.
- Messages from the PSP pass through the stream framer (WIRE-70) also on USB. Thus a PSP that puts
  two messages in one transfer still works.

## 5. Part C2: Dispatcher

### 5.1 HELLO

1. Check the version range. Select the highest common version.
2. Close all sockets of the earlier session (WIRE-31). Cancel all parked operations.
3. Make a new session_id.
4. Find the host primary IPv4 address (the source address of a route to 0.0.0.0).
5. Fill the reply. Use `--ip`, `--ssid` and `--dns` options if given.

| ID      | Requirement                                                                                       |
|---------|---------------------------------------------------------------------------------------------------|
| HOST-20 | If the host primary address changes, C must send EVENT IP_CHANGED.                                 |
| HOST-21 | C must log the PSP model, firmware, MAC and game_id from HELLO.                                    |

### 5.2 RPC

Do the procedure that follows for each RPC request:

1. Check the payload length for the type. If it is bad, reply ret -1, errno EINVAL (22).
2. Find the PSP fd in the socket table. If it is not there, reply ret -1, errno EBADF (9).
3. Translate the arguments to host values (C4).
4. Try the host call once (non-blocking).
5. If the call completes, translate the result. Send the reply.
6. If the call gives EAGAIN and the PSP socket is blocking, park the operation (section 6.3).
7. If the call gives EAGAIN and the PSP socket is non-blocking, reply ret -1, errno EAGAIN (11).

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| HOST-22 | C must not let a parked operation stop other requests.                                          |
| HOST-23 | C must do each non-blocking request in order of arrival.                                         |
| HOST-24 | C must reply to an unknown type with flag ERROR, ret -1, errno EOPNOTSUPP (95).                  |

## 6. Part C3: Socket table

Use the PPSSPP `SocketManager` and `InetSocket` as the model.

### 6.1 Entry fields

| Field          | Description                                                                 |
|----------------|-----------------------------------------------------------------------------|
| host           | Host socket handle.                                                         |
| domain, type, protocol | PSP values from SOCKET.                                             |
| nbio           | PSP non-blocking mode (SO_NBIO, SOCK_NONBLOCK). Default 0.                   |
| rcvtimeo, sndtimeo | PSP timeouts in microseconds. 0 = no timeout.                           |
| rcvlowat, sndlowat | PSP low-water marks (defaults 1 and 2048, as in PPSSPP).                 |
| so_options     | PSP SOL_SOCKET option bits that the host cannot set (as in PPSSPP).         |
| parked         | List of parked operations (section 6.3).                                    |
| tcp_closed     | The TCP control block is gone (as `InetSocket::tcpClosed` in PPSSPP).       |

### 6.2 Fd allocation

| ID      | Requirement                                                                                         |
|---------|-----------------------------------------------------------------------------------------------------|
| HOST-30 | C must give fd numbers from 1 to 255, round-robin, as `SocketManager::FindFreeSlot` in PPSSPP.      |
| HOST-31 | If no fd is free, SOCKET must return -1 with errno EMFILE (24).                                     |
| HOST-32 | ACCEPT must give a new fd to the accepted host socket.                                              |

### 6.3 Parked operations

A parked operation is a blocking call that waits for its host socket.

| Field     | Description                                                              |
|-----------|--------------------------------------------------------------------------|
| seq       | Seq of the request.                                                      |
| type      | Message type.                                                            |
| request   | Copy of the request payload.                                             |
| deadline  | Time limit. From SO_RCVTIMEO, SO_SNDTIMEO, or the POLL/SELECT timeout.   |
| wants     | POLLIN or POLLOUT (or a fd list for POLL and SELECT).                    |

| ID      | Requirement                                                                                         |
|---------|-----------------------------------------------------------------------------------------------------|
| HOST-40 | When a parked socket becomes ready, C must try the call again. Use FIFO order for each direction.  |
| HOST-41 | When a deadline expires, C must reply ret -1 with errno EAGAIN (11). For POLL/SELECT, reply ret 0. |
| HOST-42 | ABORT must do shutdown(SHUT_RDWR) on the host socket, as PPSSPP does. Then it must complete all parked operations of the fd with ret -1 and errno EINTR (4). See Q-06. |
| HOST-43 | CLOSE must complete all parked operations of the fd with ret -1 and errno EBADF (9).               |
| HOST-44 | CANCEL must remove the parked operation with no reply (WIRE-60).                                   |
| HOST-45 | A parked CONNECT completes when the socket is writable. Read SO_ERROR for the result.              |
| HOST-46 | A blocking stream send must send all its bytes before the reply, or fail.                           |

## 7. Part C6: Resolver and DNS overrides

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| HOST-50 | C must read PPSSPP `infra-dns.json` if `--infra-dns <file>` is given. Use the entry for game_id.     |
| HOST-51 | C must read a hosts file if `--hosts <file>` is given. A hosts entry has priority over infra-dns.   |
| HOST-52 | If an infra-dns entry gives a DNS server, C must send the query to that server (UDP port 53).        |

Note on HOST-52: `--dns <addr>` also gives the server. Then each RES_NTOA that the hosts file does not
answer is one DNS A query to it (UDP, `--dns-port`, default 53), with the RES_NTOA timeout and retries.
An address literal is not queried. RES_ATON still uses the resolver of the host. Done 2026-11-28 (4 tests in
`test_wire.ResolverDns`; the PSRewired server 67.222.156.250 answers).
| HOST-53 | C must apply the overrides to the resolver only. C must not change addresses in CONNECT or SENDTO.  |
| HOST-54 | C must use the RES_NTOA timeout and retries. The total wait must not be more than timeout x retries. |
| HOST-55 | Error codes must agree with PPSSPP `sceNetResolver.cpp` (for example NO_RECORD 0x80410411).          |

Note: Many games resolve a name with sceNetInet UDP sockets to port 53 and do
not use sceNetResolver. C does not change these queries in version 1. See Q-10.

## 8. Part C7: Command line

| Option                | Default         | Description                                                  |
|-----------------------|-----------------|--------------------------------------------------------------|
| `--link <spec>`       | `usb`           | `usb`, `tcp:<host>:<port>` (DEV-08), `tcp-listen:<port>` (TEST-01). |
| `--pid <hex>`         | psp-nou PID     | USB PID to find (Q-01).                                      |
| `--device <bus:addr>` | first found     | Select one PSP.                                              |
| `--ip <a.b.c.d>`      | host primary IP | IP address that the PSP reports (DEC-10).                    |
| `--ssid <text>`       | `psp-nou`       | Fake SSID.                                                   |
| `--dns <a.b.c.d>`     | host DNS        | DNS address that the PSP reports.                            |
| `--infra-dns <file>`  | none            | PPSSPP infra-dns.json.                                       |
| `--hosts <file>`      | none            | Extra name-to-address table.                                 |
| `--bind <a.b.c.d>`    | any             | Host address for all outgoing sockets.                       |
| `--log <level>`       | info            | error, warn, info, debug, trace (trace logs each message).   |
| `--ctl-port <n>`      | off             | Control port on 127.0.0.1 for the restart commands (HOST-70). |

### 8.1 Control port

The control port takes one command on each line. It gives one line for each command.

| Command           | Reply                                                                     |
|-------------------|---------------------------------------------------------------------------|
| `status`          | `ok session=<0 or 1> id=<session_id hex> ctl=<ops>`. ops: comma list, or `none`. |
| `exit-vsh`        | `ok` when the PSP accepts. Else `error <text>`.                           |
| `loadexec <path>` | Same.                                                                     |
| `cold-reset`      | Same.                                                                     |

| ID      | Requirement                                                                                      |
|---------|--------------------------------------------------------------------------------------------------|
| HOST-70 | The control port must listen on 127.0.0.1 only (WIRE-96).                                        |
| HOST-71 | A CTL command must fail with `error` if there is no session, or if HELLO did not show the op (WIRE-92). |
| HOST-72 | If the PSP does not reply to CTL in 3 s, the command must fail with `error timeout`.             |

## 9. Address rules

See DEC-10 and XLAT-20. In short:

- BIND to the PSP IP or to 0.0.0.0 binds the host socket to `--bind` or to any.
- GETSOCKNAME of a socket bound to any gives the PSP IP.
- Broadcast to 255.255.255.255 is sent as broadcast on the host (SO_BROADCAST required).
