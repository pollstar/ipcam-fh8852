#!/usr/bin/env python3
"""Достаёт стоковую корневую ФС из дампа флеша: она вшита в ядро как initramfs.

  python3 custom/boot/get_rootfs.py dump/full.bin rootfs

Подходит полный дамп (8 МБ) или один раздел kernel. Доступ к камере не нужен. Результат идёт
в custom/boot/build.sh. Каталог rootfs должен отсутствовать или быть пустым.

Как устроено: раздел kernel — uImage, внутри zImage, в нём ядро (xz), а в ядре — cpio (тоже xz).
Узлы устройств (/dev/*) пропускаются: для них нужен root, а ядро всё равно сначала разворачивает
свою встроенную ФС, и узлы берутся оттуда.
"""
import lzma
import os
import subprocess
import sys

XZ = b'\xfd7zXZ\0'
KERNEL_OFF, KERNEL_LEN = 0x40000, 0x240000


def streams(data):
    """Все распаковываемые xz-потоки: сигнатура встречается и случайно, такие пропускаются."""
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
        sys.exit(f'{src}: в начале раздела kernel нет заголовка uImage — дамп не от этой камеры или повреждён')
    if os.path.isdir(dst) and os.listdir(dst):
        sys.exit(f'{dst}: каталог не пустой')

    for image in streams(data):
        for cpio in streams(image):
            if cpio[:6] == b'070701':
                os.makedirs(dst, exist_ok=True)
                subprocess.run(['cpio', '-idm', '--quiet', '--no-absolute-filenames',
                                '--nonmatching', 'dev/*'], input=cpio, cwd=dst, check=True)
                print(f'готово: {dst}')
                return
    sys.exit(f'{src}: не нашёл initramfs внутри ядра')


if __name__ == '__main__':
    main()
