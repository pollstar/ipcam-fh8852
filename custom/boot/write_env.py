#!/usr/bin/env python3
# Assembles mtd0 with a new bootcmd in the env block (@0x3f000, 4K). The rest of mtd0 is not touched.
#   python3 write_env.py <mtd0.bin> "<new bootcmd WITHOUT the bootcmd= prefix>" <output.bin>
# env format: [crc32 LE zlib over the body][key=value\0...\0\0][0xff up to 4K].
import sys, struct, binascii
src, newcmd, dst = sys.argv[1], sys.argv[2], sys.argv[3]
ENV_OFF, ENV_SIZE = 0x3f000, 0x1000
mtd0 = bytearray(open(src, "rb").read())
env = mtd0[ENV_OFF:ENV_OFF+ENV_SIZE]
vars_list = [p for p in env[4:].split(b'\x00') if b'=' in p and all(32 <= c < 127 for c in p)]
newcmd_b = b"bootcmd=" + newcmd.encode()
out = [newcmd_b if v.startswith(b'bootcmd=') else v for v in vars_list]
body = b'\x00'.join(out) + b'\x00\x00'
pad = ENV_SIZE - 4 - len(body)
assert pad >= 0, f"env is too long by {-pad} bytes"
body_full = body + b'\xff' * pad
crc = binascii.crc32(body_full) & 0xffffffff
mtd0[ENV_OFF:ENV_OFF+ENV_SIZE] = struct.pack("<I", crc) + body_full
open(dst, "wb").write(mtd0)
print(f"env crc=0x{crc:08x}, bootcmd={len(newcmd_b)} bytes, written to {dst}")
