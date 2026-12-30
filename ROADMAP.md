**English** | [Русский](ROADMAP.ru.md)

# ROADMAP — ST426-8M (Fullhan FH8852V201)

Working plan and progress notes. Facts about the hardware, flash layout and access methods are
in [README.md](README.md); no need to duplicate them here, only link to them.

Legend: ☐ not started · ◑ in progress · ✅ done.

---

## Stage 0 — Flash dump ✅

- [x] Catch U-Boot over UART, interrupt autoboot (space/Ctrl+C, `bootdelay=1`).
- [x] Identify the SoC (`chipinfo` → **Fullhan FH8852V201**, not cv610), flash (`sf probe` → NOR 8 MB), RAM, layout (`printenv`).
- [x] Prepare the SD card (MBR + FAT32; U-Boot does not read exFAT).
- [x] Take a full dump: `sf read 0xa1000000 0 0x800000` → `fatwrite mmc 0:1 ... full.bin 0x800000`.
- [x] Check integrity: `crc32` before writing and after `fatload` matched (`afa92601`).
- [x] Copy to the PC → `dump/full.bin` (+ `SHA256SUMS`).

Result: see doc/stock-firmware.md → "Flash layout", BUILD.md → "Flash dump".

## Stage 1 — Stock firmware analysis ✅ — one optional item remains

- [x] Split the dump according to `mtdparts` → `dump/mtd_*.bin`.
- [x] Unpack `appfs` (SquashFS/xz) → `dump/appfs/`, `config` (JFFS2) → `dump/config/`.
- [x] Find the application launch point: `appfs/run.sh` (analyzed in doc/stock-firmware.md → "Application startup").
- [x] Get root access: `rdinit=/bin/sh` in bootargs (doc/stock-firmware.md → "Root access").
- [x] Extract `/etc/passwd` and the root hash (`dump/shadow_root.txt`).
- [x] Determine the rootfs libc: **uClibc 0.9.33.2**, armhf (VFPv4/NEON), libstdc++ gcc 6.x (doc/stock-firmware.md → "Toolchains and ABI").
- [x] Examine `/etc/init.d/rcS`, `/init`, `/nfsroot`: the full startup chain up to `run.sh` (doc/stock-firmware.md → "Startup chain").
- [x] Understand how `appfs` is mounted: `mount -t squashfs /dev/mtdblock2 /usr/app` in rcS. In a live shell without `mtdparts=` the layout differs — mtdblock2 ≠ appfs!
- [x] Find out who holds the watchdog: `fh_wdt` is built in, only `ipcam` arms and feeds it (doc/stock-firmware.md → "Watchdog").
- [x] Boot into an rdinit shell with `mtdparts=` and check `/proc/mtd`: the standard 5 partitions, appfs (squashfs) and config (jffs2) mount; `/dev/mtd*` nodes via `mknod` (doc/stock-firmware.md → "Root access").
- [x] List and purpose of the stock `.ko` modules (vmm/xbus_rpc/media_process/isp/enc/jpeg/nna/motor) and their load
      parameters: `.modinfo` analyzed (vermagic 4.9.129, dependencies, parm), dev/proc nodes, the `mmz`
      memory map (doc/stock-firmware.md → "Stock kernel modules"). Found `bgm.ko` (motion detection), which stock does not load.
- [x] Sensor: cv2003 confirmed (`cv2003 20231011 1lane`), IQ is `sensor/cv2003_mipi*_attr.hex`,
      there is no separate `libsns` (linked into `ipcam`), bus `/dev/i2c-0`, reset GPIO 13.
- [x] Sensor: the I2C address and the initialization register sequence taken from `ipcam`:
      `/dev/i2c-0`, slave 0x35 (fallback 0x36), reg 16 bits / data 8 bits, ID registers
      0x307a (0x02/0x20) and 0x3138 (0x03); four tables of 52 pairs for 1080P15/20/25/30
      exported to `custom/sensor/cv2003_regs.txt` (doc/stock-firmware.md → "Sensor").
- [ ] (Opt.) Crack the root password from the hash — needs `john`/`hashcat` (not installed; give the install command).

## Stage 2 — Entry point without rebuilding the firmware ✅ — method replaced on 2026-12-26

> **Not done the way it was planned.** The entry point via the `debug` file and the `config/init` hook worked,
> but on 2026-12-26 it was replaced by a fork in `bootcmd`: `boot.scr` and our own initramfs are loaded from the
> SD card (`custom/boot/`, doc/stock-firmware.md → "The `bootcmd` fork"). The hook has been removed from the config partition; the items below are
> the history of the old method.

- [x] Test the hypothesis: the `debug` file in the config partition (`/tmp/etc/config/debug`) stops `run.sh` before `ipcam`.
  Confirmed statically on the **stock** `run.sh` (taken from the `appfs` slice in `full.bin`, SHA-256 matches
  `mtd_appfs.bin`): the block `if [ -f ${configdir}/debug ] ; then exit; fi` is the vendor's, located after
  drivers/network/Wi-Fi and before `ipcam`. The file is only read (`access()` in the NVR discovery of `ipcam`),
  never created or deleted; it was not present in the stock config (doc/stock-firmware.md → "The `debug` file").
- [x] Write `debug` to the JFFS2 config partition without touching anything else: from an rdinit shell (`mount` mtdblock3 → `touch debug` → `sync` → `umount`); after remounting the file is there, `.tag` is intact, 268K of 512K used (doc/stock-firmware.md → "The debug file").
- [x] Make sure that after this the drivers, network and Wi-Fi come up and the Tuya application does not start.
  Verified on a live camera over telnet (stage 3 gave access, the rdinit shell was not needed): `ipcam`
  is not in `ps`, `/tmp/ipcam` is not unpacked; all 9 stock modules in `lsmod`; `eth0` UP with an address and
  gateway; `/dev/watchdog` not opened by anyone; uptime ~34 min without reboots. Wi-Fi only partially:
  the driver and interfaces are there, but `wlan0` is DOWN (`ipcam` was the one doing the association) — bring it up by our own
  means at stage 3/4. Bonus: `netstat -lnp` shows a single listener, `telnetd :::2360`,
  UDP 6789 is closed (the hook kills `system_wapper`). Details are in doc/stock-firmware.md → "The `debug` file".
- [x] Work out what starts before the `debug` check: `import_custom` only copies configs (it is not a hook),
  `system_wapper` is the vendor's network helper that executes commands; it does not touch `reboot`/watchdog.
- [x] Hang the autostart of our own script there: the hook `[ -x ${configdir}/init ] && ${configdir}/init &`
  is spliced into `run.sh` of the rebuilt appfs before the `debug` exit; the script itself is `/tmp/etc/config/init`
  in the writable config partition and can be edited without reflashing. Confirmed on a live camera
  (the file is in place and executable; its effect is visible: the root password is replaced, `system_wapper` is killed).
- [ ] (Opt.) Study the factory update path from SD: `recovery.ini` / `WS03T.recovery` (`bootupdate 3`).
- [x] Decide on the persistence method: **the config partition holds only the entry point, everything else is on the SD card.**
  config (512K, 268K used) holds `init`, a hook that is spliced into `run.sh` and can be edited without
  reflashing. The application, its settings and recordings are on the card: `/mnt/sdcard/custom/app/`
  (paths are set in [`custom/app/board.mk`](custom/app/board.mk): `VREC_CONF`, `ZONES_CONF`).
  Reason: a binary will not fit into 512K, and rebuilding appfs for every settings tweak
  means an extra flash reflashing cycle.
  **Revised on 2026-12-26:** config no longer holds the entry point either — it is in the U-Boot env and on the card
  (`boot.scr`, `uRamdisk_prod`). "Everything of ours is on SD" still stands.

## Stage 3 — Our own runtime (access, network) ◑ — 3.1 and 3.2 ✅, network services remain in 3.3

The common part of the environment has already been moved to `ipcam-core/runtime` and `ipcam-core/tools`: startup order, application supervisor, upload over SSH,
building `jsonfilter`. What stays here is what cannot be common: the entry point, platform steps and
building the utilities for this toolchain. The boundary and the order for moving out the rest are
[`ipcam-core/doc/runtime.md`](https://github.com/pollstar/ipcam-core/blob/master/doc/runtime.md).

- [x] Autostart: the `config/init` hook in the rebuilt appfs; telnet 2360 with a known password.
- [x] Our own root password: the hook replaced the root hash in `/etc/shadow` (RAM) and restarted telnetd.
  **Cancelled in 3.2:** this was removed from the entry point; users are created via `etc/passwd.add`
  and dropbear in `start.sh`. Until dropbear is uploaded to the card, `local_early` leaves the vendor
  `telnetd:2360` alive so as not to cut off our own access — and the root password is then the stock one.
- [x] Check stability: the watchdog does not reboot, the Tuya application does not start.

### 3.1 Utilities ✅ — built and verified on the camera

Static utilities link against neither the stock `.so` files nor the SDK libraries, so the application's ABI
(4.2) does not concern them. They are built with the same toolchain as the application:
`arm-openipc-linux-musleabi-gcc` (13.3.0, soft-float). Run it **only in the container** `ipcam-build:24.04`: the toolchain
needs GLIBC 2.38, the host has 2.31 — run directly it fails. Verified in the container: it works.

- [x] Build static **busybox** and **dropbear** — [`custom/tools/build_static.sh`](custom/tools/build_static.sh).
  The sources are downloaded by `custom/tools/get_sources.sh`.
  Result: `busybox` 697,824 B, `dropbear` 268,464 B (multi: dropbear, dropbearkey, scp) —
  both static, ARMv7, soft-float. The `CONFIG_*` of the needed applets were checked (both `ip` and `nc` are there).
  `mdnsd` is built separately (3.3). Needed for 4.4: replacing `telnetd -p 2360` with SSH.
- [x] Build **jsonfilter** — [`custom/tools/build_jsonfilter.sh`](custom/tools/build_jsonfilter.sh),
  a wrapper around the common script (sets `CROSS`, `DL`, `DEST`, `BUILD`, `OPT`). 112,276 B, the
  `compact-2` marker is in place. **`-static` is mandatory:** the rootfs is stock, on uClibc
  0.9.33.2, and it has no musl loader at all — a dynamic binary will not start.
  The first build showed exactly that: it came out with `interpreter /lib/ld-musl-armhf.so.1`. It is passed
  via `OPT`; the common script needed no changes.
- [x] The wrapper [`custom/tools/deploy.sh`](custom/tools/deploy.sh) around `ipcam-core/tools/deploy.sh`:
  `SD_SRC`, `SD_DEST` (`/mnt/sdcard/custom`), `SD_MOUNT`, `SD_USER=root`. In `ipcam-core`
  `www/`, `api.d/` and `lib/` sit in the repository root, while on the card they are needed in `app/www`,
  `app/api.d` and `lib` — the wrapper assembles a tree of the required shape in a temporary directory and
  supplies it as the source. Verified: uploading `app/www/cgi-bin/api` picked up by itself all
  `api.d/*.sh`, `bin/jsonfilter` (with the marker check) and `lib/json.sh`.
  The card root in `out/` is `out/sd/custom`, as in `custom/app/Makefile`.
- [x] Until SSH appears there is the `--local <directory>` switch: it lays out the same tree on a card
  mounted on the PC. Verified, 29 files are assembled.

**Verified on a live camera (2026-12-20, telnet <camera address>:2360) — the two main assumptions
of the stage are settled:**

- [x] **A static hard-float binary runs on the stock camera.** A 17 KB test was built with the same
  toolchain and the same flags, uploaded and run: `stat("/tmp")` from musl worked
  correctly (`mode=41777`), without "Invalid argument". So hard-float on top of a soft-float rootfs
  (uClibc) really is safe — the ABI matters only at the call boundary, and a static
  binary has none.
- [x] **`musl_nostatx.c` is NOT needed here** (a `statx` workaround for kernels where its number is taken by another call). Checked directly:
  `syscall(397, ...)` returned `-1`, `errno 38 (ENOSYS)`, i.e. the kernel has no `statx` call
  and the musl fallback to `fstatat64` works as usual. This could not be settled from the dump: `kallsyms` is disabled
  in the kernel, there is no name table at all (even `sys_openat` and `do_mmap`, which certainly exist, are not found),
  so the absence of `statx`/`pidfd` strings proved nothing. In `build_static.sh` the `NOSTATX`
  block is left commented out — in case of a different kernel revision.

- [x] **All three binaries have been run on the camera** (after partitioning the card, 2026-12-20):
  `busybox` installs 229 applets (`--install -s`), `ls -la /tmp` without "Invalid argument";
  `cut`, `tr`, `head`, `readlink`, `id` appeared, which stock lacks. `dropbear` serves the
  banner `SSH-2.0-dropbear_2022.82` and lets you in **both by password and by key** (login as uid 0).
  `jsonfilter` works — `cgi-bin/api/status` returns 200 OK with valid JSON.
  The upload went to the card from the host, the md5 of all files on the camera matched the references;
  `scp` to this camera does not work — dropbear is built without the server part.

### 3.2 Entry point and startup order ✅ — verified on a live camera

> Since 2026-12-26 `start.sh` is launched not by `config-init.sh` but by the `rcS` of our own initramfs
> ([`custom/boot/rcS`](custom/boot/rcS)) — the logic is the same. The stock `run.sh` is not executed
> on this branch, so everything said below about "stock brought it up before the hook" (network, modules, Wi-Fi)
> we now do ourselves. `config-init.sh` remains in the repository; it is not on the camera.

- [x] [`custom/config-init.sh`](custom/config-init.sh) (→ `config/init`) has been rewritten: now it
  only mounts the card and launches `start.sh` from it in the background; no logic moves into it.
  Replacing the root hash and killing `system_wapper` were removed from there: users go through
  `etc/passwd.add` and dropbear in `start.sh`, vendor processes through `local_early` (both measures
  stay temporary until 4.4). **We mount the card ourselves:** the stock `run.sh` does not mount it
  at all — on the vendor side `ipcam` did that via `system_wapper` (`mount -t vfat /dev/mmcblk0p1`),
  and we do not start `ipcam`. The device node does not appear immediately, so we wait up to 10 s.
- [x] **A rollback path without a soldering iron** — three levels, all checked by running the script on the host,
  each exits with code 0, so the stock `run.sh` carries on to the `debug` exit, and with it
  to the network and telnet:
  1. the flag file `<card>/custom/disable` — the card is in place, our own environment does not start;
  2. no card / it does not mount / no `start.sh` — exit silently;
  3. remove `config/init` or strip its `+x` — the hook is not called at all (edited
     over telnet, without reflashing).
- [x] [`custom/sd/start.local.sh`](custom/sd/start.local.sh) — platform steps
  (`local_early`, `local_late`): debugfs, `insmod /usr/app/driver/bgm.ko` (stock skips
  it; `media_process` has already been loaded by the stock `load_driver.sh` by this point, so
  the order is right), killing `system_wapper` and the vendor `telnetd`, a diagnostic dump
  tailored to this hardware (Fullhan modules, ARC, cv2003 sensor, motors), recording directories.
  There is no module unloading here: `RMMOD` in `app.conf` is deliberately left empty — all nine
  stock modules are loaded by `load_driver.sh` before the hook, and the video pipeline runs on exactly those.
  Checked by running both hooks on the host (with stubs in place of `insmod`/`kill`): both
  return 0, `diag.txt` and `/tmp/rec.ready` get written.
  - **The vendor `telnetd` is killed only when there is another way in.** The condition is not the mere
    presence of `bin/dropbear`: dropbear authenticates against `/etc/passwd`+`/etc/shadow`, and our own
    users are added there by `start.sh` from `etc/passwd.add` and `etc/shadow.add`. Without them
    dropbear will start, but will let in only the stock root at best, whose password we no longer
    replace. So what is checked is the credentials themselves (`passwd.add` + `shadow.add`, or
    `authorized_keys`) or the flag file `etc/telnet`; otherwise the vendor telnetd is left as
    the only way in and a warning goes to the log. Cutting it off without setting up a replacement would mean
    being left without access until appfs is reflashed. Both branches were checked by running them.
  - **Processes are looked up by binary name, not by a substring of `cmdline`.** The first version took
    `$(cat /proc/N/cmdline)` and compared by substring — such a pattern kills any process
    that merely mentions the name: in a test run the script killed its own shell (the file name
    ends up in argv). Now `readlink /proc/N/exe` is compared (falling back to the first word of
    `cmdline`), and our own pid and its parent are skipped. Checked both ways: a real
    process with that name is killed, unrelated ones are not.
- [x] [`custom/sd/etc/net.conf`](custom/sd/etc/net.conf) and
  [`custom/sd/app/app.conf`](custom/sd/app/app.conf) from the templates: the paths of this board
  (`/mnt/sdcard/custom/app/vrec`), `HOSTNAME=st426`, `TZ`, DHCP (as in the stock
  `eth_network.conf`). The 3.3 services (`MDNS`, `HTTPS_PORT`, `ONVIF`, `MQTT`, `WIFI_MODE`)
  are explicitly off, so that nothing comes up by itself when `svc/*.sh` appear.
  **The MAC is set explicitly:** on this board it is not in the U-Boot env but in `config/mac.conf` (stock
  `setmac.sh`), whereas the common `svc/eth.sh` falls back to `fw_printenv ethaddr`, which
  does not exist here; without a MAC the kernel gives `eth0` a random address on every boot. Git holds a placeholder
  (the factory MAC and Wi-Fi passwords are in `dump/`, which does not go into git); fill them in on the card.

**Verified on a live camera (2026-12-20):** the real `config-init.sh` and
`start.local.sh`, uploaded to the camera, were run.

- [x] Entry point: `/dev/mmcblk0p1` mounted on `/mnt/sdcard` with the required options
  (`vfat,noatime,nodiratime`), the absence of `start.sh` was handled correctly, `rc=0`.
  What it was written for was also confirmed: the card was not in `/proc/mounts` — the stock
  `run.sh` really does not mount it.
- [x] Rollback via `custom/disable`: `rc=0`, "own environment is disabled" in the log.
- [x] `local_early`: `rc=0`. `insmod /usr/app/driver/bgm.ko` succeeds (`rc=0`),
  `/dev/bgm` appears (`crw-rw---- 10,43`), `media_process` goes from 4 to 5 users — so
  the dependency really is satisfied by the stock `load_driver.sh` before the hook. The check
  `[ ! -c /dev/bgm ]` is correct: the node is a character device, a second insmod will not happen.
  debugfs mounts. The access protection worked in practice: there were no credentials on the card,
  and the hook left the vendor `telnetd` alive — which I went on working through.
- [x] `local_late`: `rc=0`, `diag.txt` written (all 18 sections), recording directories created,
  `/tmp/rec.ready` contains the path, 116.5G free.

**Two bugs that showed up only on the camera** (both fixed and re-verified there):

1. **The stock busybox has no `cut`, `tr`, `head`, `readlink`, `iwconfig`, `fuser`, `id`.**
   The timestamp in the entry point came from `cut -d' ' -f1 /proc/uptime` — the log got
   `[init ]` with no time. Replaced with the builtin `read`; it became `[init 927.45]`. This matters
   for the entry point and `local_early`: they run BEFORE `start.sh` installs its own busybox.
2. **`kill_by_name` relied on `readlink /proc/N/exe`, which does not exist here** — the function would silently
   have found no processes at all. Rewritten to use `cat /proc/N/comm` (works; the name is truncated to
   15 characters, `system_wapper` is 13, `telnetd` 7). Verified that `comm` really gives
   `telnetd` for the pid of the vendor daemon.
   Along the way it became clear why the run on the camera found 0 matches: the vendor `telnetd` is the
   `$PPID` of my telnet session, and it is protected by the "self and parent" skip. On a real boot
   the hook's parent is `run.sh`, and `telnetd` hangs off init (checked: its PPID = 1), so
   the kill will work.

**A full boot from scratch has been verified (2026-12-20).** The card was split into two partitions, the new hook
written to `config/init`, the camera rebooted — everything came up by itself, without intervention, in
**7.8 s**, with not a single error in the log:

```
[init 5.95] /dev/mmcblk0p1 mounted on /mnt/sdcard
[init 5.95] starting /mnt/sdcard/custom/start.sh
[start.sh 5.97]   custom start.sh, pid 282, kernel 4.9.129
[start.sh 6.03] busybox: BusyBox v1.36.1, applets in /tmp/bin
[start.sh 6.06] bgm.ko loaded
[start.sh 6.22] system_wapper: killed 1
[start.sh 6.38] telnetd: killed 1
[start.sh 6.50] users: root:0 admin:0
[start.sh 7.54] httpd on :80     [start.sh 7.56] dropbear on :22
[start.sh 7.71] rec: mounting /dev/mmcblk0p2 on /mnt/rec in the background
[start.sh 7.76] done
```

Resulting state of the camera:

| | |
|---|---|
| Access | SSH :22 (dropbear 2022.82, `admin` uid 0) — **by key and by password**, web :80; vendor telnet :2360 **closed** |
| Backdoor | `system_wapper` killed by the hook, `/proc/net/udp` is empty — UDP 6789 is closed |
| Partitions | `p1` → `/mnt/sdcard` (1 GiB, system), `p2` → `/mnt/rec` (115.4G, recordings), `rec.ready` provided |
| Hardware | `bgm.ko` loaded (`/dev/bgm` 10,43), factory MAC `<factory MAC>`, `TZ` EET |
| API | `/cgi-bin/api/status` → 200 OK with correct paths and data |

The time stayed at UTC 1970: NTP does not work without `svc/timesync.sh` — that is 3.3. The network is there all the same:
the stock `run.sh` brings it up (DHCP) before the hook, so the camera is reachable.

**There is no `vrec` application yet** (`[app.run] not found`) — that is stage 4; `run.sh` handles
its absence normally and it does not break the boot.

A note for the future: the log of the first run had `cp: '/etc/passwd' and '/tmp/etc/passwd'
are the same file` — on this camera the stock rcS already links `/etc` to `/tmp/etc`
(the inodes match), so a file is being copied onto itself. It does not affect the result
(`users: root:0 admin:0`), but keep it in mind when editing the users block in the common `start.sh`.

### 3.3 Services ◑ — network, Wi-Fi, time and logs work; network services remain

What was already known at the start of the stage (found out during 3.2 on a live camera):

- **There is a network even without `svc/eth.sh`** — the stock `run.sh` brings it up (DHCP) before the hook,
  so the camera is reachable. Our own `eth.sh` is needed for the MAC, static addressing and `HOSTNAME`, but there is no
  urgency; the MAC set is already the right one (given in `net.conf`, checked: `<factory MAC>`).
- **The time is UTC 1970**, `TZ` is set (`EET`), but nobody sets the clock: `svc/timesync.sh` is needed.
  This is the first candidate to move out. Without it the recording file names will be off by the time zone.
- **There is no `svc/` on the card at all**, and `start.sh` copes with that normally — the services are simply
  skipped (the same discipline as with `api.d`).
- The common `cgi-bin/api` takes services from `svc/`, and if there is no such directory, from the root of `custom/`; so they must be put specifically into `custom/sd/svc/`.

- [x] Network, time, logs: `eth.sh`, `timesync.sh`, `logsd.sh` (+ `udhcpc.script`) are in
  `custom/sd/svc/` (the card source directory is
  fixed in 3.1, see `custom/tools/deploy.sh`). `deploy.sh --local` lays `svc/` out onto the card
  without changes — checked with a dry run. **All three have been verified on a live camera** (2026-12-20),
  results below.
  They will go into the common repository once they work here —
  moving them out before that would mean baking one board's assumptions into the common code.

  Specifics of this board:

  - **`CUSTOM` is not hardcoded** (the card is mounted at `/mnt/sdcard/custom`).
    All three services take it from the environment (`start.sh` exports it), and if the variable
    is absent, it is derived from the script path (`svc/` lies inside `CUSTOM`). The same technique
    already used in `cgi-bin/api`. Checked by running with `CUSTOM` unset: `timesync.sh status`
    returns correct JSON with `TZ`, `NTP` and `HTTP_TIME` from our `etc/net.conf`.
  - **`cut`, `tr`, `head` removed wherever a service may run before its own busybox**
    (`log`, `up`, `udhcpc.script`) — the stock busybox does not have them; this is the same bug that was caught
    in 3.2 at the entry point. The timestamp comes from the builtin `read`.
  - **There is an RTC, but it does not work**, so `hwclock -w` was removed from `mark()`, and the time
    source `rtc` replaced with `preset`. The driver and device are present (`fh_rtc`, `/dev/rtc`
    253,0, `/sys/class/rtc/rtc0`), but the hardware block does not respond: at boot the kernel prints
    `rtc powerfailed !`, `rtc GET CORE REG TIMEOUT`, `rtc get time:rtc core busy`, then
    `fh rtc get time error ffffffff`. The clock stands still — three `hwclock -r` reads with pauses give the same
    thing (year 2059, garbage), and `hwclock -w` returns `rc=0`, but what is written does not reach
    the RTC (checked on the camera). It looks like the RTC domain has no power of its own — there is no battery on
    the board. The consequence, important for recordings: **the clock starts from 1970 after every reboot**,
    not only when power is removed.
    (At first I concluded that there is no RTC at all — because the vendor `ipcam` does not
    open it; checking on the camera disproved that.)
  - **`fw_printenv ethaddr` replaced with reading `config/mac.conf`.** On this board the MAC is not in the
    U-Boot env (stock takes it from jffs2 via `setmac.sh`), and the utility itself is not on the card. Now
    `eth.sh` takes the MAC from `etc/net.conf`, with the factory `mac=...` from
    `/tmp/etc/config/mac.conf` as the fallback (the stock `run.sh` mounts this partition before our hook —
    checked in `appfs/run.sh`: `mount -t jffs2 /dev/mtdblock3 /tmp/etc/config`). The reading was
    tested on a fake file, including CRLF, a missing file and garbage in the value: an unusable
    value is rejected by the format check, and then the random MAC from the kernel stays — with a note
    in the log.
  - **References to services that do not exist yet** (`mdns.sh`, `onvif.sh`, `https.sh`) were moved to
    `svc/` and guarded with a `[ -f ... ]` check: without the file the service is simply skipped, as
    the `svc/` discipline intends.
  - `etc/log.conf` was created with one difference from the defaults: `LOG_KEEP_MB=1024` — the recordings partition
    here is 115 GiB, and at stages 3.3–4 the camera is rebooted many times over, and all the logs are needed.
    Logs will go to `/mnt/rec/log/bNNNNN/` (the root is taken from `/tmp/rec.ready`, which is provided by
    `start.local.sh`).

  **What the check on the camera showed** (services uploaded to `/mnt/sdcard/custom/svc/`, the card
  is mounted with `fmask=0022`, so files on it are executable — the direct call `ntpd -S "$SELF"`
  works):

  - `timesync.sh`: the clock was set **about 5 s after start** — from the `Date` header of the gateway's
    reply (`clock set from http://192.168.0.1/, was off by 31600255 s`), and about 2 min later
    ntpd caught up and took over accuracy (`stratum 3`, source `ntp`). So both paths
    worked, and exactly in the intended order. External NTP is **not blocked** on this network (the
    pool.ntp.org server answers: `strat:2`, offset +0.5 s) — HTTP is just faster, ntpd first
    collects consistent measurements. `CUSTOM` is derived by itself, without the environment variable; `TZ` from
    `net.conf` gives correct EET.
  - `logsd.sh`: the directory `/mnt/rec/log/b00001` was created, the whole boot went to the card in chunks
    (`sys-00001.log` … `sys-00003.log`), a test line sent via `logger` arrived, `lost: 0`.
  - `eth.sh`: `config` and `status` return correct JSON, `mac_default` is read from `config/mac.conf`
    (the new function is confirmed on hardware). After `start` the address is the same `<camera address>`,
    **the connection dropped for about 5 s**; the MAC and MTU did not need changing, so the interface was not
    brought down. `udhcpc` stayed in the background with an 86400 s lease and renewal; there is exactly one
    `udhcpc` in the system — ours. `udhcpc.script` wrote `bound` to syslog, filled in `/tmp/resolv.conf`
    and `.info`; `dns` and `dhcp_server`, previously empty, appeared in `status`.

  Something else worth knowing about the network: the stock `run.sh` starts `udhcpc` with `-q`, i.e. it
  gets an address and exits — **nobody renews the lease**; our `eth.sh` fixes this. Stock does not always set
  the MTU to 1200 (during the check the interface was already at 1500), but if the values differ,
  `eth.sh` will bring the interface down while changing it: a driver usually does not allow changing the MTU while up
  (`EBUSY`). Which Ethernet driver this board uses has not been determined yet.
- [x] Wi-Fi `atbm603x`: `svc/wifi.sh` is written for this module.
  **Verified on a live camera** (2026-12-20): client mode, access point, network scan and
  fallback mode — everything works.

  The chip turned out to be more convenient than expected: the `atbm603x_comb_wifi` driver is a full stack in one
  module (no need to load `mac80211.ko`, stock has that line commented out), `nl80211`
  works (`phy0` is registered), dual-band (a scan sees both 2412 and 5180 MHz).
  The programs are the stock ones from `/usr/app/wifi`: `wpa_supplicant` 2.0, `wpa_cli`, `hostapd` 2.6
  (it supports the keys `ssid2`, `utf8_ssid`, `ieee80211n`, `rsn_pairwise` — the AP config did not change).

  Specifics of this module:

  - **The module is not unloaded.** `radio_on`/`radio_off` only bring the interface up and down:
    the driver is combined (Wi-Fi+BLE, the stock `run.sh` loads it with `wifi_bt_comb=1` before
    our hook), the power GPIO of this board is unknown, and reloading could only be tested
    on a live camera — had it failed, Wi-Fi would be gone until reboot. About 0.65 MB of the driver's
    memory is always occupied; if savings are ever needed, try `insmod`/`rmmod` by hand.
  - **The second interface is `p2p0`, not `wlan1`** (both on `phy0`, checked). Network scanning goes through it
    while `wlan0` is busy as an access point; checked with the AP up — the scan worked,
    and the AP itself did not go down.
  - `CUSTOM` and `udhcpc.script` are as in the other services (from `svc/`, the path is not hardcoded), `up()` without
    `cut`, the default AP name is `st426-<4 MAC digits>`.

  **Three bugs that showed up only on the camera:**

  1. **The stock `wpa_supplicant` 2.0 does not accept the `-s` switch (output to syslog)**, although it lists
     it in its own usage: with it, it prints the usage and exits silently, and Wi-Fi does not come up. There are no
     diagnostics at all — it is built with `CONFIG_NO_STDOUT_DEBUG=y`, nothing gets into the log. Removed (from
     `hostapd` too, for consistency); our own log is written to `/tmp/wifi/wpa.log`.
  2. **`event.sh` set `PATH` without `/usr/app/wifi`**, where the only `wpa_cli` is. Because of
     this the SSID could not be read: the log had `connected to ''`, and on a network change the
     DHCP lease was not reset. Fixed.
  3. **`status` of `wpa_cli` 2.0 does not report the frequency.** We take it from `signal_poll` (which also has `RSSI` and
     `LINKSPEED`); a `linkspeed` field, Mbit/s, was added to the JSON.

  One more trap, closed in advance: **`wpa_supplicant` rejects an SSID longer than 32 bytes altogether**,
  again silently (checked: 32 bytes is accepted, 33 is not). For Cyrillic that is only 16 letters.
  Now `net_block` skips such a network with a note in the log and brings up the others; for the AP
  both the SSID and the password length (8..63) are checked.

  How it was tested (the cable was not touched): `WIFI_MODE=sta` with a real network — `state COMPLETED`,
  an address via DHCP, logged into the camera over SSH at that address; fallback mode — by substituting
  `/tmp/udhcpc.eth0.ip`: Wi-Fi came up after `WIFI_WAIT` with "no cable" and turned itself off
  `UP_HOLD`=60 s after the cable "returned"; `WIFI_MODE=ap` — `hostapd` and `udhcpd` work, the socket
  `/tmp/wifi/hctl/wlan0` is created, address `192.168.4.1`. The signal at this spot is weak (RSSI -79,
  linkspeed 65 Mbit/s), latency jumps up to 350 ms. The airwaves cannot be checked from the work machine —
  it has no Wi-Fi adapter, so "is `st426-...` visible from a phone" has not been verified yet.

  After the checks a clean `net.conf` was restored on the card (`WIFI_MODE=off`, no passwords).
- [x] **Wi-Fi after the move to booting from the card** (2026-12-27). The module and programs are in `custom/wifi/`
      (`get_drivers.sh`, checked against `wifi.sha256`), `load_drivers` loads it with `wifi_bt_comb=1`. The chip firmware is embedded
      in the module (`fw_sram`, `fw_data`), there is no separate file. The module takes about 1.4 MB of memory.
      A reboot revealed a race: the chip is enumerated on USB about 0.7 s after `insmod`, and `wifi.sh` did not find
      `wlan0`. Now `drv_on` waits for the interface for up to 10 s, and fallback mode starts without waiting for it.
      Verified on the camera: network scan, client (address via DHCP, ping through `wlan0`), fallback mode
      (turns on after 30 s without `eth0`), access point and scanning while it is up; video recording was not interrupted throughout.
- [x] **Is there Bluetooth** (2026-12-27): yes, BLE 5.0 in the same chip. Stock was even set up through it: `ipcam` has the
      NimBLE stack built in, receiving the network name and password is `ble_recv_wifi_ssid_passwd`. There is no BlueZ and no `hci0`, HCI goes through
      `/dev/atbm_ioctl`. The `bleprobe` probe on the camera: the controller responds, a scan sees neighbouring devices.
- [x] **First-time setup from a phone through the access point** (2026-12-27, `WIFI_SETUP=1` by default). If there is no cable and
      no network is set or it fails to connect for 120 s, the camera turns on `st426-<4 MAC digits>`; the page has a
      "Network" tab. An empty access point password is replaced with a random one, noted in `WIFI-SETUP.txt` in the card root. If the network
      did not work, the access point comes back and the page shows the reason. The camera retries a saved network every
      180 s if nobody is connected to the access point. The page is in `ipcam-core`.
      Verified on the camera (cable loss simulated): wrong password — rollback after 15 s, correct one — connected in
      9 s, network retry, cable return. Along the way: a wrong password was previously not recognized (it was looked for in syslog, where
      `wpa_supplicant` does not write), and an interrupted start left a process holding `wlan0`.
- [x] The setup page opens from a phone through the access point, cable unplugged (2026-12-27). Two things were in the way:
      the port was 8080 instead of 80, and the access point did not hand out a gateway and DNS — the phone connected but did not open the camera over Wi-Fi.
- [x] A network entered on the page works: without the cable the camera connected 6 s after Wi-Fi was turned on
      (2026-12-27; the settings were applied with the cable still in, its loss simulated). The access point does not go away while a phone is on it — checked.
- [ ] Optional: the setup page pops up on the phone by itself (needs a DNS server on the camera and login without a password).
- [ ] **Initial setup over BLE.** Needs our own stack (NimBLE) on top of `/dev/atbm_ioctl` and a page or
      app on the phone (Web Bluetooth exists in Chrome on Android, not in Safari on iOS). Not verified: advertising
      from the camera, and BLE at the same time as Wi-Fi. Not urgent: there is setup through the access point.
- [x] Is the `st426-...` access point visible from a phone — yes, the phone connects (2026-12-27).
- [x] `HTTP_PORT` is 80 both in the repository and on the card (2026-12-27).
- [x] **mDNS** (2026-12-27): the camera opens at `http://st426.local`, the name is `HOSTNAME` from `net.conf`. `svc/mdns.sh` and
      `mdnsd` 1.2 with three patches; built by `custom/tools/build_mdnsd.sh`, 141 KB. It advertises the page, RTSP and
      SSH. Verified with direct queries to the camera: after a reboot the name resolves, on `eth0` and `wlan0` to the respective address.
- [x] `http://st426.local` opens on the home network (2026-12-27). The name cannot be found from the development PC: it is a VM behind NAT,
      mDNS multicast queries from it do not get out.
- [x] **HTTPS** (2026-12-30, `HTTPS_PORT=443`): `svc/https.sh`, lighttpd with mbedTLS in front of httpd, about 0.6 MB of memory.
      Self-signed ECDSA certificate in `etc/https` on the card. It is reissued only when it lacks a current address, old
      addresses are kept. `cert_write` of mbedTLS put the last address in place of all the others — patched.
      Verified: the page, API and snapshot through HTTPS, TLS in about 0.1 s.
- [x] **ONVIF** (2026-12-30, `ONVIF=1`): `svc/onvif.sh`, `onvif_simple_server` on port 8899. Verified with test requests:
      password check, profile and stream address, snapshot, PTZ (relative, absolute, continuous move, stop), presets,
      event subscription (the motion flag set by hand), WS-Discovery answer to a direct query.
      A reboot revealed that WS-Discovery exits without an address, and Wi-Fi gets one only by second 40. Now
      `onvif.sh watch` starts it when the network appears and restarts it when the address changes or it dies.
- [x] HTTPS and ONVIF start by themselves after a reboot (2026-12-30, over Wi-Fi), the certificate stays the same.
- [x] **MQTT** (2026-12-30, `MQTT=1`): `svc/mqtt.sh`, mosquitto clients. Verified with a broker on the camera itself: state,
      light and photo commands, zone events (from a substituted file), Home Assistant discovery messages and their removal,
      reconnection after a broker restart.
- [x] MQTT with a real Home Assistant (2026-12-30, Mosquitto broker): the device and its entities appear by themselves, the photo
      button works, events of a zone with a person arrive. Fixed along the way: the name of a zone tied to the camera
      position (`@pan,tilt`) began with its coordinates.
- [x] MQTT starts by itself after a reboot (2026-12-30, over Wi-Fi) and takes commands. The first reboot revealed an error: until the
      network appeared `mosquitto_sub` exited, and the receiving loop never started it again: state was published, but
      commands did not arrive.
- [ ] ONVIF with a real recorder and Home Assistant, a real zone event in ONVIF; WS-Discovery over
      multicast and when switching between cable and Wi-Fi; the microphone in a browser over HTTPS.

## Stage 4 — Our own application (video) ◑

> ⚠️ **Security.** With the card in, the stock `run.sh` is not executed, so there is no vendor
> `system_wapper` (UDP 6789, commands as root without authentication; analysis in [doc/stock-firmware.md](doc/stock-firmware.md)) and no
> `telnetd -p 2360`. **Without the card, pure stock boots and both are open again** — see 4.4.

The application is not built from scratch: the common part has been moved into a separate repository, **`ipcam-core`**, and this project keeps only the
platform-specific code. What gets built is decided by [`custom/app/board.mk`](custom/app/board.mk) — for this
camera: one sensor, no zoom and no second lens, with a pan-tilt platform:

```
ipcam-core/            common: recording, zones, PTZ logic, storage, web page, HTTP API
  include/hal/         contract with the hardware: video, PTZ, motion, NPU, audio, overlay
  runtime/             startup on the camera: start.sh, app/run.sh, settings templates
  tools/               upload over SSH, building jsonfilter
custom/
  config-init.sh       entry point: the config/init hook (platform-specific, never common)
  app/board.mk         FEAT_* of this board → -DFEAT_* and the module list
  app/src/hal/         HAL implementation for Fullhan
  app/doc/fullhan-api.md   what is known about the API and where to look for the SDK
  boot/                booting from the card: boot.cmd, rcS of our own initramfs, writing the env
  sd/                  what is on the card: start.local.sh, svc/, etc/, app/app.conf
```

**Next in line** (2026-12-28): `vrec` starts by itself, writes H.264 1080p25 to the card, serves
RTSP, a page with live video and the archive, and JPEG snapshots; pan-tilt, light, speaker, text overlays on the
frame and person detection with recording triggered by it all work. The microphone and motion with zone-based recording
work too. Next are the 24-hour run (4.8) and checking the picture in daylight and in the dark (4.3).
The camera is mounted upside down: `rotate=1` turns the frame and the PTZ directions.

### 4.1 Skeleton ✅

- [x] Move the common part into `ipcam-core`, separate the platform through the HAL, build according to `board.mk`.
      Checked: 17 objects build for the ST426 configuration, only `main` is unresolved
      at link time.
- [x] PTZ: `motor.ko` reverse engineered, [`src/hal/hal_ptz.c`](custom/app/src/hal/hal_ptz.c) written
      (doc/stock-firmware.md → "PTZ: the `motor.ko` driver"); works since 2026-12-26, see 4.6.
- [x] Take the hardware parameters from the stock `config`: PTZ travel (8000 / 1200 steps), home
      position (4849,1003), resolution (**2560×1440**, not 1080p), image flipping
      (`img_mirror=1`, `img_flip=1`), presence of audio, IR, white light and a photoresistor
      (doc/stock-firmware.md → "Hardware parameters from the stock `config`"). The numbers are entered in `board.mk`.

### 4.2 Tools and SDK ✅ — the NPU API moved to 4.6

- [x] **Found in OpenIPC** (2026-12-20, following a pointer to [github.com/OpenIPC](https://github.com/OpenIPC)):
      there is no public vendor tarball, but `OpenIPC/firmware` keeps **ready-made binaries right
      in the repository** — `general/package/fullhan-osdrv-fh8852v200/files/`: 19 `.so`, 9 `.ko`,
      ARC firmware. Coverage of our list is **243 names out of 282**: VPSS 79/81, VENC 50/57,
      **BGM 33/33**, AC 37/43, SYS 34/40. The libraries are **not stripped**, some have `debug_info`.
- [x] **SDK headers taken** from `OpenIPC/openfullhan` into [`custom/app/sdk/include`](custom/app/sdk/include):
      basic types (`FH_SIZE`, `FH_AREA`, `FH_MEM_INFO`, `FH_ROTATE_OPS`, `FH_VPU_VO_MODE`),
      error codes of the whole API, limits (`MAX_ENC_CHANNO` 8, `MAX_MASK_AREA` 8, `MAX_OSD_LINE` 8),
      the complete ISP (`isp_api.h`, `isp_common.h` — including **`ISP_VI_ATTR_S`** with field ranges)
      and `isp_sensor_if.h` — the method table of a sensor driver, which our
      `cv2003_mipi_sensor_if` implements. Checked: they compile, the types are available.
- [x] **Toolchain found — no more blocker** (2026-12-20). OpenIPC publishes a ready-made
      cross-compiler for exactly this platform, **gcc 13.3.0 + musl**, 97 MB:

      https://github.com/openipc/firmware/releases/download/toolchain/toolchain.fullhan-fh8852v200.tgz
      → `arm-openipc-linux-musleabi_sdk-buildroot/` (prefix `arm-openipc-linux-musleabi-`)

      This is the same toolchain OpenIPC uses to build the board:
      [`fh8852v200_lite_defconfig`](https://github.com/OpenIPC/firmware/blob/master/br-ext-chip-fullhan/configs/fh8852v200_lite_defconfig)
      it sets `BR2_arm1176jzf_s` (ARMv6), `BR2_ARM_EABI`, prefix `arm-openipc-linux-musleabi`
      (**without `hf`** — soft-float), kernel 4.9 headers. The vendor
      `arm-fullhanv3-linux-uclibcgnueabi-gcc 6.5.0` is now needed **only** for building kernel
      modules (vermagic): there is no point linking against the stock uClibc, we take the libraries from OpenIPC.
      On an x86_64 host the name has no suffix; on aarch64 `...-aarch64.tgz` is expected.
- [x] **Toolchain downloaded and tried in practice** (2026-12-20). Installed by
      [`custom/tools/get_toolchain.sh`](custom/tools/get_toolchain.sh) (sha256 is verified,
      `relocate-sdk.sh` is mandatory — paths of the build machine remain inside the SDK,
      `/home/runner/work/...`), built by
      [`custom/tools/build.sh`](custom/tools/build.sh) in the `ipcam-build:24.04` container:
      on the host gcc fails with `GLIBC_2.34 not found` (2.38 needed, 2.31 available).
      In the container: `gcc 13.3.0`, `__ARM_ARCH 6`, `__ARM_PCS 1` (without `__ARM_PCS_VFP`).

      **All 17 objects** of our configuration (10 common + 7 HAL) **were built** with the real
      cross-compiler, not a host check; only `main` is unresolved at link time
      (it is in `vrec.c`, item 4.5). With the standard `board.mk` the build stops at `rtsp.cpp` —
      no live555 (item 4.7), which is expected. Closed since 2026-12-26: `vrec` builds completely.

      **Linking against the SDK libraries was checked separately** and succeeded: a test call of
      `FH_SYS_Init` linked with `libdsp.so` + `libvmm.so` into a working ARM binary
      (`soft-float ABI`, `Tag_CPU_name "7-A"`, interpreter `/lib/ld-musl-arm.so.1`).
      The `uses VFP register arguments` error **did not occur** — soft-float was the right choice.
      Found out along the way:
      - symbols are not distributed according to what their names suggest: `FH_SYS_Init` is in `libdsp.so`, while `libvmm.so`
        provides only `FH_SYS_Vmm*`/`Mmap`; `buffer_malloc_withname*` is in `libvmm.so`.
        Search all `.so` files for a symbol and set the `-l` order by hand: `libdsp.so` does not declare
        its dependencies in `NEEDED`;
      - the libraries require `libc.so.0` (uClibc), while musl provides `libc.so`. This is solved by
        a symlink `libc.so.0 → libc.so` — exactly what OpenIPC does for Goke
        (`goke-osdrv-gk7206v100.mk`: `ln -sf libc.so $(TARGET_DIR)/lib/libc.so.0`);
      - the `uclibc-compat` package (ABI wrappers on top of musl, issue 1992) is **not needed** for Fullhan —
        it is not in `fh8852v200_lite_defconfig`, it is only for Goke and old HiSilicon.
        If oddities with `stat`/`mmap` show up on a live camera, look there.
- [x] **The float ABI question is effectively settled** — there is no choice between "soft" and "hard" (2026-12-20):

      Checked with `readelf` on the files themselves. All 19 OpenIPC libraries are `soft-float ABI`,
      `Tag_CPU_name: "ARM v4T"`. The stock `ipcam` (unpacked from `bin/ipcam.lzma`) is
      `hard-float ABI`, `Tag_FP_arch: VFPv4`, `Tag_ABI_VFP_args: VFP registers`, and its
      `NEEDED` has **not a single MPP library**: the SDK is linked in statically, so the stock
      `.so` files would not give us the API anyway.

      Mixing was tested experimentally with the available hard-float toolchain:
      `ld: error: uses VFP register arguments, <obj> does not` — linking fails.
      `-print-multi-lib` → `.;`, i.e. there is no multilib, one compiler cannot cover both.

      One working solution remains: **the whole application soft-float** with the OpenIPC toolchain.
      A consequence to be accepted knowingly: the camera's stock `libstdc++`/`libc` are not
      suitable, we bring our own libc (musl from the toolchain), and the application stops depending on the stock
      rootfs. Hence the natural question — whether to put OpenIPC on this board as a whole; that is
      outside the current plan, but it should be decided before the whole video pipeline is written.
- [x] **The `FH_VENC_*` structures were worked out from the `libdsp.so` code** (2026-12-20) — they are not in the
      OpenIPC headers (`openfullhan` is about sensors and the ISP); assembled by combining three sources:
      names from `fh_fields.txt`, sizes from `fh_ioctl.txt`, field order from the disassembler.
      Wrote [`custom/tools/fh_strings.py`](custom/tools/fh_strings.py): it expands
      PC-relative strings and decodes ioctls right in the listing.

      The main finding: the public `FH_*` functions are **thin**, they only take a function
      pointer from the channel context (stride 220 bytes, pointer at +48) and jump there; the field
      layout is in the internal `_VENC_*`. **`_VENC_SetRCAttr` is fully worked out**: `rc_mode`
      in the first word, a `switch` over 3…14, all branches converge on `_IORW('T',12,108)` — the size
      **matched the ioctl table independently**, and the number of copied words matched the number of names
      for **every** rate control mode. The factory defaults were picked up along the way (`ImaxQP`=34,
      `IminQP`=30, `PmaxQP`=32, `PminQP`=30, `IFrmMaxBits`=2000/4000, `I_BitProp`=10,
      `P_BitProp`=50, `IP_QPDelta`=8) — no need to tune them for the first run.
      `enc_type` in `FH_VENC_CreateChn` is also worked out: it is checked with **bit masks**
      (`0x14` h264/s264, `0x28` h265/s265, `0x02` mjpeg, `0x01` jpeg), and the channel memory
      is computed in advance via `*_QueryChnMem` — the same call measures whether 1440p fits into `mmz`.

      What the approach does not give: the "name → offset" mapping within a mode is **not unambiguous**
      (the names in `ipcam` are in alphabetical order — that is the compiler's string pool, not declaration order).
      So the next step is not reversing but a probe on the camera: set a field and read it
      back with `Get*`. Details are in [`doc/fullhan-api.md`](custom/app/doc/fullhan-api.md).
- [x] **`FH_VPSS_*` and binding — closed differently from the plan.** The `libdsp.so` wrappers did not have
      to be analyzed: the driver does not understand its `ioctl` numbers (4.3). VPSS, encoder and binding are written
      directly on top of `/dev/isp`, `/dev/enc`, `/dev/media_process` (`plat/vpss_core.c`,
      `venc_core.c`); the application does not need `libdsp` or `libisp` — only `libvmm.so` is left of the SDK.
- The NPU API (`FH_NNA_*`, 15 names) is in neither the libraries nor the headers — the item moved to 4.6.

> The `.ko` files from OpenIPC **will not fit**: theirs are `4.9.129 mod_unload ARMv6 p2v8`, ours are
> `4.9.129 preempt mod_unload ARMv7 p2v8` — vermagic must match byte for byte.
> That is no problem, we have our own working modules, from the stock `appfs`. The value of the find
> is in the signatures, not in linking. Details are in [`doc/fullhan-api.md`](custom/app/doc/fullhan-api.md).

### 4.3 First frame ✅ — H.264 on the card, picture tuning remains

- [x] **Drivers from the card** (2026-12-26). On a "card → own" boot `/usr/app` is empty, and there were no modules
      at all. Now the `.ko` files and `rtthread_arc.bin` live in `custom/driver/`
      (`custom/tools/get_drivers.sh`, sha256 check), and `load_drivers` in `local_early` loads them:
      the order of the stock `load_driver.sh`, sensor (GPIO 13) and Wi-Fi (GPIO 47) reset around
      `xbus_rpc`, `bgm` last. Already loaded modules are skipped, and the GPIOs are then left alone.
      Checked with a reboot: all nine in `lsmod` at 2.53 s, ARC responds (`Xbus: fwver=b0aa1dfd`),
      the sensor Chip ID reads over I2C, the Wi-Fi chip is visible on USB.
- [x] **A frame without stock, in color** (2026-12-26, `b4cacac`, `e1b5788`). `ispown` brings up our own
      pipeline sensor → MIPI → ISP → VPSS on drivers from the card: 8659 ISPP frames since boot,
      0 overflows. The frame was gray and washed out because of our ISP setup, now fixed:
      - black-and-white mode was enabled by bit 0 of register `0x0e0c`;
      - black level `0x30` in `0x13c`/`0x140`, DRC off;
      - Bayer pattern 0 instead of 2 (red and blue were swapped);
      - auto exposure (`--ae`) reads the whole statistics grid, converges in 2 adjustments
        instead of 27–28, exposure time in 10 ms steps;
      - auto white balance (`--awb`) and our own color correction matrix.

      Measurements are in [`doc/fullhan-api.md`](custom/app/doc/fullhan-api.md), the last sections.
- [x] **Color and exposure checked against photos of objects** (2026-12-26). The previous matrix gave
      turquoise instead of blue-green and orange instead of red:
      - `0x0e08` is saturation: the low field is gain, the high one a ceiling. YGAMMA doubles
        the brightness without touching U and V, and the ceiling `0xcc` was clipping red;
      - the color matrix was fitted anew, together with saturation;
      - RGB→YUV brought to BT.709: the encoder writes this tag into the stream, while the table was BT.601;
      - exposure time no shorter than 337 lines (10 ms, no banding) while the frame is no brighter than three targets. If brighter,
        it is shortened down to two targets: at 337 lines a lamp in the frame gave a white frame.
- [x] Frame orientation (`rotate=1`, sensor register 0x3028) and softness (noise reduction was smearing,
      `isp_core_nr_by_gain` in `isp_core.c`) — closed on 2026-12-26.
- [ ] Remaining picture tuning: daylight, the three-target threshold at intermediate brightness,
      noise reduction at gain from 4x (the dark mode has not been verified on the camera).
- [ ] A second stream and 1440p. Stock serves 2560×1440 (upscaled) and 640×480; we have a single 1080p stream.
      There is enough memory (measurement below). Decide whether a substream is needed for the page and recording; upscaling to
      1440p makes no sense.

- [x] **Probe on the camera: the OpenIPC libraries work here** (2026-12-20). This removed
      the main risk of the stage — that a foreign SDK would not start at all on stock hardware.
      [`src/plat/firstframe.c`](custom/app/src/plat/firstframe.c), run with a single command,
      [`custom/tools/probe_run.sh`](custom/tools/probe_run.sh); the libraries are laid out by
      [`get_sdk_libs.sh`](custom/tools/get_sdk_libs.sh) (pinned by commit + sha256,
      not kept in git, like the toolchain).

      Verified by calls on a live camera:
      - `FH_SYS_Init_Pre` and `FH_SYS_Init` **return `0`**; our soft-float + musl binary
        brings up MPP without depending on the stock rootfs (uClibc). Launched via the musl loader
        from the card (`./lib/libc.so --library-path ... ./firstframe`), the camera's `/lib` is not touched;
      - **video memory is allocated**: `buffer_malloc_withname` returns `paddr=0xa2580000` —
        exactly the start of `mmz`, and a working `vaddr`; the kernel confirms `remap_pfn_range`.
        It is freed on process exit, the probe can be run as often as you like;
      - **the encoder system memory is accepted**: `_IORW('T',0,12)` answers `0`,
        the buffer layout is `[size, paddr, vaddr]`.

      Along the way: signatures must not be guessed — three out of four segfaulted on the first attempt.
      `FH_SYS_VmmAllocEx` takes **two** names, not one. The error codes are not from
      `fh_common.h` (they are marked "obsolete" there) but packed ones: a "who answered" byte
      (`0x81` driver / `0xa0` library), a module byte, the code. **`ioctl` may return `0`
      and put the error into the output word** — check both. The analysis is in
      [`doc/fullhan-api.md`](custom/app/doc/fullhan-api.md) → "What the probe established".
- [x] **VENC blocker removed — it was NOT the versions** (2026-12-21). Yesterday's conclusion about a
      "version mismatch between the library (2021) and the driver (2022)" **turned out to be wrong**:
      our driver accepts exactly the same protocol, and the failures came from two mistakes of ours.

      A third-party analysis of the same SoC helped — [`pavliha/fh8852v201-dump`](https://github.com/pavliha/fh8852v201-dump)
      (a KEVIEW H43 camera, 2024 firmware, `ipcam` decompiled in Ghidra), file
      `VENC_PROTOCOL_V201.md`. The repository has no license, so we take no code from it:
      it serves as a pointer, and every layout was checked with our own call on our own camera.

      | What we did | What it really is |
      |---|---|
      | `0xc0045401`, 4 bytes, "ask for the size" | **`0xc0085401`, 8 bytes**, `{size, cached}` |
      | `QueryChnMem`: `w`→`[0]`, `h`→`[2]`, codec→`[3]` | **`{chan, <out>, w, h, codec}`** |

      We took the number `0xc0045401` from the heuristic table `doc/fh_ioctl.txt`, whose header
      says outright "garbage is possible". **Lesson: check a number from the table against the code
      of the calling function.** The third-party analysis also independently confirmed our conclusion about
      the thin `FH_VENC_*` with a pointer table (we read `libdsp.so`, they read `ipcam`).
- [x] **The encoder channel is created on a live camera** (2026-12-21). Checked with the probe,
      all steps answer `0`:
      `GET_SYS_SIZE` (3.26 MiB) → allocation → `SET_SYS_ADDR` `{phys,0,size}` →
      `QUERY_CHN_MEM` → allocation → `CREATE_CHN` `{chan,phys,virt,size,w,h,codec}`.
      `codec` here is `0` = H.264, `1` = H.265 — this is **not** the `enc_type` bit mask
      (`0x14`/`0x28`), that one lives a level above, in the library.
      `FH_SYS_Init_Post` still returns an error (the library sends a 4-byte
      `GET_SYS_SIZE`) — we initialize the encoder ourselves, bypassing it.
- [x] **The pipeline has been moved from `ispown` into `hal_video.c`** (2026-12-26). The start and teardown order is in the header of
      [`src/hal/hal_video.c`](custom/app/src/hal/hal_video.c). AE and AWB are run by a separate thread once per
      frame; there is no need to fetch frames from the VPSS channel while the encoder is running. Stopping takes about
      5.5 s: that is how long `isp.ko` and `enc.ko` take to close their devices, hence `STOP_WAIT=12` in `app.conf`.
- [x] **The cv2003 sensor driver is written and works** (2026-12-21).
      [`src/plat/cv2003_sensor.c`](custom/app/src/plat/cv2003_sensor.c): it registers,
      uploads the mode, the ISP polls it. The register and gain tables are generated from
      [`custom/sensor/`](custom/sensor/) by the script
      [`gen_sensor_regs.py`](custom/tools/gen_sensor_regs.py) (target `make sensor-regs`,
      `--check` guards against staleness) — 208 register pairs and 249 gain values
      are not copied by hand.

      What removed the risk: the stock method table (`cv2003_mipi_sensor_if`, 124 bytes
      @`0x5b923c`) was analyzed in full from the image and matched **slot for slot** the
      `isp_sensor_if.h` from `openfullhan` — 31 pointers, `data` = NULL.

      **The sensor can only do 1080p, and the stock 2560×1440 is upscaling in VPSS** (channel 2 with the
      ISP at 1920×1080). Three confirmations: the four mode tables in `ipcam`, the size
      registers in them, the static `ISP_VI_ATTR_S`. There is no point chasing 1440p at the input.
      Along the way: `u16WndWidth` is **not** a width — it is the line period in clocks.

      Comparison with a third-party driver for the same sensor
      ([`openhisilicon#283`](https://github.com/OpenIPC/openhisilicon/pull/283), a different
      platform — the same sensor) gave both a confirmation and a discrepancy, which was settled by live
      hardware rather than by choosing "whom to believe":

      | | ours (from `ipcam`) | theirs | how it was settled |
      |---|---|---|---|
      | gain | table of 249 entries | formula `256/(256-c)` | **matched completely**, all 249 |
      | exposure time | inversion `VTS*2 - 2*intt` | direct | **ours is right**: on the live sensor `VMAX=2700`, `exp=6` — direct would give a black frame |
      | frame height | ×2 (half-lines) | without ×2 | half-lines confirmed |
      | Chip ID | `0x307a`/`0x3138` | `0x3003/02` = `0x2004` | **both** pairs are right, we check both |

      In [`majestic#355`](https://github.com/OpenIPC/majestic/issues/355) about that driver
      people were in fact complaining of a dim picture and fixing an "inversion of the exposure registers" —
      exactly the symptom that the direct interpretation produces.
- [x] **`__assert` covered by a wrapper** (2026-12-21):
      [`src/plat/uclibc_compat.c`](custom/app/src/plat/uclibc_compat.c). The uClibc
      signature has **four** arguments `(assertion, file, line, function)`, taken from the code and
      `.rodata` rather than guessed; renaming to `__assert_fail` will not do (that one has three).
      Checked by linking: `libisp` + `libispcore` build with our musl binary,
      no unresolved symbols remain.
- [x] **Capture blocker removed: `libdsp` calls VPSS by numbers the driver does not know.**
      Worked around: our own VPSS in [`src/plat/vpss_core.c`](custom/app/src/plat/vpss_core.c) works with
      `/dev/isp` directly, `libdsp` is not needed. Below is the analysis as it was written down on 2026-12-21.

      There is a capture probe ([`src/plat/viprobe.c`](custom/app/src/plat/viprobe.c), target
      `viprobe`), the call order is taken from the decompiled `_media_driver_config`, but
      `FH_VPSS_SetViAttr` and everything after it return `ENOTTY`.

      The cause is the same disease the encoder had, and now it is clear that it is systemic:
      the libraries in the OpenIPC package were built **2021-11-17**, the modules in the camera are from **2022**.
      The structure size is part of the `ioctl` number, so the structure grew and the number diverged.

      - **ISP: eight size mismatches**, all checked by calls on the camera.
        Cured by intercepting `ioctl` in our own binary
        ([`src/plat/isp_ioctl_shim.c`](custom/app/src/plat/isp_ioctl_shim.c)): the libraries
        call it through the PLT, a symbol from the binary takes precedence over libc — no need to patch the `.so` or
        set up `LD_PRELOAD`. **It works**: `isp_core_get_chip_info` no longer crashes,
        chip info is read (`0x8503` is a recognizable FH8852).
      - **VPSS: the mismatch is not in size but in numbering.** `libdsp` sends commands with type
        `'V'` to `/dev/media_process`, where there is no such type at all; in fact they live in
        **`isp.ko`** with type `'i'`, and the `nr` values are shifted by **+100**. **57 out of 62** matched.
        Confirmed on hardware: `0xc0f45606` → `ENOTTY`, while `0xc0f4696a` → `0x80094081`,
        i.e. the command is **recognized**. The discriminator: `0x4087` is "no such command", anything else is
        "it exists, but not now".

      There is no need to extend the shim for VPSS any more. Five exceptions remained unverified
      (`OpenChn`, `GetFramectrl`, `Set/GetChnApcAttr`, `GetChnGraphV2`).
      **What not to do: iterate over `nr` in sequence** — that crashed the kernel at `nr=102`
      (the camera survived, `mmz` was freed, but the technique is unusable).

      Something else useful for later: `/proc/driver/isp` has `colorbar_[fps]` — a built-in
      test pattern generator. With it the ISP → VPSS → VENC pipeline can be checked **without
      a sensor**, separating "capture does not work" from "encoding does not work".
      Flipping: in `set_flipmirror` **bit 0 is flip, bit 1 is mirror**; the stock
      `img_mirror=1, img_flip=1` corresponds to the value **3**.
- [x] **The encoder is configured completely** (2026-12-21): `SET_CHN_CONFIG` → `SET_RC_ATTR` →
      `START_RECV_PIC` answer `0`, the encoder is configured and waiting for a picture. There are no frames
      for an obvious reason — **there is no VPSS at the input** (sensor and ISP are not running), not because of
      the encoder. Found out along the way:
      - **the device open order is mandatory, otherwise the KERNEL crashes.** The right order is
        `media_process` first, before `/dev/isp` and `/dev/enc` (the earlier "last" was cancelled on
        2026-12-23 and 2026-12-26, see `hal_venc_get` below);
      - in `SET_CHN_CONFIG` `codec` is a **mask** (4 = H.264), although in `CREATE_CHN` it is `0/1`;
        `profile` only 66/77/100; frame time (upper 16 bits) must be non-zero;
      - **`SET_RC_ATTR`: our layout is DIFFERENT from the one in the analysis of the 2024 firmware.** The correct one
        (CBR is type 0) is in `fullhan-api.md`, "H.264 stream". The technique used to get it: slip in a deliberately invalid
        value, and **the driver itself will name the field** in `dmesg` — faster than any reversing.
- [x] **The cv2003 sensor is alive** (2026-12-21): the Chip ID reads over I2C and agrees with our
      tables (`0x307a=0x02`, `0x3138=0x03`, `/dev/i2c-0`, address `0x35`). So the
      capture hardware is in place, what is missing is software: `/proc/driver/isp` shows `Sensor FPS: 0/1`,
      `PIC_START Count: 0`, driver resolution `1920x1080`.
- [x] **`hal_venc_get` and the first H.264 file on SD** (2026-12-26). Binding, `GET_STREAM`,
      `RELEASE_STREAM`, bitrate change and keyframe request are in
      [`src/plat/venc_core.c`](custom/app/src/plat/venc_core.c); the probe writes the stream with the switch
      `--h264 file`. `ffprobe`: H.264 Main, 1920×1080 (coded 1088), 25 fps, 356 frames; `ffmpeg`
      decodes without errors, the picture matched the `ispown --dump` snapshot. Three things got in the way:
      - `/dev/media_process` must be opened before the **first** open of `/dev/isp`: its first open
        zeroes the object table, and the VPSS channels disappear from it (`BIND` → `0x81014102`);
      - the binding is the data pipeline itself, the earlier conclusion "bookkeeping only" is wrong;
      - RC type 2 is fixed QP, which is why the bitrate was 7.4 Mbit/s instead of 2; CBR is type 0.

      Layouts are in [`doc/fullhan-api.md`](custom/app/doc/fullhan-api.md), "H.264 stream: binding and frame retrieval".
- [x] **1440p fits with room to spare** (2026-12-21) — measured with `QUERY_CHN_MEM` on hardware,
      not estimated:

      | channel | H.264 | H.265 |
      |---|---|---|
      | 2560×1440 | **6.48 MiB** | 11.76 MiB |
      | 1920×1080 | 3.77 MiB | 6.76 MiB |
      | 640×480 | 0.63 MiB | 1.07 MiB |

      Plus 3.26 MiB of encoder system memory, one for all channels. Two streams as on stock
      (1440p + 480p, H.264) take **10.37 of 26 MiB, leaving 15.63 MiB**; even H.265 at 1440p
      fits (16.09 MiB). **No need** to lower the resolution or recalculate `mem=`/`mmz=`;
      the remainder will still hold the VPSS, OSD and NPU buffers.

> **The Tuya IPC SDK was checked and is useless for the video pipeline** (2026-12-21): in
> [`tuya/tuya-iotos-embeded-sdk-multimedia`](https://github.com/tuya/tuya-iotos-embeded-sdk-multimedia)
> there is neither MPP nor FH8852 — only FH8626/8636/8632/8812, and the SDK itself sits **above** the encoder
> (`TUYA_APP_Put_Frame` takes ready-made H.264; not a single mention of VENC/VPSS/ISP
> in the 140 functions of its API). Indirect confirmation: the SDK can only do 720p/1080p 16:9,
> while our stock writes 2560×1440 — so the vendor application called MPP directly.
> The analysis is in `doc/fullhan-api.md` → "Tuya IPC SDK". Do not check again.
>
> **More from [`pavliha/fh8852v201-dump`](https://github.com/pavliha/fh8852v201-dump), useful later:**
> `ISP_BUF_ADDR_PROTOCOL_V201.md` and `ISP_REGISTER_TABLE_V201.md` — the ISP buffer protocol
> and register tables for V201 specifically (for `hal_vi_start`); `sdk/lib/cv2003_driver.c` plus
> `sdk/tests/test_cv2003_bus.c` with a recorded sequence of 77 I2C operations — something
> to check our `custom/sensor/cv2003_regs.txt` against; `firmware/` — a dump of **2024**
> firmware (V1.14.48-20240903) with the same `.ko`, its ioctl tables can be compared with our 2022 ones.
> Initialization order from the decompiled `p_platform_sdk_init`: `_media_driver_config` →
> `FH_SYS_Init` → `FH_VPSS_SetViAttr` → `SetChnAttr` → `OpenChn` → `SetVOMode` →
> `API_ISP_MemInit` → `API_ISP_SensorRegCb` → `API_ISP_SensorInit` →
> `API_ISP_SetSensorFmt(0x203)` → `API_ISP_Init` → `API_ISP_SensorKick` — this is directly
> the order for `hal_video_init` + `hal_vi_start`.
>
> These drivers are debugged through `/proc/driver/*`, which is much faster than reversing:
> `echo help > /proc/driver/enc` prints the list of commands, `echo prt` the current encoder
> parameters, and **the driver writes errors to `dmesg` in plain text**
> (`[VENC]hhe_sys_init(1820): [INVALID_PARAM]sys-mem=null.` — that is exactly how it was found
> what the encoder was missing). Hardware state: `/proc/driver/{enc,vpu,media_process,vmm}`.

### 4.4 Security ◑ — closed with the card, stock is open without it

- [x] **Disable the `system_wapper` test access (UDP 6789) and the insecure `telnetd:2360`** — done
      through autoboot from the card (2026-12-26): our `bootcmd` in the env loads `boot.scr` → `uRamdisk_prod`
      → our `rcS` instead of the stock `run.sh`. The stock userspace **does not start at all** — `ipcam`,
      `system_wapper`, `telnetd:2360` are absent (checked over SSH: not running, `appfs` not mounted).
      The window between stock starting and the hook is gone: stock never reaches `run.sh`. Without the card it is pure stock.
      The mechanism is in `custom/boot/`, doc/stock-firmware.md → "The `bootcmd` fork". The earlier temporary measure (the `config/init` hook
      killed `system_wapper` once it was already running) is no longer needed for the "card→own" branch.
- [ ] **Close the cardless boot too.** The `config/init` hook was removed on 2026-12-26, and without the card stock
      comes up in full, with `system_wapper` and `telnetd:2360`. One option is to rebuild `appfs`
      without them; decide whether an untouched stock is needed then.
- [x] **Our own access with proper authentication**: dropbear on 22, login by key and password;
      responds right after boot (entropy seed on the card, `a7e1dfd`).
- [x] **Users instead of replacing the root hash**: `start.sh` adds them from `etc/*.add` and
      mounts `passwd`/`shadow`/`group` over `/etc`; login as `admin` checked.
- [ ] **Put the dropbear host key into the config partition**, not onto the card (`DROPBEAR_KEYDIR`): it will survive
      a card replacement, and the client will get no key change warning. config is 512 K, with
      268 K used — an ed25519 key fits.
- [x] `telnetd` only when the flag file `etc/telnet` is on the card (as in `start.sh`), not permanently.

### 4.5 Split what common code remains ◑

It currently lives in `ipcam-core/src/plat-pending/`, with the reasons analyzed in its `README.md`.

`plat-pending/` is now empty: `conf.c`, `osd.c`, `vrec.c`, `pipe.c`, `record.c`, `light.c`, `ptz.c`,
`photo.c`, `npu.c` are in `ipcam-core/src/core`.

- [x] `conf.c` — into `ipcam-core/src/core`, board defaults in
      [`src/plat/defaults.c`](custom/app/src/plat/defaults.c).
- [x] `osd.c` — the common code is separated from the platform code and goes through `hal_overlay`. On this board
      it works since 2026-12-27, see `FEAT_OSD` below.
- [x] `vrec.c`, `pipe.c`, `record.c` (2026-12-26) — into `ipcam-core/src/core`, hardware via `hal_video.h`
      (`hal_venc_start`/`_stop` and `hal_video_json` added to the contract). Verified on the camera:
      1080p25 — 1122 frames in 45 s, 2045 kbit/s with a target of 2048; 720p15 with 10 s segments; TS and
      raw H.264 decode without errors; stop and restart via `run.sh`. A 30-minute
      run: 45,061 frames, 25 fps, 2046 kbit/s, 7 files without errors or losses at the joins, memory
      does not grow. Gaps of about 165 ms only at start and when writing the exposure to the sensor. Not
      verified: event recording, night.
- [x] `FEAT_OSD` (2026-12-27): `hal_overlay.c` — time and text overlays on the frame via the VPU graphics layer
      (`vpss_set_chn_gosd`, command `0xc04869af`). The mapping written out earlier
      (`FH_VPSS_SetOsd` / `SetOsdAddr`) proved false: these functions are stubs both in `libdsp` and in stock;
      stock puts its text overlays on via `FH_VPSS_SetChnGraphV2`. Verified on the camera: overlay in H.264 and in full
      JPEG, two lines, Cyrillic, changing on the fly, 25 fps without losses, two restarts. Details are in
      `doc/fullhan-api.md`, "Overlay on the frame".
- [ ] Privacy masks: `hal_mask_set` returns -1. The driver has a command (`vpu_set_chn_mask`), but
      stock does not call it and it has never been called on the camera. It only checks
      the numbers and writes nothing to registers: draw masks with the same layer as the boxes (`hal_box_set`).
- [x] `FEAT_MOTION := 1` (2026-12-28), the HAL is in 4.6.
- [x] `audio.c` (microphone into recording and streams) in `ipcam-core` (2026-12-28), hardware via `hal_ai_*`; works on the
      camera (4.6). `speaker.c` plays via `hal_ao_*`.
- [x] `photo.c` (2026-12-26) — into `ipcam-core/src/core`, hardware via `hal_snap_get` / `hal_snap_release`
      (`plat/jpeg_core.c`, `doc/fullhan-api.md`, section "JPEG snapshots"). Verified on the camera: snapshot on
      request at 1920x1080 and 640x360, a photo into the archive with a thumbnail, a video segment thumbnail, MJPEG at 5 fps for
      25 s without video losses.
- [x] A full frame at `photo_quality=99` (1.27 MB) did not fit into the 1 MiB buffer — the buffer was enlarged, verified on the
      camera. A retry at lower quality on overflow was added, but it has not triggered on the camera.
- [x] **Stopping `vrec` crashed the kernel** (2026-12-27): we were closing `/dev/media_process` before `/dev/isp`. Closing
      it frees the object table, and the VPU calls a function through that table from an interrupt. The old order crashed
      on the 2nd stop, and markers showed exactly that window. Now the sensor first, `media_process` last.
- [x] Abnormal death of `vrec` (2026-12-27): `kill -9` crashed the kernel one time in four. Now the descriptors are held by
      a guard process (`plat/video_guard.c`): it stops the sensor after a killed `vrec` and closes the devices, and a new
      `vrec` waits for it. On the camera: 17 deaths under video (SIGKILL and SIGSEGV) and 8 early in startup without crashes.
      Real memory exhaustion and the death of both processes at once are not verified; the safety net for them is a reboot
      5 s after a panic.
- [x] `npu.c` (2026-12-28) — into `ipcam-core/src/core`, hardware via `hal_npu.h`; `FEAT_NPU := 1` (4.6).

### 4.6 Hardware features ◑ — motors, light, person detection, microphone and motion work; sub-items remain

- [x] **Motors** (2026-12-26): GPIOs taken from stock's `p_ptz_init` (pan 38,37,42,41; tilt 0,1,2,3), `hal_ptz.c`
      rewritten to use ioctl, `ptz.c` in `ipcam-core` separated from the motor driver. Verified on the camera: homing (26 s),
      step, travel until release, stop, reversal on the move, limits, presets, restart without homing and return
      to the last position after a reboot.
- [x] Real travel checked against stock by frames: pan ~8200 steps from end stop to end stop (stock 8000), tilt taken as 1200 (refined later: ~1115, limit 1100).
- [ ] Frame loss while the motors move (up to 40 %): find out whether it is interference on MIPI and whether stock has it.
- [x] Preset thumbnails (2026-12-26): snapshot on saving and re-shooting via `thumb=<slot>` verified on the
      camera. Display on the page in a browser is not verified.
- [ ] Motor travel in degrees (350 and 92) is an estimate, not a measurement.
- [x] Tilt limit lowered from the factory 1200 to 1100 (2026-12-29): the head hits the stop at ~1115–1120 steps, and driving to the edge
      threw the count off by 40–50 steps until the next homing, and the presets and zones with it.
- [x] Motion on `bgm.ko` (2026-12-28): `hal_motion.c` delivers a 16x9 map of levels 0..5 five times a second.
      There is no background modelling in this chip, there is comparison with a reference frame; the `FH_BGM_*` library does not fit the
      module, the protocol is our own (`plat/bgm_core.c`, `doc/fullhan-api.md`, "Motion"). Verified on the camera:
      synthetic frames, an empty map for a static scene, triggering when the camera is rocked, `kill -9`.
      - [x] A person in the room (2026-12-28): the map follows them across the frame, levels up to 5, zero right after they leave.
      - [x] Night with IR without a person (2026-12-29): a static scene stayed empty for 145 s, a camera shift is visible. Day/night
            switching changes almost the whole frame, but zones are muted during that time.
      - [x] A person at night with IR (2026-12-29): the map follows them, levels up to 5, zero after they leave; the NPU recognizes them
            (0.91–0.94), recording on persons started and ended.
      - [ ] Check a person far away (the room is small) and a long run.
- [x] NPU on `nna.ko` (2026-12-28): person detection works in `vrec` without vendor libraries, recording on persons
      verified. The API was taken from the stock `ipcam` and `nna.ko`. Only the sub-items below are open.
      - [x] The model and how stock processes it (2026-12-27, from code and file, without running on the camera). The accelerator is
            Fullhan's own, not VeriSilicon: `.nbg` models made for other chips do not fit. There is one class, person,
            input 512×288 RGB888 (VPSS channel 2, 5 fps). Not YOLO: 4 pairs of uint8 tensors "class, box",
            12240 square anchors (24/48/96/192 px), NMS 0.35, network threshold 0.2, then
            100 − sensitivity (%). `src/core/yolo.c` does not fit.
      - [x] The `hal_npu.h` contract (2026-12-27): the HAL returns ready boxes as fractions of the frame, class names and
            inference time; tensor decoding and NMS are the platform's job.
      - [x] Contract extended when `npu.c` was moved (2026-12-28): `hal_npu_open` / `hal_npu_close` — the pipeline input,
            also on the fly; `hal_npu_frame` / `hal_npu_release` — the inference frame.
      - [x] Running through `/dev/nna` (2026-12-27): `src/plat/nna_core.c`, probe `nnaprobe`, frames from a file,
            with `vrec` running. 25 inferences without errors, 84–89 ms per inference including ioctl. On two
            pictures 4 people were found (0.85–0.97), no boxes on a gray field. Decoding still on the PC:
            `custom/tools/nna_post.py`.
      - [x] Live frame and a decoder in C (2026-12-28): `hal_npu.c`, `plat/nna_post.c`. The frame is taken from VPSS channel 2
            (`vpss_get_frame`) and handed to the network by physical address, without a copy and without binding. Verified on the
            camera with the `npuprobe` probe (`vrec` stopped): 151 inferences without failures, 8.3 per second, network 85 ms,
            decoding 5 ms, the encoder holds 25 fps; a person sitting in front of the camera scored 0.97–0.99. The kernel survives restarting the network and
            `kill -9` in the middle of an inference (twice): `/dev/nna` was added to `video_guard.c`. The decoding
            matches `nna_post.py` at thresholds from 0.15. The color order in the channel is RGBA, not BGRA.
      - [ ] Threshold on live scenes: people far away, in the dark with IR, an empty room (false positives).
            First observation (2026-12-28): the person left, and over 85 s the network gave 0.50–0.61 four times in one spot,
            where an armchair stands — these look false. A sitting person scores 0.97–0.99, one entering from the side 0.78–0.87.
            On the camera the threshold was raised to 65 (`npu_thr` in `vrec.conf`), `defaults.c` still has 50; not
            confirmed with a frame of an empty room.
      - [x] Enabled in `vrec` (2026-12-28): `npu.c` moved into `ipcam-core`, `FEAT_NPU := 1`. On the camera: a person
            was found 0.3 s after the network loaded (0.97–0.98), a photo was taken on appearance, `GET /npu/frame` returns
            the correct frame with a box, stopping and restarting are clean. 3 inferences per second, 85 + 5 ms.
            0.65 MB of video memory remains.
      - [x] Recording on persons (`rec_mode=1`) verified on the camera on 28.12.2026: a file is opened when
        a person appears, closed 15 s after the last detection, and not created without people; the second event
        started with 7 s of pre-recording (`event_pre`=5, rounded to a keyframe). The frame ring is 2816 KiB,
        about 14.5 MB of RAM free. Gaps of about 0.16 s occur early after startup and while the head turns.
        Long (hours) operation in this mode is not verified.
      - [ ] The "AI" tab has not been checked in a browser.
      - [x] Boxes on the video itself (`osd_items=boxes`, 2026-12-28): VPU layer 1 over the whole frame, 1 bit per pixel, 253 KiB
            (`hal_box_set` in `hal_overlay.c`). The box is visible in H.264 and in the full snapshot. An ISP startup bug was in the way:
            `0xf8` was given the address of the statistics buffer instead of the table with the palette (`isp_core.c`).
      - [ ] Motionless people: stock counts a box only if it overlaps motion from the last 3 s
            by ≥ 0.3. Decide whether to replicate this filter.
      - [x] Model on the card (2026-12-28): `custom/tools/get_model.sh`, `custom/app/models`; not kept in git.
      - Other classes: the stock code has a `c2det.nbg` branch (network type 3), the file is not on the flash. This is "person and
        vehicle": in the open code of the same family `FN_DET_TYPE_C2 = 3 // 人车检测`, input 512×288
        (`anmthu008/pupanvr`, `fy_comm_nna.h`). No suitable file has been found (2026-12-27): the KEVIEW H43 dump only has
        `persondet.nbg`, byte for byte the same; the EZVIZ `DS-2CD2443G2-IW-W` firmware has a file, but it is encrypted and 3.4 MB.
        No tool for building Fullhan models has been found.
- [x] Audio, speaker (2026-12-27): works in `vrec` and from the page, only the last sub-item is open. Stock analyzed (stock-architecture.md, 3.8): the codec is built in, driven by the ARC
      core, `FH_AC_*` are requests through `/dev/rtxbus`; the amplifier is GPIO 26, enabled by zero; the voice prompts are
      raw 8 kHz A-law. Output is `hal_audio.c` (`hal_ao_*`), probe `aoprobe`.
      - [x] `aoprobe` on the camera with `vrec` running (2026-12-27): `init`, `tone`, `alaw` without errors, memory
            0xbfff5000/0x9000 as on stock, output proceeds at the pace of the audio, video loses no frames.
      - [x] By ear (2026-12-27): a 1000 Hz tone and the stock `online` prompt at volume 80 sound clean.
      - [x] `speaker.c` in `ipcam-core` switched from ALSA to `hal_ao_*`, `FEAT_SPEAKER := 1` (2026-12-27).
            As part of `vrec` on the camera: doorbell, siren, the file `online.g711a` from `custom/sounds`, stop by
            command, `GET /speaker` — no errors, video 25 fps. Works at 16 kHz.
      - [x] By ear through `vrec` (2026-12-27, 16 kHz, volume 70): the doorbell, siren and phrase sound clean.
      - [x] Playback through the web interface (2026-12-27). The page and `api.d/speaker.sh`
            are common and were already on the card; the stock voice prompts were missing: `appfs` is not
            mounted in the new boot. `custom/tools/get_voices.sh` puts them from the dump into `custom/voice` on the card
            (12 of them, not kept in git), `SPK_VOICE_DIRS` and `STOCK_VOICES` in `cgi-bin/api` point there.
            Via the API on the camera: list, `play=doorbell`, uploading our own WAV, playing, deleting.
      - [x] The page in a browser (2026-12-27): the "Speaker" card works, the sound is clean.
      - [ ] Not verified: voice from the browser (WebRTC) to the speaker, long playback.
- [ ] Audio, microphone. Capture is `hal_audio.c` (`hal_ai_*`), probe `aiprobe`; `audio.c` moved into `ipcam-core`
      and encodes AAC itself (`vo-aacenc`, `custom/tools/build_aacenc.sh`), `FEAT_AUDIO := 1`.
      - [x] `aiprobe` on the camera with `vrec` running (2026-12-28): 8 and 16 kHz, steady pace, no gaps, gain
            changes; the timestamp clock is the same as for video.
      - [x] `audio.c` on the PC with a fake microphone (`make check-audio`): audio timestamps agree with the input within 4 ms, muting,
            A-law, packets for the file. The encoder on the camera takes about 2 % of the CPU.
      - [x] As part of `vrec` on the camera (2026-12-28, AAC 16 kHz): a 59 s `.ts` recording without audio breaks, RTSP over TCP,
            packets in WebRTC without loss, enabling and disabling via the API, gain and AGC on the fly; 25 fps.
            The default is `audio=off`.
      - [ ] Voice by ear and level selection: at the stock step 18 a quiet room is about −86 dBFS, at 31 with AGC sounds
            are visible (peak −7). Long operation, `g711a` and event recording with audio are not verified.
      - [ ] ARC echo cancellation (`aec`): check with the speaker. It is off for now, conversation is half-duplex.
- [ ] Illumination: IR, white light, IR-cut, photoresistor — stock has all four. The pins and
      logic were taken from `ipcam` (stock-architecture.md, 3.7); IR-cut, IR and
      white light are confirmed on the camera. `hal_light.c` is written and checked
      with the `lightprobe` probe. `light.c` was moved into `ipcam-core`, and with `FEAT_LIGHT=1`
      it works in `vrec` on the camera (2026-12-26): night with IR in black and white, return of color, white light with a timer —
      all by commands. The default mode is off. Getting stuck in night mode (light that changed within the first 4 s
      after turning on IR was attributed to the camera's own lamp) is fixed: IR goes off for 1.5 s and the sensor is measured
      without it; checked only with a model on the PC. Remaining: the sensor in the dark and the day/night automation live.
      The threshold slider and reset on the page take the board's numbers from `vrec` (`def_*`, `sensor_max` in `light`).
- [x] Wi-Fi `atbm603x` by our own means — done in 3.3 (`svc/wifi.sh`), module and programs from the card.

### 4.7 Network and interface ◑ — platform-independent

- [x] **RTSP works** (2026-12-26): `rtsp://<camera>/stream`, port 554, TCP and UDP, password is `rtsp_auth`.
      Build: `custom/tools/build_live555.sh` once, then `build.sh`; `vrec` grew from 113 to 302 KB.

      There was no need to pass SPS/PPS separately: the common `rtsp.cpp` takes them from `hal_venc_header`, puts them into the SDP and
      inserts them before each IDR, and requests an IDR for every new client. Checked by receiving RTP on the camera
      itself: 7 IDRs in 12 s, SPS and PPS before each one.

      What the move to musl 1.2 cost, where `time_t` is 64-bit even on 32 bits:
      - `%ld` for `tv_sec` in the SDP shifted the arguments, and `vrec` crashed on the first DESCRIBE with the right password (patch 0002;
        the build now uses `-Werror=format`);
      - the delay queue wrote the time through a `long&` (`-DTIME_BASE=time_t`);
      - objects did not depend on `board.mk`: after `FEAT_RTSP := 1` the other modules would have kept the RTSP stubs.

      Verified: three clients at once, joining mid-stream, an 80 s session (the timeout is 65), a client not
      reading for 25 s next to a healthy one, restarting `vrec` with a client connected. 25 fps frames without decoding
      errors. When a new TCP client joins, the timestamps of the others shift once by about 0.1 s: live555
      re-anchors the base.

      Not verified: UDP over the network (the development PC is a VM behind NAT, UDP was received only on the camera itself) and Wi-Fi.
- [x] **Autostart of `vrec` from the card** (2026-12-26): `start.sh` → `app/run.sh` → `vrec`, checked with a reboot. The
      RTSP password is `rtsp_auth` in `app/vrec.conf` on the card (not kept in git, the template is `vrec.conf.sample`). Not via `ARGS`:
      `run.sh` writes them to syslog. `vrec` starts at second 5, before the network; recording runs from second 6. Before 2026-12-27
      it started at second 15: without an address live555 waited 10 s for DNS (patch 0003 in `ipcam-core`, needs `build_live555.sh`).
- [x] **Web page and HTTP API** (2026-12-26): `http://<camera>`, user `admin`. Live video on the page is
      WebRTC (`FEAT_WEBRTC`, UDP 8555): `custom/tools/build_webrtc.sh` once, then `build.sh`; `vrec` grew to 741 KB.
      Checked with a browser on the local network: 25 fps without loss, reconnection after a restart and a reboot.
      Fixed in `ipcam-core` along the way: `vrec -S "" -T` was rejected by the defaults check (`api/video` answered 500);
      `cksum` in `api` replaced with `md5sum` — our busybox does not have the former.
      `audio` answers 500: the board does not have the function, while `deploy.sh` installs all the handlers. It does not bother the page.
      `light` works since 2026-12-26, `osd` since 2026-12-27.
- [x] API access: Basic auth as user `admin` with the password from `/etc/shadow` (the default of
      `start.sh`, `/:admin:*`), the user scheme from 4.4 is ready. `etc/httpd.conf` on the card
      overrides it.
- [x] Recording to SD and archive (2026-12-26): continuous recording to `/mnt/rec/video`, the recordings partition
      is linked into `www/rec`, the archive and thumbnails are visible on the page.
- [ ] Storage when full: deletion of old recordings by `store.c` has not been verified on this camera
      (the partition is 115 GiB and will not fill up by itself — test with a lowered threshold).
- [x] Zones (`zones.c`) and event recording (2026-12-28): events start and end, `rec_mode=2` writes
      a file with audio per zone, it is closed and decodes. Motion was imitated by rocking the camera with `ptz=0`.
      - [x] Drawing zones on the page (2026-12-29, headless Chromium, mouse and touch): drawing, cancel, editing,
            saving, page reload, deletion.
      - [x] A live event on the page (2026-12-29, motion by rocking the camera with `ptz=0`): red zone, badge, zone
            row, list with a thumbnail, end of the event, the photo opens.
      - [x] "persons" and "motion + persons" modes (2026-12-29, a person walking past at night): events on the left and right in turn.
            Fixed in `zones.c`: a box clipped by the bottom of the frame did not count in a zone reaching the very bottom.
      - [x] "lasting 0 s" in the list while an event is in progress (2026-12-29): the page computes the duration from the camera clock.
      - [x] Zones follow the scene when the camera turns (2026-12-29): `ptz_pan_shift = -44`, `ptz_tilt_shift = 213` in
            `defaults.c`, measured from frames. The mismatch between zone and scene is up to 1 % of the frame for travel of 150 pan and 50 tilt steps.
            When the camera looks toward the ceiling (tilt < 780), pan shifts less and rotated: the zone will move further than the scene.
      - [x] Tilt backlash (2026-12-29): approaching from above and from below differed by about 8 % of the frame in height. `ptz.c` remembers the side
            of approach and adds steps when the direction changes (`ptz_tilt_backlash = 36`). On the camera the difference became at most
            0.6 % at tilts 700, 888 and 1000, after stopping on the move and restarting `vrec`.
      - [x] Pan backlash (2026-12-29): `ptz_pan_backlash = 18`, the difference was 14–18 pixels out of 1920, now 0–3. At different
            points of the travel the backlash is 16–21 steps, measured at pan 1850, 2248 and 2650.
- [ ] `deploy.sh` installs the API handlers of all features; install only those enabled in `board.mk`,
      so that disabled ones do not answer 500.
- [ ] RTSP over UDP across the network and any stream over Wi-Fi are not verified.

### 4.8 Reliability and housekeeping ◑ — added 2026-12-27

- [x] **Watchdog** (2026-12-27): [`wdog.c`](custom/app/src/plat/wdog.c), a separate process, started
      from `start.local.sh` before the modules are loaded. Not `vguard`: the hang of 2026-12-26 happened without `vrec`.
      A hung camera is reset after about 35 s. No frames for 5 minutes while the application is meant to be running
      (`/tmp/app.want`, set by `run.sh`) means a normal reboot, no more than three in a row (`etc/wdog.count`).
      Verified on the camera: `kill -9` of the watchdog; a real-time loop that starved all processes (reset after about 36 s);
      a frozen `vrec`.
- [x] Watchdog on a real hang (2026-12-27): polling the ISP window through `/dev/mem` without a pause while
      `vrec` was running killed both ping and SSH in about 7 s; reset after about 34 s, the camera came back by itself. Reading
      nonexistent addresses does not hang the bus: the kernel answers `Bus error`, only `devmem` itself suffers.
- [ ] The hang of 2026-12-26 (the camera vanished from the network and UART without `vrec` running) — cause
      unknown. If it recurs, capture the UART log (`custom/tools/uart_log.sh`).
- [ ] A run of a day or longer: the longest verified one is 30 minutes.
- [x] Clock (2026-12-27): the RTC does not work, recording starts before the time arrives (about 14 s). The first segment and
      photos are written to `19700101/`; once the clock is set, they and the thumbnails are renamed and the empty directory is removed.
      Checked with a reboot. `run.sh` takes `TZ` from `etc/net.conf` itself: a restart over SSH no longer writes names in UTC.
- [ ] Without a network, and after a power loss until the clock is set, files stay in `1970...`, and when space runs short
      the archive deletes them first, even if they are the newest.
- [x] Gaps of about 165 ms when writing the exposure (2026-12-28, `bae4731`): the sensor is no longer stopped on an
      auto exposure step. At night under IR, with rotation: gaps 28–31 → 0. Not verified in daytime.
- [ ] Frame loss while the motors move (4.6): re-measure after `bae4731` — possibly these were the same gaps.
- [ ] Death of `vrec` and the guard at once, real memory exhaustion — not verified (4.5).
- [ ] Outdated comments: about `RMMOD` in [`custom/sd/app/app.conf`](custom/sd/app/app.conf), in `board.mk`
      (2560×1440, "check 1440p"). README, BUILD.md and `custom/README.md` have been rewritten for booting from the card.

---

## Log

- **2026-12-20** — Stage 0 completed; stage 1 started. Found that the SoC is a Fullhan FH8852V201
  (not a Hi3516CV610), got root via `rdinit=/bin/sh`, analyzed appfs/config/run.sh.
  README rewritten for Fullhan (commit `480e6f8`).
- **2026-12-20** — In the live shell: libc uClibc 0.9.33.2 (armhf), the init → rcS → run.sh chain,
  appfs is mounted from `mtdblock2` directly, only `ipcam` arms the watchdog. Found: without
  `mtdparts=` in bootargs the kernel uses its own layout — pass it when working with partitions.
- **2026-12-20** — Booting an rdinit shell with `mtdparts=` checked: `/proc/mtd` shows
  uboot/kernel/appfs/config/data, `mtdblock2` = appfs (squashfs), `mtdblock3` = config (jffs2).
  there is no devtmpfs in the kernel — `/dev/mtd*` nodes are created with `mknod`. Autoboot is interrupted only by
  Ctrl+C/space after the `Hit any key` line (the FIFO is apparently flushed before that).
- **2026-12-20** — Stage 2: `debug` written to config. The initramfs unpacked from the Image (XZ stream
  at offset 4385200): the console has `ttyS0::respawn:/bin/login`, the askfirst shell is commented out —
  on a normal boot you cannot get in without a password. Workaround: from the rdinit shell, fix inittab in RAM and
  `exec /sbin/init`. `import_custom` is not a hook, `system_wapper` does not touch reboot/watchdog.
- **2026-12-20** — Stage 1: stock modules analyzed. vermagic of all of them is `4.9.129 preempt
  mod_unload ARMv7 p2v8`; `media_process` is the root of the dependencies (isp/enc/jpeg/nna/bgm come from it),
  `xbus_rpc` brings up the second ARC core with RT-Thread (`rtthread_arc.bin`, `fa=0xbff80000`).
  The address `mmz=0xA2580000` turned out to be exactly the `mem=38400K` boundary — recalculate it when changing `mem=`.
  Discovered `bgm.ko` (hardware motion detection): it is in appfs, but `load_driver.sh` does not
  load it, although `ipcam` looks for it. The cv2003 sensor is statically linked into `ipcam`, MIPI 1 lane.
- **2026-12-20** — Stage 3 completed: appfs rebuilt (squashfs xz/64K) with a hook in `run.sh`
  (`[ -x config/init ] && config/init &` before the `debug` exit), written to the appfs partition @ 0x280000
  from U-Boot (`sf erase/write`, CRC32 verified). The persistent `config/init` replaces the root hash in
  `/etc/shadow` with its own `$6$` and restarts telnetd. Verified on a normal boot (power
  cycled): login with `telnet <camera address> 2360` as `root` with the chosen password works, ipcam does not
  start, the system is stable. Sources are in `custom/` (the password is not stored in git).
- **2026-12-20** — Stage 2: the key item is closed on hardware. Normal boot, login over telnet:
  `ipcam` does not start (not in `ps`, `/tmp/ipcam` absent), all nine drivers in `lsmod`,
  `eth0` up with address/gateway, `/dev/watchdog` not opened by anyone, uptime ~34 min without
  reboots — so the `debug` exit works exactly as intended. `netstat -lnp`: the only
  listening socket is `telnetd :::2360`, UDP 6789 is closed (the hook kills `system_wapper`); this cannot be checked from outside
  with `nmap` — the camera drops mass scans. Two notes for the future: telnetd
  listens on IPv6, so `/proc/net/tcp` is empty and you have to look at `tcp6`; busybox v1.26.2 is stripped down —
  no `uptime`, no `head`, `ps` takes no options. Wi-Fi stayed DOWN: the driver and `wlan0`/`p2p0`
  are there, but `ipcam` did the association — that is a task for our own runtime.
- **2026-12-20** — Stage 1: `ipcam.lzma` unpacked (5.9 MB ARM ELF, symbols not stripped) and
  the sensor pipeline analyzed. Confirmed: plain `i2c-dev` (`I2C_SLAVE`/`I2C_RDWR`), cv2003 at
  7-bit address 0x35 (alternative 0x36 — 8-bit 0x6a/0x6c in the firmware), 16-bit register
  and 8-bit data (`mode=2` in `SensorDevice_Init`). The detection `FHAdv_MS_sensor_ProbeAndCreate`
  tries CV2003→GC2083→GC2063→GC2053 and checks 0x307a/0x3138. All four initialization
  tables extracted (`Sensor_Cfg_CV2003_MIPI_*`, 52 reg/val pairs each) and the mode table
  `@0x5b8fb0`; VTS in the registers is twice the geometry field (half-lines) — it agrees.
- **2026-12-20** — Stage 4 started with the structure. The common part of the application was split into a separate
  repository, `ipcam-core`: the platform is separated through a HAL
  (`include/hal/` — video, PTZ, illumination, motion, NPU, audio, overlay), the build follows
  the board's `board.mk`. A disabled feature disappears from the binary rather than hanging around as dead code:
  on the ST426 `NPIPES=1` and `sizeof(cfg)=1944`. Checked with the host `cc`:
  17 objects (10 common + 7 HAL) build, only `main` is unresolved.
  `zones.c` (994 lines) is untied from the platform SDK — it takes
  a map of levels 0..5 from `hal_motion`, graded by the platform.
  A find about PTZ: `motor.ko` accepts commands via a plain `write()` to `/dev/motor-N`, the format
  is described by strings in the module itself (`cmd, enable, reverse, num of step, time of pulse(ns)`) —
  there is no need to reverse the ioctls, `hal_ptz.c` is written. The motor GPIO numbers are missing: stock
  assigns them from `ipcam`, and without the assignment the driver refuses to work.
  The main blocker of the stage is the SDK: there is not a single `.so` in `appfs`, all of MPP is linked statically into
  `ipcam`. The API composition was taken from strings (282 names: VPSS 81, VENC 57, AC 43, SYS 40, BGM 33,
  NNA 15), there are no signatures. OpenIPC names the required version — `FH885XV200_IPC_V1.1.0_20210716`
  + FP13, kernel 4.9.129 (matches our vermagic); no public link could be found,
  `git.openipc.ru` did not respond.
- **2026-12-20** — Stage 4, analysis of the stock `config`: it yielded ready-made hardware parameters
  that would otherwise have had to be measured. PTZ: travel of 8000 (pan) and 1200 (tilt) steps, home
  position 4849,1003, directions not inverted. Video: the sensor gives **2560×1440**
  (not 1080p, as had been assumed), the second stream is 640×480, and the picture is flipped on both
  axes (`img_mirror=1`, `img_flip=1`). Confirmed the presence of audio (8 kHz, microphone and speaker),
  IR, white light, IR-cut mechanics and a photoresistor. The numbers are entered in `board.mk`, the facts in
  doc/stock-firmware.md → "Hardware parameters from the stock `config`".
  One more find: `ipcam` works with GPIO through `sysfs` (`/sys/class/gpio/GPIO<N>/value`),
  not through `/dev/mem` — so the motor and illumination numbers can be found by trial right from a shell
  on a live camera, without reversing the binary.
  Stage 4 is split into substages 4.1–4.7: it is clear that there is one blocker (toolchain and SDK, 4.2), and the work
  around it consists of two independent branches (finding GPIOs by trial and splitting the remaining common code).
- **2026-12-20** — Stage 4.2: the SDK is no longer a blocker. In `OpenIPC/firmware` the
  `fullhan-osdrv-fh8852v200` package does not download a tarball but **keeps the binaries right in the repository**:
  19 `.so` (not stripped, some with `debug_info`), 9 `.ko` and the ARC firmware. Coverage of our
  name list is 243 out of 282: VPSS 79/81, VENC 50/57, BGM 33/33, AC 37/43, SYS 34/40; NNA (NPU)
  is missing entirely. The SDK headers were found in `OpenIPC/openfullhan` and taken into `custom/app/sdk/include`:
  basic types, error codes, channel and mask limits, the complete ISP with `ISP_VI_ATTR_S` and
  `isp_sensor_if.h` — the very method table that our `cv2003_mipi_sensor_if` implements.
  Two caveats mean that linking "as is" will not work: their `.so` files are **soft-float**
  versus our **hard-float**, and the `.ko` files are built for **ARMv6 without preempt** versus our
  **ARMv7 preempt** (vermagic must match byte for byte). We do not need the modules anyway — we have working ones
  of our own; the value of the find is in the signatures. The remaining blockers are the toolchain, the float ABI decision
  and the VPSS/VENC structures, which are not in the `openfullhan` headers (it is about sensors and the ISP).
- **2026-12-20** — The scheme for launching our own application is settled: the chain is
  "a minimal hook in flash → `start.sh` on the card → `app/run.sh` → application", plus
  dropbear, httpd with an API, mDNS, HTTPS, ONVIF, MQTT, syslogd, a copy of the logs to the card and upload
  over SSH. A gap was found in the `ipcam-core` boundary: `www` and `api.d` were already there, while
  `jsonfilter` (without it `api` answers 500), httpd and the startup order were not. Moved into
  `ipcam-core`: `runtime/start.sh` (the skeleton of the order; a service is brought up if its script is
  on the card; platform specifics go through `local_early`/`local_late`), `runtime/app/run.sh`
  (supervisor, `oom_score_adj`, `RMMOD`), settings templates, `tools/deploy.sh` and
  `tools/build_jsonfilter.sh` with patches. Not moved out: the entry point (each camera has its own),
  `wifi.sh` (hard-wired to the Wi-Fi module) and utility builds (depend on the toolchain and float ABI) —
  the reasons and the order are in `ipcam-core/doc/runtime.md`. Added to the plan: 3.1–3.3, a user
  scheme via a bind mount of `/etc` and the dropbear host key in the config partition (4.4).
- **2026-12-20** — Toolchain: blocker closed. OpenIPC publishes a ready-made cross-compiler for exactly
  this board — `toolchain.fullhan-fh8852v200.tgz` (97 MB, gcc 13.3.0 + musl, prefix
  `arm-openipc-linux-musleabi-`); the file's existence and name were confirmed with a HEAD request and a listing
  of the first bytes of the archive. The vendor `arm-fullhanv3-...-gcc 6.5.0` is now needed only for kernel
  modules. The float ABI question turned out not to be a matter of choice: `readelf` showed that all 19 SDK
  libraries are soft-float, `Tag_CPU_name "ARM v4T"`, and although the stock `ipcam` is hard-float (VFPv4/NEON),
  MPP is linked into it statically and it does not expose the API. Mixing was tested on a real toolchain:
  `ld: uses VFP register arguments, <obj> does not`, there is no multilib (`-print-multi-lib` → `.;`).
  So the application is built soft-float as a whole, with musl from the toolchain, and does not depend on the
  stock rootfs — hence the open question whether to put OpenIPC on the board as a whole. The `Makefile`
  was switched to `arm-openipc-linux-musleabi-` and `-mfloat-abi=soft` (`-march` stayed armv7-a:
  our SoC is Cortex-A7/V201, whereas OpenIPC builds the V200 revision on ARM1176 as ARMv6;
  the libraries do not care — they are ARMv4T). The toolchain requires
  GLIBC 2.38, so it runs only in the `ipcam-build:24.04` container.
- **2026-12-20** — Toolchain downloaded, set up and checked with a build. `custom/tools/get_toolchain.sh`
  (sha256 `660c33bd…`, mandatory `relocate-sdk.sh`: the paths of the GitHub Actions build machine are written
  inside the SDK) and `custom/tools/build.sh` (the `ipcam-build:24.04` container — on the host
  gcc fails with `GLIBC_2.34 not found`). **All 17 objects** of the ST426 configuration were built with the real
  cross-compiler; only `main` from the not yet separated `vrec.c` is unresolved at link time.
  Linking against the SDK libraries was checked separately and succeeds: `FH_SYS_Init` + `libdsp.so`
  + `libvmm.so` → a working ARM binary, soft-float, `ld-musl-arm.so.1`; there is no
  `uses VFP register arguments` error. Along the way: symbols are not distributed according to their names
  (`FH_SYS_Init` is in `libdsp.so`, `buffer_malloc_withname*` in `libvmm.so`), `libdsp.so` does not
  declare dependencies in `NEEDED` — set the `-l` order by hand; `libc.so.0` (uClibc)
  is covered by a symlink to musl `libc.so`, as OpenIPC does for Goke; the `uclibc-compat` package
  is not needed for Fullhan. `.DEFAULT_GOAL := all` was added to `mk/common.mk` of the common repository:
  the board project declares `all` after `include`, and without this `make` with no arguments silently
  created the build directory instead of building.
- **2026-12-21** — Stage 4.3, capture: both of yesterday's blockers are closed, but a third one surfaced,
  at least an understandable one. Wrote the **cv2003 sensor driver** and a **wrapper around `__assert`**;
  `libisp`+`libispcore` link with our musl binary, the driver registers with the ISP,
  uploads the mode, the ISP polls it. The risk with the driver was removed by the stock method
  table (124 bytes @`0x5b923c`) matching **slot for slot** `isp_sensor_if.h` — 31
  pointers, `data` = NULL: the vendor header describes exactly our ISP build.
  Something important for the plan came out: **the sensor can only do 1080p**, and the stock 2560×1440 is
  upscaling on VPSS channel 2 (the ISP and input are configured for 1920×1080 with hardcoded constants).
  There is no point chasing 1440p at the input, it physically does not exist.
  A useful technique of this round is **comparing with someone else's implementation for the same sensor**
  ([`openhisilicon#283`](https://github.com/OpenIPC/openhisilicon/pull/283), a Hisilicon
  platform). It gave both a confirmation (their gain formula `256/(256-c)` reproduces
  **all 249** entries of our table taken from `ipcam` — two independent sources
  agreed) and a discrepancy: they write the exposure time directly, we write it as the inversion
  `VTS*2 - 2*intt`. It was settled not by arguing over trust but by **measuring on the live sensor**: after the stock
  table the registers hold `VMAX=2700`, `exp=6` — the direct interpretation would give an exposure time of 6 lines out of
  1350, i.e. a black frame, while inversion gives 1347. In the related `majestic#355` about that
  driver people were in fact complaining of a dim picture and fixing the inversion — exactly that symptom.
  The lesson worth taking away: treat someone else's implementation as a **pointer, not as the truth**,
  and close every discrepancy with your own measurement.
  The main find: **the mismatch of `ioctl` numbers between the 2021 libraries and the 2022
  modules turned out to be systemic**, not a one-off: it is the same disease that a year ago was
  taken for an "MPP version incompatibility" with the encoder. The structure size is part of the
  command number, the structure grew — the number diverged. For the ISP **eight** such
  mismatches were found, all checked by calls on the camera, and all are cured by **intercepting `ioctl` in our own
  binary**: the libraries call it through the PLT, and a symbol from the main binary takes precedence over
  libc — no need to patch the `.so` or set `LD_PRELOAD`. It works: chip info is read
  (`0x8503`). For VPSS the mismatch goes deeper — not in size but in numbering: `libdsp` sends
  commands with type `'V'` to `/dev/media_process`, where there is no such type at all, while they live in
  `isp.ko` with type `'i'` and `nr` greater by **100** (57 out of 62 matched; on hardware
  `0xc0f4696a` answers `0x80094081` — "command recognized", versus `ENOTTY` for the
  library number). This is the only remaining blocker for the first frame.
  Separately noted is **what not to do**: iterating over `nr` in sequence crashed the kernel at `nr=102`.
  Take the numbers from the analysis of the `.ko` and check them one at a time. And in reserve: `/proc/driver/isp` has
  `colorbar_[fps]` — a test pattern without a sensor, which can separate "capture does not
  work" from "encoding does not work".
- **2026-12-24** — Stage 4.3: **there is a picture, there is no chroma.** *(The conclusions about color were withdrawn on
  2026-12-26, see the last entry.)* The frame reaches the channel buffer,
  the luma is alive (187..230, 42 gradations), auto exposure converges (46 → 106 with a target of 108).
  A cause that was closed (`d022b6d`): the module mask was being overwritten by `ioctl ARM_VI`, so it is now
  set again immediately before the pipeline is started. Along the way: R and B of the white balance were
  swapped — the table generator took the values from `.rodata` without applying
  the Bayer layout.

  Chroma: U and V are exactly 128 in all 522240 samples. The hardware writes Y and does not write UV (the luma
  buffer changes between snapshots, the chroma buffer does not). Checked and matching stock
  bit for bit: the RGB→YUV matrix, CCM, saturation, white balance, Bayer pattern, the whole
  output pipeline (UV address and stride, channel enable and mode bits, scaling), chroma
  offset. Of the 70 stable discrepancies **all** are outside the chroma pipeline. The `ioctl`
  sequence was also compared: of the 27 missing commands, stock itself does not call `SetYCmeanMode`,
  `SetRGBPreAttr`, `SetDefaultScalerSize`, and `GetYCmean` is a statistics read.

  Two conclusions had to be **withdrawn**, both because of the measurement method:
  1. "Nothing to fix, the scene is gray" (`ba066ac`) — the light in the room was on.
  2. "Stock does produce chroma" — our live memory was being compared with someone else's static one: with stock
     the buffers at `0x1350`/`0x1354` do not change at all while the counters grow, and that includes the luma
     too. Stock does not write frames at these addresses.

  Hence two rules, each of which cost a round of work. **Some ISP registers are banked**: with a live
  pipeline a single read catches now one bank, now the other (the block `0x0690..0x06b4` gave 14
  zeros out of 20 for us and 15 out of 20 for stock — the same). Take the snapshot on a stopped
  pipeline: start it in the usual way, then clear bit 0 at `0x0100`; with `--no-start`
  it cannot be done — the tables are not uploaded. And **compare live with live**: before drawing a conclusion from
  memory contents, make sure that it changes between snapshots.

  Next step: find out where stock actually puts the frame. It does not call `FH_VENC_Submit_ENC` or
  `StartRecvPic`; `FH_SYS_BindVpu2Enc` sends `ioctl 0xc0104d00` to
  `/dev/media_process` — we do not do this binding, but `media_object_bind` only keeps
  records, and neither `isp.ko` nor `enc.ko` imports `media_object_get_bind`.
- **2026-12-26** — **The camera runs on its own environment from the card, the capture pipeline works without stock.**
  The "card → own, no card → stock" fork is written into the env (`187d759`), SSH responds right after
  boot (`a7e1dfd`), nine kernel modules load from the card (`3cd002a`). The frame became color:
  it was our ISP setup that made it gray, not the sensor and not the `SCAN` mode (`b4cacac`); then
  auto white balance and a color matrix were added (`e1b5788`).

  Why the bug lasted so long: the reference was register snapshots of stock started by hand, and it
  produced a gray frame itself. **A match with such a reference proves nothing**; what settled it was writing registers
  on a live stream and checking against real objects.

  Next step: the first H.264.
- **2026-12-26** — **The first H.264 and `vrec` on our own pipeline.** Details in 4.3 and 4.5. Two old
  conclusions turned out to be wrong and had been keeping the encoder closed: "`media_object_bind` only keeps records" and
  "only `hw_rc_type=2` works". The second would have given a seemingly working stream with a bitrate three times higher
  than requested — only measuring the file size revealed the error.

  Next step: RTSP.
- **2026-12-26** — **`vrec` ran 30 minutes without failures, color fixed.** Details in 4.3 and 4.5. The conclusion
  "`0x0e08` does not affect chroma" was drawn in black-and-white mode and is wrong. Before the run the camera once
  vanished from the network and did not answer over UART, without `vrec` running; a power cycle helped, the cause
  is unknown.
- **2026-12-26** — **RTSP: the camera can be watched live.** Details in 4.7. The code was ready in `ipcam-core`, the time went into
  the 64-bit `time_t`: the compiler warned about it while building live555, but the warning got lost in the log.
- **2026-12-26** — **The application starts by itself.** After the camera is switched on, with no human involvement, recording to the card,
  RTSP with a password and live video on the control page (WebRTC) are running. Details in 4.7.
- **2026-12-26** — **Picture sharpness.** It was not the lens that smeared the frame but noise reduction: the ISP startup tables set it
  to full, stock then weakens it every frame according to gain, and we have no such control. YNR, NR2D and NR3D are bypassed
  (bits 3 in `0x2c`, 17 and 16 in `0x28`), at gain from 4x NR3D comes back. The dark mode has not been verified on the camera.
- **2026-12-27** — **Plan checked against the code.** Stage 2 and the `FH_VPSS_*` item in 4.2 were closed as done
  differently (booting from the card instead of a hook; our own VPSS instead of `libdsp`). `conf.c` and `osd.c` are marked in 4.5,
  API access and the archive in 4.7. Found: Wi-Fi does not work after the move to booting from the card;
  the speaker sits in the unmerged branch `audio-speaker`. Section 4.8 added.
- **2026-12-27** — **Watchdog** armed (4.8). In the camera's kernel `fh_wdt` is built in a different mode from the one in the
  OpenIPC source by default: the kernel timer does not feed it, and the reset comes on the second expiry, i.e. after two periods.
- **2026-12-27** — **Text overlays on the frame** (4.5): `hal_overlay.c` on the VPU graphics layer. The `FH_VPSS_*Osd*` functions that
  the plan relied on turned out to be stubs in both MPP builds; the working command was taken from the stock
  `FH_VPSS_SetChnGraphV2`. The layer sits before the encoder, so the time is visible both in recordings and in the full snapshot. Masks and
  person boxes remained open.
