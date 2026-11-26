# DOC-00: System overview

## 1. Purpose

psp-nou gives a PSP network access through the USB cable. The PSP does not use
its WLAN radio. A host computer opens the real sockets for the PSP.

Games and homebrew use the usual Sony network API (sceNetInet, sceNetApctl,
sceNetResolver). They do not know that the network is USB.

## 2. Goals

| ID     | Requirement                                                                                  |
|--------|----------------------------------------------------------------------------------------------|
| SYS-01 | An unmodified game that uses infrastructure mode must connect through USB.                  |
| SYS-02 | The PSP must not power on the WLAN radio for psp-nou.                                         |
| SYS-03 | The PSP must operate with the WLAN switch in the OFF position.                                |
| SYS-04 | The host bridge must run as a normal user. It must not need root, TAP or a kernel driver.    |
| SYS-05 | The host bridge must run on Linux. It must also compile for macOS and Windows (libusb).       |
| SYS-06 | All translation of PSP values to host values must occur on the host.                         |
| SYS-07 | The PSP modules must be small. They must only marshal calls and wait for replies.            |
| SYS-08 | sceHttp, sceSsl and sceParseUri from the firmware must operate without changes.              |
| SYS-09 | A loss of the USB link must not crash the PSP. Socket calls must return an error.            |

## 3. Non-goals

- Ad hoc mode (sceNetAdhoc, sceNetAdhocMatching, PDP, PTP). See Q-07.
- The XMB network functions (browser, PSN store, system update).
- Modern TLS. The firmware sceSsl stays old. See RISK-06.
- IPv6. The PSP API is IPv4 only.

## 4. Architecture

psp-nou is a socket-level proxy. It is not a packet-level proxy. The PSP sends
socket calls to the host. The host does the calls on real host sockets.

```
 PSP                                                     Host computer
 +---------------------------------------------+         +-------------------------------+
 | Game / homebrew (user mode)                 |         | C: psp-nou-host (user mode)   |
 |   sceNetInet* sceNetApctl* sceNetResolver*  |         |                               |
 |   sceHttp* sceSsl* (firmware, unchanged) ---+-+       |   USB link (libusb, bulk)     |
 +---------------------------------------------+ |       |        |                      |
 | B: usbnet.prx (kernel)                      |<+       |   Dispatcher                  |
 |   exports sceNet, sceNetInet, sceNetApctl,  |         |        |                      |
 |   sceNetResolver (same NIDs as firmware)    |         |   Socket table (fd 1..255)    |
 |   RPC client --- USB bus driver ------------+--USB----+   Translation (PPSSPP code)   |
 +---------------------------------------------+         |   Event loop (poll)           |
 | A: usbnet_shim.prx (kernel, CFW plugin)     |         |        |                      |
 |   WLAN switch/power = ON                    |         |   Host sockets, getaddrinfo   |
 |   redirects pspnet*.prx loads to B          |         +--------+----------------------+
 |   fake netconf dialog                       |                  |
 +---------------------------------------------+               Internet / LAN
```

### 4.1 Data flow for one call

1. The game calls `sceNetInetRecv(fd, buf, len, flags)`.
2. The call goes to Component B, because B exports the sceNetInet library.
3. B sends a `RECV` request message through USB. The message has PSP values.
4. B puts the calling thread in a wait state.
5. The host bridge receives the request.
6. The host bridge translates the values and does `recv()` on the host socket.
7. If the call must block, the host keeps the request until data arrives.
8. The host bridge sends a reply message with the data and a PSP errno.
9. B copies the data to `buf`, sets the thread errno, and releases the thread.

## 5. Simplifiers

These decisions make the system smaller. Each one has a decision record in
[DOC-70](70-open-items.md).

| ID     | Simplifier                                                                                          | Effect                                                     |
|--------|-----------------------------------------------------------------------------------------------------|------------------------------------------------------------|
| DEC-01 | Proxy at the socket API, not at Ethernet frames.                                                    | No TCP/IP stack on the PSP. No TAP, NAT or slirp on host.   |
| DEC-02 | Replace the full firmware network stack (pspnet*.prx) by load redirection.                          | No firmware network code runs. No WLAN driver contact.      |
| DEC-03 | The host keeps all socket state. B is a stateless stub.                                             | One place for logic. B has almost no state.                 |
| DEC-04 | Use PSP values on the wire. The host translates.                                                    | Reuse PPSSPP `NetInetConstants.cpp` with a small shim header.|
| DEC-05 | The host does all blocking, timeouts and non-blocking mode.                                         | B has one wait primitive: "wait for reply".                 |
| DEC-06 | Keep firmware sceHttp, sceSsl, sceParseUri. They call our sceNetInet.                               | No HTTP or SSL work.                                        |
| DEC-07 | Replace the netconf dialog with a dialog that ends at once with success.                            | No network profile and no dialog UI.                        |
| DEC-08 | Do pure functions (inet_aton, ntop, EtherNtostr) on the PSP without USB.                            | Fewer messages. Fewer host functions.                       |
| DEC-09 | Copy the USB bus driver pattern from PSPLINK usbhostfs.                                             | Known working USB code on PSP and on host.                  |
| DEC-10 | Make the PSP IP address equal to the host primary IPv4 address.                                     | bind() and getsockname() need no address rewrite.           |
| DEC-11 | Take the NID tables from the PPSSPP HLE function tables.                                            | No new reverse engineering of exports.                      |

## 6. Components

| ID | Name            | Location      | Document                          |
|----|-----------------|---------------|-----------------------------------|
| A  | usbnet_shim.prx | PSP, kernel   | [DOC-20](20-psp-wlan-shim.md)     |
| B  | usbnet.prx (B-u), usbnet_link.prx (B-k) | PSP, user and kernel (DEC-19) | [DOC-30](30-psp-usbnet.md) |
| C  | psp-nou-host    | Host, user    | [DOC-40](40-host-bridge.md)       |
| P  | Wire protocol   | A shared spec | [DOC-10](10-wire-protocol.md)     |
| X  | Translation     | In C          | [DOC-50](50-translation-rules.md) |

The component status is in [DOC-01](01-components.md).

### 6.1 Why two PSP modules

Component A is a CFW plugin. It loads at game start and stays small. It always
runs. Component B contains the USB driver and the API. A loads B only when the
game loads the network modules. Thus, a game without network does not get B.
It also does not get the USB driver. See Q-04 for a single-module option.

## 7. Prerequisites

- A PSP with custom firmware that loads kernel plugins (for example ARK-4 or PRO).
- A USB cable (mini-USB for PSP-1000/2000/3000, the Go cable for PSP Go).
- Storage for the CFW, PSPLINK and the installed modules. One of these:
  - PSP-1000/2000/3000: a Memory Stick PRO Duo, or a microSD-to-PRO Duo adapter with a microSD card.
  - PSP Go: the internal storage (`ef0:`). No memory stick is necessary.
- The daily dev loop (DOC-65 section 4) reads all psp-nou files from the host.
  It writes nothing to the PSP storage.
- A host with libusb-1.0. On Windows, the WinUSB driver must be bound with Zadig.

## 8. Limits

- The PSP reports the host IP address as its own IP address. Peers see the
  host IP address. NAT behavior is the same as for PPSSPP (RISK-04).
- USB mass storage mode, USB camera, USB GPS and PSPLINK usbhostfs cannot
  use the USB port at the same time as psp-nou (RISK-02).
- Games that check the WLAN hardware directly (not through the API) can fail.
