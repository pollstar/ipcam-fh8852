**English** | [Русский](README.ru.md)

# Binary analysis (outside the repository)

The directory is deliberately excluded from git: unlicensed vendor code, 55 MB.
The files are restored from the camera and from `custom/app/sdk/lib` — see below.

| file | what it is | from where |
|---|---|---|
| `ipcam-stock.bin` | stock application, static, **with symbols** (11951 functions) | `/usr/app/bin/ipcam.lzma` on the camera, `lzma -d` |
| `ipcam-stock.txt` | its disassembly, 1.1 million lines | `objdump -dC ipcam-stock.bin` |
| `ispcore.txt` | our `libispcore.so` V1.1.0.P12 | `custom/app/sdk/lib` |
| `libisp.txt` | our `libisp.so` | same |
| `isp_ioctl.txt` | `isp.ko`, table of 95 commands of type `'i'` | module from the camera |
| `isp.ko` | the ISP module itself | `/usr/app/driver/isp.ko` on the camera |
| `isp_ko.txt` | its disassembly — the command handlers in full | `objdump -d isp.ko` |
| `mp.txt` | `libdsp.so` (VENC/VPSS/SYS) | `custom/app/sdk/lib` |
| `again_tbl.txt` | sensor gain table | captured from stock |

## How to regenerate

```sh
# stock application from the camera
ssh st426 'cp /usr/app/bin/ipcam.lzma /tmp/ && cd /tmp && lzma -d ipcam.lzma'
scp st426:/tmp/ipcam custom/app/doc/disasm/ipcam-stock.bin

# disassembly (the toolchain lives only in the container)
docker run --rm --user "$(id -u):$(id -g)" -e HOME="$HOME" -v "$HOME:$HOME" -w "$PWD" \
  openipc-build:24.04 bash -c \
  'toolchain/arm-openipc-linux-musleabi_sdk-buildroot/bin/arm-openipc-linux-musleabi-objdump \
   -dC custom/app/doc/disasm/ipcam-stock.bin' > custom/app/doc/disasm/ipcam-stock.txt
```

## What it is for

Stock works with the same driver as we do, but is built with ISP **V1.1.1 17.0.x**,
whereas our libraries are **V1.1.0.P12**. Hence all the differences in `ioctl`
numbers and formulas. The symbols have been preserved in stock, so it serves as a reference:
any function of ours can be compared with its working counterpart.

The conclusions of the analysis are in `custom/app/doc/fullhan-api.md`.
