# DOC-70: Decisions, risks and open questions

## 1. Decision log

| ID     | Decision                                                      | Reason                                                                                  | Rejected alternative                                                                  |
|--------|---------------------------------------------------------------|-----------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------|
| DEC-01 | Proxy at the socket API.                                      | No TCP/IP stack on the PSP. No root, TAP or NAT on the host (SYS-04).                   | Ethernet frames over USB to a fake WLAN driver. It needs the undocumented sceNetIfhandle and sceWlanDrv internals, plus TAP or slirp on the host. |
| DEC-02 | Replace pspnet, pspnet_inet, pspnet_apctl, pspnet_resolver by load redirection. | No firmware network code runs. Thus, no firmware code touches the WLAN driver. | Load the firmware modules and patch their exports. More patches. Firmware code can still try the radio. |
| DEC-03 | The host keeps all socket state.                              | One place for logic. The PSP module is small (SYS-07). Host code is easy to debug.     | State on the PSP. Two copies of the state can disagree.                               |
| DEC-04 | PSP values on the wire. The host translates.                  | PPSSPP translation code runs on the host. Only a small shim header is necessary (HOST-04).| Host values on the wire. The PSP must translate. The translation code must be ported to the PSP. |
| DEC-05 | The host does all blocking and timeouts.                      | The PSP has one wait primitive with no timeout. The host has real poll().              | The PSP polls in a loop. More USB traffic. More latency.                              |
| DEC-06 | Keep firmware sceHttp, sceSsl and sceParseUri.                | They call sceNetInet. They operate on our sceNetInet with no change.                    | Proxy HTTP to the host. Much more API surface.                                        |
| DEC-07 | Replace the netconf dialog with a dialog that ends at once.   | No profile setup. No UI code.                                                           | Make a fake network profile in the registry. Changes system settings.                 |
| DEC-08 | Pure functions are local on the PSP.                          | No USB round trip for inet_aton, EtherNtostr and similar.                               | Send all calls to the host.                                                           |
| DEC-09 | Use PSPLINK usbhostfs as the model for the USB code.          | Known working USB bus driver on PSP and libusb code on the host.                        | New USB driver from the start.                                                        |
| DEC-10 | PSP IP = host primary IPv4 address.                           | bind() and getsockname() need almost no rewrite. Peers see a correct address.           | Private fake subnet (for example 10.80.0.2). Every address in every call needs a rewrite. |
| DEC-11 | NID tables from the PPSSPP HLE tables.                        | The tables are complete and tested with games.                                          | Extract NIDs from firmware files again.                                               |
| DEC-12 | Component C is GPL version 2 or later.                        | C contains PPSSPP code (HOST-04).                                                       | Write new translation code under another license. More work, more faults.             |
| DEC-13 | Two PSP modules (A and B).                                    | A is small and always loaded. B loads only for network games (DOC-00 section 6.1).      | One module. See Q-04.                                                                 |
| DEC-14 | Apctl is local on the PSP.                                    | All apctl data comes in the HELLO reply. No apctl messages are necessary.               | Apctl RPC messages to the host.                                                       |
| DEC-15 | Use PSPLINK for the daily dev loop. B1 has a PSPLINK backend. | PSPLINK already gives file access, module load and unload, reset, crash reports and gdb. The link stays up when B reloads. | A new dev agent in the psp-nou USB driver. Much new code. The link stops when B reloads. |
| DEC-16 | The PSP loads modules from `host0:/` directly.                | No file transfer step in the loop.                                                      | Copy each build to the memory stick.                                                  |
| DEC-17 | Expected results come from the real firmware on real WLAN.    | The real PSP is the only correct oracle. The same test modules run on all targets.      | Expected results written by hand from documents or from PPSSPP.                       |
| DEC-18 | Use the pspautotests output method in test modules.           | `gentest.py` and PPSSPPHeadless can run the modules with no change.                     | A new output method.                                                                  |
| DEC-19 | Split B into a user module (B-u, the libraries) and a kernel module (B-k, the link). | The firmware network modules are user modules: apctl handlers must run on a user thread. Only one call (pnouLinkRpc) crosses into the kernel, so the pointer checks are in one place. Big buffers stay out of kernel memory. | One kernel module. It cannot call user handlers from a user thread without code in user memory. |
| DEC-20 | The second and later redirected loads get an empty module (usbnet_stub.prx). | The utility module can load, start, stop and unload four modules. A needs no start, stop or unload hooks. | Return the B-u UID for each load, and count starts and stops with three more hooks. |
| DEC-21 | B-u links no C library. `mini.c` has the few functions it needs. | newlib and the PSPSDK glue made B-u 169 KiB. Without them it is 23 KiB. Games need their user memory. | newlib. |
| DEC-22 | Compile the PSP code also for the host (L2s, tests/sim).      | Most faults in B-k and B-u are found with no PSP, and with sanitizers.                  | Test the PSP code only on the PSP.                                                    |
| DEC-23 | Restart commands (CTL) in B-k, each one in or out of the build by a define (DOC-10 section 10). | NATIVE mode has no `pspsh reset`. Three operations are sufficient: XMB, start an EBOOT, full reboot. A release build has none. | A run-time switch in `psp-nou.ini`. The code stays in the module, and a wrong ini enables it. |
| DEC-24 | Test C1 with a fake PSP: a FunctionFS gadget on dummy_hcd, relayed to TCP (L2u). Detach is the host device with authorized=0. | The USB host side (libusb, usbfs, ZLPs, detach) is tested with no PSP. The PSP side of the tests is the wire client or L2s. | Wait for the PSP. Or a USB/IP device: no host controller driver, so no real detach. UDC unbind as detach: FunctionFS does not bind again. |

## 2. Risks

| ID      | Risk                                                                                       | Effect                                     | Mitigation                                                                |
|---------|--------------------------------------------------------------------------------------------|--------------------------------------------|---------------------------------------------------------------------------|
| RISK-01 | The USB bus driver API (sceUsbbd*) has differences between firmware versions.              | B1 does not start on some firmware.        | Use the usbhostfs code. It runs on 6.60 and 6.61. Test on each target.    |
| RISK-02 | The USB port is exclusive. Mass storage, camera, GPS and usbhostfs cannot run at the same time. | A game that uses USB accessories fails. | Document the limit. A can disable itself for games in a block list.      |
| RISK-03 | Kernel memory is low. 2 x 64 KiB DMA buffers can fail to allocate.                         | B does not start.                          | Done: B1n uses 16 KiB (PNOU_NATIVE_PAYLOAD). If that also fails, put the buffers in user memory. |
| RISK-04 | The PSP IP is the host LAN address. Games that give their IP to a server get a LAN address.| Peer-to-peer games fail behind NAT.        | Same limit as PPSSPP. `--ip` option. UPnP on the host later.              |
| RISK-05 | A game reads WLAN state through a function that A does not hook.                           | The game says "WLAN off".                  | Log unknown sceWlan* calls. Add hooks when found.                         |
| RISK-06 | Firmware sceSsl supports only old TLS.                                                     | HTTPS to modern servers fails.             | Out of scope for version 1. A later host mode can end TLS on the host.    |
| RISK-07 | Ad hoc modules import sceNetIfhandle from pspnet.prx. B does not export it.               | A game that uses ad hoc and infrastructure cannot load ad hoc. | Do not redirect pspnet.prx if an ad hoc module loads. Or B exports sceNetIfhandle stubs (Q-07). |
| RISK-08 | The PSP sleeps or the USB cable is removed during a call.                                  | Waiting threads hang.                      | WIRE-62 completes all waits. Q-09.                                       |
| RISK-10 | PSPLINK async channels carry 504 payload bytes in each USB packet, through a 4 KiB buffer. | PSPLINK mode is slow. Speed results are not correct in this mode. | Use PSPLINK mode for function tests only. Use NATIVE mode for CAP-20. |
| RISK-11 | A kernel fault in A or B stops the PSP. PSPLINK can also stop.                             | The loop needs a power cycle.              | DEV-11, DEV-12. Test new code first on `ppsspp` where possible.          |
| RISK-12 | The `psp-wlan` target needs an access point and a network profile on the PSP. The PSP-1000 WLAN is 802.11b only, with WEP or WPA/WPA2-PSK (no WPA3). Many new routers turn off 802.11b. | No expected files without WLAN. | Use one old access point (or a host hotspot with 802.11b and WPA2-PSK) for the tests only. Record its settings. Host hotspot: `tools/psp-wlan-ap/psp-ap.sh` (hostapd, hw_mode=b, ch 6, WPA+WPA2 mixed with TKIP, PMF off; the PSP lists WPA2-only networks as Unsupported; NetworkManager hotspots cannot force 802.11b). |
| RISK-13 | The firmware pspnet.prx exports about 104 sceNet functions (BPF, interface config). The PPSSPP table and B-u have 8. | A game that imports one of the others gets an unresolved import (0x8002013A). | `tools/check_nids.py` lists them. Add stubs when a game needs one. |
| RISK-14 | A restores the first 4 words of each hooked function at module stop (DEV-20). If another plugin hooked the same function after A, its hook is lost. | That plugin stops working until the next boot. | Unload A only in the dev loop. |
| RISK-15 | The B-k and B-u code has run only in the host simulation (L2s). | Faults in USB, PSPLINK, kernel calls and module loading are not found yet. | L3 on the PSP (DOC-65). |
| RISK-09 | USB latency (about 0.25 ms to 1 ms for each round trip) is higher than real WLAN calls.    | Games that do many small calls are slow.   | Measure (TEST-47). Batch calls later if necessary.                        |

## 3. Open questions

| ID   | Question                                                                                                        | Owner | Needed for |
|------|-----------------------------------------------------------------------------------------------------------------|-------|------------|
| Q-01 | Which USB PID must psp-nou use? It must not be 0x01C9 (usbhostfs). Find a PID that no Sony device uses.        | -     | WIRE-03    |
| Q-02 | Which hook point works on ARK-4 and on PRO/ME for module load redirection? Is a CFW load handler available?     | -     | DOC-20 3.2 |
| Q-03 | Is `sceKernelRegisterThreadEventHandler` available to a kernel module on 6.60/6.61 to see thread deletion?      | -     | UNET-23    |
| Q-04 | Is one module (A and B together) simpler? Then the USB driver loads for every game.                            | -     | DEC-13     |
| Q-05 | Verify on a real PSP: sceNetInetInit twice (0x80410102?), max resolver contexts (32?), netconf result on apctl timeout (SCE_NET_APCTL_ERROR_TIMEOUT 0x80410A0B?). | - | UNET-30, SHIM-30 |
| Q-06 | What do sceNetInetSocketAbort and sceNetInetClose do to a blocked call on a real PSP (errno EINTR or EBADF)? PPSSPP uses shutdown(). | - | HOST-42, HOST-43 |
| Q-07 | Must psp-nou support ad hoc in a later version? The host could connect to a PPSSPP ad hoc server.              | -     | RISK-07    |
| Q-08 | What is the record layout of sceNetInetGetTcpcbstat and GetUdpcbstat? PPSSPP does not implement them.         | -     | CBSTAT     |
| Q-09 | What must occur when the PSP goes to sleep? Proposal: B sends BYE, apctl goes to DISCONNECTED, B sends HELLO after resume. | - | RISK-08 |
| Q-10 | Must the host also apply DNS overrides to raw UDP port 53 packets from games?                                   | -     | HOST-53    |
| Q-12 | Does the PSP kernel refuse to unload a module whose libraries another module imports? Or does it unload it and leave bad imports? | - | DEV-10 |
| Q-13 | Which pspsh command gives the free kernel memory (for DEV-25)? If none, add a function to the test module. | - | DEV-25 |
| Q-14 | Does ARK-4 `plugins.txt` permit a plugin for one homebrew EBOOT only (PNOUTEST)? | - | DEV-43 |
| Q-15 | Can PSPLINK start in the game mode that the network utility modules need? Do `sceUtilityLoadNetModule` calls work under PSPLINK? | - | DOC-65 4.2 |
| Q-16 | On a PSP Go, do PSPLINK, usbhostfs and the CFW plugin load work from `ef0:` with the Go USB cable? | - | DOC-65, DOC-20 5 |
| Q-17 | What do sceNetResolverPollAsync and sceNetResolverWaitAsync return on a real PSP? PPSSPP does not implement them. B-u returns 1 while running from PollAsync. | - | DOC-30 5.2 |
| Q-18 | On a real PSP, does a second sceNetApctlConnect during a connect return 0x80410A04? Does Disconnect send DISCONNECT_REQUEST with the old state twice (PPSSPP)? | - | CAP-05 |
| Q-19 | Does sceKernelLoadModule (kernel) from A's hook load usbnet.prx (a user module) into the user partition, as the utility module does for the firmware files? | - | DOC-20 3 |
| Q-11 | What throughput can the PSP USB bus driver give? usbhostfs gives about 5 to 8 MiB/s (to be measured).          | -     | TEST-47    |
