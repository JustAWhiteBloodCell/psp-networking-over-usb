# Third-party code

psp-nou is GPL-3.0-or-later (see [LICENSE](LICENSE)). It uses the code below under its own terms.

| What | Where | License |
|------|-------|---------|
| PPSSPP, Copyright (c) 2012- PPSSPP Project | `host/third_party/ppsspp/` (unchanged; commit in `SOURCE_COMMIT`), and the behavior and tables that the host and PSP code follow | GPL 2.0 or later |
| PRO CFW / CFW SDK headers and import stubs (`systemctrl.h`) | Used to build the PSP kernel modules. Not in this repository | GPL 3.0 or later |
| PSPSDK | Headers and libraries used to build the PSP modules. Not in this repository | BSD style, below |
| libusb 1.0 | Linked by the host programs. Not in this repository | LGPL 2.1 or later |
| PSPLINK (psplinkusb) | Model for the USB driver (`psp/link/backend_native.c`, DEC-09) | Check its license before a release: see below |

The PSPLINK row is not verified: its source was not available when this file was written, so
how closely `backend_native.c` follows it was not compared.

## PSPSDK notice

```
Copyright (c) 2005  adresd
Copyright (c) 2005  Marcus R. Brown
Copyright (c) 2005  James Forshaw
Copyright (c) 2005  John Kelley
Copyright (c) 2005  Jesper Svennevid
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The names of the authors may not be used to endorse or promote products
   derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHORS ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
