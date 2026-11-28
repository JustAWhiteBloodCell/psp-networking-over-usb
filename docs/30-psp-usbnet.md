# DOC-30: Component B, network modules (usbnet.prx and usbnet_link.prx)

## 1. Function

Component B replaces the firmware network stack. It exports the sceNet,
sceNetInet, sceNetApctl and sceNetResolver libraries with the firmware NIDs.
It sends each socket call to the host through USB. It waits for the reply.

Component B is two modules (DEC-19):

| Module | File              | Mode   | Parts  | Function                                                          |
|--------|-------------------|--------|--------|-------------------------------------------------------------------|
| B-k    | usbnet_link.prx   | Kernel | B1, B2 | The link and the RPC slots. System call exports for B-u.         |
| B-u    | usbnet.prx        | User   | B3, B4 | The firmware libraries. It takes the place of the pspnet*.prx files.|

The firmware network modules are user modules. Games call their apctl handlers
on a user thread. Thus, B3 and B4 are in a user module, and only the link is in
the kernel. B-u calls B-k with `pnouLinkRpc` (psp/include/usbnet_link.h).

Component B has four parts:

| Part | Name           | Function                                                            |
|------|----------------|---------------------------------------------------------------------|
| B1   | USB driver     | USB bus driver. Sends and receives messages (DOC-10 section 1).     |
| B2   | RPC client     | Request slots, seq numbers, waits, reply dispatch.                  |
| B3   | API exports    | The exported functions. They marshal arguments and call B2.         |
| B4   | Local state    | Per-thread errno, apctl state machine, resolver IDs.                |

## 2. General requirements

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| UNET-01 | B-k must be a kernel module. Its library `usbnet_link` must have the attribute 0x4001 (system calls). B-u must be a user module. Its libraries must have the attribute 0x0001. |
| UNET-02 | B must export the NIDs in the PPSSPP HLE tables for sceNet, sceNetInet, sceNetApctl, sceNetResolver. |
| UNET-03 | A NID that B does not implement must return SCE_KERNEL_ERROR_UNSUP (0x80020325) and log the NID. `tools/gen_exports.py` makes these stubs. |
| UNET-04 | B must not translate any value between the PSP and the host (DEC-04).                               |
| UNET-05 | B must check each user pointer before it reads or writes it (section 7).                            |
| UNET-06 | B-k must not use more than 48 KiB of kernel memory. B-u must not use more than 64 KiB of user memory. B-u must not link the C library (DEC-21). |
| UNET-07 | B-k must export its calls also in the kernel library `usbnet_link_driver` for Component A. A calls B-u's sceNetApctlConnect and sceNetApctlGetState directly. |

## 3. Part B1: USB driver

Use the PSPLINK usbhostfs driver as the model (DEC-09).

B1 has two backends: NATIVE (this section) and PSPLINK (DOC-65 section 3).
B2 uses only the backend interface (DEV-01). This section is about NATIVE.

Do the procedure that follows at module start:

1. Register the bus driver with `sceUsbbdRegister`.
2. Start the USB bus with `sceUsbStart(PSP_USBBUS_DRIVERNAME, 0, 0)`.
3. Start the B driver with `sceUsbStart(<B driver name>, 0, 0)`.
4. Activate the device with `sceUsbActivate(<PID>)`.
5. Start the receive thread (priority 0x10, stack 4 KiB).

| ID      | Requirement                                                                                    |
|---------|------------------------------------------------------------------------------------------------|
| UNET-10 | B1 must use one DMA buffer for receive and one for send. Each must be 64-byte aligned.         |
| UNET-11 | B1 must write back the data cache before a send. It must invalidate it after a receive.       |
| UNET-12 | B1 must send one message at a time. A mutex must lock the send path.                           |
| UNET-13 | B1 must always have one receive request posted on the OUT endpoint.                            |
| UNET-14 | B1 must send HELLO when the host configures the device (WIRE-30).                              |
| UNET-15 | B1 must report link loss to B2 when the host detaches or resets the bus.                       |
| UNET-16 | At module stop, B1 must deactivate the device and stop the drivers in the reverse order.      |

## 4. Part B2: RPC client

B2 has a table of request slots. Each slot agrees with one waiting thread.

| Field      | Type      | Description                                             |
|------------|-----------|---------------------------------------------------------|
| seq        | u32       | Sequence number of the request. 0 = slot is free.       |
| thread     | SceUID    | Waiting thread.                                         |
| sema       | SceUID    | Semaphore. The receive thread signals it.               |
| reply      | pointer   | Buffer for the reply payload.                           |
| reply_max  | u32       | Size of the reply buffer.                               |
| reply_len  | u32       | Received reply length.                                  |
| status     | s32       | 0 = reply received, <0 = link loss or cancel.           |

Do the procedure that follows for each RPC call:

1. Get a free slot. If no slot is free, wait on the slot semaphore.
2. Set the slot seq to the next seq. Do not use 0.
3. Send the request message (B1).
4. Wait on the slot semaphore. Do not use a timeout (DEC-05).
5. Read `ret` and `err` from the reply.
6. Copy the output data to the user buffers.
7. Set the thread errno to `err` (section 6.1).
8. Free the slot. Return `ret`.

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| UNET-20 | B2 must have 32 slots or more.                                                                       |
| UNET-21 | The receive thread must copy a reply to the slot that has the same seq.                              |
| UNET-22 | The receive thread must discard a reply that has no slot. It must count it.                          |
| UNET-23 | If the waiting thread is deleted, B2 must send CANCEL for the seq and free the slot.                 |
| UNET-24 | On link loss, B2 must complete all slots (WIRE-62, WIRE-63) and set the apctl state (section 6.2).   |
| UNET-25 | If no session exists, a call must return -1 with errno ENETDOWN (115) at once. No message is sent.   |
| UNET-26 | The receive thread must not wait on any user code.                                                   |

Note on UNET-23: B2 cannot see a thread deletion directly. Use a thread event
handler (`sceKernelRegisterThreadEventHandler`) for thread exit and delete. See Q-03.

## 5. Part B3: API exports

### 5.1 sceNetInet

| Function(s)                                     | Implementation                                                |
|-------------------------------------------------|---------------------------------------------------------------|
| sceNetInetInit                                  | Local. Return 0. If already initialized, return SCE_NET_INET_ERROR_ALREADY_INITIALIZED 0x80410201 (PPSSPP). |
| sceNetInetTerm                                  | Send INET_TERM. Clear local state.                            |
| sceNetInetSocket, Bind, Listen, Accept, Connect | RPC (one message each).                                       |
| sceNetInetSend, Sendto                          | RPC SENDTO. Split as in UNET-31.                              |
| sceNetInetRecv, Recvfrom                        | RPC RECVFROM. Do not split (UNET-32).                         |
| sceNetInetSendmsg, Recvmsg                      | RPC. Flatten or scatter the iovec array.                      |
| sceNetInetSetsockopt, Getsockopt                | RPC. Send the raw optval bytes.                               |
| sceNetInetGetsockname, Getpeername              | RPC GETNAME.                                                  |
| sceNetInetShutdown, Close, CloseWithRST, SocketAbort | RPC.                                                     |
| sceNetInetPoll, Select                          | RPC.                                                          |
| sceNetInetGetErrno                              | Local. Return the errno of the calling thread.                |
| sceNetInetGetPspError                           | Local. Return the last SCE error of the calling thread.       |
| sceNetInetInetAddr, InetAton, InetNtop, InetPton| Local. Pure functions (DEC-08).                               |
| sceNetInetGetTcpcbstat, GetUdpcbstat            | RPC CBSTAT.                                                   |
| sceNetInetAddArp, DelArp                        | Local. Return 0. No effect.                                   |

| ID      | Requirement                                                                                               |
|---------|-----------------------------------------------------------------------------------------------------------|
| UNET-30 | Local pure functions must give the same results as the firmware. Use PPSSPP and pspautotests as reference.|
| UNET-31 | For a SOCK_STREAM send larger than the SENDTO limit, B must send more SENDTO messages in sequence.         |
| UNET-32 | For a receive larger than the RECVFROM limit, B must ask for the limit only. A short read is correct.      |
| UNET-33 | If one part of a split send fails after others succeed, B must return the sent byte count.                |
| UNET-34 | A split send must hold a per-fd send lock. Thus, two threads cannot mix their bytes.                      |

Caution: UNET-31 must not block a non-blocking socket between parts. B does not
know the socket mode. The host knows it. Thus, the SENDTO reply has the field
`may_continue` (DOC-10 section 5.4). Do the procedure that follows:

1. Send the first part.
2. If `ret` is less than the part length, stop. Return the total byte count.
3. If `may_continue` is 0, stop. Return the total byte count.
4. Send the next part. Go to step 2.

`may_continue` is 1 only for a blocking SOCK_STREAM socket and flags without
MSG_DONTWAIT.

### 5.2 sceNetResolver

B keeps the resolver contexts. A context is only an ID, a buffer and a flag.

| Function(s)                               | Implementation                                                |
|-------------------------------------------|---------------------------------------------------------------|
| sceNetResolverInit, Term                  | Local.                                                        |
| sceNetResolverCreate, Delete              | Local. Max 32 contexts (Q-05).                                |
| sceNetResolverStartNtoA, StartAtoN        | RPC RES_NTOA, RES_ATON. Mark the context busy during the call.|
| sceNetResolverStartNtoAAsync, AtoNAsync   | RPC from a B worker thread. Return 0 at once.                 |
| sceNetResolverPollAsync, WaitAsync        | Local. Read or wait for the worker result.                    |
| sceNetResolverStop                        | Send CANCEL for the active seq. Return SCE_NET_RESOLVER_ERROR_STOPPED to the waiter. |

### 5.3 sceNet

| Function(s)                                 | Implementation                                       |
|---------------------------------------------|------------------------------------------------------|
| sceNetInit, sceNetTerm                      | Local. Record the state. Return 0.                   |
| sceNetFreeThreadinfo, sceNetThreadAbort     | Local. Clear the errno of the thread. Return 0.      |
| sceNetEtherNtostr, sceNetEtherStrton        | Local. Pure functions.                               |
| sceNetGetLocalEtherAddr                     | Local. Call `sceWlanGetEtherAddr`.                   |
| sceNetGetMallocStat                         | Local. Return fixed values (pool size from sceNetInit). |

### 5.4 sceNetApctl

All apctl functions are local. They use the HELLO reply data.

| Function(s)                             | Implementation                                           |
|-----------------------------------------|----------------------------------------------------------|
| sceNetApctlInit, Term                   | Local. Start or stop the apctl thread.                   |
| sceNetApctlConnect(profile)             | Local. Start the state sequence (section 6.2).           |
| sceNetApctlDisconnect                   | Local. Go to DISCONNECTED. Do not close sockets.         |
| sceNetApctlGetState                     | Local.                                                   |
| sceNetApctlGetInfo(code, buf)           | Local. Use table 6.3.                                    |
| sceNetApctlAddHandler, DelHandler       | Local. Max 4 handlers.                                   |
| sceNetApctlScan*, GetBSSDesc*           | Local. Return one BSS with the fake SSID and BSSID.      |

## 6. Part B4: Local state

### 6.1 Errno

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| UNET-40 | B must keep one errno for each thread that called sceNetInet.                                   |
| UNET-41 | The errno table must have 64 entries. Free an entry when its thread is deleted.                 |
| UNET-42 | If the table is full, B must use the oldest entry again.                                        |

### 6.2 Apctl state machine

```
            Connect(), session OK
DISCONNECTED -----------------------> JOINING --(10 ms)--> GETTING_IP --(10 ms)--> GOT_IP
     ^                                   |                      |                    |
     |      link loss or Disconnect()    |                      |                    |
     +-----------------------------------+----------------------+--------------------+
```

| Transition                | Event to handlers               |
|---------------------------|---------------------------------|
| DISCONNECTED to JOINING   | CONNECT_REQUEST (0)             |
| JOINING to GETTING_IP     | ESTABLISHED (3)                 |
| GETTING_IP to GOT_IP      | GET_IP (4)                      |
| Any to DISCONNECTED (call)| DISCONNECT_REQUEST (5)          |
| Any to DISCONNECTED (link)| ERROR (6), error SCE_NET_APCTL_ERROR_TIMEOUT 0x80410A0B (Q-05) |

| ID      | Requirement                                                                                           |
|---------|-------------------------------------------------------------------------------------------------------|
| UNET-50 | The apctl thread must call the handlers in user mode, in the order of AddHandler.                    |
| UNET-51 | If Connect() is called without a session, the state must go to JOINING, then wait 5 s for a session. |
| UNET-52 | If no session starts in 5 s, the state must go to DISCONNECTED with an ERROR event.                  |
| UNET-53 | On LINK_UP or a new session while the last call was Connect(), B must connect again.                 |
| UNET-54 | On IP_CHANGED, B must update the IP and send event INFO (7).                                         |

Note: The sequence does not use SCANNING, EAP_AUTH or KEY_EXCHANGE. The 10 ms
steps give games time to read each state. Some games poll the state.

### 6.3 Apctl info values

| Code | Name            | Value                                       |
|------|-----------------|---------------------------------------------|
| 0    | PROFILE_NAME    | "psp-nou"                                   |
| 1    | BSSID           | HELLO bssid                                 |
| 2    | SSID            | HELLO ssid                                  |
| 3    | SSID_LENGTH     | strlen(ssid)                                |
| 4    | SECURITY_TYPE   | 0 (NONE)                                    |
| 5    | STRENGTH        | 100                                         |
| 6    | CHANNEL         | 1                                           |
| 7    | POWER_SAVE      | 0                                           |
| 8    | IP              | HELLO ip as a dotted string                 |
| 9    | SUBNETMASK      | HELLO netmask as a dotted string            |
| 10   | GATEWAY         | HELLO gateway as a dotted string            |
| 11   | PRIMDNS         | HELLO dns1 as a dotted string               |
| 12   | SECDNS          | HELLO dns2 as a dotted string               |
| 13   | USE_PROXY       | 0                                           |
| 14   | PROXY_URL       | ""                                          |
| 15   | PROXY_PORT      | 0                                           |
| 16   | 8021_EAP_TYPE   | 0                                           |
| 17   | START_BROWSER   | 0                                           |
| 18   | WIFISP          | 0                                           |

## 7. User memory safety

Warning: B-k runs in kernel mode. A bad user pointer can write kernel memory.
Check each pointer before you use it. B-u runs in user mode: a bad pointer there
can only stop the game, but B-u also checks pointers to give EFAULT.

The check (B-k `user_ok`, B-u `usbnet_uptr`): the range must be in user RAM,
from 0x08800000 to 0x0A000000 on a PSP-1000 and to 0x0C000000 on later models.
A pointer outside RAM would cause a kernel exception, not only a K1 failure.

| ID      | Requirement                                                                                       |
|---------|---------------------------------------------------------------------------------------------------|
| UNET-60 | Each export must save K1, shift it, and check pointers with the K1 rule (as the firmware does).   |
| UNET-61 | A pointer check failure must return -1 with errno EFAULT (14). No message is sent.                |
| UNET-62 | B must copy user data into the DMA buffer. B must not give a user buffer to the USB hardware.     |
| UNET-63 | B must use the reply length from the message, never more than the user buffer length.            |

## 8. Memory budget

Measured with `psp-size` on 2026-11-26 (PSPLINK backend only):

| Module          | Mode   | text + data | bss     | Note                                       |
|-----------------|--------|-------------|---------|--------------------------------------------|
| usbnet_link.prx | Kernel | 9 KiB       | 21 KiB  | Receive and send buffers for 4 KiB payloads |
| usbnet.prx      | User   | 16 KiB      | 11 KiB  | No C library (mini.c)                      |
| Threads         | both   |             |         | B-k: 2 x 4 KiB. B-u: apctl (game value), resolver async 4 KiB |

The NATIVE backend uses max_payload 16 KiB (PNOU_NATIVE_PAYLOAD), not 64 KiB (RISK-03). B-k then
has 2 DMA buffers of 16 KiB + 16 and its own receive (2 x) and send buffers for 16 KiB payloads:
86 KiB of bss in total (`psp-size`, 2026-11-26).

### 8.1 NATIVE backend notes

| ID      | Requirement                                                                                    |
|---------|------------------------------------------------------------------------------------------------|
| UNET-17 | B1n must not send a message whose length is a multiple of 64 as one transfer. It must send `len - 1` bytes, then the last byte from a 64-byte aligned buffer (WIRE-06). The PSP refuses a zero-length request: sceUsbbdReqSend gives 0x80243002 (L3, PSP-1001, 6.60 PRO). A multiple of 64 covers both speeds. |
| UNET-18 | B1n read() must give the data of one OUT transfer in pieces. It must post the next receive only when all is given (UNET-13 with one buffer). |
| UNET-19 | B1n must not post a receive while a completed transfer is in the buffer and read() has not taken it. The completion callback can come between two read() calls. A new receive then writes over the data (found in L3: lost messages under load). |
