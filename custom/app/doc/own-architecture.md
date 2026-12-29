**English** | [Русский](own-architecture.ru.md)

# Architecture of our application on ST426-8M (Fullhan FH8852V201)

Companion document to [stock-architecture.md](stock-architecture.md): how our
environment and application are built, what layers there are, who talks to whom and how this differs from
stock. There it is how the vendor did it, here it is how we do it and why exactly so.

State as of 2026-12-24: the environment (stage 3) works on a live camera, the video pipeline (stage 4.3)
has been brought to the point of obtaining a frame with the `ispown` probe; `vrec` itself does not link yet (waiting for 4.5).
What is ready and what is not is honestly marked in each section.

---

## 1. Main decisions and how they differ from stock

| | Stock | Ours |
|---|---|---|
| Application form | monolithic `ipcam` ~6 MB: cloud, ONVIF, RTSP, video pipeline, MPP | `vrec` core + separate `svc/*.sh` services, started if the file is present |
| Common code | its own for each board | `ipcam-core` repository (submodule), hardware behind a HAL |
| What gets built | fixed | `board.mk`: `FEAT_*` → `-D` and the module list; whatever is disabled is not in the binary |
| Where the code lives | squashfs appfs (reflashing) | SD card; in flash only the `config/init` hook |
| Command execution as root | `system_wapper`, UDP 0.0.0.0:6789, no authentication | no such layer at all |
| Remote access | `telnetd :2360`, root password | dropbear :22, keys; telnet only via a flag file |
| MPP | linked statically, hard-float | OpenIPC SDK libraries, soft-float; own ISP/VPSS/VENC, bypassing libisp/libdsp |
| Application crash | `run.sh` does `reboot`, `ipcam` itself feeds the watchdog | the `app/run.sh` supervisor restarts it; a separate `bin/wdog` feeds the watchdog, reboot after 5 minutes without frames |
| Rollback | none (firmware) | three levels, no soldering iron |

The rule the separation rests on: **common code asks "is the feature there", not
"which platform is this"**. There must be no checks like `#if HAL_FULLHAN` in `src/core/` — there is
the HAL for hardware differences. If you want to write such a check, it means a call is missing from the HAL.

---

## 2. Two repositories and the boundary between them

```
core/                                 common to all cameras (ipcam-core submodule)
  include/core/board.h                FEAT_* — what the board has (values from board.mk as -D)
  include/core/core.h                 struct vrec_cfg, struct pipe — state without MPP types
  include/core/ipcam.h                module interfaces; a missing feature gets an inline stub
  include/core/log.h                  vmsg
  include/hal/                        HARDWARE CONTRACT: video, ptz, light, motion, npu,
                                      audio, overlay
  src/core/                           common modules: status util json mux ring store event
                                      ptz yolo speaker zones webrtc rtsp
  src/plat-pending/                   not yet separated from Allwinner MPP: conf.c, osd.c
  runtime/                            start.sh, app/run.sh, settings samples
  www/ api.d/ lib/                    control page, HTTP/JSON API, json.sh
  mk/common.mk                        from FEAT_* into -D and into the list of modules to build
  tools/                              deployment over SSH, jsonfilter build
  doc/runtime.md                      boot order, boundary, extraction queue

~/openipc_st426_8m/custom/            this board only
  config-init.sh                      entry point into flash (there is no common one — see §4)
  app/board.mk                        FEAT_* of this camera
  app/Makefile                        toolchain, flags, probe targets
  app/sdk/include/ app/sdk/lib/       headers and 19 .so of the Fullhan SDK (from OpenIPC)
  app/src/hal/                        implementation of include/hal/*.h for Fullhan
  app/src/plat/                       own ISP/VPSS/VENC, sensor driver, probes
  app/doc/                            analysis: stock-architecture.md, fullhan-api.md, disasm/
  sd/                                 what lies on the card: start.local.sh, etc/, app/, svc/
  tools/                              toolchain, build, deployment, table generators
  sensor/                             cv2003 registers (source of truth for the generator)
```

The boundary runs exactly along the HAL and `board.mk`. Common code sees only the `include/` of its own
repository, knows nothing about either the toolchain or the SDK, and is built with the same flags as
the platform code.

This is verified by the same sources being built for two boards:

```
$ make core-info                       ST426
board:    st426-8m
features: PTZ NPU MOTION WIFI PHOTO RTSP OSD
common:   vrec conf status util json pipe record mux ring store event ptz npu yolo zones photo rtsp

$ make core-info BOARD_MK=.../v851se-board.mk
features: PTZ ZOOM GUN NPU MOTION AUDIO SPEAKER LIGHT PHOTO RTSP WEBRTC OSD
common:   ... ptz zoom npu yolo light audio speaker zones photo webrtc rtsp
```

And ST426 has `NPIPES=1` and `sizeof(cfg)=1944`, V851SE has `NPIPES=2` and `3040`: a disabled
feature is removed entirely, together with its fields in the settings structure.

---

## 3. Application layers

```
┌─────────────────────────────────────────────────────────────────────┐
│ COMMON CODE  (ipcam-core/src/core, built according to board.mk)     │
│                                                                     │
│  vrec      main loop, pipelines (struct pipe)                       │
│  conf      settings parsing (vrec.conf)         ← plat-pending      │
│  record    recording, mux, ring, store          file splitting,     │
│  event     events and their storage              ring buffer        │
│  zones     detection zones        yolo  parsing of NPU output       │
│  ptz       pan/tilt logic         speaker                           │
│  rtsp (C++, live555)   webrtc (mbedTLS)                             │
│  status util json      common utilities                             │
└────────────────────────────┬────────────────────────────────────────┘
                             │ include/hal/*.h — the only point of contact with the hardware
┌────────────────────────────▼────────────────────────────────────────┐
│ HAL  (custom/app/src/hal/, implements the contract)                 │
│  hal_video.c   hal_vi_start/stop, hal_venc_create/get/release,      │
│                hal_isp_load_cfg, hal_venc_header                    │
│  hal_ptz.c  hal_light.c  hal_motion.c  hal_npu.c  hal_audio.c       │
│  hal_overlay.c                                                      │
└────────────────────────────┬────────────────────────────────────────┘
                             │
┌────────────────────────────▼────────────────────────────────────────┐
│ PLATFORM  (custom/app/src/plat/) — ALL THE WORK OF STAGE 4.3 IS HERE│
│                                                                     │
│  isp_core.c     own ISP on top of /dev/mem (0xe8400000+0x3240)      │
│  isp_sensor.c   sensor bring-up, same order as stock isp_core_      │
│  cv2003_sensor.c  cv2003 driver: isp_sensor_if table                │
│  isp_ae.c       auto exposure (own controller)                      │
│  vpss_core.c    own VPSS on top of /dev/isp, command type 'i'       │
│  venc_core.c    H.264 encoder on /dev/enc                           │
│  media_consumers.c  open order of /dev/{media_process,enc,jpeg,bgm} │
│  uclibc_compat.c    __assert with the uClibc signature (4 arguments)│
│  isp_*_shim.c   interception of vendor libs' ioctl/buffer sizes     │
│  + probes with their own main(): ispown, viprobe, firstframe, memsize,  │
│    bufmap, framegrab, ispdump, ispoke, memdump, snsregs, detectwatch │
└────────────────────────────┬────────────────────────────────────────┘
                             │
                    ┌────────┴─────────┐
                    │ STOCK .ko        │  vmm, media_process, isp, enc,
                    │ (left untouched) │  jpeg, nna, motor, xbus_rpc
                    └──────────────────┘
```

The key difference from stock at this level: the vendor had a statically linked MPP
between the application and the drivers, we have **our own thin layer directly on ioctls and registers**. The reason
is not a wish to rewrite the SDK, but that the vendor libraries are unusable on this board
(see §6).

### What is still used from the SDK

Of the 19 OpenIPC libraries practically one remains in the build:

| Library | Used | Purpose |
|---|---|---|
| `libvmm.so` | **yes** | video memory (`buffer_malloc_withname`), a thin wrapper over `/dev/vmm_userdev`; stock takes memory exactly this way |
| `libdsp.so` | only in the `firstframe` probe | VENC/VPSS/`FH_SYS_Init` — for checking signatures |
| `libisp.so`, `libispcore.so` | **no** | they require nine mappings with unknown physical addresses |
| the other 15 | no | audio, OSD, crypto — their turn has not come yet |

---

## 4. Environment on the camera: boot order

The entry point is platform-specific (there is no common one), everything else comes from `ipcam-core/runtime`.

```
Power → U-Boot → kernel (initramfs) → rcS → mount appfs (mtdblock2)
  └─ run.sh (stock, with one insertion of ours)
       ├─ load_driver.sh      stock modules — used as is
       ├─ network.sh eth      eth0 — used as is
       ├─ atbm603x_comb_wifi  Wi-Fi driver loaded (we bring up the association ourselves)
       ├─ telnetd :2360       ← killed in local_early
       ├─ system_wapper &     ← killed in local_early
       ├─ [OUR INSERTION] config/init &
       └─ exit on config/debug   ipcam does not start

config/init (in flash, a minimal hook):
  waits for /dev/mmcblk0p1 up to 10 s → mount /mnt/sdcard
  → sh <CUSTOM>/start.sh > /tmp/custom.log 2>&1 &

start.sh (ipcam-core/runtime, on the card):
  ├─ busybox --install -s /tmp/bin   own busybox on top of the stripped stock one (PATH)
  ├─ local_early                     PLATFORM: killall system_wapper, telnetd,
  │                                  kernel modules from the card (load_drivers), debugfs
  ├─ etc/net.conf                    settings, export TZ, hostname
  ├─ syslogd + klogd                 logs in RAM
  ├─ users                           /tmp/etc/{passwd,shadow,group} → bind onto /etc
  ├─ svc/eth.sh, svc/wifi.sh         network
  ├─ svc/timesync.sh                 clock (the RTC on this board does not work — see §7)
  ├─ httpd                           web page and API (cgi-bin/api → api.d/*.sh)
  ├─ dropbear :22                    SSH with keys; telnetd only via the flag file etc/telnet
  ├─ svc/https.sh, mdns.sh, onvif.sh, mqtt.sh
  ├─ local_late                      PLATFORM: recordings partition, diagnostics
  ├─ svc/logsd.sh                    copy of the logs to the card
  ├─ app/run.sh start                APPLICATION (supervisor with restart)
  └─ etc/cmd.sh                      one-off commands as root, run once
```

Why the order is exactly this:

- **busybox first** — the stock one is stripped down (no `cut`, `tr`, `head`, `readlink`, `id`, `md5sum`,
  `uname`…), without our own half of the steps would fail. Everything that runs *before* the replacement has to
  make do with the stock set: the first word of `/proc/uptime` — builtin `read`, not `cut`;
  the process name — `cat /proc/N/comm`, not `readlink /proc/N/exe`.
- **users before httpd** — Basic auth by default takes the password from `/etc/passwd`.
- **mDNS and ONVIF after dropbear and httpd** — they announce on the network only what is actually up.
- **logsd before the application** — boot lines pile up in RAM and go to the card once the partition
  is mounted; later they would be lost.
- **the application last** — by this moment there are network, time, card and logs.

### How a service is turned off

Two levels, both without re-deploying code:

1. **No script on the media** — no service. No `svc/onvif.sh` → ONVIF does not start, and nothing
   needs to be edited in `start.sh`. The HTTP API handlers follow the same discipline: the handler
   of a group the board does not have is simply not copied.
2. **A key in `etc/net.conf`** (`ONVIF=0`, `MQTT=0`, `MDNS=0`, `HTTPS_PORT=`) — the service is there but
   turned off, it is enabled from the control page.

### Rollback path without a soldering iron

The hook is built into appfs and always runs, so there is no "pull out the card" rollback in the form it has on
V851SE. Three fallbacks are provided, from mild to hard:

1. the flag file `<card>/custom/disable` — the card is in place, the own environment does not start;
2. no card / it does not mount / no `start.sh` — exit silently;
3. remove `config/init` or take `+x` off it — the hook is not called at all.

In all three cases the script exits with code 0, the stock `run.sh` goes on to the `debug` exit,
and with it to the network and telnet — the camera remains reachable.

---

## 5. Build

```
custom/tools/get_toolchain.sh     download the OpenIPC toolchain, check sha256, relocate-sdk.sh
custom/tools/build.sh core-info   what this board enables
custom/tools/build.sh             application build in the openipc-build:24.04 container
custom/tools/build.sh ispown      probe build
custom/tools/deploy.sh [--local]  deployment to the card over SSH or to a removed card
```

Three toolchains for different tasks are not redundancy but a consequence of the ABI:

| Task | With what | Why |
|---|---|---|
| Application (Fullhan SDK) | `arm-openipc-linux-musleabi-` **soft-float**, gcc 13.3 + musl | all 19 SDK `.so` are soft-float, `Tag_CPU_name "ARM v4T"` |
| Own utilities (busybox, dropbear) | any static hard-float | they do not depend on the SDK |
| Kernel modules (if needed) | only the vendor `arm-fullhanv3-linux-uclibcgnueabi-gcc 6.5.0` | vermagic must match byte for byte |

**Soft- and hard-float cannot be mixed**: the linker answers `uses VFP register arguments, <obj> does
not`, the toolchain has no multilib (`-print-multi-lib` → `.;`). The stock `ipcam` is hard-float, but MPP
is linked into it statically, so it does not expose the API anyway. Consequence: the application is built
entirely soft-float, with musl from the toolchain, and **does not depend on the stock rootfs**.

Two small things without which it does not build:

- `relocate-sdk.sh` is mandatory — the unpacked SDK has the build machine's paths written in it;
- `libc.so.0` is a uClibc name that musl does not have; it is covered by a symlink to `libc.so`, exactly as
  OpenIPC does for Goke. In the Makefile this is a separate rule `$(BUILD)/libc.so.0`.

### Table generators

We do not copy 639 ISP registers, 208 sensor register pairs and 249 gain values by hand:

```
make isp-regs        gen_isp_regs.py:    disassembled ipcam → isp_regs_stock.h
make sensor-regs     gen_sensor_regs.py: custom/sensor/*.txt → cv2003_regs.h, cv2003_again.h
```

The `ispown` build checks by itself that they are up to date (`--check`), so forgetting to regenerate is impossible.
The source of truth for ISP registers is the disassembly of stock, for the sensor — the text files in
`custom/sensor` with comments on where the numbers come from.

---

## 6. Video pipeline: why it is our own

The short answer: the vendor libraries do not work on this board, but the drivers do.

```
libisp + libispcore           ← require nine mappings with unknown physical addresses,
   ✗ dropped                    MemInit asks for hundreds of MiB (upper half-word of the size is garbage)
libdsp (VPSS)                 ← sends commands of type 'V', this camera's driver knows only 'i';
   ✗ dropped                    and does not open /dev/isp at all — the commands go to fd 0
libvmm                        ← works, kept: stock takes memory through it too
   ✓
```

Therefore:

- **ISP** — `isp_core.c`, direct register writes through `/dev/mem` following the stock scheme: a single
  mapping `0xe8400000 + 0x3240`. This is exactly what stock does, it does not need `libispcore`.
- **VPSS** — `vpss_core.c`, own ioctls on `/dev/isp` with type `'i'`. Memory — through `libvmm`.
- **VENC** — `venc_core.c`, `/dev/enc` directly.
- **Sensor** — `cv2003_sensor.c`, the `isp_sensor_if` table (the SDK contains no sensor drivers,
  the ISP accepts ours through `API_ISP_SensorRegCb`).

### The path of a frame in our implementation

```
cv2003 ──I2C /dev/i2c-0 0x35──► configuration (tables from custom/sensor)
   │  reset GPIO 13
   ▼
MIPI 1 lane ──► receiver in isp.ko (mipi_init: rate code 9 in reg. 0x28)
   ▼
ISP: isp_core.c loads the register tables + geometry
   │  isp_ae.c drives exposure time (inverted) and gain
   ▼
VPSS: vpss_core.c — memory, input, channel, open
   │  the order is mandatory: open /dev/media_process FIRST,
   │  otherwise /dev/enc gives EPERM; vpss_sys_init_mem BEFORE set_chn_attr,
   │  otherwise the channel context is null and the kernel crashes
   ▼
frame in the channel buffer (output addresses reg. 0x1350/0x1354)
   ▼
venc_core.c: H.264 on /dev/enc  ──► (then common code: files, RTSP)
```

The initialisation order is taken not from guesses but from the decompilation of stock `isp_core_resume`
(0x354e30): sensor (init → GPIO reset → `set_sns_fmt`) → ISP (tables → geometry) → VPSS
(memory → input → channel → open) → `ioctl 0x6919` (arm VI and statistics) →
`Isp_PkgEnable` (start) → `sensor kick` (the stream is running).

### Where this stands now

The `ispown` probe gets as far as a picture in the buffer: `IPF/ISPP PIC_START/PIC_END` count frames,
auto exposure converges. The last cause closed (commit `9e6c83e`): the module mask was being overwritten by
`ioctl ARM_VI`. The sign of success here is not "the calls returned 0" but the counters moving in
`/proc/driver/isp`, so the probe reads them before and after and prints the difference.

**Luma works, chroma is 128 — the same as in stock (see below).** In a 1920×1088 frame luma is live (187..230, 42 levels),
while chroma is exactly 128 in all 522240 samples, without a single deviation. The chroma buffer
does not change between snapshots with a live stream (same md5), the luma buffer does: the hardware
writes Y and does not write UV.

What has been checked and matches stock **bit for bit** (register snapshot on a stopped pipeline, see the debugging
rules below):

- RGB→YUV matrix `0x0a64..0x0a70`, CCM `0x0a30..0x0a40`, saturation `0x0e00..0x0e0c`,
  white balance `0x0570`/`0x0574`, Bayer pattern `0x0028`;
- the whole output path: UV address and stride (`0x1354`, `0x1358`), channel enable bits
  (`0x0030` bits 20/21/22), mode bits (`0x0030` bit 9, `0x00e8` bit 24), scaling
  (`0xf14`/`0xf18`/`0xf1c` — zero in both, i.e. 1:1);
- the chroma offset `(w*h + 1023) & ~1023` is computed from the **capacity** of the channel, not from the frame
  size: both for us and for stock `UV = Y + 0x384000` (2560×1440).

Of the 70 stable differences from stock **all** lie outside the chroma path: geometry
(ours 1920×1088, stock 2560×1440), scaler coefficients `0x1230..0x124c`, blocks
`0x0f2c..0x0fa0` and `0x1258..0x12e8`, the unused channels 1 and 2.

The `ioctl` sequence has also been checked (`VPSS_TRACE=1` trace against the analysis of stock):
we have 17 distinct commands, stock has 42, but of the 27 missing ones stock **itself does not call**
`SetYCmeanMode`, `SetRGBPreAttr` and `SetDefaultScalerSize`; `SetScalerCoeff` — only through
the `SET_API` table; `GetYCmean` is a statistics read. The rest: `GraphV2` graphs,
frame buffer registration, rotation and getters.

**The question is closed: stock has no chroma either, this is normal for the mode.** The guess "128 on both sides
is normal for this mode" was confirmed by measurement.

There is no need to look for buffer addresses in the registers — the driver prints them itself, `cat /proc/driver/vpu`.
For each channel it lists `MEM INFO` (address and size of each buffer), `PARAM INFO` (frame
size and output mode) and counters. On live stock:

| channel | size | `Cur VO Mode` | DATA buffer | what it is |
|---|---|---|---|---|
| 0 | 2560×1440 | `SCAN` | `0xa2596000`, `0x438000` | main stream |
| 1 | 704×576 | `SCAN` | three buffers of `0xa8c00` | second stream |
| 2 | 512×288, 5 fps | `RGB888` | `0xa2c05000`, `0x90000` | NPU input |

The captured channel 0 buffer of stock: luma is live (28..30 levels in each line), chroma is
**exactly 128 in all 737280 bytes, zero exceptions**. Exactly the same as ours.

The reason is the output mode: `SCAN` gives no chroma at all. Only channel 2 has colour, and there it is
real: `0x90000` = 512×288×4, byte order R, G, B, 0 (verified by skin colour 2026-12-28), the rendered frame is an ordinary picture from the optics.

Hence the consequence for 4.3: there is no need to chase the "lost chroma" in the ISP registers, it is
never was any. The comparisons of the RGB→YUV matrix, CCM, saturation and white balance were correct and
at the same time pointless — they belong to a path that does not work in `SCAN`. Colour
video needs a channel in a colour output mode, not further tuning of `SCAN`.

This also settles the second question, "where stock puts the frame": at the addresses from `MEM INFO`, not at
`0xa0000000`/`0xa0384000` from registers `0x1350`/`0x1354` (those stay static: this is the capacity,
not the current buffer). `FH_VPSS_FrameBufferRegister` and `GetFrameBufferSize` are irrelevant —
stock never calls them, not once, nor `p_video_catch_frame`, which turned out to be a debug print.

Since then `vrec` has been built in full, writes H.264 to the card and serves it over RTSP (stages 4.5 and 4.7).

### Debugging rules learned the hard way

Each of these points cost a separate dead end, so they are listed explicitly:

- **Ask the driver first, read registers afterwards.** `cat /proc/driver/vpu` prints the address and
  size of each buffer, the frame size and the output mode of each channel. The search for "where stock puts
  the frame" through registers `0x1350`/`0x135c`/`0x1368` took several attempts and gave wrong answers
  (the registers hold the capacity, and the live buffer is another one); the same information lay in `/proc` in plain
  text. The same rule had already worked with `echo help > /proc/driver/enc` and with field names.
- **The output mode explains missing data better than the processing registers.** Before comparing
  colour matrices it was worth looking at `Cur VO Mode`: `SCAN` has no chroma by design, and
  no ISP setting will turn it on there.
- **`/tmp` on the camera is a 16 MiB tmpfs.** A dump larger than a few megabytes will not fit there, and
  `memdump` will not say so: it returns a truncated file or an empty one, and a truncated one is easy to take for
  data (our "there is chroma" came from a piece of luma past the partition boundary). Large
  dumps go to `/mnt/rec`. Always check the file size against the requested one.

- **MPP codes are not errno.** The driver returns `0x8009xxxx` straight from `ioctl`; such a value does not
  fit into `errno`, the kernel returns it as a positive result, and `errno` is left over from
  a previous call. `strerror` on it prints nonsense: `0x8009400a` ("timed out")
  looked like `EINVAL`. The wrappers print the raw code and `errno` separately.
- **Ask the driver for field names.** Give an invalid value → the driver itself names the field and
  the range in `dmesg`. This is faster than reverse engineering.
- **Do not sweep physical addresses with `devmem`** — accessing a nonexistent address hangs the bus,
  only a power cycle helps.
- **Do not sweep ioctl numbers in sequence** — it crashes the kernel.
- **After the stock `ipcam` a `reboot` is mandatory** before running a probe, otherwise the camera hangs
  hard; the watchdog does not save it.
- **Look at the TOTAL counters**, not the current ones: the current ones are zeroed on an ISP reset.
- **Some ISP registers are banked (shadow) ones.** With a live pipeline a single read catches now
  one value, now another, and comparing register snapshots gives false differences. Block `0x0690..0x06b4`
  looked for a whole day like "filled in stock, zero in ours, writes are not accepted" this way: 20 quick
  reads in a row give 14 zeros and 6 correct ones for us, 15 and 5 for stock — the same.
  **How to take a register snapshot that can be trusted:** run the pipeline the usual way (so that the tables
  get applied), then clear bit 0 in `0x0100` (pkg ctrl, `0x05` → `0x04`) and wait a couple of
  seconds. After that 12 reads in a row give the same result, and between two snapshots 2
  registers vary instead of hundreds. With `--no-start` this **must not** be done: the settings are not loaded at all,
  the snapshot comes out empty and there is nothing to compare.
- **Separate what is measured from what is configured.** Take two snapshots on each side and
  compare only the registers that are stable in both: otherwise hardware counters and measurements
  end up among the "configuration differences".
- **Check that you are comparing live with live.** The buffer whose address is in a register is not
  necessarily the one the hardware is writing to right now. Before drawing a conclusion from the contents of
  memory, make sure it changes between snapshots — in stock both Y and UV at `0x1350`/`0x1354`
  are static while the pipeline is running.
- **Distinguish "is in the API" from "gets called".** When checking the command sequence against stock it is not enough
  to find the command in the image: you have to count the `bl` to it. Half of the "missing" VPSS commands are
  never called by stock.
- **`grep -c` over `ssh` counts itself.** `ps | grep -c ipcam` returns at least 1 even
  when there is no process; because of this one experiment was run on a dead camera. Write
  `ps | grep -E "..." | grep -v grep`.
- **`colorbar_[fps]` is not suitable as a check of the pipeline bypassing the sensor.** With our settings
  `colorbar_25` gives an overflow on every frame (424 overflow, 425 resets), frames do not reach
  the channel at all.
- **The driver will name its capabilities itself.** `echo vofmt_0_0_0 > /proc/driver/vpu` answers
  `Invalid format capability![User-0x0 vs IP-0x2 --> 0x0]` — that is, the mask of channel 0 is `0x2`
  and the only allowed format is 1. Faster than looking for the enumeration in the reverse engineering.

---

## 7. What we do not use from the stock environment

| What | Why |
|---|---|
| `ipcam` | replaced entirely |
| `system_wapper` | vendor test hook without authentication; with `ipcam` gone it has no clients left |
| `telnetd :2360` | replaced by dropbear :22 with keys |
| `thttpd` + `www/` + vendor ONVIF | own httpd, own web page and `api.d/*.sh` |
| Tuya IoT SDK, cloud, P2P, BLE pairing | the camera is in a private space, no cloud needed |
| stock busybox | stripped down; we put our own on top (PATH) |
| RTC | **does not work** on this board: `powerfailed`, `hwclock` is silently useless, the clock is at 1970 after every reboot → `svc/timesync.sh` is mandatory |
| watchdog in `ipcam` itself | instead of "crashed → `reboot`" the `app/run.sh` supervisor restarts the application; `/dev/watchdog` is fed by a separate `wdog` (`src/plat/wdog.c`) |

What we use as is: kernel, initramfs, `rcS`, stock `.ko` (`vmm`, `xbus_rpc`,
`media_process`, `isp`, `enc`, `jpeg`, `nna`, `motor`, `atbm603x_comb_wifi`), `load_driver.sh`,
`network.sh`, flash layout. There are no kernel modules of our own and, as currently planned, there will be none —
the only exception is `bgm.ko`, which lies in the stock `driver/`, but `load_driver.sh`
skips it; we load it ourselves in `local_early`. With the "card → own" boot appfs is not mounted,
and then `local_early` loads all the modules from the card (`custom/driver/`), repeating `load_driver.sh`.

---

## 8. Security

Stage 4.4, mandatory before the first exposure to a network. The current state is intermediate, and this is important to
understand: while the stock `run.sh` runs (we only stop at the `debug` exit),
`system_wapper` **does start** and holds the test access open. We kill it in `local_early`
(`killall system_wapper`), and a check on a live camera confirms this: `netstat -lnp` shows
a single listening socket `tcp :::2360` (the stock `telnetd`), `/proc/net/udp` and `udp6` are empty.

But this is **a measure, not a solution**: the service is still copied to `/tmp` and started before
our hook kills it — there is a window of a second. The question is settled for good by rebuilding `appfs`
without `system_wapper` and without `telnetd :2360` (stage 4.4).

Two traps when checking:

- `telnetd` listens on **IPv6** (`:::2360`), it is not visible in `/proc/net/tcp` — only in `tcp6`.
  An empty `/proc/net/tcp` does not mean there are no listeners.
- Scanning from outside with `nmap` is useless: the camera drops a mass scan (top-200 → "all
  filtered"), although `telnet` to 2360 connects normally at the same time.

---

## 9. What is left

Per the ROADMAP, in dependency order:

- **4.3** — bring the frame to the encoder and a file. There is a frame in the channel buffer, luma is live, both
  earlier open questions are closed (chroma 128 is normal for `SCAN` mode, buffer addresses
  are printed by `/proc/driver/vpu`). What remains is to hand the frame to the encoder and get a file;
- **4.4** — rebuild `appfs` without `system_wapper` and the vendor `telnetd`;
- **4.5** — separate `vrec.c`, `conf.c`, `osd.c` from Allwinner MPP (`src/plat-pending` → `src/core`),
  after that `vrec` will start to link;
- **4.6** — hardware features: GPIO numbers for IR/light/LED by trial on a live camera (via sysfs,
  `/sys/class/gpio/GPIO<N>/value`), then `FEAT_AUDIO`/`SPEAKER`/`LIGHT`;
- **4.7** — RTSP, the web page and WebRTC are done;
- **3.3** — the `svc/*` services once the network works.

4.5 (pure refactoring), 4.6 (finding GPIOs) and 3.3 proceed in parallel and independently of each other.

---

## Links

- [stock-architecture.md](stock-architecture.md) — how stock is built (companion document)
- [fullhan-api.md](fullhan-api.md) — API, ioctls, registers, reverse engineering log
- [stock-firmware.md](../../../doc/stock-firmware.md) — hardware, boot, partitions, modules
- [../../../ROADMAP.md](../../../ROADMAP.md) — stages and their status
- [../board.mk](../board.mk) — configuration of this board
- `~/ipcam-core/README.md`, `~/ipcam-core/doc/runtime.md` — the common part and the boot order
