**English** | [Русский](fullhan-api.ru.md)

# Fullhan FH8852 API: what is known and from where

Some of the programs quoted below print in Russian; their output is given here in translation.

## State of affairs

The camera has no `.so` files of its own: there is not one in `appfs`, the whole MPP is statically linked into the stock
`ipcam` (5.9 MB after unpacking `ipcam.lzma`). The function names survived as strings, so
**the composition of the API is known exactly, while signatures and structures are gathered from OpenIPC** (see below).

The names were extracted like this:

```sh
lzma -dc dump/appfs/bin/ipcam.lzma > /tmp/ipcam
strings -a /tmp/ipcam | grep -oE '\bFH_[A-Z0-9]+_[A-Za-z0-9_]+\b' | sort -u
```

The result is 282 names, [`fh_symbols.txt`](fh_symbols.txt):

| Module | Names | What it corresponds to in the HAL |
|---|---|---|
| `FH_VPSS_*` | 81 | `hal_video.h` (capture), `hal_motion.h` (`GetBGMData`), OSD and masks |
| `FH_VENC_*` | 57 | `hal_video.h` (encoder) |
| `FH_AC_*` | 43 | `hal_audio.h` |
| `FH_SYS_*` | 40 | `hal_video_init`, video memory, binding of blocks |
| `FH_BGM_*` | 33 | `hal_motion.h` |
| `FH_NNA_*` | 15 | `hal_npu.h` |
| other | 13 | `FH_ISP_*`, `FH_DSP_*`, `FH_MD_*`, `FH_VMM_*`, `FH_DCI_*`, `FH_ADV_*` |

## What was found in OpenIPC (verified 2026-12-20)

The vendor SDK tarball is not publicly available, but **OpenIPC keeps ready-made binaries right
in the repository** — there is nothing to download from elsewhere, they are committed:
[`OpenIPC/firmware`, `general/package/fullhan-osdrv-fh8852v200/files/`](https://github.com/OpenIPC/firmware/tree/master/general/package/fullhan-osdrv-fh8852v200).
In the `.mk` both `SITE` and `VERSION` are empty — the package simply installs its own `files/`.

```
files/lib/      19 .so: libvmm, libisp, libispcore, libdsp, libadvapi{,_isp,_osd,_md,_smartir},
                libacw_mpi, libivs, libmipi, libaf, libdci, libaudio_codec, libdbi,
                libi2s_mpi, libfh_crypto_api, libhd_rpc
files/kmod/     9 .ko: media_process, isp, enc, jpeg, vpu, bgm, vmm, xbus_rpc, media_process_no_sc
files/firmware/ rtthread_arc_FH885xV200.bin (firmware of the ARC coprocessor)
files/script/   load_fullhan
```

**Coverage of our list: 243 names out of 282.** By module:

| | present | missing |
|---|---|---|
| `FH_VPSS_*` | 79 | 2 |
| `FH_VENC_*` | 50 | 7 |
| `FH_BGM_*` | **33** | 0 |
| `FH_AC_*` | 37 | 6 |
| `FH_SYS_*` | 34 | 6 |
| `FH_NNA_*` | 0 | **15** |

That is, the whole video pipeline and motion detection are covered, NPU not at all (its API is apparently
in a separate vendor package).

### Two caveats that prevent linking "as is"

1. **The float ABI is wrong.** Their `.so` files are built **soft-float**, while our rootfs and `ipcam` are
   **hard-float** (VFPv4 + NEON):

   ```
   libvmm.so     Version5 EABI soft-float
   ipcam (ours)  Version5 EABI hard-float
   ```

   They must not be mixed: on a call to a floating-point function the arguments would go into the wrong
   registers. Options: build our own application entirely soft-float (and then forget about the
   camera's stock `libstdc++`/`libc`), or take only the knowledge of signatures from these `.so` files
   and call our code through the stock mechanisms.

2. **The `.ko` files will not load.** Their modules are `4.9.129 mod_unload ARMv6 p2v8`, ours are
   `4.9.129 preempt mod_unload ARMv7 p2v8`. Vermagic must match byte for byte.
   This is not a problem: we already have working modules of our own, from the stock `appfs`.

Conclusion: **the value of these files is not in linking but in the signatures.** The libraries are not stripped
(`not stripped`, some with `debug_info`), so prototypes and field offsets can be recovered from them
that would otherwise have to be dug out of `ipcam`.

### Headers — [`OpenIPC/openfullhan`](https://github.com/OpenIPC/openfullhan)

The real SDK headers were taken from there (branch `master`, `libraries/include/fh8852v200/`)
and copied into [`../sdk/include/`](../sdk/include/):

```
dsp/fh_common.h       base types and error codes of the whole API
types/type_def.h      FH_UINT32, FH_SINT32, FH_VOID, FH_ADDR ...
types/api_common.h, types/bufCtrl.h
isp/isp_api.h         83 KB: API_ISP_* prototypes (libisp.so exports 205 functions)
isp/isp_common.h      83 KB: ISP structures, including ISP_VI_ATTR_S
isp/isp_enum.h, isp/fh_defs.h, isp/isp_func_def.h
isp/isp_sensor_if.h   method table of the sensor driver
```

Verified: they compile with the host `cc`, the types are available.

What this gives right away:

* **Error codes** of the whole API (`RETURN_OK`, `PARAM_ERR` = −1005, `NOT_SUPPORT` = −1013, …) —
  so the return values of `FH_*` can be interpreted meaningfully.
* **Limits**: `MAX_ENC_CHANNO` 8, `MAX_VPU_CHANNO` 4, `MAX_MASK_AREA` 8, `MAX_OSD_LINE` 8 —
  this directly answers the questions about privacy masks and OSD (`hal_overlay`).
* **Base types** that the VPSS/VENC structures are built from: `FH_SIZE`, `FH_AREA`, `FH_POINT`,
  `FH_MEM_INFO`, `FH_FRAMERATE`, `FH_YC_COLOR`, `FH_ROTATE_OPS` (rotation 0/90/180/270 —
  will come in handy: stock writes `img_mirror=1`, `img_flip=1`), `FH_VPU_VO_MODE` (frame formats:
  NV12, Tile 192/224/256, RGB888, YUYV).
* **`ISP_VI_ATTR_S`** — frame description with the ranges of every field: `u16WndWidth/Height`
  (sensor frame), `u16InputWidth/Height`, `u16OffsetX/Y` (crop), `u16PicWidth/Height`
  (processed frame), `u16FrameRate`, `enBayerType`. This is a structure of the **ISP side**
  (returned by `get_vi_attr` of the sensor driver), and **not** the argument of `FH_VPSS_SetViAttr`:
  that one takes only 8 bytes from its argument versus 20 here — see "Where to go next", item 2.
* **`isp_sensor_if.h`** — the method table of the sensor driver (`init`, `reset`, `get_vi_attr`,
  `set_sns_reg`/`get_sns_reg`, `set_sns_intt`, `set_sns_gain`, `set_flipmirror`, …). This is
  the interface implemented by our `cv2003_mipi_sensor_if`, linked into `ipcam`; its
  register tables have already been extracted into [`../../sensor/cv2003_regs.txt`](../../sensor/cv2003_regs.txt).

What is **not** in the headers: VPSS and VENC. `openfullhan` is about sensors and ISP, MPP is not
part of it. The `FH_VPSS_*`/`FH_VENC_*` structures have to be gathered from `libadvapi*.so` / `libdsp.so`
(not stripped) and from `ipcam`.

## What is still missing

- **VPSS and VENC structures** — they are not in the OpenIPC headers (see above). This is the main thing.
- **NPU API** (`FH_NNA_*`, 15 names) — neither in the libraries nor in the headers.

Closed 2026-12-20:

- **Toolchain** — OpenIPC has a ready one, exactly for this board, gcc 13.3.0 + musl, 97 MB:
  `https://github.com/openipc/firmware/releases/download/toolchain/toolchain.fullhan-fh8852v200.tgz`
  → `arm-openipc-linux-musleabi_sdk-buildroot/`. The vendor
  `arm-fullhanv3-linux-uclibcgnueabi-gcc 6.5.0` is now needed only for kernel modules.
  Run it in the `openipc-build:24.04` container: the toolchain needs GLIBC 2.38.
- **Float ABI** — there is no choice: all 19 libraries are `soft-float`, `Tag_CPU_name: "ARM v4T"`;
  the stock `ipcam` is hard-float (VFPv4/NEON), but MPP is statically linked into it, so the
  stock `.so` files do not provide the API anyway. The linker does not allow mixing
  (`uses VFP register arguments, <obj> does not`), and the toolchain has no multilib.
  So: the application is built **entirely soft-float**, libc is musl from the toolchain, and it does not
  depend on the stock rootfs. Hence the question "why not install OpenIPC as a whole" — to be decided before
  the whole video pipeline is written.

## Order of work with what we have

1. `FH_SYS_*` — memory and initialization. The best covered part: `libvmm.so` exports
   them directly (`FH_SYS_VmmAlloc`, `FH_SYS_Mmap`, `FH_SYS_VmmGetPaddr_ByVaddr`, …),
   error codes and types come from the headers. The `mmz` map is known (doc/stock-firmware.md → "Memory map").
2. ISP and sensor — the headers are complete (`isp_api.h`, `isp_common.h`, `isp_sensor_if.h`),
   the cv2003 register tables have been extracted.
3. VPSS → VENC — here the structures have to be recovered from the `.so` files and `ipcam`. This is the main
   remaining work; `FH_BGM_*` (motion) is fully covered but did not fit the camera module (section "Motion").

## A note on kernel modules

`bgm.ko` (motion detection) is in `appfs/driver/`, but `load_driver.sh` does **not load it**,
although `ipcam` looks for it (`check_bgm_device`). It is loaded by `sd/start.local.sh`; working with it: section "Motion".

The other modules are loaded by stock in dependency order — see [stock-firmware.md](../../../doc/stock-firmware.md), "Stock kernel modules".
They cannot be rebuilt: `media_process`, `isp`, `enc`, `jpeg`, `nna`, `bgm` are Proprietary.
Curiously, OpenIPC has `vpu.ko` and `media_process_no_sc.ko`, which our stock firmware does not have.

## Analysis of structures from the `libdsp.so` code (2026-12-20)

The `firstframe` probe: the `FH_VENC_*` / `FH_VPSS_*` layout by combining three sources —
names from [`fh_fields.txt`](fh_fields.txt), sizes from [`fh_ioctl.txt`](fh_ioctl.txt),
field order from the disassembly.

### Tool

[`custom/tools/fh_strings.py`](../../tools/fh_strings.py) — adds to the disassembler the things
without which it is unreadable: it expands PC-relative strings (`ldr rX,[pc,#N]` + `add rX,pc,rX`)
and decodes ioctl constants right in the listing.

```sh
arm-linux-gnueabihf-objdump -d --no-show-raw-insn libdsp.so > libdsp.dis
python3 -I custom/tools/fh_strings.py libdsp.so libdsp.dis FH_VENC_SetRCAttr
```

The host `arm-linux-gnueabihf-objdump` is needed because the `objdump` from the OpenIPC toolchain
does not run on this machine (`GLIBC_2.33/2.34 not found` — the same reason as for `gcc`).

**DWARF is useless:** the libraries do have `.debug_info`, but it comes entirely from `libgcc`
(`/home/panzm/works/gcc/...`, `GNU AS 2.32`); there are no vendor structures there — `DW_TAG_structure_type`
occurs 0 times. On the other hand `.symtab` is not stripped: 824 `FUNC` with addresses and sizes, including
the internal `_VENC_*` / `_JPEG_*`, which is where all the work with the structures happens.

### How the `FH_*` layer is built: two levels, not one

The public `FH_VENC_SetRCAttr` **unpacks nothing**: it takes the channel context
(stride **220 bytes**: `((ch*8-ch)*8-ch)*4`, visible from `rsb r3,r4,r4,lsl #3`), gets from it
a **function pointer at offset +48** and jumps there (`bx r5`). The unpacking is done by the
codec-dependent `_VENC_SetRCAttr` — that is the one to read.

Hence the practical conclusion: looking for field layout in the public `FH_*` is useless, they are thin;
one has to look at the internal `_VENC_*` / `_JPEG_*` / `_VPSS_*`.

### `_VENC_SetRCAttr` — the bitrate modes are fully uncovered

`rc_mode` lies **in the first word** of the structure (`ldr r3,[r2]`), followed by a `switch` over the values
**3…14**. Each branch copies the user's fields into the ioctl buffer word by word, and all branches converge
on a single call:

```
_IORW('T',12,108)   == 0xc06c540c   // VENC nr 12, size 108 — matches fh_ioctl.txt
```

The buffer is `sp+4`, writing goes up to `sp+108` inclusive: 104 bytes of structure + channel number = 108.
**The size matched the ioctl table independently** — that is exactly the check that the analysis is correct.

The number of copied words matched the number of names in `fh_fields.txt` for every mode
(`rc_mode` at +0 is copied as a constant, so there is always one more name than there are loads):

| `rc_mode` | mode | words copied | names in `fh_fields.txt` |
|---|---|---|---|
| 8, 4 | `cbr` | 9 | 10 |
| 7, 3 | `vbr` | 13 | 14 |
| 11, 12 | `avbr` / `cvbr` | 15 | 16 |
| 10 | `qvbr` | 15 | 17 |
| 14 | — (17 fields) | 16 | — |
| 6 | — | 13 | — |
| 5 | `fixqp` | 0 (all constants) | 4 |

The counts matching for **all** modes at once is independent confirmation: the names from `ipcam`
and the code from `libdsp.so` describe the same structures.

The branches also revealed the **factory defaults** that are set if a field does not come from the structure:
`ImaxQP`=**34**, `IminQP`=**30**, `PmaxQP`=**32**, `PminQP`=**30**, `IFrmMaxBits`=**2000/4000**,
`I_BitProp`=**10**, `P_BitProp`=**50**, `IP_QPDelta`=**8**. These are ready-made values for
the first run — no need to tune them.

### `FH_VENC_CreateChn` — `enc_type` analyzed

`enc_type` is the first word of `chn_attr`, checked with **bit masks** rather than comparison:

```
tst  r2, #0x14  -> _VENC_QueryChnMem   (H.264 family: h264 / s264)
tst  r2, #0x28  -> _VENC_QueryChnMem   (H.265 family: h265 / s265)
tst  r2, #0x02  -> _JPEG_QueryChnMem   (mjpeg)
tst  r2, #0x01  -> _JPEG_QueryChnMem   (jpeg)
```

The 4/2 split matches exactly the composition of `chn_attr` in `fh_fields.txt` (`h264/h265/s264/s265`
versus `mjpeg/jpeg`). Channel memory is calculated **before** creation, via `*_QueryChnMem`, and
is taken with `buffer_malloc_withname` under the name `"venc-ch%d"` — so the memory cost per channel
can be learned in advance, without creating it. This is directly useful for the question "does 1440p fit
into `mmz=26 MB`" (item 4.3).

### `FH_VPSS_SetChnAttr` — confirmed against the code

The happy path: `ldm r1,{r0,r1}` (8 bytes of the structure) + channel number → 12-byte buffer →
`_IORW('V',8,12)`. This matches what is already recorded in `fh_ioctl.txt`.

### A side finding: a built-in tracer

Every function writes to `/proc/driver/trace` and does a `printf` in its error branches, with templates
`%s(%d): [INVALID_PARAM]%s:%d,need:[%d~%d].` / `%s=null.` / `%s=0.`. The names in them are
**not per field** (`venc-chan`, `vpu-chn`, `venc-ch`) but per checked argument,
so they are no good as a source of field names. They are good, however, as a **source of allowed
ranges** and as a hint when debugging on a live camera: the VPSS channel is checked for `<= 4`,
the VENC channel for `<= 8` (matches `MAX_ENC_CHANNO` 8 from the headers).

### What this approach does not give

The order of fields within a mode is recovered as a mapping "offset in the user's structure →
offset in the buffer", but **a name cannot be assigned to a specific offset unambiguously**: the names
in `ipcam` are stored sorted alphabetically (this is the compiler's string pool, not the declaration
order), so which name belongs to which offset can only be deduced from the meaning
(`bitrate`, `init_qp` etc.) and is checked on a live camera. So the next step is
not further reverse engineering but a **probe on the camera**: set a field, read it back with `Get*`.

## What the probe established on a live camera (2026-12-20)

The probe is [`custom/app/src/plat/firstframe.c`](../src/plat/firstframe.c), run with a single
command: `custom/tools/probe_run.sh`. The MPP libraries are laid out by
[`custom/tools/get_sdk_libs.sh`](../../tools/get_sdk_libs.sh) (pinned to a commit,
checksums in `custom/tools/sdk_lib.sha256`; the `.so` files themselves do not go into git, nor does the toolchain).

The main result: **the OpenIPC libraries work on this camera**. Our soft-float + musl
binary brings up MPP and obtains video memory without depending on the stock rootfs.
This removes the main risk of stage 4.2 — that a foreign SDK would not start at all.

### How to run our own code next to the stock rootfs

The stock rootfs is uClibc, it has no `/lib/ld-musl-arm.so.1` loader, and there is no need
to put it there. The musl loader and `libc.so` are **one file**, so the binary is run like this:

```sh
./lib/libc.so --library-path /mnt/sdcard/probe/lib ./firstframe
```

Everything (MPP libraries + musl) lives on the SD card, the camera's `/lib` is not touched at all.

### Signatures taken from the code and verified by calling

Guessing is not an option: three signatures out of four gave a segfault on the first try.

| Function | Signature | How it was verified |
|---|---|---|
| `FH_SYS_Init_Pre/Init/Init_Post` | `(void)` → `int` | `Pre` and `Init` answer `0` |
| `buffer_malloc_withname` | `(uint32 out[3], size, align, name)` | **works**: `out` = `{paddr, vaddr, size}` |
| `FH_SYS_VmmAllocEx` | `(paddr, vaddr, name1, name2, size, align)` | **TWO strings**, not one |
| `FH_VENC_QueryChnMem` | `(enc_type, w, h, c, *out)` | works for JPEG |

`FH_SYS_VmmAllocEx` takes two names — this is visible both in the code (`Ex64` does `strcpy`
twice: `sp+28` and `sp+44`) and in the kernel log:

```
mmb_alloc(probe, 65536, 0x00000008, 0, test-64k) failed!
```

Calling it with one name (as the name itself suggests) gives a **segfault**: as the second name
the library receives a number and copies it as a pointer. The working route to video memory is
the `buffer_malloc_withname` wrapper, which the SDK itself uses inside `_VENC_SysInit`.

### Video memory: the map matched

```
buffer_malloc_withname(out, 1 MiB, 8, "venc-sys") = 0
   paddr = 0xa2580000     ← exactly the start of mmz (doc/stock-firmware.md → "Memory map")
   vaddr = 0xb6e0c000     ← mapped into our process
```

The kernel confirms the mapping: `remap_pfn_range ... phy:0xa2580, nocached`.
The memory is released when the process exits (after the probe it is `used=0.000MB` again),
so the probe can be run as many times as you like.

### The error codes are not the ones in the header

In `dsp/fh_common.h` the codes are marked `此错误号无效，已经弃用` ("obsolete"), and in practice
a different, packed scheme is indeed used:

```
0x81024087
  ^^         who answered: 0x81 — the driver (ioctl), 0xa0/0xa1 — the library
    ^^       module: 0x02 VENC, 0x09 VPSS, 0x0e ...
      ^^^^   the error itself
```

The low bytes were told apart by trying ioctls on an uninitialized encoder:

| code | meaning (by behavior) |
|---|---|
| `0x06` | parameter is `null` or garbage |
| `0x0f` | channel not created |
| `0x0c` | parameter of the wrong kind (for example, fields swapped) |
| `0x03` | VENC: request rejected (see below) |
| `0x87` | `_VENC_QuerySysMem`: the size is not returned |

This matters for debugging: **an `ioctl` can return `0` and put the error into the output word**.
This is how `QueryChnMem` behaves: `rc=0`, while `out` holds `0x81024003`. Both must be checked.

### Encoder memory initialization: a workaround

`_VENC_SysInit` does three steps:

1. `_IORW('T',1,4)` (`_VENC_QuerySysMem`) — ask for the size,
2. `buffer_malloc_withname(size, 8, "venc-sys")`,
3. `_IORW('T',0,12)` — hand it to the driver.

**Step 1 does not work on this driver**: it answers `0x81024087` for any input and does not touch
the buffer (tried 0, 1, 2, 4, 8, 16, 64K, 1M, 26M, `0xffffffff`). Meanwhile the kernel says:

```
[VENC]hhe_sys_init(1820): [INVALID_PARAM]sys-mem=null.
```

Because of this `FH_SYS_Init_Post` returns an error. **Steps 2 and 3 work**: if we take
the memory ourselves and hand it to the driver, `_IORW('T',0,12)` answers `0`. The buffer layout is
**`[size, paddr, vaddr]`**; the driver rejects the order `[paddr, vaddr, size]` (`0x8102400c`).
That is, the encoder can be initialized bypassing `Init_Post`.

### What runs into the version mismatch

```
library (OpenIPC)   : V1.1.0.P10 (g688cc73)  2021-11-17
drivers (our stock) : V1.1.1 17.0.0 (g5a38f1b) 2022-12-16
hardware            : FH8852V201        ← matches the board
```

The mismatch does not hinder most of the API, but for VENC the ioctl contract has diverged:

| request | answer |
|---|---|
| `QueryChnMem` **mjpeg** 2560×1440 | **819264 bytes (0.78 MiB)** — the real size |
| `QueryChnMem` **jpeg** 2560×1440 | 72 bytes — wrong, see "JPEG snapshots": for 1080p the driver asks for ~1 MiB |
| `QueryChnMem` **h264 / h265**, any resolution | `0x81024003` — rejected |

It was verified that the cause is **not**:
- VENC system memory — after a successful step 3 the answer is the same;
- `viw` (the driver hint `viw_0` = "disable h264") — after `viw_3` the answer is the same;
- the resolution — `640×480` is rejected just like `2560×1440`;
- the power saving mode — after `lowpoweroff` the answer is the same;
- the hardware being busy — there is no stock `ipcam` on the camera, `[HW: not start]`.

The JPEG branch (`_JPEG_QueryChnMem`) goes to a **different** driver (`/dev/jpeg`) and works,
the H.264 branch (`_VENC_QueryChnMem`, `/dev/enc`) does not. So it is precisely the layout of the
VENC structure that diverged between the 2021 library and the 2022 driver.

**The question of 1440p in `mmz` is still open**: hardware JPEG at 2560×1440 asks for 0.78 MiB,
so a frame of that size is not big for the hardware, but the cost of an H.264 channel cannot be
found out this way until the version question is solved.

### The drivers' debug interface — a find that saves time

`enc.ko` has `/proc/driver/enc`, which accepts commands (`hhe_write_proc`), and it prints
the help itself:

```sh
echo help > /proc/driver/enc; dmesg | tail -40    # full list of commands
echo prt  > /proc/driver/enc; dmesg | tail -40    # current encoder parameters
echo lowpoweroff > /proc/driver/enc               # turn off power saving
```

Useful items from the help: `stm_<size>` (stream buffer size), `viw_[0..3]` (width range),
`ref_[chan]_...`, `bkg_[chan]_...`, `exttext_[chan]_[mode]`, `breakpoint_[event]`.
`prt` shows `Stream Pool Size: 3145728`, the QP tables for H.264 and H.265, channel
priorities. **The driver writes errors to `dmesg` in plain text** (`[VENC]hhe_sys_init(1820):
[INVALID_PARAM]sys-mem=null.`) — when debugging, look there first, it is faster
than any reverse engineering.

Hardware state: `/proc/driver/enc`, `/proc/driver/vpu`, `/proc/driver/media_process`
(which also has the hardware version and PTS), `/proc/driver/vmm` (`mmz` usage).

### Devices: there is no `/dev/vpu` on this board

`fh_sys_open_device` checks the devices via `access()` and opens those that exist:
`/dev/vpu` → `/dev/enc` → `/dev/bgm` → `/dev/jpeg`. We have `enc`, `isp`, `jpeg`, `bgm`,
`nna`, `vmm_map`, `vmm_userdev`, while **`/dev/vpu` is absent** (although `/proc/driver/vpu` exists).
That is why `Init_Pre` goes into the `FH_VPSS_SysInitMem` branch. This is not an error.

### Where to go next

1. **Sort out the VENC versions** — this is now the main blocker for `hal_venc_*`.
   Options: (a) find libraries for `V1.1.1`/2022 (OpenIPC has a 2021 build);
   (b) work with `/dev/enc` through our own ioctls, bypassing `libdsp` — the layout is taken from
   `ipcam`, which works normally with this driver; (c) taking the `.ko` files from OpenIPC
   will not work: `vermagic` differs (`ARMv6` versus our `ARMv7 preempt`).
   Option (b) looks viable: the stock `ipcam` is the very model of a correct exchange.
2. `FH_VPSS_SetViAttr` — **the structure is not `ISP_VI_ATTR_S`**: the function copies only
   **8 bytes** from the argument (`[r0]` and `[r0,#4]`) into the `_IORW('V',6,244)` buffer, while `ISP_VI_ATTR_S`
   takes 20 bytes. So the input is something small (looks like a "width,
   height" pair or a pointer + size), not the full ISP structure. This has to be checked
   with a probe before writing `hal_vi_start`.
3. The cv2003 sensor driver is **ours**: the SDK does not contain it, `libisp.so` only declares
   `isp_core_sensor_install`, and the driver is registered through `API_ISP_SensorRegCb(id,
   struct isp_sensor_if *)`. The method table is fully described in `isp/isp_sensor_if.h`
   (with vendor comments), the register tables are extracted into `custom/sensor/cv2003_regs.txt`.
   This also clarified: in `set_flipmirror` **bit 0 is flip (vertical), bit 1 is mirror
   (horizontal)**, so the stock `img_mirror=1, img_flip=1` corresponds to the value **3**.
4. `libispcore.so` requires `__assert` — a name from uClibc, musl only has `__assert_fail`.
   When it comes to the ISP, cover this with our own wrapper on the application side
   (`void __assert(const char*, const char*, int)` → `__assert_fail`) rather than throwing away
   the library. The probe does not need it yet.

## The VENC blocker is removed: it was not about versions (2026-12-21)

A third-party analysis of this same SoC turned up — [`pavliha/fh8852v201-dump`](https://github.com/pavliha/fh8852v201-dump)
(KEVIEW H43 camera, 2024 firmware, decompilation of `ipcam` in Ghidra). Its `VENC_PROTOCOL_V201.md`
removed yesterday's blocker in a single evening, and **the conclusion about a version mismatch turned out to be wrong**:
our 2022 driver accepts exactly the same protocol. The rejections were due to **our** mistake —
a wrong ioctl number and a wrong field order.

> The repository has no license, so we do not take code from it: we use it as a pointer
> and check every layout with our own call on our own camera. Below is only what
> has been verified here.

### The two mistakes that held everything up

| What we did yesterday | How it really is |
|---|---|
| `_IORW('T',1,4)` = 4 bytes, "ask for the size" | **`0xc0085401` = 8 bytes**, `{size, cached}` |
| `QueryChnMem`: `w` in `[0]`, `h` in `[2]`, codec in `[3]` | **`{chan, <out>, w, h, codec}`** — `w`/`h` in `[2]`/`[3]`, codec in `[4]` |

The number `0xc0045401` (4 bytes), which we took from the heuristic table `fh_ioctl.txt`, is
exactly the case its header warns about: "it may contain garbage". Hence the moral:
**check a number from the table against the code of the calling function**, and the size against `(cmd>>16)&0x3fff`.

### What the third-party analysis confirmed independently

It is nice that two independent efforts agreed (we read `libdsp.so`, the author read `ipcam`):
- **`FH_VENC_*` are thin**, dispatching through a per-channel pointer table, the ioctl is one level
  deeper, in the internal `_VENC_*`. In ours the context stride is 220 bytes and the pointer is at +48,
  in theirs it is `g_venc + chan*0xfc`; different builds, but the same design.
- `SetRCAttr` = `0xc06c540c`, 104 bytes, a big `switch` on `rc_mode`, all branches converge
  on a single ioctl.
- `CreateChn` = `0xc01c5403`, 28 bytes.
- The RC defaults **matched in values**: 30, 32, 34, 2000/4000. But our field names were
  taken from the alphabetical string pool of `ipcam` and were therefore assigned ambiguously — their layout
  from decompilation removes precisely this ambiguity (see `fh_venc.h`, the 27-word structure).

### Verified with our own call on our own camera

```
GET_SYS_SIZE  0xc0085401 {size, cached}      -> rc=0, size=3418384 (3.26 MiB), cached=0
SET_SYS_ADDR  0xc00c5400 {phys, 0, size}     -> rc=0
QUERY_CHN_MEM 0xc0145402 {chan,<out>,w,h,cod}-> rc=0
CREATE_CHN    0xc01c5403 {chan,phys,virt,size,w,h,codec} -> rc=0   ← channel created
```

**An H.264 2560×1440 channel is created on a live camera.** `codec` in these two structures is
`0` = H.264, `1` = H.265 (this is NOT the `enc_type` bit mask from `FH_VENC_CreateChn`:
the masks `0x14`/`0x28` live one level higher, in the library).

Note: `SET_SYS_ADDR` takes `{phys, 0, size}`, while yesterday we found by trial
`{size, paddr, vaddr}` — and the driver answered `0` too. So the form "three words, one of
which is the physical address" suits it in both variants; trust the version from the protocol.

### Answer to the stage 4.3 question: 1440p fits with room to spare

The cost was measured with `QUERY_CHN_MEM` on the hardware, not estimated:

| channel | H.264 | H.265 |
|---|---|---|
| 2560×1440 | **6.48 MiB** | 11.76 MiB |
| 1920×1080 | 3.77 MiB | 6.76 MiB |
| 640×480 | 0.63 MiB | 1.07 MiB |

Plus the encoder system memory — 3.26 MiB (one for all channels).

| configuration | used out of 26 MiB | left |
|---|---|---|
| 2560×1440 + 640×480, H.264 (like stock) | **10.37 MiB** | 15.63 MiB |
| 2560×1440 + 640×480, H.265 | 16.09 MiB | 9.91 MiB |

That is, there is **no need** to lower the resolution or recalculate `mem=`/`mmz=` — even H.265 at
1440p fits. The remainder will still take the VPSS, OSD and NPU buffers.

### The full VENC chain (from the protocol, to be checked step by step)

```
GET_SYS_SIZE -> allocate -> SET_SYS_ADDR                        once
QUERY_CHN_MEM -> allocate -> CREATE_CHN                       per channel [verified]
SET_CHN_CONFIG 0xc0485405 (72 bytes)  <- without it the channel does not encode
SET_RC_ATTR    0xc06c540c (104 bytes)
BindVpu2Enc    0xc0104d00 on /dev/media_process {2, vpu_chan, 4, enc_chan}
START_RECV_PIC 0xc0045407 &chan
per frame: GET_STREAM 0xc1a04d05 on /dev/media_process (0xc1a04d06 — with a 100 ms wait)
         RELEASE_STREAM 0xc004540a &chan
on demand: REQUEST_IDR 0xc004540b &chan
```

Important for `hal_venc_get`: **`GET_STREAM` goes to `/dev/media_process`, not to `/dev/enc`**,
and the first word is a **stream type mask** (1 jpeg, 2 mjpeg, 4 h264, 8 h265), **not a channel number**:
one call returns the next frame of any channel of that type, and the channel number comes in the answer
(word 3) — that is what to pass to `RELEASE_STREAM`. PTS is 64-bit in words 10–11, microseconds
(`pts_clk` 1 MHz, matches our `/proc/driver/media_process`). NAL records start at word 12,
4 words each: `{flag, phys, vaddr, length}`. This maps onto `struct hal_frame` (two chunks)
almost directly.

`SET_CHN_CONFIG` (72 bytes) is the step our plan did not have at all:
`{chan, codec(4/8), w, h, w, h, gop, profile(66/77/100 h264, 1 h265), init_qp(<52), fps|frametime<<16, 0...}`.
Without it the channel is created but does not encode and does not bind.

### What else is useful in that repository

- `ISP_BUF_ADDR_PROTOCOL_V201.md`, `ISP_REGISTER_TABLE_V201.md` — the ISP buffer protocol and
  the V201 register tables: will be useful for `hal_vi_start` (item 4.3).
- `sdk/lib/cv2003_driver.c` + `sdk/tests/test_cv2003_bus.c` — a driver for the same cv2003
  sensor and a recorded sequence of 77 I2C operations. There is something to check our register tables
  (`custom/sensor/cv2003_regs.txt`) against.
- `firmware/` — a dump of **2024** firmware (V1.14.48-20240903) with the same `.ko` files:
  one can compare the ioctl tables with our 2022 modules and see what changed.
- The call order of `p_platform_sdk_init` from decompilation: `_media_driver_config` →
  `FH_SYS_Init` → `FH_VPSS_SetViAttr` → `SetChnAttr` → `OpenChn` → `SetVOMode` →
  `API_ISP_MemInit` → `API_ISP_SensorRegCb` → `API_ISP_SensorInit` →
  `API_ISP_SetSensorFmt(0x203)` → `API_ISP_Init` → `API_ISP_SensorKick`.
  This is directly the order for `hal_video_init` + `hal_vi_start`.
- According to their analysis `FH_VPSS_SetViAttr` = `0xc0f4696a`, that is `_IORW('i',106,244)`, while in our
  `libdsp.so` it is `_IORW('V',6,244)`: the size 244 is the same, type/nr differ. Different builds
  of the library; for ours, check our own number. On the other hand this explains yesterday's riddle "takes
  only 8 bytes": their `FH_VPSS_VI_ATTR` is exactly `{width, height}`.

## Tuya IPC SDK: useless for the video pipeline (verified 2026-12-21)

The camera is a Tuya one (the stock `ipcam` contains `tuya p2p rtc sdk version: 0x%x`), so it
[`tuya/tuya-iotos-embeded-sdk-multimedia`](https://github.com/tuya/tuya-iotos-embeded-sdk-multimedia)
looked promising. **Checked — there is no MPP in it at all.** So as not to come back to this:

- **The repository is a showcase, not code.** 17 files: two READMEs, `release_note`, `LICENSE` (MIT)
  and `docs/` with `.docx`/`.xlsx`. The SDKs themselves are `.rar`/`.tar.gz` archives on `images.tuyacn.com`,
  they are not in git.
- **FH8852 is absent from the platform list.** There are only FH8626V100, FH8626 (hard and soft float),
  FH8636, and in `dowload_fac.md` FH8812 and FH8632. These are different, older chips.
  Only the toolchain family matches (`arm-fullhanv3-linux-uclibcgnueabi`) — the same one
  our stock was built with, but that by itself gives nothing.
- **The SDK sits ABOVE the encoder, not below it.** In `Tuya_IPC_SDK_Interface_specification.docx`
  (106 KB of text, 140 `tuya_ipc_*` functions) there is **not a single** mention of `VENC`, `VPSS`, `ISP`,
  `MPP` or a sensor. Video enters the SDK ready-made: `TUYA_APP_Put_Frame` — "send the audio and
  video data that the camera **collects** to the buffer", then `ring_buffer_append_data`,
  and out through `ring_buffer_get_video_frame`. That is, the SDK is a ring buffer, local
  recording, cloud and P2P on top of **already encoded** H.264.
- Limitations that also confirm the conclusion: "Currently, Tuya SDK only supports H.264"
  and "Only the 16:9 video resolutions, namely, 720p and 1080p, are supported". Our stock writes
  **2560×1440** — so the vendor application worked with the Fullhan MPP directly, bypassing these
  limitations, and there is no point looking for an MPP layer in the Tuya SDK.

Conclusion: as a source of information about the Fullhan video pipeline it is empty. Nor do we need it for its purpose:
the camera is private, it does not go to the cloud, and the Tuya services are being cut out anyway (item 4.4).
The only thing worth remembering from this is which layer of the stock firmware belongs to whom:
`FH_*` (MPP, our task) versus `tuya_ipc_*` / `TUYA_APP_*` (transport and cloud, being removed).

## The encoder is fully configured; stuck on capture (2026-12-21)

The whole VENC chain up to `START_RECV_PIC` has been passed — the encoder is configured and waiting for a picture.
There are no frames for an understandable reason: **there is no VPSS on the input**, because the sensor and ISP are not started.
This is not an encoder bug but the next work item (`hal_vi_start`).

### The device opening order is mandatory, otherwise the KERNEL crashes

The most expensive find of this session, out of nowhere:

| When `/dev/media_process` is opened | What happens |
|---|---|
| **before** `SET_SYS_ADDR` | `GET_SYS_SIZE` crashes the kernel: null dereference in `media_query_malloc_stmsize` |
| open while the channel is being configured | `SET_CHN_CONFIG` refuses (`0x81014102`) |
| opened **after** all the configuration | everything works |

```
Unable to handle kernel paging request at virtual address 0000cc34
PC is at media_query_malloc_stmsize+0x20/0x38 [media_process]
LR is at hhe_sys_mem_query+0x24/0x6c [enc]
```

Reproduces reliably, in six lines of code. **The rule for `hal_video_init`:
first everything on `/dev/enc`, open `/dev/media_process` last — only for the sake of
`GET_STREAM`.** The camera survives this oops (the process is killed, `mmz` is released),
but it is better to check such a thing only once.

### `SET_CHN_CONFIG` (`0xc0485405`, 72 bytes) — works

The ranges were obtained by trying values, the field names from the driver messages in `dmesg`:

| field | what was found |
|---|---|
| `codec` (word 1) | **mask**: `4` = H.264, `8` = H.265. This is NOT `0/1` as in `CREATE_CHN` — in two neighboring structures the codec is encoded differently |
| `profile` (7) | only `66`/`77`/`100`; otherwise `[H264]profile(N) not support!` |
| `init_qp` (8) | accepts `0…51` (and even 51); the check is `< 52` |
| frame time (upper 16 bits of word 9) | **must be non-zero**: `[INVALID_PARAM]frame time:0,need:[1~65535]` |

Working set: `{chan, 4, w, h, w, h, gop=25, profile=66, qp=35, 25|1<<16, 0...}`.

### `SET_RC_ATTR` (`0xc06c540c`, 108 bytes) — our layout is DIFFERENT

Here the analysis of someone else's 2024 firmware did not fit us, and it is important to know this:

- ~~only `hw_rc_type = 2` works~~ — **wrong**: 2 is fixed QP, the driver barely checks its
  fields, and the rejections for 0 and 1 came from a wrong layout. For the right one see "H.264 stream" at the end of the file.
  Earlier record: the values 0, 1, 3, 4, 5, 6 give `0x81024003`.
  According to the 2024 analysis there are six modes (0=CBR, 1=VBR, 2=FixQP, 4=AVBR, 5=CVBR, 6=QVBR);
  in our build only one is alive;
- **word 12 is `max_delay`, range 1…60**, and it must be non-zero:
  `[INVALID_PARAM]max_delay:0,need:[1~60]`. In the 2024 layout `min_qp` is in this place.

How this was found out — a technique worth remembering: **the driver names the field itself**
if you feed it an invalid value. Put a deliberately out-of-range value (9999) into each word
in turn and read `dmesg` — that way the names are recovered without any reverse engineering at all.
The very first attempt "by someone else's layout" gave `[INVALID_PARAM]IminQP:2048` — my
`max_i_bitrate` had landed in a QP field, and the error immediately showed that the layout was wrong.

Working CBR minimum: `{chan, hw_rc_type=2, 0, bitrate, 0,0,0, fps_num=25, fps_den=1,
gop=25, 0, 0, max_delay=25, 0...}` — answers `0`.

### What has been verified about capture

- **The cv2003 sensor is alive**: the Chip ID is read over I2C and matches our tables
  (`0x307a = 0x02`, `0x3138 = 0x03`, bus `/dev/i2c-0`, address `0x35`). The hardware is in place.
- **The ISP is not running**: in `/proc/driver/isp` — `Sensor FPS: 0/1`, `Sensor Version:` is empty,
  `ISPP PIC_START Count: 0`, and the resolution is the driver's `1920x1080`, not our 1440p.
- **The VPSS→VENC bind refuses** (`0x81014087` on `0xc0084d00`, `0x81014102` on `0xc0104d00`) —
  naturally: there is nothing to bind, there is no source. The right form of bind will become clear
  once there is a working VPSS channel; our `libdsp` calls `0xc0084d00` with 8 bytes
  `{vpu_chan+1, bind_id}`, where `bind_id` is taken from the channel context, which is filled
  only when the channel is created **through the library** — and we create it with our own ioctl.
  `media_process.ko` complains in the format `{src-obj, chn, dst-obj, chn}`, which speaks
  in favor of the 16-byte form.

### The next step is capture only

The encoder is waiting for nothing but a picture. Needed, in order, from the decompilation of
`p_platform_sdk_init`: `API_ISP_MemInit` → `API_ISP_SensorRegCb` (we register OUR OWN
cv2003 driver per `isp_sensor_if.h`) → `API_ISP_SensorInit` → `API_ISP_SetSensorFmt` →
`API_ISP_Init` → `API_ISP_SensorKick`, plus `FH_VPSS_SetViAttr`/`SetChnAttr`/`OpenChn`.
This is where `libisp.so` will be needed, and with it a wrapper around `__assert` (a uClibc name, musl has
only `__assert_fail`).

## Capture: the sensor driver is ready, stuck on libdsp being incompatible with the driver (2026-12-21)

A cv2003 sensor driver and a wrapper around `__assert` have been written; both blockers named in the previous
section are closed. Capture has still not started: it turned out that **`libdsp.so` from OpenIPC
addresses VPSS with command numbers our driver does not know at all** — and this is no longer
"the structure size diverged" but a different numbering scheme.

### The `isp_sensor_if` structure matched slot for slot

The main thing that removed the risk from the sensor driver: the stock method table
(`cv2003_mipi_sensor_if`, 124 bytes at address `0x5b923c` in `ipcam`) was parsed from the image
in full — **31 pointers, `data` = NULL**, and this is exactly what
`isp/isp_sensor_if.h` from `openfullhan` describes. That is, the vendor header fits our ISP build
without changes; our driver builds against it without a single warning.

### The sensor outputs only 1080p, and "4 MP" is upscaling in VPSS

Analysis of `_media_driver_config` (`ipcam`, `0x30d99c`) showed hardcoded constants for our
`sensor_id`: **the ISP and the VPSS input are set to 1920×1080**, while the stock `venc_width0=2560`,
`venc_height0=1440` is **VPSS channel 2**, which upscales. There are three confirmations:

- `ipcam` has exactly four mode tables `Sensor_Cfg_CV2003_MIPI_1080P{15,20,25,30}`;
- the size registers in them give `0x0780 × 0x0438` = 1920×1080;
- the static `ISP_VI_ATTR_S` (`0x5b8f48`…`0x5b8f90`, 24 bytes each) are also 1920×1080.

These structures were parsed word by word and moved into `custom/sensor/cv2003_regs.txt`. It also
turned out that `u16WndWidth` **is not a width**: it holds the line period in clocks
(5000/3000/2500/5141 by mode, with an unchanged 1920 in `u16PicWidth`).

Conclusion for the plan: there is no point chasing 1440p on the input, it physically does not exist.

### The initialization order — from decompilation, not from guesses

```
FH_SYS_Init
FH_VPSS_SetViAttr(&{width, height})          exactly two words, not ISP_VI_ATTR_S
FH_VPSS_SetChnAttr(chn, &{w,h}) + OpenChn + SetVOMode     per channel (VOMode 1, 5 for the upscaled one)
API_ISP_MemInit(width, height)
API_ISP_SensorRegCb(0, sensor_if)            id is not used
API_ISP_SensorInit
sensor reset via GPIO: 0 -> 10 ms -> 1       done by the board layer, not the sensor driver
API_ISP_SetSensorFmt(0x203)                  FORMAT_1080P25
API_ISP_Init
API_ISP_SensorKick
```

### Sensor registers: checked against someone else's implementation and against live hardware

A third-party driver for the same sensor turned up — [`OpenIPC/openhisilicon#283`](https://github.com/OpenIPC/openhisilicon/pull/283)
(Hisilicon platform, but the same sensor). The comparison gave both confirmation and an important discrepancy.

| what | ours (from the stock `ipcam`) | in the Hisilicon driver | how it was settled |
|---|---|---|---|
| gain | a table of 249 entries, index in `0x3154` | formula `256/(256-c)` | **matched completely**: the formula reproduces all 249 entries of our table, the ends match exactly (`c=0` → x1.0, `c=248` → x32.0). Two independent sources describe the sensor identically |
| exposure time | **inversion**: `exp = VTS_half_lines - 2*intt`, registers `0x304a/49/48` | direct write of `t` | **verified on a live sensor**: after the stock 1080P25 table the sensor has `VMAX=2700`, `exp=6`. The direct reading would give 6 lines out of 1350 — an almost black frame; the inversion gives 1347 lines. The inversion is real |
| frame height | `0x3021/0x3020`, value **×2** (half-lines) | no doubling | **half-lines confirmed**: with VTS=1350 the registers hold 2700 |
| Chip ID | `0x307a`=0x02, `0x3138`=0x03 | `0x3003/0x3002` = `0x2004` | **both are right**, they read at the same time. We check both pairs |

That driver has not been run on hardware ("Not yet run on a CV2003"), and in the related
[`majestic#355`](https://github.com/OpenIPC/majestic/issues/355) people complained of a very dim
picture and then "fixed the inversion of the exposure registers" — exactly the symptom that
the direct reading produces. **There is no need to check exposure against that driver**, ours is verified
by experiment.

### `__assert`: uClibc signature, four arguments

`libispcore.so` is the only one of the 19 libraries that needs `__assert`. musl only has
`__assert_fail`, and **renaming will not do**: in glibc `__assert` takes three arguments, while
`libispcore` passes four. The order was taken from the code and data, not guessed:

```
22330: ldr r3,[pc,#36]   -> "calcParam4InttAdjust"                 function
22334: ldr r1,[pc,#36]   -> "control/aelib/core/ae_ctrl_value.c"   file
22338: ldr r0,[pc,#36]   -> "(act_intt) !=0"                       expression
22340: mov r2,#69                                                  line
2234c: bl  __assert@plt
```

That is, `__assert(assertion, file, line, function)`. The wrapper is `src/plat/uclibc_compat.c`.
**Verified by linking**: `libisp.so` + `libispcore.so` build with our musl binary,
no unresolved symbols remain.

### The main find: ioctl mismatch between the libraries and the drivers

This turned out to be a systemic ailment rather than an isolated case (and exactly what a year ago was
taken for an "MPP version mismatch"). The libraries in the OpenIPC package were built **2021-11-17**
(`libdsp` V1.1.0.P10, `libispcore` V1.1.0.P12), the modules in the camera are from **2022** (`V1.1.1`,
`g873427b`). The structure size is part of the `ioctl` command number, so as soon as a structure
grew, the number stopped matching.

**ISP (`/dev/isp`): eight size mismatches**, all verified by a call on the camera —
the library variant gives `0x80094087` ("unknown command"), the driver variant returns 0:

| what | the library sends | the driver expects |
|---|---|---|
| `GET_CHIP_INFO` | `0x800c6929` (12 B) | `0x80086929` (8 B) |
| `VI_STAT` / mirror | `0x8010690e` (16 B) | `0x8014690e` (20 B) |
| buffer size calculation | `0x802c6926` (44 B) | `0x80306926` (48 B) |
| `CHECK_CORE_STATUS` | `0x40486940` (72 B) | `0x40046940` (4 B) |
| `BUFFER_ADDRESS` | `0x4048693f` (72 B) | `0x4004693f` (4 B) |
| `CORE_RUN` | `0x40046936` (4 B) | `0xc0086936` (8 B) |
| `CLEAR_USER_BUF_INFO` | `0x00006941` (0 B) | `0x40026941` (2 B) |

The cure is **intercepting `ioctl` in our own binary** (`src/plat/isp_ioctl_shim.c`): the libraries
call it through the PLT, and a symbol from the main binary takes priority over libc — so neither
patching the `.so` nor setting `LD_PRELOAD` is needed. Where the driver reads more than the library
allocated, the shim substitutes its own buffer. **Verified: with the shim `isp_core_get_chip_info` no longer
crashes.** The chip info is then read: `0x20102801`, `0x8503` (8503 is a recognizable FH8852).

**VPSS: the mismatch is not in size but in the numbering itself.** `libdsp` sends VPSS commands with
type `'V'` (0x56) to `/dev/media_process`, and this is wrong twice over:

- `media_process.ko` does not accept type `'V'` at all — it only has `'M'` (object bind);
- the VPSS commands live in **`isp.ko`**, with type `'i'`, and their nr are shifted: `FH_VPSS_SetViAttr`
  in the library is `_IOWR('V',6,244)` = `0xc0f45606`, while the driver accepts `0xc0f4696a`, that
  is, `_IOWR('i',106,244)`. This is exactly the number that was in the third-party analysis of the 2024
  firmware — and it turned out to be right for our build too.

The pattern was verified by matching all commands: **`nr_driver = nr_library + 100`,
type `'V'` → `'i'`; 57 out of 62 matched**. The remaining five (`OpenChn`, `GetFramectrl`,
`Set/GetChnApcAttr`, `GetChnGraphV2`) were not found in the parsed table — apparently their
size changed too.

Confirmation on hardware: `0xc0f45606` on `/dev/isp` gives `ENOTTY` (the driver does not know it),
while `0xc0f4696a` gives `0x80094081`, that is, **the command was recognized** and rejected because of state.
The error code here is what tells them apart: `0x4087` — "no such command", anything else — "it exists, but
not now".

### VPSS: libdsp does not open /dev/isp (verified 2026-12-21)

The rule "type `'V'` → `'i'`, `nr += 100`" is correct, but **fixing the number alone is not enough**. A check
on the hardware: after `FH_SYS_Init` only these are open:

```
fd 3  /dev/media_process
fd 4  /dev/enc
fd 5  /dev/jpeg
fd 6  /dev/bgm
fd 7  /dev/bgm
```

`/dev/isp` is **not** among them. The library sends VPSS commands to `fd 0` — its own
uninitialized variable, that is, to the process's stdin. Hence `rc=-1` without an MPP code and
complete silence in `dmesg`: nothing reaches the kernel. The cause agrees with the branch analyzed
earlier: the board has no `/dev/vpu`, and `Init_Pre` goes into `FH_VPSS_SysInitMem`, skipping
the ISP open.

The cure: the shim opens `/dev/isp` itself (lazily, on the first VPSS command) and substitutes
**both the number and the descriptor**. The result is immediately visible from the error code:

| | before | after |
|---|---|---|
| `FH_VPSS_SetViAttr` | `-1` (did not reach the kernel) | `0x80094081` — the command is **recognized** |

`0x80` = driver, `0x09` = ISP module: the exchange with `isp.ko` has started. This is the same discriminator as
before: `0x4087` — "no such command", anything else — "it exists, but not in this state".

Further on it runs into ordering: `vpu_set_chn_attr [isp]` gives an oops (dereferencing what
does not exist yet), that is, the channel must not be configured before the ISP is up. After the oops the camera
is alive, `mmz` is released completely (`free=26.000MB`).

**`API_ISP_Init`: the chain is analyzed to the end (2026-12-21).** It works like this:

1. `isp_core_init` sends `ioctl 0x0000690a` (`nr=10`, **size 0, no direction**) —
   with this command the driver is supposed to return the physical addresses of the registers;
2. **the driver does not know command `nr=10`** — its table has `nr=9` and `nr=15`, and exactly
   the tenth is missing, like the five VPSS exceptions (the driver table is parsed completely:
   95 commands of type `'i'`; the numbers are assembled by a `movw`+`movt` pair, so a search for
   eight-digit literals does not find them);
3. the structure with the address is not filled, garbage remains in it;
4. `isp_mmap` first tries `mmb` (video memory) — `do_mmap_pgoff(..., 4191981568, ...)`
   = a request for 4 GiB, answer `0xFFFFFFF4` (`-ENOMEM`), the log says `mmb remap error: Out of memory`;
5. then it falls back to `/dev/mem` with offset `0x438` = **1080**, that is, the frame height
   instead of an address → `EINVAL`, `mmap` requires a multiple of 4096;
6. `isp_core_init` closes the device, `API_ISP_Init` returns `-3003`.

The register addresses are hardcoded in `libispcore` as constants and **map normally on the hardware** —
verified with the `memtest` probe:

```
off=0xe8400000  len=8960   ispp_reg          ok
off=0xe8500000  len=40960  second block       ok
off=0x438       len=8960   as the library sends it   Invalid argument
```

That is, neither the kernel nor `/dev/mem` nor permissions are to blame: only the unaligned offset fails.

**The garbage is always in the upper halfword, the lower one is correct.** Summarized in a table:

| from where | value | low | high |
|---|---|---|---|
| `do_mmap_pgoff` | `0xf9dc9000` | `0x9000` (36864) | `0xf9dc` |
| `mmb_alloc` #1 | `0x1c809100` | `0x9100` (37120) | `0x1c80` |
| `mmb_alloc` #2 | `0x214c9100` | `0x9100` (37120) | `0x214c` |
| `GetBuffSize` 1920×1080 | `0xfbee7f00` | `0x7f00` | `0xfbee` |
| `GetBuffSize` 640×480 | `0xfbd01800` | `0x1800` | `0xfbd0` |

The lower halfword is stable (36–37 KiB — a plausible ISP statistics buffer), the upper one
is different every time. Sign extension does not explain this (the upper part would then be `0xffff`
in all of them) — this is a read of uninitialized memory.

**Conclusion: what needs fixing is not the sizes but the missing command `nr=10`.** While it does not answer,
everything else is a consequence. Options: (a) find its current number in the driver (for VPSS
the rule was `+100`, here `nr=110` exists, but the size and direction differ — check by
calling); (b) fill in the register address ourselves, since both constants are known.

### `isp_core_init`: the point of failure is found (2026-12-21)

The function is analyzed in full: 213 instructions, 27 calls. The order of steps after mapping the
registers is `isp_core_alloc_buf_addr` → `ioctl(nr=39)` → `isp_core_system_reset` →
`common_init` → `isp_startup` → `isp_module_bypass` → `stat_init` → `Fifo_Init` →
mutexes → `isp_core_set_init_flag`.

**`LINE:710` says nothing about the cause**: it is a hardcoded number in the text of the common exit
(address `0x121d0`), not the place of the failure. Two branches go there **silently** — after
`isp_core_alloc_buf_addr` (`0x1207c`) and after `common_init` (`0x1210c`).

The failing step was established by intercepting three functions (all `GLOBAL`, intercepted like `ioctl`):

```
isp_trace: isp_core_alloc_buf_addr(0xbee83c68, 1920, 1080) = -1610072053 (0xa008400b)  <-- FAILURE
```

`common_init` and `isp_startup` do not appear in the trace at all — it never gets to them.

**The library diagnostics go to `stdout`, not `stderr`.** Because of this they went unseen for a long
time; both streams must be filtered. The real message:

```
isp_core_alloc_buf_addr(509): isp core init not get enough buffer.
```

The failure mechanism in the code (`0x18028`):

```
1805c:  bl  Buffer_TotalSizeCacluate   <- how much is NEEDED
18060:  ldr r3, [r5, #8]               <- how much there IS (our reference from isp_core_get_buf_size)
18068:  cmp r0, r3
18070:  bhi 1835c                      <- more is needed -> "not get enough buffer"
```

`Buffer_TotalSizeCacluate` calculates from a global table of module sizes, which
`Buffer_ModuleBufferSizeCacluate` fills with `ioctl` requests — that is, from garbage,
since the driver does not know some of the commands. Hence a requirement that is certainly larger than the reference.

The four `ioctl`s inside `alloc_buf_addr` (`0x40786904`, `0x40016920`, `0x80786905`,
`0x40046933`) **match** the driver table — they are not the problem.

#### What was checked and ruled out (2026-12-21)

The module size table is filled by three commands, and **all three succeed**
(`ISP_SHIM_TRACE_TBL=1`):

```
isp_tbl: nr=33 (0x40016921) = 0
isp_tbl: nr=38 (0x80306926) = 0      <- the size is fixed by the shim, 44 -> 48 B
         data: 00000001 00000001 00000001 00000000 00000000 00000001
                 00000001 00000000 00000002 00000001 00000002 00000100
isp_tbl: nr=58 (0x4004693a) = 0
```

The data is meaningful: `nr=38` returns **module enable flags** (ones and zeros), not
sizes; `nr=58` is a write command. The driver returns nothing corrupted. The theory "the rejected
`ioctl`s are to blame" **was not confirmed**.

A floating-point ABI mismatch is ruled out too: neither `libispcore` nor our probe
has `Tag_ABI_VFP_args` — both sides are soft, the arguments are in `r0`–`r3`. (The `Tag_FP_arch: VFPv2` tag of the
probe comes from the static parts of musl and does not affect argument passing.)

An observation that narrows the search: `Buffer_TotalSizeCacluate` and `isp_core_get_buf_size` give
**one and the same lower halfword** — `0x16503100` and `0xcd5a3100`. This is consistent with
the second being a wrapper over the first. But `0x3100` = 12544 bytes is not the true size:
there is neither a direct nor a multiple relation to the reference 3 088 384 (ratio 246.2, not an integer; multiplying
by 64…4096 does not give the reference). That is, the whole calculation is corrupted, not just the upper half —
the rule "the lower halfword is correct" is definitively untenable.

#### What must not be done: clamping `Buffer_TotalSizeCacluate` to the reference

Verified the expensive way. Substituting its result with 3016 KiB took `alloc_buf_addr` further, after
which **the camera hung hard**: ping with losses and duplicates, all ports closed,
the watchdog did not trigger, a power cycle was required.

The reason: the library calculates the number of buffers from its own table independently. Telling it "there is
enough room" without fixing the table itself means allowing it to lay out buffers at addresses
beyond the allocated area and write into foreign memory. In this sense the `not get enough buffer` refusal is
**a protection, not an obstacle**. The interception is kept in the code, but only as diagnostics
(`ISP_SHIM_TRACE_INIT`), without substitution.

### Bypassing the allocation with the reference layout (2026-12-21): works, but incomplete

The implementation is `src/plat/isp_alloc_shim.c`, enabled with `ISP_SHIM_ALLOC=1`. It replaces
`isp_core_alloc_buf_addr`: allocates the reference 3016 KiB via `buffer_malloc_withname`,
lays out the descriptors in `isp_core` and calls the real `isp_core_set_addr_to_reg`.

What matched:

- **`isp_core` is exported** as a GLOBAL variable, 10904 bytes. All the needed offsets
  are inside it: `0x1338`/`0x133c` (register mappings), `0x13d4`, `0x1404`, `0x1500`,
  `0x1514` (buffer descriptors);
- `__get_phy_addr(p)` is simply `*(uint32*)p`, that is, a descriptor begins with the
  physical address, just as `buffer_malloc_withname` returns it (`{paddr, vaddr, size}`);
- `isp_core_set_addr_to_reg` distributes the addresses over **17 registers** in both mappings:
  `0xdc`, `0xe4`, `0x430`, `0x438`, `0x440`, `0x504`, `0x554`, `0x71c`, `0x804`, `0x854`,
  `0xa00`, `0xb10`, `0xd04`, `0xe40`, `0xe44`, `0xe48`, `0xe4c`;
- the four `ioctl`s inside `alloc_buf_addr` (`nr=4` 120 B, `nr=32`, `nr=5` 120 B, `nr=51`)
  match the driver table.

Result on the hardware:

```
isp_alloc: isp block allocated: paddr=0xa2880000 size=3088384 (3016 KiB, stock reference)
isp_alloc:   [0x13d4] paddr=0xa2880000 size=339968
isp_alloc:   [0x1404] paddr=0xa28d3000 size=684032
isp_alloc:   [0x1500] paddr=0xa297a000 size=1372160
isp_alloc:   [0x1514] paddr=0xa2ac9000 size=692224
isp_alloc: isp_core_set_addr_to_reg() = 0
```

The "not get enough buffer" refusal is gone, `API_ISP_Init` no longer returns `-3003`, and
`/proc/driver/isp` showed `Detect frame size: 6348x1350` instead of `0x0` for the first time — the same
size as in the working stock.

**But further on `isp_core_init` crashes with a `segfault`** in the next steps. The camera is intact: the crash is
in userspace, the kernel is silent, `mmz` is released completely (unlike the substitution of
`Buffer_TotalSizeCacluate`, which hung the kernel).

The reason is clear: the real `alloc_buf_addr` fills in `isp_core` not four descriptors but
a whole array — the number of buffers comes from `Buffer_GetBufferNum`, and we set the shares between them
at random (by how often the address is mentioned in `set_addr_to_reg`). The next steps read fields
that we did not fill.

### Bypassing `libispcore`: what was established before starting (2026-12-21)

**The reference `ioctl` sequence cannot be captured from stock in the usual way.**
Verified:

- ~~`ipcam` is fully static~~ — **WRONG, corrected.** `readelf` shows an
  `INTERP` segment (`/lib/ld-uClibc.so.0`) and 32 dynamic section entries, 8 of them
  `NEEDED` (`libpthread`, `libm`, `libdl`, `librt`, `libstdc++`, `libresolv`,
  `libgcc_s`, `libc.so.0`). That is, `LD_PRELOAD` does work on it IN PRINCIPLE, and
  `ld-uClibc.so.0` supports this variable (the string is in the loader itself).
  The earlier refusal (`can't load library 'libc.so'`) had a different cause: we were feeding
  a `.so` built for **musl** to an image dynamically linked against **uClibc 0.9.33.2**.
  Interception needs either a uClibc toolchain (there is none on the system) or
  a `.so` with no libc dependency at all (bare system calls);
  the interceptor `src/plat/ispspy.c` is so far built against musl and is therefore only good
  for our probes. **But for ISP registers intercepting ioctl is useless in any
  case:** stock writes them with ordinary stores into `mmap(/dev/mem)`, without a system
  call per write — there is nothing to trap;
- there is no `strace` on the camera (`applet not found`), `ftrace` is not built into the kernel
  (`/sys/kernel/debug/tracing` is empty);
- the driver's `trace_on` prints PWM activity and `remap_pfn_range`, but **not `ioctl` numbers**.

On the other hand `trace_on` gave the **memory map of the working stock** — a second independent confirmation of the
reference:

| block | phys. address | size |
|---|---|---|
| `vpu-sys` | `0xa2580000` | 88 KiB |
| `vpu-ch-0` | `0xa2596000` | 4560 KiB |
| `vpu-ch-1` | `0xa2a0a000` | 2028 KiB |
| `vpu-ch-2` | `0xa2c05000` | 580 KiB |
| `venc-sys` | `0xa2c96000` | 2572 KiB |
| **`isp`** | **`0xa2f20000`** | **3016 KiB** |
| `venc-ch-0` | `0xa3212000` | 6640 KiB |
| `venc-ch-1` | `0xa388e000` | 896 KiB |

The `isp` block = 3 088 384 bytes, exactly as in `/proc/driver/vmm`.

**No V1.1.1 libraries were found publicly.** Checked in OpenIPC/firmware:
there are directories only for `fh8626`, `fh865x`, `fh8852v100` and `fh8852v200` — there is no separate one for **v201**
(our chip), hence our V1.1.0.P12 from the v200 package. The package
`fullhan-opensdk` pulls `openipc/openfullhan`, but that only has headers and sensor
drivers (`galaxycore_gc4653`, `imagedesign_mis4001` — **`cv2003` is not among them**),
there are no ISP sources, and `version.h` is zeroed (`v0.0.0`).

The search by line number that helped in `libispcore` does not work in `ipcam`: the message is the same
(`%s(%d): isp core init not get enough buffer.`), but the line number differs — the sources are from another
branch. The section table is cut out of `ipcam`, there are no symbols, the size is 5.9 MiB.

### The reference from the stock ipcam (2026-12-21)

Stock is started directly, bypassing `run.sh` (which does a `reboot` after `ipcam` exits):

```sh
cp /usr/app/bin/ipcam.lzma /tmp && cd /tmp && lzma -d ipcam.lzma && chmod +x ipcam
./ipcam &            # to stop: kill -9
```

With stock running **frames are flowing**: `ISPP PIC_START Count: 3758`, `Sensor FPS: 24.92`,
`Detect input size: 1920x1080`. Meanwhile there is **not a single** `mmb_alloc ... failed` in `dmesg`.

`/proc/driver/vmm` gives the full memory layout of a working system:

| block | size | purpose |
|---|---|---|
| `vpu-sys` | 88 KiB | VPSS system buffer |
| `vpu-ch-0` | 4560 KiB | channel 0 |
| `vpu-ch-1` | 2028 KiB | channel 1 |
| `vpu-ch-2` | 580 KiB | channel 2 (upscale) |
| `venc-sys` | 2572 KiB | encoder system buffer |
| **`isp`** | **3016 KiB** | **ISP buffers — our reference** |
| `venc-ch-0` | 6640 KiB | encoder, channel 0 |
| `venc-ch-1` | 896 KiB | encoder, channel 1 |

19.9 MiB of 26 in total. The ISP at 1920×1080 needs **3 088 384 bytes** (754 pages).

**The rule "the upper halfword is garbage" failed the check against the reference.** It gave 12…60 KiB,
that is, 50–250 times less than needed; neither `low16` nor `low24` gives 3 088 384 in any
of the seven observations. The allocator accepted such a size and the `isp_malloc` refusals disappeared, but on
real frames the buffers would not have been enough — keeping such a "fix" would be worse than an explicit error.
Now the shim substitutes the stock reference, and for other resolutions scales it by area, honestly
reporting this (we do not have the vendor formula).

**Why the versions differ.** There are no stock `.so` files on the camera at all: `/usr/app/lib` holds
a single README, and `ipcam` is statically linked. Inside it is ISP **V1.1.1 17.0.x**,
whereas our libraries from OpenIPC are **V1.1.0.P12**. These are different SDK branches, hence
the mismatch of `ioctl` numbers, because of which `Buffer_ModuleBufferSizeCacluate` does not get
the module sizes and calculates from garbage.

A curious consequence: the strings `SET_USER_SPECIAL_FLAG` and `real_pic_size` are **not in the stock `ipcam`
at all** — the function `isp_core_set_ispp_real_pic_size` does not exist in its branch. That
is, the `nr=70` blocker is not "the driver lost a command" but "our library sends a command that
never existed in this version of the hardware".

### Intercepting `isp_core_get_buf_size` (2026-12-21): ISP memory started working

There was no point in intercepting `API_ISP_GetBuffSize`: `API_ISP_MemInit` does **not call** it.
Both functions are thin wrappers over `isp_core_get_buf_size` from `libispcore`, and the size
gets into the descriptor straight from it:

```
libisp, API_ISP_MemInit (0x5a84):
   5af4:  bl  isp_core_get_buf_size    <- size in r0
   5b1c:  str ip, [lr, #8]             <- into the descriptor, field +8
   5b20:  bl  buffer_malloc_withname
```

Field `+8` is exactly what `isp_malloc` (0x124f0) takes as the pool size. The symbol
`isp_core_get_buf_size` is declared **GLOBAL**, so it can be intercepted by the same technique as
`ioctl`: our own function in the main binary, the real one via `dlsym(RTLD_NEXT)`.
Implementation: `src/plat/isp_bufsize_shim.c`.

Result: **the `isp_malloc` errors disappeared from the log, `dmesg` is clean** — only successful
`remap_pfn_range`. ISP memory allocation no longer breaks.

Where the garbage came from is now known exactly. `isp_core_get_buf_size` → `Buffer_TotalSizeCacluate`
(0x17ee8) reads **two** structures: a buffer with the buffer counts (which `Buffer_GetBufferNum`
fills completely, all 16 words — verified) and a global table of module sizes,
which `Buffer_ModuleBufferSizeCacluate` fills with `ioctl` requests to `/dev/isp`.
The driver does not know some of these requests — hence the garbage in the total.

**A check of all ISP commands sent during a run** (16 of them, 4 differ):

| command | nr | size | verdict |
|---|---|---|---|
| `0x802c6926` | 38 | 44 B | the driver expects 48 B — **fixed by the shim** |
| `0x800c6929` | 41 | 12 B | the driver expects 8 B — **fixed by the shim** |
| `0x0000690a` | 10 | 0 B | unknown to the driver — **worked around by substituting the addresses** |
| `0x40046946` | 70 | 4 B | unknown to the driver — **remains a blocker** |

The other 12 match exactly.

The "+100" rule that helped with VPSS **does not work** here: for the candidates (`nr=110`, `nr=170`)
neither size nor direction matches — the library sends `dir 0/1`, while all candidates are
`dir 3`. And brute force crashes the kernel, so the number will have to be found another way.

On a `nr=70` refusal the library does not give up at once: `isp_core_set_ispp_real_pic_size` (0xd4f8)
goes into a fallback branch and opens `/proc/driver/trace`. This is **diagnostics only**
(on the camera the file answers `Media Mem Trace Not Create!`), after which the error is still
returned upward — the branch is not a workaround.

**`API_ISP_MemInit` asks for the impossible.** In `dmesg`:
`mmb_alloc(isp, 558665984, 0x00010000, 0, )` — 533 MiB with a 26 MiB pool, the name is empty. From
run to run the number changes (456 MiB, then 533 MiB) with the same arguments, while the low
16 bits coincide: `0x1C80_9100` and `0x214C_9100`. That is, **the lower half of the size
is calculated, the upper is overwritten with garbage**; `0x9100` = 37120 bytes looks plausible for
an ISP statistics buffer (these are not frames: a 1080p frame in NV12 is 3 MiB).

There is no point checking the signature: `API_ISP_MemInit(FH_UINT32 width, FH_UINT32 height)` in
`isp_api.h` matches our prototype exactly, there is no garbage from the stack. `API_ISP_GetBuffSize`
without `FH_SYS_Init` returns the same "addresses instead of sizes"
(`0xFBD0_1800`…`0xFC0A_3800` at 640×480…2560×1440 — a spread of 4 MiB for a 12-fold difference
in resolution), so calling it separately is useless.

### What not to do: try nr values one after another

An attempt to scan `nr` from 0 to 255 for type `'i'` ended in a **kernel oops** at
`nr=102` (which returned 0, that is, it managed to do something). The camera survived, `mmz`
was released, but the technique is unusable: numbers must be taken from analyzing the `.ko`, and checked
one at a time. It also turned out that `nr` 84…99 answer `0x80254007` — this is a different group
of commands, not VPSS.

### What remains before the first frame

1. **Complete the substitution table for VPSS** — with the same shim that already works for the ISP:
   add the rule "type `'V'` → `'i'`, `nr += 100`" and check the five exceptions one by one.
   This is the only real blocker; everything else is ready.
2. `API_ISP_MemInit` separately: it currently fails in `isp_mmap` while trying to map
   `phyAddr=0xe8400000` — an address **outside** our `mmz` (`0xa2580000`…`0xa3f7ffff`).
   Looks like a consequence of the same mismatch (the address is obtained with a command that did not go through),
   so check it after item 1, not before.
3. The built-in test pattern generator: `/proc/driver/isp` has the command
   `colorbar_[fps]`. It can be used to check the ISP → VPSS → VENC pipeline **without the sensor** and
   separate "capture does not work" from "encoding does not work". Worth doing before debugging AE.

### Tools

- `custom/app/src/plat/viprobe.c` — capture probe (its own `main`, target `viprobe`).
- `custom/app/src/plat/cv2003_sensor.c` — sensor driver.
- `custom/app/src/plat/isp_ioctl_shim.c` — `ioctl` number substitution.
- `custom/app/src/plat/uclibc_compat.c` — `__assert`.
- `custom/tools/gen_sensor_regs.py` — generates headers from `custom/sensor/*.txt`
  (target `make sensor-regs`, freshness check `--check`).
- `custom/tools/probe_run.sh [probe] [host] [-- arguments]` — uploads and runs;
  it takes the list of `.so` from the binary itself rather than guessing.

## Our own ISP on top of `/dev/mem`, following the stock scheme (2026-12-21)

The dead end with the nine areas of `isp_core_get_buffer_address` was bypassed not by guessing addresses
but by dropping `libispcore`: the stock application drives the ISP **directly**, and this scheme
is reproduced in our own code.

### How the ISP works in stock

```
mm_init()                      open("/dev/mem", O_RDWR|O_SYNC)        // flags 0x1002
isp_mmap(phys, &dst, len)      mmap(NULL, len, RW, MAP_SHARED, fd, phys)
isp_core_init                  isp_mmap(0xe8400000, ..., 0x3240)     // EXACTLY once
Ispp_Init / Ispf_Init          direct register writes at offsets from the result
pkg_init / Isp_SetMode / Chip_Adapt_Init / Copy_Ispp2Pkg / Copy_Ispf2Pkg — stubs (bx lr)
```

The pointer to the mapping is at `isp_core+0x1378`; both `Ispp_Init` and the loop in its tail
fetch it the same way (`ldr r3,[r5,#0x378]` with `r5 = isp_core+0x1000`). The full
startup sequence is in `isp_core_resume` (0x354e30).

`Isp_PkgEnable` starts the pipeline, three writes: `[0x100]=4`, `[0x34]=5`, `[0x100] |= 1`.

Geometry (`IspInPicCfg` → `SetInputPicSize` / `SetIspPicSize` / `SetIspPicCut`):
the size is encoded as `(h-1)<<16 | (w-1)`, cropping with the same word without subtracting one.
Registers: input `0x130`/`0x144`, output `0x138`/`0x14c`/`0xd0`, cropping `0x134`/`0x148`.

### Where the numbers come from

`custom/tools/gen_isp_regs.py` executes the straight-line part of the ARM code of `Ispp_Init` and
`Ispf_Init` in an emulator (mov/movw/movt/orr/add/ldr-literal/str) and collects
"offset → value" pairs: the compiler spread the constants over `movw`/`movt` pairs interleaved
with `str`, they cannot be written out by hand. Two curves lie in `.rodata`, their addresses in `.got`
(gamma `.got[0x658]` → 0x547a64, 128 words; LTM `.got[0x80c]` → 0x547c68, 80 words);
the generator checks that they are monotonic and fails if the address or length is wrong. Important:
the file offset is computed **from the section table**, not as `va-0x10000` — `.got`
and `.rodata` have different bases, and it is easy to get this wrong (which happened at first: the slot read
as zero).

The result is `src/plat/isp_regs_stock.h`, 639 registers, all within `0x3240`. It is not edited
by hand; the `ispown` build checks by itself that it is up to date (`--check`).

### What is confirmed on a live camera

| check | result |
|---|---|
| `devmem 0xe8400000` | `0x5A542093` — the registers answer, this is the revision ID |
| area in `/proc/iomem` | **absent** — the driver did not claim it, `mmap` succeeds |
| `mmap(0xe8400000, 0x3240)` | works, the ID is read from the mapping |
| `[0x130]` before any actions | `0x0437077f` = 1920×1080 — **matched the formula bit for bit** |
| driver version | `V1.1.1 17.0.1` — the same branch as stock, not our P12 |
| writing 639 registers | camera alive, `dmesg` clean, zero conflicts and resets |
| gamma curve `0x694…0x890` | landed **bit for bit**: `0x03000000`, `0x03FE037B`, …, `0xFDFCFBF1` |

The geometry written by the driver before us coinciding with the formula derived from stock is
independent proof that both the register base and the encoding were worked out correctly.

### What a full run showed (pipeline start)

```
isp: ispp_init_regs   22 of 22 accepted
isp: ispf_init_regs   157 of 169 accepted, 10 with masking, 2 not accepted
isp: isp_gamma_regs   128 of 128 accepted
isp: isp_ltm_regs     0 of 320 accepted (inactive area)
isp: pipeline started (ctrl 0x00000005, mode 0x00000005)
```

The camera is alive, `dmesg` is clean, zero resets and conflicts. All 12 mismatches in the live
area are **field widths**, not errors:

| register | written | in hardware | what it is |
|---|---|---|---|
| `0x514`…`0x520` | `0x3ffffbff` | `0x0fff0bff` | fields are 12-bit, stock writes 14-bit ones |
| `0x0a78` | `0x3ff3ff11` | `0x00000011` | upper fields are read-only |
| `0x0250` | `…3983` | `…3982` | the lowest bit is hardware-controlled |
| `0x0414`, `0x055c`, `0x0590`, `0x0c74` | — | truncated | the same, narrower fields |
| `0x02a8`, `0x05a8` | `2`, `0x3e6` | `0` | apparently read-only |

In all four registers `0x514`…`0x520` exactly the bits `0xf000` of each
halfword are lost, that is, a mask of `0x0fff` instead of `0x3fff` — a pattern, not an accident.
This is expected: stock is built for ISP 17.0.x, ours is revision V201, and some fields are narrower.
There is no need to fit values for them — the hardware truncates the excess itself.

### Does not matter: the inactive area from 0x1600

Offsets **up to 0x1400** inclusive accept writes; from `0x1600` onward the registers
read as zeros and do not hold values. The whole LTM table falls into this
(`0x1a40`, `0x1b80`, `0x1cc0`, `0x1e00`, 320 entries out of 639). Meanwhile gamma
(`0x694…0x890`) lands completely, so the mapping boundary is not the issue.

Checked and ruled out:
- not a parsing error: in stock `r3` in the loop is the same pointer to the mapping as at the
  beginning of `Ispp_Init` (both `ldr r3,[r5,#0x378]`);
- no pipeline start is needed: after `[0x100]=4; [0x34]=5; [0x100]|=1` the area is just as dead;
- not clocking: `isp_aclk` and `pix_clk` are both on (214 MHz, `enable_cnt=1`,
  `/sys/kernel/debug/clk`);
- not field width: dead registers return exactly 0, whereas live ones with incomplete
  width mask (`0x12345678` → `0x12045678` at `0x1000`).

**And it does not matter.** A check of the whole stock by the register pointer (`ldr rX,[rY,#0x378]`)
gave an exhaustive answer: the working ISP fits into `0x0…0xeb0`. That is about a hundred
functions — `isp_core_set_*`, `stat_*`, all `*_ctrl_run`, `SetIspPicSize`, `isp_teardown`;
the maximum offset belongs to `cie_ctrl` (`0xeb0`). **Not one** goes beyond `0x1400`, and nobody
ever reads from the `0x1a40+` area — only that very loop writes there. The stock LTM
function itself, `Ispp_Statltm_SetLogTab`, is an empty stub (`bx lr`).

So writing LTM affects nothing in the working firmware: it is a vestige. The table
is uploaded so as not to diverge from stock, but its non-acceptance is not counted as an error.

### What must not be done: trying physical addresses via devmem

A `devmem` loop over `0xe8404000…0xe8600000` in search of other windows **hung the camera
hard**: ping disappeared, SSH closed, the watchdog did not help, a power cycle was
required. Accessing an address with no device behind it on this bus returns neither an error nor
`0xFFFFFFFF` — it simply never completes. The same rule as with `ioctl` numbers:
take addresses from analyzing the `.ko` and stock, check them selectively and one at a time.

### What this gives

`ispown` links with no vendor library at all — 17 KB, libc only.
It needs neither `libisp`, nor `libispcore`, nor the `__assert` wrapper, that is,
the P12 versus 17.0.x version mismatch stops being an obstacle for the ISP.
Tools: `src/plat/isp_core.c` (implementation), `src/plat/ispown.c` (probe,
steps `--regs-only` / `--no-sensor` / full), `custom/tools/gen_isp_regs.py`.

## Joining our own ISP with the sensor driver (2026-12-21)

`src/plat/isp_sensor.c` brings up the sensor without `libisp`: the vendor `API_ISP_SensorInit` /
`SetSensorFmt` / `Init` / `SensorKick` are analyzed from stock and replaced with direct calls to the
`struct isp_sensor_if` hooks. What each wrapper does:

```
API_ISP_SensorInit   -> sensor->init()
API_ISP_SetSensorFmt -> sensor->set_sns_fmt(format)
API_ISP_Init         -> get_vi_attr, isp_core_set_mode(h), isp_core_init(attr,w,h)
API_ISP_SensorKick   -> sensor->kick()
```

The order of the chain is the stock one (`isp_core_resume`, 0x354e30): sensor `init` → GPIO reset →
`set_sns_fmt` → ISP registers → `ioctl 0x6919` → `Isp_PkgEnable` → `kick`.

### Findings on the stock cv2003 driver

The stock driver table is at `0x5b923c` (124 bytes, 31 pointers). Analyzing it gave
two things we did not have:

1. **The stream is enabled by `0x3141 = 1`, not `0x3000`.** The stock `set_sns_fmt` at its very end
   does `usleep(10000); Sensor_Write(0x3141, 1)` (address 0x386810). We had no write to
   `0x3141` at all — fixed.
2. **The stock `kick` is an empty stub** (`mov r3,#0; bx lr` at 0x386f20): the whole startup
   happens in `set_sns_fmt`.

Also: the stock `get_sensor_attribute` answers to a **single** name, `"WDR"` — it knows neither
`VI_POL`, nor `lane_num`, nor `fps`, so the ISP does not get them from the sensor.
Its `get_vi_attr` reads the mode parameters from a table of 20 bytes per entry (pointer `0x7ac1bc`,
filled at runtime — cannot be extracted statically).

### We deliberately do not touch the VI registers

In the whole stock exactly one function writes `0x1a4`/`0x1a8`/`0x1ac`/`0x1b0`,
`isp_core_set_vi_gen_cfg`, and **nobody calls it**: the only path to it,
`API_ISP_SetViGenCfg`, is not called anywhere. That is, stock gets frames without ever having
written them — `isp.ko` itself brings up reception from MIPI. Analyzing it is still useful, the formulas are:
`[0x1a4] = 0x80000000 | (w-x0) | ((h-y0)<<16)`, `[0x1ac] = ((10*w/8)<<16) | 1`
(10/8 means RAW10), `[0x1b0] = 1` last; `ioctl 0x8014690e` is needed there **only**
for a one-frame pause: the frame rate is read from its 20 bytes and turned into
`usleep((1000/fps+1)*1000)`.

### State: no frames, the MIPI receiver is silent

| what | state |
|---|---|
| sensor over I2C | answers, Chip ID `0x2004` |
| 1080P25 table | written, reads back (`0x3300=03`, `0x3422=bf`, `0x3148=64`) |
| frame height | `0x0a8c` = 1350 lines, VTS matched |
| stream registers | hold: `0x3000=0`, `0x3141=1` |
| `cis_clk_out`, `mipi_dphy_clk` | 24 MHz each, enabled |
| `isp_aclk`, `pix_clk` | 214 MHz, `enable_cnt=1` |
| `ioctl 0x6919`, `0x6910` | succeed, rc=0 |
| **`/proc/driver/mipi`** | **all counters are zero, no reaction to stream on/off** |
| **`/proc/driver/isp`** | **`Detect input size: 0x0`, all `PIC_START/END` are zero** |
| `dmesg` from MIPI | not a single error — the receiver is simply not started |

Our own part meanwhile behaves cleanly: not a single oops, not a single software reset of the ISP
during a run.

### Checked and ruled out

- **The second block `0xe8500000`** (len 40960, answers with the same ID, holds live data):
  the stock ipcam **does not use it at all** — the word `0xe8500000` occurs in the image
  once at an unaligned address, that is, these are random bytes, while `0xe8400000`
  is built with `movw`/`movt`. The block comes from `isp_core_get_buffer_address` of our
  P12, that is, it is a dead end of the same branch, not a missing link.
- **`/proc/driver/mipi` commands**: `mipi_parse_cmdline` is called from `mipi_proc_writre`
  (not from parsing the kernel command line, as the name suggested), but the only
  command in the string table of `isp.ko` is `help`.
- **Kernel/module parameter**: `/proc/cmdline` has nothing about mipi, the module has one
  parameter (`vpu_mode`). So `mipi lane: 4` is the driver default, not anyone's setting;
  while cv2003 is single-lane.
- **Clocking**: ruled out, see the table above.

### A trap that is easy to fall into

The sensor driver's `deinit` turns off the stream (`0x3000=1`) as soon as the probe exits, so
an external check with `i2ctransfer` shows a **stopped** sensor and looks
as though "kick did not work". For this `ispown` has `--hold N`: keeps the stream for N seconds without
stopping it. I managed to draw a wrong conclusion from this before adding the option.

### Next step

VI belongs to **VPSS**, not to the ISP: in stock the input comes up together with
`FH_VPSS_SetViAttr` / `SetChnAttr` / `OpenChn`, and the receiver apparently turns on only
when there is an open channel to put frames into. Our `ispown` does not bring up VPSS at all.
This cannot be checked with `viprobe` yet: there `FH_VPSS_SetViAttr` itself refuses
(`0x80094081`), and then `libdsp` crashes the kernel in an `ioctl` — this is the old incompatibility
of VPSS command numbers, unrelated to our own ISP.

## Our own VPSS on top of `/dev/isp`, bypassing `libdsp` (2026-12-21)

Code: [`vpss_core.c`](../src/plat/vpss_core.c), [`vpss_core.h`](../src/plat/vpss_core.h).

### Why `libdsp` refused

VPSS is not a separate device. The stock `fh_vpu_init` (0x336eb8) opens
`/dev/isp` and puts the descriptor into `[global+0]`, and sends all 56 VPSS commands there
with type `'i'` (0x69), their numbers being 100 more than the library ones. `libdsp.so`
sends the same commands with type `'V'` to its own descriptor — hence the
`0x80094081` refusal on `FH_VPSS_SetViAttr`, followed by a kernel oops.

Verified against `isp.ko`: of the 13 numbers needed, 12 are found by a direct scan of
literals, `nr=115` (`OpenChn`) through analyzing the dispatcher `vpu_hook_drv_ioctl`
(binary search, the `bcc` branch at 0x94ac leads to `bl vpu_open_chn`).

### Commands

| Command | ioctl | Size | Stock function |
|---|---|---|---|
| `SysInitMem` | `0xc00c6964` | 12 | 0x334b7c |
| `QuerySysMem` | `0xc0046966` | 4 | 0x33489c |
| `QueryChnMem` | `0xc0106967` | 16 | 0x334900 |
| `ChnInitMem` | `0xc0186968` | 24 | 0x33497c |
| `SetViAttr` | `0xc0f4696a` | 244 | 0x333c44 |
| `SetChnAttr` | `0xc00c696c` | 12 | 0x334f38 |
| `Enable` / `Disable` | `0xc0046971` / `…72` | 4 | 0x334cac |
| `OpenChn` / `CloseChn` | `0xc0046973` / `…74` | 4 | — |
| `GetChnCapality` | `0xc00c698e` | 12 | 0x334810 |
| `QueryUseCache` | `0xc00469b5` | 4 | 0x334870 |
| `SetVOMode` | `0xc00869a4` | 8 | — |

### Memory: `libvmm`, not `libdsp`

Stock takes memory through `buffer_malloc_withname` from `libvmm` — a thin
wrapper over `/dev/vmm_userdev` (not `/dev/vmm`!), unrelated to `libdsp`.
The signature was taken from the code of the library itself (0x10c0):
`buffer_malloc_withname(out, size, align, name)`, inside it calls
`FH_SYS_VmmAllocEx` with `(out+4)` and appends the size at `[out+8]`.

The field layout was named by **the driver itself**: `vpu_create_grp` (`isp.ko` 0xd19c)
takes three words (`ldm r7, {r0,r1,r2}`) and calls `ioremap(r0, r2)`. So the first
word is the physical address, the third the size. This also agrees with an observation: between
runs the first word is constant (`0xa2580000` for `vpu-sys`), the second wanders,
as a mapping address should. The size passed to the driver is the **requested** one
(`[sp+4]` in stock), not the one the library appended.

Buffer names come from `.rodata`: `vpu-sys` (0x54128c) and `vpu-ch-N`, glued together by
`sprintf("%s-%d", "vpu-ch", chn)` (0x5411e8 + 0x50c468). Alignment 8.

### The order is mandatory

`vpu_set_chn_attr` (`isp.ko` 0x11e5c) addresses the context as
`[global+0x104] + 7056*chn + 800 + 1888*field`. Until `SysInitMem` has given the
driver a system buffer, the base is zero, and `ldr r2,[r4,#640]` walks into garbage —
exactly the oops (`Code: … e5942280`) already caught on this camera. Therefore:

```
QuerySysMem -> buffer_malloc_withname("vpu-sys") -> SysInitMem
QueryUseCache
for each channel: GetChnCapality -> QueryChnMem -> malloc -> ChnInitMem
SetViAttr -> SetChnAttr -> Enable -> OpenChn
```

### What came out on the camera

Everything passes without a single error, the kernel is alive. The driver named the configuration itself:

```
VPSS: system needs 88064 B (86 KiB)
VPSS: vpu-sys paddr=0xa2580000 uaddr=0xb6e8a000 size=88064
VPSS: channel 0 capacity 1920x1088 -> 6403072 B
VPSS: channel 1 capacity  720x576  -> 1246208 B
VPSS: channel 2 capacity  512x288  -> 1180672 B
VPSS: 3 channels in total (the driver rejected 3)
```

The allocation is confirmed by the kernel: `dmesg` shows exactly these four buffers
(`remap_pfn_range … phy:0xa2580 / 0xa2596 / 0xa2bb2 / 0xa2ce3, nocached`).

How many channels there are is set by the driver configuration (`[global+0x4c]-1` in
`vpu_chn_get_capacity`, 0x7c24), not by a constant. The `GetChnCapality` refusal on
channel 3 is not an error but the end of the list.

### Still no frames

The whole VPSS is accepted, the channel is open — the `/proc/driver/isp` counters remain zero,
`Detect input size: 0x0`, MIPI is empty. The hypothesis "the receiver turns on with an open
VPSS channel" **was not confirmed**. Tellingly, `/proc/driver/vpu`
stays empty (`VPU STATUS` without a single line about channels) even with an open
channel: the VPU driver does not consider the pipeline started.

### Along the way: a missed MIPI lane negotiation step

The stock `API_ISP_SensorInit` (0x3445e0) is exactly two calls:

```
isp_core_set_mipi_lane_num_to_sensor()   -> sns->set_lane_num_max(2)
isp_core_init_sensor()                   -> sns->init()
```

I was skipping the first one. The two is hardcoded (`mov r0, #2` at 0x354c18) — this is
the ISP limit, not the sensor's wish; cv2003 answers with its own one through
`get_sns_reg_info("lane_num")`. The step was added to `isp_sensor_up`, but by itself it did not
give any frames: `mipi lane: 4` in `/proc/driver/mipi` does not change, and there is
no switch there (`/proc/driver/mipi` only has `help`), nor a module
parameter (`isp.ko` only has `vpu_mode`).

### What is still not done from `isp_core_resume`

A comparison with `isp_core_resume` (0x354e30) showed three calls between configuring the
registers and `Isp_PkgEnable` that we do not have:

* `isp_startup_IspInPicCfg` (0x3571e4) — we do the geometry (`SetInputPicSize`,
  `SetIspPicSize`, `SetIspPicCut`), but **the tail of the function writes register
  `0x28`** — the Bayer color order from the sensor parameters (`bfi` into bits 1..2 and
  3..4). Plus `SetLscTab`, `SetNr3dDrcWin`, `SetNr3dTab`, `SetCnrExpTab`,
  `SetDehazeTab`.
* `sensorDp_setAttribute2Isp` (0x3565b4) — passes the sensor attributes to the ISP.
* `isp_common_set_stat_param` (0x357fd4), twice.

This is the next thing worth checking: `ioctl 0x6919`, with which we "arm the VI",
does **not turn on** the receiver — its handler (`isp_ioctl` 0x4cf4) only zeroes
180 bytes of statistics at offset 644 and sets two flags.

## `IspInPicCfg` and `sensorDp_setAttribute2Isp` added (2026-12-21)

### `SetIspPicSize`: block grid and line lengths

We were already writing the geometry (`size_word` into `0x130`/`0x144`/`0x138`/`0x14c`/`0x0d0`, cropping into
`0x134`/`0x148`). But the stock `SetIspPicSize` (0x356618)
writes **twenty** registers, not three: the ISP cuts the frame into 32×32 blocks and into
stripes, and the remaining registers set their number and line lengths.

All the arithmetic was taken verbatim and verified by emulation — for 1920×1080 it matched
the hardware bit for bit:

| Register | Value at 1920×1080 | Formula |
|---|---|---|
| `0x490` | `0x27` | `(w/3)/32 - 1` |
| `0x500`, `0x504` | `0` | — |
| `0x508` | `0x78007800` | `((h/32-1)<<24) \| 0x78000000 \| 0x7800` |
| `0x4e0` | `0x0f0f203b` | `(old & 0xe0000000) \| 0x0f0f0000 \| ((h/32-1)<<8) \| (w/32-1)` |
| `0x4e8` | `0x00010000` | — |
| `0x2e8` | `0x960` | `((w*10+7)/8) & ~7` |
| `0x2f0` | `0x80000960` | the same with the top bit set |
| `0x2f8`, `0x300` | `0x80000280` | — |
| `0x308`, `0x318` | `0x258` | `(((w/4)*10+7)/8) & ~7` |
| `0x310`, `0x320` | `0x80000258` | the same with the top bit |
| `0x41c`, `0xaa8` | `0x258` | `(((w/4)*10+7)/8) & 0xfff8` |
| `0x648`, `0x658` | `0x80000348` | — |

Stock does the division by 3 by multiplying by `0xaaaaaaab` with a shift by 33 — an ordinary
integer division, the compiler merely avoids `div`. The multiplier 10 and the division
by 8 in the line lengths are 10 bits per sample converted to bytes.

`0x4e0` is the only read-modify register here: the top three bits
belong to the hardware and are preserved.

Verified on the camera: `0x4e0 = 0x0f0f203b` and `0x2e8 = 0x960` landed exactly.
`0x490` reads as `0x13` instead of the written `0x27` — the hardware stores the field
shifted by one bit; this belongs to the already known masking cases (see the 12 mismatches in
the live area), not a calculation error.

### `sensorDp_setAttribute2Isp`: a no-op for cv2003

The analysis (0x3565b4) showed that it is a dispatcher to two hooks from a table at
`.got+0x874` → `.data 0x5b4a38`:

* `vi_pol` (0x35655c) — asks the sensor for the attribute **`"VI_POL"`** (string
  `.rodata 0x54593c`) through the `get_sensor_attribute` hook and adjusts bits 2..3
  of register `0x100` (pkg ctrl);
* `lf_yoffset` (0x3565b0) — an empty stub `bx lr`.

The hook sits at offset `0x34` in `struct isp_sensor_if` — it is `get_sensor_attribute`
(offsets were computed from the SDK header itself in a 32-bit build and matched the
real stock cv2003 table at `0x5b923c`).

**The key point:** on an answer of `-1` (`cmn r0,#1`, then `ldrne`/`bicne`/
`orrne`/`strne`) `vi_pol` does not touch the register **by a single bit**. And the stock cv2003 driver
(`get_sensor_attribute` at 0x386ec4) knows exactly one name, `"WDR"`, and returns `-1` for
`"VI_POL"`. That is, for this sensor the step is empty by
construction; the polarities remain those set by the register table.

The `isp_set_vi_pol` function is implemented anyway: its point is that a sensor
**can** override the polarities, and another sensor on this board will be able to.
Verified on the camera — works exactly as analyzed:

```
cv2003: ISP asked for unknown attribute "VI_POL"
isp: sensor does not set VI_POL — polarities from the table
```

### Still no frames

Both steps are added, the registers landed, there are no errors, the kernel is alive — the
`/proc/driver/isp` counters remain zero, `Detect input size: 0x0`, MIPI is empty.

Of `isp_core_resume` only `isp_common_set_stat_param`
(0x357fd4, called twice) remains unimplemented — it configures the statistics windows (AE/AWB) and has
no direct relation to frame reception.

The `mipi lane: 4` versus a single sensor lane discrepancy remains the main
suspect, and the source of the four could not be found: in `isp.ko` the number is only
printed, there is no module parameter (only `vpu_mode`), in `/proc/driver/mipi`
only `help`, `/proc/iomem` and the devicetree are empty on this firmware. A search for the MIPI
register base in the module gave a false lead — the only candidate `0xe88d5000`
turned out to be an `stm sp, {ip, lr}` instruction that coincided bitwise.

## Reference taken from a live stock (2026-12-21)

The stock application was started by hand (`/usr/app/bin/ipcam.lzma` → unpack
into `/tmp`, `LD_LIBRARY_PATH=/lib:/usr/lib:/usr/app/lib:/usr/app/wifi/lib`).
`run.sh` does not run through completely (it breaks off after network setup), but the binary itself
comes up and **gives a picture**:

```
Sensor FPS:          25/1(25.00)
Detect frame size:   6348x1350
Detect input size:   1920x1080
ISPP PIC_START Count: 3716
mipi lane:           1
sf width/heigh:      1920 / 1080
sensor input data:   yes
```

This gave a reference for bit-by-bit comparison. The ISP registers with stock running
matched ours **completely** — after three errors in my emulation of
`SetIspPicSize` were found:

* the instruction `orr ip, r5, ip, lsl #16` (0x356658) was missed — both fields of `0x490`
  are packed into the upper half of the word rather than lying as a number in the low bits;
* `umull` with the multiplier `0xaaaaaaab` gives **2w/3**, not `w/3`
  (`0xaaaaaaab/2^32 = 2/3`) — the division idiom was misread;
* for the same reason `0x508` and `0x4e8` were wrong.

After the fix (verified on the camera with the probe alive):
`0x490 = 0x20270000`, `0x508 = 0x7820783B`, `0x4e0 = 0x0F0F203B`,
`0x2e8 = 0x960`, `0x0e0 = 0x00400102` — everything as in stock. Only
`0x4e8` differs (`0x00013FF1` versus the written `0x0001FFF1`): the hardware masks bits.

**Important when measuring:** the registers must be read while the probe is ALIVE (`--hold N`).
After it exits they are zero, and it is easy to draw a false conclusion from that — I
drew it twice.

### Suspicion lifted from the interrupt masks

`0x10`, `0x14`, `0x18`, `0x30` differ between stock and ours, but after a **clean
boot**, when nothing has been started, their values match ours
(`0x0003FFFF`, `0x00001FFF`, `0x0007FFFF`, `0x00FEFF82`). So they are set by the
driver, and the discrepancy is created by stock itself, configuring the masks for itself.

### `API_ISP_SetViGenCfg` is not what we were looking for

`isp_core_set_vi_gen_cfg` (0x352974, `_IOW('i',14,20)` = `0x8014690e`)
configures **VIGEN — a test input generator from DDR**, not the receiver from the
sensor: the `ISP_VIGEN_CFG` structure is declared in `isp_common.h` and its first field
is `u32ViAddr`, the address of a picture in memory. In a live stock VIGEN is off —
`0x1a4`…`0x1b0` are zeros. It has nothing to do with frame reception.

### The missed `isp_start` added

The stock `isp_core_init` (0x355f0c) first of all sends `ioctl 0x690a` to
`/dev/isp` — in the driver this is `isp_start` (`isp_ioctl` 0x4ea0) — and only then
maps the registers. A bare command without a size, like `0x6919`. The step is added
(`isp_core_driver_start`), the driver accepts it.

### Still no frames

The ISP is now configured like stock bit for bit, `isp_start` is done, but the input is silent:
`mipi lane: 4` (stock has 1), `sf width/heigh: 0/0` (stock has 1920/1080),
`sensor input data: no` (stock has yes).

The next thing worth looking for is who fills in `sf width/heigh` and switches
the number of lanes. It is not the ISP register tables (they matched), not `isp_start`,
not VIGEN and not `0x6919`. Stock sends 93 different type `'i'` commands to `/dev/isp`;
only a few have been analyzed so far, and among the unanalyzed ones there are candidates around
`0x6920`…`0x6940` (`isp_core_run` `0x6923`/`0x6924` is there too).

Separately worth checking is `isp_core_set_cis_clk` (`0x690f`): nobody currently sets the
sensor clocking explicitly, although `cis_clk_out` is 24 MHz anyway.

## Where MIPI is configured: the search narrowed to the driver (2026-12-21)

### The application does not touch the MIPI registers

The most important thing the live stock gave is its memory map:

```
b6fc6000-b6fcf000 rwxs bfff5000 00:10 /dev/rtxbus
b6fcf000-b6fd3000 rwxs e8400000 00:10 /dev/mem
```

`/dev/mem` is mapped **exactly once** — `0xe8400000`, the same 16 KiB as
ours. There is no second area for MIPI registers. So the receiver is configured by
**the driver on an ioctl command**, not by the application writing registers, and looking for the MIPI
register base is pointless.

On the side: stock keeps **two** `/dev/isp` descriptors (we have one) and opens
`/dev/rtxbus` (major 10, minor 49; next to `isp` 47 and `media_process` 48),
which we do not open at all.

### The setup survives the death of the application

After `killall -9 ipcam`, `/proc/driver/mipi` still shows `mipi lane: 1`,
`sf width: 1920`, `sensor input data: yes`. That is, the state lives in the driver,
not in the process. This suggested the check: run our probe over a MIPI already
configured by stock.

### CAUTION: this experiment hangs the camera hard

Running `ispown` after stock had been working **hung the camera with no return**: the network
disappeared, the UART is silent both on input and passively, the watchdog did NOT reboot it
(unlike the previous hang, where it fired after ~6 minutes).
A power cycle was required.

The cause is apparently a conflict: the driver was left in the state of a running
pipeline from stock, and our probe on top of that configures the ISP and VPSS anew and
hands out the same mmz buffers again. This experiment should not be repeated; if it is
needed after all — only after a reboot, which means there is no longer any point in it.

### What the driver trace did NOT give

`/proc/driver/trace` understands `modlog_[id]_[lev]_[mlev]` (modules IPB 007, IPF 008,
VPU 009, …) and `zonelog`. The levels were raised to 5/5 for IPB and IPF — **nothing**
appeared in `dmesg` either with our probe or with a live stock. The driver does not print
ioctl numbers at any level.

### Why it cannot be found by searching the module

The strings `mipi lane`, `sf width`, `sensor input data` lie in `.rodata.str1.4`
of the `isp.ko` module, but **there is not a single relocation from `.text` into this section** (all 88
references from the code go into `.rodata`), and no pointers to these offsets were found in `.rodata`
either. How the string address is assembled remained unclear; a lot of time was
spent on this path without result.

### What remains

Look for the command among those 93 that stock sends to `/dev/isp`. Analyzed so far:
`0x690a` (isp_start), `0x690e` (VIGEN, not it), `0x690f` (set_cis_clk),
`0x6919` (zeroing the statistics), `0x6923`/`0x6924` (isp_core_run),
`0x6925` (soft_reset), plus the whole VPSS set (`0x6964`…`0x69b5`).

Unanalyzed and promising remain `0x6920`…`0x6940` and `0x6948`,
`0x6954`, `0x6955`. They should be analyzed **from the disassembly**, not by trying them
on the camera: trying numbers has already crashed the kernel (see "ioctl mismatch between the libraries and
modules").

## FOUND: the MIPI receiver is configured by `mipi_init` (2026-12-21)

Analyzing the remaining ISP commands in the disassembly gave the answer. Among the 93 commands
that stock sends to `/dev/isp`, two belong to the function **`mipi_init`**
(`0x3873a0`):

| ioctl | Encoding | Size |
|---|---|---|
| `0x40066955` | `_IOR('i', 85, 6)` | 6 bytes |
| `0x40036954` | `_IOR('i', 84, 3)` | 3 bytes |

`mipi_init` **opens `/dev/isp` separately** (`open`, then two commands, then
`close`) — this is that second `/dev/isp` descriptor visible in the live
stock in `/proc/PID/fd`. On failure it prints `Mipi Device Init Failed!`.

### Input structure

`mipi_init(cfg)` takes six words and lays them out into two buffers:

```
cfg+0x00 -> second command, byte [1]
cfg+0x04 -> first command: bit 0 into byte [1], bit 1 into byte [2]
cfg+0x08 -> first command, byte [3]
cfg+0x0c -> first command, byte [4]
cfg+0x10 -> first command, byte [5]
cfg+0x14 -> second command, byte [2]
```

Byte `[0]` of both buffers is **not filled in** — stack garbage remains there. Apparently
the driver does not read it (both commands are `_IOR`, that is, "read from the driver").

### What cv2003 passes

The call in the cv2003 driver (`0x3860c8`) fills the structure like this:

```
cfg[0x00] = mode_tbl[mode].byte12        (0x3860fc: ldrb [r3,#12])
cfg[0x04] = WDR ? 1 : 0
cfg[0x08] = 1                            (constant)
cfg[0x0c] = 0
cfg[0x10] = WDR ? 1 : 0
cfg[0x14] = mode_tbl[mode].byte13        (0x386134: ldrb [r3,#13])
```

where `mode` is field `+56` of the cv2003 state (`0x5b9200`, read as `ldrsb`),
and the WDR flag is field `+16` of the same state (it is also what
`get_sensor_attribute` returns for the name `"WDR"` — now it is clear why this is
the only name the stock driver knows).

The mode table is at pointer `0x7ac1bc`, 20 bytes per entry. The table itself is
in `.bss`, that is, it is not in the image — the values appear only at run time.

For linear mode (WDR off, as in ours) the structure reduces to:

```
cfg = { tbl.b12, 0, 1, 0, 0, tbl.b13 }
```

Comparison with the live stock (`mipi lane: 1`, `wdr mode: OFF`, `sf vc id: 0`)
says that `tbl.byte12` is almost certainly the **number of MIPI lanes**, the very thing
we see as `4` instead of `1`. This can be checked by a call: substitute 1 and
look at `/proc/driver/mipi`.

### Why the search took so long

Three dead ends, each cost time:

* **MIPI registers** — there are none: the memory map of the live stock showed exactly one
  `/dev/mem` mapping (`0xe8400000`), the receiver is configured by the driver;
* **driver tracing** — `modlog` for IPB/IPF at level 5/5 prints
  nothing either with our probe or with a live stock;
* **string search in `isp.ko`** — the strings `mipi lane`, `sf width` lie in
  `.rodata.str1.4`, but there are no relocations from `.text` into this section at all (all 88
  go into `.rodata`), and there are no pointers to their offsets in `.rodata` either.

What worked was a simple matching of `ioctl` numbers to stock function names in the
disassembly — that is where it was worth starting.

## ISP status registers: 0x270, 0x274 and the rest of the list

A comparison of snapshots (`ispdump` with ours and with a live stock) gave a list of registers
that are zero in ours and filled in stock: `0x010c`, `0x0270`, `0x0274`,
`0x02a4`, `0x02cc`, `0x02e0`, `0x04a0`, `0x04a8`, `0x0604`.

**Neither stock nor the driver writes to any of them.** These are status
registers: the hardware itself fills them as it processes frames. The driver
only reads them:

```
ispp_get_stat (isp.ko 0x128c):
  12b4: ldr r6, [r3, #0x270]   ← read
  12c4: ldr r5, [r3, #0x274]
  1378: str r6, [r3, r1]       ← put into the statistics buffer at +0x60c0
  1384: str r5, [r7, r2]       ←                               at +0x60c4
```

Zeros in them only mean that the ISP has not processed a single frame —
an effect, not a cause. There is no need to fill them, and nothing to fill them with.

### How to check an "unfilled" register

Look for a write to it: `str rN, [rM, #offset]`. If there is no write either in
stock or in the driver, it is a status register.

**The base must be checked.** Offset matches in `isp.ko`
are deceptive: they belong to other bases — VPU structures
(`vpu_hook_interrupt`, `vpu_save_newbgmframe`, `vpu_add_ext_buf`,
`vpu_release_ext_buf`, `vpu_hook_drv_open`, `save_chan_stream`) and
`/proc` output (`v_seq_show`). Without this check it is easy to take a structure
field for a register.

## ISP register snapshot comparison: what it found

A register snapshot (`ispdump`) from ours and from a live stock, compared with a plain
`diff`, gave 246 mismatches. Analyzing them brought the number down to 107 (where both
values are non-zero — from 161 to 23). Causes found:

| cause | registers | how it was detected |
|---|---|---|
| gamma shifted by one cell | `0x0690`…`0x0890` (129 regs) | 127 of 128 matched with a shift |
| `isp_core_system_reset` was not called | `0x00f0`, `0x00f4` | from the code `0x3528fc` |
| a bit edit was lost in the generator | `0x00e4` | `ldr -> orr #2 -> str` |
| statistics windows were not written | `0x02ac`…`0x02d8` (8 regs) | `setStatWinSize` `0x3646ac` |
| module mask was not written | `0x0030` | `isp_common_set_ipb_module_cfg` |
| bit 3 was not cleared | `0x0590` | `setSideBoundaryAndSatParam` |

### Field order in [0x138]

**The upper 12 bits are the height, the lower ones the width:** `(h-1) << 16 | (w-1)`.
Confirmed twice: by reading the register on the camera (`0x0437077f` at
1920×1080) and by the code of `nr3d_ctrl_init` (`0x3641b8`), which multiplies both
fields and gets the frame area — exactly 2 073 600.

### Bits driven by the hardware

Writes to them do not stick, although in stock the same bits are as written:

- `0x0030` bits 21–22 — we write `0x00fedf83`, it reads `0x009edf83`
- `0x0590` bits 2–3 — we write `0x0a`, it reads `0x06`

The values are stable on repeated reads, that is, these are not
counters but a mode-dependent state: a consequence of a working pipeline.

### What the comparison did not explain

Three registers remain different for understandable reasons:

- `0x0114` — a counter, changes on every read
- `0x0570`, `0x0574` — white balance gains (`isp_core_set_awb_gain`),
  depend on the lighting

And two stay at the after-boot `0x0007ffff`, yet nobody writes to them on the ISP
base: `0x0018` and `0x0064`.

### The 0x0004..0x0064 group: status and readiness, not settings

The theory that `0x0018` and `0x0064` are set by the driver was checked and **was not
confirmed**. Established:

- **They cannot be written.** A direct `devmem` check on the camera: neither writing
  ones (acknowledging a flag) nor writing zeros changes the values.
- **Nobody writes them either.** Neither the application (there is no `str` on the ISP base, that is, on the
  register into which `[rN, #888]` was loaded) nor the driver (`isp.ko` accesses
  this area only by reading).
- **They do not depend on the pipeline.** The values are the same with `[0x100] = 0`
  and with `[0x100] = 5`, that is, both with the pipeline stopped and running.

The driver handles interrupts through **`0x0004`**: `isp_interrupt` (0x2b0c)
reads the status word from there, passes it to `handle_isp_interrupt`, and that
writes the value read back (0x1f68) — that is how the flags are cleared.
The handler processes bits 0, 1 and 17 (`0x20000`).

The difference from stock is explained by the fact that in stock **frames were going**
through the pipeline: in ours the whole group has "all bits set" (`0x1fff`, `0x7ffff`),
in stock selective subsets (bit 11 in `0x0018`; bits 0..7 and 15 in
`0x0064`). This is a readiness indication of the pipeline stages, that is,
a consequence of a flowing stream, not its condition.

The pair `0x0008` = `0x07ffffff` and `0x0010` = `0x0003ffff` matches
stock — these are apparently bit width constants.

## Comparing the order of ISP accesses with stock

The full stock chain (`_media_driver_config`, calls in order):

| step | what is inside |
|---|---|
| `API_ISP_MemInit` | `isp_core_set_mode`, `set_frame_max_size`, `get_buf_size`, `buffer_malloc_withname`, `isp_stat_buff_init` |
| `API_ISP_SensorRegCb` | registration of the sensor methods |
| `API_ISP_SensorInit` | sensor bring-up |
| `API_ISP_SetSensorFmt` | `isp_core_set_sensor_fmt`, `get_sensor_vi_attr`, **`API_ISP_SetViAttr`** |
| `API_ISP_Init` | `GetViAttr`, `set_mode`, **`isp_core_init`**, `get_param_addr` |
| `API_ISP_SensorKick` | stream start |

And `isp_core_init` itself (0x355f0c) calls in order: `ioctl`, `isp_mmap`,
`isp_core_get_buf_size`, **`isp_core_system_reset`**, `common_init`,
`isp_core_set_init_flag`, **`isp_startup`**, `isp_module_bypass`,
`stat_init`, `Fifo_Init`.

### Steps we do not do — and why it does not matter

All were checked; the sign of register access is a **double dereference**
(`+0x1000`, then `ldr [rN, #888]` = `+0x378`), unlike access to a
structure, where there is a single dereference:

- `common_init`, `stat_init`, `isp_stat_buff_init` — only `malloc` and
  pointers in a structure;
- `isp_core_set_mode` — writes triples into `+0x580`/`+0x5a8`/`+0x5d0` of the
  **structure**, not of the registers (according to the snapshot these registers match stock
  and contain no triples);
- `isp_core_set_sensor_fmt`, `isp_core_kick_sensor` — a jump to the sensor
  method (`bx r3`);
- `isp_core_get_sensor_vi_attr` — reading the settings structure;
- `isp_module_bypass` — the **only one** that writes a register: bit 10 in
  `0x02c`, and only when the first argument is zero. In stock this bit
  is cleared, so the call went down the `bne` branch without writing.

### Differences in order

- **Buffers.** Stock allocates them as the first step (`MemInit`), we after
  uploading the tables and geometry. It does not matter: during the table upload
  `isp_core_init` does not know about buffers, and `isp_stat_buff_init` does not touch
  registers.
- **VPSS `SetViAttr`.** Stock calls it inside `SetSensorFmt`, that is,
  **before** `isp_core_init`; we after the buffers. It takes the sizes from
  the sensor settings structure and does not touch registers.

## Frames reach the ISP: the problem is input overflow

The counters I had been looking at all this time (`ISPP PIC_START Count`) are
**current** ones, and the driver zeroes them on every reset. That is why they are almost
always zero. The total is visible below in the same `/proc/driver/isp`:

```
HISTORY TOTAL COUNT:
    ISPP PIC_START Total Count:   2022
    ISPP PIC_END Total Count:        6
    IPF PIC_START Total Count:       6
    IPF PIC_END Total Count:         6
    ISPP OVERFLOW Total Count:    2016

ISP Reset Type Count:
    ISP Soft Reset Total Count:   2019
    Vi Overflow Count:            2016
```

So **frames do reach the ISP and processing begins** — 2022 times.
It completed 6 times, the other 2016 ended in input overflow
(`Vi Overflow`), after each of which the driver does a software reset of the ISP and
zeroes the current counters.

The six completed frames are those that got through before the first overflow.

That is, the input is alive, and the bottleneck is in moving data out: the ISP cannot keep up
handing over what it has processed, and the receiver overflows. The place to look is not the
input settings or the geometry (they match stock) but the output
pipeline: the VPSS channel, write buffer addresses, completion interrupts.

`Detect frame size: 6349x0` is explained the same way: the field is filled
on frame completion, and there are almost no completions.

## Debugging via /proc/driver/isp

The driver has its own help: `echo help > /proc/driver/isp`, the answer
goes to `dmesg`. Useful commands:

| command | what it does |
|---|---|
| `info` | updates the counters, read them afterwards with `cat /proc/driver/isp` |
| `addr` | ISP module addresses |
| `mod` | which modules are enabled in hardware |
| `rst` | reset the ISP manually |
| `autoreset_[on/off]` | **turn off the auto-reset on overflow** |
| `colorbar_[fps]` | built-in picture generator; `colorbar_0` turns it off |
| `trace_[on/off]` | ISP function tracing |

`colorbar` and `nr3d` work only before system initialization (the help says so
outright).

The answer to `info`/`addr`/`mod` is **not printed** to the log — the command only
updates the contents of `/proc/driver/isp` itself, which must then
be read.

### What was established by experiment

- **Without frames there are no overflows.** A `--no-sensor` run (the pipeline is not
  started): all counters are zero, including `Vi Overflow`.
- **Overflows come with sensor frames.** In a normal run, for
  5365 started frames there are 5353 overflows and 5358 resets; the ratio
  is stable between runs.
- **About a dozen frames complete.** 12 of 5365 are those that manage to
  get through before the first overflow; after that the ISP resets in a loop.

### What could not be checked

Separating the input from the output with the built-in generator did not work out: `colorbar`
requires a running pipeline, and the only option that removes the sensor
(`--no-sensor`) exits before the pipeline is started. A separate
"start without sensor" mode is needed, which the probe does not have yet.

## autoreset_off: the ISP sees the picture correctly

`echo autoreset_off > /proc/driver/isp` with the probe running — and
the readings immediately matched the stock reference:

| | before | after | in stock |
|---|---|---|---|
| `Detect frame size` | `6348x0` | **`6348x1350`** | `6348x1350` |
| `Detect input size` | `0x0` | **`1920x1080`** | `1920x1080` |

That is, **the input is configured correctly**, and the zeros in these fields were a consequence of
endless resets: the driver reset the ISP on overflow before
it could finish filling in the fields.

This removes all previous theories about wrong geometry and input settings:
the ISP recognizes a 1920x1080 frame and the full size 6348x1350 exactly like stock.

The overflow itself remains: `ISPP OVERFLOW Total` grows like an avalanche
(a million in a few seconds with resets turned off), while still only
a couple of frames complete. So the ISP processes a frame, but nobody takes the finished
result — and the output overflows.

## Purpose of the pool pieces: the driver names them itself

`echo addr > /proc/driver/isp`, then `cat /proc/driver/isp`:

```
MEM ADDR:
    DRV REG       :ADDR = 0x0
    ISPP STAT:    :ADDR = 0xa2580200
    ISPF STAT:    :ADDR = 0x278d0
    ISPB STAT:    :ADDR = 0x0
    NR3D BUFF0    :ADDR = 0xa2597500
    NR3D COF BUFF0:ADDR = 0xa2810200
    NR3D STAT BUF :ADDR = 0xa2592500
    DRC STAT BUF  :ADDR = 0xa285f400
```

The addresses matched our layout to the byte, but **the purpose of the pieces is different**
from what I thought:

| offset | what I assumed | what it really is |
|---|---|---|
| `+0x000200` | for register `0x524` | ISPP STAT |
| `+0x012500` | for `0x2f4` | NR3D STAT BUF |
| `+0x017500` | **frame buffer** | **NR3D BUFF0** (noise reducer) |
| `+0x290200` | for `0x304` | NR3D COF BUFF0 |
| `+0x2df400` | for `0x644` | DRC STAT BUF |

That is, the whole pool goes to statistics and noise reduction, and **there is no output frame
buffer in it**: the ISP writes the finished frame elsewhere. This is consistent with
it being the output that overflows.

`DRV REG: ADDR = 0x0` — the driver registers are not mapped; `ISPF STAT`
contains `0x278d0`, that is, a size, not an address.

## Output pipeline: the frame is taken by the encoder ring buffer

The chain from the ISP interrupt to the frame consumer (all in `isp.ko`):

```
isp_interrupt (0x2b0c)
  reads the status word at [base+4]  <- register 0x0004
  handle_isp_interrupt (0x1f28)
    writes the value read back into 0x0004 (acknowledgement)
    bit 1 -> normal frame branch (0x20f4):
        triBuf_switch_in    triple buffering in driver memory
        ispf_get_stat       statistics collection
        __wake_up
        vpu_hook_interrupt (0x1268c)
            [+0x104] == 0 -> EXIT, the frame goes nowhere
            check_chan_status (0xc0d4):
                vpu_reg_query_chn_en — bits 20/21/22 of register 0x030
                                       (VPU channels 0/1/2)
                [+0x284] from vpu_set_chn_attr
                [+0x318] from vpu_set_chn_attr, cleared by vpu_freeze_video
                [+0x4e4] from vpu_open_chn
```

Checking the channels explained what had looked like a riddle: **`0x030`
did not accept bits 21–22** not because the hardware drives them but because these are
the enable bits of channels 1 and 2, which the probe does not open. Bit 20
(channel 0) is set as it should be.

The ISP writes the finished frame into a **ring buffer** (`vpu_loopbuf_*`):
`vpu_set_chn_size_and_vomode` configures it (called from
`vpu_set_chn_attr`, so in our case it is configured), writing is enabled
by bits 4–5 of register `+0x18` of this buffer, and it is started by
`vpu_loopbuf_trigger_wr` from `vpu_kickoff_by_isp`.

**The ring buffer serves the encoder, not VPSS.** In `/proc/kallsyms`
all `*_loopbuf_*` belong to the modules `enc` and `jpeg`
(`hhe_loopbuf_drop`, `jpeg_loopbuf_start`, `jpeg_reset_for_loopbuf`), and
`lsmod` shows a zero use count for both: the encoder is not
running.

Hence the working theory: the ISP processes a frame and puts it into the ring
buffer, but there is nobody to take it from there — the encoder channel is not created — the buffer
overflows, and the driver resets the ISP. This is consistent with everything that was
measured: the input is correct (`Detect input size: 1920x1080`), processing
begins (5365 times), yet only a dozen frames complete.

## The ISP writes a frame into the buffer: there is a picture

The channel 0 output addresses are in the VPU registers `0x1350`/`0x1354`
(`vpu_set_chn_addr`, 0x145e4: channel 0 -> `0x1340+0x10` and `+0x14`,
channel 1 -> `+0x1c`/`+0x20`). With the probe running they hold:

```
1350 a2888000   <- exactly vpu-ch-0 from our log
1354 a2a86000   <- chroma, offset 0x1fe000 (frame 1920x1088)
1358 07800780   <- line stride 1920 for both planes
```

The layout is correct as a whole. And reading the buffer itself showed **real
image data**:

```
0xa2888000 = 0xF1F1F2F1
0xa2888100 = 0xEBEBEBEB
0xa28c0000 = 0xE9EAEAEA
0xa2900000 = 0xF6F7F7F7
```

Neighboring bytes are close — this is a picture, not garbage. **The ISP processes
a frame and writes it into the channel buffer.**

But the contents **are not updated**: three reads in a row with a 2 s pause give
the same value. The frame was written once and froze — exactly as
the counters say (`PIC_END Total` = 2 against thousands of `PIC_START`).

### Output mode

`vpu_set_chn_output` (0x13308) branches on field `+0x28c` of the channel
structure:

- **0** — an ordinary buffer: the addresses are computed (`vpu_calc_cdata_offset`,
  `calc_output_ystride`, `calc_output_cstride`) and written by
  `vpu_set_chn_addr`. This is our case, and it works;
- **not 0** — a ring buffer (`vpu_get_lpbuf_fake_base`), a mechanism of the
  encoder.

The field is set by `vpu_create_channel` (0xdb28) from the channel creation argument;
when zero it is not written at all. So the ring buffer and the encoder are **not needed**
to obtain a frame — the previous theory about this is wrong.

## Overflow: nobody takes the frame

The overflow is **bit 2 of the status word `0x0004`**. The branch in
`handle_isp_interrupt` (0x2468) increments the counters `+0x294` and `+0x348`
(`ISPP OVERFLOW Total`), and then, under three conditions, calls
`vpu_hook_reset`.

Map of the counters in the driver structure (checked against the order of lines
`/proc/driver/isp`):

| offset | counter |
|---|---|
| `+0x33c` | ISPP PIC_START Total |
| `+0x338` | ISPP PIC_END Total |
| `+0x344` | **IPF PIC_START Total** |
| `+0x340` | IPF PIC_END Total |
| `+0x348` | ISPP OVERFLOW Total |
| `+0x34c` | ISPP OVERFLOW Count |
| `+0x354` | ISP Soft Reset Total |
| `+0x35c` | Vi Overflow Count |

The order was taken from the printing code itself (`0x2f48`..`0x3014`): it reads
the counters in the sequence `0x34c`, `0x354`, then after the header
`HISTORY TOTAL COUNT` — `0x33c`, `0x338`, `0x344`, `0x340`, `0x348`.
Matching this with the order of lines in `/proc/driver/isp` gives the table above.

My earlier record had `+0x338` and `+0x33c` swapped: I matched them
by increasing offset, but the printing does not follow it.

The auto-reset is enabled by a kernel parameter (`isp_parse_cmdline` writes into
`+0xba0`), we do not have it in `/proc/cmdline` — so the default applies.

### Who is supposed to take the frame

`vpu_get_chn_frame` and `vpu_unlock_chan_buffer` are called **only through
ioctl**, that is, from a user program. The numbers were taken from the
library:

| command | number | size |
|---|---|---|
| `FH_VPSS_GetChnFrame_Ex` (0x333e90) | `0xc0686970` | nr=112, 104 B |
| `FH_VPSS_UnlockChnFrameAdv` (0x334518) | `0xc0086976` | nr=118, 8 B |

Request layout: `+0x00` — channel, `+0x58` — timeout in ms
(stock sends 1000), `+0x5c` — zero. The hardware puts the answer into the same buffer;
the buffer index is at `+0x08`, and it is what is returned in `UnlockChnFrameAdv`.

The driver expects the same size — 104 bytes (`arm_copy_from_user` at 0xb200),
so there is no version mismatch here.

### What is missing

The call returns `EINVAL`. Analysis of `vpu_get_chn_frame` (0xfa10) showed
three conditions, and one of them explains the refusal: field **`+0x280`** of the channel
structure is filled by `vpu_create_channel`, not by `set_chn_attr` and not by
`open_chn`. That is, besides the steps we do, a **separate
channel creation step** is needed — its buffer is 24 bytes (`arm_copy_from_user` at
0xadfc).

The other conditions are met: `+0x284` is set by `vpu_set_chn_attr` (we call it),
channel 0 being enabled is confirmed by bit 20 of register `0x030`.

### get_chn_frame: there was no EINVAL at all

**`EINVAL` turned out to be my reporting error, not the driver's answer.**
The wrapper printed `strerror(errno)` without checking that `errno` had been
set at all. The driver returns MPP codes (`0x8009xxxx`) straight from `ioctl`,
and such a value does not fit into `errno`: the kernel passes it as a
positive result, and `errno` is left over from a previous call. Printing
`ioctl` returned -2146877430 (0x8009400a), errno 0 (not set)` immediately
settled the question.

Now the `vpss_ioctl` wrapper prints both the raw return code and `errno`
separately — otherwise any MPP code reads as a random `errno`.

**`0x8009400a` is a timeout**, not a refusal to parse the
request. It is returned in `vpu_get_chn_frame` at address `0xfc54`, after
`finish_wait`, when the retry counter `r6` has reached zero. The counter
is obtained by dividing the timeout by 10 (`smull` with `0x66666667`
in the prologue). That is, the call is correct, the command and layout are right,
the driver honestly waited and got no frame.

The previous theories about the refusal were checked and discarded:

- **buffer size** — the driver expects exactly 104 bytes
  (`arm_copy_from_user` at 0xb200), and that is what the library sends;
- **version mismatch** — there is none here, the sizes agree;
- **device** — the library takes the descriptor from the same global
  variable as for `SetChnAttr`, which succeeds;
- **request layout** — the indices in the buffer were rechecked
  (`arg[0]`, `arg[22]`, `arg[23]` give `+0x00`, `+0x58`, `+0x5c`);
- **the check before copying** (0xb1c4..0xb1e8) is an ordinary
  `access_ok`, it passes.

### The group number theory: not confirmed

`vpu_get_chn_frame` (0xfa10) does take the group number in
`r0`, and reads the channel from the first word of the buffer (`ldr r6, [r1]`). But the call
does not go to the "wrong" group: before `bl fa10` (0xb228) nobody
sets register `r0` anew — the last write to it is `add r0, sp, #16`
(0xb208), the address of the receiving buffer for `arm_copy_from_user`, and
`arm_copy_from_user` itself returns in `r0` the number of bytes not copied,
that is, **zero on success**. So the group is always 0, and that is right.

Analyzing the call path also showed that `EINVAL` has nowhere to come from:

- the `isp_ioctl` dispatcher compares the full command word and on
  mismatch hands everything to `vpu_hook_drv_ioctl` (0x56f0) without
  changing anything; the return value passes straight through (`mov r0, r5` at 0x4a20);
- the branch of our command was found: `cmp r4, #0xc0686970` → `beq b1c0`
  (0x92d8), so the command number is right;
- the failures on this path are `0x80094006` (0xb38c, null pointer) and
  `-14 EFAULT` (0xbb6c, inaccessible memory); inside
  `vpu_get_chn_frame` — `0x80094008`, `0x80094081`, `0x80094087`.
  There is no code `-22` anywhere.

### The frame is published by the IPF PIC_START interrupt

The wait in `vpu_get_chn_frame` hangs on field `[r4+0x18c]` — the flag of a
ready frame for the channel (0xfacc). Only one place sets it:
`vpu_hook_interrupt` at address `0x129cc`, right after
`save_chan_stream`, and it immediately wakes the waiters (`__wake_up`, 0x129d8).

`vpu_hook_interrupt` is called only from `handle_isp_interrupt`,
twice (0x2008 and 0x2194). The first call is in the branch that
increments `+0x290` and `+0x344`, that is, **IPF PIC_START**.

The direct consequence: as many times as `IPF PIC_START` fired, that many
frames were published. In ours this counter is **2** with two
allocated buffers — the pipeline filled both and stalled.

The gates before publication were checked and are not relevant:

- `[r6+0x4e0] >= [r6+0x1f8]` — the frame interval threshold; `vpu_set_chn_size`
  (0x131b4) sets it to **1**, so it passes on every frame;
- `check_chan_size` (0x111dc) returns
  `0x80094087` on a size mismatch — a positive value, so the
  `cmp r0, r7 / blt` check does not catch it and does not drop the frame.

Correspondence of commands and driver handlers (by the buffer size in
`arm_copy_from_user` next to the call):

| handler | size | library command |
|---|---|---|
| `vpu_create_grp` (0x9460) | 12 B | `SysInitMem` nr=100 — we call it |
| `vpu_create_channel` (0xae24) | 24 B | `ChnInitMem` nr=104 — we call it |
| `vpu_get_chn_frame` (0xb228) | 104 B | `GetChnFrame_Ex` nr=112 |

That is, we do create both the group and the channel, and field `+0x280`, which
the check in `vpu_get_chn_frame` requires, is filled precisely
`vpu_create_channel`.

### Which bits publish a frame

Analysis of `handle_isp_interrupt` by the status word `0x0004` (register
`r5` is the value read, the same one is written back at 0x1f68):

| bit | branch | what it does |
|---|---|---|
| 1 | 0x20f4 | IPF PIC_END: `triBuf_switch_in`, `ispf_get_stat`, then `vpu_hook_interrupt(2)` |
| 0 | 0x2048 | — |
| 17 | 0x1f84 | IPF PIC_START: counters `+0x290`/`+0x344`, then `vpu_hook_interrupt` |
| 2 | 0x2468 | input overflow |

That is, a frame is published only on bits 1 and 17.

The two conditions before the second call (`+0x628` at 0x217c and `+0x8b4`
at 0x2188) do not cancel publication: both branches merely finish computing the DRC
curve (0x2514) or gamma (0x250c) and return to the same path.

Our interrupt enable mask `[0x0010]` is `0x0003ffff` — bits 0..17
are set, bits 1 and 17 among them. So the mask is not the problem.

### How the session ended

The fact that holds: `IPF PIC_START` and `IPF PIC_END` are both equal to
**2** and do not grow further, while `ISPP PIC_START` grows (hundreds),
and `ISPP OVERFLOW` — millions. IPF processes exactly two frames and
stalls.

The theory "there are only two buffers, hence two frames" was checked and
**discarded**: with `--frames 4` the counters are the same, `IPF 2/2`.

Interrupts keep coming meanwhile: in `/proc/interrupts` the unnamed line 39
accumulated 2 031 063 (this is the overflow storm, it agrees with `overflow`),
line 50 — 4081.

## It is not IPF that stops but ISPP

Counters from the camera after a session with the run loop:

```
ISPP PIC_START Total:   2228
ISPP PIC_END   Total:     14
IPF  PIC_START Total:     14
IPF  PIC_END   Total:     14
ISPP OVERFLOW  Total: 5795812
```

The last three are equal to each other and move together. So **IPF does not
stop at all**: it honestly processes every frame that
ISPP has completed and passes it on.

The break is between `ISPP PIC_START` (2228) and `ISPP PIC_END` (14). **ISPP
begins a frame and does not finish it**, the rest goes into overflow.

My earlier wording "IPF processes two frames and stalls" was
wrong: I was looking at IPF without noticing that `ISPP PIC_END` stands
at exactly the same number. An earlier stage stops.

Bits of the status word `0x0004`, refined:

| bit | branch | counter | ring |
|---|---|---|---|
| 0 | 0x2048 | ISPP PIC_END `+0x338` | `+0xb8` |
| 1 | 0x20f4 | IPF PIC_END `+0x340` | `+0xe0` |
| 17 | 0x1f84 | IPF PIC_START `+0x344` | — |
| 2 | 0x2468 | OVERFLOW `+0x348` | — |

### ISP run loop: found and implemented, but it is not the cause

Stock runs `API_ISP_Run` (0x34a8fc → `isp_core_run` 0x35fbf0) from
its own thread. Each turn that calls `stat_update`,
`isp_core_set_stat_ready`, `handle_no_pic_end` and two dozen
`*_ctrl_run` (automation of exposure, white balance, gamma, noise).

Three commands that we did not have were taken from there:

| command | size | from where |
|---|---|---|
| `0x80786905` | 120 B | `stat_update` (0x3585b0) — fetch the statistics |
| `0x40016911` | 1 B = 1 | `isp_core_set_stat_ready` (0x3545e4) |
| `0x40046909` | 4 B | `handle_no_pic_end` (0x355be8) — stall supervision |

The branch of the first command in the driver (`isp_ioctl` 0x510c) is **the only
place from which `triBuf_switch_out` is called**, and for two rings at once
(`+0xb8` and `+0xe0`). It seemed that without it the rings do not turn and the
pipeline is bound to stall.

Implemented in `isp_core_run_once` (the `--no-run` option disables it),
built into the frame fetch loop, the frame wait timeout reduced from 1 s to
60 ms so that the loop does not sit idle.

**Result: 116 turns, both commands accepted without error, the counters
did not change.** The theory "the statistics rings do not turn"
was checked and discarded: the rings `+0xb8`/`+0xe0` serve the ISPP
statistics, not the frame buffers.

## The overflow is not lost frames but a flag that is never cleared

Measurement of the event rate on a running pipeline (increase over ~12 s
of holding, sensor 25 fps):

| event | over 12 s | per second |
|---|---|---|
| ISPP PIC_START | 338 | **28,2** |
| ISPP OVERFLOW | 2 189 620 | **182 468** |

`ISPP PIC_START` runs exactly at the sensor rate. **The input is fully
functional**, every single frame arrives.

Yet the overflow fires 182 thousand times per second — that is 6478 times
per frame. That many frames cannot physically be lost: this is a **level
condition that the handler does not clear**, and the interrupt re-enters
at bus speed.

Confirmation from `/proc/interrupts`: the unnamed line 39 grows
in sync with `ISPP OVERFLOW Total` (1 990 813 against 1 990 500), that
is, line 39 is the overflow interrupt. Between runs
the counter stands still, so the storm happens only with a running
pipeline.

Therefore the previous picture "frames overflow and are lost" is wrong in
essence: it is not the input that is lost but the output — ISPP begins every frame
(`PIC_START` 28/s) and finishes only a few (`PIC_END` = 2 over the whole
session), and all this time an uncleared overflow flag is hanging.

### What was checked and discarded

- **NR3D** — the suspicion was strong: it is the only stage
  that needs a reference frame and an extra stripe, and the driver requires
  setting `nr3d_off` before initialization. Checked after a clean boot:
  with `NR3D SEL: OFF` the picture is the same, 297 started frames against 2
  finished. **Not the cause.**
- **Statistics rings** (`triBuf_switch_out` via `0x80786905`) —
  116 turns of the run loop, both commands accepted, the counters did not
  move. **Not the cause.**
- **Clearing the status flag** — branch 0x1f68 writes the word back, and
  with an unsuitable base (0x1f64 → 0x2460) `isp_write.part.1` does the same
  and returns to the common path. The flag is cleared in
  both cases. **Not the cause.**
- **`Vi Overflow Count` = 0** with `ISPP OVERFLOW Total` ≈ 2 million —
  these are different overflows, and there is no input (Vi) overflow at all.
  One more confirmation that the input is healthy.

## VPU is in low power mode

`trace_on` produced no output either in `dmesg` or in `/proc/driver/trace`
(that one has its own: "Media Mem Trace Not Create!"). On the other hand a **separate
node `/proc/driver/vpu`** was found, and it shows the main thing:

```
            VPU STATUS
SDK    VERSION : V1.1.1 17.0.1(build 006)(g873427b)@2023-01-30
DRIVER VERSION : g5e638b64
[Low Power Mode]
```

The output breaks off at the line `[Low Power Mode]`. In a working stock
everything else comes in its place — the strings are next to it in `isp.ko`:

```
Video Input:  [Width] [Height] [Frame Rate]
Video Process Info:
  [SYSTEM STATUS]:
      PIC_END_IRQ_CNT  PIC_START_IRQ_CNT
      PIC_KICKOFF_CNT  PIC_BLK_SYNC_CNT
```

The mode persists **even with a running pipeline**: ISPP at that time
starts frames at the sensor rate, but VPU does not take them.

### How the flag works

`media_is_low_power_mode` (media_process.ko 0x6d00) checks the object's
magic (`0x2019a354` or `0x2019b859`) and returns true when
**field `+8` is zero**. That is all.

`media_close_low_power` (0x721c) sets `[obj+8] = 1` and calls
**`media_enable_clk`** — that is, enables clocking. This also
explains the symptom: ISPP begins a frame, while the stage behind it stands
without a clock and does not finish the frame.

The object is one and the same in both places: `isp.ko` passes
`[vpu] + 0x3f84` both to the check (0x6c3c) and to the close (0x8f20).

### The keyword is lowpoweroff

Exiting the mode is called from `vpu_parse_cmdline`, and this function
serves **both `/proc/driver/vpu`** (`vpu_write_proc` 0x66a8) and
module loading (`vpu_hook_drv_init` 0x69d0).

The word was found through the relocation table: the branch to `media_close_low_power`
comes from `0x8368`, where `strncasecmp` compares **11 characters** with the label
`.LC128` = **`lowpoweroff`**. The string is also in the module's list of command
names, but it is not in `help` — the command is undocumented.

**The command does not work — verified by independent signs.**

The previous conclusion "could not submit it" relied on the report breaking off and therefore
proved nothing: the `[Low Power Mode]` line cuts off the **whole**
rest of `/proc/driver/vpu`, including the command state lines
(`Circle Buf En`, `use cache`), so not a single VPU command can be
checked from this report.

A check via `clk_summary` (a sign other than the report) showed
unambiguously: neither on an idle pipeline nor on a running one does the
`lowpoweroff` command enable the clocking — `veu_clk`, `jpeg_clk`,
`bgm_clk` remain at `enable_cnt 0`.

That proc commands are accepted at all was confirmed separately on the
`isp` node: `nr3d_off` / `nr3d_on` properly toggle `NR3D SEL`.

The cause is apparently that the **clock enable handler is not
registered**: `media_enable_clk` (0x6d74) calls the pointer
`[obj+0x24]`, and `vpu_init_low_power` in isp.ko (0xbeb8) is a stub
of two instructions, `mov r0, #0; bx lr`. Field `[obj+4]` (0x6da0)
is also checked in the process and causes an immediate return when zero.

Be careful with the method of resolving labels: the name `.LC137` occurs in the module
**twice** (0xce8 and 0x1cb8), and taking the first hit reads `rst2`
instead of `pts`. The address must be taken from the relocation line for the specific
instruction, not from the symbol table by name.

### Clocking

In `/sys/kernel/debug/clk/clk_summary` with the pipeline up:
`isp_aclk` is enabled (214 MHz), `jpeg_adapt_clk` and `veu_adapt_clk`
are enabled, while `veu_clk`, `jpeg_clk`, `bgm_clk` are **disabled**
(`enable_cnt 0`). That is, the frame consumer blocks stand without a
clock, just as `[Low Power Mode]` says.

## "Low Power Mode" turned out to be a false reading

The task "enable the clock directly" fell away: **there is nothing to enable, and there is no
such mode**. The analysis was carried to the end.

### The ISP clocks are enabled anyway

`isp.ko` knows exactly two clocks — the strings in the module: `isp_aclk` and
`pix_clk. Both are enabled in `clk_summary` (214 MHz each). Only
`veu_clk`, `jpeg_clk` and `bgm_clk` are disabled, but these are the cores of the **encoder,
JPEG and background modeling** — other modules, which we do not
start. Their bus clocks (`veu_hclk_gate`, `veu_adapt_hclk`,
`veu_adapt_clk`, `jpg_hclk_gate`, `jpeg_adapt_clk`) are enabled too.

A clock cannot be enabled via `debugfs`: the `clk_enable_count` and
other files are read-only.

### Why the line is printed

`media_is_low_power_mode` (0x6d00) returns:

| condition | return |
|---|---|
| `r0 == 0` | **-1** (`mvn r0, #0`, 0x6d38) |
| magic did not match | **-1** |
| magic matched | `[obj+8] == 0`, that is 0 or 1 |

And the printing code (`vpu_proc` 0x6c40) checks `cmp r0, #0 / bne`.
**Minus one is not equal to zero — so `[Low Power Mode]` gets printed.**

And the object is not initialized: the magic and the clock handler are set by
`media_init_low_power` (media_process.ko 0x7308), while in isp.ko
`vpu_init_low_power` (0xbeb8) is a **stub of two instructions**,
`mov r0, #0; bx lr`. The magic remains zero.

That is also why `media_close_low_power` does nothing: it exits at
the very first magic check (0x7238).

**Bottom line: the `[Low Power Mode]` line means "the power saving object is not
initialized", not "the block is powered off".** On stock it is printed
in exactly the same way — the stub function belongs to the vendor module
itself, not to our configuration.

This also explains why the report breaks off: the `bne 72b8` branch takes
printing to the end, skipping `Video Input`, `PIC_KICKOFF_CNT` and the command
state lines. Therefore **not a single VPU command can be checked through
`/proc/driver/vpu`** — the report always breaks off at this line.

## MIPI is fine: the stream flows and breaks off only with the probe

(The previous analysis is left below — it relied on measurements taken
AFTER the probe exited, and its conclusion is wrong. Correction at the end.)

## [outdated] MIPI freezes in the middle of a frame

The **`/proc/driver/mipi`** node (the third isp.ko node, printed by its
`v_seq_show` at 0x2b7c — it has no power saving check, so
it does not break off) gives a direct count of receiver frames.

Measurement on a running pipeline, four samples 3 s apart:

```
mipi start=3100 end=3099
mipi start=3100 end=3099
mipi start=3100 end=3099
mipi start=3100 end=3099
```

**The counters stand still**, and `start` is one ahead of `end`: a frame has begun and
not finished. Meanwhile `overflow: 0`, the geometry is correct (1920x1080),
`mipi lane: 1`.

In the same window the ISPP counter grew: 50 → 672 over the hold.

### This refutes the previous conclusion

Earlier I concluded that the input was fine because `ISPP PIC_START` runs
at the sensor rate (28/s at 25 fps). The conclusion is wrong: **`PIC_START`
grows even when MIPI is not delivering a single frame**. So it is
not a count of received frames but something else — most likely repeated
attempts after a reset caused by the overflow.

The real indicator of the input is `sframe start/end` in `/proc/driver/mipi`, and
it says the opposite: **reception has stalled**, exactly in the middle of a frame.

### What this agrees with

The picture fits the other numbers: `ISPP PIC_END`, `IPF PIC_START`
and `IPF PIC_END` freeze at 2 because after the second frame the receiver
no longer completes anything. `ISPP OVERFLOW` hammers 182 thousand/s —
this is overflow on the unfinished frame, not lost frames.

### A caveat about reproducibility

Runs do not go the same way: in some of them the pipeline does not start
at all (all counters zero, MIPI standing since last time). Such runs
must be told apart — by the line "ISP IS COUNTING FRAMES" in the probe
output, otherwise the MIPI measurements are meaningless.

## Correction: the MIPI receiver is fine

The conclusion "reception stalls in the middle of a frame" was a measurement error: I took
`/proc/driver/mipi` **after** the probe had finished its hold and
exited. A stopped stream looks exactly like a hung one —
the counters stand, `start` is one ahead of `end`.

Sampling 2 s apart, starting BEFORE the stream start (`--hold 60`):

```
 1 no  4667
 2 no  4667
 3 yes 4690
 4 yes 4741
...
30 yes 6061
```

The stream runs **all 56 seconds without a single break**: 1371 frames,
25.1 fps — exactly the sensor rate. The `sensor input data` flag
stays `yes` all that time and returns to `no` only when
the probe exits.

With a short hold (`--hold 30`) the stream likewise ran right up to the probe's
exit and did not break off by itself.

### Receiver state with the stream running

```
sframe start: 6279     sframe end: 6278
overflow: 0            sensor input data: yes
sf width: 1920         sf heigh: 1080
mipi lane: 1           wdr mode: OFF
phy/pkt/frame fatal status: ok
phy/pkt/frame status:       ok
```

Not a single error. The `start`/`end` difference of one is a frame in
the process of being received, the normal state of a live stream.

### What this means

The ISP counters at the same moment:

```
Detect frame size: 6348x1350   Detect input size: 1920x1080
ISPP PIC_START Total: 5378     ISPP PIC_END Total:   22
IPF  PIC_START Total:   22     IPF  PIC_END Total:   22
ISPP OVERFLOW Total: 31424143
```

So: **the sensor is streaming, MIPI receives without errors, the geometry is correct
and recognized** (`Detect input size: 1920x1080`), yet ISPP still
finishes 22 frames out of 5378.

The break remains where it was — between `ISPP PIC_START` and
`ISPP PIC_END`, that is, **inside the ISP processing itself**, not at the input
and not at the output.

## The VPU busy flag and counters: analyzed

### How `[base+0xf64]` works

It is the **"VPU is busy processing a frame" flag**, and the protocol around it
is symmetric:

| address | what it does |
|---|---|
| 0x1276c (PIC_START branch) | **sets** the flag to 1, increments `PIC_START_IRQ_CNT` |
| 0x1287c (PIC_END branch) | **clears** the flag to 0, increments `PIC_END_IRQ_CNT` |
| 0xc76c (`vpu_hw_reset_clr`) | clears to 0 |
| 0xc88c (`vpu_hw_reset`) | clears to 0 |
| 0xc988 (`vpu_kickoff_by_isp`) | **reads**: if non-zero — `vpu_hw_reset` and a retry instead of the kick |

Next to it lies the **pending frame counter `[base+0xf68]`** (0x12a54):
if it is zero the handler silently returns; otherwise it decrements it by
one, looks up the handler of type 19 (`vpu_kickoff_by_isp`), sets the
busy flag and calls `vpu_reg_set_mode` (0x12a94), which is what
starts the hardware.

### Counter addresses found

Taken from the printing code `vpu_proc` (0x6d00..0x6d38) by matching
with the line labels:

| field | counter |
|---|---|
| `+0xf6c` | `PIC_END_IRQ_CNT` |
| `+0xf70` | `PIC_START_IRQ_CNT` |
| `+0xf74` | **`PIC_KICKOFF_CNT`** |
| `+0xf64` | busy flag |
| `+0xf68` | pending frame counter |

The address is computed from `.bss` of the isp module (`/sys/module/isp/sections/.bss`,
ours is `0xbf064e00`) plus `0x3000`. There is nothing to read it from the camera with yet:
`/dev/kmem` and `/proc/kcore` are absent, and `/dev/mem` does not reach the
module area (vmalloc, `0xbf...`) — it is not linear with respect to
RAM, which starts at `0xa0000000`. A kernel module is needed, and the project has
no 4.9.129 source tree.

### The theory "the flag is set, everything goes to reset" — DISCARDED

It would explain the whole picture, but the arithmetic refutes it:

```
ISPP PIC_START Total: 6266
ISPP PIC_END   Total:   26
ISP Soft Reset Total:   24
```

If every unfinished frame ran into a set flag and
went into `vpu_hw_reset`, there would be about **6240** resets. There are **24** —
that is, about as many as there are **completed** frames (26).

A reset does not happen on every unfinished frame. So frames
are lost **before** they reach the kick, not at the busy check.

### What this leaves

`Vi Overflow Count: 0` with `ISPP OVERFLOW Total` = 37 133 007. These two
overflows are of different kinds, and there is no input overflow at all — even though
the sensor and MIPI, as established above, work properly.

## ISPP OVERFLOW: what was established by measurement

### The bit and its handling

The overflow arrives as **bit 2** of the status word `0x0004`
(`tst r5, #4` at 0x2038 → branch 0x2468). The branch only counts
(`+0x294` and `+0x348`) and under three conditions goes into `vpu_hook_reset`:
`[+0xb9c]` must be zero, `[+0xba0]` equal to 1, and bit 0 in `[+0xc48]`
set. The flag is cleared by writing the word back into register `+0x04`
(0x1f68), or through `isp_write.part.1` (0x2460) if the mapping
base failed the check — both paths clear it.

`0x0004` cannot be read on a live camera: the handler clears the flag
faster than `ispdump` can read it — all samples give zeros.

### The storm lasts exactly ~20 seconds and ends by itself

Measurement of interrupt 39 (this is the overflow) at 2 s intervals:

```
 1 data=no  irq39=0
 2 data=no  irq39=138165
 3 data=yes irq39=323913
 ...
11 data=yes irq39=71559
12 data=yes irq39=0        <- ended
13 data=no  irq39=0
```

In total **2 815 216 interrupts in ~20 s, that is 140 760 per second**.

Three conclusions from this picture:

1. **The storm starts BEFORE frames begin to flow** (sample 2:
   `data=no`, but already 138 thousand interrupts). So it is produced
   not by the arrival of frames but by the pipeline start itself.
2. **It ends by itself while the sensor is still streaming** (sample 12:
   `data=yes`, zero interrupts). That is, it is not a permanent
   state.
3. **The duration is the same with `--hold 25` and `--hold 50`** — that
   is, it is not the probe exiting that cuts it off.

### The `--no-kick` option and something unexpected about the sensor

The `--no-kick` option was added: the pipeline comes up, but `isp_sensor_kick`
is not called. A measurement with it gave **the very same picture** — and, more importantly,
`sensor input data` still went to `yes`.

So **the stream from the sensor starts earlier**, somewhere in the cv2003
setup, and `isp_sensor_kick` does not start it. This is worth keeping in mind: the step
that I considered the stream start is not it.

### What the check did not give

The "pipeline without sensor" experiment (`--no-sensor`) could not be carried out at
first: the probe crashed. My earlier conclusion "without the sensor there are no
overflows" was based on such a run — it is **invalid**. The crash
is analyzed and fixed, see below.

## The crash with --no-sensor: it was a kernel oops

"Segmentation fault" was misleading — it was not the probe that crashed but the
**kernel**, and it was brought down by **closing `/dev/isp`**:

```
Unable to handle kernel paging request at virtual address 00001b80
PC is at vpu_get_cur_frm_pts64+0x2c/0x34 [isp]
  vpu_get_cur_frm_pts64 <- vpu_loopbuf_reset <- vpu_hw_reset
  <- vpu_drv_release <- vpu_hook_drv_release <- isp_driver_release
  <- fh81_isp_release <- __fput
```

The cause is in `vpu_get_cur_frm_pts64` (0xce24), instruction 0xce50:

```
ce40: ldr  r3, [r3, #0xf8]    <- THIS field is checked
ce44: cmp  r3, #0
ce48: popeq                    <- and only it
ce4c: add  r5, r5, #0x1b80     <- r5 = [vpu][0x104] + 0x1b80
ce50: ldrd r0, [r5]            <- crash
```

`r5` is taken from `[vpu][0x104]` — the group pointer, which is set by
**`vpu_create_grp` only** (0xd470), that is, our `sys_init_mem`. Without the
sensor we never got to it, the pointer stayed zero, and the read
went to address `0x1b80`. The check at 0xce44 looks at another field
(`[vpu][0xf8]`) and does not protect against a null pointer — **a driver
flaw**.

Confirmation from the oops: `r4 = r6 = 0xbf064f14` is exactly the global
`vpu` (module `.bss` + 0x114), and `r5 = 0x1b80`.

### Why this is bad besides the crash

The process remains a **zombie** (`[libc.so]` in `ps`), unkillable, because
the release handler crashed halfway. The camera needs a reboot.

### How it was fixed

Not closing the descriptor **does not help**: `vpu_drv_release` (0xee9c)
calls `vpu_hw_reset` unconditionally, and the kernel calls release on
process termination too. Verified on the camera: the crash repeated.

The working solution is to **create the group before exiting**. In the `--no-sensor` branch
the VPSS system memory is now brought up (`vpss_sys_init_mem`), which also
creates the group. After this `--no-sensor` runs completely: all
ten registers are printed, `oops: 0`, no zombie.

## The "pipeline without sensor" experiment: no overflows at all

It was for this experiment that the crash was fixed. Now `--no-sensor` goes
all the way: buffers, arming VI, VPSS (3 channels), pipeline start.
The sensor is not touched at all, the geometry is taken from `ISP_W/H`,
the stream is not started.

It turned out that exactly two steps require the sensor — `isp_sensor_up` and
`isp_sensor_kick`. `isp_sensor_arm` (arming VI) is just ioctl
`0x6919` to `/dev/isp`, it needs no sensor, and `isp_sensor_down`
is protected by a NULL check.

### Result

The pipeline is started (`ctrl 0x00000005, mode 0x00000005`), 201 turns of the
run loop, a 25 s hold. Measurement of interrupt 39 at 2 s intervals,
twenty samples in a row:

```
1 irq39=0  2 irq39=0  ...  20 irq39=0
```

Driver counters after the experiment:

```
ISPP PIC_START Total: 0     ISPP PIC_END Total: 0
IPF  PIC_START Total: 0     IPF  PIC_END Total: 0
ISPP OVERFLOW  Total: 0
Detect frame size: 0x0      Detect input size: 0x0
```

**Zero everywhere.** The camera is intact: `oops: 0`, no zombie.

### Two conclusions

1. **The overflow is produced by frames, not by the pipeline start.** An empty
   pipeline runs as long as you like without a single overflow.
   The earlier observation "the storm starts when `sensor input data`
   is still `no`" is explained by coarse sampling: a 2 s step, while the stream was already
   flowing by the middle of the interval.

2. **`ISPP PIC_START` counts real frames, not attempts.** This
   closes the question left from the analysis of the busy flag: there
   I assumed that the counter might grow from retries after a reset.
   It does not — without frames it is strictly zero.

Together with the earlier measurements this finally localizes the break: frames
arrive (MIPI is fine), ISPP begins them (`PIC_START` grows at the
sensor rate) but finishes only a few, and each unfinished
frame produces an overflow storm of ~20 seconds.

## Ghidra: decompilation to C and what it showed at once

Ghidra 11.3.1 (`/opt/ghidra_11.3.1_PUBLIC`) appeared on the system, and
headless mode works. The analysis script is in
`custom/tools/ghidra_decomp.sh` + `Decomp.java`.

The very first thing it did was close a question I had been struggling with for several
sessions.

### The overflow storm was a consequence of autoreset_off

The bit 2 branch in `handle_isp_interrupt`, in C:

```c
if ((param_1 & 4) != 0) {
    iVar3 = *(int *)(fh81_isp + 0xb9c);
    *(int *)(fh81_isp + 0x294) = ... + 1;   /* current counter */
    *(int *)(iVar4 + 0x348) = *piVar1 + 1;  /* ISPP OVERFLOW Total */
    if ((iVar3 == 0) && (*(int *)(iVar4 + 0xba0) == 1)) {
        ...
        vpu_hook_reset();
        return;
    }
}
return;
```

**A reset happens only when `[0xba0] == 1`.** And `[0xba0]` is
exactly the auto-reset flag: `isp_parse_cmdline` sets it to 1 on the command
`autoreset_on` and to 0 on `autoreset_off`.

That is, with `autoreset_off` the handler only counts and exits, the overflow
flag in hardware is not cleared, the interrupt re-enters — and gives
those very 140 thousand per second.

### A measurement confirmed it

The same conditions, the only difference being the auto-reset:

| | overflows in 2 s |
|---|---|
| `autoreset_off` | ~330 000 |
| `autoreset_on` | **150** |

A difference of **2200 times**. With auto-reset the counters become meaningful:

```
ISPP PIC_START Total:   401
ISPP OVERFLOW  Total:   399
ISP Soft Reset Total:   402
ISPP PIC_END   Total:     2
```

**One reset per frame.** 75 overflows per second is exactly 3 per
frame at 25 fps.

### What this changes

The real picture is simpler than before: **every frame overflows and
causes an ISP reset**. There is no storm as a separate phenomenon, it was
an artifact of my own debug setting.

Hence also the old riddle "the storm lasts ~20 s and ends by itself": it was not the
storm ending but the stream breaking off — I was measuring after the
probe had exited.

**Conclusion for the method: `autoreset_off` distorts the picture and is unfit
for measurements.** It was needed to make `Detect frame size` show
`6348x1350`, but at the price of the overflow no longer being handled.

## The frame processing cycle in handle_isp_interrupt (Ghidra analysis)

Decompiling the handler showed the whole cycle. The state is kept in the
global flag `isp_pipeline_ok_flag` (module `.bss`, offset `0x8`).

**Bit 1 — ISPP PIC_END** (the frame is completed):
```c
if ((param_1 & 2) != 0) {
    isp_pipeline_ok_flag = 1;          /* pipeline ready for the next one */
    [0x28c]++; [0x340]++;              /* ISPP PIC_END, and Total */
    triBuf_switch_in(fh81_isp + 0xe0); /* turn the buffer ring */
    ispf_get_stat();
    [0x14] = 1; __wake_up([0x40]);     /* wake the statistics waiter */
    vpu_hook_interrupt(2);             /* hand the frame to VPU */
}
```

**Bit 17 (`0x20000`) — IPF PIC_START**, and here is the key:
```c
if ((param_1 & 0x20000) != 0) {
    if ((isp_pipeline_ok_flag == 0) && ([0xb9c] == 0) && ([0xba0] == 1)) {
        [0xc54]++;                     /* just count and leave */
        goto skip;                     /* vpu_hook_interrupt is NOT called */
    }
    isp_pipeline_ok_flag = 0;          /* busy until the next PIC_END */
    [0x290]++; [0x344]++;              /* IPF PIC_START, and Total */
    vpu_hook_interrupt(0x20000);
}
```

That is, **IPF PIC_START is blocked until ISPP PIC_END has arrived**. This
is not an IPF failure: the driver itself does not let it through if the previous frame did not
complete. The measured `IPF PIC_START Total = 2` with `ISPP PIC_END
Total = 2` is not a coincidence but a direct consequence of this check.

**Bit 2 — OVERFLOW:**
```c
if ((param_1 & 4) != 0) {
    [0x294]++; [0x348]++;              /* ISPP OVERFLOW, and Total */
    if (([0xb9c] == 0) && ([0xba0] == 1)) {   /* 0xba0 — auto-reset flag */
        [0xc4c]++;                     /* "Vi Overflow Count" — actually
                                          the counter of performed resets */
        if ([0xc48] & 1) ...           /* 0xc48 — debug breakpoint */
        else vpu_hook_reset();
    }
}
```

### What `Vi Overflow Count` really means

Not a VI input overflow, as one might think from the name: it is field
`0xc4c`, which is incremented **only inside the reset branch**. That is why
it always equals the number of overflows for which a reset was done.

### The reset does not touch the ISP input

```c
undefined4 vpu_hook_reset(void) {
    iVar1 = *(int *)(vpu + 0x104);     /* group */
    vpu_hw_reset();                    /* resets the VPU, not the ISP input */
    if ((*(uint *)(vpu + 0x3f78) & 4) != 0) fhk_trace_zone_mask(0x7fffff);
    *(int *)(iVar1 + 0x210) += 1;
    return 0;
}
```

The VPU and the buffer rings are reset — the source of the overflow at the ISP input
is not touched. Hence the repetition on every frame.

### The measured picture (clean boot, `--hold 40`, autoreset_on)

| counter | value |
|---|---|
| ISPP PIC_START Total | 401 |
| ISPP OVERFLOW Total | 399 |
| ISPP PIC_END Total | **2** |
| IPF PIC_START Total | 2 |
| IPF PIC_END Total | 2 |
| ISP Soft Reset Total | 400 |
| Vi Overflow Count | 399 |

`401 = 399 + 2`: every started frame **either** overflows **or**
completes, there is no third option. The ISPP PIC_START → PIC_END break is explained
in full: the frame is cut off by the overflow.

### Detect frame size

`6348x0` (field `0x2bc`/`0x2be`), with `ISP Resolution 1920x1080` and
`Detect input size 0x0`. Note that `6348 = 3 × 2116`. The fields are written by
the hardware: in the whole module only `v_seq_show` accesses `0x2bc`/`0x2c4`,
and only for reading.

### Tool: searching for references to strings

`custom/tools/Xrefs.java` + a wrapper — prints which functions reference
a string, by substring. This is how it was found that `Detect frame size` is printed by
`v_seq_show`, and that `Vi Overflow` is not at all what it seems.

## Input configuration: MIPI and VI (Ghidra analysis)

### MIPI configuration commands

`mipi_ioctl` knows exactly two commands, both `_IOR('i', ...)`:

| command | handler | structure size |
|---|---|---|
| `0x40036954` | `mipiCtrl_Init` | 3 bytes |
| `0x40066955` | `mipiWrap_Init` | 6 bytes |

`mipiCtrl_Init` — number of lanes and rate code:
```c
uVar3 = (uint)*(byte *)(param_1 + 2);   /* cfg[2] = number of lanes */
...                                      /* only 1, 2, 4 are valid */
*(uint *)(iVar2 + 4) = uVar3 - 1;        /* stored as lanes-1 */
*(uint *)(iVar1 + 0x28) = uVar5 << 0x10 | uVar5 << 0x18 | uVar5 | uVar5 << 8;
```
Validity check, verified by exhausting values against the decompiled
condition: **1, 2, 4 are accepted; 0, 3, 5 give `0x80254003`**.

`mipiWrap_Init` — only the modes (wdr, vc id, wrap bits) and a hardcoded
`0x6800000`. **There is no geometry in it at all.**

### `mipi lane` — our setting gets through

`mipi_proc_show` prints `(uVar11 & 7) + 1`, reading the very field where
`mipiCtrl_Init` put `lanes - 1`. That is, the report is bound to show
exactly what we sent, and checking the arithmetic confirms it:

| we send | stored | report |
|---|---|---|
| 1 | 0 | 1 |
| 2 | 1 | 2 |
| 4 | 3 | 4 |

**Measured on the camera: `mipi lane: 1`.** The earlier note about "lane 4
versus 1" described the state before configuration, not a discrepancy.

### The `sf width` / `sf heigh` fields are live

Measured: during reception `sf width: 1920, sf heigh: 1080`, after
the stream stops both drop to zero. The hardware fills them, the driver only
reads. The values are exact.

### VI geometry

`vpu_set_vi_attr` (the `SetViAttr` command) checks and lays out:

```c
if ((uVar5 < 0x10) || ([vpu+0xe4] < uVar5)) -> 0x80094003  /* width */
if ((uVar7 < 0x10) || ([vpu+0xe8] < uVar7)) -> 0x80094003  /* height */
if (uVar5 & 1) -> refusal "not align-2"                    /* both even */
if (uVar7 & 1) -> refusal "not align-2"
vpu_split_vi(w, h, iVar9 + 0x13c);
[iVar9+0x130] = w; [iVar9+0x134] = h; [iVar9+0x138] = param_2[2];
vpu_refresh_vi(w, h);
```

`vpu_split_vi` **cuts nothing**: it puts `*param_3 = 1`, that is, one
stripe over the whole width. `vpu_refresh_vi` trims the channel and GOSD masks
to the geometry.

`vpu_set_vi_size_cfg(w, h)` writes into the VPU registers:
```c
uVar4 = (w-1 & 0x1fff) | ((w-1 & 0x1fff) << 16);
uVar3 = (h-1 & 0x1fff) | (((h>>1)-1 & 0x1fff) << 16);
[base+0xf04] = [+0xf3c] = [+0xf74] = uVar4;   /* three copies */
[base+0xf0c] = [+0xf44] = [+0xf7c] = uVar3;
```
For 1920x1080: `0x077f077f` and `0x021b0437`. The upper halfword of the height is
**half** (`h/2-1`), a layout by fields.

### Detect frame size: 6348x1350 is NOT an error

Measured during reception, with `ISP Resolution 1920x1080` and `Detect
input size 1920x1080`:

```
Detect frame size: 6348x1350
```

The numbers decompose exactly:
* `1350 = 1080 x 5/4` — the full frame height **with vertical blanking**
  (270 lines of blanking);
* `6348 = 3 x 2116`, where 2116 is the width with horizontal blanking
  (196 pixels of blanking);
* register `[0x02e8] line length = 0x960 = 2400 = 1920 x 10/8` —
  the RAW10 line length in bytes, **correct**.

That is, `Detect frame size` shows the full frame with blanking, not
a distorted geometry. The earlier guess about a size mismatch is
**discarded**: the input is configured correctly at all three stages.

### What this leaves

MIPI receives cleanly (`overflow: 0`, 497 frames), the geometry is correct at
MIPI, at VI and in the ISP. So the stage that overflows is **between** the MIPI
receiver and ISPP, and the cause is not the frame sizes.

### One more counter: pipe_conflict

While reading through the decompiled code a fourth event was found —
**bit 3 (`0x8`), "pipeline conflict"**, with fields of its own:

| field | meaning |
|---|---|
| `0x298` / `0x34c` | conflict counter, current and Total |
| `0xc50` | resets performed because of a conflict |

It is handled exactly like an overflow: with auto-reset enabled it
goes to the same `vpu_hook_reset`. In the measurements on the camera it stayed
zero, that is, we have no conflicts.

The debug field `0xc48` (command `breakpoint N`) assigns one bit to
each event: bit 0 — overflow, bit 1 — IPF PIC_START, bit 2 —
pipe_conflict. A set bit turns on full tracing (`fhk_trace_zone_mask`)
**instead of** the reset.

### Where the decompiled C is

`custom/app/doc/disasm/c/` — 14 functions, furnished with detailed
comments: purpose, map of fields and bits, addresses in Ghidra and in
`objdump`, as well as discarded theories and pitfalls right next to the code that
refuted them. The folder is ignored by git (vendor code), it is reproduced
with the wrapper `custom/tools/ghidra_decomp.sh`.

## Runs disagreeing: it was two measurement errors

Runs gave now `ISPP 401/2`, now strict zeros with the same
497 MIPI frames. There turned out to be two causes, both in the probe.

### Error 1: the current counters were read instead of Total

`read_counters` dropped the whole `HISTORY TOTAL COUNT` block and read the
current ones. And the current ones **are zeroed on every ISP reset**, and there is
one reset per frame. So the probe almost always printed zeros
although frames were flowing — and runs looked divergent out of nowhere.

The trap is a known one (recorded in memory as "look at TOTAL"), but in the probe
itself it sat with the opposite sign: a comment in the code stated outright
that the first block was needed.

Fixed: both blocks are read, `Total` takes priority; a reset counter
was added, plus the mark `(!) current only` if the Total block is not
found.

### Error 2: the loop exited before the hold was over

The fetch loop had `if (failed > 200) break`. With a 60 ms wait
that is ~12 seconds, after which the probe reached the exit and **stopped the
sensor**. Hence:

* the result was the same (`401/2`) with `--hold` 20, 30 and 50;
* `/proc` showed ISPP freezing at 401, followed by MIPI at 497.

I took this for a stop of the pipeline itself and had already begun looking for why
"the whole pipeline stalls from top to bottom". In fact the probe itself
was stopping it. The limit is removed, only the hold time sets the bound.

### What an honest measurement showed (`--hold 60`)

| t | ISPP PIC_START | MIPI sframe | increase/5 s |
|---|---|---|---|
| +25 s | 419 | 419 | — |
| +30 s | 554 | 554 | +135 |
| +40 s | 822 | 823 | +134 |
| +50 s | 1089 | 1090 | +134 |
| +60 s | 1358 | 1358 | +134 |

* **Nothing stalls.** ISPP and MIPI run neck and neck (1358 against
  1358), `sensor input data: yes` all the time.
* The rate is exactly **26.8 fps** — the full sensor rate, without losses.
* ISPP **begins every received frame**: the difference between ISPP and MIPI is within
  one, that is, the stages between them lose no frames at all.

### What follows from this

Three conclusions are discarded at once:

1. "The runs disagree" — it was not the runs that disagreed but the way of reading them.
2. "The pipeline stalls after ~16 s" — the probe was stopping it.
3. "MIPI received 96 frames and ISPP did not start them" — an artifact of the same exit.

**One** real problem remains, but a clear one: `ISPP PIC_END Total = 2`
with 1358 started frames. The pipeline runs at full rate, every
frame begins — and exactly two in the whole run reach the end. And
both at the very start: by the +25 s mark there are already 2, and the number does not grow further.

## The buffer theory is discarded: triBuf is statistics, not frames

The assumption was this: the buffer ring has three slots, `triBuf_switch_in`
is called only from the `PIC_END` branch, so after two frames the buffers
have run out and there is nothing to turn the ring with.

### Ring mechanics

A ring is three slots of 8 bytes (buffer number and timestamp).
`triBuf_init` hands out numbers 0, 1, 2 and sets all stamps to `0xffffffff`.

| function | who calls it | what it does |
|---|---|---|
| `triBuf_switch_in` | `handle_isp_interrupt` | swaps slots [0] and [2], puts a new stamp into [2] |
| `triBuf_switch_out` | `isp_ioctl`, command `0x80786905` | `if ([0x0c] < [0x14])` swaps slots [1] and [2] |
| `triBuf_swap` | **nobody** | unused |
| `triBuf_init` | `init_isp` | as a pair: rings `+0xb8` and `+0xe0` |

The outward turn is driven by comparing **stamps**, not by occupancy. After
`init` the stamps are equal, the condition is false.

### These are statistics rings

Both `switch_in` calls sit inside the bit 1 handler, one after the other, and
each next to its own statistics:

```
0x209c: ring +0xb8, followed by ispp_set_stat_addr, ispp_get_stat
0x2150: ring +0xe0, followed by ispf_get_stat  (the bit 17 branch inside)
```

That is, `triBuf` serves the ISPP and IPF **statistics buffers**. Image
frames go through VPSS/VPU and do not touch these rings at all.

### The decisive measurement

A run with `--no-run`, that is, `switch_out` is **never** called:

```
frames fetched: 0, timed out: 351, run loop turns: 0
counters: ISPP 664/2  IPF 2/2  overflow 662  resets 662
```

664 started frames and **still the same 2 completions**. The outward turn has
no effect whatsoever on frame completion — the theory is closed.

### Along the way: an error in my bit map, fixed

While analyzing the rings I first decided that bit 1 was IPF PIC_END (by the
counters `0x28c`/`0x340` next to the second `switch_in`). A check of
`tst r5, #2` showed that bit 1 is **ISPP PIC_END** (`0x284`/`0x338`),
as it was in the map, and the second `switch_in` lies in the nested branch
`tst r5, #0x20000` — IPF PIC_START. The bit map is correct, what was wrong was
my intermediate "correction".

## ISP register comparison: before start, running, in the stuck state

Four full snapshots were taken (`ispdump --all`, 3216 registers):

| snapshot | state | ISPP PIC_START/END |
|---|---|---|
| t0 | clean boot, pipeline not started | — |
| t1 | 14 s after start | 270 / 2 |
| t2 | after 34 s | 952 / 2 |
| t3 | after 54 s | 1462 / 2 |

### VI geometry confirmed by observation

The registers written by `vpu_set_vi_size_cfg` matched the calculation
**exactly** and stay unchanged in all three running snapshots:

| address | t0 | t1 = t2 = t3 | calculation |
|---|---|---|---|
| `0x0f04`, `0x0f3c`, `0x0f74` | 0 | `0x077f077f` | `0x077f077f` |
| `0x0f0c`, `0x0f44`, `0x0f7c` | 0 | `0x021b0437` | `0x021b0437` |

Three copies, as in the code. The geometry does not drift.

### What changes between t1 and t3

Of the 3216 registers **ten** change, the rest are frozen solid.
Six of them dropped to zero between t1 and t2 and never recovered:

| address | t0 | t1 | t2 = t3 |
|---|---|---|---|
| `0x1434` | 0 | `0x000a0000` | 0 |
| `0x1438` | 0 | `0x0006000a` | 0 |
| `0x1440` | 0 | `0x00000065` | 0 |
| `0x1448` | 0 | `0x00000001` | 0 |
| `0x1464` | 0 | `0x007c53cd` | `0x00000005` |
| `0x146c` | 0 | `0x0000107e` | 0 |

### The zeroing is an effect, not a cause

The t0 snapshot gave the key: **after a clean boot these registers are already zero**.
That is, the hardware fills them only while frames reach the end, and the
zeroing is a return to the initial state once completions stopped.
There were two completions, both at the start: they made it into t1 but not into t2.

Taking this for the cause would have been a mistake — I almost made it.

### The source of `Detect frame size` found

Register `0x1460` in the running state held `0x078018cc`:

* upper halfword `0x0780` = **1920** (width)
* lower `0x18cc` = **6348** — that very number from the report

In the stuck state only `0x18cc` remains and the width disappears —
exactly as in the report, where `Detect frame size` drops to `6348x0` and
`Detect input size` to `0x0`. The driver does not access `0x14xx` at a fixed
offset: access goes through `isp_read` with a computed
address, so these registers are not found by searching for the offset.

### Clock counters

`0x1420` and `0x1424` grow continuously and are not tied to frames: a measurement of
three samples 3 s apart gave a steady **1.16 MHz**. These are free-running
counters, useless for frame diagnostics.

### What remains

The snapshot gave no stuck bit that could be reset: everything that
differs in the stuck state is **zeroed** fields, that is,
consequences. The ISP configuration and VI geometry are unchanged and
correct in all snapshots.

So the cause is not in the contents of the ISP registers: the pipeline is configured
correctly and stays correctly configured the whole time it runs.

## Checking the isp_ioctl commands: we send 7 of 45, but nothing important is unsent

The full list was taken from the decompilation of `isp_ioctl` (1123 lines of C).

### Commands with an argument: 38

We send 5: `0x40016911` (statistics readiness), `0x40016920` (statistics
buffer), `0x40046909` (counter), `0x40786904` (addresses),
`0x80786905` (statistics read). The other 33 are settings of individual
ISP units (gamma, DRC, noise reduction and so on), they have nothing to do with
a frame getting through.

Plus two MIPI commands in the separate `mipi_ioctl` handler:
`0x40036954` and `0x40066955`, we send both.

### Action commands (_IO without argument): 9

These were worth checking specially — they are not settings but orders.

| command | what it does | do we send it |
|---|---|---|
| `0x690a` | `isp_start()` | **yes** |
| `0x6919` | `memzero(0x284, 0xb4)`, `[0x364]=1`, `[0x368]=1` | **yes** |
| `0x6925` | `[0xc5c]++`, `vpu_hook_reset()` — "isp_rst" | no |
| `0x6934` | `media_free_isp_ram()` | no |
| `0x690b` | `return 0` — dummy | no |
| `0x690d` | `return 0` — dummy | no |
| `0x6910` | `return 0` — dummy | no |
| `0x6922` | `return 0` — dummy | no |
| `0x692e`, `0x692f` | `return 0` — dummy | no |

**Five of the seven unsent ones are dummies**, they return zero and do
nothing. `0x6934` frees ISP memory (we do not need it), `0x6925` is a
reset, which happens automatically on overflow anyway.

### The ARM_VI mechanism analyzed

```c
if (param_1 == 0x6919) {
    __memzero(fh81_isp + 0x284, 0xb4);   /* current counters 0x284..0x337 */
    *(undefined4 *)(fh81_isp + 0x364) = 1;
    *(undefined4 *)(iVar2 + 0x368) = 1;
    return 0;
}
```

`[0x364]` is read at the **very beginning** of `handle_isp_interrupt` (0x1f40):

```
1f40: ldr r3, [r3, #868]   ; 0x364
1f44: cmp r3, #1
1f48: beq 2458             -> bl init_isp, then return to processing
```

And `init_isp` (0x1eb4):
* `[0x3b4] = 1`, `[0x364] = 0` (the flag is cleared, it will not fire again);
* `triBuf_init` of both rings;
* **`isp_pipeline_ok_flag = 1`** — confirmed by the relocation:
  `str r3, [r4, #8]` with `r4 = .LANCHOR0`, and `nm` gives
  `00000008 b isp_pipeline_ok_flag`.

Hence the theory: completions stop because there is nobody to raise the flag,
and we send `ARM_VI` only once, at configuration.

### The theory was checked on the camera and discarded

The `--rearm N` option was added — resending `ARM_VI` every N turns.

```
--hold 30 --rearm 25: 18 resends, ISPP 798/2, overflow 796
```

Still the same **2 completions**.

To make sure that the resend really works, an observable sign
was needed. `[0x3b4]` does not get into the report (it is only written), and
in normal mode the zeroing of the current counters is indistinguishable from zeroing
by a reset. So the experiment was repeated with `autoreset_off`, where there are no resets:

| t | current | Total |
|---|---|---|
| +12 s | 66 | 233 |
| +18 s | 116 | 399 |

Total grew by 166, current by 50. A lag of 116 means that
the current one **was zeroed between samples**, and there were no resets: it was zeroed by
`ARM_VI`. So `init_isp` really is called and
`isp_pipeline_ok_flag` is raised — yet there are still two completions.

**The problem is not that there is nobody to raise the flag.**

## What ispp_get_stat and ispf_get_stat read

### Layout

`ispf_get_stat` (IPF PIC_START branch) reads **one** register `[0x0c94]`
and puts it into the array `[0xdc]` at buffer index `[0xe0]`.

`ispp_get_stat` (ISPP PIC_END branch) assembles a statistics block:

| where | what |
|---|---|
| block+0x2000 | registers `0x0498..0x04c4` |
| block+0x6030 | 0x90 bytes from `0x1500` |
| block+0x60c0 | `[0x0270]` |
| block+0x60c4 | `[0x0274] & 0xffffff` |

The block size is `0x60c8` = 24776 bytes, address = `pbase + idx * 0x60c8`.

`ispp_set_stat_addr` writes physical addresses **into hardware registers**:
`[0x524] = pbase + idx*0x60c8`, `[0x4ec]` = the same `+ 0x2030`.

### The statistics addresses are set correctly

Measured: `[0x0524] = 0xa2580200`, `[0x04ec] = 0xa2582230`, the difference is
exactly `0x2030`. The formula matches exactly, `idx = 0`, the address lies in our
VPSS buffer (`vpu-sys paddr 0xa2580000`). This part of the configuration is sound.

### The resulting frame fields are empty

`[0x0270]`, `[0x0274]`, `[0x0c94]` are **zero in all measurements**: before
start, at 73, 145..538, 270, 952 and 1462 frames. There are no writes to them anywhere
in the module, only reads: the hardware fills them when a frame is processed.

The zeros agree with `PIC_END = 2` but give no cause — like the zeroing
of the `0x14xx` block, this is a consequence of non-completion, not its source.

### Two refinements from the measurements

**Completions happen in the first ~6 seconds.** They could not be caught by sampling
even from the camera itself: by the first sample there are already 73 frames, and
still 2 completions. This is a fact in itself — they happen at the very
beginning and never repeat.

**The `[0x1500]` block is uninitialized memory, not statistics.** In
all snapshots it holds the same non-zero values, including the snapshot **before
start**. Taking them for data would be a mistake.

### A wrong comment in our code fixed

In `isp_core.c`, `isp_core_run_once` had: "without this the triple buffer
rings do not turn, and the pipeline stalls after filling them". This has been
refuted twice: `triBuf` serves the statistics buffers, not frame
ones, and a run with `--no-run` gave the same 2 completions over 664 frames.
The comment is fixed.

## Dependence of the number of completions on the number of buffers: not confirmed

The `--frames N` option sets the **statistics** buffers, not image frame buffers:
the block size `0x60c8` is the size of a statistics block, and `N` goes into
register `+0xf8` ("number of records") and into `+0xd0` (index bound, with
a margin of one).

So the coincidence "2 buffers by default and exactly 2 completions"
turned out to be accidental.

| `--frames` | ISPP PIC_START | PIC_END | overflow |
|---|---|---|---|
| 2 (default) | 1358 | **2** | 1356 |
| 4 | 545 | **2** | 543 |

The number of completions did not change. The runs with `--frames 1` and `--frames 8`
could not be carried through: the camera stopped responding (SSH unavailable, UART
silent on input — dead kernel), a reboot by power cycle is needed.

The conclusion is preliminary, but from the two available points there is no dependence —
which agrees with the analysis: image frame buffers are allocated through
VPSS, not by this option.

## VPSS channel frame buffers: still two completions

The real image frame buffers are set not by `--frames` but by the command
`/proc/driver/vpu`:

```
buf_[chan]_[number]      channel number 0..2, number of buffers 1..10
```

The handler `vpu_chn_set_buf_num`:

```c
uVar2 = *(int *)(vpu + 0x4c) - 1;           /* highest channel number */
if (uVar2 < param_1) -> 0x80094003 INVALID_PARAM
else if (*(int *)(vpu + 0x10) == 0) {        /* ONLY before VPU start */
    if (param_2 == 0) param_2 = 1;
    else if (9 < param_2) param_2 = 10;      /* clamp to 1..10 */
    (&DAT_00030230)[param_1 * 0xd] = param_2;
}
else -> 0x80094001                            /* already started — refusal */
```

### The command works: verified by memory

| buffers | channel 0 memory | ISPP PIC_START | PIC_END |
|---|---|---|---|
| 2 (default) | 6.2 MiB | 1358 | **2** |
| 4 | **12.4 MiB** (measured) | 527 | **2** |
| 6 | not measured | 529 | **2** |
| 8 | **24.6 MiB** (measured) | did not fit into the pool | — |

The arithmetic matches exactly: a 1920x1088 NV12 frame = 3 133 440 B, and
`25 203 712 / 3 133 440 = 8.04`. That is, the number of buffers really does
control the allocation for frames.

With 8 buffers the memory did not fit into the ISP pool (3 MiB): "VPSS: channel 0
memory was not allocated". This is not a failure but a limit.

### Conclusion

**Exactly 2 completions with any number of buffers**. The theory "the pipeline has nowhere to
put a third frame" is finally discarded.

This also confirmed that `vpu_chn_set_buf_num` accepts a value
only before VPU start: after start it would return `0x80094001`. The command
was sent after a clean boot, before the probe, the driver gave no errors —
while to a deliberately wrong channel 9 it answered
`[INVALID_PARAM]chan_idx:9,need:[0~2]`, which proves that the commands
get through.

## Reference: register snapshot of a working stock

The stock `ipcam` was started straight from `/tmp` (unpacking
`ipcam.lzma` via `lzma -d`, as `run.sh` does), **without** `run.sh` and
its services. An `ispdump --all` snapshot was taken, then stock was shut down and the camera
rebooted — after stock this is mandatory.

### Reference counters

```
ISPP 474/473   IPF_START 474   ovf 0
sframe start: 474   sensor input data: yes
```

After a few seconds: `647/646`.

**473 completions out of 474 and ZERO overflows.** For comparison, ours:
1358 started, 2 completions, 1356 overflows. This is the reference to
be reached.

### The main find: stock sets five output addresses, we set two

| address | STOCK | ours | what it is |
|---|---|---|---|
| `0x1350` | `a0000000` | `a2888000` | output address 1 — **both** |
| `0x1354` | `a0384000` | `a2a86000` | output address 2 — **both** |
| `0x1358` | `0a000a00` | `07800780` | line stride (2560 / 1920) |
| `0x135c` | `a2ab2c00` | **0** | address 3 — **stock only** |
| `0x1360` | `a2b23400` | **0** | address 4 — **stock only** |
| `0x1364` | `02c002c0` | `01b00360` | stride (704 / 432,864) |
| `0x1368` | `a2c05000` | **0** | address 5 — **stock only** |

The steps between the stock addresses differ: `0x135c -> 0x1360` is 450 KiB,
`0x1360 -> 0x1368` is 903 KiB. That is, this is not a ring of identical
buffers but areas of different size — looks like a pyramid of downscaled
copies of the frame.

### Two more blocks, empty in ours

**`0x0c00..0x0c28`** — stock filled it with a descending staircase:
`00030003, 00030003, 00020002, 00020002, 00020002, 00010001 ...`,
the last is `00000001`. In ours they are all zeros.

**`0x02a0`, `0x02a4`, `0x02cc`, `0x02dc`, `0x02e0`** — more addresses and
flags that stock sets and we do not (`a2f37500`, `0x0f`, `1`,
`a2f3fe80`, `0x0f`).

### Geometry: stock runs at 2560x1440

| register | stock | ours |
|---|---|---|
| `0x0f08` | 2559 | 1919 |
| `0x0f10` | 1439 | 1087 |
| `0x1204` | 2559/1439 | 1919/1087 |

This is expected: stock upscales to 1440p (the cv2003 sensor only gives
1080p). By itself the difference is no problem, but when comparing registers
keep in mind that this is exactly why the stock numbers are larger.

### What this gives us

For the first time there is a direct answer instead of trying versions: **we do not fill in the three
output addresses and two register blocks** that the working stock firmware
does fill in. The next step is to find out from the decompilation which command
sets them, and send it.

## Sensor check: the camera is not 8MP

The 8 MP claimed by the manufacturer is not confirmed — checked
in several independent ways.

### ID read from the hardware

```
i2ctransfer -y -f 0 w2@0x35 0x30 0x03 r1   ->  0x20
i2ctransfer -y -f 0 w2@0x35 0x30 0x02 r1   ->  0x04
i2ctransfer -y -f 0 w2@0x35 0x30 0x7a r1   ->  0x02
i2ctransfer -y -f 0 w2@0x35 0x31 0x38 r1   ->  0x03
```

ID = **0x2004**, exactly as our code expects. The cv2003 sensor is confirmed.

The ordinary `i2cget` will not do for this: it does not accept 16-bit register
addresses ("number 0x3002 is not in 0..255 range"), you need
`i2ctransfer` with `w2@`.

### The stock ISP input is the same as ours

| register | stock | ours |
|---|---|---|
| `0x0130` | `0437077f` | `0437077f` |
| `0x0138` | `0437077f` | `0437077f` |
| `0x02e8` | `00000960` | `00000960` |

`0x0437077f` = 1920x1080, `0x960` = 2400 = 1920 x 10/8 (RAW10
line length). **The sensor physically outputs 1080p**, and the stock firmware receives exactly
the same amount.

### 2560x1440 is upscaling

On the working stock firmware `[0x1204] = 0x059f09ff` (2560x1440) with a
1080p input. The camera configuration confirms it:

```
venc_width0=2560
venc_height0=1440
venc_width1=640
venc_height1=480
```

### 8MP is physically impossible

`/proc/driver/chip`: `ddr_size: 512Mbit` — **64 MiB for everything**. A
3840x2160 NV12 frame takes 11.9 MiB, 24 MiB with two buffers. The firmware has
13 sensors, all 2-megapixel (cv2003, gc2053, gc2063, gc2083,
gc2093, imx307).

The driver version string in stock: `cv2003 20231011 1lane` — this also
confirms a single MIPI lane, which agrees with our measurement
`mipi lane: 1`.

### Conclusion for the work

There is no need to look for input modes larger than 1080p: there are none. 1440p is to be obtained
by upscaling, as the stock firmware does. Our goal is 1080p at the input and 1440p at
the output, that is, exactly what we are configuring.

### Register block 0x1350..0x1368 is not "five addresses" but three output channels

The earlier conclusion ("stock fills in five output addresses, we fill two") was
superficial: I compared columns of values without working out what each
value means. Going through the snapshots showed a different structure.

The block consists of **triples** "Y address, UV address, line stride":

| channel | Y | UV | line stride |
|---|---|---|---|
| 1 | `0x1350` | `0x1354` | `0x1358` |
| 2 | `0x135c` | `0x1360` | `0x1364` |
| 3 | `0x1368` | — | — |

The half-words of the stride register are the **line stride in bytes**, not the width in
pixels. Confirmed by three independent calculations:

- stock, channel 1: stride `0x0a00` = 2560 B, `0xa0384000 - 0xa0000000` =
  3600 KiB, `3600*1024 / 2560` = **1440 lines** — which is the 2560x1440
  from `venc_width0`/`venc_height0` in `ipcam.conf`;
- our channel 1: stride `0x0780` = 1920 B, `0xa2a86000 - 0xa2888000` =
  2040 KiB, `/1920` = **1088 lines** = 1080 rounded up to
  a multiple of 16;
- stock, channel 2: stride `0x02c0` = 704 B — the D1 substream.

Hence a correction to the earlier conclusion: **we fill in our channel 1
completely and correctly** (Y, UV and stride are consistent with each other and give
the correct 1920x1088 geometry). The zeros in `0x135c`/`0x1360`/`0x1368` are
simply the unconfigured channels 2 and 3, that is, the absence of the second and
third streams, not a missed setting of the first one.

Indirect confirmation: in the stock snapshot BEFORE the stream start (`stock_t0`)
all three addresses are zero, while the stride registers are already filled — with the same
values as ours (`0x0780`, `0x01b0/0x0360`). So the stride is set by
initialisation, the addresses appear at start, and the missing addresses of
channels 2-3 have nothing to do with channel 1 stopping.

**The "three output addresses are not filled in" theory is dropped.** The cause of
the stop after two completions has to be looked for elsewhere.

### Why the "--no-vpss" measurement cannot be done

An attempt to check who fills in `0x1350` by comparing snapshots with VPSS and
without it failed: with `--no-vpss` the camera dies on the very first
buffer command, right after the pool is allocated
(`isp pool paddr=0xa2580000 ... size=3088384` — and it breaks off). The kernel is dead:
the UART does not respond to input, ping gets only duplicates with garbage
times. A power cycle is needed.

The cause is the same as already recorded for closing `/dev/isp`: without the group
(`sys_init_mem`, which is set up by the VPSS path) the ISP buffer commands
dereference uninitialised fields. `--no-vpss` excludes not
only VPSS itself but also the common memory initialisation, without which the ISP
does not work.

**Conclusion for the method:** separating "what VPSS sets" from "what ISP sets"
with the `--no-vpss` option is impossible — it removes too much. Either a
narrower option is needed (skip only the channel setup, keeping
`sys_init_mem`), or a different approach.

Side finding: `ispdump` on configured modules, but without a running
probe, breaks off at `0x0eac` (940 words out of 3216). The far part of
the register window is readable only when the pipeline is configured.

### Who writes the output addresses: the vpu_set_chn_* chain

The question "who sets 0x1350" is closed by reverse engineering. It is written by three `isp.ko`
functions that a search for `isp_write` did not find, because they write the registers
by **direct dereference** `*(int *)(*(int *)(vpu + 0x1c) + 0x1350)`:

| function | objdump | what it does |
|---|---|---|
| `vpu_set_chn_addr` | `0x145e4` | channel Y and UV addresses |
| `vpu_set_chn_stride` | `0x144d4` | channel line stride |
| `vpu_reg_get_chn_stride` | `0x13b64` | reading the stride back |

The layout is confirmed by the assembly via offsets from base `0x1340`:
`+16`=`0x1350` (Y ch.0), `+20`=`0x1354` (UV ch.0), `+28`=`0x135c`,
`+32`=`0x1360` (ch.1), `+40`=`0x1368` (ch.2, **one address**, no UV).

The calling chain:

```
SET_CHN_ATTR (nr=108) -> vpu_set_chn_attr      0x11f6c
                      -> vpu_set_chn_size_and_vomode
                      -> vpu_set_chn_size      0x13178
                           __memzero(+0x1f8, 52 B)
                           [+0x1f8] = 1          <-- unlocks writing
                      -> vpu_set_chn_vomode   -> vpu_set_chn_stride
                      -> vpu_set_chn_output   -> vpu_set_chn_addr
```

**The key field is `+0x1f8`** (number of configured channel buffers).
Both `vpu_set_chn_vomode` and `vpu_set_chn_output` begin with the check
`if (*(int *)(param_2 + 0x1f8) != 0)`; when it is zero, neither
`set_chn_stride` nor `set_chn_addr` is called. It is set by `vpu_set_chn_size`,
after first zeroing 52 bytes from this offset.

This also explains the `stock_t0` snapshot: the addresses are zero while the stride is already set —
`SetChnAttr` has passed (stride written), but the addresses are set by
`vpu_set_chn_output` later, at start.

We do send `SET_CHN_ATTR`, and our `0x1350`/`0x1354`/`0x1358` are filled in
correctly — the chain runs completely in our case.

An incidental clarification: `vpu_set_chn_output` calls `vpu_set_chn_addr` with
**four** arguments (`r0..r3`), but the function itself saves only
`r0`,`r1`,`r2` and does not read `r3` — the fourth argument is dead.

**Methodology correction:** searching for register writers by the pattern
`add r1, r1, #N` + `bl isp_write` is not enough. That finds exactly 14
registers (`0xf8, 0x124, 0x2e4, 0x2ec, 0x2f4, 0x2fc, 0x304, 0x30c,
0x314, 0x31c, 0x418, 0x644, 0x654, 0xaa4`), and the rest are written by direct
dereference of base `vpu+0x1c`.

### vpu_kickoff_by_isp: two locks on swapping the frame addresses

`vpu_set_chn_output` (which is what writes the `0x1350` registers) is called from
six places, and two matter for a running stream: `vpu_kickoff_by_isp`
(0xc944) — starting a frame on the ISP signal — and `vpu_hook_interrupt`, where
there are as many as three calls.

In `vpu_kickoff_by_isp` the address swap is locked by TWO conditions
at once (assembly 0xca30..0xca3c):

```
    ca2c:  bl   vpu_check_idle
    ca30:  ldr  r2, [sl, #1252]   @ 0x4e4   <- channel ready flag
    ca34:  cmp  r2, #0
    ca38:  cmpne r0, #0                      <- check_idle result
    ca3c:  bne  cb10                         <- only then set_chn_output
```

That is, the addresses are swapped only if **simultaneously**:

1. `[channel + 0x4e4]` ≠ 0 — the channel ready flag;
2. `vpu_check_idle(...)` ≠ 0 — the buffer is free.

Otherwise control goes to 0xca40, where zero is written to
`[channel + 0x288]` and the frame is skipped.

`vpu_check_idle` takes THREE arguments (`r0` is the object from `[sl]`,
`r1` = `[r7+0x50]`, `r2` = `[r7+0x58] - 1`), although Ghidra showed it
as `bool vpu_check_idle(void)` — it lost the signature. The body
boils down to a single call:

```c
return media_object_is_buf_used(...) == 0;
```

`media_object_is_buf_used` (media_process.ko 0x76fc) walks the linked
list of buffer consumers (`[r4+0x0c]` is the next one) and for each one
calls the method at pointer `[r4+0x34]`. If even one returns 1,
the buffer is considered busy and the frame is not started.

**Why this matters for our stall.** The symptom — two completions and
a stop while frames keep arriving at the input — fits "the buffer is not
released": we have no frame consumer (encoder), and if the list
holds an object whose method always answers "busy", `check_idle` will
return false forever, and the addresses will stop being swapped.

The channel structure in kickoff is addressed from `iVar5 + 800`, the step between
channels is `0x760` (1888 B), there are three channels. Fields encountered (offsets from
the start of the channel structure):

| field | offset | meaning |
|---|---|---|
| `[0x180]` | | current buffer index |
| `[0x188]` | | number of buffers (divisor in uidivmod) |
| `[0x1f8]` | | number of channel buffers = "channel configured" |
| `[0x274]` | | output mode (vomode) |
| `[0x284]` | | channel enabled |
| `[0x288]` | | "swap needed", cleared on a skip |
| `[0x28c]` | | ring buffer mode (takes a different branch) |
| `[0x4e4]` | | channel ready flag (lock No. 1) |
| `[0x50c]` | | REOPEN counter |

Offsets `0x1f8` and `0x274` match those worked out in the
`vpu_set_chn_*` chain — it is the same channel structure.

### Driver tracing: /proc/driver/trace

A working tool for observing from inside the driver was found — the
`/proc/driver/trace` node (from `media_process.ko`). This is NOT the same as
`trace_on` of `/proc/driver/isp`: that command enables "isp function
trace", whereas the `[vcd]` records and the event log go through `fhk_mtrace`,
which writes into ITS OWN memory buffer, not into dmesg.

How to enable it:

```sh
echo create_0_65536  > /proc/driver/trace   # 64 KiB buffer (base=0 -> os-mem)
echo zonelog_0x7fffff > /proc/driver/trace  # all zones
cat /proc/driver/trace                      # read what has accumulated
```

Other commands of the node: `destroy`, `color_[0/1]`, `autoclear_[0/1]`,
`limitdisp_[size]`, `timing_[name]_[tag]`, `errno_[errno_base16]`
(decoding of MPP codes — useful instead of strerror),
`modall_[lev]_[mlev]`, `zonelev_[lev]_[mlev]`.

### What the trace showed: kickoff is not called at all

A `--hold 25` run (result: ISPP 1463/4, overflow 1459, resets 1460)
produced 1020 lines in the trace, and they contain ONLY resets:

```
    339  [IPF]isp_driver_reset_post
    339  [IPF]isp_core_reset
    338  [IPF]isp_driver_reset_pre
      1  [VPU]vpu_hook_drv_release
      1  [IPF]isp_reset
      1  [IPF]fh81_isp_release
```

Not a single record of VPU activity: no `kickoff`, no `REOPEN`
(`[vcd]...VPU_CHN...`), no frame completion events. That is,
`vpu_kickoff_by_isp` **is not called**, and analysing its locks
(`[0x4e4]`, `check_idle`) is pointless — it never gets to them.

The reset rhythm is exactly 40 ms between neighbours, that is 25 per second, which
matches the sensor frame rate. The pipeline spins in a
"frame -> overflow -> reset" loop without ever reaching output.

A note on the numbers: there are 339 resets in the trace, while the counter showed 1460 —
so only part is visible in the trace (the 64 KiB ring overflowed and
overwrote the beginning: the first line of the file is cut in the middle). The full
picture needs a larger buffer.

**Correction to the earlier conclusion.** I believed that the number of completions
was fixed at 2. In this run there are 4 — so it is not
fixed but depends on how many frames manage to get through before
it breaks into the reset loop.

### Full trace from the moment of opening: the VPU receives nothing

With a 1 MiB buffer the start of the trace fit completely. A `--hold 8` run
(ISPP 1696/6, overflow 1690, resets 1692) gave 702 lines, and over the WHOLE
run time the VPU showed up exactly twice:

```
[...754.648245][VPU]vpu_hook_drv_open(43):    vpu open success.
[...754.803363][IPF]isp_driver_reset_pre:     [isp] reset start   <- +155 ms
       ... then only resets, every 40 ms ...
[...767.238929][VPU]vpu_hook_drv_release(59): vpu release success
[...767.238965][IPF]fh81_isp_release(78):     fh81_isp_release finish
```

Between `open` and `release` there is NOT A SINGLE record from the VPU. The resets start
155 ms after opening, that is, from the very first frames, and then go on
continuously.

**Main conclusion: the VPU does not receive a single frame.** The six completions
shown by the `ISPP PIC_END` counter never reach the VPU. So
we should look not in the VPU (neither the `vpu_kickoff_by_isp` locks, nor `check_idle`,
nor the channel addresses have anything to do with it — it never gets to them), but in
the section between frame completion in ISPP and handing it to the VPU.

This also explains why all the earlier theories about buffers, output
addresses and VPSS channels were not confirmed: they are all about what happens
AFTER the frame is handed to the VPU, and no handover happens at all.

### Reference stock trace: what gets opened before start

A trace of the working stock firmware was taken (822 frames, ISPP PIC_END Total = 822,
OVERFLOW Total = **0**). The whole trace is 23 lines; for comparison, ours
has hundreds of them for 6 frames, and almost all are resets.

The full stock sequence when starting the video pipeline:

```
[VPU]   vpu_hook_drv_open     vpu open success        <- first start
[IPF]   isp_driver_reset_pre / isp_core_reset
[VPU]   vpu_hook_drv_release  vpu release success     <- closes
[IPF]   isp_reset / fh81_isp_release                  <- and the ISP too
[JPEG]  jpeg_parse_cmdline    mem_1_131072            <- JPEG setup
[JPEG]  jpeg_parse_cmdline    mjpg_0_0
[MEDIA] fh_media_open         media_process open success
[VPU]   vpu_hook_drv_open     vpu open success        <- SECOND start
[VENC]  hhe_open              hhe open success!       <- ENCODER
[JPEG]  jpeg_open             jpeg open success
[BGM]   bgm_open              bgm open success
[IPF]   isp_driver_reset_pre / isp_core_reset / reset_post   x2
        ... and THAT IS ALL: after that 822 frames without a single record ...
```

**What follows from this.**

1. Stock opens **four** devices that we do not open
   at all: `media_process` (`fh_media_open`), the encoder
   (`hhe_open` — VENC), JPEG (`jpeg_open`) and BGM (`bgm_open`).
   None of them appears in our trace.

2. Stock performs the start **twice**: it opens the VPU, resets the ISP,
   closes the VPU and ISP — and only then opens everything again, this time with
   the encoder and the rest. We open once.

3. Before the second start JPEG receives commands via cmdline
   (`mem_1_131072` — allocation of 128 KiB, `mjpg_0_0`).

4. Correct operation gives EXACTLY 3 resets over the whole time, and all three are
   before the stream starts. After them 822 frames produce not a single record. In
   our case resets go on continuously every 40 ms.

**Main conclusion.** The difference is not in the ISP setup but in the fact that by
the time of start stock has a frame CONSUMER open — the encoder (`hhe_open`) and
`media_process`. This links up directly with the analysis of `vpu_check_idle`:
it asks `media_object_is_buf_used`, which walks the list of
buffer consumers. If there is no consumer, there is nobody to take the frame.

Next step: open `media_process` and the encoder before start, repeating
the stock order.

### Opening the consumers: done, but not enough

Added the `media_consumers.c` module: it opens `/dev/media_process`,
`/dev/enc`, `/dev/jpeg`, `/dev/bgm` before the pipeline start, in the order of
the stock trace. The `--no-consumers` option disables it.

All four opened (fd 8, 10, 11, 12), and — more importantly — this is visible in
the driver trace: `fh_media_open`, `hhe_open`, `jpeg_open`,
`bgm_open` appeared, none of which had been there before. That is, at the kernel level
exactly what stock does has been done.

**But the frames did not start flowing:** ISPP 541/2, overflow 539. The result is the same as
without consumers. The "opening the consumers is enough" theory was NOT
confirmed.

The trace showed where to look next: four
`media_object_unregister` records appeared in it (at close), and `media_process.ko` has
their counterparts:

```
media_object_create     0x7a50
media_object_register   0x8738     <- registration in the list
media_object_bind       0x7c1c     <- source->sink binding
media_bind              0x7b3c
media_object_get_bind   0x7760
```

So `open()` creates the object, but it is entered into the list of buffer consumers
by a separate `media_object_register` call, and the "ISP -> encoder" link
is set by `media_bind`. These are what `media_object_is_buf_used` asks
while walking the list.

In the stock trace `media_object_unregister` does NOT occur at all — it
registers and does not unregister until it finishes.

Next step: find which command userspace uses to invoke
`media_object_register`/`media_bind`, and repeat it.

### Correction: an empty consumer list does NOT block the pipeline

Analysis of `media_object_is_buf_used` (media_process.ko 0x17720)
refutes my hypothesis from yesterday at its very foundation:

```c
undefined4 media_object_is_buf_used(int param_1, p2, p3)
{
  if (param_1 == 0) return 0;              /* no object -> FREE */
  iVar2 = *(int *)(param_1 + 8);           /* list head */
  while (true) {
    if (iVar2 == 0) return 0;              /* list EMPTY -> FREE */
    if (method[+0x34] && method(...) == 1) break;   /* someone holds it */
    iVar2 = *(int *)(iVar2 + 0xc);         /* next */
  }
  return 1;                                 /* busy */
}
```

An empty list gives **0**, that is, "buffer is free", and `vpu_check_idle`
(which returns `is_buf_used() == 0`) then gives TRUE. So
the absence of consumers could not have been stopping the pipeline this way —
on the contrary, it makes the check always succeed.

This explains why opening four devices changed nothing:
the busy check was already passing before that.

### Correction: no record in the trace means SUCCESS

`media_object_register` (0x1875c) writes to the trace **only on
error** — `[unlegal obj_id]` (0x81014101) or `[unlegal chn]`
(0x81014102). On success it silently fills in the structure and returns 0.

So the conclusion "there was no registration since it is not in the trace" is WRONG. Judging
by the fact that `vpu_recycle_chn` found something to remove at close
(four `media_object_unregister` records), registration did in fact
PASS — it is performed by `vpu_set_chn_attr` (isp.ko 0x11fcc and 0x1208c)
right after `vpu_set_chn_size_and_vomode`, and only if that succeeds:

```
11f6c:  bl    vpu_set_chn_size_and_vomode
11f70:  subs  r9, r0, #0
11f80:  blt   120a4                 <- on error, skip registration
11fcc:  bl    media_object_register
```

We do send `SET_CHN_ATTR`, it returned no errors — so the channel objects
are registered.

### Structure of the media object (0x48 bytes)

| offset | meaning |
|---|---|
| `+0x00` | magic `0x23ae498f` ("registered") |
| `+0x08` | head of the consumer list — read by `is_buf_used` |
| `+0x0c` | next in the list |
| `+0x10` | `obj_id` (less than 8) |
| `+0x14` | channel number (less than `media_obj[obj_id]`) |
| `+0x18..+0x34` | copy of `param_4[0..7]` from the caller |
| `+0x34` | busy polling method (on LIST elements) |

The list is filled not by `register` but by `media_object_bind` (0x7c1c) —
the "source -> sink" binding. That is the one we do not do, but, as
shown above, its absence does not stop the pipeline.

**Conclusion: this path is closed.** Neither opening the devices, nor registration, nor
binding explains the stop. We must look elsewhere.

### Frame start mechanism: who sets the busy flag and when

The whole chain from the interrupt to starting the hardware has been traced
(`vpu_hook_interrupt`, assembly 0x12a28..0x12a98):

```
12a34:  bl   vpu_is_frm_end           has the frame ended?
12a3c:  bne  12d10                     yes -> a different branch
12a48:  bl   media_info_find(18, ...)  find an object of type 18
12a54:  ldr  r2, [r3, #0xf68]          count of PENDING frames
12a58:  cmp  r2, #0
12a5c:  beq  126bc                     ZERO -> exit silently
12a68:  str  r2, [r3, #0xf68]          decrement by one
12a70:  bl   media_info_find(19, ...)  find the handler of type 19
12a90:  str  lr, [ip, #0xf64]          SET the busy flag
12a94:  bl   vpu_reg_set_mode          START the hardware
```

The essential point: **the result of `media_info_find(19)` is not checked** —
the busy flag is set and the hardware is started in any case.

`media_info_find(type, arg)` (media_process.ko 0x11d98) walks the
`media_handle` list, finds the record of the requested type and calls its handler;
if the list is empty or the type is missing, it returns an error code
(0x81014006 / 0x81014087) without calling anything.

Why this matters: on entry `vpu_kickoff_by_isp` reads
`[vpu + 0x3f64]` (that same busy flag, also known as `.bss+0x3000+0xf64`)
and, if it is NOT zero, does `vpu_hw_reset` instead of starting a frame. That is
the source of our 539 resets: the flag is set when a frame is started and
is cleared only by the PIC_END branch (0x1287c), and PIC_END never arrives.

### Who registers the type 19 handler

`vpu_create_grp` (0x1d1c0) registers FIVE handlers in a row —
types 5, 7, 17, 19 and one more (assembly 0xd37c..0xd404):

```
d37c:  mov r2, #5    -> media_info_register
d398:  mov r2, #7    -> media_info_register
d3b4:  mov r2, #17   -> media_info_register
d3d0:  mov r2, #19   -> media_info_register   <- the one kickoff looks for
```

The command leading into `vpu_create_grp` was found by binary search over
the comparison tree in `vpu_hook_drv_ioctl` (branch 0x93e8..0x9460):
**`0xc00c6964`** — this is our `VPSS_SYS_INIT_MEM` (type 'i', nr=100,
12 bytes).

We send it, and it returns success (there is no error message in the
log, and channel setup follows it). So the group is created and the
type 19 handler is REGISTERED.

An important trap at the beginning of `vpu_create_grp`:

```c
if (param_1 == 0) {
    if (param_1 * 0x1b90 + *(int *)(vpu + 0x104) != 0)
        return 0x80094080;      /* group already exists -> do NOTHING */
```

That is, a repeated `SYS_INIT_MEM` with the group already created quietly
fails without registering the handlers again. `[vpu+0x104]` is the
pointer to the group, which `vpu_kickoff_by_isp` reads first.

**Result of the analysis:** the handlers do get registered, the busy
flag is set as normal, and it is not cleared because PIC_END does not
arrive. The question comes down to the earlier one: why the hardware does not report
frame completion. But now the whole path and all the participants are known.

### Correction: the zonelog mask is a SUPPRESSING one, and the driver sets it itself

Analysis of `fhk_mtrace` (media_process.ko 0x1c65c) showed that the print
condition is the opposite of what I had assumed:

```c
if ((~ZONE_MASK & 0x7fffff & param_2) == 0)
        return 0;               /* do NOT print */
```

That is, `zonelog_[mask]` sets a **suppression** mask: a set bit
MUTES the zone. By setting `zonelog_0x7fffff` I muted all 23 zones,
including `0x20`, in which the PIC_END branch writes. The correct value is
`zonelog_0` (suppress nothing).

Worse still: the driver sets this mask itself. In `vpu_kickoff_by_isp`:

```c
if (*(int *)(vpu + 0x3f64) != 0) {      /* VPU is busy */
    vpu_hw_reset();
    if ((*(uint *)(vpu + 0x3f78) & 8) != 0)
        fhk_trace_zone_mask(0x7fffff);  /* MUTE everything */
    ...
}
```

The very first reset mutes tracing — that is why only resets remained in
it. The conclusion "the VPU does not receive a single frame", drawn from such a
trace, was WRONG.

### What the trace with the correct mask showed

A `--hold 10` run (ISPP 825/4, overflow 821), `zonelog_0`:

| event | times |
|---|---|
| `ISPP,START` | 286 |
| `vd_hook,START/END` | 286 |
| `ISPP,END` | **2** |
| `ISPF,START/END` | **2** |
| `SLOT_LINE_ENDP` | **2** |
| `VPU_BLK0,START/END` | 2 |
| `isp_rst`, `VPU_RST,RESET` | 285 |

The first two frames go through COMPLETELY, including the VPU:

```
ISPP,START -> vd_hook -> ISPF,START -> VPU_BLK0,START
   ... 31.6 ms ...
SLOT_LINE_ENDP -> ISPP,END -> ISPF,END -> VPU_BLK0,END
```

The third frame breaks:

```
ISPP,START -> vd_hook,START -> vd_hook,END
   ... 562 us ...
VPU_RST,RESET     <- instead of ISPF,START
isp_rst,START/END
```

**Key observation:** the interval from `vd_hook,END` to the fork is almost
the same for a successful and a broken frame — 532 vs 562 us. So
the decision "start ISPF or reset" is made at ONE AND THE SAME
point of the code, on one and the same interrupt, and not because
some event failed to arrive.

Correction to the earlier conclusion: the VPU DOES receive frames (`VPU_BLK0,START/END` for
the first two), and the pipeline runs in full — but only twice.

### vpu_is_frm_end ALWAYS returns true

The check standing at the fork "start the next stage
or reset" has been analysed. It is short, and both its parts are degenerate.

`vpu_is_frm_end` (objdump 0x12ef0), from the assembly:

```
12ef0:  ldr r0, [r0, #316]   @ 0x13c
12ef4:  sub r0, r0, #1
12ef8:  sub r0, r0, r1
12efc:  clz r0, r0
12f00:  lsr r0, r0, #5       -> (([group+0x13c] - 1 - r1) == 0)
```

The second argument (`r1`) in both calls is `[group+0x204]`, and it is
filled in by `vpu_get_cur_idx` (0x12ee8), which is a **stub**:

```
12ee8:  mov r0, #0
12eec:  bx  lr
```

The first field is filled in by `vpu_split_vi` (0x12e84), to which the address
`group+0x13c` is passed as the third argument from `vpu_set_vi_attr`
(0x11980). According to the assembly, `vpu_split_vi` puts **one** there:

```
12ea8:  mov r1, #1
12ed4:  str r1, [r4]          @ r4 = group+0x13c
```

(This agrees with the earlier analysis: the function "cuts nothing", it puts
a single stripe across the whole width.)

So the check boils down to `(1 - 1 - 0) == 0`, that is,
**`vpu_is_frm_end` always returns true**.

### Where this leads

In `vpu_hook_interrupt` the check stands at two forks, and in both, when
true, execution goes off to the side:

```
PIC_START (0x20000), branch 0x126c8:
  1273c:  bl   vpu_is_frm_end
  12744:  bne  12b10            <- true -> WE LEAVE, bypassing 0x1276c
                                   (setting the flag and PIC_START_IRQ_CNT)

frame start, branch 0x12a28:
  12a34:  bl   vpu_is_frm_end
  12a3c:  bne  12d10            <- true -> WE LEAVE, bypassing 0x12a90
                                   (setting the flag and vpu_reg_set_mode)
```

Structure of the handler (beginning, 0x1268c..0x126b8):

| check | branch |
|---|---|
| `[vpu+0x104] == 0` | exit (no group) |
| `r0 == 2` | 0x127f4 — PIC_END |
| `r0 == 0x20000` | 0x126c8 — PIC_START |

In the PIC_START branch the busy flag is read first:

```
126cc:  ldr r3, [r3, #0xf64]
126d4:  beq 126e4             <- free: the usual path
126d8:  ldr r3, [r4, #0x5a4]  <- busy: one more check
126e0:  bne 127b4             <- and off into another branch
```

**What this means.** Since `vpu_is_frm_end` is always true, both
branches always turn off into 0x12b10 / 0x12d10. We need to work out what is there
and why stock gets frames with the same degenerate check: either that is
also a normal path, or stock has a different `[group+0x13c]`, or
interrupts arrive with different codes.

### Branch 0x12d10 is not a dead end but normal frame completion

Analysis showed that turning off into 0x12d10 (where a true
`vpu_is_frm_end` always goes) is the normal path, not an error:

```
12d20:  bl   media_disable_clk_flag_safe    switch off the clock
12d34:  str  r5, [r3, #0xf64]               CLEAR the flag (r5 = 0)
12d38:  bl   media_info_find(9)             notify the consumer
12d4c:  bl   media_info_find(16)
12d5c:  bl   vpu_run_frame_ctrl             frame control
12d60:  b    12a40                          -> to starting the NEXT frame
```

So the cycle is: frame finished -> flag cleared -> jump to
0x12a40, where the start of the next one is:

```
12a40:  bl   media_info_find(18)
12a54:  ldr  r2, [r3, #0xf68]      count of PENDING frames
12a5c:  beq  126bc                 ZERO -> exit silently
12a68:  str  r2, [r3, #0xf68]      decrement
12a90:  str  lr, [ip, #0xf64]      set the flag
12a94:  bl   vpu_reg_set_mode      start the hardware
```

**The real fork is the counter `[+0xf68]`.** When it is zero, the handler
exits without starting anything.

### Attention: 0xf64/0xf68 exist in TWO places

The bases of all accesses have been checked. Seven go from `.bss + 0x3000` (driver
state fields), and only one from `vpu + 0x1c` (hardware register
base):

| address | base | what it is |
|---|---|---|
| `0xc76c`, `0xc88c`, `0xc988` | `.bss+0x3000` | state field |
| `0x1276c`, `0x1287c`, `0x12a90`, `0x12d34` | `.bss+0x3000` | state field |
| `0x142f8`, `0x142fc` (`vpu_set_scale_step`) | **`vpu+0x1c`** | **register** |

These are different things with identical offsets — a trap in which it is easy to
draw a false conclusion. `vpu_set_scale_step` writes REGISTERS 0xf64..0xf70,
not the state counters.

**Consequence:** the field `[+0xf68]` (count of pending frames in the structure)
is replenished by NOBODY — in the whole module there is only a read (0x12a54) and
a decrement (0x12a68). So after the very first pass it goes to zero
and is never refilled, and the handler starts exiting silently at
0x12a5c without starting frames.

This agrees with what is observed: exactly two frames go through completely, and
after that starting ceases.

### The full chain: who calls whom on a frame

Put together. `vpu_hook_interrupt` is called from
`handle_isp_interrupt` exactly twice, with two codes:

```
isp.ko 0x1fec..0x2008  (ISPP PIC_START branch, bit 0x20000 of the source IRQ):
   1fe8:  str r2, [r4, #8]       isp_pipeline_ok_flag = 0  (busy)
   1fec:  mov r0, #0x20000
   1ff8:  [+0x290] += 1          ISPP PIC_START Count
   2004:  [+0x344] += 1          ISPP PIC_START Total
   2008:  bl  vpu_hook_interrupt(0x20000)

isp.ko 0x2194  (ISPP PIC_END branch, bit 2):
   ...    isp_pipeline_ok_flag = 1  (ready)
   2194:  mov r0, #2
          bl  vpu_hook_interrupt(2)
```

The type 19 handler (`vpu_kickoff_by_isp`) has NO direct calls —
it is registered in `vpu_create_grp` as `puVar2[0xc] = 0x13;
puVar2[0xd] = vpu_kickoff_by_isp` and is invoked only through
`media_info_find(19)` from `vpu_hook_interrupt` (0x12a70).

Full list of handlers that `vpu_create_grp` registers:

| type | function |
|---|---|
| 5 | `vpu_get_cur_blk_info` |
| 7 | `vpu_fix_blk_idx` |
| 17 (0x11) | `vpu_get_vpu_status` |
| **19 (0x13)** | **`vpu_kickoff_by_isp`** |
| 4 | `vpu_choose_cpy_info` |

`isp_start` additionally registers type 9.

### Open question: the counter [+0xf68]

In the whole `isp.ko` there are only TWO accesses to the field `[.bss+0x3000+0xf68]`
(count of pending frames): a read at 0x12a54 and a decrement at 0x12a68.
There is no replenishment anywhere — neither in `isp.ko`, nor in `media_process.ko`, nor in
`enc.ko` (the only match in `enc.ko` is an `ldrb` from a different
structure, the offset coincided by chance).

This would explain our symptom (two frames and a stop), BUT it contradicts
how stock works: it gets 822 frames in a row with the same driver code.
So either the counter is replenished in a way I have not found yet
(for example, by a write to a computed address or from another module), or
in stock the frame path takes another branch and does not touch this check.

**I am not declaring the hypothesis confirmed.** A measurement showing
the counter value is needed, or an analysis of which branch stock takes.

### Reference with the correct mask: stock has a ring buffer running

A stock trace with `zonelog_0` was taken (542 frames, PIC_END Total = 542,
OVERFLOW = 0, 13023 lines). Comparison of the sequences:

| event | stock | us |
|---|---|---|
| `ISPP,START` | 711 | 286 |
| `ISPP,END` | **710** | **2** |
| `vd_hook` | 711 | 286 |
| `ISPF,START/END` | 711/710 | 2/2 |
| `VPU_BLK0,START/END` | 711/710 | 2/2 |
| `SLOT_LINE_ENDP` | 711 | 2 |
| **`LP_WRSET_BLK47,IRQ`** | **711** | **0** |
| **`LP_DROP_BLK47`** | **711** | **0** |
| **`LP_DROP_BLK54`** | **711** | **0** |
| `isp_rst` | 3 | 285 |

The full frame cycle in stock (40 ms):

```
ISPP,START -> vd_hook,START/END -> ISPF,START -> VPU_BLK0,START
   -> LP_WRSET_BLK47,IRQ          <- WE DO NOT HAVE IT
   -> LP_DROP_BLK54,START         <- WE DO NOT HAVE IT
   -> LP_DROP_BLK47,START         <- WE DO NOT HAVE IT
   -> SLOT_LINE_ENDP,START/END
   -> ISPP,END -> ISPF,END -> VPU_BLK0,END
   -> LP_DROP_BLK47,END -> LP_DROP_BLK54,END
```

Our first two frames go the same way, but WITHOUT the `LP_*` events, and from
the third one `VPU_RST,RESET` arrives instead of `ISPF,START`.

### What LP is: a ring buffer and an interrupt from the encoder

The events are printed by (found via `ghidra_xrefs.sh`):

| event | function |
|---|---|
| `LP_WRSET` | `vpu_handle_loopbuf_irq` (0x291d0) |
| `LP_DROP` | `vpu_handle_loopbuf_irq`, `vpu_loopbuf_drop_frm` (0x28ee4) |
| `LP_RST` | `vpu_loopbuf_reset` |

The essence of the handler:

```c
undefined4 vpu_handle_loopbuf_irq(param_1, param_2)
{
  iVar1 = param_2[2];
  uVar3 = (uint)(*(int *)(iVar1 + 0x14) << 0x10) >> 0x18;   /* status byte */
  if (((uVar3 & 1) != 0) && ((*(uint *)(iVar1 + 0x18) & 0x400) != 0)) {
      fhk_mtrace(... "LP_WRSET" ...);
      vpu_send_loopbuf2veu(param_1);      /* HAND THE FRAME TO THE ENCODER */
  }
  if (((uVar3 & 4) != 0) && (param_2[3] == 0) && (param_2[4] == 0)) {
      fhk_mtrace(... "LP_DROP" ...);
      vpu_loopbuf_drop_handle(param_2, 1);
      __wake_up(param_2 + 10, 1, 1, 0);
  }
}
```

**The key point: who calls it.** Not the ISP but INTERRUPTS FROM THE ENCODER:

```
vpu_loopbuf_veu_irq (0x192c8) -> vpu_handle_loopbuf_irq
vpu_loopbuf_jpg_irq (0x192f0) -> vpu_handle_loopbuf_irq
```

Both are exported, there are no direct calls inside `isp.ko`. They are called by
`enc.ko`, which has the paired functions: `hhe_loopbuf_start` (0x8bc),
`hhe_loopbuf_end` (0x91c), `hhe_loopbuf_reset` (0x994),
`hhe_loopbuf_drop` (0x95c), `hhe_reset_for_loopbuf` (0xb18).

**Conclusion.** The frame flow rests not on the ISP alone but on a CLOSED loop
"ISP -> ring buffer -> encoder -> interrupt back to the VPU". The encoder,
having processed a frame, signals by an interrupt that it is ready to accept the next one, and
on this interrupt `vpu_send_loopbuf2veu` hands over the next frame.

We OPENED the encoder but did not CONFIGURE or start it, so there are no interrupts
from it, the loop is open — and after the first frames, which got through on the
initial reserve, the pipeline stalls.

This also explains the riddle of the `[+0xf68]` counter: by all appearances it is this very
loop that should replenish it.

### Commands that stock sends and we do not — analysed

In the stock trace there are 2312 `[CODE-TRACE]vpu_hook_drv_ioctl` records —
the complete protocol of commands to the driver, with entry (`++cmd`) and return
(`--cmd ... ret`). Matching them against our list gave five commands
that we do not send:

| command | nr | times | handler | what it does |
|---|---|---|---|---|
| `0xc01c6980` | 128 | 394 | `vpu_get_ycmean_frame` (0x1fd68) | fetch brightness statistics, 28 B |
| `0xc00c696b` | 107 | 368 | `vpu_get_vi_attr` (0xe518) | read input attributes, 12 B |
| `0xc00469a5` | 165 | 367 | `vpu_open_ycmean` (0x1f44c) | enable mean brightness collection |
| `0xc01069b9` | 185 | 2 | `vpu_set_ldc_cfg` (0x108d4) | distortion correction |
| `0xc0086978` | 120 | 1 | `vpu_set_frm_ctrl_cfg` (0x25a98) | channel frame rate |

The branches were found by analysing the comparison tree in `vpu_hook_drv_ioctl`:
nr=128 -> 0x9da4, nr=107 -> 0xa9a0, nr=165 -> 0x90d0 (via `bne`),
nr=185 -> 0xa768, nr=120 -> 0x9d08.

**Correction to the hypothesis.** I had assumed that these three frequent commands were
the second half of the frame handover loop, on the userspace side. The analysis
does NOT confirm this: all three belong to collecting brightness statistics for
auto exposure, not to moving frames.

```c
vpu_open_ycmean():            /* enable */
    vpu_set_mean_en(grp, 1);
    vpu_set_mean_output(grp, [grp+0x250], [grp+0x260]);
    [grp+0x248] = 1;

vpu_get_ycmean_frame(out):    /* fetch */
    if ([grp+0x248] != 1) return 0x80094003;   /* "vpu enable" */
    out[0..6] = [grp+0x274..0x294];
    out[2] = aligned Y size;
    out[5] = the same * 2;
    [grp+0x244] = 1;
```

The matching frequency (367-394 against 711 frames) has a simpler explanation:
auto exposure polls the brightness roughly once every two frames.

**What this means for the search.** These commands will have to be sent for
auto exposure to work, but the cause of the pipeline stop is not in them.
The loop theory remains in force only in its first half —
the `LP_*` events, that is, interrupts from the encoder; it received no confirmation
on the side of userspace commands.

## Opening /dev/enc: media_process must be first

Measured on a clean system, in one run, in two orders:

| order | result |
|---|---|
| `/dev/enc` first | `open` gives `EPERM`, dmesg has **no** `ENC HW IRQ` line |
| `/dev/media_process`, then `/dev/enc` | both open |

The failure chain: `hhe_open` (enc.ko 0x156c4) calls
`fh_veu_register_interrupt` (media_process.ko 0x8c5c), which sends the coprocessor
command `0x00144307` through `sc_send_cmd` -> `vbus_mesg_write` (xbus_rpc.ko).
Without `/dev/media_process` open, `0x8042FFD4` is returned, and `hhe_open`
prints `ERROR: allocating ENC HW IRQ` and returns `-1`, which the kernel turns
into `EPERM`. The reference count `[obj+24]` is rolled back on error (0x15858), so
repeated attempts give the same result.

The stock application keeps `/dev/media_process` open all the time, so
its encoder always opens; the error is visible only on a bare system.

This does NOT contradict the rule "media_process only after the encoder is configured":
that rule is about the order of **ioctl** (media_process opened between
`SET_SYS_ADDR` and channel configuration breaks `SET_CHN_CONFIG` with code
`0x81014102`), whereas here it is about `open`. They are easy to reconcile: open
media_process once before configuring the encoder and hold it to the end.

Correction to an earlier observation: `SOFTCORE VERSION : 0` in
`/proc/driver/media_process` does NOT mean that the coprocessor is dead. The field
is filled only after the version command (`0x0004430a` -> `softcore_version`),
which the application sends. The coprocessor comes up on `insmod xbus_rpc.ko`
(`policy=2` -> `arc_run` -> `fh_pmu_arxc_kickoff`), and this is visible from the
boot line `Xbus: fwver=...,phyaddr=bfffe000,len=8192`.

## The theory of a loop through the encoder: REFUTED

The H.264 encoder was configured and started by our own means, without the vendor library:
all seven steps passed, the driver laid out the memory (`veu-tc`, `veu-luma-0`,
`veu-chroma-0`, `veu-smtctu`), `hhe_open success` is in the trace.

The frame picture did NOT change, however:

| event | stock | us without encoder | us with encoder |
|---|---|---|---|
| `ISPP,START` | 711 | 286 | 285 |
| `ISPP,END` | 710 | 2 | **2** |
| `LP_WRSET_BLK47,IRQ` | 711 | 0 | **0** |
| `LP_DROP_BLK47` | 711 | 0 | **0** |
| `VPU_RST,RESET` | 3 | 285 | 284 |

Between `hhe_open` and `hhe_release` there is not a single message in the trace about a frame
being received. So a running encoder by itself does not close the loop: the ISP
hands it nothing, and the ring buffer events do not appear. The cause of
the frame stop must not be sought in the consumer.

## Counter 0xf68: there is NO replenishment in the driver (exhaustive search)

ALL accesses to the area `VPU_object + 0x3000` were collected (32 places with that base),
not by a narrow pattern but by analysis: for every `add rX, rY, #12288` the
following instructions were examined for any `ldr`/`str` through that register.

| field | writes | reads | who writes |
|---|---|---|---|
| `+0xf64` busy flag | 6 | 3 | `c76c`, `c88c`, `1276c`, `1287c`, `12a90`, `12d34` |
| **`+0xf68` queue** | **1** | 1 | **only `12a68` — decrement by 1** |
| `+0xf6c` PIC_END_IRQ | 1 | 5 | `12884` (increment) |
| `+0xf70` PIC_START_IRQ | 1 | 3 | `12778` (increment) |
| `+0xf74` PIC_KICKOFF_CNT | **0** | 2 | nobody |
| `+0xf78` | 1 | 6 | `8ed8` = `vpu_parse_cmdline` |

In `media_process.ko` there are no accesses to `#3944` at all; the only hit in
`enc.ko` (0x149c) is an `ldrb` from a different structure, not our field.

Correction to an earlier entry: the exit on a zero counter (`12a5c` -> `126bc`) is
NOT a "silent exit" but `return 1`, that is, a success report. The PIC_END
handler simply does nothing, and the next frame is not queued.

`+0xf74` with zero writes is telling: since a counter that the driver prints
is replenished by nobody in the driver, these fields are filled from outside.

## The ring buffer is a SEPARATELY ENABLED MODE

The main finding. `/proc/driver/vpu` accepts the command `cirbuf_[on/off]` —
"enable/disable circle buf", and `cbufsize_[size]` (120-200 %). By default the
mode is OFF, and therefore there are no `LP_*` events at all — no matter how many
consumers are opened and configured.

After `echo cirbuf_on > /proc/driver/vpu` on a clean system exactly
the events that had been missing appeared:

| event | stock | us without cirbuf | us with cirbuf_on |
|---|---|---|---|
| `LP_WRSET_BLK47,IRQ` | 711 | 0 | **2** |
| `LP_DROP_BLK47,START` | 711 | 0 | **2** |
| `LP_DROP_BLK54,START` | 711 | 0 | **2** |
| `ISPP,END` | 710 | 2 | 2 |

2 of each — exactly as many as the full frames we get through. The set of events
now matches stock one to one.

Be careful reading the name: `LP_DROP` is NOT "frame dropped". In stock the same
`LP_DROP_BLK47/54` occur on every one of 711 frames, and the stream works.
It is a normal event name, not a sign of an error.

`VPU_RST` is replaced by `LP_RST` in this mode: it is called by
`vpu_loopbuf_reset` (0x29040) from the same two places of `isp_core_reset`
(`c69c`, `c824`) that used to call `vpu_hw_reset`. The reset is the same, so
the cause of the frame breakage lies EARLIER and remains as before.

`vpu_loopbuf_reset` works with two rings at once — `vpu+0x148` and
`vpu+0x110` (VEU and JPEG): sets `[+0x58]=1`, waits 10 us, adjusts bit 5 in
`[+0x18]`, raises the ready flags `+0x14c`/`+0x114`, `+0x158`/`+0x120` and
wakes two wait queues (`+0x168`, `+0x130`).

## 0xf74 (PIC_KICKOFF_CNT): the field is used by nobody, stock included

A direct measurement on a live stock firmware, 701 frames passed:

```
      PIC_END_IRQ_CNT:     701
      PIC_START_IRQ_CNT:   701
      PIC_KICKOFF_CNT:     0      <- zero at 701 frames
      PIC_BLK_SYNC_CNT:    0
      RESET_BY_ISP_DRV:    0
```

There is no point looking for whoever "fills" this counter: it is not replenished in stock either.
`PIC_BLK_SYNC_CNT` and both `RESET_BY_*` there are zeros too. It is a placeholder in
the report, not working telemetry. The working counters are `PIC_END_IRQ_CNT` and
`PIC_START_IRQ_CNT` (ours grow too).

Correction to my earlier entry "+0xf74: zero writes". Writes to `0xf74`
DO exist, but against ANOTHER base: `vpu_set_crop_wh` (0x141ac) and
`vpu_set_vi_size_cfg` (0x14228) write there via `ldr r3, [r0, #28]`,
that is `vpu+0x1c` — the HARDWARE REGISTERS. There `0xf74` is a geometry register,
alongside it `0xf04`, `0xf0c`, `0xf3c`, `0xf44`, `0xf7c` are written in
"width, height" pairs. Again the same two-base trap: the counter lives at
`object+0x3000+0xf74`, the register at `vpu+0x1c+0xf74`. The base of every
`str` must be checked.

## [Low Power Mode] does not cut off the report; a null group object does

One more correction. The condition in `vpu_proc`:

```
6c3c:  bl media_is_low_power_mode(vpu + 0x3f84)
6c40:  cmp r0, #0
6c44:  bne 72b8        -> print "[Low Power Mode]" and EXIT
6c48:  cmp r4, #0      <- group object
6c4c:  beq 6e98        -> exit WITHOUT a single line
```

`media_is_low_power_mode` (media_process.ko 0x6d00) checks the magic
`[obj] == 0x2019a354 || 0x2019b859` and on mismatch returns **-1**,
which for `bne` is also "true". The magic is set by `media_init_low_power`
(0x7308, a 44-byte object), and that is called only by `enc.ko` from
`hhe_init_low_power` (0x15c2c) when the module is loaded.

BUT a measurement showed that this is the normal state: in STOCK the line
`[Low Power Mode]` is printed just the same, and the report after it
CONTINUES — both the geometry and `[SYSTEM STATUS]` are there. So our report
was breaking off at the next check, `cmp r4, #0`: the group object is null.
The conclusion "commands cannot be checked via /proc/driver/vpu" is withdrawn — they can
be checked, a live group is needed.

## The veu_clk clocks are off in stock too — this is normal

A `clk_summary` measurement: on the working stock firmware `veu_clk`, `jpeg_clk`, `bgm_clk`
all have `on=0`, only `isp_aclk` is enabled — exactly the same picture as with
our probe. So a disabled `veu_clk` is NOT a sign of a fault,
and the theory "media_enable_clk_safe is rejected on the magic and does not
enable the clock" is refuted by measurement.

Correction to my earlier observation "the clocks are on anyway": at rest
they are off (`on=0`), I measured them while the probe was running and therefore
was wrong both ways.

## Comparing /proc/driver/vpu with stock: what it gave and what it did not

The report can be read only with a live group (see above about `cmp r4, #0`), so
ours was taken with the probe running with `--hold`, the stock one with the working
`ipcam`.

**A structural difference was found.** Stock has all three channels initialised,
while our channels 1 and 2 were marked `PARAM INFO: NOT INIT`. Memory for them
was being allocated (the addresses are in the report, `vpss_init_mem_all` sets them aside by the capacity
from the driver), but the geometry was not set: `VPSS_SET_CHN_ATTR` was sent only
to channel zero. The sign of being configured is the field `[channel+0x284]`, it is set by
`vpu_set_chn_attr` (isp.ko 0x11e5c).

The stock geometry taken as the model:

| channel | size | mode | rate |
|---|---|---|---|
| 0 | 2560x1440 | SCAN | 25 fps |
| 1 | 704x576 | SCAN | 25 fps |
| 2 | 512x288 | RGB888 | 5 fps |

Added the `--all-chn` option. With it the report became 82 lines, as in stock, all
three channels with the required geometry.

**A BUG IN vpss_enable, found along the way.** The only argument word of the
`VPSS_ENABLE` command (0xc0046971) is NOT the channel number. Analysis of `vpu_enable`
(0xec38) and of its call from the handler (0xa20c): the channel number arrives in `r0`
from the handler itself, while `r1 = [sp+16]` is the word copied from
user space, that is, the second argument. With `r1 != 0`, `0x80094007` is returned
(branch 0xecbc), with a non-zero channel, `0x80094003` (branch 0xecc8, with
diagnostics into the trace). We were passing the channel number there, and for channel 1 this
caused a failure. The word must be zero.

**The theory is refuted.** With three configured channels the frames still
stall: `PIC_FINISH_CNT` is 2 on all three channels, ISPP 1031/2, overflow
1029. Channel initialisation does not affect the stop.

The remaining differences between the reports are explainable and insignificant: channel 0 size
(stock upscales 1080p -> 1440p), channel 1 `Max Process Size` (720 vs
800 — the capacity is set by the driver), channel 2 rate (5 fps in stock; we
set neither `vo_mode` RGB888 nor the rate). There are no structural differences left in the
report.

Side observation: stock has ONE DATA buffer on channel 0, we have two, and yet
stock pushes 626 frames while we stall at two. The number of frame buffers has
nothing to do with the stop.

## Comparing traces at the same geometry: the EXACT point of breakage found

Both traces were taken at 1440p (`create_0_4194304` + `zonelog_0`), stock pushed
630/630 frames without a single overflow.

### Set of events

| event | stock | us |
|---|---|---|
| vd_hook START/END | 741 | 547 |
| ISPP,START | 741 | 547 |
| **ISPF,START** | **741** | **2** |
| VPU_BLK0 START/END | 741/740 | 2/2 |
| SLOT_LINE_ENDP | 740 | 2 |
| ISPP,END | 740 | 2 |
| VPU_RST,RESET | **1** | **546** |

The break is strictly between `ISPP,START` and `ISPF,START`.

### Our first two frames are IDENTICAL to stock

```
stock: ISPP,START -> vd_hook -> +550 us -> ISPF,START -> VPU_BLK0 -> ... -> END
us(1): ISPP,START -> vd_hook -> +549 us -> ISPF,START -> VPU_BLK0 -> ... -> END
us(2): the same, timings match to the microsecond
us(3): ISPP,START -> vd_hook -> +561 us -> VPU_RST,RESET   <- instead of ISPF
```

At the very moment when stock gets `ISPF,START`, we get a reset.

### Six commands that we were not sending

The trace records every ioctl, so the sequences can be compared directly.
The first 14 commands match exactly, after that they diverge:

| command | nr | size | handler | how many times in stock |
|---|---|---|---|---|
| 0xc01c6980 | 128 | 28 | `vpu_get_ycmean_frame` | 65 |
| 0xc00c696b | 107 | 12 | `vpu_get_vi_attr` + **`vpu_unfreeze_video`** | 784 |
| 0xc00469a5 | 165 | 4 | `vpu_disable(0)` | 53 |
| 0xc00869a4 | 164 | 8 | `vpu_get_frm_ctrl_cfg` | 3 |
| 0xc01069b9 | 185 | 16 | `vpu_set_ldc_cfg` | 2 |
| 0xc0086978 | 120 | 8 | `vpu_set_frm_ctrl_cfg` | 1 |

These are exactly the 128/107/165 commands that I had analysed before and wrongly
considered unused: statically they looked optional, but the trace
showed that stock sends them constantly.

### The most interesting part: video freeze

`nr=107` reads the input attributes, but the handler (0xa9a0) **unconditionally**
calls `vpu_unfreeze_video` (0x10870) afterwards. That one does:

```
10890:  [group+0x318] = 0          <- clear the freeze flag
...
108cc:  bl vpu_set_chn_enable(1)    <- enable the opened channels
```

The paired `vpu_freeze_video` (0x10818) sets `[+0x318] = 1`.

The flag is read in the PIC_START branch of the interrupt handler:

```
129e4:  r3 = [group+0x318]
129e8:  cmp r3, #0
129ec:  bne 129fc           <- frozen: SKIP the update
129f8:  [group+0x180] = r8 <- current buffer index (only if not frozen)
```

That is, while `[+0x318]` is set, the current buffer index is not updated.

### Checked on the camera: this is NOT the cause

The stock order was reproduced in full: `nr=164` after each channel,
then `nr=107` -> `nr=165` -> `nr=107` before start. The commands go through without
errors, the input is read correctly (1920x1080), "video unfrozen" is printed.

**The result did not change: PIC_END = 2.**

So either the freeze is lifted without these commands too, or it is not what holds
the frames. The theory has been worked through and closed, but the commands themselves are left in the code:
they repeat the stock order and break nothing.

Unimplemented from the list are still `nr=128` (ycmean, 65 times),
`nr=185` (ldc_cfg) and `nr=120` (set_frm_ctrl_cfg).

## Running at the stock 1440p geometry: the picture did NOT change

A test of the theory "we run at 1080p, stock at 2560x1440, the comparison is not strict".

### How to set 1440p geometry

A VPSS channel can be LARGER than the input: VPSS can upscale, and this is exactly how
stock works. Its ISP input is also 1920x1080 (the cv2003 sensor cannot do
more), and 2560x1440 appears only at the output of channel 0.

But at first the driver rejects `set_chn_attr` with 0x80094003: the channel capacity
is set separately and is 1920x1088 by default. It is returned by `vpu_chn_get_capacity`
(isp.ko 0x7c24) from a table in .data, with a step of 52 bytes per channel.

It is changed by a driver command: **`cap_<channel>_<width>_<height>`**, for example
`echo cap_0_2560_1440 > /proc/driver/vpu`. The neighbouring command for the input is
`vi_<width>_<height>`. After it the channel comes up:

```
VPSS: channel 0 capacity 2560x1440
VPSS: channel 0 needs 11302912 B (11038 KiB)
-- VPSS: channel 0, 2560x1440 (upscale) --
```

The `--chn0 WxH` option was added to the probe (channel 0 size independent of the
input); when upscaling the encoder takes the channel size, not the input size.

### Result: nothing changed

`counters at end of hold: ISPP 538/2 IPF 2/2 overflow 536`

The same two completed frames. **The theory that geometry matters is refuted.**

### It was still useful: the list of differences got cleaner

Comparison of snapshots at the SAME geometry (both during the stream):

| | 1080p | 1440p |
|---|---|---|
| differences in total | 306 | 293 |
| after filtering | 92 | 79 |

Gone and now matching: 0x0f08, 0x0f10, 0x1204, 0x1228, 0x127c, 0x12e0, 0x12e8,
0x1358. Geometry as a class of differences is closed — what remains can no longer
be explained by resolution.

### THE MAIN THING: the input counters CAME ALIVE

At 1080p the block 0x1440..0x1474 was completely dead for us. At 1440p, in the very first
snapshot:

| register | stock | us (1080p) | us (1440p) |
|---|---|---|---|
| 0x1440 | 0x32 | 0 | **0x3b** ticking |
| 0x1448 | 0x470 | 0 | **0x38** |
| 0x1464 | 0x0082ca24 | 5 | **0x0082ca24** matches |
| **0x1468** | **0x001fa400** | 0 | **0x001fa400** MATCHES |

`0x1fa400 = 2073600 = 1920 x 1080` — exactly a frame, just as in stock.

**The ISP measures the frame CORRECTLY.** After a second everything is zeroed (reset), and
that is exactly why earlier measurements showed zeros: I was catching the registers after
the reset, not before it.

This finally dismisses the theory "the input does not close into a frame": the input
does close, the size is measured correctly. The zeroing is a consequence of the reset, and the
reset is a consequence of an unfinished frame.

## 0x0570 and 0x0574: this is WHITE BALANCE, unrelated to the frames getting stuck

Fully worked out, the question is closed.

The second place in stock that writes these registers is `isp_core_set_awb_gain`
(0x35474c), the tail at 0x35482c:

```
354824:  orr r1, r1, lr, lsl #16
354828:  orr r3, r3, ip, lsl #16
35482c:  str r1, [r2, #1392]    @ 0x570
354830:  str r3, [r2, #1396]    @ 0x574
```

The function packs FOUR per-channel gain coefficients, two per word:
`0x570 = g0 | (g1 << 16)`, `0x574 = g2 | (g3 << 16)`.

The format is 1/512, that is, 512 = gain 1.000:

| | g0 | g1 | g2 | g3 |
|---|---|---|---|---|
| stock | 860 (1.680) | 512 (1.000) | 512 (1.000) | 740 (1.445) |
| us | 740 (1.445) | 512 (1.000) | 512 (1.000) | 860 (1.680) |

The set of numbers is THE SAME, the only difference is which channel got 1.680
and which 1.445. Stock has the balance tuned to the scene, we have the
default values from the initialisation table.

**Affects COLOUR, the arrival of frames — NO.** Dropped as a candidate for the cause
of the stall.

### Why the table differed from the live stock

Our generator emulates `isp_startup_Ispf_Init`, and there these registers
really are written (0x356cb8, 0x356cc0). I checked by emulating
movw/movt: at the moment of the write r9 = 0x020002e4, lr = 0x035c0200 — **exactly
what is in our table**. The generator worked CORRECTLY.

Stock simply overwrites them later, from `isp_core_set_awb_gain`.
The values are stable (five measurements 2 s apart — no change) and
persist after stock is stopped: it is a one-off setting, not the live
state of an auto adjustment.

### A hypothesis that turned out wrong

From the look of the numbers (512, 740, 860; swapped) I assumed a pair of
range limits turned "inside out". Emulation of stock refuted this:
there is no range, these are independent channel coefficients.

### 0x0590 — nearby, but separate

| | value |
|---|---|
| our table | 0x0000000d |
| live stock | 0x0a |
| us | 0x06 |

The driver modifies this register ITSELF in the interrupt handler (0x26c4:
`bic #6` then `orr #2`, that is, it sets bits 1..2 to the value 2).
The difference between 0x0a and 0x06 is bit 3. Not analysed, but it has nothing to do
with the frame geometry.

## Comparing ISP registers for Detect input size

### Where the driver takes this field from (v_seq_show, 0x2b7c..0x2c80)

All four numbers of both reports are computed RIGHT AT THE MOMENT /proc IS READ:

| structure field | source |
|---|---|
| +0x2bc | `isp_read(base + 0x1460)` low half-word |
| +0x2be | `isp_read(base + 0x1464)` / [+0x2bc] |
| +0x2c4 | `isp_read(base + 0x1460) >> 16` |
| +0x2c6 | `isp_read(base + 0x1468)` / [+0x2c4] |
| **+0x2c8** | **`isp_read(base + 0x138)` bits 0..11, +1** |
| **+0x2ca** | **`isp_read(base + 0x138) >> 16`, +1** |

Printing: `Detect frame size: [+0x2be] x [+0x2bc]` (both from block 0x1460),
`Detect input size: [+0x2ca] x [+0x2c8]` (**both from one register, 0x138**).

This corrects my earlier analysis: `Detect input size` is NOT taken from
the block 0x1440..0x1474 but from the geometry register 0x138.

### A CONTRADICTION that I could not explain

Register 0x138 is THE SAME for us and for stock:

| register | stock | us |
|---|---|---|
| 0x0128 | 00000500 | 00000500 |
| 0x0130 | 0437077f | 0437077f |
| **0x0138** | **0437077f** | **0437077f** |

`0x0437077f` gives exactly (0x77f+1) x (0x437+1) = **1920 x 1080**.

Yet `/proc/driver/isp` prints `1920x1080` on stock and `0x0` for us —
consistently, eight reads in a row on each side, and for us even after
the probe is stopped, when the register keeps its value.

Checked and ruled out:
- the register base is correct: at 0xe8400000 the revision ID 0x5A542093 is read;
- the guard branch of `isp_read.part.0` (returns 0 when base <= 0x10000000)
  has nothing to do with it: the base is set via `ioremap` in `isp_driver_init`, that is,
  when the module is loaded, and is always valid;
- the value does not flicker: 0x138 reads the same many times in a row.

**I have no explanation.** Either the driver reads another mapping of the same
area, or I have worked out the field layout wrongly. Until this is cleared up, rely
on the PIC_START/PIC_END counters, not on the Detect input size line.

### Snapshot comparison: 306 differences, almost none significant

Both `ispdump --all` snapshots were taken during the stream. After filtering out buffer
addresses, gamma (0x690..0x890) and the table (0xb4c..0xc28), 92 remained.

Most of them are an HONEST consequence of the different geometry: stock runs at
2560x1440, we at 1920x1080. The values scale exactly:

| register | stock | us | |
|---|---|---|---|
| 0x0f08 | 2559 | 1919 | width-1 |
| 0x0f10 | 1439 | 1087 | height-1 |
| 0x1204 | 1439/2559 | 1087/1919 | height/width |
| 0x1228 | 320 | 240 | ratio 1.333 |
| 0x1358 | 2560/2560 | 1920/1920 | |

The rest is statistics filled by the hardware (0x1258..0x12d8,
0x1420..0x1474, 0x0604..0x062c): non-zero in stock, zeros for us, because
frames do not complete. That is a consequence, not a cause.

### What remained unexplained

Three registers are in our table and still differ — stock
overwrites them after initialisation:

| register | table | stock | us |
|---|---|---|---|
| 0x0570 | 0x020002e4 | 0x0200035c | 0x020002e4 |
| 0x0574 | 0x035c0200 | 0x02e40200 | 0x035c0200 |
| 0x0590 | 0x0000000d | 0x0a | 0x06 |

In 0x0570/0x0574 the halves in stock are swapped relative to the table.

Registers 0x10, 0x14, 0x18, 0x64 are filled with solid ones for us
(0x3ffff, 0x1fff, 0x7ffff, 0x7ffff), stock has selective values there
(0xe002, 0, 0x800, 0x8081). It looks like accumulated unhandled interrupt
flags, but I have not confirmed the purpose of the registers: `test_dmu` (0x614)
reads bits 9..10 of register 0x18 and expects the value 3 — and that value is exactly
what WE have, not stock. It is too early to draw a conclusion.

## Who sets the number of lines for the receiver: NOBODY, and our sensor is configured correctly

I went down the chain from top to bottom, with measurements at both ends.

### The receiver setup contains no geometry

The MIPI driver has exactly TWO commands, it knows nothing else
(everything else -> 0x80254007):

| command | handler | what it sets |
|---|---|---|
| 0x40036954 | mipiCtrl_Init (0x1a38c) | number of lanes (1/2/4) and rate code |
| 0x40066955 | mipiWrap_Init (0x1a468) | modes: WDR, vc id, wrap bits |

**Neither contains a frame size.** The application does not tell the receiver the geometry
at all: the receiver counts the number of lines itself, between the frame start
and frame end signals, and puts the result into `wrap[0x14]`, from where
`mipi_proc_show` reads it. There are no writes to `wrap[0x14]` in the whole module.

Our setup (`isp_mipi_init` in `isp_sensor.c`) sends both commands with the same
values as stock, and the report confirms it: lane 1,
800~999 Mbps.

### Sensor registers for us and for stock MATCH BYTE FOR BYTE

Read with the `snsregs` tool over I2C, both measurements during the stream:

| register | stock | us |
|---|---|---|
| 0x3000, 0x3001 | 0x00, 0x00 | same |
| 0x3020 / 0x3021 | 0x8c / 0x0a | same |
| 0x3022..0x3027 | 00 00 d0 02 00 00 | same |
| 0x3140..0x3143 | 01 01 00 00 | same |

Height: 0x0a8c = 2700 half-lines = **1350 lines** (1080 + 270 of blanking),
identical for both. This is exactly the number stock shows in
`Detect frame size: 6348x1350`.

### MISTAKE IN THE PREVIOUS MEASUREMENT: flickering sf heigh is normal

The previous analysis recorded that `sf heigh` is 0 for us against 1080 for stock,
and that this was the main lead. **The conclusion is wrong.**

The field flickers: it is zeroed between frames. Twelve reads in a row:

```
ours:    1080 0 1080 0 0 0 1080 0 0 0 1080 0
stock's: 1080 0 1080 0 0 0 1080 0 0 0 1080 0
```

The picture is IDENTICAL. I caught the field at a moment of zero and took that for a
fault. A single read of `/proc/driver/mipi` says nothing about the state of the
receiver — it has to be read several times in a row.

### Where the difference really is

| | stock | us |
|---|---|---|
| sensor registers | identical | identical |
| MIPI sf heigh | flickers 1080/0 | flickers 1080/0 |
| MIPI frame rate | 25 fps | 25 fps |
| MIPI errors | none | none |
| **ISP Detect input size** | **1920x1080** | **0x0** |
| **ISPP PIC_END** | **840 of 840** | **2 of 913** |

Our sensor and MIPI receiver work IDENTICALLY to stock. Frames reach the
ISP at full rate and without errors. The divergence starts inside the ISP:
`Detect input size` is 1920x1080 in stock, zero for us.

This field, unlike `sf heigh`, stays stable in stock, while for us it is
stably zero — checked by repeated reads.

### Tool

`custom/app/src/plat/snsregs.c` (target `snsregs`) — reads cv2003
registers over I2C (bus /dev/i2c-0, address 0x35). Read-only, safe to run
on top of stock. Without arguments it prints the set of geometry and
synchronisation registers and recalculates the height from half-lines; with arguments,
`snsregs 0x3020 16`, an arbitrary range.

## MIPI frame layout: the receiver does not count up the HEIGHT

Direct comparison of `/proc/driver/mipi` for our probe and for the working
stock, both measurements during the stream.

| field | stock | us |
|---|---|---|
| sf width | 1920 | 1920 |
| **sf heigh** | **1080** | **0** |
| sframe start / end | grow equally | grow equally |
| overflow | 0 | 0 |
| mipi lane | 1 | 1 |
| Software Data rate | 800~999 Mbps | 800~999 Mbps |
| sensor input data | yes | yes |
| all *status / *fatal status | ok | ok |

**The reports match in everything except a single field, `sf heigh`.**

The field is live: it is bits 16..27 of the word `wrap[0x14]`, filled by the receiver
hardware during reception; there are no writes to `wrap[0x14]` in the whole module
(analysis of `mipi_proc_show`, already in `doc/disasm/c/mipi_proc_show.c`).

Reception is CLEAN, however: not one of the detailed error lines is printed,
that is, not a single summary bit is set — neither SOT (no synchronisation), nor
CRC/ECC, nor `err match frame start or frame end`, nor `err frame sequence`,
nor `err match line start or line end`. The receiver accepts correct
lines of the correct width and does not see the end of the frame.

### The frame rate adds up, only completion stalls

Measurement with the probe running, snapshots 2 s apart:

```
snap 1:  MIPI start=3657 (+51 in 2 s)   ISP START=3419 END=8 OVF=3411
snap 2:  MIPI start=3708 (+51 in 2 s)   ISP START=3470 END=8 OVF=3463
snap 3:  MIPI start=3759 (+51 in 2 s)   ISP START=3521 END=8 OVF=3514
snap 4:  MIPI start=3810 (+52 in 2 s)   ISP START=3573 END=8 OVF=3565
snap 5:  MIPI start=3862 (+51 in 2 s)   ISP START=3624 END=8 OVF=3617
```

+51 frames in 2 s = 25.5 fps, exactly the expected rate. The growth of ISP PIC_START
is exactly the same: ALL frames arrive. Only PIC_END is stuck (8, not growing).

### NPU and JPEG have nothing to do with the pipeline

Checked separately, because stock loads `nna.ko` and `jpeg.ko`, and its
channel report has channel 2 in RGB888 format at 5 fps, which looks like the input
of a detector.

With stock LIVE and pushing frames (ISPP 906/905, OVERFLOW 0):

- `/proc/driver/nna`: the channel table is EMPTY, neither Receive nor Finish;
- `/proc/driver/jpeg`: `JPEG STATUS: IDLE`, FINISH/DROP/KICKOFF all 0.

That is, the reference pipeline works fully without NPU and without JPEG, and their
absence in our case affects nothing.

### IMPORTANT: about a mistake in the previous analysis

The section above ("the input does not close into a frame") is based on registers 0x1440..0x1474,
read with the `ispdetect` tool, and there I wrote that `Detect input size`
is zero. That is TRUE as a fact, but my conclusion "line clocks are counted but the
width is not" was incomplete: `/proc/driver/isp` at the same moment
showed `Detect input size: 1920x1080`, while `ispdetect` showed zeros.

The cause of the discrepancy has not been found (probably I am reading the wrong register base,
or the fields are computed differently from how I worked it out in `v_seq_show`). One should
trust `/proc/driver/mipi` and `/proc/driver/isp`, not my `ispdetect`,
until the discrepancy is sorted out.

The essence of the finding does not change and even becomes more precise: the width is counted
(1920), the height is not (0).

## Why ISPP does not finish the frame: the input does not close into a frame

A direct measurement, comparing the live registers of our probe and of the working stock
(both read DURING the stream, `ispdump --all`).

### Input measurement block 0x1440..0x1474

This is not configuration but MEASUREMENT: the hardware itself counts what arrived at the input.
Registers 0x1300..0x1500 are not in the `isp_regs_stock.h` table — neither stock
nor we write them.

| register | stock | us | meaning |
|---|---|---|---|
| 0x1440 | 0x36 | **0** | ticking counter |
| 0x1448 | 0x55a | **0** | 1370 lines = 1080 + 290 of blanking |
| 0x144c | 0x55a | **0** | same |
| 0x1450 | 0x559 | **0** | 1369 |
| 0x1454 | 0x559 | **0** | 1369 |
| 0x1458 | 0x006a2c29 | **0** | clock counter |
| 0x145c | 0x006a2bf2 | **0xffffffff** | clock counter |
| 0x1460 | 0x078018cd | **0x000018cd** | upper = 0x780 = 1920 (width), lower = 6349 clocks per line |
| 0x1464 | 0x0082ca24 | **5** | 8571428 clocks |
| 0x1468 | 0x001fa400 | **0** | **2073600 = 1920 x 1080, exactly a frame** |
| 0x146c | 0x107f | **0** | |
| 0x1470 | 0x0068995e | **0** | |

**The decisive observation.** The whole block is dead for us, EXCEPT for one value:
the lower half-word of 0x1460 = 0x18cd = 6349 clocks per line — and it matched
stock EXACTLY, to the unit. The upper half-word (width 1920) is zero for us.

Interpretation: the hardware counts the line clocks correctly, that is, the signal from the
MIPI side reaches the block and is marked up correctly horizontally. But the width,
the number of lines and the frame size it does not count at all. The frame at the input does not
close: lines keep coming, there is no end of frame.

This is exactly what is missing for PIC_END, and it explains everything else:
ISPP starts a frame, does not get its end, the next start arrives into an
unfinished frame -> overflow -> reset.

### The /proc/driver/isp report names the cause in plain words

Analysis of the block that prints the causes (isp.ko 0x3048..0x30d8):

| report line | field |
|---|---|
| ISP Soft Reset Total Count | +0x35c |
| **Vi Overflow Count** | **+0xc4c** |
| Pipeline Conflict | +0xc50 |
| Pipeline not complished | +0xc54 |
| Proc Command Triggered | +0xc58 |

Our measurement: `Vi Overflow 1709`, all other causes are ZERO. That is,
we are being reset exclusively by input overflow, not by a pipeline conflict
and not by incompleteness.

### ISP interrupt bit map (handle_isp_interrupt 0x1f28)

The interrupt is read from register `[ISP base + 4]` and decoded bit by bit:

| bit | branch | counters (cur./TOTAL) | what it does |
|---|---|---|---|
| 0x1 | 0x2048 | +0x284 / +0x338 | |
| 0x2 | 0x20f4 | +0x28c / +0x340 | |
| **0x4** | **0x2468** | **+0x294 / +0x348** | **VI OVERFLOW -> vpu_hook_reset** |
| 0x8 | 0x23a4 | +0x298 / +0x34c | |
| 0x2000 | 0x2520 | | |
| 0x10000 | 0x22b0 | | switch_buff_in_vigen_mode |
| **0x20000** | **0x1f84** | **+0x290 / +0x344** | **-> vpu_hook_interrupt** |

The overflow branch (0x2468): when `[+0xb9c]==0` and `[+0xba0]==1` it increments
`Vi Overflow Count`, then, depending on bit 0 of mask `[+0xc48]`, either calls
`vpu_hook_reset` (0x24bc) or simply exits.

### What else differs in the live registers

Of 303 differences, 30 are buffer addresses (different memory, normal). Of the rest,
almost all are explainable: gamma 0x690..0x890 and the table 0xb4c..0xc28 are simply
different sets of coefficients; 0x1204/0x120c — stock is at 2560x1440, we at
1920x1080.

Three registers ARE in our table and still differ — stock
overwrites them after the initial setup:

| register | table | stock live | us live |
|---|---|---|---|
| 0x0570 | 0x020002e4 | 0x0200035c | 0x020002e4 |
| 0x0574 | 0x035c0200 | 0x02e40200 | 0x035c0200 |
| 0x0590 | 0x0000000d | 0x0a | 0x06 |

In 0x0570/0x0574 the halves in stock are SWAPPED relative to the table.
Field 0x590 is modified by the driver itself in the interrupt handler (0x26c4:
`bic #6` / `orr #2`).

Register 0x30: stock has bits 21 and 22 set, we do not (0x00fedf83 against
0x009edf83). It is not in the table; the driver only checks these bits
(0x331c, 0x3348).

### Tool

`custom/app/src/plat/ispdetect.c` (target `ispdetect`) — reads the block
0x1440..0x1474 in a loop while the stream is running and converts them into "detect
WxH" by the formula from `v_seq_show`. Read-only, safe to run on top of stock.

IMPORTANT about the order of measuring: take it strictly while the stream is being held.
After the probe finishes the registers are zeroed, and the snapshot looks the same
as at rest — I got this wrong once and took a useless snapshot.

## Number of channel buffers: does NOT affect the stop (verified by measurement)

The theory was: stock has one DATA buffer on channel 0, we have two, and the frames
stall right after the second — so buffer switching is what breaks.

**The theory is refuted.** The number of buffers is set by the driver command
`buf_<channel>_<number>` in `/proc/driver/vpu` (analysis: `vpu_parse_cmdline` 0x8104 ->
`vpu_chn_set_buf_num` 0xceec; zero is turned into 1, more than 10 into 10; with the
pipeline already running, that is `[obj+16] != 0`, the command answers 0x80094001).

The command really does take effect — this is visible from the memory use of channel 0:

| buffers | channel 0 memory |
|---|---|
| 1 | 3.2 MiB |
| 2 | 6.3 MiB |
| 3 | 9.3 MiB |
| 4 | 12.4 MiB |
| 8 | 24.6 MiB — `mmb alloc failed, Out of memory` |

Five runs in a row, holding 12 s each:

| run | buffers | PIC_START | PIC_END | START growth | END growth |
|---|---|---|---|---|---|
| 1 | 2 | 331 | 2 | 331 | **2** |
| 2 | 1 | 671 | 4 | 340 | **2** |
| 3 | 3 | 1029 | 6 | 358 | **2** |
| 4 | 4 | 1379 | 8 | 350 | **2** |
| 5 | 2 | 1717 | 10 | 338 | **2** |

**Exactly two completed frames per run with any number of buffers.** Frames taken
by the application — zero in all five cases.

A TRAP I almost fell into again: the ISP counters run cumulatively over the
lifetime of the module and are NOT zeroed between probe runs. From the absolute values
(2, 4, 6, 8) a convincing false rule emerges, "PIC_END = 2 x number of
buffers"; the fifth measurement with two buffers gave 10, not 2, and the rule fell apart.
Only the INCREMENTS can be compared. This is exactly the trap described in the
section on ISP counters.

### What was nevertheless worked out in substance

Switching of output buffers (`vpu_hook_interrupt`, PIC_START branch):

```
12914:  r9 = [group+0x180]       <- current index
12918:  sl = [group+0x188]       <- total buffers
1292c:  r0 = r1 + 1
12934:  bl __aeabi_uidivmod      <- r1 = (r1 + 1) % total
12938:  r3 = r1 + 10
1293c:  r3 = [group + r3*4]      <- buffer reference count
12944:  bgt 12924                <- busy: try the next one
12924:  cmp r9, r1               <- gone full circle?
12928:  beq 12b68                <- YES: none are free
...
129fc:  r9 = r9 + 5
12a08:  r2 = [group + r9*16]     <- physical address of the chosen buffer
12a0c:  bl vpu_set_chn_output    <- set it up for the next frame
```

Whether a buffer is free is decided by `vpu_check_idle` (0x160c4) — a thin wrapper around
`media_object_is_buf_used`: a buffer is released only when the
CONSUMER has let it go.

The "none free" branch (0x12b68) with the channel open (`[group+0x4e4] == 1`,
the flag is set by `vpu_open_chn` 0xefac and cleared by `vpu_close_chn` 0xf29c):

```
12b80:  [group+0x288] = 1             <- flag "stopped because of buffers"
12b8c:  bl vpu_set_chn_enable(r2=0)   <- DISABLES the channel
12b98:  [group+0x508] += 1            <- count of such stops
12bc8:  bl fhk_mtrace                 <- event into the trace
```

This does not happen for us: the measurement shows that this is not where we stop.
The buffers are free, the channel is not disabled — the frame simply does not complete.

## The reset condition: fully worked out

`isp_driver_reset_pre` itself does NOT contain the condition — it is one of the operations
of the `isp_hook_reset` dispatcher (isp.ko 0x1d80), which chooses by the code in r0:

| r0 | what it does |
|---|---|
| 0 | `isp_driver_reset` (or `isp_driver_reset_reconfig_reg` if `[+0xc44]` != 0) |
| 1 | `isp_driver_reset_post` |
| 2 | `isp_driver_reset_pre` — only when `[+0xc44] == 0` |
| other | returns `0x80084007` |

It is called by `vpu_hw_reset` (more precisely its tail, which Ghidra split out as
`vpu_hw_reset_clr`) in exactly one sequence: `reset_pre` (code 2) ->
`vpu_loopbuf_reset_pre` -> `isp_driver_reset` (code 0) -> `vpu_loopbuf_reset`
-> restoring ~364 registers from the shadow copy -> clearing `[+0xf64]` ->
`reset_post` (code 1). This is just the reset procedure, the decision is made higher up.

**The real condition is in the PIC_START branch of the `vpu_hook_interrupt` handler:**

```
126c8:  r3 = object + 0x3000
126cc:  r3 = [r3 + 0xf64]     <- "VPU busy" flag
126d0:  cmp r3, #0
126d4:  beq 126e4             -> free: the usual path, frame start
126d8:  r3 = [r4 + 0x5a4]     <- r4 = group ([global+0x104])
126dc:  cmp r3, #0
126e0:  bne 127b4
126e4:  ... usual path ...
127b4:  r3 = [r4 + 0x5ac]
127b8:  cmp r3, #0
127bc:  beq 126e4             -> the usual path anyway
127c0:  bl vpu_hw_reset       <- RESET
```

That is, a reset happens when a new frame arrives while **the previous one has not yet
completed** (`[+0xf64]` is set) and both group fields are non-zero.

The PIC_END branch (0x127f4) has NOT A SINGLE check at its entry: it
unconditionally clears `[+0xf64]` (0x1287c) and increments `PIC_END_IRQ_CNT`
(0x12884). So if PIC_END arrives, the flag is always cleared.

**The conclusion is strict: PIC_END simply does not arrive for us from the third frame on.** It is
a hardware interrupt, not a driver decision, and the reset is a consequence, not a
cause. The ISP counters confirm this:

| counter | stock | us |
|---|---|---|
| ISPP PIC_START Total | 542 | 3199 |
| ISPP PIC_END Total | 541 | **6** |
| ISPP OVERFLOW Total | 0 | 3193 |

Frames start and do not complete; each unfinished one gives an overflow.

Be careful with the `Detect frame size` field in `/proc/driver/isp`: for us it
shows `6348x1350` with 1920x1080 set, and this looks like obvious
breakage. But in STOCK it is exactly the same, `6348x1350`. It is not the frame size
(it looks like a count of clocks or raw MIPI samples), and it is not a sign
of a fault.

The fields `[group+0x5a4]` and `[group+0x5ac]` are only read in isp.ko, there is
not a single write — as with `[+0xf68]`. `+0x5a4` is also read by `vpu_get_fps`,
`vpu_get_cpy_data`, `vpu_get_bgm_data`, `vpu_set_chn_gosd`,
`vpu_query_ext_bufsize`, and there the base is computed as `r2 + 0x760*channel`,
that is, it is a CHANNEL field; the interrupt handler takes channel 0.

## There is NOTHING between MIPI and ISP, and there is no break there either

The question was: what block stands between the MIPI receiver and the ISP input, and how does its
configuration differ from stock. The answer: there is no such block at all.

### Mapping layout

`mipi_driver_init` (isp.ko 0x19a3c) maps exactly four blocks, and the addresses
are visible right in the code:

| address | size | field | what it is |
|---|---|---|---|
| `0xf1100000` | `0x200` | `[+0x18]` | MIPI controller (errors, number of lanes) |
| `0xf1000000` | `0x40` | `[+0x30]` | wrap: geometry of the received frame |
| `0xf1700000` | `0x200` | `[+0x00]` | register `0x28` — transfer rate code |
| `0xf0000000` | `0x3000` | `[+0x48]` | state, only for the report and the dump |

Checked against the prologue of `mipi_proc_show` (0x19c20): `sf width`/`sf heigh` are read
from `[+0x30]`, that is `0xf1000000 + 0x14`; the number of lanes from `[+0x18] + 4`; the rate
code from `[+0x00] + 0x28`. Block `0xf0000000` takes no part in the pipeline — only
`mipi_proc_show` and `mipi_driver_exit` access it.

The ISP registers are separate, at `0xe8400000` (`isp_driver_init` 0xb1c, size
`0x100000`). The driver knows no third block between `0xf1xxxxxx` and `0xe8400000`:
the stream goes from the receiver straight into the ISP.

### The earlier conclusion about a break is WITHDRAWN

Above in this file it is written that the frame does not reach the ISP. **This is wrong.** The conclusion
was drawn by comparing the instantaneous ISP pixel counters with the accumulated
`sf heigh` — the same "instantaneous vs accumulated" trap that has already been
hit twice in this project. A direct measurement refutes it:

```
MIPI receiver:  sframe end        1042
ISP:            PIC_START Total   1042     <- one to one
                PIC_END   Total      2
                OVERFLOW  Total   1040
```

The match is exact: every frame that left the receiver reaches the ISP and
starts processing.

### The receiver is fully in order

Measured over time, while the stream is definitely running:

- `sframe end` 622 → 647 per second = exactly 25 fps, as configured
- `overflow: 0` — no receive overflows
- `sf width 1920`, `sf heigh 1080` — the size is correct
- all `mipi ctrl status` statuses: `ok`

### What remains unexplained

At the same moment, with the stream running, the ISP input measurement counters are empty:

| register | stock | us |
|---|---|---|
| `0x1460` clocks\|active | 6348\|**1920** | 6348\|**0** |
| `0x1464` pixels per frame | 8 571 427 | **5** |
| `0x1468` input pixels | 2 073 600 | **0** |

The ISP **does receive** the frame and starts on it, but its own input measurement block
does not count a single active pixel. There is a start, there is no data — hence
the overflow on 1040 frames out of 1042.

The search should continue not between MIPI and ISP but **inside the ISP input block**: what
allows it to accept pixels after the frame has started.

## SOLVED: what allows the ISP to accept pixels

Eleven registers that we did not set **at all** — neither by the table nor by
geometry. With them the pipeline started: 486 frames instead of zero, zero overflows.

### How they were found

By comparing snapshots, with a mandatory stability check. The stock snapshot was taken
twice, and only the registers that **match in both
snapshots** were considered configuration (floating ones are measurement results, writing them is pointless).

This check is not a formality here. The neighbouring `0x1434` and `0x1438` looked
exactly the same — non-zero in stock, zero for us — but between snapshots they float
(`0x017b` → `0x0167`, `0x0177` → `0x0163`), that is, they are measured by the hardware. Without
the check I would have spent an attempt on writing them.

Of 3150 stable registers, 253 differ from our snapshot; after filtering out
buffer addresses and gamma correction tables 42 remained, of which exactly 11 are those
where stock sets a value and we have zero.

### The registers themselves

```c
{ 0x02a4, 0x0000000f },
{ 0x02cc, 0x00000001 },
{ 0x02e0, 0x0000000f },
{ 0x0604, 0x00081009 },
{ 0x0608, 0x007d0085 },
{ 0x060c, 0x000006d9 },
{ 0x0610, 0x220727d1 },
{ 0x0614, 0x00003255 },
{ 0x0624, 0x00081009 },
{ 0x0628, 0x007d0085 },
{ 0x062c, 0x000006d9 },
```

Blocks `0x604..0x614` and `0x624..0x62c` match pairwise — like the
`REG_LINE_*` pairs. The values were taken from a live stock at 1920×1080; what they mean has not been
worked out: they are not in `Ispp_Init` and `Ispf_Init`, they cannot be found by constants in the stock
application, apparently they are computed on the fly. So for a different
resolution they will have to be captured again.

### Result

| | before | after |
|---|---|---|
| frames taken | 0 | **486** |
| ISPP PIC_START/END | 548/**2** | 535/**535** |
| IPF PIC_START/END | 2/2 | 535/535 |
| ISPP OVERFLOW | 546 | **0** |
| resets | 546 | **0** |

The ISP input counters matched stock to the bit:

| register | stock | us now |
|---|---|---|
| `0x1460` clocks\|active | 6348\|1920 | **6348\|1920** |
| `0x1464` pixels per frame | 8 571 427 | **8 571 427** |
| `0x1468` input pixels | 2 073 600 | **2 073 600** |

`Detect frame size: 6348x1350`, `Detect input size: 1920x1080`,
`Vi Overflow Count: 0` — everything as in stock.

### Causality is proven

Added the `--no-extra-regs` option. Without these registers the picture returns
exactly to the earlier one: 0 frames, `ISPP 548/2`, 546 overflows, 546 resets.
That is, it is precisely them, not incidental changes.

## Frame snapshot: the buffer contains data, the pipeline matches stock

A frame was taken from the channel 0 buffer and compared with a frame from the working stock.

### The layout of the GetChnFrame (nr=112) response had been guessed wrongly

The earlier fields gave garbage: "first frame: 2732384256x3059847168, address 0x5a0".
The "width" turned out to be the buffer physical address `0xa2dce000`, and the "index" came out as
1440. The real layout was obtained by decompiling `vpu_get_chn_frame` (0xfa10):

| word | what it holds | source in the driver |
|---|---|---|
| `[0x18]` | **buffer index** | `[channel+0x2cc]`, taken by `vpu_lock_buf_with_idx` |
| `[3]`, `[4]` | width, height | `[channel+0x1e8]`, `[+0x1ec]` |
| `[6]`,`[7]`,`[8]` | plane 0: address + two addends | `0x2ec`, `0x2f0`, `0x2f4` |
| `[9]`,`[10]`,`[11]` | plane 1 | `0x2fc`, `0x300`, `0x304` |
| `[12]`,`[13]`,`[14]` | plane 2 | `0x30c`, `0x310`, `0x314` |
| `[2]` | **not the index** but the number of planes | 4 for format 5, otherwise 1 |
| `[0x12]` | format code | `[channel+0x274]` |

After the fix: `first frame: 2560x1440, buffer 1, Y 0xa2dce000, UV 0xa3152000,
planes 1, format 1` — everything makes sense.

### What is in the frame

The snapshot was taken at night, without lighting. The frame is flat, almost white:

| | ours | stock |
|---|---|---|
| mean Y | 228.3 | 227.5 |
| spread | 220..229 | 218..228 |
| UV chroma | exactly 128 | — |
| distinct values | 10 of 256 | 12 of 256 |

**The frames match to within units.** So ISP, VPSS and frame readout work for us the same
way as in the vendor application: the white field is a property of shooting in the dark, not
a mistake of ours. The check was passed precisely by comparing with stock captured in the same
conditions and in the same way — without it a white frame is easy to take for a breakage.

Side observation: stock writes only 1080 of the 1440 lines, the rest remains
filled with the value 128 (neutral grey). This is visible in the PNG too — a grey stripe
at the bottom of the stock frame.

### Tools

- `--dump <file>` in ispown: takes the first captured frame (Y + UV) via mmap
  of physical memory, **before** the buffer is unlocked, so that the hardware does not
  overwrite it.
- `memdump <physaddr> <length> <file>` — take a buffer of any application, including
  stock, at an address from `/proc/driver/vpu`. Via `dd` from `/dev/mem` this does not
  work: the kernel gives out such areas only through mmap, and dd silently reads zero
  bytes.

## There IS a picture in the buffer, but the pipeline is heavily overexposed

A short history of the conclusion, because it is about method. First I decided that there
was a picture (a stretched PNG showed details). Then that there was none: the mean
brightness across bands differed by only 1.2 units, and that is how a uniform field
behaves, not a scene. The first conclusion proved right: on a PNG of our ISP
output buffer, **without any stretching**, one can see a round lamp, screws around
its rim, a sticker with text and a panel on the right. The image is real.

Why uniformity across bands was deceptive: the whole scene went into overexposure, into the
band 212..253 at the top of the scale. Large areas differ by
units, and by means this is indistinguishable from noise — although there is structure in the data.

**What to really check with:** look at the PNG. Both unstretched and
stretched — together. The stretched one alone shows structure even in noise;
the unstretched one alone shows nothing under overexposure. Band means as the
only indicator do not work: here they gave a false negative
answer, and earlier stretching gave a false positive.

### Reference: the stock buffer at night

Taken at the address from `0x1350` with `ipcam` running: mean 112.2, range
0..255, **256 levels**. In the PNG it is a dark frame with bright noise speckle and
a light stripe at the bottom, that is, a night scene, as it should be. The comparison
of PNG sizes is telling in itself: the stock one is 175 KB, ours 54 KB — in an
overexposed frame there is almost nothing to compress.

### Our numbers

| check | our buffer | stock buffer |
|---|---|---|
| mean | 242.2 | 112.2 |
| range | 212..253 | 0..255 |
| levels | 42 | 256 |
| spread across 9 bands | 3.0 | 12.5 |

The frames are live: five snapshots of one run differ in 17% of bytes.

### Not one register affects the buffer contents

Checked on a LIVE stream, without restarting the probe (a restart
reinitialises the whole ISP, and then one cannot tell what had an effect).
Tools: `snsregs w <address> <value>` for the sensor, `ispoke <offset>
<value>` for the ISP. Both read back what was written and print any mismatch.

| what I changed | how | brightness before | after |
|---|---|---|---|
| sensor exposure time, by a factor of 130 | `0x3048..0x304a` | 228.8 | 228.8 |
| exposure time on a live stream, twice | same | 228.8 | 228.8 |
| black compensation, 4 channels | `0x025c/0x0260/0x0264/0x0268` = 0 | 228.8 | 228.8 |
| gamma curve (**measurement invalid**, see end of file) | `--no-gamma` option | 234.3 | 234.5 |

All writes are confirmed by reading back. The brightness did not move **by a single unit**.

A separate finding about gamma: we write the block `0x690..0x890`, but in the snapshot it
turns out to be zero — the hardware itself zeroes it. In stock it is zero for the same
reason, not because stock does not write it. So the `--no-gamma` option changed
nothing: the register is zeroed anyway.

### We and stock are at DIFFERENT points of the pipeline — a direct buffer comparison does not work

I took one frame each from buffer `0x1350` with stock running and during our
run, one after the other, in identical conditions:

| | ours | stock |
|---|---|---|
| mean | 243.3 | 112.2 |
| range | 212..254 | 0..255 |
| levels | 43 | 256 |
| pixels >235 | 98% | 8% |

By the numbers it comes out that stock has an excellent picture and we are overexposed. **In the
PNG it is the other way round:** we have a real image (lamp, screws,
sticker, panel), stock has black noise with a light stripe at the bottom.

Conclusion: at the address from `0x1350` stock holds intermediate material, not a
finished frame; ours already holds a processed image there. So **the numeric
characteristics of the stock buffers and ours must not be compared** — the 256 levels in
stock are a property of noise, not of quality. Comparison is possible only after
an identical point of the pipeline has been found.

### Active pixel counter: here is where the difference is

Comparison of the input registers with stock running and during our run, in identical
conditions. These are instantaneous per-frame values, not accumulated ones: they do not grow
but fluctuate by one.

| register | stock | ours | meaning |
|---|---|---|---|
| `0x1460` | `0x078018cc` | `0x000018cc` | **1920** active pixels per 6348 clocks against **0** |
| `0x1464` | `0x0082ca24` | `0x00000005` | 8 571 428 against 5 |
| `0x1468` | `0x001fa400` | `0x00000000` | 2 073 600 = 1920×1080 against 0 |

The lower half-word of `0x1460` (line clocks, 6348) is correct for us — only
the number of active pixels differs.

Meanwhile MIPI receives properly: `sframe start 9267`, `sf width 1920`,
`sf heigh 1080`, no overflows. The pixels reach the receiver.

`0x0100` (pkg ctrl) is zeroed after start: at startup the probe prints
`0x05`, while on a live stream it reads `0x00`. Restoring the value on a live stream
did not move the counters.

Hence: **the frame counters (ISPP, IPF) prove that the pipeline works, but not the
picture quality.** They ran level, there were no overflows, and yet the image
was overexposed beyond what the numbers could distinguish.

### False alarm: statistics pointers

I wrote that `0x04ec` and `0x0524` "move in stock, are frozen for us", and
took that for the cause. Wrong: both pointers **move** for us, cycling through
two values (`0xa2582230` ↔ `0xa258e3c0`) — exactly as in stock
(`0xa2f22230` ↔ `0xa2f2e3c0`). This is double buffering of statistics, and it
works. The earlier conclusion is a measurement artefact: two snapshots 3 s apart
happened to fall into the same phase.

The statistics buffer itself is filled: at the address from `0x0524` 73% of the words are non-zero.

Lesson for the future: **a pointer cycling through two values looks frozen when polled
rarely.** To tell them apart, several measurements in a row are needed with
a step shorter than the switching period.

### Gamma is zeroed by the hardware right during operation

In the first snapshot of our run the block `0x0690..0x0890` (128 entries) is non-zero,
in the second it is all zeros. In stock it is zero in both. That is, we write the
table, the hardware accepts it and zeroes it in the course of operation. This is not a difference from
stock but the same behaviour in different phases.

### SOLVED: exposure time was not applied without restarting the stream

> **Refuted 2026-12-28.** The sensor applies 0x3048..0x304a and 0x3154 on a live stream,
> stock does not stop the stream. Stop/start via 0x3000 tore 3–4 frames at every
> auto exposure step and produced dark rectangles from incomplete DRC statistics. Removed from
> `cv2003_exposure_lines` and `cv2003_gain_u6`; everything below about the mandatory restart is wrong.

The sensor always accepts registers `0x3048..0x304a` and returns them on
reading, but the new value does not act on the frame **until the stream is
restarted**. Because of this the `--exposure` option silently did nothing:
`isp_sensor_up` ends with the start command, so by the time of the write
the stream is already running.

The correct sequence is stop, write, start:

```
snsregs w 0x3000 0x01      # stop
snsregs w 0x304a .. 0x3048 ..
snsregs w 0x3000 0x00      # start
```

It is built into `cv2003_exposure_lines`, so `--exposure` works at
any moment.

Dependence after the fix, one and the same scene:

| intt | exposure | mean | range | levels |
|---|---|---|---|---|
| 20 | 1.5% | 228.9 | 220..232 | 13 |
| 400 | 29.6% | 235.7 | 216..250 | 35 |
| 1000 | 74.1% | 240.9 | 211..253 | 43 |
| 1340 | 99.3% | 243.3 | 211..254 | 44 |

Monotonic and in the right direction. In a stretched PNG at intt=20 the scene reads
clearly: the lamp, rim, screws, sticker with text, small lights on the right.

**What remains:** even at 1.5% exposure the frame stays at 228.9 and occupies
13 levels. The signal sits on a pedestal of about 228, and the useful range
adds only 15 units on top. This is the unsolved part of the overexposure: exposure time
shifts it but does not remove it.

### What does NOT change brightness

Checked on a LIVE stream. Tools: `snsregs w <address> <value>` for the
sensor, `ispoke <offset> <value>` for the ISP; both read back what was
written and print any mismatch.

| what I changed | how | was | became |
|---|---|---|---|
| black compensation, 4 channels | `0x025c/0x0260/0x0264/0x0268` = 0 | 228.8 | 228.8 |
| gamma curve (**measurement invalid**, see end of file) | `--no-gamma` option | 234.3 | 234.5 |
| third curve `0x0b4c..0x0c28` | 56 registers from stock | 243.3 | 243.3 |

The sensor gain matches stock completely: `0x3154=0x00`,
`0x314c/d=0x0040`, `0x3804=0x10`.

The third curve was checked twice — by writing on a live stream and by setting it at
initialisation. It was added to the table anyway: stock has these 56 registers
set, while ours were zeros, and the difference has to be removed regardless of
what it affects.

About gamma: we write the block `0x690..0x890`, the hardware accepts it and zeroes it in the
course of operation. In stock it is zero for the same reason, not because stock
does not write it. So `--no-gamma` changed nothing.

### SOLVED: gain — the range register 0x3804 is needed

Analysis of `again_tbl` and the stock driver (`0x386ab8..0x386c34`; in the symbols
this piece is labelled with someone else's name `GetSensorLtmCurve_GC2063_MIPI`, the landmark
is not the symbol but the write to `0x3154/0x314d/0x314c`) gave the whole mechanism.

**Gain table:** `.data 0x5b9008`, 249 `uint16` entries, monotonically
non-decreasing, from `0x0040` to `0x0800`, limiter `0xffff`. The format is U.6:
value/64 = multiplier, that is, from 1.0x to 32.0x. Index 128 gives exactly
2.0x — the scale is logarithmic, +128 indices double the gain.

**`0x3154` is the table row number, not the gain.** Stock searches linearly
for the first pair of neighbouring points that "bracket" the required value, and
writes the found index as is.

**What was missing with a direct write is register `0x3804`:**

```
gain <= 1024  ->  0x3804 = 0x10
gain >= 2048  ->  0x3804 = 0x15
```

Without switching the range the sensor stays in the previous one, and changing `0x3154`
gives nothing — this is exactly what I observed when the whole span `0x00..0x3f` did not
move the brightness by a single unit.

Stock write order: `0x3804` (range), then `0x3154` (index),
then `0x314d` (high byte of digital), then `0x314c` (low).
Digital gain is the remainder above analogue: if `gain >> 5` is not more than
63, 1.0 (`0x40`) is set, otherwise it is taken, capped at 1024.

Reconstructed C: `custom/app/doc/disasm/c/cv2003_set_gain.c`.

### Checked on the camera

Analogue, index 200 with range `0x15`: 241.9 -> **251.6**, the frame went
into saturation. It works.

Digital, with a stream restart (earlier I changed it without a restart, hence
the earlier conclusion "has no effect"):

| `0x314c` | multiplier | mean | range | levels |
|---|---|---|---|---|
| 0x40 | 1.000x | 241.9 | 212..253 | 42 |
| 0x20 | 0.500x | 237.6 | 214..252 | 39 |
| 0x10 | 0.250x | 234.2 | 217..248 | 32 |
| 0x04 | 0.062x | 230.1 | 218..238 | 20 |
| 0x01 | 0.016x | 228.8 | 219..231 | 13 |

### The `--gain` option

Gain is given in U.6 (64 = x1.0, 2048 = x32.0); the wrapper
`cv2003_gain_u6` does stop-write-start, as for exposure time. Checked
by runs with a reboot between them, one scene:

| `--gain` | multiplier | mean | range | levels |
|---|---|---|---|---|
| 64 | x1.00 | 242.4 | 212..253 | 42 |
| 256 | x4.00 | 251.3 | 218..255 | 38 |
| 512 | x8.00 | 253.9 | 227..255 | 29 |
| 1024 | x16.00 | 254.4 | 237..255 | 19 |

Monotonic, going into saturation, as it should.

### A correction to the table search

The condition in stock is `tbl[i] <= gain && tbl[i+1] >= gain`, the second comparison being
**non-strict**. We had a strict `gain < tbl[i+1]`, and this gave a different
index: the table has groups of repeats (`0x40` occurs four times in a row,
further on there are such groups of 2-4 entries right to the end), and a strict comparison
skips past the whole group and returns its end instead of its beginning. At gain=64
stock picks index 0, our former version 3. Over the working range
64..2048 there were 184 discrepancies out of 1985, after the fix zero.

The table itself in `cv2003_again.h` has been checked against the sample from stock: all 249
values match to the very last one.

### FOUND: the pedestal comes from a single register, `0x0e00`

By bisecting tables and addresses, in nine runs:

| what was skipped | mean | levels |
|---|---|---|
| nothing (full configuration) | 242.8 | 43 |
| the whole `Ispf` table | 149.0 | 31 |
| `Ispf`, addresses `0x0500..0x0fff` | 148.5 | 31 |
| `Ispf`, `0x0500..0x06ff` | 208.8 | 106 |
| `Ispf`, `0x0a00..0x0fff` | 156.3 | 13 |
| `Ispf`, `0x0a00..0x0aff` | 241.4 | 48 |
| `Ispf`, `0x0b00..0x0bff` | 241.1 | 44 |
| `Ispf`, `0x0c00..0x0cff` | 241.0 | 44 |
| `Ispf`, `0x0e00..0x0eff` | 156.2 | 12 |
| `Ispf`, **only `0x0e00`** | **156.3** | 13 |

The single register `0x0e00` with value `0x00000040` lifts the whole frame from 156
to 241. The value `0x40` = 64 is one in U.6 format, the same format as the
sensor gain. That is, it is a **brightness gain coefficient in the ISP**.

Incidentally: skipping `0x0500..0x06ff` gives 208.8 with **106 levels** — one and
a half times more than with the full configuration (43). Something there also compresses
the dynamic range, but that is a separate trail.

### Tool: the `--skip <lo> <hi>` option

A window of addresses to skip in the `Ispf` table. Registers with an offset in [lo, hi] are not
written — this is the bisection. The window deliberately does not act on
`Ispp`: it holds the configuration of the pipeline itself, and without either half of it the pipeline does not
start at all (verified, 0 frames). The `--no-ispp` / `--no-ispf` options
disable a table entirely.

### Model: `out = 128 + k * 113.7`

Register `0x0e00` sets `k` in U.6 format (value/64). Four measurements on
a live stream, one scene:

| `0x0e00` | k | mean | range | levels |
|---|---|---|---|---|
| 0x40 | 1.000 | 241.6 | 209..253 | 45 |
| 0x20 | 0.500 | 184.8 | 168..191 | 24 |
| 0x10 | 0.250 | 156.3 | 148..159 | 12 |
| 0x08 | 0.125 | 142.1 | 138..144 | 7 |

The linear model `out = base + k * sig` with `base = 127.9`, `sig = 113.7`
describes all four points with an error of no more than 0.1 unit.

So the picture is clear:

* **base ≈ 128** — a constant component that `0x0e00` does NOT multiply;
  it is exactly the middle of the scale, neutral;
* **signal 113.7** — what gets multiplied.

That is, `0x0e00` does not remove the pedestal but scales the image together with
it: at `k = 0.125` the range shrinks to 138..144, the picture does not become
more contrasty. What is needed is not a multiplier but the source of the base 128.

Indirect confirmation: with `0x0e00 = 0x10`, sensor gain x8 raised the
brightness only from 156.8 to 158.8, and the range stayed at 10 levels. The signal from
the sensor array is a small part of what the ISP sees; the bulk arrives before `0x0e00`.

### Second trail: block `0x0500..0x057f` is responsible for midtones

Skipping this range (18 registers) gives **256 levels and the full range
0..255** instead of 43 levels — but the picture turns into a binary raster:
the lamp is recognisable, there are no midtones. Band spread 22 against 2.5, local
range in 64x64 blocks is 235. That is, these registers form the midtones, and
without them the ISP outputs an almost two-level image. This is breakage, not
a solution, but a useful spot: there also lies the transform in which the signal
hits the ceiling.

Register `0x0538` = `0x40` from this block — the second candidate for a U.6
coefficient — was checked on a live stream (`0x40`, `0x20`, `0x10`): the brightness does not
change at all.

### Comparison of full snapshots with stock: 66 differences, all explained

I took full snapshots (3216 registers) with stock running and during our
run. 92 differ, 66 without gamma and buffer addresses. Of these:

* **eight registers `0x1258..0x1274`** — about `0x0003ff00` in stock, about
  `0x00038500` for us. They looked like the main candidate ("stock is pinned to the
  ceiling"), but two stock snapshots 3 s apart gave `0x0003ff0e` and
  `0x0003df83` — **they float**, these are hardware measurements, not configuration;
* `0x1234..0x124c`, `0x02e0`, `0x0018`, `0x0064`, `0x010c`, `0x0114`,
  `0x0270`, `0x0274`, `0x0c94`, `0x0f64..0x0fa0` — float too;
* only five are stable: `0x0f40` = 703, `0x0f48` = 575, `0x0f78` = 511,
  `0x120c` = 575|703, `0x1214` = 287|511. Ours in them are exactly half
  those values — these are **statistics window sizes**, and ours are correct for our
  geometry. Writing the stock values on a live stream did not change the brightness
  (244.2 -> 243.7).

None of the 66 is set by our tables, that is, the difference is a consequence of
operation, not of configuration.

**Conclusion of the comparison: in configuration registers we do not differ from stock.**
So the pedestal is not because we set a wrong value, but because we
did not set something at all — or it is in a place that is not visible in the snapshot.

### What stock does after the tables: WORKED OUT, nothing new

`isp_startup` (0x3572e8) — the whole order of stock initialisation:

```
isp_startup_pkg_init            (0x356780, empty stub bx lr)
isp_startup_Isp_SetMode         (0x356ba0, empty)
isp_startup_Ispp_Init           (0x356a80)  <- table
isp_startup_Ispf_Init           (0x356ba4)  <- table
isp_startup_Chip_Adapt_Init     (0x3572e4, EMPTY: a single bx lr)
callback [base+0x13f8]          <- if set
isp_startup_IspInPicCfg         (0x3571e4)
sensorDp_setAttribute2Isp       (0x3565b4)
isp_startup_Isp_PkgEnable       (0x3572bc)
```

Four steps remain after the tables, and all have been checked:

* **`Chip_Adapt_Init` is empty** — a single `bx lr`, does nothing;
* **the callback is not registered.** It is set by
  `isp_core_RegisterIspInitCfgCallback` (0x354ca8) into `[base+0x3f8]`, with the wrapper
  `API_ISP_RegisterIspInitCfgCallback` (0x3494d0). A search of the whole image:
  **not a single call of either one**. So the branch in `isp_startup`
  is skipped via `beq`;
* `IspInPicCfg`, `sensorDp_setAttribute2Isp`, `Isp_PkgEnable` are
  implemented on our side, the last one "word for word".

**Conclusion: in `isp_startup` stock does nothing beyond our tables.**

Worked out along the way: `isp_core_set_blc_init_cfg` (0x354cd0) takes a 16-bit
value and writes it into registers `0x13c` and `0x140`, duplicating it into both
half-words (`r3 | r3<<16`). But in the snapshots both have zeros there — BLC is set neither in
stock nor by us.

### The statistics are the same in stock: 245

I took the statistics buffer of the working stock (by the pointer from `0x0524`):
mean **245.2**, range 241..248. We have 241.7 in the same place.

That is, **stock has the pedestal too**, even slightly above ours, and its picture
is normal. So 245 in the statistics is normal, and the point is not that the
ISP sees an overexposed input.

The second stock output channel was checked too (`0x135c` = `0xa2b5b800`, we do not
use it): there is no picture there either — a white stripe, grey areas of 128
(unfilled) and a vertical raster. The band spread of 113 comes precisely from these
areas, not from the scene.

### Pedestal: what has been checked and ruled out

With gain reduced 64-fold the brightness does not drop below **228.8**. The minimum
exposure time gives the same floor (228.9 at 1.5% exposure). Two
independent paths hit one and the same number, so the constant
component is added **after** the sensor gain, already in the ISP.

What was checked and ruled out in the process:

| what I changed | how | was | became |
|---|---|---|---|
| black compensation, 4 channels | `0x025c/0x0260/0x0264/0x0268` = 0 | 228.8 | 228.8 |
| gamma curve (**measurement invalid**, see end of file) | `--no-gamma` option | 234.3 | 234.5 |
| third curve `0x0b4c..0x0c28` | 56 registers from stock | 243.3 | 243.3 |
| `0x0030` to the stock value | `0x009edf83` -> `0x00fedf83` | 228.8 | 228.8 |

The coefficients `0x0254`/`0x0258` are normal on a live stream (`0x01000100`).

### Withdrawn: "sensor gain is not applied"

I wrote that gain has no effect in any form, and supposed that
`0x3154` requires "another register or an accompanying write". The guess
is right, the conclusion is not: the accompanying write was found (`0x3804`), and gain
works on both channels.

Two measurement mistakes from which the wrong conclusion grew:

1. I changed **analogue** without `0x3804`, so the sensor stayed in the previous
   range and the index affected nothing.
2. I changed **digital** without restarting the stream, although in the same paragraph I wrote
   that there had been a restart. This is an inaccuracy in the description of the experiment, not only in the
   conclusion: with a restart the dependence is monotonic (see the table above).

### How it should NOT have been checked

Three experiments gave a false "nothing changes". Each cost an attempt:

1. **Without restarting the stream** the sensor registers read back but do not
   take effect. Reading back confirms the write, not the application.
2. **The buffer ring rotates:** the address from `0x1350` changes between two
   snapshots (`0xa2dce000` ↔ `0xa2888000`), and the "before" and "after" frames
   turn out to be from different buffers. Capture must be by an address read
   once, and both times at that same address.
3. **The run ends before the measurement.** With `--hold 12` there is no time for
   a snapshot from outside at all; `0x1350` then reads as `0x00000000`,
   and `memdump` silently captures the zero page. **A zero output address is
   a sign that the stream is not up yet or has already been stopped.**

### Exposure time: the `--exposure` option

We have no auto exposure. After the stock 1080P25 table the sensor is left with
`exp = 6`, that is, the exposure time is almost the whole frame — 1347 lines out of 1350.
At night this is unnoticeable, in daytime it gives overexposure.

The register is **inverted**: it holds the remainder of the frame, not the exposure time.

```
exp = VTS_half-lines - 2 * intt
```

A smaller `intt` gives a larger value in the register and a shorter exposure.
Verified by a direct read: with `--exposure 336` the sensor had
`0x3048..0x304a = 0x07ec` = 2028, exactly `2700 - 2*336`.

**The reservation is withdrawn along with the conclusion about overexposure.** I attributed the difference
244.6 -> 234.7 to exposure time, but a direct experiment showed that exposure time has no effect at all:
a 130-fold change, confirmed by reading the registers back, did not move
the brightness by a single unit. The spread between runs is the spread of the level itself,
not a response to the setting. The sensor gain was checked too and matches
stock completely (`0x3154=0x00`, `0x314c/d=0x0040`, `0x3804=0x10`).

### Chroma is empty — in stock too

> **WITHDRAWN 2026-12-26.** It is our setting: black-and-white mode, bit 0 of register `0x0e0c`. See "Washed-out frame and colour: black level, balance, DRC" at the end of the file.

In all our snapshots the U and V planes are filled with exactly 128, that is,
neutral: there is no colour in the data. I built the PNG from Y only, so it is grey —
but there would have been nothing to build a colour one from either.

A snapshot of the working stock shows **the same**: in the intact part of the frame U and V
equal 128 at 100%. So this is not a shortcoming of ours but a property of the pipeline configuration.

A trap I fell into along the way: the first stock dump gave a motley picture
(U — 77 levels, V — 62), and I concluded that stock has colour. In fact I had captured
the buffer asynchronously, at the moment a new frame was being written, and grabbed an area that
stock was overwriting. **A dump of someone else's buffer must be checked for integrity**: if
the image is "torn" into stripes, no numbers can be taken from it.

### Orientation

**Revised 2026-12-26.** The frame is not on its side and not mirrored: the camera was upside down, and the picture was
rotated by 180°. The flip register is `0x3028` (bit 1 — flip, bit 0 — mirror; stock `set_flipmirror`,
0x386fc0), not `0x3007`, which is why `--flipmirror` changed nothing. Verified on frames for all four values.
In `vrec` this is the `rotate=1` option.

## Stock adjusts the ISP frame by frame: sixteen controllers

This is the main thing we lack. Analysis of `isp_startup` (0x3572e8) showed that in
initialisation stock does nothing beyond our tables: `Chip_Adapt_Init`
is empty (`bx lr`), the callback `isp_core_RegisterIspInitCfgCallback`
(0x354ca8) is not registered anywhere in the image, the other three steps
(`IspInPicCfg`, `sensorDp_setAttribute2Isp`, `Isp_PkgEnable`) we have.

The difference is in the RUNTIME. The image contains sixteen `*_ctrl_run` functions, which stock
runs frame by frame:

| controller | address | ISP registers it writes to |
|---|---|---|
| `blc_ctrl_run` | 0x361b4c | 0x013c, 0x0140 |
| `apc_ctrl_run` | 0x361adc | 0x0c2c..0x0c70 (via `setGain`, `setFilterAndLut`, `setNr3dMtParam`) |
| `acr_ctrl_run` | 0x361d28 | — |
| `ccm_ctrl_run` | 0x361f4c | — |
| `cfa_smooth_ctrl_run` | 0x361fd4 | 0x0a08..0x0a10 |
| `cnr_ctrl_run` | 0x3620fc | 0x01c0..0x01e8, 0x0b28, 0x0b40..0x0b48 |
| `dpc_ctrl_run` | 0x362528 | 0x01c0 |
| `drc_ctrl_run` | 0x362c3c | 0x0590..0x0664 |
| `fc_ctrl_run` | 0x362ce8 | 0x0a04 |
| `gamma_ctrl_run` | 0x363ba0 | 0x013c, 0x014c, 0x0a78 |
| `gb_ctrl_run` | 0x363d04 | 0x01f0..0x0204 |
| `nr2d_ctrl_run` | 0x363eb4 | 0x0250, 0x0400..0x0414 |
| `nr3d_ctrl_run` | 0x364a00 | 0x0250..0x02d8, 0x0374 |
| `purple_ctrl_run` | 0x364a8c | 0x0c74..0x0c8c |
| `yc_ctrl_run` | 0x3652b4 | 0x0a64..0x0a70, **0x0e00**, 0x0e04..0x0e0c, 0x0eb0 |
| `ynr_ctrl_run` | 0x36579c | 0x0144..0x0150, 0x0194, 0x021c, 0x0260, 0x02fc, 0x0300, 0x04d8, 0x04dc, 0x0520, 0x0524, 0x0590..0x059c, 0x0aac |

Every single one begins by checking an enable flag (`tst r3, #8` or
similar) and takes the current gain via `isp_common_get_total_gain`
(0x357a20), after which it interpolates parameters from a table via
`gainMapping` (0x358418). That is, in stock the configuration is a function of gain,
recalculated every frame.

### Our pedestal 0x0e00 is YIE, and stock has THE SAME

`yc_ctrl_run` -> `yie_ctrl` (0x364e3c) writes exactly to `0x0e00`, splitting
it into two fields:

* bits 0..9 — `[cfg+0x4c4]`, brightness coefficient (64 for us)
* bits 16..23 — `[cfg+0x4c5]`, a SIGNED offset byte

The second field looked like the missing source of the base 128. Checking the snapshots did
NOT confirm this: both the working stock and we have `0x0e00 = 0x00000040`, that is,
the offset is zero in both. YIE is not the cause of the overexposure.

### A difference from stock found: bit 3 of register 0x0590

The only stable difference in the DRC block (`0x0590..0x0664`):

| register | stock (two snapshots) | we had |
|---|---|---|
| 0x0590 | `0x0000000a` | `0x00000002` |

The difference is bit 3, which `setSideBoundaryAndSatParam` (0x362b2c) takes from
bit 1 of byte `[cfg+0xc34]`.

**The earlier conclusion here was mistaken.** `isp_core.c` cleared this
bit with the comment "stock has the bit at zero" — the conclusion was drawn from the
POST-BOOT state of the register, when stock had not been started yet. On
a working stock the bit is set. Fixed to set it.

Also found out about the register itself: it is four bits wide and **the hardware does not
retain bit 0**. Writing `0x0d` from the table reads back as `0x0c`, writing
`0xff` as `0x0e`, writing `0xffffffff` also `0x0e`. So the bit is set
by a modification (`| 8u`), not by writing the whole value.

Measurement on the camera: with bit 3 on the mean is `239.8` (range 213..244, 32
levels) against `241.6` without it. A shift of 1.8 units — the bit has an effect, but
it is not what removes the overexposure. The fix is kept because it brings us closer to stock.

### BLC checked and ruled out

> **WITHDRAWN 2026-12-26.** The conclusion is wrong: it relied only on agreement with a stock started
> by hand. Writing `0x00300030` into `0x13c`/`0x140` removes the pedestal. See "Washed-out frame and colour: black level, balance, DRC" at the end of the file.

`blc_ctrl_run` (0x361b4c) writes only to `0x13c` and `0x140`, both branches
(direct and interpolating via `gainMapping`) converge there. In stock and in
ours these registers are zero — BLC is off in both, so black level subtraction
cannot be the cause.

## CORRECTION: the ISP statistics buffer consists of WORDS, not bytes

This was a mistake that for a long time misled the search for the cause of the overexposure.

The statistics buffer pointed to by registers `0x04ec` and `0x0524` consists
of 32-bit words, FOUR words per block:

| word | meaning |
|---|---|
| 0 | brightness sum over the block |
| 1 | number of pixels in the block — always 480 |
| 2 | minimum over the block |
| 3 | maximum over the block |

There are 64 blocks (8x8 grid). Mean brightness of a block = word0 / word1.

Previously the buffer was read as a byte array, and that is how the number "245.2 in
stock" came about, from which followed the conclusion: "stock sees the same as we do, so the
overexposure arises at the output". The number was meaningless — these are the low bytes
of 32-bit sums.

### Correct numbers: the issue is not brightness but CONTRAST

Measurement of one and the same night scene with the same yardstick:

| | mean | spread across blocks | std dev |
|---|---|---|---|
| stock | 66.6 | 22.4 (51.1..73.6) | 6.07 |
| ours | 60.1 | 7.8 (56.4..64.1) | 1.96 |

The brightness is almost the same — a 10% difference, not fourfold as had been thought. But
the contrast differs threefold: in stock there is a smooth meaningful
transition across the blocks (darker on the left, lighter towards the middle), we have an almost flat field with
faint ripple.

**The main consequence: this is measured by the ISP ITSELF, before the output.** So contrast
is lost in the input pipeline, not while forming the output frame. The whole
earlier search for "what raises the pedestal at the output" was looking in the wrong place.

The factor of 3.99 between our statistics (60.1) and our frame (239.8)
is NOT a breakage: it is the normal 10 bit -> 8 bit conversion, stock has
the same.

## drc_ctrl_run: worked out, no need to implement

> **WITHDRAWN 2026-12-26.** "DRC is idle" is wrong: bypassing it (`0x28` bit 22) noticeably
> lowers the shadows. The only true part is that the registers do not change during operation. See "Washed-out frame and colour: black level, balance, DRC" at the end of the file.

Analysis (0x362c3c): the check `ldrsb [cfg+17] >= 0` -> exit (a signed byte,
not `tst` as in the other controllers), then bit 7 of `[cfg+0xc34]` into bit 22
of register `0x28` (inverted), then `total_gain` and six tuners:
`setBrightParam` (0x362bcc), `getCurrentCurve` (0x362630),
`setContrastParam` (0x3626e4), `setGradCoordinate` (0x362884),
`setStatWindowSize` (0x36290c), `setSideBoundaryAndSatParam` (0x362b2c).

`setBrightParam` writes into `0x5ac` the byte `255 - value`, where the value is taken
either directly from `[cfg+0xc4e]`, or via `gainMapping` from the table
`[cfg+0xc70]`; plus `0x5a4` and `0x5fc`.

**No implementation is needed, and here is why.** All 24 registers that
`drc_ctrl_run` touches have been checked on a live stock:

* not one changes between two independent snapshots;
* they do not react to a gain change;
* after fixing bit 3 of register `0x0590` they fully match ours.

That is, at our gain DRC is idle, and our code would write exactly the
same values that are already in the tables.

### Incidentally: stock holds MINIMUM gain in this scene

Six measurements in a row on a working stock at night:

* `0x3154` (analogue gain index) = 0, that is, 1.0x
* `0x314c/0x314d` (digital) = 0x0040, that is, 1.0x
* `0x3804` (range) = 0x10
* exposure time `0x3048..0x304a` = 0x00000a

An exposure value of 10 in the remainder register means `intt = (2700 - 10) / 2 = 1345` —
practically the full frame, that is, the MAXIMUM. Stock sees the scene as dark and has already
turned the exposure time up to the limit, while keeping gain at the minimum.

### A worthless checking technique (the same one again)

An attempt to check the DRC reaction by writing `0x3154` on a live stock showed
nothing and could not have: writing the gain index without the range register
`0x3804` and without restarting the stream has no effect on the frame — this had already been
established earlier. `total_gain` did not change, and the controller rightly
stayed silent. For such a check the gain has to be changed the same way
stock itself changes it.

## A PICTURE OBTAINED: the cause was the module mask

Block `0x0500..0x057f` turned out to be the AWB (white balance) block: it is written by
`isp_core_set_awb_stat_cfg`, `isp_core_set_awb_adv_stat_cfg`,
`isp_core_set_awb_gain`, `isp_common_set_gain`, `isp_core_set_wb_init_cfg`.
Comparing the whole block with stock gave two differences, and both turned out to be
real errors.

### Error 1: the red and blue channels were swapped

`isp_core_set_wb_init_cfg` (0x354d1c) receives three coefficients (R, G, B) and
spreads them over FOUR positions by a Bayer pattern table, the index
of which it takes from bits 3..4 of register `0x28` (`ubfx lr, lr, #3, #2`). Green
is put in twice:

    0x570 = pos0 | pos1 << 16
    0x574 = pos2 | pos3 << 16

The pattern is the same for us and stock (`0x28 = 0x0008db94`, index 2), but the values
were mirrored:

| | pos0 | pos1 | pos2 | pos3 | meaning |
|---|---|---|---|---|---|
| stock | 0x35c | 0x200 | 0x200 | 0x2e4 | R=860 G=512 B=740 |
| we had | 0x2e4 | 0x200 | 0x200 | 0x35c | R=740 G=512 B=860 |

Green `0x200` = 512 = 1.0x in both — the reference channel. The cause: the register
table was taken from the `.rodata` of the image, where the coefficients are in their own order,
and the generator took them as is without applying the pattern layout. Fixed
by writing the stock values in `isp_core.c`.

Measurement: brightness 60.1 -> 55.9, but contrast did NOT grow (spread 7.8 -> 7.0).
The error is real, but it was not what held back the picture.

### Error 2 (the main one): the ARM_VI ioctl overwrites the module mask

After the AWB fix exactly ONE stable difference from stock remained in the whole snapshot
(the other fifteen are buffer addresses, that is, different memory
allocations):

    0x0030: stock 0x00fedf83, ours 0x009edf83

Bits 21 and 22 of the processing module mask differed. The constant
`IPB_MODULES_STOCK`, however, was ALREADY the stock one, and a check with `ispoke` on a
stopped ISP showed that the hardware retains these bits perfectly well.

Step-by-step printing found the culprit:

    mask written             0x00fedf83  (reads back correctly)
    after isp_set_vi_pol     0x00fedf83
    before alloc_bufs        0x00fedf83
    before isp_sensor_arm    0x00fedf83
    BEFORE pipeline start    0x0096df83  <- bits 19, 21, 22 cleared

**`ioctl ISP_IOC_ARM_VI` (`isp_sensor_arm`) overwrites register `0x30`
with its own value.** The mask was set in `isp_core_init`, that is, BEFORE it, and
was therefore lost.

The fix: the mask is set again immediately before the pipeline start,
after `ARM_VI`.

### Result

ISP statistics over 64 blocks, one and the same scene:

| state | mean | spread | std dev |
|---|---|---|---|
| R/B swapped, mask incomplete | 60.1 | 7.8 | 1.96 |
| R/B fixed, mask incomplete | 55.9 | 7.0 | 1.73 |
| **mask complete** | **166.6** | **214.1** | **55.52** |
| stock (for comparison) | 66.6 | 22.4 | 6.07 |

Contrast grew thirtyfold. A meaningful structure appeared across the blocks: on the left
285..249, on the right 71..84, with smooth transitions.

**The captured frame contains a clear image:** a lamp on the ceiling, screws around
its rim, a sticker with markings and the CE mark, packaging with readable Cyrillic lettering.
The sharpness is real.

What remains: the frame is heavily overexposed (Y averages 240 of 255), because
we have no auto exposure — the exposure time is at maximum with the light on.
And there is no chroma yet: U and V are exactly 128 without a single deviation.

## Chroma: the cause has NOT been found (section rewritten)

> **WITHDRAWN 2026-12-26.** The cause has been found: bit 0 of register `0x0e0c`. See "Washed-out frame and colour: black level, balance, DRC" at the end of the file.

The question of why U and V in the frame are exactly 128 **remains open**.

> **This section used to be called "nothing to fix, the scene is grey" and claimed
> that 128 is a correct measurement of a night scene with IR illumination. The conclusion
> is REFUTED: the user reported that the light in the room is on, and the picture
> is still black and white. A measurement with the light on confirmed it — the brightness in
> the frame is live (187..230, 42 levels), the chroma is still exactly 128 in
> all 522240 samples. The sections below about vomode and about the `w*h` offset remain
> valid, while the "decisive check" and the earlier conclusion do not.**

### The channel output mode cannot be changed, and does not need to be

Field `[0x12]` in the `vpu_get_chn_frame` response is NOT a pixel
format code but **vomode**, the output mode. The driver takes it not from us but from
its own channel table (`.data` of the isp module, `+0x134`, step of 13 words):

| channel | vomode | mask of allowed ones |
|---|---|---|
| 0 | 1 | 0x2 |
| 1 | 1 | 0x2 |
| 2 | 5 | 0x20 |

For channel 0 the mask `0x2` allows only bit 1, that is, vomode 1 —
the only possible one. According to `vpu_set_chn_size_and_vomode` (0x2167c), with
vomode 0 or 1 the layout is exactly NV12 (`[0x22c] = w*h`, `[0x230] = w*h/2`),
while vomode 5 gives `w*h*4`. That is, our channel is already in a mode with chroma.

"Planes 1" in the probe output is not a sign of missing colour: the driver
sets 1 for all modes except 5.

### A wrong move: looking for UV at offset w*h

An attempt to take chroma at `paddr + w*h` gave "30 levels instead of one"
and looked like success, but U and V matched to within a tenth
(197.5 both) — impossible for real colour. A direct check: the area at
`paddr + w*h` contains the range 0..252 with mean 80, U and V are indistinguishable
(0.06 in one of the slices), and when output as a picture it is a regular raster, not
an image.

**It was someone else's memory of the VMM heap lying right after the frame**, not part
of the frame and not anyone's "service data in the picture". The buffer is not contiguous, the offset
`w*h` does not lead to the chroma plane. The change has been reverted.

### What was checked with the light on

The hardware **writes Y and does not write UV**: the chroma buffer does not
change between snapshots on a live stream (same md5), the luma buffer does.

Matches stock bit for bit (snapshot with the pipeline STOPPED — on a live one
some registers are banked and the comparison lies, see below):

- the RGB→YUV matrix `0x0a64..0x0a70`, CCM `0x0a30..0x0a40`, saturation
  `0x0e00..0x0e0c`, white balance `0x0570`/`0x0574`, Bayer pattern
  `0x0028`;
- the whole output pipeline: UV address and stride, channel enable bits
  (`0x0030` bits 20/21/22), mode bits (`0x0030` bit 9, `0x00e8` bit 24),
  scaling `0xf14`/`0xf18`/`0xf1c` (zero in both, 1:1);
- the chroma offset `(w*h + 1023) & ~1023` from the channel CAPACITY, not from
  the frame size: `UV = Y + 0x384000` (2560×1440) in both.

Of the 70 stable differences from stock, all lie outside the chroma pipeline:
geometry, scaler coefficients, unused channels 1 and 2.

Writing the stock saturation value (`0x0e08 = 0x03ff0080`) on a live
stream is accepted by the hardware but does not affect chroma. The `ycmean_4` mode
via `/proc/driver/vpu` likewise: it is a STATISTICS block, not the source of UV.

### The retracted "decisive check"

Previously it stated here that stock has the same thing in its buffer. **The check is
worthless.** On a live stock (counters growing, 2183 → 2259 in 3 s) the buffers at
`0x1350` and `0x1354` do not change at all: the same md5 after 4 seconds,
hours later, and after a reboot. And this applies to BRIGHTNESS too —
`0xa0000000` is static and does not contain a picture (mean 54.6, 55% zeros).

Stock writes frames not to these addresses, and the comparison matched our live
memory against someone else's static one. So it is not even known whether stock forms
chroma: it is possible that 128 on both sides is normal for this mode.

### What remains unchecked

Find where stock actually puts the frame. Established along the way:
stock does not call `FH_VENC_Submit_ENC` at all; `FH_SYS_BindVpu2Enc` sends
`ioctl 0xc0104d00` to `/dev/media_process` with the structure
`{2, src, id_a, id_b}` — we do not make this binding, but
`media_object_bind` only does bookkeeping, it does not move data, and
`media_object_get_bind` is imported by neither `isp.ko` nor `enc.ko`.
**Wrong, see "H.264 stream" at the end of the file.**

## Auto exposure: the controller is written and works

### What was taken from stock

The per-frame loop (`isp_core_ae_awb_run`, 0x355d2c):

    ioctl -> stat_update -> isp_core_set_stat_ready -> ae_run -> Awb_Ctrl

Inside `ae_run` (0x35bdf0) the order is set by `updateAeStatus` (0x367b9c):

    target brightness  = [core+0x28] >> 4   (updateTarLuma, 0x35e784)
    current brightness = [core+0x24] >> 4   (updateCurrLuma, 0x35e7b0)
    error              = [0x28] - [0x24]    (updateErrLuma, 0x35e7dc)
    then exposure time, gains, EV

That is, stock runs a proportional controller on the difference between target and
measured brightness, and changes exposure time BEFORE gain.

In `ae_metering` (0x35c594) brightness is obtained as the ROOT of a weighted
sum shifted by 12 bits (`lsl #12` -> `ae_isqrt`, 0x35d308) — a gamma metering
that does not let one blown-out corner drag the whole exposure.

The rest of the stock AE (three metering modes, weight tables, synchronisation
queue, EV routes, histogram) was not reproduced: for a working
camera a controller on the same measurement that the hardware makes is enough.

### Trap: the statistics pointer often points to an EMPTY buffer

> **WITHDRAWN 2026-12-26.** The buffer is not empty: the grid lies at `+0x2030` from
> the pointer, and the search over the page was finding the tail of a neighbouring record. The statistics
> numbers below and the target 108 were obtained with this wrong measurement. See "Auto exposure: the full grid and 10 ms steps" at
> the end of the file.

Register `0x0524` walks around a ring of several buffers, and at the moment of reading
it often points to the one the hardware has only just started filling. Measured:
the pointer gave `0xa2580200`, while the ready data lay in page
`0xa258c000` at offset `0x2c8`.

So one cannot read by the pointer head-on — the first attempts gave "all 64
blocks are empty". Solution: map the whole page and look for the start of the record
by a distinguishing sign — the second word of each block is 480
(number of pixels in the block), four such blocks in a row mean the start.

### Result

`custom/app/src/plat/isp_ae.c`, probe option `--ae [target]`.

Run on the camera, target 108:

    start:   brightness  46, exposure    2, gain 64
    ...      brightness  93, exposure 1340, gain 64   <- exposure at the limit
    ...      brightness  96, exposure 1340, gain 66   <- gain kicked in
    result:  brightness 106 with target 108, gain 76/64, 53 interventions

The controller converges, holds the target and switches by itself from exposure time to gain
when exposure hits the limit — like stock.

### Open question: the frame does NOT follow the statistics

The statistics reached the target, but the output frame did not change:

| | statistics | frame |
|---|---|---|
| without AE | 166 | 240 |
| with AE | 104 | 240 |
| stock | 66.6 | 241.5 |

The sensor registers are applied correctly meanwhile (`0x3048 = 0x14`, that is
intt 1340; `0x3154 = 0x25`). The frame was read both from a snapshot and straight from memory at
`0x1350` — about 240 everywhere.

**The main thing: stock has exactly the same picture**, and its discrepancy is even larger
than ours. So the frame overexposure is not a consequence of our exposure but a property of
the pipeline beyond the point where statistics are measured. That is where to look.

## The pipeline after statistics: the frame DOES follow them but is compressed at the ceiling

### Layout of the statistics block (ispp_set_stat_addr, 0x11148)

The step of one record is `0x60c8` bytes, with several tables inside:

| offset | what |
|---|---|
| +0x0000 | `0x0524` points here; there is NO brightness grid here (corrected 2026-12-26) |
| +0x2000 | copy of registers `0x498..0x4c8` (12 words) |
| +0x2030 | `0x04ec` points here; brightness grid, 4 tables of 16x16 |
| +0x6030 | copy of registers from `0x1500`, 0x90 bytes |
| +0x60c0 | register `0x270` |
| +0x60c4 | register `0x274` (lower 24 bits) |

Our measurement is the grid at `+0x0000`, filled by ISPP. There is a second set of statistics too:
`ispf_get_stat` (0x1149c) reads ONE register `0x0c94` — a scalar
IPF statistic, not a block one.

### Link between statistics and frame: measured in one run

The earlier conclusion "the frame does not follow the statistics" was WRONG. It relied
on measurements made from outside, and those were no good for two reasons:
they were taken after the run had ended (the ISP is no longer configured — 378 differences
from stock instead of zero) and they stopped the sensor stream by writing `0x3000 = 1`,
after which the pipeline stalled completely (`get_chn_frame` returned errors in a row).

The correct measurement is from inside the probe, frame by frame, in one run
(the `--ae` option prints the statistics and frame brightness side by side):

| statistics | frame |
|---|---|
| 46 | 198 |
| 45 | 227 |
| 51 | 230 |
| 62 | 234 |
| 76 | 237 |
| 93 | 239 |
| 104 | 240 |

**The frame follows the statistics, but the relation is compressed at the ceiling**: in the range
45..104 the slope is only 0.22 units of frame per unit of statistics, whereas at
the very beginning there was a jump of 29 units. A saturating curve.

### The cause: YIE, register 0x0e00 is a MULTIPLIER

Verified by direct editing on a live pipeline with AE running:

| 0x0e00 | coefficient | frame | range |
|---|---|---|---|
| 0x40 | 1.000x | 239.5 | 33 (221..254) |
| 0x20 | 0.500x | 183.7 | 17 (174..191) |
| 0x10 | 0.250x | 155.8 | 9 (151..160) |

The earlier model `out = 128 + k * 113.7` was confirmed again to within
one unit (predictions 241.7 / 184.8 / 156.4).

That is, at `0x40` the output hits the ceiling of the scale, and the whole dynamic
range collapses into 33 units out of 255. Exposure has nothing to do with it:
the statistics may vary twofold, the output stays pinned anyway.

**And stock has exactly the same: `0x0e00 = 0x40`, frame 241.5.** That is, this
setting is the stock one, and in such a scene stock delivers an equally overexposed
frame. So either stock changes `0x0e00` at run time by another path (it is
written by `yc_ctrl_run` -> `yie_ctrl`, 0x364e3c, where bits 16..23 are a SIGNED
offset, zero for us and for stock), or the overexposure is a consequence of the scene itself
and the absence of an IR filter.

## Decisive measurement: stock compresses the frame THE SAME WAY, even more

The measurement was taken at one moment (statistics and frame one after the other, with one command), first
on our pipeline, then on the working stock, in one and the same scene:

| | statistics mean | block spread | frame mean | frame range | span |
|---|---|---|---|---|---|
| stock | 104.8 | 103 | 241.4 | 221..253 | **32** |
| us | 99.3 | 174 | 241.0 | 216..253 | **37** |

Compression input -> output: 3.2 times in stock, 4.7 for us. **Our output
range is even LARGER than stock** (37 against 32), and the input is twice as rich.

The stock frame, output as a picture, is just as washed out as ours.

### Histogram: there is no clipping

Our frame occupies 38 values out of 256, all in 216..253. At the ceiling
(>= 250) there are only 0.52% of pixels, in 254..255 exactly zero. That is, the signal is NOT
cut off at the top, it is compressed and shifted up as a whole.

### Register 0x0e00 is a multiplier, not the source of the compression

Verified by editing on a live pipeline with AE running:

| 0x0e00 | frame | range |
|---|---|---|
| 0x40 (stock) | 239.5 | 33 |
| 0x20 | 184.5 | 19 |
| 0x08 | 141.8 | 5 |
| 0x04 | 134.9 | 3 |

The range falls TOGETHER with brightness rather than growing. So `0x0e00` multiplies an already
compressed signal: by reducing it you simply squash the picture towards the pedestal 128 rather than
expanding it. At `0x20` the image is readable by eye (lamp, screws,
CE sticker, Cyrillic lettering on the packaging), but it lives in 19 levels out of 255.

The neighbouring `0x0e04` does not affect the frame at all (239.6 at any value).

### Conclusion

The overexposure and narrow dynamic range are NOT our defect. In this scene stock
delivers the same frame, with the same mean 241 and the same range 221..253.
By this measure our pipeline is no worse than stock, and by the input signal it is
richer.

The cause is probably in the scene: there is no IR filter, the lens looks almost point-blank
at a bright ceiling lamp. But the conclusion "stock is the same" itself relies on
the buffer at `0x1350`, which, as it turned out later, is static in stock and is not a live
frame — so this measurement has to be revisited.

---

## Banked ISP registers: how to compare snapshots without being fooled

It cost a whole day of false conclusions, so it is set out separately.

**Some ISP registers are banked (shadowed).** With a live pipeline the hardware
switches banks, and a single read catches now one value, now another.
This is how the block `0x0690..0x06b4` (gamma curve) looked "filled in stock, zero
for us, and a direct write is not accepted": you write `0x03fe037b`, read
at once — zero, a second later — the correct value, four later — zero
again. Twenty quick reads in a row: we get 14 zeros and 6 correct values, **stock
gets 15 and 5 — the same thing**.

Also checked that nobody writes into this block: in the stock application all
hits of `add/str` at offset `0x690` are unrelated code (the allocator
`_record_recalloc`, `sip_request_rx`, `tuya_p2p_rtc_recv_frame`), and in
`isp.ko` there are no writes to the whole block `0x690..0x6b4` at all.

### How to take a snapshot that can be trusted

1. Start the pipeline **in the usual order**, so that the tables are applied.
2. Clear bit 0 in `0x0100` (pkg ctrl, `0x05` → `0x04`).
3. Wait a couple of seconds.

After this 12 reads in a row give the same result, and between two snapshots
2 registers float (`0x0030` and `0x1420`) instead of hundreds.

With `--no-start` you **must not** do this: the pipeline is not started, the tables are not
loaded, the snapshot comes out almost empty — 363 "differences", ours being all
zeros. One whole attempt was lost on this.

The same goes for stock: it does not stop by itself, but bit 0 in `0x0100`
is cleared from outside, and reads become stable.

### Separate what is measured from what is configured

Take **two** snapshots on each side and compare only the registers
that are stable in both. Otherwise hardware counters and measurements end up among the
"configuration differences". On a live pipeline there were 110 differences, on a
stopped one 97, of which 70 are real configuration ones.

---

## Output pipeline: who writes the second plane

Worked out in `isp.ko`, register block `0x1340`:

| function | what it does |
|---|---|
| `vpu_set_chn_addr` (0x145e4) | addresses: channel 0 → `+0x10` = `0x1350` (Y), `+0x14` = `0x1354` (UV); channel 1 → `0x135c`/`0x1360`; channel 2 → `+0x28` = `0x1368`, **one address, no chroma** |
| `vpu_set_chn_stride` (0x144b0) | line stride `0x1358`/`0x1364`/`0x136c` |
| `vpu_chn_enable` (0x13d20) | enabling in `0x0030`: bit 20 channel 0, bit 21 channel 1, bit 22 channel 2 |
| `vpu_set_chn_mode` (0x14544) | channel 0 mode: `0x0030` bit 9 and `0x00e8` bit 24 |
| `vpu_set_scale` (0x143ec) | channel 0 scaling: `0xf14` luma, `0xf18` and `0xf1c` are the two chroma ones, one value is written to them |
| `vpu_calc_output_csize` (0xd68c) | chroma plane size: `w*h/2` if vomode ≤ 1, otherwise 0 |
| `vpu_calc_cdata_offset` (0xd72c) | chroma offset `(w*h + 1023) & ~1023`, computed from `[channel+0x1e0]`/`[+0x1e4]`, that is, from the channel **capacity** |

All of the above matches stock in our case. The output pipeline is configured correctly,
it expects chroma — and there is none all the same.

### There is nothing to substitute the channel format with

The driver names its capabilities itself. `echo vofmt_0_0_0 > /proc/driver/vpu`:

```
[VPU]vpu_chn_set_vo_cap(449): [chan]Invalid format capability![User-0x0 vs IP-0x2 --> 0x0]
```

The capability mask of channel 0 is `0x2`, the only permitted format by
default is 1. `vofmt_0_2_1` is accepted, `vofmt_0_2_0` is rejected. According to
`vpu_chn_set_vo_cap` (0xcfec): the user mask is ANDed with the
hardware one `[table+0x28]`, then `1 << deffmt` is checked within the
result.

**The user can only clear bits, not add them.** The channel table
lies in the module's `.data` (`.LANCHOR2` at 0x124, step 52 bytes = 13 words,
mask in word 10):

| channel | default vomode (word 8) | mask (word 10) |
|---|---|---|
| 0 | 1 | `0x2` |
| 1 | 1 | `0x2` |
| 2 | 5 | `0x20` |

Checked on a live camera — all three attempts rejected:

```
echo vofmt_0_32_5 -> Invalid format capability![User-0x20 vs IP-0x2 --> 0x0]
echo vofmt_0_2_5  -> Invalid channel default format![User-0x5 vs Cap-0x2]
```

The only caller of `vpu_chn_set_vo_cap` is `vpu_parse_cmdline`, that is,
the `vofmt` command itself. There is no path in the driver that would widen the channel 0 mask.

### There is no colour on any channel, and none in stock either

Channel 2 (`RGB888`, 512x288, buffer `0x120000`, line stride 2048, R, G, B, 0; BGRA was wrongly stated here before) gives
a real picture — objects, lettering on a label. But **there is no colour in it**:
the saturation `max(B,G,R) - min(B,G,R)` does not exceed 2 in any of the 147456
points. Stock on the same channel is exactly the same: saturation maximum 2,
mean brightness 241.7 against our 238.6.

That is, `RGB888` here is a grey image in a colour wrapper, not colour.
The driver names the width limit of channel 2 itself: `cap_2_1920_1088` ->
`max_picw:1920,need:[0~512]`; a height up to 1088 is accepted.

Be careful with the "is there colour" check: B, G and R must be compared within one
point, taking the line stride into account. Sampling "every Nth byte of the plane" with a stride of
2048 matches different points and shows "there is colour" where there is none —
I made this mistake once.

### The sensor is COLOUR, it is we who lose the colour

The decisive measurement is the `CMEAN` buffer (chroma statistics), addresses in
`/proc/driver/vpu` next to `YMEAN`. It is filled by the ISP hardware itself, before
the output channel and before the YUV->RGB conversion, so it depends neither on
the channel mode nor on how we read the frame.

| firmware | YMEAN | CMEAN (0x4000 bytes) |
|---|---|---|
| stock `ipcam` | 89 distinct values | dozens of distinct ones, the whole range 0..255 |
| our implementation | 30 distinct, 128..248 | **exactly 128 in all 16384 bytes** |

The hardware is the same, the sensor is the same, the only difference is the ISP configuration.
So the sensor array does have a CFA, and it is we who zero the chroma.

Checked over time: six `CMEAN` snapshots in six seconds with our
implementation — 128 in all six, not a single deviation.

**An indirect sign of the same.** In a channel 2 (RGB888) frame the ratio of
channels is rigid: `R = G+2`, `B = G+1`, zero exceptions out of 147456 points.
This is the arithmetic signature of YUV->RGB with U=V=128, that is, channel 2
receives a picture with chroma already zeroed.

### Where colour is NOT lost: the whole colour part of the ISP matches stock

Comparison of full `ispdump --all` snapshots (3216 registers), stock and our
implementation, both with AE converged. 221 differences; after filtering out
noisy registers (two snapshots taken in a row, 178 registers change by
themselves) 44 stable ones remained. Of these, by meaning:

| group | registers | what it is |
|---|---|---|
| buffer addresses | 0x00f8, 0x02a0..0x0418, 0x0644, 0x0654, 0x0aa4, 0x1458..0x1470 | stock has its own, not the cause |
| geometry | 0x0f08, 0x0f10, 0x1204, 0x1228..0x124c, 0x127c, 0x12e0, 0x12e8, 0x1358 | 2560x1440 against 1920x1080, our deliberate setting |
| statistics | 0x12b4..0x12d8 | filled by the hardware; our zeros are a consequence |
| interrupt flags | 0x0010, 0x0014, 0x0018, 0x005c, 0x0064 | stock has accumulated ones |

And here is what matches stock **byte for byte**:

- saturation and colour processing `0x0e00..0x0e1c`;
- the whole demosaic/CFA block `0x0a00..0x0abc` (the only difference,
  0x0aa4, is a buffer address);
- Bayer pattern `0x0028` = `0x0008db94` (**wrong**, see "Bayer
  pattern" at the end of the file);
- input registers `0x0000..0x006c`, apart from the interrupt flags.

Conclusion (**withdrawn 2026-12-26**, see end of file: it is bit 0 of `0x0e0c`):
chroma is zeroed NOT by the colour setup in the ISP. The setup is correct.
We should look at what comes into the ISP, or at the pipeline start order.

### Why stock does not get out to the Tuya cloud

Checked step by step, with a fully booted stock (the `debug` flag removed).

**The network is fine and has nothing to do with it:**

| check | result |
|---|---|
| eth0 | address via DHCP, default route present |
| ping to gateway | 0% loss, 0.6 ms |
| ping 8.8.8.8 | 0% loss, 22 ms |
| DNS | `nameserver 192.168.0.1` in resolv.conf |

**`ipcam` is alive and well:** PID 530, 21 threads, the main one in `futex_wait_queue_me`
(ordinary waiting), the log `/tmp/ipcam.log` reaches the line `main, 1254`
without a single error — that is, the startup ran completely and the application went into
its working loop. Version V1.17.74 build 20260316.

**But it does not go outside at all:** not a single outgoing TCP (in `/proc/net/tcp`
only my SSH and the listening :22), not a single DNS query, one UDP socket on
port 51281. That is, it is not "could not get through" but "does not even try".

**The cause: the camera is not activated.** `/tmp/etc/config/cloud.bind` exists,
but has SIZE 0 (dated 16.12.2026). The image contains the whole activation path:
`tuya_devos_activate_init/start/stop`, `tuya_iot_dev_activated`,
`hsns_activate_device` and the string `/tmp/etc/config/cloud.bind` — the application
reads this file and, if it is empty, considers itself unbound, so it waits for
pairing instead of connecting.

The credentials are in place (`tuya_user.db` 37416 B, `tuya_enckey.db`),
and so are the settings (`tuya.cfg/` — dozens of parameters dated 20.12.2026).

**Incidentally: Wi-Fi is not up.** The `wlan0`/`p2p0` interfaces exist, but
`wpa_supplicant` is not running — the camera lives on Ethernet only. For Tuya this
is significant: pairing on such cameras usually goes over Wi-Fi.

**Incidentally: the clock.** `ipcam` started when the time was 2000-01-01 (the RTC on the
board does not work, see [[st426-no-rtc]]), and only then did our `timesync.sh`
set the correct one. A wrong clock at startup breaks TLS certificate verification —
one more obstacle to the cloud, even if the binding were there.

### Full stock startup: found the `debug` flag that was cutting `run.sh` short

**Stock on this camera was not starting normally at all.** In the config partition there was
a `debug` file, and line 89 of `/usr/app/run.sh` does:

```
if [ -f ${configdir}/debug ] ; then
	exit
fi
```

That is, the normal path was cut off BEFORE `ipcam`. This is our own rollback
mechanism (the `${configdir}/init` hook is called a line earlier and therefore survives).

It also turned out that all the earlier manual starts were done WRONG: normally
`cd /tmp/ && /tmp/ipcam` is done, while I was starting from `/usr/app`, and without
`./load_driver.sh` at that. The sign of an incomplete start is `[HW: not start]` in
`/proc/driver/enc`.

**Checked with a full boot** (flag removed, camera rebooted,
`ipcam` came up normally, SSH survived — the hook worked):

| | result |
|---|---|
| channel 0 (2560x1152 + UV) | U=V=128, not a single exception |
| channel 2 (RGB888) | saturation 2.00, `R=G+2, B=G+1` |
| CMEAN | 65 distinct values |

The frame is still grey. So the way of starting was NOT the issue.

**CORRECTION to the previous entry about "65 distinct values".** The measure was
worthless. By weight: of 16384 CMEAN bytes **16081 equal 128 (98%)**, and
the "rich spread" is 303 bytes, of which 185 are zeros and 24 ones. In stock
the chroma statistics in this scene are practically neutral, not saturated.
What should be compared is the share of non-neutral bytes, not the number of distinct values.

**What this means.** The scene right now: the lens is almost covered by an object right up against it,
brightness 232 at AE gain 374. A white overexposed surface is not supposed
to have any chroma anyway. So the "no colour" measurement RIGHT NOW proves
nothing about the pipeline — neither for stock nor for us.

For the comparison to mean anything, a scene with real colour in the frame is needed:
lens uncovered, a coloured object in the field of view, no overexposure.

### Daytime measurement: there is no colour in STOCK's frame either

The long-awaited telling measurement, both firmwares one after the other, one scene,
minutes apart (25.12.2026, daytime).

| | CMEAN (statistics) | channel 2 frame (RGB888) | channel 0 frame (2560x1440) |
|---|---|---|---|
| stock | **65 distinct values** | saturation 2.00 | **U=V=128 in all 737280 bytes** |
| ours | 1 (only 128) | saturation 2.00 | U=V=128 |

Two conclusions, and they point in different directions.

**1. The sensor is COLOUR — confirmed cleanly.** 65 distinct values against
one, with the same scene and the same hardware. This is the very measurement that was
missing: earlier stock was measured in daytime and we at night, and the spread could be
put down to lighting. Now it cannot.

**2. But colour does not reach the frame IN STOCK either.** Its main channel 0
(2560x1440, SCAN mode) contains 737280 bytes of chroma, and ALL of them are exactly
128. Channel 2 (RGB888) in stock gives the same signature as ours:
saturation exactly 2.00, ratio `R=G+2, B=G+1`.

That is, "stock shows a colour picture and we do not" is wrong. Neither
shows one. The difference is only in the STATISTICS: the hardware computes chroma for AWB
(in stock), but it gets into the output frame for neither.

**What this changes.** There is no longer any need to look for "what we have not enabled to make the frame
colour": there is no sample of a colour frame on this camera at all. The question
has narrowed to the real one: why in stock the hardware fills CMEAN and for us it does not.
This is needed for AWB to work, but will not by itself give a colour picture.

Incidentally, about the scene: the lens is now almost covered (an object right up against it in the frame),
brightness 238 at AE gain 374 — channel 2 does not inherit the channel 0
exposure, this has already been recorded.

### Where `awb_getStatistics` reads the statistics from

The path has been traced down to the hardware:

```
awb_getStatistics (0x35bd78)
  getStatType -> 0: getGlStat + getGlYStat   (global)
                 1: getAwbStat + getAwbYStat (AWB)
getAwbStat (0x35bc54) -> stat_get_awbadv_statitics (0x358794)
```

`stat_get_awbadv_statitics` reads NOT a separate AWB buffer but ISP registers:
it takes a global pointer, in which `[+0x378]` is the base of the mapped registers
(the same chain as in `isp_core_set_awb_gain`), and reads from there
`0x0500`, `0x0508`, `0x0230`, `0x0234`. The constant `0x60c8`, which the function
loads first, is the step of the statistics block, the same as in `[0x524] = pbase +
idx*0x60c8`.

**Statistics window setup** — `isp_core_set_awb_adv_stat_cfg` (0x360114):
`0x0500` is read-modify-written (a 3-bit field, `bic 0x7000`), while `0x0504`,
`0x0508`, `0x050c` receive packed pairs of 16-bit fields from the settings
structure.

**Comparison of block `0x0500..0x055c`, stock against us: one difference**, and that is
`0x0524` — the physical address of the buffer (`0xa2f20200` against `0xa2580200`),
an honest consequence of different memory pools. Everything else matches, including
`0x0508` = `0x7820783b` and `0x050c` = `0x00100fff`.

**Our statistics buffer is being filled.** At the pointer from `0x0524` (the address
has to be page-aligned, `memdump` on an unaligned one silently does not create
the file) 7633 words of 8192 are non-zero, that is, 93%. Layout of 4 words per
block, 64 blocks:

```
a=138 b= 92 sum=57910 count=480   mean=120.6
a=146 b=101 sum=61775 count=480   mean=128.7
a=186 b= 62 sum=61162 count=480   mean=127.4
```

In 42 blocks of 54 filled ones `b <= mean <= a` holds, that is,
`a`/`b` are the maximum and minimum over the block, not colour difference accumulators
(the field order differs from what was recorded earlier: the count comes fourth).
The other 12 are most likely blocks from another frame, the buffer rotates.

**Conclusion: our AWB statistics are live and are read from the same place as in stock.**
One more path ruled out. There is no chroma in this buffer at all — it is luma,
and `CMEAN` (a separate buffer, address from `/proc/driver/vpu`) is not connected to it.

### What stock puts into the WB block: exactly the same as we do

The stock symbol table is not empty (the image is not stripped): 70 functions with `awb` in
the name. The whole path has been worked out.

**There are two pairs of WB registers, not one.** `isp_core_set_awb_gain` (0x35474c)
writes `0x0230`/`0x0234` AND `0x0570`/`0x0574`. We write only the second pair
(`isp_core.c`, `REG_WB_GAIN_LO`/`HI`), the first is absent from our code entirely.
Checked by snapshots: `0x0230`/`0x0234` in stock hold the neutral `0x02000200` at ALL points
of the startup (0x200 = 512 = gain 1.0), and we have the same
there. The pair exists, but stock does not touch it — there is no difference.

**The per-frame AWB loop.** `Awb_Ctrl` (0x358c34) calls `awb_run` (0x358cb0) and
passes on to `hlr_ctrl` — a chain of per-frame controllers. `awb_run` itself
can be read in full:

```
getAwbEn            <- gate: 0 -> exit with -202, doing nothing
  [indirect call through a table]
getAwbMcEn          <- manual mode?
awb_getStatistics -> getCandidateCT -> getSceneProbability
  -> calcTargetGain -> setCompGain -> getOpStatus
  -> calcSettingGain -> setWBGain -> UpdateWPPos
  -> updateAwbCore -> updateAwbStatus -> awblog_print
```

`setWBGain` (0x367378) takes three 16-bit gains, shifts each right by
3 and calls a handler indirectly (`blx r3`) — which turns out to be
`isp_core_set_awb_gain`.

`getAwbEn` (0x35af14) reads bit 0 of byte `0x198` of the settings structure, that
is, the AWB enable flag lives in the application config, not in an ISP register.

**The main observation.** `0x0570`/`0x0574` in stock receive
`0x0200035c`/`0x02e40200` ONCE, in the startup burst between t03 and t04, and over
the next 25 seconds do not change a single time. These are exactly the values that we
hard-code in `isp_core.c:544-545`.

So AWB in stock **does not adjust the gains frame by frame** — at any
rate in this scene. Our "initialisation table instead of measuring the scene"
gives the same result as the working stock AWB.

Incidentally: `isp_core_ae_awb_run` (0x355d2c) and its wrapper
`API_ISP_AE_AWB_Run` (0x344af8) are NEVER called in the image — the per-frame
path goes through `Awb_Ctrl` and a handler table, not through this API.

**Conclusion: the WB block is ruled out.** The values, both register pairs, and the behaviour
over time all match stock in our case.

### `STAT AWB0`/`STAT AWB1` are module flags, not statistics addresses

I was looking for where the AWB statistics lie. The answer: nowhere — I took for a pointer to
data something that is not data.

Both strings lie in `.rodata.str1.4` (`STAT AWB0:` at `+0x08d8`,
`STAT AWB1:` at `+0x08e4`), and no relocation points to them. In the
section they stand in a row of ISP module names — `DPC`, `GB`, `LSC`, `GAIN`,
`NR3D`, `NR2D`, `WB`, `DRC`, `CFA`, `HLR`, `RGBB`, `CGAMMA`, `YGAMMA`,
`YNR`, `CNR`, `APC`, `PURPLE`, `CHROMA`, `YIE`, `CIE`, `STAT MD`,
`STAT GLB`, `SHARP STAT` — right before `ISP FUNC TRACE:` and the format
`\t%-20s \t%s\n`. These are labels for the `mod` command, which prints which
modules are enabled.

**The `mod` command itself is useful, though.** The report is read from `/proc/driver/isp`
(NOT from `dmesg`) after `echo mod > /proc/driver/isp`:

```
MODULES:
	CLP(OBR): ON   CLP(DC): ON   VI2YCLP(OBR)/(DC)   Hmir: OFF
	DPC GB LSC GAIN NR3D NR2D WB DRC CFA HLR RGBB CGAMMA YGAMMA
	YNR CNR APC PURPLE CHROMA YIE CIE
	STAT MD, STAT GLB, SHARP STAT, STAT AWB0, STAT AWB1
Status:
	ISP FUNC TRACE, AUTO RESET, NR3D SEL, AE LOG
```

**Comparison of module states, stock against us.** While streaming, exactly the same
four are off in both: `VI2YCLP(OBR)`, `VI2YCLP(DC)`,
`LSC`, `STAT AWB1` (when idle all four are ON). A full `diff` of the reports gives
**a single difference — `ISP FUNC TRACE`**, and only because I
enabled it myself while analysing the trace.

That is, the whole colour pipeline is enabled identically: `WB`, `CFA`, `CHROMA`,
`CNR`, `CIE`, `RGBB`, `CGAMMA`, both AWB statistics. One more way of
comparing is exhausted, again without differences.

Incidentally: `STAT AWB1` is off in stock too, even though its chroma is
live — so this block is not needed for colour, and there is no point enabling it.

### Tracing through `isp.ko`: how to enable it and what it gives

The driver trace lives NOT in `dmesg` but in `/proc/driver/trace`, and the buffer has to be
created in advance. The order (all of it BEFORE starting stock, the help explicitly requires
«before system init»):

```
echo create_0_2097152    > /proc/driver/trace   # base=0 -> memory from the kernel
echo zonelog_0xffffffff  > /proc/driver/trace   # all zones
echo autoclear_0         > /proc/driver/trace   # do not clear after reading
echo trace_on            > /proc/driver/isp
echo awblog_1            > /proc/driver/isp
```

Node commands (from their own `help`): `/proc/driver/isp` has `info`, `addr`,
`mod`, `trace_[on/off]`, `rst`, `autoreset_[on/off]`, `nr3d_[on/off]`,
`colorbar_[fps]`, `breakpoint_[event]`, `aelog_[9-bit mask]`,
`awblog_[0/1]`; `/proc/driver/trace` has `modall_[lev]_[mlev]`,
`zonelog_[mask]`, `zonelev_`, `errno_`, `create_[base]_[size]`, `destroy`,
`color_`, `autoclear_`, `limitdisp_`, `timing_`.

**What was obtained.** The stock trace from the very start reproduces the already known
sequence (double VPU start, JPEG via cmdline, opening of
`media_process`/`hhe`/`jpeg`/`bgm`, three resets) and at `reset_done`
ENDS: over 35 s of streaming not a single new line, even with
`modall_9_9` and `zonelev_9_9`. That is, during operation the driver prints
nothing, and `aelog`/`awblog` are silent IN BOTH — in stock and in ours.

That is an answer in itself: **AE and AWB do not run in the driver.** The controller
lives in the application (in stock in `ipcam`, in ours in our own `isp_ae.c`), and
the driver only hands out statistics.

**Where the AE/AWB statistics lie.** `media_get_aestat` (isp.ko 0x0) copies
9 words from the object from offset `0x244`..`0x268`. This block is filled by:

| function | offsets |
|---|---|
| `vpu_open_ycmean`, `vpu_close_ycmean` | 0x248 |
| `vpu_set_ycmean_mode` | 0x24c |
| `vpu_set_vi_attr` | 0x248, 0x24c |
| `vpu_set_chn_attr` | 0x24c, 0x250 |
| `vpu_get_ycmean_frame`, `vpu_hook_interrupt` | 0x244 |

In the driver `.rodata` there are the strings `STAT AWB0:` and `STAT AWB1:` — the AWB
statistics exist separately from CMEAN.

**What tracing did NOT give.** It does not show ISP register writes (the
application does them bypassing the driver), and the cause of the colour loss is not in it.
The earlier analysis of `ycmean` is confirmed: it is a STATISTICS block, mode 4
(`ycmean_4`) does not affect the frame chroma, and stock does not call
`FH_VPSS_SetYCmeanMode` a single time.

### Snapshots at startup points: the order is reconstructed, the method is safe

Instead of continuous polling — single `ispdump --all` passes at points of the
stock startup (a script brings stock up and takes snapshots at 1,2,3,4,5,6,8,10,
15,25 s, plus a "before start" point). The camera took it completely: a short
pass on top of a live stock is safe, unlike polling.

**The order of configuration in stock.**

| transition | registers changed |
|---|---|
| before start -> 1 s | 0 |
| 1 -> 2 -> 3 s | 0 |
| **3 -> 4 s** | **498** |
| 4 -> 5 -> 6 -> 8 s | 45, 44, 40 |
| 8 -> 10 -> 15 s | 180, 174 |
| 15 -> 25 s | 40 |

That is, for the first three seconds stock does not touch the ISP at all, then puts in the whole
configuration in ONE burst of 498 registers, and after that only live
corrections (AE/AWB) and counters follow. The burst by blocks: 0x00xx 23, 0x02xx 44,
0x05xx 43, 0x06xx 46, 0x07xx 64, 0x08xx 37, 0x0axx 25, 0x0bxx 63,
0x0cxx 26, 0x0exx 14, 0x0fxx 24, 0x12xx 40, 0x14xx 17.

**Comparison with our startup: 492 against 498.** Writes that we do and
stock does not: ZERO. Writes that stock does and we do not: six —
`0x12b4`, `0x12b8`, `0x12c4`, `0x12c8`, `0x12d4`, `0x12d8`. All six
were followed across all points and jump continuously (at t05 some fall back
to 0), that is, they are statistics accumulators filled by the hardware. The earlier
assessment "a consequence, not a cause" was confirmed.

### `0x0f2c..0x0f38` — scaling step, correct in our case

Among 79 differences of VALUES (where both write) almost all are
accumulators (`0x1258..0x1274`, `0x12a4..0x12ac`, `0x14xx`). Four registers
stable at all seven points stood out:

| register | stock | ours |
|---|---|---|
| 0x0f2c, 0x0f30 | 0x000c0000 | 0x00100000 |
| 0x0f34, 0x0f38 | 0x000c0000 | 0x000fe1e2 |

This is `vpu_set_scale_step` (isp.ko 0x14240) — the scaling step, chosen
by channel: channel 0 -> `0x0f2c`, channel 1 -> `0x0f64`, channel 2 -> `0x0f9c`,
four writes each (two X, two Y) from `r6`/`r5`, computed by
`__aeabi_uidiv` division and packed with `bfi` into 26 bits.

The arithmetic adds up exactly, the fractional part is 20 bits:

- stock: 1920->2560 gives 0.75 -> `0x000c0000`; 1080->1440 likewise;
- ours: 1920->1920 gives 1.0 -> `0x00100000`; 1080->1088 -> `0x000fe1e2`.

**So both values are correct**, and the difference is an honest consequence of different
geometry (stock upscales to 2560x1440, we run 1920x1088). Not a defect and has
nothing to do with the loss of chroma.

**Summary on the startup order.** The burst of 498 writes is reproduced by us in 492,
the missing six are hardware statistics, the value differences are geometry and
accumulators. The write order is NOT the cause of the loss of chroma.

### Trace of ISP register writes: the `isptrace` tool

State comparison is exhausted (see below), the order of writes is needed, not a snapshot.

**ioctl interception does not work here in principle.** Stock writes ISP registers
by ordinary stores into `mmap(/dev/mem)`, without a system call for each
write — there is nothing to trap. (It also turned out that `ipcam`, contrary to the earlier
entry, is NOT static but dynamic against uClibc, so `LD_PRELOAD` does work on
it; this does not help with registers anyway.)

**Method.** Map the same physical area in a second process and poll it
frequently, recording every change with a timestamp. This reconstructs the
sequence: what comes after what and how many milliseconds from the start.

What the method honestly does NOT see:

- writes of the same value (the register did not change — no event);
- two writes to one register between neighbouring polls (the last one is seen);
- the exact moment: the resolution equals the polling period.

It is good for answering "in what order is it configured" and "what has been written that
we do not have". Unsuitable for counting the number of writes.

**DANGER, verified at the cost of a power cycle.** The first version polled
3216 registers in a loop without a pause and hung the camera hard after ~70 s
of work on top of stock: SSH is silent, `ping` gets through partially and with
corrupted packets (the network stack is alive, the system is not). Polling competes for the bus with
the live ISP pipeline. Only a power cycle cures it.

A pause was added (the polling period is the third argument, 2000 us by default)
and a filter for two free-running hardware counters (`0x0114`, `0x1420`): they
change on every poll and drown the trace — 14954 changes in 20 s at
idle, and all of them these two. With the filter there are exactly zero events at idle.

```
isptrace <seconds> [file] [period_us] [--all-regs]
```

**And this still did not help.** With a 2 ms pause and the filter the camera holds up
confidently at idle (20 s, 7477 polls), but on top of a LIVE stock it hangs with the
same symptom. So the issue is not the polling frequency but the second mapping of
`0xe8400000` itself simultaneously with a working pipeline: at idle there is no rival for
the bus, under stock there is. Two power cycles in a row.

**The rule that follows from this.** Reading ISP registers from a second process
is safe only when the pipeline is stopped. `ispdump` on top of stock works
because it is one short pass; continuous polling does not, at any
pause tried.

Where to go instead of continuous polling:

- tracing on the kernel side (the flag in `isp.ko`, which already writes to
  `/proc/driver`), not from a user process;
- or `ispdump` snapshots at several points of the stock startup rather than a stream of
  changes: it will show the order in large steps and will not bring the camera down.

### Stock startup order: what has been checked and ruled out

The analysis started from the question "at what moment does chroma come alive in stock".

**CMEAN in stock is alive from the first measurement.** I captured it every 2 s from the moment
of start: at the 4th second there are already 73 distinct values, after that 69..73 all the time.
There is no dead phase at all. So chroma is not enabled by a late step of
the startup — it lives as soon as the stream is running.

**Stock writes nothing into the ISP during streaming.** Two `ispdump --all` snapshots
4 s apart: 0 registers changed. This agrees with the earlier
entry "822 frames without a single write". Chroma is not maintained by
a continuous controller, so the whole difference is in the state before the frames.

**Sensor registers: 4 differences out of 2304.** I took the full map
(0x3000..0x38ff, 9 pages of 256) from stock and from ours, both on a live stream:

| register | stock | ours | what it is |
|---|---|---|---|
| 0x3048 | 0x0a | 0x14 | exposure time, set by AE |
| 0x3154 | 0x00 | 0x3c | analogue gain index, set by AE |
| 0x321c | 0x1e | 0x2e | accompanies gain |
| 0x3028 | 0x03 | 0x00 | absent from our table |

The first three are the expected work of AE. `0x3028` was checked by a direct experiment on a
live stream: wrote 3, read back 3, the pipeline did not fall over, CMEAN
remained a single value. **Not the cause**, the value was returned to 0.

**The driver report matches structurally.** A `diff` of the `/proc/driver/vpu` reports
of stock and ours (with numbers anonymised) differs only in the number of
DATA buffers. These match: `Ycmean Enable[1]`, `PKG[0]:0x0 SIZE:0x0` (empty in
both, not a sign of a fault), channel modes — channel 2 `RGB888`
512x288 in both, channels 0 and 1 `SCAN`.

**The reset happens once and before the frames.** `RESET_BY_ISP_DRV` = 1 for us
against 0 in stock, and there was a theory that the reset wipes the chroma: `vpu_hw_reset`
restores ~364 registers from a shadow copy, and an incomplete copy would explain
the loss. Refuted: the counter is already 1 at the 14th second and does not grow
after that, while CMEAN is dead from the very first measurable moment. There was nothing to wipe.

**Summary of the comparison.** Everything that can be compared matches: 3216 ISP registers
(the whole colour part byte for byte), 2304 sensor registers (apart from exposure),
the driver report, channel modes. Only the result differs. So the issue is not
the value of the registers but something not visible in a comparison of states:
the order of writes, the moment of a write relative to the start, or a step that is
not in our tables at all.

### Retracted conclusion: "the sensor has no colour filters"

The opposite conclusion used to stand here, drawn on worthless grounds.
The experiment was this: skew the gains of the four Bayer positions
(`0x0570`/`0x0574`) and look at a channel 2 frame.

| position gains | B | G | R | saturation |
|---|---|---|---|---|
| normal (860/512/512/740) | 239.4 | 238.4 | 240.4 | 2.00 |
| B x4.0, R x0.25 (16x spread) | 227.7 | 226.7 | 228.7 | 2.00 |
| pos0 = 0xfff, other three = 0 | 142.0 | 141.0 | 143.0 | 2.00 |

I took saturation 2.00 in all three cases as the absence of a CFA. In
fact this experiment measured not the CFA but that very signature of YUV->RGB with
fixed chroma: with U=V=128 the saturation equals 2 regardless of
what happens to the Bayer gains. On top of that all the runs went
without `--ae` (`use_ae` is 0 by default), on an overexposed frame with brightness
217..254, where the channels are saturated and colour would be lost with a colour sensor too.

Two lessons for the future:

- Measure colour only where the hardware computes it (`CMEAN`), not where
  it has already gone through conversion.
- Check the exposure before any colour measurement. Channel 2 does not inherit
  the channel 0 exposure: with AE converged (brightness 108 on channel 0) the
  channel 2 frame was still 239.

Be careful with sampling too: B, G and R must be compared within one point,
taking the line stride into account. Sampling "every Nth byte of the plane" with a stride of 2048
matches different points and shows "there is colour" where there is none.

**Which of the "colour" signs means what.** `BayerType 0` (= `BAYER_RGGB`)
in all four stock modes and the BGGR pattern in `0x28` are real
signs of a colour sensor. But the unequal AWB coefficients
(`isp_core.c`, `REG_WB_GAIN_LO`/`HI`) we write OURSELVES, as a copy from stock: this is
an initialisation table, not a measurement of the scene, and it is not proof
either one way or the other.

---

## Comparing the ioctl sequence with stock

Tracing our own side: `VPSS_TRACE=1` prints every call in
`vpss_ioctl`, `probe_run.sh` passes the variable through.

Our initialisation order:

```
query_sys_mem, sys_init_mem, query_use_cache,
(query_chn_mem, chn_init_mem) x3,
set_vi_attr, enable, set_ldc_cfg, set_chn_attr, open_chn,
set_vo_mode, set_frm_ctrl, get_frm_ctrl,
get_vi_attr, open_ycmean, get_vi_attr,
then (get_chn_frame, unlock_frame) in a loop
```

We have 17 distinct commands, stock has 42. **But "present in the API" ≠ "called".**
The `bl` instructions were counted for each of the 27 missing ones:

| command | calls in stock |
|---|---|
| `FH_VPSS_SetYCmeanMode` | 0 |
| `FH_VPSS_SetRGBPreAttr` | 0 |
| `FH_VPSS_SetDefaultScalerSize` | 0 |
| `FH_VPSS_SetScalerCoeff` | only through the `SET_API` table |
| `FH_VPSS_GetYCmean` | 4 — but this is reading statistics |

The rest: `GraphV2` graphs, frame buffer registration, rotation,
`SendUserPic` and getters.

### Binding the VPU to the encoder is the only substantial difference

`FH_SYS_BindVpu2Enc` (0x3335b8) sends `ioctl 0xc0104d00` to
`/dev/media_process` with the structure `{2, src, id_a, id_b}`. We do not
do this. The handler is `media_ioctl` → `media_object_bind` (0x7c1c).

But: `media_object_bind` **only does bookkeeping**, inside there are only
`fhk_trace`/`fhk_mtrace` and no data movement, and the exported
`media_object_get_bind` is imported by neither `isp.ko` nor `enc.ko`. That is,
this is bookkeeping for user code, not a data path in the kernel
(**wrong**, see "H.264 stream" at the end of the file). Stock does not call `StartRecvPic`
and `Submit_ENC` at all.

## Washed-out frame and colour: black level, balance, DRC

Verified 2026-12-26 by `ispoke` writes on a live stream, without stock.

**Agreement with stock snapshots proves nothing.** The snapshots were taken from `ipcam`
started by hand, and it itself was giving a grey washed-out frame. Several conclusions above
rested only on this agreement and have been withdrawn.

**Colour.** Bit 0 of register `0x0e0c` enables black-and-white mode (U and V exactly 128).
The table writes `0x00010101`; with `0x00010100` chroma appears. Bits 8 and 16
have no effect. This alone is not enough: without black subtraction you get a purple
cast, where 74–94% of the U/V variance is explained by brightness alone.

**Black level** — `0x13c` and `0x140`, one value in both half-words.
Exposure 60, DRC and both gammas bypassed:

| value | black Y (p1) | U/V in shadows |
|---|---|---|
| 0 | 15 | 135/132 |
| `0x10` | 10 | 132/130 |
| `0x30` | 1 | 128/127 |
| `0x40` | 0, shadows clipped | 127/127 |

**White balance.** After black subtraction the light areas turn greenish. Red is the low
word of `0x0570`, blue the high word of `0x0574`; both raised 1.215 times:
`0x0570 = 0x02000415`, `0x0574 = 0x03830200`. U/V become 128/128 at all
brightness levels. Tuned on a wall under one lamp, there is no automatic balance.

**DRC and gammas.** Bypassing a module is a one in its bit: `0x28` bit 22 DRC; `0x2c`
bit 2 CGAMMA, bit 8 YGAMMA, bit 11 CIE. With black and balance fixed,
Y p1/median: with DRC 101/172, without DRC 20/52, without DRC and both gammas 1/3.
DRC is off, the gammas are kept.

**Gamma does act**, the earlier measurement 234.3/234.5 was comparing identical curves:
`--no-gamma` only skips the write, and the table `0x0694` survives both a new
start and a `reboot`. Values halved lower the mean Y from 233 to
211. Zeroing the third curve does not change brightness (233).

**LTM (`0x1a40..0x1f3c`) has nothing to do with it:** zeros both for us and for stock.

In the code it is `isp_apply_picture()` in `isp_core.c`, before the pipeline start.
`ispown` options: `--mono` brings back black and white, `--drc` enables DRC.

## Auto exposure: the full grid and 10 ms steps

Verified 2026-12-26 on a live stream.

**Where the grid is.** Three records in a ring with a step of `0x60c8`, `0x0524` points to
the current one. At `+0x2030` from it lie 1024 blocks of 4 words each (sum, number
of pixels 480, minimum, maximum): four 16x16 tables in a row, each covering the whole
frame — the Bayer channels. The second and third are green: rank correlation with the frame
0.99. The first is red, the fourth blue (checked against objects). For auto white
balance this is a ready-made source.

**The measurement is linear** (root mean square over all blocks):

| exposure | measurement | mean frame Y | p99 |
|---|---|---|---|
| 170 | 17.7 | 74 | 158 |
| 337 | 33.5 | 105 | 196 |
| 675 | 65.4 | 141 | 225 |

The scale differs from that of the earlier target 108. The new target is 40, mean Y about 113.

**Steps.** Lamps flicker at 100 Hz, 10 ms is 337.5 lines.
Exposure: 337, 675, 1012, 1340; between steps gain makes up the rest. Shorter than 337
only if at 337 the frame is more than 15% brighter than the target; bands are then unavoidable.

| mode | interventions | result |
|---|---|---|
| `--ae` | 2 | 39 of 40, exposure 337, gain 79/64 |
| `--ae 130` (simulated darkness) | 3 | 125 of 130, exposure 1340, gain 65/64 |
| `--ae 10` (simulated bright light) | 4 | 10 of 10, exposure 101, gain 64/64 |

The previous controller made 27-28 interventions and never settled. The check was done under
flicker-free light: band suppression under a lamp has not yet been verified with this build.

## Bayer pattern: 0 is correct, not 2

Verified 2026-12-26. The user compared the frame with the objects: red looked
blue, yellow looked cyan, green yellowish, that is, red and blue were swapped.

The pattern is bits 3..4 of register `0x28`. Gammas and DRC bypassed, each block of the frame
was fitted linearly against the four statistics tables (R, G, G, B):

| pattern | weight R / G / B in brightness | first chroma byte |
|---|---|---|
| 2 (table) | 0.12 / 0.61 / 0.28 | grows with red |
| 0 | 0.30 / 0.49 / 0.22 | grows with blue |
| 1, 3 | 0.31..0.34 / 0.84 / -0.16 | channels mixed, R² 0.5..0.8 |

With pattern 0 the result is ordinary NV12 (Cb, then Cr). The sensor driver also
names 0 (`enBayerType`).

**Addendum 2026-12-26:** 0 is correct only without flipping. The stock table (0x5b8ff8) — {normal, flip, mirror, both} =
{0, 3, 1, 2}. Stock always enables both flips, so its registers hold 2: there was no error there. The ISP statistics and
the balance gains are laid out by position in the pattern, with 2 red and blue swap places in them
(`isp_core_blue_first`).
It is set by `isp_apply_picture()`.

## Automatic white balance

`isp_awb.c`, the `ispown --awb` option; statistics reading is shared with auto exposure,
`isp_stat.c`. Verified 2026-12-26 under a warm flicker-free lamp.

**The statistics are taken before balance:** with gains of `0x200` instead of the working ones
the R/G and B/G medians did not change (0.70 and 0.46 against 0.70 and 0.45). The gains
are computed directly from the measurement.

Grey cells of the 16x16 grid are those where R/G and B/G lie within a corridor and their
product is within 0.20..0.42: with light temperature the ratios move in opposite directions, while
the product is almost constant (measured 0.28 and 0.32 under two lamps). The
median is taken; if there are fewer than 24 grey cells, the gains do not change.

| | R / B, 512 = x1 | wall, RGB |
|---|---|---|
| fixed balance | 1045 / 899 | 151 / 120 / 100 |
| `--ae --awb` | 741 / 1147 | 131 / 130 / 125 |
| `--ae 10 --awb` | 706 / 1010 | 59 / 59 / 58 |

Converges in 12-13 steps, about 4-5 s. Not verified: daylight, a change of light
on the fly. The shift of saturated colours
is corrected by the matrix, see below.

## Colour correction matrix (CCM)

Registers `0x0a30..0x0a40`, nine signed 13-bit numbers, two per word,
512 = 1.0 (packing — `isp_core_set_ccm_cfg`, 0x360424). The order is row by row:
the second coefficient adds green into red, verified on a live stream.
In the stock table the matrix is identity, that is, there was no correction.

Tuned 2026-12-26 from a photo of the same objects: linear colours were captured with gammas
and DRC bypassed, row sums 1, then the subtraction of green from
red was weakened by hand, otherwise yellow drifted into orange.

    R |  1.80 -0.20 -0.60 |
    G | -0.55  1.95 -0.40 |
    B | -0.10 -0.80  1.90 |

| object | without matrix | with matrix | photo |
|---|---|---|---|
| red | 149 / 90 / 75 | 165 / 70 / 67 | 197 / 31 / 36 |
| green | 61 / 78 / 84 | 42 / 81 / 92 | 0 / 116 / 110 |
| yellow | 166 / 155 / 112 | 190 / 159 / 77 | 169 / 155 / 22 |
| wall | 137 / 136 / 128 | 141 / 136 / 123 | 153 / 148 / 139 |

Saturation is lower than in the photo: the phone boosts it itself, and we also have gammas
compressing the difference between channels. There is one matrix, tuned for warm light.

## H.264 stream: binding and frame retrieval

Verified 2026-12-26 on the camera, the code is in `src/plat/venc_core.c`.

**A binding is a data pipeline.** `isp.ko` hands off a finished frame via `media_object_send`, which walks
the list of bound sinks and calls `hhe_handle_data` on each. Objects: VPU = 2 (3 channels),
ENC = 4 (8 channels, registered in `SET_CHN_CONFIG`).

**Open `/dev/media_process` before the first open of `/dev/isp`.** The first open calls
`media_object_init`, which zeroes the whole object table. Open it later and the VPSS channels are not in it: frames
keep coming, but the bind answers `0x81014102`.

| command | number | argument |
|---|---|---|
| BIND | `0xc0104d00` | `{2, VPSS channel, 4, encoder channel}` |
| UNBIND_DST | `0xc0084d01` | `{4, encoder channel}` |
| GET_STREAM_BLOCK | `0xc1a04d06` | 416 bytes, waits up to 100 ticks; timeout is `0x8101400a`, empty is `0x81014084` |
| STOP_RECV | `0xc0045408` | `&chan`, before the VPSS channel is closed |
| RELEASE_STREAM | `0xc004540a` | `&chan` |
| REQUEST_IDR | `0xc004540b` | `&chan` |
| CHANGE_RC | `0xc02c540e` | 44 bytes, bitrate on the fly |

BIND and GET_STREAM go to `/dev/media_process`, the rest to `/dev/enc`.

The GET_STREAM reply by words: 3 is the channel, 4 the NAL count, 5 the frame type (2 is IDR), 6 the physical address,
7 the address in the process, 8 the length, 10–11 the PTS in µs, and from the 12th on four words per NAL
`{type, physical, address, length}`. The call only shows the head of the queue: until RELEASE it returns the same
frame. An IDR arrives as three NALs (SPS, PPS, slice), **there are gaps between the NALs**: write record by record, not as one
piece. The addresses are valid if the second word of SET_SYS_ADDR passed the pool address in the process rather than 0.

The PTS clock is its own: relative to `CLOCK_MONOTONIC` it is offset by about −2.9 s and drifts slowly, so latency cannot
be computed from it.

### `SET_RC_ATTR`: the correct layout

Words: 0 is the channel; 1 the type (0 CBR, 1 VBR, 2 fixed QP); 2 the level 0..3; 3, 4 the I and P QP for type 2;
5 the initial QP; 6, 7 the min. and max. QP for I; 8, 9 for P; 10 is `max_delay` 1..60; 12 the rate
`fps | time << 16`; 13 the bitrate, bit/s; 14, 15 the I and P shares; 17 the bitrate limit, 110..800 %.
The rest is as in `venc_up`.

CBR in `vrec` holds the target: 2045 kbit/s with 2048 requested. In the probe on the same camera, with a target of 2048, the result was
230–280; why has not been established.

## JPEG snapshots (`plat/jpeg_core.c`)

Verified on the camera on 2026-12-26. A type 1 channel ("snapshots") in `/dev/jpeg`; for bindings it is media object 5, channel 0.

| ioctl | Device | Argument |
|---|---|---|
| `0xc0104a02` QUERY | jpeg | {type, w, h, out}; for 1080p it is 0xff000 bytes |
| `0xc0184a00` CREATE | jpeg | {type, phys, virt, size, w, h} |
| `0xc0104a03` SET_CFG | jpeg | {QP, 1, 112, rotation} |
| `0xc0044a10` RELEASE | jpeg | {type} |
| `0xc0184a01` DESTROY | jpeg | |
| `0xc0104d00` BIND | media_process | VPSS channel → JPEG |
| `0xc0084d02` | media_process | unbind a sink from its source |
| `0xc0084d01` | media_process | remove **all** sinks of a source, H.264 included |
| `0xc1a04d06` GET_STREAM_BLOCK | media_process | mask 1; [3] w, [4] h, [5] phys, [6] virt, [7] length |

- One binding yields exactly one frame: a snapshot is BIND, GET_STREAM_BLOCK, RELEASE. H.264 on the same VPSS
  channel is not interrupted.
- QP is a percentage of the standard quantization table: 1 is best, 98 worst, stock uses 50. Conversion from the usual
  quality value: `qp = 200 - 2 * quality`, no more than 98. Checked against the DQT of the resulting files.
- The height in the reply is rounded to 16 (1088, 368); in the JPEG itself it is correct (1080, 360).
- A frame that did not fit in the buffer comes with zero length.
- Sources: VPSS channel 0 (1920x1080) and channel 1 (640x360, 10 fps) for thumbnails. A snapshot takes 34–112 ms.

## Overlay on the frame: the VPU graphics layer (`hal/hal_overlay.c`)

**A false lead.** The names `FH_VPSS_OpenOsdtext` / `SetOsd` / `SetOsdAddr` are in the symbol table, but
there are only stubs behind them: both in `libdsp.so` and in the stock `ipcam` they return `0xa0094007` ("not
supported"). Stock puts its text overlays on via `FH_VPSS_SetChnGraphV2`, the VPU graphics layer, which the
vendor calls "logo" / GOSD.

**How it works.** The VPU itself blends a picture from physical memory into the output frame of a VPSS channel,
before the encoder. So the text overlay ends up in everything taken from the channel: our H.264 and full JPEG sit on
channel 0 and both get it; the thumbnail channel has no overlay. There are four layers for the whole VPU, one is in use.

The command is `0xc04869af` (`_IOWR('i', 175, 72)`) on `/dev/isp`, 18 words; the layout is in the header of
`vpss_set_chn_gosd` (`plat/vpss_core.c`), the layer registers are in `doc/disasm/c/gosd_isp_ko.c`, the stock
side is `osd_stock.c`.

**Verified on the camera (2026-12-27):**

- 16 bits per pixel with type RGB16 = 2 is ARGB1555: bit 15 = 0 gives a transparent pixel, white and
  black come out correctly. A transparent color and global alpha are not needed and are off. It matches the format
  of the common `osd.c` without conversion.
- The line stride is `width * 2` bytes (stock formula `((width * bits + 63) >> 3) & ~7`).
- Memory: `buffer_malloc_withname(..., "osd")`, 68 KiB for a 352x48 region with a double buffer.
  There is nothing to free the block with (stock does not free it either); it goes away with the process.
- Changing the picture means writing into the invisible buffer and swapping the address with the same command. The driver
  waits for the end of the frame while doing so; once a second this costs nothing: 25 fps and 2045 kbit/s, same as without the overlay.
- Changing the content and position on the fly (`/tmp/vrec.osd`), two lines, Cyrillic, stopping and
  restarting `vrec` twice: no driver errors and no kernel crashes.

**Object boxes (2026-12-28)** are layer 1, over the whole frame, 1 bit per pixel: index 0 is transparent, 1 is the color, the high
bit of a byte is the leftmost pixel. The palette is `0xc20c69b3`, ARGB8888 color (`0xff00ff00` is green).

A trap: the hardware takes the palette not from registers but, every frame, from a table in memory: header `0x4000041c` (64 words from
address `0x41c * 4 = 0x1070` in the VPU, right after the layer registers) and 16 colors per layer. The table address is ISP register `0xf8`,
field `0x3c` of command `0x40016920`, 512 bytes at the start of the ISP pool. While the statistics buffer address (`+0x200`) went there,
the statistics overwrote the palette: the commands succeeded without errors, but the layer was invisible.

**Not verified:** layers 2 and 3, the global layer (`0xc04869b1`), depths of 2, 4 and 8 bits.

**Masks.** `hal_mask_set` returns -1. The driver has a command (`vpu_set_chn_mask`, 8
rectangles, 0xac bytes), but stock does not call it (its `FH_VPSS_SetMask` is a stub), its number has not been
taken from the dispatcher, and it has never been called on the camera.

## Motion: comparing frames with `bgm.ko` (`plat/bgm_core.c`, `hal/hal_motion.c`)

Despite the module name, there is no background modelling in the FH8852V201: the block's version register answers 2, and
with that version `bgm_get_func_def_by_workmode` turns off the Gaussian mixtures in all modes. One thing works: a map of
pixels that differ from the reference frame.

- **Input** is the luma of channel 0 downscaled 8x by the VPU (240x136): command `0xc02069a0` on `/dev/isp`, waits for
  the next frame. Text overlays end up in it.
- **Threshold**: a difference strictly greater than 15 units. A single pixel is filtered out, a blob is dilated by one pixel in all
  directions (2x2 gives 4 bits, 3x3 gives 13).
- **Map**: a bit per pixel, a row is `width / 8` bytes (30), the least significant bit is the leftmost pixel.
- **The reference frame** is not the previous one: the driver keeps a copy and replaces it itself about every 380 frames. `REINIT`
  (`0xc004420e`) makes the next submitted frame the reference; this is how the comparison interval is chosen.
- **Waiting trap**: `HW_STAT` with a non-zero timeout loses an already finished result and answers `0x800e400a`.
  Hence polling with timeout 0 and checking the timestamp.
- **The library does not fit**: `SetCapality` in `libdsp` is 12 bytes against the module's 8, `GetHWStatus` is 232 against 160.
- **There is one channel.** `bgmprobe` run next to `vrec` with motion enabled will tear down its channel.

**Verified on the camera (2026-12-28):** a comparison with reference replacement takes 6.3 ms (worst 9.9), 100 comparisons without
failures; the map matched the software model pixel for pixel. Free video memory while `vrec` runs became 0.480 MB
instead of 0.652. Video stayed at 25 fps.

`hal_motion.c` compares frames 200 ms apart: on recordings from the camera this is 2–9 times more sensitive than adjacent frames. A cell's
level is the share of changed pixels (2, 4, 8, 16, 30 %), and only if there was motion nearby on the previous map: this
suppresses flashes and the clock in the text overlay.

A person in the room: the map follows them across the frame (22–59 cells, levels up to 5), and is empty right after they leave. The sharp change
in brightness when they covered the view and stepped back gave 108 cells. Turning the camera with the motors gives 116–139 cells;
zones are muted while it moves and for 3 s afterwards.

Night with IR (2026-12-29): a static scene stayed empty for 145 s. Day/night switching gives up to 114 cells, but falls within the zone
muting window.

A person at night with IR: the map follows them (usually 7–55 cells, levels up to 5), and is empty after they leave. Right up to the camera
they are blown out by the IR, the exposure time drops, and almost the whole frame changes (108–142 cells): a zone far from the person
may also trigger at that moment.

**Not verified:** a person far away, long-term operation.
