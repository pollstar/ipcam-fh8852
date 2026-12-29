**English** | [Русский](README.ru.md)

# Autoboot "card → own system, no card → stock"

A mechanism by which a camera with a prepared card boots our environment (without the stock
ipcam and vendor holes), and without the card — pure stock. Works by itself, without UART. Full description and
rationale — [doc/stock-firmware.md](../../doc/stock-firmware.md), section "Boot". Step-by-step installation —
[BUILD.md](../../BUILD.md).

## How it works

1. **U-Boot env (`bootcmd`)** says to try `boot.scr` from the card, otherwise stock:
   `fatload mmc 0:1 0xa1000000 boot.scr; source 0xa1000000; bootupdate 3; sf probe 0; sf read 0xa1000000 0x40000 0x240000; bootm 0xa1000000`
2. **`boot.scr`** (from `boot.cmd`): loads the stock kernel from NOR + our `uRamdisk_prod` from the card.
3. **`uRamdisk_prod`**: stock rootfs + our `rcS` (instead of the stock one it runs `custom/start.sh`,
   does not touch `ipcam`). `/init` remains the stock busybox (login on ttyS0 is alive).

## Files

- `boot.cmd` — source of `boot.scr`. WITHOUT `#` comments (U-Boot does not understand them) and without `&&`.
- `rcS` — our `/etc/init.d/rcS`, put into the initramfs instead of the stock one.
- `get_rootfs.py <dump> <directory>` — extracts the stock rootfs from the flash dump.
- `build.sh <rootfs> [out]` — builds `boot.scr` and `uRamdisk_prod` in `out/`.
- `write_env.py` / `write_env.sh` — writing `bootcmd` into the flash env from Linux (NOT `saveenv`).

## Build and installation

```sh
# 1. extract the stock rootfs from the flash dump (once)
python3 custom/boot/get_rootfs.py dump/full.bin rootfs

# 2. build the images
custom/boot/build.sh rootfs custom/boot/out

# 3. put them in the ROOT of the card (mmc 0:1, next to custom/)
cp custom/boot/out/boot.scr custom/boot/out/uRamdisk_prod <card>/

# 4. write bootcmd into env (once; mtd0 = U-Boot partition, there is a backup dump)
#    see write_env.sh
```

## Drivers

`appfs` is not mounted in this branch, `/usr/app` is empty, so the stock `.ko` files and
`rtthread_arc.bin` lie on the card in `custom/driver/`. They are loaded by `load_drivers` from
`custom/sd/start.local.sh` (`local_early`) in the order of the stock `load_driver.sh`, last —
`bgm.ko`. To put them on the card:

```sh
custom/tools/get_drivers.sh              # from dump/appfs, with sha256 verification
custom/tools/deploy.sh admin@st426       # or --local to a removed card
```

Wi-Fi is in `custom/wifi/`: `atbm603x_comb_wifi.ko` (the chip firmware is inside the module, there is no separate file) and the stock
`wpa_supplicant`, `wpa_cli`, `hostapd`. The module is loaded by the same `load_drivers`, last. The uClibc libraries for
the programs are in the initramfs itself.

## Rollback

- Remove the card → the camera boots stock (bootcmd tries boot.scr, does not find it → stock).
- Restore the stock bootcmd: `flashcp` `dump/mtd_uboot.bin` back.
- Full flash rollback: a programmer and the full dump of this camera.
