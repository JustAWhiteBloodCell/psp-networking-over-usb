# DOC-90: Glossary

Use these terms with these meanings only.

| Term            | Meaning                                                                                       |
|-----------------|-----------------------------------------------------------------------------------------------|
| Apctl           | Access point control. The sceNetApctl API. It connects to a WLAN access point.               |
| Block (a call)  | Stop the calling thread until the operation can complete.                                     |
| Bulk endpoint   | A USB endpoint for large data with no time guarantee.                                         |
| Capability      | One function of psp-nou that you can test alone (CAP-nn). It has one test suite on each level. |
| CFW             | Custom firmware (for example ARK-4, PRO). It permits kernel plugins.                         |
| Component       | One part of psp-nou with its own design document (A, B, C, P, X, T, H, R, L, K).              |
| DMA buffer      | Memory that the USB hardware reads or writes directly. It must be 64-byte aligned.            |
| Expected file   | The output of a test module on the `psp-wlan` target. Other targets must give the same output. |
| fd              | A PSP socket number, 1 to 255. The host allocates it.                                         |
| Firmware stack  | The Sony network modules in `flash0:/kd/` (pspnet*.prx).                                      |
| Harness         | `pnou-harness` and the tools it uses. It builds, loads, runs and reports the tests. |
| HLE             | High-level emulation. PPSSPP code that does PSP functions on the PC.                          |
| Host            | The computer that runs Component C.                                                           |
| Kernel module   | A PSP module that runs in kernel mode. It can access all memory.                              |
| Link            | The connection between B and C: NATIVE (USB), PSPLINK (async channel) or TCP (tests).        |
| Link loss       | The link stops. The cable is removed, the host stops, or the PSP sleeps.                      |
| Message         | One header and one payload (DOC-10). On the NATIVE link, one USB bulk transfer.               |
| NID             | Numeric ID of a PSP library function. The game calls functions by NID.                        |
| Oracle          | The system that gives the correct result for a test. For psp-nou, it is the `psp-wlan` target. |
| Park            | Keep a blocking request on the host until its socket is ready or its deadline expires.       |
| Payload         | The bytes of a message after the header.                                                      |
| PSP value       | A constant, errno or struct as the PSP firmware defines it.                                   |
| PSPLINK         | Homebrew development tools (psplinkusb): usbhostfs, pspsh, usbgdb. The model for the dev loop. |
| Redirect        | Load a psp-nou file when the game asks for a firmware file.                                   |
| Reply           | A message from C to B that answers a request. It has the seq of the request.                  |
| Request         | A message from B to C that asks for one operation.                                            |
| RPC             | Remote procedure call. A request and its reply.                                               |
| seq             | Sequence number in the message header. It connects a reply to its request.                    |
| Session         | The time from a HELLO reply to the next link loss. Each session has a session_id.             |
| Shim            | Component A. It makes the game think that the WLAN is ready.                                  |
| Slot            | An entry in the B2 table. One slot agrees with one waiting thread.                            |
| Storage root    | The PSP storage device for installed files: `ms0:` (memory stick) or `ef0:` (PSP Go internal). Written `<root>`. |
| STE             | ASD-STE100 Simplified Technical English. The writing standard of these documents.             |
| Target          | The system that runs a test module: `ppsspp`, `psp-wlan` or `psp-nou`. |
| Test module     | A user-mode PRX that runs the test cases of one capability on the PSP. |
| Translate       | Change a PSP value to a host value, or a host value to a PSP value.                           |
| usbhostfs       | The PSPLINK USB file system driver. It is the model for B1 and C1.                            |
| ZLP             | Zero-length packet. It ends a bulk transfer whose length is a multiple of the packet size.    |
