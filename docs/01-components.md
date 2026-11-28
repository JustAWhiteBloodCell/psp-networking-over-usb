# DOC-01: Component register

Update this register when the status of a component changes.

## 1. Status values

| Status     | Meaning                                                    |
|------------|------------------------------------------------------------|
| DESIGN     | The design document exists. No code exists.                |
| PROTOTYPE  | Code exists. Some requirements are not done.               |
| TESTED     | All requirements are done. The tests in DOC-60 pass.       |
| RELEASED   | A release contains the component.                          |

## 2. Components

| ID  | Name             | Runs on       | Language       | Design doc | Status | Depends on        | Tests                     |
|-----|------------------|---------------|----------------|------------|--------|-------------------|---------------------------|
| P   | Wire protocol    | Shared        | C header       | DOC-10     | PROTOTYPE | none              | TEST-22 to TEST-31        |
| X   | Translation      | Host (in C)   | C++ (PPSSPP)   | DOC-50     | PROTOTYPE | PPSSPP files      | TEST-20, TEST-30, TEST-60 |
| C   | psp-nou-host     | Host          | C++17, libusb  | DOC-40     | PROTOTYPE | P, X              | TEST-21 to TEST-31        |
| B   | usbnet.prx (B-u), usbnet_link.prx (B-k) | PSP user, kernel | C, PSPSDK | DOC-30 | PROTOTYPE | P                 | TEST-42 to TEST-47        |
| A   | usbnet_shim.prx  | PSP kernel    | C, PSPSDK, CFW SDK | DOC-20 | PROTOTYPE | B                 | TEST-40, TEST-41          |
| T   | Wire client lib  | Host          | Python 3       | DOC-60     | PROTOTYPE | P                 | (is a test tool)          |
| H   | pnou-harness     | Host          | Python 3       | DOC-65     | PROTOTYPE | T, R, PSPLINK     | CAP-18                    |
| R   | pnou-peer        | Host          | Python 3       | DOC-60 4   | PROTOTYPE | none              | (is a test tool)          |
| L   | pnoutest library and test modules | PSP user | C, PSPSDK | DOC-60 5 | PROTOTYPE | B              | (is a test tool)          |
| G   | pnou_agent.prx   | PSP kernel    | C, PSPSDK      | DOC-66     | PROTOTYPE | P                 | AGT tests (L2s, L3)       |
| G1  | PNOURUN EBOOT    | PSP user      | C, PSPSDK      | DOC-66 7   | PROTOTYPE | G                 | DOC-66 section 11 (L3)    |
| D   | pnou-agentd      | Host          | C++17, libusb  | DOC-66     | PROTOTYPE | P                 | AGT tests (L2s)           |
| K   | pnou_cp.prx      | PSP user      | C, PSPSDK      | DOC-65 7   | DESIGN | PSPLINK           | (is a test tool)          |

## 3. Sub-parts

| ID  | Parent | Name                | Doc section       | Status |
|-----|--------|---------------------|-------------------|--------|
| B1  | B      | USB driver          | DOC-30 section 3  | PROTOTYPE |
| B2  | B      | RPC client          | DOC-30 section 4  | PROTOTYPE |
| B3  | B      | API exports         | DOC-30 section 5  | PROTOTYPE |
| B4  | B      | Local state         | DOC-30 section 6  | PROTOTYPE |
| C1  | C      | USB link            | DOC-40 section 4  | PROTOTYPE |
| C2  | C      | Dispatcher          | DOC-40 section 5  | PROTOTYPE |
| C3  | C      | Socket table        | DOC-40 section 6  | PROTOTYPE |
| C4  | C      | Translation         | DOC-50            | PROTOTYPE |
| C5  | C      | Event loop          | DOC-40 section 3  | PROTOTYPE |
| C6  | C      | Resolver pool       | DOC-40 section 7  | PROTOTYPE |
| C7  | C      | Config and log      | DOC-40 section 8  | PROTOTYPE |
| B1n | B1     | NATIVE backend      | DOC-30 section 3  | PROTOTYPE |
| B1p | B1     | PSPLINK backend     | DOC-65 section 3  | PROTOTYPE |
| B1a | B1     | AGENT backend       | DOC-66 section 8  | PROTOTYPE |

## 4. Implementation status

Last update: 2026-11-26. Build order steps 1 to 4 are done (section 5).

| Item | Status | Evidence or gap |
|------|--------|-----------------|
| `proto/pnou_proto.h` | Done | Size checks compile in C++ (static_assert). Not compiled with psp-gcc yet. |
| PPSSPP translation files | Done | `host/third_party/ppsspp/` is a copy with no change. `SOURCE_COMMIT` gives the PPSSPP commit. |
| C1 TCP links (`tcp:`, `tcp-listen:`) | Done | DEV-08, TEST-01. |
| C1 USB link (libusb) | Done, dummy_hcd only | `host/src/link_usb.cpp`. libusb in its own thread, one eventfd to the main loop. L2u (`tests/usb`, 13 tests) against a fake PSP on dummy_hcd: sizes and ZLPs to 64 KiB, order, detach, re-attach, bridge restart, host PING. Clean with ASan and TSan. Not run with a PSP. |
| C2 to C5 socket calls | Done | SOCKET, BIND, LISTEN, ACCEPT, CONNECT, SENDTO, RECVFROM, SET/GETSOCKOPT, GETNAME, SHUTDOWN, CLOSE, ABORT, POLL, SELECT, INET_TERM. |
| SENDMSG, RECVMSG, CBSTAT | Not done | The host replies EOPNOTSUPP. XLAT-30 to XLAT-32 and Q-08 are open. |
| C6 resolver | Partly done | NTOA, ATON, hosts file (HOST-51), timeout (HOST-54), DNS server from `--dns` (HOST-52). Not done: infra-dns.json (HOST-50). |
| C7 options | Partly done | `--link`, `--pid`, `--device`, `--ip`, `--dns`, `--ssid`, `--hosts`, `--max-payload`, `--log`, `--ctl-port`. Not done: `--bind`, `--infra-dns`. |
| HOST-13 host PING | Done | In the USB link. |
| HOST-20 IP_CHANGED | Not done | |
| macOS and Windows (HOST-02) | Not done | The shim `SocketCompat.h` stops the Windows build with an error. |
| L1 unit tests | Done | 10 tests: `build/host/pnou_unit_tests`. |
| L2 wire suites | Done | 49 tests: `tests/wire/test_wire.py`. They pass 3 times in sequence with ASan and UBSan, with no sanitizer report. |
| R pnou-peer | Partly done | tcp-echo, tcp-source, tcp-sink, tcp-rst, tcp-slow, udp-echo. Not done: tcp-connect-back, udp-bcast, http, dns, control. |

### 4.1 PSP side (2026-11-26)

No part has run on a PSP yet (RISK-15). All parts build with psp-gcc with no warning (-Werror).

| Item | Status | Evidence or gap |
|------|--------|-----------------|
| B-k `psp/link` | Built, simulated | 11 KiB. RPC slots, HELLO and PING, framer, CREDIT. L2s with ASan and UBSan. |
| B-k PSPLINK backend | Built | usbhostfs channel 5. Functions found at run time (DEV-04). Not run on a PSP. |
| B-k NATIVE backend | Run on a PSP | `backend_native.c`: sceUsbbd driver after usbhostfs, 16 KiB max_payload (RISK-03). 2026-11-27: cap_pure, cap_tcp, cap_apctl in NATIVE mode through the agent (AGT-60), output equal to the golden files. No long runs yet (RISK-15). |
| CTL restart commands (DOC-10 10) | Done, simulation only | B-k `ctl.c` (EXIT_VSH, LOADEXEC, COLD_RESET; one define each, `make CTL=0` removes all), bridge `--ctl-port`, `tools/pnou_ctl.py`, `pnou-harness reset --ctl`. Not run on a PSP. |
| B-u `psp/usbnet` | Built, simulated | 23 KiB, no libc (DEC-21). 60 of 76 NIDs implemented. `tools/check_nids.py`: 53 NIDs the same as PSPSDK, 0 different. |
| B-u gaps | Not done | Sendmsg, Recvmsg (EOPNOTSUPP), Tcpcbstat, Udpcbstat, apctl scan and BSS calls (UNSUP stubs), UNET-23 cancel on thread delete. |
| A `psp/shim` | Run on a PSP | WLAN state, load redirection (DEC-20), netconf, CheckNetParam. Hooks with the CFW (ARK-4) or its own (PRO, DEC-25; `hook.c` tested on the host). 2026-11-28, 6.60 PRO, loaded by hand (`--shim`): cap_tcp and cap_apctl load the network with sceUtilityLoadNetModule and give the golden output (Q-02, Q-19). Not run as a game plugin yet. A does not unload (modstun 0x80020136); the harness resets. GetNetParam is not done. |
| L `psp/tests` | Built, simulated | cap_pure, cap_apctl, cap_tcp. Other capabilities: not done. |
| H `tools/harness` | Built | run, watch, reset, gen-expected, `--shim`, `--dry-run`. Not run with a PSP. |
| K `pnou_cp.prx` and the native loop | Not done | Needs the NATIVE backend. |

## 5. Recommended build order

1. P: write `pnou_proto.h` (structs and constants from DOC-10). Share it with B and C.
2. X and C3: copy the PPSSPP files. Write TEST-20 and TEST-21.
3. C with the TCP links (TEST-01, DEV-08). Write T and R.
4. Make the L2 suites pass (TEST-22 to TEST-31).
5. H with the PSPLINK loop (DOC-65 section 4). Use a "hello" test module first.
6. B1p: send HELLO and PING to C through PSPLINK channel 5 (CAP-01).
7. L: the pnoutest library. Run each test module on the `ppsspp` target first.
8. B2 and B3 for sceNetInet. Load B by hand with `ldstart` (no A yet).
9. B4 apctl and resolver.
10. A. Then CAP-02, CAP-03, CAP-04 and CAP-18.
11. `gen-expected` on `psp-wlan`. Then the differential runs on `psp-nou`.
12. B1n and C1 libusb. K and the native loop (CAP-19, CAP-20).
13. L5 game tests.

Note: Steps 5 to 11 need no native USB code. PSPLINK carries the link.

## 6. Repository layout

```
psp-nou/
  docs/              this design
  proto/             pnou_proto.h (component P)
  host/              component C
    third_party/ppsspp/   NetInetConstants.h, NetInetConstants.cpp (copied, GPL)
    tests/           L1 tests
  psp/
    include/         usbnet_link.h (the B-k API)
    link/            component B-k (usbnet_link.prx)
    usbnet/          component B-u (usbnet.prx); exports.exp is made by tools/gen_exports.py (DEC-11)
    shim/            component A (usbnet_shim.prx) and stub/ (usbnet_stub.prx, DEC-20)
    tests/           L3 test modules (component L): common/ and one cap_* folder each
  tests/
    wire/            L2 and L2s suites (component T)
    sim/             host simulation of the PSP code (L2s, DEC-22)
    expected/        expected files from psp-wlan (TEST-06)
  tools/
    harness/         pnou-harness (component H)
    peer/            pnou-peer (component R)
    pnou_cp/         pnou_cp.prx (component K)
    gen_exports.py   makes psp/usbnet/exports.exp and gen_unimpl.c from PPSSPP
    check_nids.py    compares the PSPSDK stub NIDs with the B-u exports
  build/             build output, served as host0:/ (DOC-65)
```
