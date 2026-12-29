#!/usr/bin/env python3
"""Extracts the stock root filesystem from a flash dump: it is embedded in the kernel as an initramfs.

  python3 custom/boot/get_rootfs.py dump/full.bin rootfs

A full dump (8 MB) or just the kernel partition will do. No access to the camera is needed. The result goes
to custom/boot/build.sh. The rootfs directory must be absent or empty.

How it is laid out: the kernel partition is a uImage, inside it a zImage, in that the kernel (xz), and in the kernel a cpio (also xz).
Device nodes (/dev/*) are skipped: they need root, and the kernel first unpacks
its built-in filesystem anyway, and the nodes are taken from there.
"""
import lzma
import os
import subprocess
import sys

XZ = b'\xfd7zXZ\0'
KERNEL_OFF, KERNEL_LEN = 0x40000, 0x240000


def streams(data):
    """All xz streams that unpack: the signature also occurs by chance, such ones are skipped."""
    pos = data.find(XZ)
    while pos >= 0:
        try:
            yield lzma.LZMADecompressor(format=lzma.FORMAT_XZ).decompress(data[pos:])
        except lzma.LZMAError:
            pass
        pos = data.find(XZ, pos + 1)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1:]
    data = open(src, 'rb').read()
    if len(data) == 0x800000:
        data = data[KERNEL_OFF:KERNEL_OFF + KERNEL_LEN]
    if data[:4] != b'\x27\x05\x19\x56':
        sys.exit(f'{src}: no uImage header at the start of the kernel partition: the dump is damaged or not from this camera')
    if os.path.isdir(dst) and os.listdir(dst):
        sys.exit(f'{dst}: directory is not empty')

    for image in streams(data):
        for cpio in streams(image):
            if cpio[:6] == b'070701':
                os.makedirs(dst, exist_ok=True)
                subprocess.run(['cpio', '-idm', '--quiet', '--no-absolute-filenames',
                                '--nonmatching', 'dev/*'], input=cpio, cwd=dst, check=True)
                print(f'done: {dst}')
                return
    sys.exit(f'{src}: no initramfs found inside the kernel')


if __name__ == '__main__':
    main()
