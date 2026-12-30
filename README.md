**English** | [Русский](README.ru.md)

# Your own application on ST426 and ST515 cameras (Fullhan FH8852V201)

An open replacement for the vendor application on two inexpensive SHIWOJIA pan-tilt cameras with Tuya firmware.
The camera works without a cloud or a phone app: it records video to the card, serves RTSP and is controlled from its own
page in a browser. Everything lives on the memory card: pull the card out and the camera is factory-stock again.

| | `st426` | `st515` |
|---|---|---|
| Photo | <img src="doc/cameras/img/cam1-floodlight.jpg" height="220" alt="st426"> | <img src="doc/cameras/img/cam2-dome.jpg" height="220" alt="st515"> |
| Model | 426-5M-TY-AG | ST-515-5M-TY-AG |
| Housing | with side floodlights | dome |
| Sold as | 8 MP | 5 MP |
| Actually | 2 MP (1080p) | 2 MP (1080p) |

The electronics and firmware of the two cameras are identical; the housing and the motor travel differ. What the shop promises and what is
actually inside: [doc/cameras](doc/cameras/README.md).

- [What works](#what-works)
- [How it works](#how-it-works)
- [What was done](#what-was-done)
- [How to reproduce](#how-to-reproduce)
- [What is where](#what-is-where)
- [Third-party code and vendor files](#third-party-code-and-vendor-files)
- [License](#license)

## What works

| | |
|---|---|
| Video | H.264, 1920×1080, 25 fps: recording to the card, RTSP, WebRTC in a browser |
| Web page | live video, archive, snapshots, settings, HTTP API; English and Russian |
| Detection | people (a neural network on the camera's accelerator) and motion, recording by events and zones |
| Pan-tilt | arrows on the page, presets |
| Light | IR, white light, IR-cut; automatic switching by the sensor in the dark is not verified |
| Audio | microphone and speaker |
| Network | Ethernet, Wi-Fi, first-time setup through the camera's access point, SSH, mDNS; HTTPS, ONVIF and MQTT with Home Assistant discovery (off by default; ONVIF is not yet checked with a real recorder or Home Assistant) |

What is missing: a second stream and privacy masks. The camera has been tested running continuously only in
short runs, not for days. The detailed list is in [ROADMAP.md](ROADMAP.md).

> **Without the card the factory firmware boots, and vendor access is open in it:** the `system_wapper` service
> executes commands from the network as root without a password. Do not keep such a camera on a shared network. When booting from the card
> this service is not there.

## How it works

```
power → U-Boot in flash → is there a boot.scr on the card?
             │
             ├─ yes → factory kernel from flash + own root FS from the card
             │         → custom/start.sh → kernel modules, network, SSH, web page, vrec
             │
             └─ no  → factory firmware, as shipped from the store
```

- **Only one line changes in flash** — `bootcmd` in the U-Boot settings. The vendor kernel and partitions stay.
- **The kernel and drivers are the factory ones.** There are no sources for the Fullhan video pipeline, so the application works with
  the vendor modules. They are extracted from a dump of your camera.
- **`vrec`** is the application itself: capture, encoding, recording, streams, detection, motors, light, audio.
- **Common code is separated from the hardware.** Everything that does not depend on the chip lives in the submodule
  [`core`](https://github.com/pollstar/ipcam-core); only the FH8852V201 layer is here.

More details — [own-architecture.md](custom/app/doc/own-architecture.md).

## What was done

1. **The flash was dumped** via the UART console and U-Boot. The dump showed that inside is a Fullhan FH8852V201, not
   a HiSilicon, as one might think judging by similar cameras.
2. **The factory firmware was analysed:** partitions, boot order, kernel modules, network, the vendor's service access.
   The result is [doc/stock-firmware.md](doc/stock-firmware.md) and
   [stock-architecture.md](custom/app/doc/stock-architecture.md).
3. **A way to boot from the SD card was found.** The chip's boot ROM does not boot from the card, so the fork is made in
   the U-Boot `bootcmd`: if there is a `boot.scr` on the card, own system, if not, the factory one.
4. **An own environment was built:** busybox, SSH, network, Wi-Fi, time, watchdog.
5. **The video driver protocol was reconstructed.** There is no documentation for it, and the versions of the open libraries and of the modules
   in the camera differ. Structures, calls and registers are collected in [fullhan-api.md](custom/app/doc/fullhan-api.md).
6. **The application was written** on top of the factory modules and the common `core` code.

## How to reproduce

You need a camera with the same chip, a USB-UART adapter, a microSD card and a PC with Linux and Docker. The full instructions with
commands are in [BUILD.md](BUILD.md). In short:

1. [Check that the camera is the same](BUILD.md#1-is-this-the-same-camera): the chip and product are visible in U-Boot.
2. [Take a full flash dump](BUILD.md#3-flash-dump) and keep it. It is both the source of the drivers and the only
   way back if something goes wrong.
3. [Build](BUILD.md#5-build) the application, the utilities and the root FS.
4. [Prepare the SD card](BUILD.md#7-sd-card) and put the MAC and access credentials of your camera on it.
5. [Boot from the card once](BUILD.md#8-first-boot-without-writing-to-flash) with a command in U-Boot. Nothing is written
   to flash in the process.
6. If everything works, [enable autoboot](BUILD.md#9-autoboot) by changing `bootcmd`.

> Until step 6 rolling back is easy: reboot the camera. Step 6 writes to the bootloader partition: if the write is interrupted,
> only a programmer and the dump will revive the camera. Everything you do with your camera is at your own risk.

## What is where

```
BUILD.md             step-by-step instructions: dump, build, SD card, boot, rollback
ROADMAP.md           work log: what is done, what is left, how bugs were tracked down
doc/
  cameras/           cameras: photos, the store's claims, actual specifications
  stock-firmware.md  reference: boot, partitions, modules, motors, sensor, toolchains
custom/
  app/               application: FH8852V201 hardware layer and its documentation (app/doc)
  boot/              booting from the SD card: boot.scr, root FS, bootcmd edit
  sd/                what goes onto the card: services and settings
  sensor/            cv2003 sensor registers
  tools/             build, card partitioning, deployment
core/                common camera code (ipcam-core submodule)
dump/                dump of your camera; you create it yourself, not in git
```

## Third-party code and vendor files

This is an independent project, not part of OpenIPC and not a build of its firmware. Only the toolchain, the Fullhan libraries
and the SDK headers come from there.

The repository contains no kernel modules, firmware, detection model or other vendor files: the scripts take them from the dump
of your camera. The Fullhan libraries and toolchain are downloaded from [OpenIPC](https://github.com/OpenIPC). The SDK
headers in [custom/app/sdk](custom/app/sdk/README.md) are taken from
[OpenIPC/openfullhan](https://github.com/OpenIPC/openfullhan). The camera photos belong to the seller.

## License

[GPL-3.0-or-later](LICENSE): anyone may use, study and change the project. If you distribute it, changed or not, including
as built firmware, you must do so under the same license and provide the source code.

The license does not cover what is not ours: the camera photos and the shop descriptions belong to the seller, the Fullhan SDK
headers to the vendor. Third-party libraries keep their own licenses.
