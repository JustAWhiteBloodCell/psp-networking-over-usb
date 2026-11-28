# DOC-20: Component A, WLAN shim (usbnet_shim.prx)

## 1. Function

Component A makes the game think that the WLAN is ready. It also sends the
network module loads to Component B. Component A does not do network I/O.

Component A is a kernel-mode CFW plugin. The user adds it to `game.txt`.

## 2. Requirements

| ID      | Requirement                                                                                         |
|---------|-----------------------------------------------------------------------------------------------------|
| SHIM-01 | A must be a kernel module (attribute 0x1000).                                                       |
| SHIM-02 | A must load before the game starts. Install A as a CFW game plugin (`game.txt` or `plugins.txt`).   |
| SHIM-03 | A must make `sceWlanGetSwitchState` return 1.                                                       |
| SHIM-04 | A must make `sceWlanDevIsPowerOn` return 1.                                                         |
| SHIM-05 | A must not change `sceWlanGetEtherAddr`. The real MAC is read from idstorage, not from the radio.   |
| SHIM-06 | A must send each load of a file in table 3.1 to the agreeing file of Component B.                    |
| SHIM-07 | A must load B-u only once. A later redirected load must get `usbnet_stub.prx` (DEC-20).            |
| SHIM-08 | A must replace the netconf utility dialog (section 4).                                              |
| SHIM-09 | A must not use more than 8 KiB of kernel memory.                                                    |
| SHIM-10 | A must not change any function when the ini file (section 5) has `enable=0`.                         |
| SHIM-12 | A must find the ini file as section 5 tells. A must not need a memory stick in PSPLINK mode.         |
| SHIM-11 | A must not load Component B for a game that does not load a network module.                        |

## 3. Load redirection

### 3.1 Files to redirect

| Firmware file                 | Libraries that the firmware file exports                    | Redirect to              |
|-------------------------------|-------------------------------------------------------------|--------------------------|
| `flash0:/kd/pspnet.prx`       | sceNet, sceNetIfhandle (kernel)                             | B (usbnet.prx)           |
| `flash0:/kd/pspnet_inet.prx`  | sceNetInet                                                  | B (usbnet.prx)           |
| `flash0:/kd/pspnet_apctl.prx` | sceNetApctl                                                 | B (usbnet.prx)           |
| `flash0:/kd/pspnet_resolver.prx` | sceNetResolver                                           | B (usbnet.prx)           |
| `flash0:/kd/pspnet_adhoc*.prx`| sceNetAdhoc, sceNetAdhocMatching, sceNetAdhocctl            | Not redirected (Q-07)    |
| `flash0:/kd/libhttp.prx`, `libssl.prx`, `libparse_uri.prx`, `libparse_http.prx` | sceHttp, sceSsl, sceParseUri, sceParseHttp | Not redirected (DEC-06) |

Component B-u (usbnet.prx) exports all four libraries. The first redirected
load loads B-u. Each later redirected load gets `usbnet_stub.prx`, an empty user
module (DEC-20). Thus, the utility module loads, starts, stops and unloads four
modules, as it does with the firmware. A needs no hooks for start and stop.
Before B-u, A loads and starts B-k (`usbnet_link.prx`), because B-u imports it.
Both files are in the folder of `usbnet_path`.

### 3.2 Hook point

Games load the network modules in two ways:

1. `sceUtilityLoadNetModule(PSP_NET_MODULE_*)` or `sceUtilityLoadModule(PSP_MODULE_NET_*)`.
   The utility module loads the files in table 3.1 from flash0.
2. `sceKernelLoadModule("flash0:/kd/pspnet_inet.prx", ...)` directly.

Both ways go through the module manager. Thus, A hooks the module manager.
Do the procedure that follows at module start:

1. Find `sceKernelLoadModule` in `ModuleMgrForKernel` with the CFW SDK.
2. Find `sceKernelLoadModuleForUser` in `ModuleMgrForUser`.
3. Patch both to call `shim_load_module()`.
4. In `shim_load_module()`, compare the path with table 3.1. Ignore the case.
5. If the path agrees, load the file at `usbnet_path` (section 5) instead.
6. If the path does not agree, call the original function.
7. Clear the instruction cache and the data cache after each patch.

8. Also patch `sceKernelLoadModuleToBlock` (`ModuleMgrForKernel` NID 0xD4EE2D26 on 6.60). A takes its
   address from the import stubs of `sceUtility_Driver`. On 6.60 the utility module loads the four
   network modules with this function, not with `sceKernelLoadModule` (Q-02). Its arguments are the
   path, the UID of a memory block that the utility module made, and an output block UID.
9. This function accepts only `flash0:` modules: for `ms0:` and `host0:` it returns 0x80020146. So for
   a path in table 3.1, A loads B-u or the stub with `sceKernelLoadModule` (kernel) and returns that
   UID. The block of the utility module stays unused.

A writes `usbnet_shim.txt` next to the ini file: the hook addresses, the ModuleMgr imports of
`sceUtility_Driver`, and each module load that the hooks see (the first 32).

Note: The exact hook functions depend on the CFW. See Q-02.

#### 3.2.1 How A patches a function

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| SHIM-15 | If SystemControl exports `sctrlHENHijackFunction` and `sctrlFlushCache` (ARK-4), A must use them. |
| SHIM-16 | Else (PRO CFW, DEC-25), A must patch the function itself: `j <hook>; nop` in the first 2 words. If A needs the original function, it must make a trampoline: the 2 saved words, then `j <function + 8>; nop`. |
| SHIM-17 | A must not make a trampoline if one of the 2 saved words is a jump, a branch, `syscall`, `break` or `eret`. Then A must not hook that function (section 6). A hook that needs no original function (WLAN state, netconf) needs no trampoline. |
| SHIM-18 | After each patch, A must write back and invalidate the data cache and invalidate the instruction cache. |

Note: SHIM-16 assumes that no code branches to the first 2 words of a hooked function from
inside it. This is true for usual compiler output. The instruction part is in `psp/shim/hook.c`;
`tests/sim/hook_tests.c` tests it on the host.

### 3.3 Start and stop of redirected modules

The utility module calls start and stop for each file. B gets each call.

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| SHIM-20 | The utility module must be able to start, stop and unload each redirected module (DEC-20).      |
| SHIM-21 | A must make `sceUtilityUnloadNetModule` succeed for each module that the game loaded.            |

## 4. Netconf dialog replacement

Many games show the netconf dialog before they connect. The dialog needs a
network profile in the system settings. psp-nou has no real profile.

A replaces these functions in `sceUtility`:

| Function                         | New behavior                                                                   |
|----------------------------------|--------------------------------------------------------------------------------|
| `sceUtilityNetconfInitStart`     | Record the params address. Call `sceNetApctlConnect(1)`. Return 0.             |
| `sceUtilityNetconfUpdate`        | Return 0.                                                                       |
| `sceUtilityNetconfGetStatus`     | Return INIT (1), then VISIBLE (2), then QUIT (3) after apctl state is GOT_IP. |
| `sceUtilityNetconfShutdownStart` | Set the status to FINISHED (4). Write result = 0 in params. Return 0.          |
| `sceUtilityCheckNetParam(1)`     | Return 0 (profile 1 exists).                                                    |
| `sceUtilityGetNetParam(1, ...)`  | Return the fake profile values (name "psp-nou", SSID from HELLO).              |

| ID      | Requirement                                                                                          |
|---------|------------------------------------------------------------------------------------------------------|
| SHIM-30 | If no session starts in 5 s, the status must go to QUIT with SCE_NET_APCTL_ERROR_TIMEOUT (0x80410A0B), see Q-05. |
| SHIM-31 | The dialog replacement must not draw on the screen.                                                  |
| SHIM-32 | The status sequence must not skip a value. Some games read each status once.                         |

Note: A finds B-u's sceNetApctlConnect and sceNetApctlGetState with
`sctrlHENFindFunction("usbnet", "sceNetApctl", nid)` and calls them. B-u accepts
user pointers only (UNET-60). Thus, A gives GetState a word in the user partition.
If B-u is not loaded, the dialog ends with SCE_NET_APCTL_ERROR_TIMEOUT.

## 5. Configuration

The storage root `<root>` is `ms0:` on a PSP with a memory stick. It is `ef0:`
on a PSP Go that uses its internal storage. A uses the root of the device that
it loaded from.

A finds the ini file in this order:

1. The path in the start argument `config=<path>` (for example `config=host0:/psp-nou.ini`).
2. `<root>/seplugins/psp-nou.ini`.
3. If no file is found, A uses the default values.

The file has one `key=value` on each line:

| Key        | Default | Description                                           |
|------------|---------|-------------------------------------------------------|
| enable     | 1       | 0 disables all hooks (SHIM-10).                       |
| netconf    | 1       | 0 keeps the firmware netconf dialog.                  |
| wlan_force | 1       | 0 keeps the real switch state and power state.        |
| log        | off     | off, file (`<root>/psp-nou.log`), stdout (PSPLINK), wire (LOG messages). |
| log_level  | 1       | 0 to 3, as in WIRE-71.                                |
| link       | native  | Read by B. native or psplink (DEV-02).                |
| usbnet_path| `<root>/seplugins/psp-nou/usbnet.prx` | Path of B for the redirect. `host0:/...` in PSPLINK mode. |

## 6. Failure behavior

| Condition                                   | Behavior                                                        |
|---------------------------------------------|-----------------------------------------------------------------|
| `usbnet.prx` is missing                     | Call the original load. The firmware stack loads. Log an error. |
| A hook target is not found                  | Do not patch that function. Log an error. Continue.             |
| B does not start                            | Return the error of B to the game.                              |
