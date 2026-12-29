**English** | [Русский](stock-architecture.ru.md)

# Architecture of the ST426-8M stock firmware (Fullhan FH8852V201)

How stock is built as a whole: who starts whom, through which interfaces the
application, libraries, drivers and hardware talk. The document brings into one picture what
has been analysed piece by piece in [stock-firmware.md](../../../doc/stock-firmware.md) (boot, partitions, modules) and
[fullhan-api.md](fullhan-api.md) (API, ioctls, registers).

Everything here was taken from the dump `dump/full.bin`, the unpacked `appfs`, the stock
`.ko`, the disassembled `ipcam` and measurements on a live camera. Where a conclusion is
an assumption, it is marked explicitly.

---

## 1. Overall scheme

```
┌──────────────────────────────────────────────────────────────────────┐
│ USER SPACE                                                            │
│                                                                      │
│   ┌────────────────────────────────────┐   ┌──────────┐  ┌────────┐  │
│   │  ipcam  (~6 MB, one PID for all)   │   │ thttpd   │  │telnetd │  │
│   │  ───────────────────────────────── │   │ :80 / :N │  │ :2360  │  │
│   │  • Tuya IoT SDK (cloud, BLE, LAN)  │   └────┬─────┘  └────────┘  │
│   │  • ONVIF server (tinyxml, gSOAP-   │        │ CGI               │
│   │    like, own httpParser)           │   ┌────┴──────────────┐    │
│   │  • RTSP/RTP server + GB28181       │   │ cgi-bin/:         │    │
│   │  • SD recording, playback, OSD     │   │  web.cgi          │    │
│   │  • detection (MD/person), PTZ,audio│   │  snapshot.cgi     │    │
│   │  • statically linked Fullhan MPP   │   │  wagent  ────────┐│    │
│   │    SDK + sensor drivers            │   └───────────────── ││    │
│   └───┬──────────────────────┬─────────┘                      ││    │
│       │ ioctl / mmap         │ UDP 127.0.0.1:6789            ││    │
│       │                      └───────────────┬───────────────┘│    │
│       │                                      ▼                 │    │
│       │                        ┌──────────────────────────┐   │    │
│       │                        │ system_wapper            │◄──┘    │
│       │                        │ UDP 0.0.0.0:6789         │        │
│       │                        │ sh -c / popen as root    │        │
│       │                        └────────────┬─────────────┘        │
│       │                                     │ fork/exec            │
│       │                        ┌────────────▼─────────────┐        │
│       │                        │ busybox utilities:       │        │
│       │                        │ ifconfig, route, mount,  │        │
│       │                        │ wpa_supplicant, hostapd, │        │
│       │                        │ udhcpd, reboot           │        │
│       │                        └──────────────────────────┘        │
└───────┼──────────────────────────────────────────────────────────────┘
        │
════════╪══════════════════════════ kernel boundary ═════════════════════
        │
┌───────▼──────────────────────────────────────────────────────────────┐
│ KERNEL (Linux 4.9.129, initramfs inside uImage)                       │
│                                                                      │
│  ┌─────────────┐  ┌──────────────────────────────────────────────┐  │
│  │ vmm.ko      │  │ media_process.ko  — MPP core                 │  │
│  │ /dev/vmm_*  │  │ /dev/media_process                           │  │
│  │ mmz 26 MB   │  │ clk, malloc, IRQ dispatch, object_register,  │  │
│  │ @0xA2580000 │  │ rate control, chip-id, AES                   │  │
│  └──────┬──────┘  └───┬──────────┬──────────┬──────────┬─────────┘  │
│         │ phys memory │          │          │          │ depends=   │
│         │         ┌───▼───┐  ┌───▼───┐  ┌───▼───┐  ┌───▼───┐        │
│         └────────►│isp.ko │  │enc.ko │  │jpeg.ko│  │nna.ko │        │
│                   │/dev/  │  │/dev/  │  │/dev/  │  │/dev/  │        │
│                   │ isp   │  │ enc   │  │ jpeg  │  │ nna   │        │
│                   │ISP+   │  │H.264/ │  │ JPEG  │  │ NPU   │        │
│                   │MIPI+  │  │H.265  │  │       │  │       │        │
│                   │VPU    │  │       │  │       │  │       │        │
│                   └──┬────┘  └───────┘  └───────┘  └───────┘        │
│                      │                                              │
│  ┌─────────────┐  ┌──┴──────┐  ┌─────────┐  ┌──────────────────┐   │
│  │ xbus_rpc.ko │  │ i2c-dev │  │motor.ko │  │ atbm603x_comb_   │   │
│  │ /dev/rtxbus │  │/dev/i2c0│  │/dev/    │  │ wifi.ko          │   │
│  │ ARM↔ARC RPC │  │ sensor  │  │ motor-N │  │ wlan0, p2p0      │   │
│  └──────┬──────┘  └────┬────┘  └────┬────┘  └────────┬─────────┘   │
│         │              │            │                │             │
│  built into the kernel: fh_wdt (/dev/watchdog), sadc, tsensor, spi,  │
│  crypto, gpio (sysfs), mmc, squashfs, jffs2, usb                    │
└─────────┼──────────────┼────────────┼────────────────┼──────────────┘
          │              │            │                │
┌─────────▼──────────────▼────────────▼────────────────▼──────────────┐
│ HARDWARE                                                             │
│  ARC coprocessor   cv2003 (MIPI 1lane,   stepper       ATBM603x      │
│  (RT-Thread,       I2C 0x35, reset       motors        (USB, Wi-Fi+  │
│  rtthread_arc.bin) GPIO 13)              pan/tilt     BLE, GPIO 47)  │
└─────────────────────────────────────────────────────────────────────┘
```

The key feature: **there is one application**. `ipcam` is a ~6 MB monolith containing
the Tuya cloud, ONVIF, RTSP, the video pipeline and the whole MPP SDK (statically).
There are no separate `libmpp.so`/`libsns*.so` on the camera — `readelf` on `ipcam` shows
only `libpthread/libm/libdl/librt/libstdc++/libresolv/libgcc_s/libc.so.0`, not a single
Fullhan library. That is why the API analysis was done by disassembling `ipcam` itself,
not by reading headers.

---

## 2. Boot chain

```
BootROM
  └─ U-Boot 2010.06 (Fullhan)
       bootupdate 3           ← looks for recovery.ini / WS03T.recovery on the SD
       sf read 0xa1000000 0x40000 0x240000
       bootm
            └─ Linux 4.9.129, bootargs: mem=38400K console=ttyS0,115200
                 └─ /init → /sbin/init (busybox 1.26.2)
                      └─ /etc/inittab
                           ::sysinit:/etc/init.d/rcS
                           ttyS0::respawn:/bin/login     ← password unknown
                                └─ rcS:
                                     hostname IPCam
                                     mount -a (proc, sysfs, tmpfs on /dev /tmp /var)
                                     S01udev: udevd -d + udevstart
                                     S03network: lo only
                                     mount -t squashfs /dev/mtdblock2 /usr/app
                                     /usr/app/run.sh &
```

`run.sh` is the only place where everything application-level is brought up:

| Step | What it does | Note |
|---|---|---|
| 1 | `mount -t jffs2 /dev/mtdblock3 /tmp/etc/config` | if there is no `.tag` — `flash_erase` of the partition |
| 2 | `import_custom` | unpacks `/tmp/custom.tgz`, `/tmp/config.tgz`, copies `custom/config` |
| 3 | `min_free_kbytes=512`, `ulimit -s 1024`, `wmem_max=1M` | tuning for 64 MB of RAM |
| 4 | `driver/load_driver.sh` | all `.ko` + sensor/Wi-Fi GPIOs |
| 5 | `networkconf_convert.sh`, `setmac.sh`, `network.sh eth` | eth0 |
| 6 | `insmod atbm603x_comb_wifi.ko wifi_bt_comb=1` | the branch is chosen by the presence of the `.ko` file |
| 7 | `ln -s /dev/urandom /dev/random` | workaround for the lack of entropy |
| 8 | `telnetd -p 2360 &` | **open entrance, only the root password** |
| 9 | `cp bin/system_wapper /tmp/; /tmp/system_wapper &` | **vendor test access, see §5** |
| 10 | `[ -x config/init ] && config/init &` | ← **our hook**, not a vendor one |
| 11 | `[ -f config/debug ] && exit` | **vendor exit point before `ipcam`** |
| 12 | `lzma -d ipcam.lzma; /tmp/ipcam` | blocking start |
| 13 | after `ipcam` exits → `reboot` | if there is no `/tmp/upgrade.flag` |

Steps 8–9 come **before** the `debug` check, so both open entrances come up even
in debug mode. Step 10 is our insertion into the rebuilt `appfs`; everything else is
stock, verified by comparison with the `run.sh` extracted from an untouched dump.

### Driver load order and why it is so

```
insmod vmm.ko mmz=anonymous,0,0xA2580000,26624K anony=1   ← first: reserves video memory
GPIO 13 ← 0   (sensor in reset)
GPIO 47 ← 1   (Wi-Fi in reset)
insmod xbus_rpc.ko fn=rtthread_arc.bin fa=0xbff80000      ← brings up the ARC
GPIO 13 ← 1   (sensor released from reset)
GPIO 47 ← 0   (Wi-Fi released from reset)
insmod media_process.ko                                   ← MPP core
insmod isp.ko ; enc.ko ; jpeg.ko ; nna.ko ; motor.ko      ← depends=media_process
```

The sensor reset is deliberately spread around `xbus_rpc`: the sensor is held in reset while
the ARC coprocessor is being brought up, and released only afterwards — by the time of ISP initialisation
it is already out of reset and has stabilised its clocking.

`bgm.ko` (motion detection by comparing frames) lies in `driver/`, but **is not loaded**.
`ipcam` looks for it (`check_bgm_device`, API `FH_BGM_ADV_*`, 36 occurrences of `FH_BGM_` in the code)
and, not finding it, works without it — through software detection and the NPU.

---

## 3. How the application interacts with the drivers

### 3.1 API layers inside `ipcam`

Analysis of `libdsp.so` from the SDK showed that the `FH_*` wrappers are thin — behind them is an internal
layer. In `ipcam` itself three layers can be seen:

```
application logic (Tuya / ONVIF / RTSP / recording)
        │
        ├── FHAdv_*   — "advanced", application subsystems on top of MPP:
        │     FHAdv_Osd      (543 occurrences) — text/picture overlay
        │     FHAdv_MD       (229)           — motion detection
        │     FHAdv_Isp      (198)             — scene, day/night, IQ
        │     FHAdv_SmartDim (142)             — adaptive brightness
        │     FHAdv_SmartIR  (107)             — IR illumination
        │     FHAdv_MS       (56)            — sensor management (ProbeAndCreate)
        │     FHAdv_CD       (28)            — color detection
        │
        ├── FH_<module>_*  — the public MPP API:
        │     FH_SYS_*  (263)  — init, bind, video memory, registers
        │     FH_VENC_* (1092) — encoder channels, RC, stream
        │     FH_VPSS_* (612)  — scaling, crop, channels
        │     FH_AC_*          — audio (AI/AO, volume, algorithms)
        │     FH_BGM_*  (36)   — frame comparison for motion (hardware not brought up)
        │     API_ISP_*        — low-level ISP settings
        │
        └── ioctl/mmap on /dev/{media_process,isp,enc,jpeg,nna,vmm_*,i2c-0,motor-N}
```

Note what is **not** in the list: `FH_VI_*`. There is no video input as a separate MPP module on
this platform — MIPI reception and the ISP sit in one `isp.ko`, and then the frame goes
straight into VPSS. This came out of an occurrence count: `FH_VI_` — 0.

### 3.2 Linking the blocks: `FH_SYS_Bind*`

The pipeline is assembled not as a pipe where "each pulls from the previous one", but by explicit bindings in the kernel:

```
FH_SYS_BindVpu2Enc   VPU(VPSS) → H.264/H.265 encoder
FH_SYS_BindVpu2Bgm   VPU → background module (not used, bgm.ko not loaded)
FH_SYS_BindVpu2Nn    VPU → NPU (human detector, persondet.nbg)
FH_SYS_GetBindbyDest / UnBindbyDst / UnBindbySrc / UnBindByNnDst
```

That is, one processed VPSS frame fans out in hardware to three consumers:
the encoder, the background detector and the neural accelerator — without copying into userspace.

### 3.3 How a frame gets from the sensor to the stream

```
cv2003  ──MIPI 1 lane──►  MIPI receiver (in isp.ko)
   ▲                             │
   │ I2C /dev/i2c-0, 0x35        │  mipi_init: lane, rate code (reg. 0x28 = 9)
   │ reg. 16 bit / data 8 bit    ▼
   │ tables Sensor_Cfg_          ISP pipeline (isp.ko):
   │ CV2003_MIPI_1080P{15,20,25,30}   IPF → ISPP → statistics
   └─────────────────────────┐        AE/AWB from statistics (ispfb_get_stat)
                             │             │
          ISP interrupt     ◄──┘             ▼
          isp_interrupt (reg. 0x0004)   VPU/VPSS: scale, crop, flip/mirror
            bit 1 → frame ready             1920×1080 → 2560×1440 (upscale!)
            bit 2 → overflow                output addresses: reg. 0x1350/0x1354
                 │                              │
                 └─ vpu_hook_interrupt ────────┤
                        check_chan_status       │
                        (bits 20/21/22 of reg.0x030 — enabling channels 0/1/2)
                                                │
                                ┌───────────────┴──────────────┐
                                │ output mode (field +0x28c)   │
                                │  = 0  plain buffer in mmz    │
                                │  ≠ 0  ring buffer            │
                                └───────────────┬──────────────┘
                                                ▼
                          enc.ko / jpeg.ko: vpu_loopbuf_* take the frame
                                                │
                          FH_VENC_GetStream_Block ← NAL stream into userspace
                                                │
                     ┌──────────────┬───────────┴────────┬─────────────┐
                     ▼              ▼                    ▼             ▼
                  RTSP/RTP      Tuya cloud          SD recording    snapshot.cgi
                  ONVIF Media   (p2p, storage)      (/dev/mmcblk0p1) (jpeg.ko)
```

An important geometry detail: **the sensor delivers only 1080p**, and the 2560×1440 declared in
`config/ipcam.conf` (`venc_width0`/`venc_height0`) is obtained by upscaling in
VPSS. Confirmed both by the sensor register tables (all four modes are 1920×1080)
and by reading the ID over I2C on a live camera.

### 3.4 Video memory

```
0xA0000000  ─┬─ start of DDR (64 MB)
             │   kernel: mem=38400K (37.5 MiB)
0xA2580000  ─┼─ mmz: anonymous, 26624K (26 MiB)   ← vmm.ko parameter
0xA3F80000  ─┼─ tail ~0.5 MiB
0xA4000000  ─┴─ end
0xBFF80000      ARC firmware load window (fa=)  ← outside these 64 MiB
```

`0xA2580000` is exactly the `mem=38400K` boundary: video memory starts where kernel
memory ends. When changing `mem=`, `mmz=` must be recalculated, otherwise it either overlaps the
kernel or memory is lost.

The allocation inside `mmz` is done by the application through `FH_SYS_VmmAlloc*` (wrappers over
`/dev/vmm_userdev`), it maps it into itself through `FH_SYS_Mmap`/`MmapCached`, and gets the physical address for a
virtual one through `FH_SYS_VmmGetPaddr_ByVaddr`. Usage can be seen in
`/proc/driver/vmm`.

### 3.5 Driver debugging interface

The proprietary modules describe their commands themselves — this saves a lot of reverse engineering:

```sh
echo help > /proc/driver/enc ; dmesg | tail -40   # list of encoder commands
echo prt  > /proc/driver/enc ; dmesg | tail -40   # current parameters
echo help > /proc/driver/isp                      # same for the ISP
cat /proc/driver/isp                              # frame counters, input size
cat /proc/driver/vmm                              # video memory layout
cat /proc/driver/media_process                    # hardware version, PTS
cat /proc/driver/mipi                             # MIPI receiver counters
```

The drivers write MPP errors to `dmesg` in plain text, with the field name and the allowed
range. A separate trap: MPP return codes are **not errno** (`0x8009400a` etc.),
`strerror` on them prints nonsense.

### 3.6 Other peripheral paths

| Subsystem | Interface | How it works in stock |
|---|---|---|
| PTZ | `/dev/motor-0` (pan), `/dev/motor-1` (tilt) | `ipcam` — through ioctls (`MOTOR_SET_GPIO`, `MOTOR_CALL_POS`, …). GPIO: pan 38,37,42,41, tilt 0,1,2,3; analysis — README, "PTZ: the `motor.ko` driver". Travel: pan 8000, tilt 1200, home `4849,1003` |
| Audio | `/dev/rtxbus` → ARC | The codec is driven by the second core; `FH_AC_*` are requests to it. There is no ALSA or `/dev/dsp`. Stock: A-law 8 kHz, `ao_volume=100`; amplifier — GPIO 26. See 3.8 |
| NPU | `/dev/nna` | Runs `model/persondet.nbg` (Fullhan's own format, not VeriSilicon NBG; one class — person, input 512×288), receives frames through the `FH_SYS_BindVpu2Nn` binding |
| GPIO | **sysfs**, `/sys/class/gpio/GPIO<N>/value` | Not through `/dev/mem`. The directory name is `GPIO<N>`, not `gpio<N>`. `ipcam` assigns the numbers by model (`WS03T`) |
| IR-cut | GPIO 4 and 40 | 100 ms pulse, see 3.7 |
| IR and white light | PWM0 (GPIO 43) and PWM1 (GPIO 44), `/proc/driver/pwm` | 100 kHz PWM, see 3.7 |
| Watchdog | `/dev/watchdog` (misc 10:130) | The kernel **does not arm** it; `ipcam` itself opens and feeds it (`open watchdog`, `feed watchdog`). When stopping at `debug` the watchdog is not active |
| Sensors | `/dev/fh_sadc` (ADC), `/dev/fh_tsensor` (die temperature) | Photoresistor (`photoresistor_type=1`) — through SADC |
| SD card | `/dev/mmcblk0p1` | Does not mount it itself: sends `mount -t vfat …` through `system_wapper` |
| Crypto | `/dev/crypto`, plus AES in `media_process` | TLS to the Tuya cloud (`tuya_tls_connect`, mbedTLS) |
| ARC | `/dev/rtxbus` | Transport for requests to the second core. In `ipcam` only audio uses it (3.8); the kernel thread `[xbus-rx]` sits in `D` and gives a constant `loadavg ≈ 1.0` |

### 3.7 Light, IR illumination and IR-cut

Taken from decompilation of `ipcam` (analysis — `disasm/c/light_stock.c`). **Check on the
camera 2026-12-26: IR-cut confirmed** — after a pulse on GPIO 40 the frame turns red, after GPIO 4
the colour returns. **Both lamps confirmed** at 85 % together with PWM11: IR (with the filter removed)
floods the frame with magenta, white raises the brightness of nearby objects from ~48 to ~81. At 20 % the white one is
not visible in a lit room. Not verified: whether PWM11 at 85 % is needed, and the sensor's response to darkness
(in the light a stable 1800).

**Pins.** `p_platform_gpio_init` selects them by `product`; for `WS03T`:

| What | Pin | Setting in `/proc/driver/pinctrl` |
|---|---|---|
| IR-cut, "day" | GPIO 4 | `mux, GPIO4, GPIO4, 0` |
| IR-cut, "night" | GPIO 40 | `mux, GPIO40, GPIO40, 0` |
| IR lamp | PWM0 (GPIO 43) | `mux, PWM0, PWM0, 0` |
| white lamp | PWM1 (GPIO 44) | `mux, PWM1, PWM1, 0` |
| common brightness channel | PWM11 (GPIO 29 pad) | `mux, PWM11, PWM11, 1` |
| photoresistor | SADC, channel 1 | `mux, SADC_XAIN1, SADC_XAIN1, 0` |

**IR-cut** (`m_image_ircut_control`) is pulsed: one pin to 0, the other to 1 for 100 ms, then
it goes to 0 too. Day and white light — a pulse on GPIO 4, night with IR — on GPIO 40. `ircut_convert=1`
swaps the pins (ours is 0).

**Lamps** — a line into `/proc/driver/pwm`: `id,mask,duty_ns,period_ns,0,0,0,0`. Mask `2051`
(channels 0, 1, 11), period 10000 ns, `duty = brightness * 100`, 100 % is replaced by 99 %. With
`infraredlamp_level=1` / `whitelamp_level=1` (our case) brightness is direct, with 0 it is inverted.
PWM11 gets the brightness of whichever lamp is lit. IR at 85 %:

    0,2051,8500,10000,0,0,0,0
    1,2051,0,10000,0,0,0,0
    11,2051,8500,10000,0,0,0,0

`led_brightness_mode=1` — constant `max_led_brightness` (85). With 0 the `light_control` thread
moves the brightness by 1 every 100 ms within 20..100 according to exposure.

**Day/night** is decided by the `check_day_night` thread once a second. With `day_night_switch_type=0` and
`lamp_type=2` the source is the photoresistor: `ioctl(/dev/fh_sadc, 1, {channel, value})`, above 1500 —
day, below 1200 — night, between them the previous state. A change has to hold for
`img_ircut_delay` (5) checks. The value is taken raw, there is no correction for the camera's own lamp. `img_day_night_lux` has no effect: the function is a stub.
With `day_night_switch_type=1` or `lamp_type` 1, 3..5 `FHAdv_SmartIR` works instead of the sensor
(gain and the R/G, B/G ratios).

**The photoresistor on this camera was in use**, stock did not analyse the picture to choose between day and night.
The defaults in the code are different (`photoresistor_type=0` — GPIO 27 input, `day_night_switch_type=1` — SmartIR),
but the files override them: `hw.conf` sets `photoresistor_type=1` (ADC) and `photoresistor_level=0`
(higher means lighter), `ipcam.conf` — `day_night_switch_type=0`. The ADC is read in one place:
`p_image_checkcut_use_ae` (0x30c2cc) → 0x309bfc. The conclusion is drawn from the code and configs; the sensor's response
to darkness has not been verified live.

| Transition | Order |
|---|---|
| to night with IR | IR-cut → IR lamp, B/W, `_night_` profile, saturation 0 |
| to white light | IR-cut → pause → white lamp, colour, `_whitelight_` profile |
| to day | lamps go out, colour, day profile → IR-cut |

`lamp_type`: 0 — IR at night; 1 — white light at night; 2 (ours) — IR at night, and on an alarm white light
in colour, after it back to IR.

---

### 3.8 Audio: speaker and microphone

Taken from decompilation of `ipcam` and `xbus_rpc.ko` (analysis — `disasm/c/audio_stock.c`).
Our own implementation (`src/hal/hal_audio.c`) is written from this analysis and passed the `aoprobe` probe on the camera
(2026-12-27, 8 kHz). Clean to the ear (tone and the `online` prompt); 16 kHz not verified.

**Audio is not handled by Linux.** The SoC's built-in codec is driven by the second core — an ARC with RT-Thread
(`rtthread_arc.bin`). There is no ALSA or `/dev/dsp`, and no separate audio module either. `FH_AC_*` in `ipcam` are
wrappers of a dozen lines: they assemble a request and send it to the ARC through `/dev/rtxbus`. There is no external
codec: stock calls `FH_AC_Init`, not `FH_AC_Init_WithExternalCodec`.

Three layers of stock:

```
m_audio_*   logic: file playback, two-way talk, splitting into frames
p_audio_*   board: setup, volume, amplifier
FH_AC_*     request to the ARC
```

**Request.** `ioctl(fd, 0x20000000, buffer)`:

```
u32 how much we expect back   u16 space for the reply   u16 request length      ← header, 8 bytes
u32 command   s32 result   parameters...                                   ← body; lengths are counted from it
```

The driver puts the ARC reply over the body. The command is `0x01000000 | group << 18 | number`; the driver lets
group 1 requests through one at a time (`xbus_grp_lock`). Sending a frame and waiting for the end go without a
group — a long call does not lock out the others. Errors: `0x804f....` — transport (`0x804f0006` —
the ARC did not answer within the allotted time), `0x8013....` — audio; in `dmesg` — `xbus-rpc: ID=…,err=…`.

| Command | Number | Body after the "result" |
|---|---|---|
| `FH_AC_Init` | `0x01040004` | `{external codec: 0}` → `{physical address, size, output buffer size}` |
| `FH_AC_Set_Config` | `0x01040005` | `{type, rate, 16, 0, channel mask 1, 320, volume, 4}` |
| `FH_AC_AI_Enable` / `Disable` | `0x01040006` / `07` | — |
| `FH_AC_AO_Enable` / `Disable` | `0x01040008` / `0a` | — |
| `FH_AC_AO_SetVol` | `0x01040011` | analogue gain: 4, at volume 0 — 0 |
| `FH_AC_AO_SetDigitalVol` | `0x0104001c` | 1..100 |
| `FH_AC_AI_AO_SYNC_Enable` | `0x01040021` | — (capture and output at once) |
| `FH_AC_*_Algo_Param` | `0x01040022` | `{0x83 read / 4 write, AI=1 / AO=0, length}` + data |
| `FH_AC_AO_SendFrame` | `0x01008002` | `{length, physical address of the output buffer}` |
| `FH_AC_AO_WaitPlayComplete` | `0x01000003` | — |
| `FH_AC_AI_GetFrame…` | `0x01008000` | → `{length, physical address, timestamp}` |

Type in the config: 0 — microphone, 2 — speaker.

**Output order** (`FH_AC_Init` → `p_audio_output_start` → `…send_frame` → `…stop`):

1. `open("/dev/rtxbus")`, `ioctl(0x40000000)` — the driver enables the codec clocks
   (`ac_clk`, `acodec_pclk`, `acodec_mclk`).
2. `FH_AC_Init`: the ARC returns a shared memory area, it is mapped with `mmap` of the same descriptor
   (on live stock — `0xbfff5000`, `0x9000` bytes). **The tail of the area is the output buffer**, the start is capture.
3. Once: read the output processing parameters (234 bytes), zero the 16-bit field at
   offset 6, write them back. What this field is has not been established.
4. `AO_Disable`, `Set_Config` (speaker, 8000 or 16000 Hz, S16, mono, frame of 320 samples), `AO_Enable`.
5. Volume: analogue 4, digital — `ao_volume`.
6. **Amplifier: GPIO 26 to 0.** The polarity is `speaker_level` in `hw.conf` (ours is 0: enabled by zero).
7. Frame: copy PCM into the output buffer, `AO_SendFrame` with the length. The length is even and no larger than the buffer;
   stock sends exactly 640 bytes at a time (320 samples, 40 ms).
8. End: 100 ms pause, `AO_WaitPlayComplete`, then GPIO 26 to 1 and `AO_Disable`.

Stock reads a file and sends frames back to back without pauses — so `AO_SendFrame` itself waits for room in the queue.
This is a conclusion from the caller's code, the ARC itself has not been analysed.

**Voice prompts** — `/usr/app/voice/{en,zh,tone}/<name>`: raw A-law 8 kHz mono without a header
(`online`, `ding`, `doorbell`, `alarm0`, `wifi-connect-success`, …). Stock reads 320 bytes at a time,
expands them to PCM (`fh_g711A_2_pcm`) and sends. Output encoding type: 3 — A-law, 4 — µ-law, 5 — PCM.

**Talk** (audio from the cloud) goes the same way: `m_audio_output_send_frame` cuts the stream into the same
320-byte frames. While a file is playing, talk does not start, and vice versa.

**If capture is already running**, stock does not enable output separately: when starting the microphone it configures
both sides and calls `AI_AO_SYNC_Enable`, while `p_audio_output_start` only sets the volume and
switches the amplifier on. A separate `AO_Enable` is only when the microphone is off.

**Microphone** (verified with the `aiprobe` probe on the camera 2026-12-28, by ear — not). `AC_Init`, algorithm
table (`…0022`, AI=1), `AI_Disable`, `Set_Config` (type 0), `AO_Disable`, `Set_Config` (type 2),
`AI_AO_SYNC_Enable` (`…0021`), preamplifier `AI_MICIN_SetVol` (`0x01040010`) = 2, `AI_SetVol`
(`0x0104000f`) = volume × 0.23, i.e. 0..23, with `ai_volume=80` — 18. Up to 31 is accepted.
A frame is 320 samples both at 8 and at 16 kHz (stock takes only 8). The timestamp is the frame start in microseconds, the same clock
as video (`PTS_NOW` in `/proc/driver/vpu`), and it runs ahead of `CLOCK_MONOTONIC` by ~3.2 s. The first frame is a click up to
−3 dBFS.

The stock algorithm table is `g_ses_talk_param`, 117 words of 16 bits; the ARC keeps it until reboot. Switch words
found by the background noise in silence: 2 — noise reduction, 3 — AGC, 7 — low-pass filter. 0 and 1 change nothing
in silence; by elimination — echo cancellation, not verified directly.

**Closing.** Stock does not close `/dev/rtxbus` until exit. The driver itself reports the last close
to the ARC (`xbus_release`); what the ARC resets on that has not been analysed.

## 4. Network services and external interfaces

| Service | Port | Who starts it | Authentication |
|---|---|---|---|
| `telnetd` | TCP 2360 (**IPv6**, `:::2360`) | `run.sh`, step 8 | root password |
| `system_wapper` | **UDP 0.0.0.0:6789** | `run.sh`, step 9 | **none** |
| `thttpd` | TCP, port from the config | `ipcam` (`thttpd -d /usr/app/www/ -p %d -nos`) | per-CGI |
| RTSP/RTP | TCP/UDP | `ipcam`, own server | `NetWork.RTSP` |
| ONVIF | through `thttpd` → `/onvif/*` | `ipcam` (CGI backend) | `NetWork.OnvifPwdCheckout` |
| GB28181 | RTP/PS | `ipcam` (`gb_rtp_ps_video_tx`) | per the standard |
| Tuya cloud / P2P / LAN | outgoing + LAN discovery | `ipcam`, Tuya IoT SDK | device keys |
| UPnP/SSDP | UDP 1900 | `ipcam` (`tuya_ipc_upnp_thread`, miniSSDPD) | none |
| BLE | — | `ipcam` (`tuya_ble_data_proc`) + atbm603x | Tuya pairing |

`thttpd` serves `/usr/app/www` and executes three patterns as CGI:
`/cgi-bin/*|/onvif/*|/LAPI/*`. `cgi-bin/` holds `web.cgi` (web interface),
`snapshot.cgi` (JPEG frame), `proccgi`, `upgrade` and **`wagent`** — that very client of the
test hook. The ONVIF server is built from a separate vendor subproject (build paths in the binary:
`/mnt/hgfs/ecs/svn/onvif_server/…`, tinyxml, own `httpParser`) and linked into `ipcam`;
`www/onvif/*` are only entry points, all the logic is inside the application.

A check on a live camera in `debug` mode (with our hook killing `system_wapper`)
showed **a single** listening socket in the whole system: `tcp :::2360 → telnetd`.
`/proc/net/udp` and `udp6` are empty. Scanning from outside with `nmap` is useless — the camera
drops a mass scan, although `telnet` to 2360 connects normally at the same time.

---

## 5. `system_wapper`: the vendor's architectural hole

Analysed by disassembly (`appfs/bin/system_wapper`, 9.5 KB, uClibc, stripped).

```
ipcam ──"%s" (shell line)──► UDP 127.0.0.1:6789 ──► system_wapper ──► root shell
                                      ▲
                     any host on the LAN/Wi-Fi can send the same
```

How it works:

- listens on **UDP at `INADDR_ANY`**, `SO_REUSEADDR`;
- **no** authentication, encryption or source check;
- executes the command as root in two ways: `vfork` + `execl("/bin/sh","sh","-c",cmd)`
  (the reply is the exit code) or `popen(cmd,"r")` (the reply is the output, up to ~10 KB);
- the reply goes to the sender's address, synchronously or from a separate thread.

Why the vendor needs it: `ipcam` weighs ~6 MB, and `fork` from such a process is expensive — instead it
sends a ready shell line to a separate small process. Going through `wagent`: network
setup (`ifconfig`/`route`/DNS), Wi-Fi STA and AP (`wpa_supplicant`/`wpa_cli`/`hostapd`/
`udhcpd`, `iwpriv`), SD mounting, tmpfs for www, updating (`mv …; sync; rm -rf`),
`reboot`, `drop_caches`.

The hole is **not in the client but in the server**: `ipcam` itself knocks only on loopback, but the socket
is bound to `0.0.0.0`.

Conclusion for the project: by giving up `ipcam` we lose the only client of
`system_wapper` — so the service is thrown out entirely, there is nothing to lose. Everything `ipcam`
ran through wagent, our application does directly. OpenIPC has neither `system_wapper` nor
`telnetd :2360`.

---

## 6. Settings storage

```
mtd3 "config" (512K, JFFS2) → /tmp/etc/config                 ← the only writable partition
   .tag            integrity marker; without it run.sh does flash_erase!
   hw.conf         hardware: ptz_support, max_ptz_*_step, ptz_home_pos, …
   ipcam.conf      video (venc_*), audio, illumination, day/night
   ptz.conf        256 preset slots (empty), patrol
   custom/         ← symlink /tmp/etc/custom, import_custom puts things here
   debug           ← vendor flag "do not start ipcam" (absent in stock)
   init            ← our hook (not a vendor one)
```

The format is plain text `key=value` — ready-made hardware numbers, no need to take them off the board.
`ipcam` reads them at startup and hands them out to the subsystems; changes from the web interface and
from the Tuya cloud are written back into the same files.

The `data` partition (mtd4, 64K) is almost empty. `appfs` (mtd2) is a read-only SquashFS,
so the vendor keeps everything mutable in `config`, and copies executables into tmpfs
(`/tmp/ipcam`, `/tmp/system_wapper`, `/tmp/thttpd`).

---

## 7. Process and thread model

`ipcam` is one process with a large number of pthreads. Threads are created in three ways:
`pthread_create` directly, the SDK wrapper `fh_sys_create_thread`, the Tuya wrapper
`sys_os_create_thread`; plus a message pool (`messsage_deal_threadpool_*` — the vendor's
typo). From the names found in the binary these threads can be seen: `tcpTransSrvThread`,
`srvThread`, `mngThread`, `_ota_upgrade_thread`, `__thread_cloud_storage`,
`__thread_ai_detect_storage`, `tuya_ipc_upnp_thread`.

What this means for us: the "one monolith for everything" model means that the crash of any
subsystem brings down the whole camera — and `run.sh` counts on this, doing `reboot` after
`ipcam` exits (step 13). The watchdog is fed by the same process, so a hang of the feeding
thread also leads to a reboot. Our application is free of this coupling:
the `debug` exit point leaves the system without a watchdog and without auto-reboot.

---

## 8. Where we plug in

```
run.sh step 4:  drivers are up          ← used as is
run.sh step 5:  eth0 is up              ← used as is
run.sh step 6:  Wi-Fi driver loaded, but the interfaces are DOWN
                                      (ipcam brought up the association → we do it ourselves)
run.sh step 8:  telnetd :2360           ← removed in our entry point
run.sh step 9:  system_wapper           ← removed (killall in the config/init hook)
run.sh step 10: config/init &           ← OUR ENTRY POINT
run.sh step 11: exit on config/debug    ← ipcam does not start
```

What this gives in the current state (verified on a live camera): the `vmm`,
`xbus_rpc`, `media_process`, `isp`, `enc`, `jpeg`, `nna`, `motor`,
`atbm603x_comb_wifi` drivers are loaded; eth0 is up; the watchdog is not active; `ipcam` is not running;
the test hook does not listen; uptime is stable. Next, on top of these same stock modules
our own video pipeline is built (ROADMAP, stage 4).

The fundamental difference of our architecture from stock: instead of a monolith — a set of services
in `svc/` with the common core `ipcam-core`, hardware behind a HAL, no layer for executing commands
as root over the network, access over SSH with proper authentication.

---

## 9. What this picture still lacks

An honest list of blank spots, so that the scheme is not taken as complete:

- **LED GPIO numbers**. The motors (stock-firmware.md), light and IR-cut (3.7) have been taken, 13 (sensor reset) and 47
  (Wi-Fi) — from `load_driver.sh`.
- **ARC coprocessor**. The `/dev/rtxbus` transport and the audio commands are analysed (3.8) — from the side of
  `ipcam` and the driver. `rtthread_arc.bin` itself has not been analysed: what else it computes besides audio,
  and what it does when the bus is closed, is unknown.
- **Internals of the Tuya cloud**: P2P, the `tuya_ipc_*` protocol, the cloud storage
  format. Deliberately not analysed — we are giving up Tuya.
- **LAPI** (`www/LAPI`, empty directory + CGI pattern) — purpose not established.
  Looks like a Dahua/Hikvision style API for NVR integration.
- **`FHAdv_Osd`** (543 occurrences — the largest subsystem after VENC) has been analysed
  only by names; how exactly the OSD gets into the frame has not been traced.
- **Audio path at the hardware level**: `FH_AC_*` have been found, but which codec is soldered on and how
  it is connected (`FH_AC_Init_WithExternalCodec` hints at an external one) — not checked.

---

## Sources

Everything in this document was obtained from:

- `dump/full.bin` (8 MB, CRC32 `afa92601`) and the unpacked partitions `dump/appfs/`,
  `dump/config/`, `dump/kx/`;
- `dump/appfs/run.sh`, `driver/load_driver.sh` — compared with the copy from an untouched dump;
- `custom/app/doc/disasm/ipcam-stock.bin` + `.txt` (11951 functions), `isp.ko`, `enc.ko`,
  `media_process.ko`, `xbus_rpc.ko`;
- `strings`/`readelf`/`modinfo` on the stock binaries and modules;
- measurements on a live camera through `telnet :2360` and UART (`/proc`, `lsmod`, `netstat`,
  `/proc/driver/*`), 2026-12-20…21.

Details on each point are in [stock-firmware.md](../../../doc/stock-firmware.md) and
[fullhan-api.md](fullhan-api.md). How our application is built to replace the stock one is
in the companion document [own-architecture.md](own-architecture.md).
