# DOC-60: Test plan and capability suites

## 1. Test levels

| Level | Name               | Needs a PSP | Tool                                  | Purpose                                         |
|-------|--------------------|-------------|---------------------------------------|-------------------------------------------------|
| L1    | Host unit tests    | No          | C++ test binary (`host/tests`)        | Translation, fd allocation, parked operations.  |
| L2    | Wire tests         | No          | Python wire client + `pnou-peer`      | Component C through the TCP link.               |
| L2s   | Host simulation    | No          | `tests/sim` + `tests/wire/test_sim.py`| B-k, B-u and the L3 test modules, compiled for the host, with C. |
| L2u   | USB link           | No (sudo)   | `tests/usb` + `tools/usbgadget`       | C with `--link usb` against a fake PSP on dummy_hcd. The PSP side is the wire client or L2s. |
| L3    | PSP tests          | Yes         | `pnou-harness run` (DOC-65)           | A and B on a real PSP. One module per capability.|
| L4    | Conformance        | Yes         | pspautotests `tests/net/inet` through `pnou-harness` | Firmware behavior compared with psp-nou. |
| L5    | Game tests         | Yes         | Operator with a check list            | Real games and homebrew.                        |

Make L1 and L2 pass before you start the PSP modules. Thus, most host faults are
found without a PSP.

### 1.1 L2s: host simulation

The PSP code of B-k and B-u, and the L3 test modules, compile also for the host
(`tests/sim`). The headers in `tests/sim/include` take the place of PSPSDK. The
kernel calls (semaphores, threads, IO) use POSIX. The link backend is a TCP stream
to C with credit flow control, as in PSPLINK mode.

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| TEST-18 | Each L3 test module must also build and pass as a simulation (`<cap>_sim`), unless it needs PSP hardware. |
| TEST-19 | The simulation must pass with AddressSanitizer and UBSan (halt on error).                            |

The simulation does not test USB, PSPLINK, kernel memory checks, module loading
or Component A. Its golden files (`tests/sim/golden/`) are a regression record only.
They are not expected files (TEST-06).

### 1.2 L2u: USB link with a fake PSP

`tools/usbgadget/pnou_gadget.py` (root) makes a USB device on `dummy_hcd` with the psp-nou
descriptors (WIRE-01 to WIRE-04), with FunctionFS. It relays the device to a TCP port: the PSP side
of a test connects there as to the TCP test link. A TCP close is a USB detach.

The USB part is real: libusb, usbfs, the host controller driver, bulk transfers and ZLPs. B1n is
not in L2u: it uses the PSP USB driver API, which only a PSP has.

```bash
python3 -m unittest discover -s tests/usb -v
```

It needs sudo with no password. It is not in `tests/wire` for that reason.

## 2. Capabilities

A capability is one function of psp-nou that you can test alone. Each capability
has one suite on each level where it applies.

| ID      | Capability                              | Requirements                 | L1 | L2 | L3 module          | L4 |
|---------|-----------------------------------------|------------------------------|----|----|--------------------|----|
| CAP-01  | Wire framing and HELLO                  | WIRE-01 to WIRE-32, WIRE-70  | x  | x  | `cap_link.prx`     |    |
| CAP-02  | WLAN state shim                         | SHIM-03 to SHIM-05           |    |    | `cap_wlan.prx`     |    |
| CAP-03  | Module load redirection                 | SHIM-06, SHIM-07, SHIM-20    |    |    | `cap_redirect.prx` |    |
| CAP-04  | Netconf dialog replacement              | SHIM-30 to SHIM-32           |    |    | `cap_netconf.prx`  |    |
| CAP-05  | Apctl state machine and info            | UNET-50 to UNET-54           |    |    | `cap_apctl.prx`    |    |
| CAP-06  | TCP client and server                   | HOST-32, HOST-45, HOST-46    | x  | x  | `cap_tcp.prx`      | x  |
| CAP-07  | UDP and broadcast                       | WIRE-52, XLAT-23             | x  | x  | `cap_udp.prx`      | x  |
| CAP-08  | Blocking, timeouts, non-blocking mode   | HOST-40, HOST-41, DEC-05     | x  | x  | `cap_block.prx`    | x  |
| CAP-09  | Poll and select                         | XLAT-40 to XLAT-43           | x  | x  | `cap_poll.prx`     | x  |
| CAP-10  | Socket options                          | XLAT-25, XLAT-26, table 3.3  | x  | x  | `cap_sockopt.prx`  | x  |
| CAP-11  | Errno values                            | XLAT-50 to XLAT-52, UNET-40  | x  | x  | `cap_errno.prx`    | x  |
| CAP-12  | Abort, close and cancel                 | HOST-42 to HOST-44, UNET-23  |    | x  | `cap_abort.prx`    | x  |
| CAP-13  | Resolver and DNS overrides              | HOST-50 to HOST-55           | x  | x  | `cap_resolver.prx` |    |
| CAP-14  | Firmware HTTP on psp-nou                | SYS-08                       |    |    | `cap_http.prx`     | x  |
| CAP-15  | Link loss and session change            | WIRE-60 to WIRE-64, UNET-24  |    | x  | `cap_linkloss.prx` |    |
| CAP-16  | User pointer safety                     | UNET-60 to UNET-63           |    |    | `cap_safety.prx`   |    |
| CAP-17  | Pure local functions                    | UNET-30, DEC-08              |    |    | `cap_pure.prx`     | x  |
| CAP-18  | Module stop and reload                  | DEV-20 to DEV-25             |    |    | (harness)          |    |
| CAP-19  | Native USB transport                    | UNET-10 to UNET-16, HOST-10 to HOST-13 |  |  | native loop only |  |
| CAP-20  | Speed                                   | RISK-09, Q-11                |    |    | `cap_speed.prx`    |    |

| ID      | Requirement                                                                                    |
|---------|------------------------------------------------------------------------------------------------|
| TEST-02 | Each capability must have a suite on each level marked with x.                                 |
| TEST-03 | `pnou-harness run CAP-nn` must run all suites of that capability that the setup permits.      |
| TEST-04 | Each test case must have the ID of the requirement that it checks in its name.                |
| TEST-05 | A requirement with no test case must be in the coverage report (`pnou-harness coverage`).     |

## 3. Targets and the differential method

An L3 test module runs on three targets. Use the same module file each time.

| Target    | System                                        | Purpose                                                  |
|-----------|-----------------------------------------------|----------------------------------------------------------|
| ppsspp    | PPSSPPHeadless on the host                    | Fast check of the test module itself. No PSP necessary.  |
| psp-wlan  | Real PSP, firmware network stack, real WLAN   | Oracle. It makes the expected files.                     |
| psp-nou   | Real PSP, Components A and B, Component C     | System under test.                                       |

The procedure for a new test case:

1. Write the test case. Run it on `ppsspp` until it completes.
2. Run it on `psp-wlan` with `pnou-harness gen-expected`. Examine the expected file.
3. Run it on `psp-nou`. Each difference from the expected file is a fault.

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| TEST-06 | Expected files must come from the `psp-wlan` target. Do not write them by hand.                      |
| TEST-07 | A test module must not print values that change between targets (addresses, ports, times). Print `<ip>`, `<port>` and time ranges. |
| TEST-08 | A difference that is permitted (for example apctl SCANNING is not used) must be in a written list with a reason. |
| TEST-09 | The `psp-wlan` target needs an access point on the same LAN as the host. The PSP must have profile 1 set to it. |

Note: With DEC-10, the PSP IP is the host IP on `psp-nou`. On `psp-wlan`, the PSP
has its own LAN IP. Both reach `pnou-peer` at the host LAN IP. Thus, the same
test configuration works on both targets.

Note: PPSSPP is a second implementation of the same API. A difference between
`ppsspp` and `psp-wlan` is a PPSSPP fault. Report it to PPSSPP.

## 4. Peer server: pnou-peer

The test modules need servers at known addresses. `pnou-peer` is a Python 3
program on the host. It listens on the host LAN address.

| Service       | Port  | Behavior                                                         |
|---------------|-------|------------------------------------------------------------------|
| tcp-echo      | 7000  | Returns each received byte.                                      |
| tcp-source    | 7001  | Sends N bytes (N from the first 4 received bytes), then closes.  |
| tcp-sink      | 7002  | Reads and counts bytes. Sends the count when the client shuts down write. |
| tcp-rst       | 7003  | Accepts, then closes with RST.                                   |
| tcp-slow      | 7004  | Accepts, waits D ms (from the first 4 bytes), then echoes.       |
| tcp-connect-back | 7005 | Connects to the PSP on the port it receives. Tests listen and accept. |
| udp-echo      | 7010  | Returns each datagram to its sender.                             |
| udp-bcast     | 7011  | Sends one broadcast datagram each 1 s.                           |
| http          | 7080  | Fixed pages, chunked page, large page (10 MiB), redirect.        |
| dns           | 7053  | Fixed names for CAP-13. Also an infra-dns test entry.            |
| control       | 7099  | The harness sets test values and reads counters.                 |

| ID      | Requirement                                                                     |
|---------|---------------------------------------------------------------------------------|
| TEST-10 | `pnou-peer` must log each connection and each datagram with a time stamp.        |
| TEST-11 | The test modules must read the peer address from `host0:/pnou_test.cfg`.         |

## 5. PSP test library: pnoutest

`pnoutest` is a small C library for L3 test modules. It uses the output method
of pspautotests. Thus, `gentest.py` and PPSSPPHeadless can also run the modules.

| Item                      | Behavior                                                                     |
|---------------------------|------------------------------------------------------------------------------|
| `TEST(name, req_id)`      | Starts a test case. Prints `[TEST] name req_id`.                             |
| `CHECK_EQ(a, b)`, `CHECK(x)` | Prints `[FAIL] file:line expression a b` on failure. Continues.           |
| `PRINT_RESULT(fmt, ...)`  | Prints a result line for the expected file.                                  |
| Output                    | `host0:/__testoutput.txt`, then `host0:/__testfinish.txt` (pspautotests method). Also stdout. |
| Native mode output        | LOG messages through Component B (WIRE-71).                                  |
| Network modules           | With `utility=1`, `pt_init` loads them with `sceUtilityLoadNetModule`. `pt_finish` unloads them. A test that does not connect (cap_pure) also needs the libraries. |
| `net_up()`, `net_down()`  | Initialize the network libraries, connect apctl, and the reverse.            |
| `PT_EXIT(rc)`             | Ends the test main. Do not return from main: on the PSP, that calls `sceKernelExitGame` and PSPLINK stops. |

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| TEST-12 | Each L3 test module must be a user-mode PRX. It must load the network modules with `net_up()`.       |
| TEST-13 | Each L3 test module must call `net_down()` before it ends. Thus, the harness can unload B (DEV-10).  |
| TEST-14 | Each L3 test module must complete in 30 s or less.                                                   |
| TEST-15 | A test module must close all its sockets, also after a failure.                                      |

## 6. L2: wire tests

| ID      | Requirement                                                                                |
|---------|--------------------------------------------------------------------------------------------|
| TEST-01 | C must accept `--link tcp-listen:<port>` on 127.0.0.1. The message format must be the same as on USB. |
| TEST-16 | The repository must have a wire client library in Python. It must use the structs of DOC-10. |
| TEST-17 | The L2 suites must use the Python `unittest` module, so they run with no extra packages. pytest must also collect them. They must start C for each test and `pnou-peer` for each session. |

## 7. Test cases

This table gives the first test cases. Add new cases to the suite of their capability.

| ID      | Cap    | Level | Test                                                                                   | Pass condition                                   |
|---------|--------|-------|----------------------------------------------------------------------------------------|--------------------------------------------------|
| TEST-20 | CAP-11 | L1    | Translate each PSP constant in NetInetConstants.h and back.                            | Same value after two translations.               |
| TEST-21 | CAP-06 | L1    | Allocate 255 fds, free fd 7, allocate one.                                             | Round-robin order, as PPSSPP (HOST-30).          |
| TEST-22 | CAP-06 | L2    | HELLO, SOCKET, CONNECT to tcp-echo, SENDTO, RECVFROM, CLOSE.                           | Correct data. err = 0.                           |
| TEST-23 | CAP-08 | L2    | Blocking RECVFROM with SO_RCVTIMEO = 250000.                                           | Reply after 250 ms +- 20 ms. errno EAGAIN.       |
| TEST-24 | CAP-08 | L2    | Blocking RECVFROM on fd 1, then SENDTO on fd 2 (other seq).                            | SENDTO reply comes first (HOST-22).              |
| TEST-25 | CAP-12 | L2    | Blocking RECVFROM, then ABORT on the same fd.                                          | RECVFROM reply: ret -1, errno EINTR.             |
| TEST-26 | CAP-12 | L2    | Blocking RECVFROM, then CANCEL its seq.                                                | No reply for that seq.                           |
| TEST-27 | CAP-15 | L2    | Close the link while a RECVFROM is parked.                                             | Host socket closed. New HELLO gives a new session.|
| TEST-28 | CAP-09 | L2    | SELECT with read set {1, 2} and a 1 s timeout. Data arrives on fd 2 after 100 ms.      | ret 1. Only bit 2 set.                           |
| TEST-29 | CAP-07 | L2    | SENDTO of a 10000-byte UDP datagram with the default SO_SNDBUF (9216), then with 20000. | EMSGSIZE, then 10000 bytes sent (XLAT-45).      |
| TEST-30 | CAP-10 | L2    | GETSOCKOPT SO_RCVTIMEO after SET 250000.                                               | Value 25.                                        |
| TEST-31 | CAP-13 | L2    | RES_NTOA of a name in `--hosts`.                                                       | Address from the hosts file.                     |
| TEST-40 | CAP-03 | L3    | Load the net modules with sceUtilityLoadNetModule.                                     | B loads once. No firmware pspnet*.prx loaded.    |
| TEST-41 | CAP-02 | L3    | Set the WLAN switch to OFF. Call sceWlanGetSwitchState.                                | Returns 1.                                       |
| TEST-42 | CAP-05 | L3    | sceNetApctlConnect(1) with C running.                                                  | Handler events 0, 3, 4. State GOT_IP.            |
| TEST-43 | CAP-05 | L3    | sceNetApctlConnect(1) with C stopped.                                                  | State DISCONNECTED after 5 s, ERROR event.       |
| TEST-44 | CAP-15 | L3    | The harness stops C during a blocking sceNetInetRecv.                                  | Returns -1, errno ENETDOWN. No crash.            |
| TEST-45 | CAP-16 | L3    | sceNetInetRecv with a kernel address as buffer.                                        | Returns -1, errno EFAULT.                        |
| TEST-46 | CAP-14 | L3    | HTTP GET with firmware sceHttp to the peer http service.                               | Correct body (SYS-08).                           |
| TEST-47 | CAP-20 | L3    | TCP receive of 50 MiB from tcp-source. Run in NATIVE and PSPLINK mode.                 | Record the values. Target 2 MiB/s or more in NATIVE mode (Q-11). `cap_speed.prx` also sends 10 MiB to tcp-sink and times 200 1-byte echoes. Its `speed:` lines are not compared (TEST-08). |
| TEST-48 | CAP-18 | L3    | 20 loops of section 4.2 of DOC-65 with no source change.                               | No reset. Free kernel memory is the same after each loop. |
| TEST-49 | CAP-19 | L3    | Disconnect the USB cable during a blocking recv in NATIVE mode (operator step).        | Returns -1, errno ENETDOWN. New session after the cable is connected. |
| TEST-60 | all    | L4    | Run pspautotests `tests/net/inet/*` on `psp-wlan` and on `psp-nou`.                    | Same output, except the permitted list (TEST-08).|
| TEST-70 | CAP-13 | L5    | A game from infra-dns.json with a known working revival server.                        | The game logs in.                                |
| TEST-71 | CAP-14 | L5    | A homebrew HTTP client (for example a web browser homebrew).                           | Pages load.                                      |

Note on TEST-70 (2026-11-28, first L5 result): SOCOM U.S. Navy SEALs Fireteam Bravo 2 (USA, .cso from
`ms0:/ISO/`) connected to a revival server through psp-nou on a PSP-1001 with 6.60 PRO. A loaded from
`game.txt`. B-k used the agent link (DEV-51). The host ran
`psp-nou-host --link tcp:127.0.0.1:10105 --dns 67.222.156.250` (PSRewired, HOST-52 in place of infra-dns.json).
In the first run, the host had TCP connections to the server (ports 10077 and 11001), and A, B-k, B-u and the
stubs were loaded. The operator reported that the first run and a later second run worked. The connections of
the second run were not examined. No log or screen of the game was recorded. The A diagnostic file was not read.
The operator also disconnected the USB cable once. The game lost its network connection at once. The errno was
not measured (TEST-49).

Note: TEST-44 replaces a cable test in PSPLINK mode. Stop C to make link loss.
Do not disconnect the cable in PSPLINK mode, because PSPLINK also uses it.
