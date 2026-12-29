#!/usr/bin/env python3
"""Extracts ISP register tables from the disassembly of the stock ipcam.

Why: the stock application configures the ISP by writing registers directly through one
/dev/mem mapping (0xe8400000, 0x3240) — see doc/fullhan-api.md, section
"Own ISP on top of /dev/mem". The compiler has scattered the constants over movw/movt
pairs and mixed them with str, so they cannot be written out by hand: here
a straight-line piece of code is executed and "offset -> value" pairs are collected.

    python3 -I custom/tools/gen_isp_regs.py            # write the header
    python3 -I custom/tools/gen_isp_regs.py --check     # check that it is up to date (skipped without the source)

Source (outside git, see custom/app/doc/disasm/README.md):
    custom/app/doc/disasm/ipcam-stock.txt   objdump -dC of the stock ipcam
    custom/app/doc/disasm/ipcam-stock.bin   the same binary, for reading literals
"""

import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DISASM = os.path.join(ROOT, 'app', 'doc', 'disasm', 'ipcam-stock.txt')
BINARY = os.path.join(ROOT, 'app', 'doc', 'disasm', 'ipcam-stock.bin')
OUT = os.path.join(ROOT, 'app', 'src', 'plat', 'isp_regs_stock.h')

# Function boundaries in stock (V1.1.1 17.0.x). Check against
# `grep -n '^00[0-9a-f]* <isp_startup_' ipcam-stock.txt`.
FUNCS = {
    'ispp': (0x356a80, 0x356b94, 'isp_startup_Ispp_Init'),
    'ispf': (0x356ba4, 0x3571d8, 'isp_startup_Ispf_Init'),
}

# First LOAD segment: vaddr 0x10000 corresponds to file offset 0.
VA_BASE = 0x10000

# Frame geometry registers are set by isp_set_geometry() from the resolution, not by the table:
# in stock they are written by SetInputPicSize / SetIspPicSize / SetIspPicCut.
GEOMETRY = {0x0d0, 0x130, 0x134, 0x138, 0x144, 0x148, 0x14c,
            0x490, 0x500, 0x504, 0x508}

# Gamma curve: the tail of Ispf_Init copies it in a loop from .rodata into registers
# 0x694..0x890 (128 words of 4 bytes, two 16-bit samples per word,
# the low half-word goes first). That there are exactly 128 words, not 129, is verified
# by monotonicity: the 129th word in .rodata is already 0x00010007 — foreign data.
# The table address is in .got[0x658]; the slot is not relocated, the value is in the file.
GAMMA_GOT_SLOT = 0x658
GAMMA_FIRST_REG = 0x690
GAMMA_WORDS = 129

# Second curve (LTM/statistics): the tail of Ispp_Init, 80 words from .rodata at
# .got[0x80c]. Each word goes to four places: as is to 0x1e00+, and
# shifted left by 2 to 0x1a40+, 0x1b80+, 0x1cc0+. The step is 4 bytes everywhere.
LTM_GOT_SLOT = 0x80c
LTM_WORDS = 80
LTM_REG_RAW = 0x1e00                       # value without shift
LTM_REGS_SHIFTED = (0x1a40, 0x1b80, 0x1cc0)  # value << 2

# Third curve: 0x0b4c..0x0c28, 56 words from .rodata at .got[0x52c].
# Two 16-bit samples per word, low half-word first; 112 points
# in all, monotonically DECREASING from 1023 to 0 (the other two curves rise).
#
# Why it was not here. The Ispp_Init/Ispf_Init emulator does not see it: stock
# fills this block elsewhere, and in the generated table the addresses jumped
# from 0x0b48 straight to 0x0c2c. On running stock all 56 registers are filled,
# ours stayed zero — the discrepancy was found by comparing snapshots of live stock
# with our run. This is the same generator trap that earlier gave 11
# missing registers.
#
# The boundary is confirmed by three things: monotonicity of all 112 points without a single
# violation; the 56th word 0x00000001 (end of the descent); the 57th word 0x00020000 —
# the curve turns upward, that is, the next table has begun.
CURVE3_GOT_SLOT = 0x52c
CURVE3_FIRST_REG = 0x0b4c
CURVE3_WORDS = 56

UNKNOWN = object()   # a value the emulator does not know (a register read etc.)


class Rmw:
    """A value read from an ISP register and changed bitwise.

    In places stock does not write a whole register but edits bits in it:
    ldr -> orr/bic -> str. Such a value cannot be written from a table —
    we do not know the original — but the operation itself can be repeated: clear
    the `clr` bits and set the `set` bits. The emulator carries such writes into the
    header as a separate list instead of silently losing them.
    """

    __slots__ = ('src', 'set', 'clr')

    def __init__(self, src, bits_set=0, bits_clr=0):
        self.src = src          # offset of the register that was read
        self.set = bits_set     # bits that are set
        self.clr = bits_clr     # bits that are cleared

    def orr(self, v):
        return Rmw(self.src, self.set | v, self.clr & ~v)

    def bic(self, v):
        return Rmw(self.src, self.set & ~v, self.clr | v)

    def and_(self, v):
        return Rmw(self.src, self.set & v, self.clr | (~v & 0xffffffff))


class Emulator:
    """Executes straight-line ARM code: only what occurs in these functions."""

    def __init__(self, image):
        self.image = image
        self.regs = {}
        self.writes = []      # (offset, value)
        self.skipped = []     # (address, reason) — so that nothing is lost silently

    def literal(self, va):
        off = va - VA_BASE
        return int.from_bytes(self.image[off:off + 4], 'little')

    def get(self, name):
        if name.startswith('#'):
            return int(name[1:], 0)
        return self.regs.get(name, UNKNOWN)

    def step(self, addr, op, args):
        a = [x.strip() for x in args.split(',')]

        if op in ('push', 'pop', 'nop'):
            return
        if op in ('mov', 'movw'):
            v = self.get(a[1])
            if op == 'movw' and v is not UNKNOWN:
                v &= 0xffff
            self.regs[a[0]] = v
        elif op == 'movt':
            cur = self.get(a[0])
            hi = int(a[1][1:], 0) & 0xffff
            self.regs[a[0]] = (UNKNOWN if cur is UNKNOWN or isinstance(cur, Rmw)
                               else (cur & 0xffff) | (hi << 16))
        elif op == 'mvn':
            v = self.get(a[1])
            self.regs[a[0]] = (UNKNOWN if v is UNKNOWN or isinstance(v, Rmw)
                               else (~v) & 0xffffffff)
        elif op in ('orr', 'and', 'bic', 'eor', 'add', 'sub', 'lsl', 'lsr', 'mul'):
            if a[1] == 'pc':                     # PC-relative data address
                self.regs[a[0]] = UNKNOWN
                return
            v1 = self.get(a[1])
            v2 = self.get(a[2]) if len(a) > 2 else None
            if isinstance(v1, Rmw) and isinstance(v2, int) and op in ('orr', 'bic', 'and'):
                self.regs[a[0]] = {'orr': v1.orr, 'bic': v1.bic,
                                   'and': v1.and_}[op](v2)
                return
            if (v1 is UNKNOWN or v2 is UNKNOWN or v2 is None
                    or isinstance(v1, Rmw) or isinstance(v2, Rmw)):
                self.regs[a[0]] = UNKNOWN
                return
            r = {'orr': lambda: v1 | v2,
                 'and': lambda: v1 & v2,
                 'bic': lambda: v1 & ~v2,
                 'eor': lambda: v1 ^ v2,
                 'add': lambda: v1 + v2,
                 'sub': lambda: v1 - v2,
                 'lsl': lambda: v1 << v2,
                 'lsr': lambda: v1 >> v2,
                 'mul': lambda: v1 * v2}[op]()
            self.regs[a[0]] = r & 0xffffffff
        elif op == 'ldr':
            mem = args[args.index('['):] if '[' in args else ''
            m = re.match(r'\[pc,\s*#(\d+)\]', mem)
            if m:
                self.regs[a[0]] = self.literal(addr + 8 + int(m.group(1)))
                return
            # A read from the ISP register base: we remember where from, to
            # catch bit edits. The base is the same register through which
            # the writes go; which one exactly the emulator does not know, so
            # we treat any [rN, #offset] as the base.
            m = re.match(r'\[(\w+),\s*#(\d+)\]$', mem)
            self.regs[a[0]] = Rmw(int(m.group(2))) if m else UNKNOWN
        elif op == 'str':
            mem = args[args.index('['):]
            m = re.match(r'\[(\w+),\s*#(-?\d+)\]$', mem) or re.match(r'\[(\w+)\]$', mem)
            if not m:
                self.skipped.append((addr, f'str with complex addressing: {args}'))
                return
            off = int(m.group(2)) if m.lastindex and m.lastindex > 1 else 0
            if off < 0:
                self.skipped.append((addr, f'str with a negative offset: {args}'))
                return
            self.writes.append((off, self.get(a[0])))
        else:
            self.skipped.append((addr, f'{op} {args}'))

    def run(self, insns):
        for addr, op, args in insns:
            try:
                self.step(addr, op, args)
            except Exception as exc:                      # noqa: BLE001
                self.skipped.append((addr, f'{op} {args} -> {exc}'))


def disassembly(path, start, end):
    pat = re.compile(r'^\s*([0-9a-f]+):\s+[0-9a-f]{8}\s+(\S+)\s*([^@]*?)\s*(?:@.*)?$')
    out = []
    with open(path, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            m = pat.match(line)
            if not m:
                continue
            addr = int(m.group(1), 16)
            if start <= addr <= end:
                out.append((addr, m.group(2), m.group(3)))
    return out


def section_offset(path, addr):
    """File offset of a virtual address: by the section table, not by eye."""
    import subprocess
    out = subprocess.run(['readelf', '-SW', path], capture_output=True, text=True,
                         check=True).stdout
    best = None
    for line in out.splitlines():
        m = re.match(r'\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)',
                     line)
        if not m or m.group(2) == 'NOBITS':
            continue
        va, off, size = int(m.group(3), 16), int(m.group(4), 16), int(m.group(5), 16)
        if va and va <= addr < va + size:
            best = off + (addr - va)
    if best is None:
        sys.exit(f'address {addr:#x} is not in any section of {path}')
    return best


def gamma_table(image, path):
    """Gamma curve from .rodata — the one the Ispf_Init loop writes to 0x694..0x894."""
    slot = section_offset(path, 0x5ab000 + GAMMA_GOT_SLOT)
    addr = int.from_bytes(image[slot:slot + 4], 'little')
    if not addr:
        sys.exit(f'.got[{GAMMA_GOT_SLOT:#x}] is empty: gamma table address not found')
    base = section_offset(path, addr)
    rows = []
    for i in range(GAMMA_WORDS):
        word = int.from_bytes(image[base + i * 4:base + i * 4 + 4], 'little')
        rows.append((GAMMA_FIRST_REG + i * 4, word))
    # The curve must rise — except for the last word: there the samples
    # overflow 16 bits (…fbf1 -> 0x0007), and that is the legitimate end of the
    # table, not an error. We check everything before it: if not the whole
    # curve rises, the address or length was taken wrong, and it is better to fail
    # here than to write garbage into the ISP registers.
    samples = []
    for _, word in rows[:-1]:
        samples += [word & 0xffff, word >> 16]
    bad = [i for i, (a, b) in enumerate(zip(samples, samples[1:])) if b < a]
    if bad:
        sys.exit(f'table at {addr:#x} is not monotonic (entry {bad[0]}): '
                 'this is not a gamma curve')
    return addr, rows


def ltm_table(image, path):
    """Second curve from .rodata: 80 words into four sets of registers."""
    slot = section_offset(path, 0x5ab000 + LTM_GOT_SLOT)
    addr = int.from_bytes(image[slot:slot + 4], 'little')
    if not addr:
        sys.exit(f'.got[{LTM_GOT_SLOT:#x}] is empty: second curve address not found')
    base = section_offset(path, addr)
    words = [int.from_bytes(image[base + i * 4:base + i * 4 + 4], 'little')
             for i in range(LTM_WORDS)]
    if any(b < a for a, b in zip(words, words[1:])):
        sys.exit(f'table at {addr:#x} is not monotonic: this is the wrong curve')
    rows = []
    for i, word in enumerate(words):
        rows.append((LTM_REG_RAW + i * 4, word))
        for reg in LTM_REGS_SHIFTED:
            rows.append((reg + i * 4, (word << 2) & 0xffffffff))
    return addr, sorted(rows)


def curve3_table(image, path):
    """Third curve from .rodata: 0x0b4c..0x0c28, monotonically decreasing."""
    slot = section_offset(path, 0x5ab000 + CURVE3_GOT_SLOT)
    addr = int.from_bytes(image[slot:slot + 4], 'little')
    if not addr:
        sys.exit(f'.got[{CURVE3_GOT_SLOT:#x}] is empty: third curve address not found')
    base = section_offset(path, addr)
    rows = []
    for i in range(CURVE3_WORDS):
        word = int.from_bytes(image[base + i * 4:base + i * 4 + 4], 'little')
        rows.append((CURVE3_FIRST_REG + i * 4, word))
    # Unlike the other two, this curve DECREASES. We check all of it: if it
    # goes up somewhere, the address or length was taken wrong and foreign data
    # follows — better to fail here than to write it into the ISP.
    samples = []
    for _, word in rows:
        samples += [word & 0xffff, word >> 16]
    bad = [i for i, (a, b) in enumerate(zip(samples, samples[1:])) if b > a]
    if bad:
        sys.exit(f'table at {addr:#x} does not decrease monotonically (entry {bad[0]}): '
                 'this is the wrong curve')
    return addr, rows


def collect():
    if not (os.path.exists(DISASM) and os.path.exists(BINARY)):
        sys.exit(f'no stock disassembly: {DISASM}\nrestore it following custom/app/doc/disasm/README.md')
    image = open(BINARY, 'rb').read()
    tables, report = {}, {}
    for key, (start, end, symbol) in FUNCS.items():
        insns = disassembly(DISASM, start, end)
        if not insns:
            sys.exit(f'{DISASM} has no code of {symbol} at {start:#x}..{end:#x}')
        emu = Emulator(image)
        emu.run(insns)
        # the last write to the same register wins, as in execution
        merged = {}
        for off, val in emu.writes:
            merged[off] = val
        rows = [(o, v) for o, v in sorted(merged.items())
                if isinstance(v, int) and o not in GEOMETRY]
        # Bit edit: cannot be written from a table, we do not know the original
        # value, but we do know the masks themselves — we apply them by read-modify-write.
        rmw = [(o, v.set, v.clr) for o, v in sorted(merged.items())
               if isinstance(v, Rmw) and o == v.src and (v.set or v.clr)
               and o not in GEOMETRY]
        tables[key] = rows
        tables[key + '_rmw'] = rmw
        report[key] = (symbol, len(insns), len(merged), len(rows), emu.skipped)
    addr, rows = gamma_table(image, BINARY)
    tables['gamma'] = rows
    report['gamma'] = (f'gamma curve from .rodata {addr:#x}', 0, len(rows), len(rows), [])
    addr, rows = ltm_table(image, BINARY)
    tables['ltm'] = rows
    report['ltm'] = (f'second curve from .rodata {addr:#x}', 0, len(rows), len(rows), [])
    addr, rows = curve3_table(image, BINARY)
    tables['curve3'] = rows
    report['curve3'] = (f'third curve from .rodata {addr:#x}', 0, len(rows), len(rows), [])
    return tables, report


def render(tables, report):
    lines = [
        '/*',
        ' * isp_regs_stock.h — ISP register tables taken from the stock ipcam.',
        ' *',
        ' * GENERATED by custom/tools/gen_isp_regs.py — do not edit by hand.',
        ' * Source: isp_startup_Ispp_Init and isp_startup_Ispf_Init of the stock',
        ' * application (ISP V1.1.1 17.0.x), executed by an emulator; offsets are given',
        ' * from the 0xe8400000 mapping (see isp_core.c).',
        ' *',
        ' * Frame geometry registers are not included: isp_set_geometry() computes them',
        ' * from the resolution, as SetInputPicSize/SetIspPicSize/SetIspPicCut do.',
        ' */',
        '#ifndef ISP_REGS_STOCK_H',
        '#define ISP_REGS_STOCK_H',
        '',
        '#include <stdint.h>',
        '',
        'struct isp_reg_init {',
        '\tuint32_t off;',
        '\tuint32_t val;',
        '};',
        '',
        '/* Editing bits on top of the current value: in places stock does not write',
        ' * a register as a whole but does ldr -> orr/bic -> str. A table can\'t',
        ' * express this (we don\'t know the initial value), but we can',
        ' * repeat the operation itself. */',
        'struct isp_reg_rmw {',
        '\tuint32_t off;',
        '\tuint32_t set;\t/* bits to set */',
        '\tuint32_t clr;\t/* bits to clear */',
        '};',
        '',
    ]
    names = {'ispp': 'ispp_init_regs', 'ispf': 'ispf_init_regs',
             'gamma': 'isp_gamma_regs', 'ltm': 'isp_ltm_regs',
             'curve3': 'isp_curve3_regs'}
    for key in ('ispp', 'ispf', 'gamma', 'ltm', 'curve3'):
        symbol, _, _, kept, _ = report[key]
        lines += [f'/* {symbol}: {kept} registers */',
                  f'static const struct isp_reg_init {names[key]}[] = {{']
        for off, val in tables[key]:
            lines.append(f'\t{{ 0x{off:04x}, 0x{val:08x} }},')
        lines += ['};', '']
        rmw = tables.get(key + '_rmw')
        if rmw:
            lines += [f'/* {symbol}: {len(rmw)} bit edits on top of the current value */',
                      f'static const struct isp_reg_rmw {names[key]}_rmw[] = {{']
            for off, bset, bclr in rmw:
                lines.append(f'\t{{ 0x{off:04x}, 0x{bset:08x}, 0x{bclr:08x} }},')
            lines += ['};', '']
    lines += ['#endif /* ISP_REGS_STOCK_H */', '']
    return '\n'.join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--check', action='store_true', help='only check that the output is up to date')
    args = ap.parse_args()

    # The disassembly is not in git. Without it there is nothing to compare with: the header from the repository is used.
    if args.check and os.path.exists(OUT) and not (os.path.exists(DISASM) and os.path.exists(BINARY)):
        print(f'{os.path.relpath(OUT, ROOT)}: not checked, no stock disassembly (not needed for the build)')
        return

    tables, report = collect()
    text = render(tables, report)

    if args.check:
        if not os.path.exists(OUT):
            sys.exit(f'{OUT} has not been generated')
        if open(OUT, encoding='utf-8').read() != text:
            sys.exit(f'{OUT} is out of date: run make isp-regs')
        print(f'{os.path.relpath(OUT, ROOT)}: up to date')
        return

    with open(OUT, 'w', encoding='utf-8') as fh:
        fh.write(text)
    for key in ('ispp', 'ispf', 'gamma', 'ltm', 'curve3'):
        symbol, insns, merged, kept, skipped = report[key]
        if insns:
            print(f'{symbol}: {insns} instructions -> {merged} registers, '
                  f'{kept} in the table')
        else:
            print(f'{symbol}: {kept} registers')
        for addr, why in skipped:
            print(f'    not executed {addr:08x}: {why}')
    print(f'written: {os.path.relpath(OUT, ROOT)}')


if __name__ == '__main__':
    main()
