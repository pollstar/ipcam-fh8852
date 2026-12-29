**English** | [Русский](BUILD.ru.md)

# How to reproduce: build and installation

The path from a factory camera to your own application. Follow the sections in order: nothing is written to the camera's
flash before section 9. What this project is, see [README.md](README.md); how the factory firmware is built, see
[doc/stock-firmware.md](doc/stock-firmware.md).

- [1. Is this the same camera](#1-is-this-the-same-camera)
- [2. What you will need](#2-what-you-will-need)
- [3. Flash dump](#3-flash-dump)
- [4. Sources and tools](#4-sources-and-tools)
- [5. Build](#5-build)
- [6. Access](#6-access)
- [7. SD card](#7-sd-card)
- [8. First boot, without writing to flash](#8-first-boot-without-writing-to-flash)
- [9. Autoboot](#9-autoboot)
- [10. Verification](#10-verification)
- [11. Updating over SSH](#11-updating-over-ssh)
- [12. Several cameras](#12-several-cameras)
- [13. Rollback](#13-rollback)
- [14. Common errors](#14-common-errors)

Commands on the PC are run from the repository root unless stated otherwise.

## 1. Is this the same camera

Shops sell different internals under the same name, so check the chip, not the sticker. Connect to the
UART (section 2), power the camera on and immediately press space: you have about a second to interrupt the boot. At the
`U-Boot>` prompt run:

```
chipinfo
printenv
```

| What | Expected |
|---|---|
| `chipinfo` | `plat_id 0x20102801`, `chip_id 0x8852a201` |
| `product` in `printenv` | `WS03T` |
| `mtdparts` in `bootargs` | `256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)` |

If the chip or the layout differs, do not go any further: the addresses and kernel modules will not fit.

## 2. What you will need

- **A USB-UART adapter** with levels that match the board (measure before connecting). Speed 115200, 8N1.
  All three lines are needed: GND, RX and TX; without TX you cannot interrupt the boot.
- **A microSD card.** The project has been tested with 128 GB. Its contents will be erased.
- **A Linux PC with Docker** that works without `sudo`. The project directory must be inside `$HOME`: only that
  is mounted into the container.
- **Preferably an SPI programmer** (for example, a CH341A): the only way to revive the camera if the bootloader
  is damaged.

```sh
sudo apt install git curl squashfs-tools u-boot-tools xz-utils cpio dosfstools fdisk parted python3
```

Any program will open the console, for example `picocom -b 115200 /dev/ttyUSB0`.

## 3. Flash dump

**Do not skip this step.** The drivers, root FS, detection model and MAC are taken from the dump, and it is the only thing that
will bring the camera back to life after a failed write.

Prepare the card. It needs an MBR table and FAT32: this U-Boot does not read exFAT. The card gets erased, so check the device
name with `lsblk`:

```sh
sudo parted -s /dev/sdX mklabel msdos mkpart primary fat32 1MiB 100%
sudo mkfs.vfat -F 32 -n DUMP /dev/sdX1
```

Insert the card into the camera, interrupt the boot and run in U-Boot:

```
sf probe 0
sf read 0xa1000000 0 0x800000
crc32 0xa1000000 0x800000
fatwrite mmc 0:1 0xa1000000 full.bin 0x800000
```

> Type exactly `sf probe 0`. With extra arguments the command hangs U-Boot.

Note down the `crc32` sum. Copy the file from the card to `dump/full.bin` and compare, then cut it into parts:

```sh
python3 -c "import zlib; print('%08x' % zlib.crc32(open('dump/full.bin','rb').read()))"

dd if=dump/full.bin of=dump/mtd_uboot.bin bs=1K count=256
dd if=dump/full.bin of=dump/mtd_appfs.bin bs=1K skip=2560 count=5056
unsquashfs -d dump/appfs dump/mtd_appfs.bin
```

Keep a copy of `full.bin` somewhere else too. `dump/` does not go into the repository, and you should not publish it: it contains
the MAC, Wi-Fi settings and the cloud binding.

## 4. Sources and tools

Two directories must sit side by side:

```
<a directory inside $HOME>/
  openipc_st426_8m/          this repository, together with core/
  openipc_v851se/
    firmware/                OpenIPC build: utility toolchain, busybox, dropbear, Docker image
    sdk/dl/                  source archives
```

```sh
git clone --recurse-submodules https://github.com/pollstar/openipc_st426_8m.git
mkdir -p openipc_v851se
git clone -b v851se https://github.com/pollstar/openipc_v851se.git openipc_v851se/firmware

# Docker image openipc-build:24.04 and the utility toolchain; the first time this takes long
openipc_v851se/firmware/build.sh

cd openipc_st426_8m
custom/tools/get_sources.sh         # archives of live555, mbedTLS, libsrtp and others
custom/tools/get_toolchain.sh       # application toolchain
custom/tools/get_sdk_libs.sh        # Fullhan libraries
```

There are two toolchains, and that is intentional: the application is built soft-float together with the Fullhan libraries, the utilities
hard-float. Why: [doc/stock-firmware.md](doc/stock-firmware.md#toolchains-and-abi).

## 5. Build

```sh
# libraries that go into the application
custom/tools/build_live555.sh       # RTSP
custom/tools/build_webrtc.sh        # WebRTC
custom/tools/build_aacenc.sh        # AAC for the microphone

# utilities for the card
custom/tools/build_static.sh        # busybox, dropbear
custom/tools/build_jsonfilter.sh    # needed by the HTTP API
custom/tools/build_mdnsd.sh         # http://<camera name>.local

# vendor files from dump/appfs
custom/tools/get_drivers.sh         # kernel modules, ARC firmware, Wi-Fi
custom/tools/get_model.sh           # person detection model
custom/tools/get_sensor.sh          # factory picture profiles
custom/tools/get_voices.sh          # voice prompts: en, zh or tone

# the application itself
custom/tools/build.sh

# boot files: boot.scr and uRamdisk_prod
python3 custom/boot/get_rootfs.py dump/full.bin rootfs
custom/boot/build.sh rootfs custom/boot/out
```

Everything except `build.sh` is done once. The result is in `custom/app/out/sd/custom/` and `custom/boot/out/`.

`get_drivers.sh` verifies the checksums. If they do not match, your camera has a different firmware version, and the modules
may behave differently.

What is included in the application is shown by `custom/tools/build.sh core-info`, the `FEAT_*` keys are in
[custom/app/board.mk](custom/app/board.mk). `custom/tools/build.sh clean` removes only the object files and `vrec`.

## 6. Access

Do this before laying out the card: without a key or a password you will not be able to get into the camera later. The user is `admin`, at
least one method is needed.

```sh
# key
ssh-keygen -t ed25519 -f ~/.ssh/ipcam
cp ~/.ssh/ipcam.pub custom/sd/etc/authorized_keys

# password: put the resulting hash into shadow.add
cp custom/sd/etc/shadow.add.sample custom/sd/etc/shadow.add
openssl passwd -6
```

Both files are in `.gitignore`. An alias for `~/.ssh/config`, used in the commands below:

```
Host st426
    HostName <camera address>
    User admin
    IdentityFile ~/.ssh/ipcam
    IdentitiesOnly yes
```

## 7. SD card

> **`mksd.sh` erases the whole card.** Check the device name with `lsblk`.

```sh
sudo custom/tools/mksd.sh /dev/sdX
```

The script creates two FAT32 partitions: `CAMSYS` (system, 1 GiB) and `CAMREC` (recordings), and lays out `custom/`.
Mount `CAMSYS` and finish by hand:

1. Copy `custom/boot/out/boot.scr` and `custom/boot/out/uRamdisk_prod` to the **root** of the partition.
2. In `custom/etc/net.conf` enter your camera's `MAC` and a name in `HOSTNAME`. The factory MAC is found out on the
   camera, the command is in section 8. Until it is set, the camera will get a new address on every boot. Wi-Fi, time zone and ports are here too; all keys are in
   [net.conf.sample](https://github.com/pollstar/ipcam-core/blob/master/runtime/etc/net.conf.sample).
3. Create `custom/app/vrec.conf` with the line `rtsp_auth=name:password`. Without it the RTSP stream is open to everyone on the network. If
   the camera hangs upside down, add `rotate=1`.

The camera takes the motor travel from its factory settings by itself.

Running `mksd.sh` again saves the previous system partition into `custom/app/out/sd_backup/`, but puts the files from the
repository over it on the card: items 1 and 2 will have to be repeated. To update the files on a removed card without repartitioning:
`custom/tools/deploy.sh --local <CAMSYS mount point>/custom`. `net.conf` gets replaced as well in that case.

## 8. First boot, without writing to flash

Insert the card, connect the network with a cable, interrupt the boot and run in U-Boot:

```
fatload mmc 0:1 0xa1000000 boot.scr
source 0xa1000000
```

The camera will boot its own environment once: after a reboot the factory firmware starts again. The line
`ST426 OWN rcS` will appear in the console. Look up the camera's address in your router.

On the very first start SSH may stay silent for about two minutes: the kernel is gathering random numbers. This is not a hang.

Find out the factory MAC and enter it into `MAC=` in the file `/mnt/sdcard/custom/etc/net.conf`:

```sh
ssh st426 'mkdir -p /tmp/f; mount -t jffs2 -o ro /dev/mtdblock3 /tmp/f; grep ^mac= /tmp/f/mac.conf; umount /tmp/f'
```

Go through the [verification](#10-verification). Do not move on to the next section until it passes.

## 9. Autoboot

For the camera to choose the card by itself, `bootcmd` in the U-Boot settings has to be changed once.

> **Dangerous operation.** The write goes into the bootloader partition. If it is interrupted, only a programmer will revive the camera.
> Make sure the dump of this camera is saved and the power supply is reliable. The `saveenv` command in U-Boot will not help: it silently
> writes nothing.

The camera must be booted from the card, as in section 8.

```sh
# read the bootloader partition and prepare a new one
ssh st426 '/tmp/bin/base64 /dev/mtd0' | base64 -d > mtd0.bin
cmp mtd0.bin dump/mtd_uboot.bin              # must match, otherwise find out why
python3 custom/boot/write_env.py mtd0.bin \
  'fatload mmc 0:1 0xa1000000 boot.scr; source 0xa1000000; bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000' \
  mtd0_new.bin
stat -c '%s %n' mtd0.bin mtd0_new.bin        # both exactly 262144 bytes, otherwise do not continue

# upload and compare: the sums must match
base64 mtd0_new.bin | ssh st426 'base64 -d > /tmp/mtd0_new.bin'
md5sum mtd0_new.bin; ssh st426 'md5sum /tmp/mtd0_new.bin'

# write; do not cut the power
ssh st426 'flashcp -v /tmp/mtd0_new.bin /dev/mtd0'
```

Reboot the camera: with the card your own environment must come up, without the card the factory one. How the fork works is in
[custom/boot/README.md](custom/boot/README.md).

## 10. Verification

```sh
md5sum custom/app/out/sd/custom/app/vrec
ssh st426 'md5sum /mnt/sdcard/custom/app/vrec; tail -20 /tmp/app.log; cat /tmp/vrec.json'
```

The sums must match, `vrec.json` must contain `"state":"running"` and `fps` around 25.

- page: `http://<HOSTNAME>.local/` or at the camera's address;
- stream: `rtsp://name:password@<camera address>/stream`;
- the page shows live video, the arrows turn the camera, recordings appear in the archive.

To stop and start the application (stopping takes about 6 s):

```sh
ssh st426 'sh /mnt/sdcard/custom/app/run.sh stop'
ssh st426 '. ~/.profile; sh /mnt/sdcard/custom/app/run.sh restart'
```

Do not kill `vrec` and `wdog` with `kill -9`: without `wdog` the camera will reboot in about 35 s.

## 11. Updating over SSH

```sh
custom/tools/build.sh
custom/tools/deploy.sh -r admin@st426 app/vrec                 # application only
custom/tools/deploy.sh admin@st426 svc/wifi.sh start.local.sh  # individual files
custom/tools/deploy.sh admin@st426                             # everything
```

Paths are given relative to `custom/` on the card. `-r` restarts the application: recording and viewing are interrupted
for a few seconds. Changes to `start.sh`, `start.local.sh`, `wdog` and drivers take effect after a
reboot.

`etc/net.conf` and `etc/authorized_keys` that already exist on the camera are not touched by a full upload. To replace
them, name the file explicitly. `etc/shadow.add` (password) is always replaced.

`scp` does not work with the camera; a single file is transferred like this: `ssh st426 'cat > /path' < file`.

**Editing the common code.** Build with a working copy of `ipcam-core`: `CORE=$HOME/ipcam-core custom/tools/build.sh`.
To move to a new version of the submodule: `git submodule update --remote core`, then commit `core`.

## 12. Several cameras

One build serves both `st426` and `st515`: the same `vrec`, drivers, `boot.scr` and `uRamdisk_prod`. What is specific to each camera is only
on the card:

| File in `custom/` on the card | What is specific |
|---|---|
| `etc/net.conf` | `MAC`, `HOSTNAME`, Wi-Fi |
| `etc/authorized_keys` | login key |
| `app/vrec.conf` | motor travel, `rotate`, RTSP password |

> **Do not copy `vrec.conf` from one camera to another.** Horizontal travel is 8000 steps on `st426` and 2770 on `st515`, and there are
> no limit switches: with someone else's value the motor slams into the end stop. With the same `MAC` two cameras will get one address.

## 13. Rollback

| What happened | What to do |
|---|---|
| A new `vrec` build does not work | go back to the previous commit, `git submodule update --init core`, build, upload `app/vrec` |
| Your own environment does not start | create the file `custom/disable` on the card: `start.sh` will not run. There is then no network or SSH either, access is only via UART |
| You need the factory firmware | power the camera off and pull out the card. Vendor access is open in it, do not leave such a camera on a shared network |
| Restore the factory `bootcmd` | write `dump/mtd_uboot.bin` with `flashcp`, as in section 9 |
| The camera does not boot at all | a programmer and a full dump of **this** camera |

## 14. Common errors

The scripts print their messages in Russian for now, so they are quoted as is, with a translation.

| Message or symptom | Cause |
|---|---|
| `GLIBC_2.34 not found` | the compiler was run on the host; build via `custom/tools/build.sh` |
| `нет образа openipc-build:24.04` (no image) | build the image, section 4 |
| `не найден ipcam-core` (not found) | `git submodule update --init core` or set `CORE=<path>` |
| `не найден openipc_v851se` (not found) | the neighbouring directory from section 4 is missing; for another location use `V851=<path>` |
| `нет live555 в …`, `нет mbedTLS и libsrtp в …` (missing) | `build_live555.sh`, `build_webrtc.sh` have not been run |
| `uses VFP register arguments` | a hard-float library got into `vrec` |
| `нет bin/jsonfilter в источниках` (missing from the sources) | `build_jsonfilter.sh` has not been run |
| After booting from a new card SSH is silent for about 2 minutes | normal only the first time: the kernel is gathering entropy |
