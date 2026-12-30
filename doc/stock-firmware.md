**English** | [Русский](stock-firmware.ru.md)

# Stock firmware and hardware: reference

What is known about the ST426 and ST515 cameras (Fullhan FH8852V201): boot, partitions, kernel modules, sensor, motors,
memory, toolchains. Obtained from the flash dump, the UART console and analysis of the binaries. Where to start, what the project does
and how to reproduce it — in the [README](../README.md) and [BUILD.md](../BUILD.md).

`dump/` in the text is a dump of your camera on your PC. It is not part of the repository.

- [Boot](#boot): U-Boot, partitions, the `bootcmd` fork, writing env
- [Root access](#root-access)
- [Application startup](#application-startup-appfs-usrapp): `run.sh`, `system_wapper`, watchdog
- [Stock kernel modules](#stock-kernel-modules-appfsdriver): motors, memory card, sensor
- [Hardware parameters from the stock `config`](#hardware-parameters-from-the-stock-config)
- [What the stock busybox lacks](#what-the-stock-busybox-lacks)
- [Toolchains and ABI](#toolchains-and-abi)
- [The old method: the `debug` file and the `config/init` hook](#the-old-method-the-debug-file-and-the-configinit-hook)

How the stock application is built — [stock-architecture.md](../custom/app/doc/stock-architecture.md),
driver interfaces — [fullhan-api.md](../custom/app/doc/fullhan-api.md).

## Boot

- **BootROM → U-Boot 2010.06** (Fullhan, build of 16.03.2026).
- `bootdelay=1`, autoboot **is interrupted** by pressing space or Ctrl+C (unlike cv610).
- The project's `bootcmd`: `fatload mmc 0:1 0xa1000000 boot.scr; source 0xa1000000; bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000`.
  The stock one was `bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000`
  (it is saved in `dump/mtd_uboot.bin` for rollback). The fork "card → own system, no card → stock"
  works by itself — see "The `bootcmd` fork" below.
- `bootupdate 3` at startup looks on the SD for the files `recovery.ini` and `WS03T.recovery`. `product=WS03T`.
  **Analysed from the U-Boot dump** (Ghidra, base `0xa07f7800`, function `bootupdate` @ `0xa0808d98`,
  SD branch @ `0xa0808a24`; analysis — `custom/app/doc/disasm/c/uboot_*.c`, outside git). This is **NOT
  a bootloader from the card but a NOR flash writer**. The outcome for our task — see below, "Booting
  from the card: why it is impossible".
- Kernel **Linux 4.9.129**, gcc 6.5 uclibc, `Machine: FH8852V201`, uImage (the kernel is xz-compressed).
- rootfs is an **initramfs built into the kernel** (busybox). There is no separate rootfs partition in flash,
  which is why `/etc/passwd` cannot be found in the dump directly.

### Startup chain

`/init -> sbin/init` (busybox 1.26.2 init) → `/etc/inittab`:
`::sysinit:/etc/init.d/rcS` and `ttyS0::respawn:/bin/login`. The line `::askfirst:-/bin/sh`
is commented out, there is no `getty` in the rootfs, `login` is a busybox applet. So with a normal boot
the UART will show only `login:` with an unknown password (workaround — "Normal boot with a shell" below).
`/etc/init.d/rcS`:

1. `hostname IPCam`, `mount -a` per `/etc/fstab`: proc, sysfs and **tmpfs on `/dev`, `/tmp`, `/var`**.
2. `S01udev`: `udevd -d` + `udevstart` create the nodes in the tmpfs `/dev` (mdev is not used);
   `S03network`: `lo` only.
3. **`mount -t squashfs /dev/mtdblock2 /usr/app`** — appfs is mounted directly from mtdblock
   (without loop), number 2 is correct only with the `mtdparts` from U-Boot (see below).
4. `/usr/app/run.sh &` (see "Application startup").

`/nfsroot` is an empty directory (a mount point for debugging over NFS, not used in the scripts).
The kernel has `squashfs`, `jffs2`, `vfat`, `nfs`, `devpts`; there is no `/proc/config.gz`.

> **Careful with `mtdparts` in a live shell.** Without `mtdparts=` in bootargs the kernel takes its own
> built-in layout: `bootstrap` 256K, `uboot-env` 64K, `uboot` 256K, `kernel` 4M,
> `rootfs` (truncated to 0x370000), `app` (disabled). Then `mtdblock2` is **not** appfs
> but a piece with U-Boot. To work with the partitions (mount appfs/config, write `debug`),
> you have to pass the standard one in bootargs
> `mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)`.

### Flash layout (`mtdparts`)

```
spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)
```

| Partition | Offset | Size | Contents |
|---|---|---|---|
| uboot  | `0x000000` | 256K  | Fullhan bootloader |
| kernel | `0x040000` | 2304K | uImage (Linux 4.9.129 + built-in initramfs) |
| appfs  | `0x280000` | 5056K | SquashFS (xz), mounted at `/usr/app` |
| config | `0x770000` | 512K  | JFFS2 (`mtdblock3`): Tuya settings, network, PTZ |
| data   | `0x7f0000` | 64K   | almost empty |

### Booting from the card via BootROM/`bootupdate` — why NOT this way (analysis)

The idea of "making the card bootable at the level of BootROM/the flash writer" was checked. It **cannot** be done —
analysis below. A working split "card → own system" is made differently, through the U-Boot env (`bootcmd`) —
see "The `bootcmd` fork" below.

**1. BootROM boots only from NOR flash.** On UART at startup: `ROM: Use nor flash`. BootROM
in hardware (the chip's strap pins, set at the factory) reads the primary bootloader from SPI NOR at
a fixed address and does not look for it on the SD. U-Boot itself cannot be moved to the card and started from
it — this is not configurable, and a BootROM dump would not help here (we cannot change it).

**2. `bootupdate 3` is a flash writer, not a bootloader from the card.** Analysed from the dump
(`dump/mtd_uboot.bin`, Ghidra, base `0xa07f7800`). The argument `3` is a bit mask: bit 0 —
network update (TFTP/BOOTP), bit 1 — update from SD. The SD branch (`bootupdate` @ `0xa0808d98`
→ `FUN_a0808a24` @ `0xa0808a24`):

- takes env `product` (=`WS03T`), looks on the SD (FAT, mmc 0:1 or 0:2) for the file `WS03T.recovery`
  (manual) or `WS03T.recovery.auto` (auto) and `recovery.ini` with the keys `config=1`/`custom=1`;
- the image starts with a **`HUFH`** header (0x220 bytes): signature, product name, string `flash`,
  string `uboot`, length, CRC, then the body under an XOR key (16 bytes @ `0xa0826d19`);
- having checked the CRC (`file check sum is invalid`), it **erases and rewrites NOR flash partitions**:
  `FUN_a0808184` = flash erase, `FUN_a0808904` = flash write in 64K blocks through the SPI flash
  vtable (`+0x14` write, `+0x18` erase). The partitions are those listed in `recovery.ini`.

That is, the mechanism **writes to flash and reboots** (`reset` at the end on success), and does not load
a kernel from the card into RAM. It cannot be used to "boot our own system from the card": it would replace stock
in flash for good (and this is a flash write — a risk of bricking), rather than give a temporary "with the card" mode.

**Verified by experiment.** The hypothesis "`Use nor flash` is the result of not finding it
on the card, slip in a card with a 2BL and it will boot from it" was disproved on live hardware. The 2BL image
(`dump/mtd_uboot.bin`, header `2BL*OABD`) was written RAW to the start of a separate SD (`dd ... seek=0`),
the card was inserted into the camera. On UART BootROM **immediately** prints `ROM: Use nor flash` and boots U-Boot
from NOR, ignoring the card (U-Boot sees it later: `SD: Ver:2.0 ... 125GB`). That is, BootROM does not look for
a primary bootloader on the SD at all; the choice of source is rigid (strap/mask ROM). The
"bootable card" path is closed. The flash and the working card were not affected by the test.

**Conclusion.** Neither BootROM, nor `bootupdate`, nor a 2BL card makes it possible to "boot from the card". A real
split "card → own system, no card → stock" is achievable only through the **U-Boot env (`bootcmd`)** —
the fork is there, before the kernel, where stock and our own system do not collide.

### U-Boot env layout (analysed from the dump)

- **env partition: 4 KB (`0x1000`) at offset `0x3f000`** inside the `uboot` partition (not 64K @ 0x40000 —
  that "uboot-env" is from the KERNEL's built-in layout; U-Boot's real `CONFIG_ENV_*` is different). The CRC matches
  exactly at size 0x1000 (`zlib.crc32` of the data after the 4-byte header).
- Format: `[crc32 LE, 4 bytes][key=value\0 key=value\0 ... \0\0][0xff padding up to 4K]`.
- Editing env = recompute the CRC and write the 4K block at `0x3f000`. Try it out in RAM through
  `setenv`/`run` over UART (without touching flash), but the final write is **NOT `saveenv`** (on this
  flash it silently does not write) but `flashcp` from Linux — see "Writing env to flash" below.
- Stock env:
  - `bootcmd=bootupdate 3;sf probe 0;sf read 0xa1000000 0x40000 0x240000;bootm 0xa1000000`
  - `bootargs=mem=38400K console=ttyS0,115200 quiet mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)`
  - `bootdelay=1`, `product=WS03T`, network ones (`ethaddr`/`ipaddr`/`serverip`), `phymode=RMII`.

Analyses: `custom/app/doc/disasm/c/uboot_bootupdate_annotated.c`, `uboot_sd_recovery.c` (outside git).

### The `bootcmd` fork: card → own system, no card → stock

The mechanism has been brought to working order and written to flash. After a reboot U-Boot itself reads our `bootcmd`
from env → `boot.scr` from the card → our initramfs → our environment (without the stock ipcam and vendor
holes). Without the card `fatload boot.scr` fails and the chain goes to pure stock. Verified over SSH:
with the card — `ipcam`/`system_wapper`/`telnetd` are NOT running, `appfs` is not mounted, `cmdline` is without
`quiet` (= booted through our `boot.scr`), our dropbear:22 and httpd:80 are working.

The built `boot.scr` (in the ROOT of the card, source — `custom/boot/boot.cmd`):

```
echo '=== ST426 boot.scr: karta -> svoe ==='
setenv bootargs 'mem=38400K console=ttyS0,115200 mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)'
sf probe 0
sf read 0xa1000000 0x40000 0x240000
fatload mmc 0:1 0xa2000000 uRamdisk_prod
bootm 0xa1000000 0xa2000000
```

**IMPORTANT about the `boot.scr` format:** this U-Boot **does NOT understand `#` comments** in a script
(`Unknown command '#'` aborts `source`) — there must be no comments in `boot.cmd`. And `&&`
is not supported (simple parser) — only `;`.

**The image for the "own system" branch is `uRamdisk_prod`** (on the card). Stock kernel from NOR + an external
initramfs from the card. Built from the extracted stock rootfs + a replaced `/etc/init.d/rcS`
(it mounts the card and runs `custom/start.sh` instead of the stock `run.sh`/`ipcam`; `/init`
is left as the stock busybox, so the inittab with `login` on ttyS0 is alive). Critical: the initramfs
must be compressed with **xz with a 1MiB dictionary** (`xz --check=crc32 --lzma2=preset=9e,dict=1MiB`), then
`mkimage -A arm -O linux -T ramdisk -C none`. The kernel of this image is **without CONFIG_RD_GZIP**
(gzip → `compression method gzip not configured`), and a large xz dictionary → `XZ decompressor
ran out of memory` + panic. All of this is done by
[custom/boot/build.sh](../custom/boot/build.sh).

What has been found out about this U-Boot's parser:

- the prompt is `U-Boot> `; autoboot is interrupted by a key within the `bootdelay=1` window (a working TX is needed!);
- the `U-Boot` one is simple (NOT hush): **no `if/then`, no `&&`, `$?` is not expanded**; commands are separated by `;`;
- **a failed command does NOT abort a `;` chain** — the next one is executed anyway (verified: `fatload`
  of a nonexistent file → the following `echo` ran);
- `fatls mmc 0:1` and `fatload mmc 0:1 <addr> <file>` read our card (FAT p1) — works;
- `source <addr>` on an invalid image fails safely (`Wrong image format`) and goes on;
- `mmcinfo`: the card is seen as `FH_MMC`, SD 2.0, 125 GB.

Hence the working construction (does NOT use `if`/`&&`, relies on "a failure does not break the chain"):

```
bootsd = fatload mmc 0:1 0xa1000000 boot.scr; source 0xa1000000
bootcmd = run bootsd; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000
```

- **card with `boot.scr`**: `fatload` ok → `source` executes the script → it loads its own kernel (`bootm`),
  and control does NOT return to stock;
- **no card / no `boot.scr`**: `fatload` fails, `source` on garbage fails, the chain reaches
  the stock `sf read`+`bootm` → **pure stock**.

Verified by a direct run of `run bc` without `boot.scr`: `Unable to read "boot.scr"` → `Wrong image
format` → `## Booting kernel ... Starting kernel` — it went to stock, as intended.

`boot.scr` is built on the host: `mkimage -A arm -O linux -T script -C none -a 0 -e 0 -d boot.cmd boot.scr`
(`u-boot-tools` is needed).

### Writing env to flash: the protection is in the U-Boot code, not a hardware WP#

`saveenv` from U-Boot **silently does not work**: it prints `Saving Environment... Erasing SPI flash...`
and returns the prompt, but writes nothing (U-Boot 2010 does not check the return code of erase).
`sf erase` fails with `SPI flash erase failed` at **any** address; `sf protect off` writes
the status register (`cmd:0x1, val:0x0`), but erase still does not go through. At first it looks like
a hardware WP# pin.

**In fact WP# is NOT active.** If it were, `config`/`appfs` could not be written from Linux, yet they
are (the jffs2 config is mounted rw, writing verified; `appfs`/`config` changed between dumps).
So the protection is **in the U-Boot code** (the `sf` command with `SW:WR, HW:RO`), not in hardware. From a running
Linux the `uboot` partition (`mtd0`) is written normally through mtd.

**How our `bootcmd` was written** (from Linux, NOT `saveenv`):

1. read `mtd0` (`base64 /dev/mtd0` over SSH, dropbear has no scp);
2. in the copy replace the env block `@0x3f000` (4K): body `key=value\0...\0\0` + `0xff` padding,
   recompute the CRC32 (LE, zlib) over the body, put it into the first 4 bytes. Everything outside the env block is byte for byte
   as it was (env shares the 64K block `0x30000` with U-Boot code, but that is rewritten with the same content);
3. upload to the camera and `flashcp -v mtd0_newenv.bin /dev/mtd0` — erase+write+verify, compare md5.

⚠️ `sf probe 0 0 0` (with mode arguments) **hangs U-Boot hard** — only `sf probe 0`.

**Rollback** to the stock boot: `flashcp` `dump/mtd_uboot.bin` back (stock env), or
the whole flash with a programmer from the full dump.

## Root access

The stock entry over UART is inconvenient: `/bin/login` hangs on `ttyS0` (`IPCam login:`), but the Tuya
application continuously spams the console, and the root password is unknown (for the hash see below).

**A working way is booting into a root shell through U-Boot** (nothing is written to flash, only env in RAM).
Interrupt autoboot (space) and run:

```
setenv bootargs mem=38400K console=ttyS0,115200 rdinit=/bin/sh mtdparts=spi0.0:256K(uboot),2304K(kernel),5056K(appfs),512K(config),64K(data)
sf probe 0
sf read 0xa1000000 0x40000 0x240000
bootm 0xa1000000
```

- Gives a root shell **without a password** and **without starting the Tuya application**.
- It has to be `rdinit=/bin/sh` — the usual `init=/bin/sh` does not work, because the rootfs
  is an initramfs (it has its own `/init -> sbin/init`).
- `mtdparts=` is the standard layout; without it the kernel takes its own and the `mtdblockN` numbers will not match
  (see "Startup chain"). With it the kernel prints `5 cmdlinepart partitions
  found`, `/proc/mtd` — `mtd0 uboot 0x40000`, `mtd1 kernel 0x240000`, `mtd2 appfs 0x4f0000`,
  `mtd3 config 0x80000`, `mtd4 data 0x10000` (erasesize 64K); `mtdblock2` mounts as
  squashfs, `mtdblock3` as jffs2 (contents = `dump/config/`).
- `/proc` and `/sys` are not mounted in such a shell (it starts before rcS) — mount them by hand:
  `mount -t proc proc /proc; mount -t sysfs sys /sys`.
- `/dev` has no `mtd*`: udev is not running, and the kernel has no `devtmpfs` (`No such device`).
  Create the nodes by hand: `mknod /dev/mtdblockN b 31 N`, `mknod /dev/mtdN c 90 $((2*N))`.
- The initramfs busybox has no `head` (and probably lacks other applets) — do not count on a full set.

### Normal boot with a shell (no password)

The initramfs lives in RAM and is writable, and `/bin/sh` with `rdinit=` is PID 1. So one can
boot into the rdinit shell (bootargs as above, with `mtdparts=`), fix inittab in memory and
hand control over to the standard init:

```
sed -i 's|^ttyS0::respawn:/bin/login|ttyS0::respawn:-/bin/sh|' /etc/inittab
grep ttyS0 /etc/inittab
exec /sbin/init
```

Do not mount anything before `exec`: rcS does everything from there (`mount -a`, udev, appfs, `run.sh`).
The boot proceeds normally, and UART will have a shell without a password. The flash is not changed: after a reboot
it is `login` again.

Root: `/bin`, `/sbin`, `/lib`, `/etc`, `/usr`, `/nfsroot`, `/init -> sbin/init`.
`/etc/passwd`: `root:x:0:0::/root:/bin/sh` (root is not locked). The root password hash (SHA-512)
is in the initramfs; it was not guessed with common passwords.
`telnetd -p 2360` is brought up by the application (the same password is needed).

## Application startup (`appfs`, `/usr/app`)

`run.sh` (entry point after rcS):

1. Mounts the JFFS2 config (`mtdblock3`) at `/tmp/etc/config`, formats it if corrupted.
   Then `import_custom` (a script in `bin/`): unpacks `/tmp/custom.tgz` and `/tmp/config.tgz`
   if present, and copies configs from `custom/config` into config. Runs nothing — it is not suitable as a hook
   for your own script.
2. `driver/load_driver.sh`: `insmod` of the Fullhan modules —
   `vmm` (mmz, video memory reservation), `xbus_rpc` + `rtthread_arc.bin` (ARC coprocessor),
   `media_process`, `isp`, `enc`, `jpeg`, `nna` (NPU), `motor` (PTZ). GPIO: sensor reset — 13, Wi-Fi — 47.
3. Network (`network.sh`), Wi-Fi (`insmod atbm603x_comb_wifi.ko`).
4. `telnetd -p 2360 &`, `system_wapper &` (copied to `/tmp` and started **before** the `debug` check,
   so it works in debug mode too). This is the vendor's service hook for test access, see the "`system_wapper`" section below.
   It does not import `reboot` or `/dev/watchdog` itself.
5. **If `/tmp/etc/config/debug` exists, it exits and the `ipcam` application is not started.**
   This is a standard entry point: by putting a `debug` file into the config partition one can stop
   before the vendor application, leaving the drivers, network and Wi-Fi up.
6. Otherwise it unpacks `ipcam.lzma` into `/tmp/ipcam` and runs it; after it exits — `reboot`.

### `system_wapper`: remote command execution without authentication

Analysed by disassembly (`appfs/bin/system_wapper`, 9.5 KB, uClibc, stripped).

- Listens on **UDP 6789 on all interfaces** (`INADDR_ANY`, `SO_REUSEADDR`).
- There is no authentication, encryption or source check.
- Executes the command from the packet as **root** in one of two ways:
  - `vfork` + `execl("/bin/sh", "sh", "-c", cmd)`, sends the exit code in reply;
  - `popen(cmd, "r")`, sends the output in reply (up to ~10 KB).
- Can execute a command synchronously or in a separate thread. The reply goes to the sender's address.

The vendor's purpose: a "system() wrapper". The only client is the vendor `ipcam`:
it sends a ready shell line to `127.0.0.1:6789` (format `"%s"`, the client's strings are marked
with the `wagent` prefix), and `system_wapper` executes it as root. This way an application of
~6 MB does without `fork` from its own process. `ipcam` itself knocks only on loopback —
the hole is not in the client but in the server: the socket is bound to `0.0.0.0`, so any host on the network
(LAN or Wi-Fi) can send the same command and get a root shell without a password.

What `ipcam` runs through wagent: network setup (`ifconfig`/`route`/DNS),
Wi-Fi STA and AP (`wpa_supplicant`/`wpa_cli`/`hostapd`/`udhcpd`, `iwpriv` tuning),
SD mounting (`mount -t vfat /dev/mmcblk0p1`), tmpfs for www, updating
(`mv ...;sync;rm -rf`), `reboot`, `drop_caches`.

The second open entrance: `telnetd -p 2360`, protected only by the root password.

The decision for this project: **we give up `ipcam` and bring up our own application.**
Then `system_wapper` has not a single client left, and it is thrown out entirely —
there is nothing to lose. In our own entry point (in place of the vendor `run.sh`):

- do not copy or run `system_wapper` (remove `cp .../system_wapper /tmp/`
  and `/tmp/system_wapper &`);
- remove `telnetd -p 2360 &` (if needed — own telnet/dropbear with proper authentication);
- all the commands `ipcam` sent through wagent our application calls directly
  (`system()`/`fork+exec` or straight in a script) — no intermediate layer is needed.

In our own boot from the card there is neither of the two: the stock `run.sh` is not executed.

Checking from a PC that the port is closed: `nmap -sU -p 6789 <camera IP>`.

### Watchdog

The `fh_wdt` driver is built into the kernel, the device is `/dev/watchdog` (misc 10:130). The kernel
itself **does not arm** it (in the `rdinit` shell the camera does not reboot). It is opened and fed by
the `ipcam` application (strings `open watchdog`, `feed watchdog`, `watchdog enabled, timeout=%d`).
So when stopping before `ipcam` (the `debug` file) the watchdog is not active; but if you open it
yourself, feed it by writing to `/dev/watchdog` or close it with magic close (`V`).

In our own boot the timer is armed and fed by `bin/wdog` ([`wdog.c`](../custom/app/src/plat/wdog.c)), a hung camera
is reset within ~35 s. To stop it on the fly — `kill -INT $(pidof wdog)`, to keep it from arming — the file `custom/etc/wdog.off`
on the card. After `kill -9` the camera will reset.

## Stock kernel modules (`appfs/driver/`)

All `.ko` are built for **Linux 4.9.129, `preempt mod_unload ARMv7 p2v8`** — vermagic must
match byte for byte, your own kernel of the same version and with the same configuration, otherwise `insmod`
will refuse. Licences: `vmm`, `xbus_rpc`, `motor` — GPL; `media_process`, `isp`, `enc`, `jpeg`,
`nna`, `bgm` — **Proprietary** (there will be no sources, only the ready binaries + their API through
Fullhan's `libmpp` analogue).

The load order is set in `driver/load_driver.sh` and
is determined by the dependencies (`depends=` from `.modinfo`):

```
vmm            depends=            — first: reserves video memory
  GPIO 13 ← 0  (sensor reset, held)
  GPIO 47 ← 1  (Wi-Fi reset)
xbus_rpc       depends=            — brings up the ARC coprocessor, loads rtthread_arc.bin into it
  GPIO 13 ← 1  (sensor released from reset)
  GPIO 47 ← 0  (Wi-Fi released from reset)
media_process  depends=xbus_rpc    — MPP core; all the others depend on it
isp            depends=media_process
enc            depends=media_process
jpeg           depends=media_process
nna            depends=media_process
motor          depends=
```

The sensor reset is deliberately spread around `xbus_rpc`: GPIO 13 is held at 0 while the
ARC coprocessor is being brought up, and released only afterwards — by the time of ISP initialisation the sensor is already
out of reset and has had time to stabilise its clocking.

### Purpose and parameters

| Module | Node / interface | Purpose | Load parameters |
|---|---|---|---|
| `vmm.ko` | `/dev/vmm_userdev`, `/dev/vmm_map`, proc entry `mmz` | **M**edia **M**emory **Z**one: contiguous physical memory for frames/streams, outside kernel management. Exports `fh_mmb_alloc`/`fh_mmb_free`, `mmz_map`, `mmz_flush_dcache_*` | **`mmz=anonymous,0,0xA2580000,26624K anony=1`**. Format (from `.modinfo`): `vmm=name,0,start,size,type,eqsize:[others]`. There is also `checkaddr:int`, not declared in the script |
| `xbus_rpc.ko` | `/dev/rtxbus` | Loader and RPC transport for the **second core — ARC** (`rtthread_arc.bin`, RT-Thread, "softcore V1.1.1 17.0.3(build 009)"). ARM↔ARC command bus through interrupts (`fh_pmu_arxc_kickoff`, `xbus_irq`, `xbus_intr_register_cb`) | **`fn=rtthread_arc.bin fa=0xbff80000`** (`fn` — file name, `fa` — load address). Also supports `timeout:uint`, `checkcrc:uint` (CRC32 check of the firmware), `policy:uint` (load policy), `rx_thread_prio:uint` |
| `media_process.ko` | `/dev/media_process` | Core of the media subsystem (MPP). Common services for all: clocking (`fh_clk_*`), memory allocation (`media_malloc`), object registration (`media_object_register`), IRQ dispatch (`media_get_irq_offset`), encoder rate control (`fh_fw_rc_*`), chip id (`fh_get_chip_info`), AES. **isp/enc/jpeg/nna/bgm depend on it** | none |
| `isp.ko` | `/dev/isp`, `/proc/driver/isp`, `/proc/driver/vpu`, `/proc/driver/pinctrl`, `/proc/driver/pwm`, `/proc/driver/clock` | ISP + reception from MIPI CSI (`mipi_proc_help`) + VPU. The path from sensor to YUV: auto exposure/white balance, statistics (`ispfb_get_stat`), recovery on failure (`isp_driver_reset_*`, `isp_driver_recover_hw_reg`) | `vpu_mode:string` (not set at insmod; commands — through `/proc/driver/vpu`, `echo help`) |
| `enc.ko` | `/dev/enc`, `/proc/driver/enc` | H.264/H.265 video encoder (`ENC_CORE`, `fh_register_hevc_callback`, VEU, `fh_rc_*` — rate control, GOP, QP) | `enc_mode:string` (likewise — through proc) |
| `jpeg.ko` | `/dev/jpeg`, `/proc/driver/jpeg` | Hardware JPEG encoder (snapshots, previews) | `jpeg_mode:string` |
| `nna.ko` | `/dev/nna` | **N**eural **N**etwork **A**ccelerator (NPU). Runs `model/persondet.nbg` — a human detector in Fullhan's own format (not VeriSilicon NBG) | `nna_mode:string` |
| `motor.ko` | `/dev/motor-0` (pan), `/dev/motor-1` (tilt) | PTZ stepper motors. Controlled by ioctls (see below). GPL, `author=wangyx@fullhan.com` | none |
| `bgm.ko` | `/dev/bgm` | **B**ack**g**round **M**odeling: comparison of a frame with a reference one for motion detection. Gaussian mixtures (`bgm_*GauAttr`) are in the code, but in FH8852V201 they are disabled by the block version. **Not loaded by stock** — `load_driver.sh` does not touch it, although `ipcam` looks for it (`check_bgm_device`, API `FH_BGM_ADV_*`) and, not finding it, works without it | `bgm_mode:string` |

#### PTZ: the `motor.ko` driver

Decompiled in full (`custom/tools/ghidra_decomp.sh dump/appfs/driver/motor.ko`), the `ipcam` numbers —
from `p_ptz_init` and neighbouring functions.

| ioctl | Data | What it does |
|---|---|---|
| `0x40106da1` SET_GPIO | 4 × int | winding pins, the order is the phase order |
| `0x40106da3` SET_DRV_CONFIG | enable, reverse, period ns, steps | start a travel; `enable=0` — stop. Period 100000..10000000 |
| `0x80046da5` GET_IS_MOVING | int | 1 — moving |
| `0x40046da6` SET_MAX_STEP | int | upper limit of the counter; **while not set it is 0, and the motor does not go up** |
| `0x80046da7` / `0x40046da9` | int | read / set the position counter |
| `0x40046da8` CALL_POS | int | go to a position |

- **Pins:** pan — GPIO **38, 37, 42, 41**; tilt — GPIO **0, 1, 2, 3**.
- **Speed:** period = 6.5 ms − 0.5 ms × speed. The stock 9 and 6 are 2 ms (pan) and 3.5 ms (tilt);
  stock does homing at 1.5 ms, it never goes faster.
- The travel is asynchronous, on a kernel timer; on arrival the driver itself de-energises the windings. The counter lives in the kernel and
  survives an application restart. There are no limit switches.
- Directions of a normally standing camera: the pan counter grows to the right, tilt — upwards.
- There is also a text `write()`, but it alone is not enough: the limit cannot be set through it. Its format is
  `22,g1,g2,g3,g4` (pins; 22 here is the command code, not a GPIO) and `0,enable,reverse,steps,period`.
- **While a motor is running, up to 40 % of frames are lost** (gaps of up to 0.17 s), after it stops it is 25 fps again at once.
  Looks like interference from the motors on MIPI; the cause is not proven.

Implementation: [`hal_ptz.c`](../custom/app/src/hal/hal_ptz.c), probe without `vrec` — `ptzprobe`
([`ptzprobe.c`](../custom/app/src/plat/ptzprobe.c)). Commands and presets — `ptz` in the HTTP API and the arrows on the web page.
If the camera stands upside down, `rotate=1` is needed in `vrec.conf`: it rotates the picture by 180° and swaps
the directions of both axes. The switch on the web page applies it on the fly, without restarting `vrec` (`hal_vi_rotate`);
together with other settings — with a restart, as before.

### Memory map (matches `mem=38400K` in bootargs)

```
0xA0000000  ─┬─ start of DDR
             │   kernel: mem=38400K (37.5 MiB)
0xA2580000  ─┼─ mmz: anonymous, 26624K (26 MiB)       ← vmm.ko parameter
0xA3F80000  ─┼─ (tail ~0.5 MiB)
0xA4000000  ─┴─ end of 64 MiB
0xBFF80000      ARC firmware load address (fa=)        ← a separate window, not in these 64 MiB
```

That is, `0xA2580000` is exactly the `mem=38400K` boundary: video memory starts where
kernel memory ends. **When changing `mem=` in bootargs be sure to recalculate `mmz=`**,
otherwise it either overlaps the kernel or memory is lost.

### Sensor

`appfs/sensor/` holds MIPI profiles (`*_mipi_attr.hex`, plus `_night_` and `_whitelight_`
variants) for four sensors: **cv2003**, gc2053, gc2063, gc2083 — one appfs for several
board revisions. There are no separate `libsns*.so`: the sensor drivers are **statically linked into
`ipcam`** (`cv2003_mipi_sensor_if`, `gc2053_mipi_sensor_if`, …), the version string is
`cv2003 20231011 1lane` (MIPI, one lane). Reset — GPIO 13, bus — `/dev/i2c-0`.

#### I2C access

The driver is the ordinary Linux `i2c-dev`, without ioctls of its own. `SensorDevice_Init(addr, mode)`:
`open("/dev/i2c-0", O_RDWR)` → `ioctl(I2C_TENBIT=0x0704, 0)` → `ioctl(I2C_SLAVE=0x0706, addr)`.
The exchange goes through `ioctl(I2C_RDWR=0x0707)` with two messages (write reg → read data).

| Parameter | Value |
|---|---|
| Bus | `/dev/i2c-0` |
| Address (7 bit) | **0x35**, alternate **0x36** (the firmware holds 8-bit `0x6a`/`0x6c`, the code divides by 2) |
| Register width | **16 bit**, high byte first |
| Data width | **8 bit** |
| Reset | GPIO 13 (low → pause → high, see `load_driver.sh`) |

`mode` in `SensorDevice_Init` encodes the widths: 0 = reg 8/data 8, 1 = reg 8/data 16,
**2 = reg 16/data 8** (the cv2003 mode), 3 = reg 16/data 16; with `mode > 3` `/dev/spi1`
is used instead of I2C. A write in mode 2 is a single 3-byte transfer:
`[reg_hi, reg_lo, data]`.

**Detection (`FHAdv_MS_sensor_ProbeAndCreate`).** The order of trying in the table
`@0x5b48d0`: `CV2003_MIPI` → `GC2083_MIPI` → `GC2063_MIPI` → `GC2053_MIPI`.
For cv2003 the probe goes over both addresses (0x35, then 0x36) and checks two ID registers:

```
reg 0x307a  ==  0x02  or  0x20     (pid1)
reg 0x3138  ==  0x03                (pid2)
```

The stock debug output is `addr=0x%x,pid1=%x,pid2=%x`. To check by hand from a shell
(after `insmod` of the drivers and releasing reset) you can do this:

```sh
i2cget -y 0 0x35 0x307a w   # if i2c-tools are present; otherwise — own utility on I2C_RDWR
```

#### Initialisation sequence

The register tables are linked into `ipcam` as `Sensor_Cfg_CV2003_MIPI_1080P{15,20,25,30}`
(208 bytes each = **52 pairs** `{u16 reg, u16 val}`, the last pair `{0x3000, 0x00}` —
stream stop/start). The mode table is `@0x5b8fb0`, stride 20 bytes:
id `0x201…0x204`, number of registers 52, pointer to the table, pointer to the geometry.

| Mode | id | Resolution | VTS (reg. 0x3021:0x3020) | 0x3025:0x3024 |
|---|---|---|---|---|
| 1080P15 | 0x201 | 1920×1080@15 | 2250 | 960 |
| 1080P20 | 0x202 | 1920×1080@20 | 2250 | 720 |
| 1080P25 | 0x203 | 1920×1080@25 | 2700 | 720 |
| 1080P30 | 0x204 | 1920×1080@30 | 2250 | 720 |

The geometry is stored in half-lines: the structure field (1125 for 15/20/30 fps, 1350 for 25)
is exactly half the value in the registers — it matches, the tables are read correctly.
The modes differ in only 16 registers out of 56 unique ones; the other 40 are the same in all
four tables. Differences: 0x3020/0x3021 (VTS), 0x3024/0x3025, 0x3030/0x3031, 0x3908,
plus the 15/20 fps pair uses block 0x303c–0x303f and 0x301c, and the 25/30 fps pair — 0x3034–0x3037
(identical values within each pair). 1080P25 and 1080P30 differ **only** in VTS
(0x3020/0x3021), 1080P15 and 1080P20 — only in 0x3024/0x3025.

Full dumps of all four tables are exported to
[custom/sensor/cv2003_regs.txt](../custom/sensor/cv2003_regs.txt).

#### Evidence: the stock firmware names the sensor itself

Captured from the stock `ipcam` at boot on a live camera — the firmware prints the
sensor it probes and detects:

```
try read sensor cv2003_mipi
try sensor CV2003_MIPI
addr=0x6a,pid1=2,pid2=3
ADV_ISP version:        V1.1.1 17.0.0(build 000)(g22deac8), build: 2022-12-16
detected sensor cv2003_mipi
...
addr=0x6a,pid1=2,pid2=3
cv2003 20231011 1lane
mipi version:           V1.1.1 17.0.0(build 000)(gc4201ac)
@@@@@@set format 0x203
```

- `detected sensor cv2003_mipi` — the firmware identifies the sensor as **CV2003**.
- `addr=0x6a` is the 7-bit I2C address `0x35`; `pid1=2, pid2=3` are the ID registers
  `0x307a`/`0x3138`, matching a direct I2C read of chip ID `0x2004` (`0x3003`/`0x3002`).
- `cv2003 20231011 1lane` — sensor driver build, MIPI one lane.
- `set format 0x203` = `FORMAT_1080P25`, i.e. a 1920×1080 input — not a 5 MP sensor.

The full boot log (individual identifiers redacted — serial number, MACs, Tuya
device id, UUID, keys and passwords) is attached: [stock-ipcam-boot.log](stock-ipcam-boot.log).

Register banks involved: `0x30xx` (timings, VTS/HTS, exposure/gain),
`0x31xx`, `0x33xx`, `0x34xx`, `0x35xx`, `0x36xx`, `0x38xx`, `0x39xx` (MIPI).
Mirror/flip is reg `0x3028` (bit 1 — flip, bit 0 — mirror; in the argument of stock `set_flipmirror` it is the other way round).
Together with it the ISP Bayer pattern changes: 0 without reflections, 2 with both.

### Other nodes `ipcam` opens

`/dev/fh_sadc` (ADC), `/dev/fh_tsensor` (die temperature sensor), `/dev/crypto`,
`/dev/spi1`, `/dev/atbm_ioctl` (Wi-Fi ATBM603x), `/dev/watchdog`, `/dev/mem`.

## Hardware parameters from the stock `config`

The `config` partition (JFFS2) stores the vendor settings as text — these are ready-made hardware
numbers, there is no need to take them off the board. The files are `hw.conf`, `ipcam.conf`, `ptz.conf`.

### PTZ — `hw.conf`, `ptz.conf`

| Key | `st426` | `st515` | What it is |
|---|---|---|---|
| `max_ptz_horizontal_step` | **8000** | **2770** | full pan travel in steps (measured on `st426`: ~8200 from stop to stop) |
| `max_ptz_vertical_step` | 1200 | 1200 | tilt travel; in fact the end stop is at ~1115, so the limit in the project is 1100 |
| `ptz_horizontal_speed` / `ptz_vertical_speed` | 9 / 6 | 9 / 6 | vendor speeds |
| `ptz_home_pos` | 4849,1003 | 1144,815 | stock home position (pan, tilt) |
| `ptz_horizontal_convert` / `ptz_vertical_convert` | 0 / 0 | 0 / **1** | direction inversion |
| `hardware_change_lamp_mode` | 0 | **1** | lamp mode; what it changes has not been analysed |
| `ptz_support` | 1 | 1 | the pan/tilt platform is present |

**The pan travel differs between the cameras, and there are no limit switches:** with another camera's value the motor hits the end stop. At startup
`start.local.sh` reads the `hw.conf` of its own camera and appends `ptz_pan_steps` and `ptz_tilt_steps` to `vrec.conf`
if they are not there yet. Therefore `vrec.conf` must not be moved from one camera to another.

There are 256 preset slots in `ptz.conf`, all empty; there is scheduled patrol (not our task).

### Video — `ipcam.conf`

The same on both cameras.

| Key | Value |
|---|---|
| `venc_width0` × `venc_height0` | **2560 × 1440** (4 MP), `venc_bitrate0=512` |
| `venc_width1` × `venc_height1` | 640 × 480, `venc_bitrate1=256` |
| `img_mirror`, `img_flip` | **1, 1** — the picture is flipped on both axes |
| `img_rotate` | 0 |

The cv2003 sensor gives only **1080p**, and 1440p in stock is an upscale (ISP input 1920×1080, confirmed
also by the frame spectrum). That is why our application writes 1080p.

### Audio and illumination

The hardware is there, and stock uses it (values of `st426`; the lamp, IR-cut and photoresistor keys on `st515` are the same):

```
audio_enable=1   aenc_type=4   aenc_samplerate=8000   ai_volume=80   ao_volume=100
lamp_type=2      infraredlamp_level=1   whitelamp_level=1   ircut_convert=0
photoresistor_type=1   photoresistor_level=0          ← there is a light sensor
led_brightness=40      max_led_brightness=85
img_day_night_lux=3    img_ircut_delay=5   img_day_night_mode=0
```

Stock considers the microphone, speaker, IR, white light and photoresistor installed. The light pins were taken
from `ipcam`: IR-cut — GPIO 4/40, IR — PWM0, white — PWM1, photoresistor — SADC, channel 1. Details —
[stock-architecture.md](../custom/app/doc/stock-architecture.md), section 3.7.

### How `ipcam` works with GPIO

Through `sysfs`, not through `/dev/mem`: the binary contains `/sys/class/gpio/export`,
`/sys/class/gpio/GPIO%d/value`, `/sys/class/gpio/GPIO%d/direction` (the directory name is
`GPIO<N>`, not `gpio<N>`). The motors are an exception: their pins are held by `motor.ko`.

## What the stock busybox lacks

Important for the entry point and `local_early`: they run
**before** `start.sh` puts in place its own busybox, that is, only with these utilities.

| Missing | Present |
|---|---|
| `cut`, `tr`, `head`, `readlink`, `iwconfig`, `fuser`, `id`, `base64`, `uudecode`, `md5sum`, `cksum`, `od`, `uname`, `uptime` | `awk`, `sed`, `grep`, `df`, `free`, `lsmod`, `dmesg`, `ifconfig`, `route`, `netstat`, `ps`, `date`, `insmod`, `mount`, `kill`, `killall`, `dd`, `printf`, `tftp`, `ftpget`, `udhcpc` |

Hence the rules for code that runs before our own busybox:

- the first word of `/proc/uptime` — builtin `read`, not `cut`;
- the process name — `cat /proc/N/comm` (truncated to 15 characters), not `readlink /proc/N/exe`;
- `ls -l /proc/N/exe` shows the link, but there is no `readlink` to read it with.

Also: there is nothing to upload a binary to the camera with over telnet (no `base64`/`uudecode`), and `tftp` from the camera
runs into NAT if the host is not in its subnet. The working way is to pull out the card and run `deploy.sh --local`.

## Toolchains and ABI

- **Toolchain.** One builds both the application and the utilities, the vendor one is needed only for kernel modules:

  | Task | What to build with |
  |---|---|
  | Application (video pipeline, Fullhan SDK) | `arm-openipc-linux-musleabi-` **soft-float**, gcc 13.3.0 + musl — [ready OpenIPC toolchain](https://github.com/openipc/firmware/releases/download/toolchain/toolchain.fullhan-fh8852v200.tgz), 97 MB |
  | Own utilities (busybox, dropbear, jsonfilter) | the same one, statically |
  | Kernel modules (if needed) | only the vendor `arm-fullhanv3-linux-uclibcgnueabi-gcc 6.5.0` — vermagic must match |

  Stock environment: rootfs on **uClibc 0.9.33.2** (classic, not uClibc-ng)
  (`/lib/libuClibc-0.9.33.2.so`, `ld-uClibc.so.0`), `libstdc++.so.6.0.22` (gcc 6.x),
  `libgcc_s`, `libatomic`; ABI — **ARMv7-A, hard-float (EABI5, VFPv4 + NEON)**, as with `ipcam`.
  The kernel is built with `gcc 6.5.0 (arm_multilib_uclibc_20200924)`.

  **But linking against stock is neither needed nor possible.** `readelf` on the files:

  ```
  ipcam (from bin/ipcam.lzma):  hard-float ABI, VFPv4, NEONv1, Tag_ABI_VFP_args: VFP registers
                              NEEDED: libpthread libm libdl librt libstdc++ libresolv libgcc_s libc.so.0
                              ← not a single MPP library: the SDK is linked statically
  19 OpenIPC libraries:         soft-float ABI, Tag_CPU_name: "ARM v4T"
  ```

  Mixing will not work: the linker answers `uses VFP register arguments, <obj> does not`, and the toolchain has
  no multilib (`-print-multi-lib` → `.;`). Therefore the application is built **entirely
  soft-float**, with musl from the OpenIPC toolchain, and does not depend on the stock rootfs.
  The OpenIPC toolchain requires GLIBC 2.38 — run it in the `ipcam-build:24.04` container
  (the host has 2.31, run directly it fails: `GLIBC_2.34 not found`).

  Downloading and building — [BUILD.md](../BUILD.md).

  **Linking with the SDK libraries has been verified:** a trial `FH_SYS_Init` + `libdsp.so` + `libvmm.so`
  give a working ARM binary (soft-float, `ld-musl-arm.so.1`), there is no `uses VFP register
  arguments` error. What came to light along the way:

  - the symbols are not distributed according to their names: `FH_SYS_Init` is in `libdsp.so`, `libvmm.so` provides
    only `FH_SYS_Vmm*`/`Mmap`, while `buffer_malloc_withname*` is again in `libvmm.so`.
    Look for a symbol in all the `.so` files (`readelf --dyn-syms`), set the `-l` order by hand:
    `libdsp.so` does not declare its dependencies in `NEEDED`;
  - the libraries require `libc.so.0` (uClibc), musl provides `libc.so` — covered by a symlink
    `libc.so.0 → libc.so`, exactly as OpenIPC does for Goke;
  - the OpenIPC package `uclibc-compat` (ABI wrappers over musl) is **not needed** for Fullhan — it is not
    in `fh8852v200_lite_defconfig`. If oddities with `stat`/`mmap` from the libraries show up
    on a live camera — look there.
- **SDK**: the video pipeline is the proprietary Fullhan FH8852 modules (Fullhan MPP, not HiSilicon `ot_*`/`mpp`).
  The API is taken from Fullhan headers/libraries or by reverse engineering the stock `.so` files from `appfs`/initramfs.

## The old method: the `debug` file and the `config/init` hook

The first entry point of the project. Not used now, it was replaced by the `bootcmd` fork: the fork leaves
neither `system_wapper` nor the vendor `telnetd` running, and for rollback it is enough to pull out the card.

The stock `run.sh` checks for a file in the config partition before starting `ipcam`:

```sh
if [ -f ${configdir}/debug ] ; then
	exit
fi
```

The check comes after the drivers, network, Wi-Fi, `telnetd` and `system_wapper`. With an empty `debug` file the camera
brings all of that up and does not start `ipcam`. It can be created from a root shell:

```
mkdir -p /tmp/etc/config
mount -t jffs2 /dev/mtdblock3 /tmp/etc/config
touch /tmp/etc/config/debug
sync; umount /tmp/etc/config
```

`.tag` must remain in config: without it `run.sh` considers the partition corrupted and erases it. To restore
the normal startup — delete `debug`.

To autostart own code, a call to `config/init` was inserted into the `run.sh` of the rebuilt appfs
([config-init.sh](../custom/config-init.sh)):

```sh
if [ -x ${configdir}/init ] ; then
    ${configdir}/init &
fi
```

Appfs is rebuilt with the same parameters as stock: `mksquashfs <tree> appfs_new.bin -comp xz -b 65536
-noappend -all-root`, the partition size is 5177344 bytes.

Useful things that came to light along the way:

- `loadavg` around 1.0 without load is the kernel thread `[xbus-rx]` (ARC coprocessor), this is as it should be;
- the stock `telnetd` listens on an IPv6 socket and is visible only in `/proc/net/tcp6`;
- `wlan0` stays `DOWN` without `ipcam`: it is `ipcam` that brings up the Wi-Fi network.
