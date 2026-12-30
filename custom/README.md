**English** | [Русский](README.ru.md)

# custom/ — own environment and application of the camera

How to build and install — [BUILD.md](../BUILD.md). How it is designed — [own-architecture.md](app/doc/own-architecture.md).

## What is where

```
custom/
  boot/                 booting from the SD card: boot.scr, root FS, bootcmd edit
  config-init.sh        former entry point (config/init hook), not used
  sd/                   what lies on the card and is edited on a PC or over SSH
    start.local.sh        platform steps for ipcam-core/runtime/start.sh
    etc/net.conf          network, time, ports
    etc/passwd.add        own users (appended to the stock /etc/passwd)
    etc/shadow.add.sample sample: password hash; your shadow.add does not go into git
    app/app.conf          what ipcam-core/runtime/app/run.sh launches
  app/                  own application (video pipeline), see app/board.mk
  tools/                build and deployment
    get_toolchain.sh      toolchain (soft-float musl, FH8852)
    get_sources.sh        source archives for build_*.sh
    docker_image.sh       Docker image for the builds (docker/Dockerfile), called automatically
    build.sh              application build in a container
    build_live555.sh      live555 for RTSP: once, before build.sh
    build_webrtc.sh       mbedTLS and libsrtp for WebRTC: once, before build.sh
    build_aacenc.sh       vo-aacenc, AAC encoder for the microphone: once, before build.sh
    build_static.sh       static busybox and dropbear
    build_jsonfilter.sh   jsonfilter (needed by the HTTP API)
    build_https.sh        lighttpd for svc/https.sh
    build_onvif.sh        ONVIF server for svc/onvif.sh
    build_mqtt.sh         mosquitto_pub and mosquitto_sub for svc/mqtt.sh
    get_drivers.sh        stock .ko files and ARC firmware from dump/appfs → to the card, into driver/
    deploy.sh             deployment to the card: over SSH, or --local to a removed card
  sensor/               cv2003 sensor registers
```

The common part (boot order, application supervisor, web page and HTTP API, deployment) is
in `core/` (submodule `ipcam-core`); the boundary and the extraction queue are in `core/doc/runtime.md`.

## How it boots

```
U-Boot (bootcmd) → boot.scr from the card → factory kernel + uRamdisk_prod
  → rcS (custom/boot/rcS) mounts the card at /mnt/sdcard → custom/start.sh
  → start.local.sh: kernel modules, motors → svc/ services → vrec application
```

The `custom/disable` file on the card turns off everything of our own: `start.sh` is not run.

Previously the entry point was a hook in a rebuilt appfs. It is described in
[doc/stock-firmware.md](../doc/stock-firmware.md#the-old-method-the-debug-file-and-the-configinit-hook).

## Passwords and MAC

They are not stored in git. `shadow.add` and `authorized_keys` are in `.gitignore`, the repository holds only `shadow.add.sample`; `MAC` in
`sd/etc/net.conf` is empty, you write your own on the card.

## Logging in with a key and with a password

Both methods work.
The key goes into `sd/etc/authorized_keys` (one or several, one line per key):

```sh
ssh-keygen -t ed25519 -f ~/.ssh/ipcam -N ""
cp ~/.ssh/ipcam.pub custom/sd/etc/authorized_keys
```

Then on every boot `start.sh` copies the file into the home directory from
`passwd.add` (`/tmp/home/admin/.ssh/`) and sets 700/600 — without these permissions dropbear
ignores the key. The directory has to be in `/tmp`: FAT has neither permissions nor an owner,
while `/tmp` is tmpfs, so the layout can only be verified by a reboot.

Password login keeps working (`DROPBEAR_SVR_PASSWORD_AUTH 1`) — the key does not
cancel it. This is intentional: the password is needed when a fresh card has no key yet.
To leave only the key, just remove `shadow.add` from the card.

Two pitfalls when connecting from the host:

- `sshpass` without `-o PreferredAuthentications=password` gets
  `Permission denied` — the client manages to use up its attempts on keys;
- `scp` does not work with this camera: dropbear is built without the server side of it.
  Small files: `ssh st426 'cat > file'`, large ones directly onto the card.

SSH responds right after boot thanks to the random number generator seed on the card
(`etc/seedrng/seed.credit`, function `seed_random` in `sd/start.local.sh`). A new card has no seed
yet: the first boot stays silent for ~2 minutes with port 22 open — this is not a hang, the kernel
is gathering entropy. The file is secret, do not copy it to another camera.
