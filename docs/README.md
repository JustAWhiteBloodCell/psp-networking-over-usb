# psp-nou: PSP networking over USB

Status: DESIGN. No code exists yet.

This folder contains the design of psp-nou. psp-nou gives a Sony PSP a network
connection through its USB cable. A host computer opens the real sockets.

## Document list

| ID     | File                                                   | Subject                                   |
|--------|--------------------------------------------------------|-------------------------------------------|
| DOC-00 | [00-overview.md](00-overview.md)                       | System, goals, architecture, decisions    |
| DOC-01 | [01-components.md](01-components.md)                   | Component register and status             |
| DOC-10 | [10-wire-protocol.md](10-wire-protocol.md)             | USB transport and message formats         |
| DOC-20 | [20-psp-wlan-shim.md](20-psp-wlan-shim.md)             | Component A: WLAN shim (PSP kernel)       |
| DOC-30 | [30-psp-usbnet.md](30-psp-usbnet.md)                   | Component B: network module (PSP kernel)  |
| DOC-40 | [40-host-bridge.md](40-host-bridge.md)                 | Component C: host bridge (libusb)         |
| DOC-50 | [50-translation-rules.md](50-translation-rules.md)     | PSP-to-host value translation             |
| DOC-60 | [60-test-plan.md](60-test-plan.md)                     | Test plan and capability suites           |
| DOC-65 | [65-dev-harness.md](65-dev-harness.md)                 | Development loop and harness on a real PSP|
| DOC-66 | [66-dev-agent.md](66-dev-agent.md)                     | Dev agent: resident PSPLINK replacement   |
| DOC-70 | [70-open-items.md](70-open-items.md)                   | Risks, open questions, decision log       |
| DOC-90 | [90-glossary.md](90-glossary.md)                       | Terms and abbreviations                   |

## Writing rules for these documents

These documents use ASD-STE100 Simplified Technical English (STE). Obey these
rules when you change a document:

1. Write one instruction in one sentence.
2. Write procedural sentences with a maximum of 20 words.
3. Write descriptive sentences with a maximum of 25 words.
4. Write paragraphs with a maximum of 6 sentences.
5. Use the active voice.
6. Use the imperative form for instructions ("Send the message.").
7. Use "must" for a requirement. Use "can" for a possibility.
8. Use one word for one meaning. Use the terms in [DOC-90](90-glossary.md).
9. Do not use contractions ("do not", not "don't").
10. Put a warning or a caution before the related instruction.
11. Technical names (function names, NIDs, constants) are permitted as they are.

## Requirement identifiers

Each requirement has an identifier. Use the identifier when you refer to the
requirement in code, in commits, or in other documents.

| Prefix | Owner                        |
|--------|------------------------------|
| SYS-   | Full system (DOC-00)         |
| WIRE-  | Wire protocol (DOC-10)       |
| SHIM-  | Component A (DOC-20)         |
| UNET-  | Component B (DOC-30)         |
| HOST-  | Component C (DOC-40)         |
| XLAT-  | Translation rules (DOC-50)   |
| TEST-  | Test plan (DOC-60)           |
| CAP-   | Capabilities (DOC-60)        |
| DEV-   | Development harness (DOC-65) |
| AGT-   | Dev agent (DOC-66)           |
| DEC-   | Decisions (DOC-70)           |
| RISK-  | Risks (DOC-70)               |
| Q-     | Open questions (DOC-70)      |

## Reference source

The PPSSPP emulator has a socket translation layer for the PSP. psp-nou uses it
as the reference for PSP socket behavior. The files are:

- `ppsspp/Core/HLE/sceNetInet.cpp` (sceNetInet behavior, waits, options).
- `ppsspp/Core/HLE/NetInetConstants.h` and `.cpp` (constants and conversions).
- `ppsspp/Core/HLE/SocketManager.h` and `.cpp` (socket number allocation).
- `ppsspp/Core/HLE/sceNetResolver.cpp` (resolver behavior).
- `ppsspp/Core/HLE/sceNet.cpp` and `sceNetApctl.h` (apctl states and events).
