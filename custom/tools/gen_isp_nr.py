#!/usr/bin/env python3
"""
gen_isp_nr.py — noise reduction and sharpness tables from the factory profile.

The stock regulators (apc/ynr/cnr/nr2d/nr3d_ctrl_run) compute ISP registers
every frame from the parameter block (profile *_attr.hex) using the current gain
and exposure time. The formulas are spread over a thousand lines with tables in .rodata,
so we do not rewrite them but execute the stock code itself in an ARM emulator
(unicorn) and capture the ready register values over a grid of gains.

Needed: pip3 install --user unicorn; the stock ipcam (ELF) and a profile from the dump.
"""
import sys, struct, re, argparse
from unicorn import *
from unicorn.arm_const import *

KEY = bytes.fromhex('a8fd6a3112a9e519d5b6941a108ae9f1')
IQ_SIZE = 0x1378

ISP_CORE = 0x7a2020          # stock parameter block (isp_core)
REGS     = 0x90000000        # ISP registers are "mapped" here
REGS_SZ  = 0x4000
STACK    = 0x70000000
RET      = 0x60000000
HEAP     = 0x50000000
STAT     = 0x40000000

FN = {  # name: (init, run)
    'blc':    (0x361b30, 0x361b4c),
    'nr2d':   (0x363e98, 0x363eb4),
    'nr3d':   (0x364174, 0x364a00),
    'ccm':    (0x361f88, 0x361f4c),
    'gb':     (0x363cd4, 0x363d04),
    'cnr':    (0x3620e0, 0x3620fc),
    'ynr':    (0x3652c4, 0x36579c),
    'yc':     (0x364d30, 0x3652b4),
    'dpc':    (0x3625e0, 0x362528),
    'apc':    (0x3614d4, 0x361adc),
    'purple': (0x364a70, 0x364a8c),
    'fc':     (0x362ccc, 0x362ce8),
    'cfa':    (0x361fb8, 0x361fd4),
}

def load_profile(path):
    d = open(path, 'rb').read()
    if len(d) != IQ_SIZE:
        sys.exit('%s: размер %d, ожидалось %d' % (path, len(d), IQ_SIZE))
    return bytes(b ^ KEY[i % 16] for i, b in enumerate(d))

def plt_names(listing):
    names = {}
    for line in open(listing, errors='replace'):
        m = re.match(r'^([0-9a-f]{8}) <([A-Za-z0-9_.]+)@plt>:', line)
        if m:
            names[int(m.group(1), 16)] = m.group(2)
    return names

class Emu:
    def __init__(self, elf, listing, profile, live, trace=False):
        self.trace = trace
        self.plt = plt_names(listing)
        self.unknown = set()
        self.reads = {}
        self.cur = ''
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        f = open(elf, 'rb').read()
        # two LOAD segments (readelf -l): code+rodata and data+bss
        u.mem_map(0x10000, 0x589000)
        u.mem_write(0x10000, f[0:0x588a24])
        u.mem_map(0x5a8000, 0x808000 - 0x5a8000 + 0x2000)
        u.mem_write(0x5a8dfc, f[0x588dfc:0x588dfc + 0x120a0])
        u.mem_map(REGS, REGS_SZ)
        u.mem_map(STACK - 0x100000, 0x100000 + 0x1000)
        u.mem_map(RET, 0x1000)
        u.mem_map(HEAP, 0x100000)
        self.brk = HEAP
        for off, val in live.items():
            u.mem_write(REGS + off, struct.pack('<I', val))
        u.mem_write(ISP_CORE, profile)
        u.mem_write(ISP_CORE + IQ_SIZE, struct.pack('<I', REGS))
        # pointers to the block that stock sets up during initialization
        # (isp_common and isp_ctrl_first_run); variable addresses are in the GOT
        for slot, val in ((0x7b8, ISP_CORE), (0x7d0, ISP_CORE), (0x4e4, ISP_CORE), (0x570, ISP_CORE + 0x162c)):
            var = struct.unpack('<I', bytes(u.mem_read(0x5ab000 + slot, 4)))[0]
            u.mem_write(var, struct.pack('<I', val))
        # frame statistics buffer (needed by NR3D: sum and number of moving blocks)
        u.mem_map(STAT, 0x10000)
        u.mem_write(ISP_CORE + 0x155c, struct.pack('<I', STAT))
        u.mem_write(ISP_CORE + 0x1570, b'\0')
        # VFP in case of floating-point arithmetic
        u.reg_write(UC_ARM_REG_C1_C0_2, u.reg_read(UC_ARM_REG_C1_C0_2) | (0xf << 20))
        u.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
        lo, hi = min(self.plt), max(self.plt) + 16
        u.hook_add(UC_HOOK_CODE, self.on_plt, begin=lo, end=hi)
        u.hook_add(UC_HOOK_MEM_READ_UNMAPPED | UC_HOOK_MEM_WRITE_UNMAPPED |
                   UC_HOOK_MEM_FETCH_UNMAPPED, self.on_bad)
        if trace:
            u.hook_add(UC_HOOK_MEM_READ, self.on_read,
                       begin=ISP_CORE + 0x1000, end=ISP_CORE + 7264)

    def on_read(self, u, acc, addr, size, val, _):
        self.reads.setdefault(self.cur, set()).add((addr - ISP_CORE, size))

    def on_bad(self, u, acc, addr, size, val, _):
        pc = u.reg_read(UC_ARM_REG_PC)
        print('!! %s: обращение к 0x%08x (pc 0x%x)' % (self.cur, addr, pc), file=sys.stderr)
        return False

    def on_plt(self, u, addr, size, _):
        name = self.plt.get(addr)
        if name is None:
            return
        r = [u.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2)]
        ret = 0
        if name in ('memcpy', 'memmove'):
            u.mem_write(r[0], bytes(u.mem_read(r[1], r[2]))); ret = r[0]
        elif name == 'memset':
            u.mem_write(r[0], bytes([r[1] & 0xff]) * r[2]); ret = r[0]
        elif name in ('malloc', 'calloc'):
            n = r[0] if name == 'malloc' else r[0] * r[1]
            ret = self.brk; self.brk += (n + 15) & ~15
        elif name in ('printf', 'puts', 'free', 'usleep', 'fflush', 'putchar'):
            pass
        else:
            if name not in self.unknown:
                self.unknown.add(name)
                print('?? %s: вызов %s не эмулируется' % (self.cur, name), file=sys.stderr)
        u.reg_write(UC_ARM_REG_R0, ret)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))

    def call(self, name, addr, *args):
        u = self.u
        self.cur = name
        for reg, a in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            u.reg_write(reg, a)
        u.reg_write(UC_ARM_REG_SP, STACK - 0x100)
        u.reg_write(UC_ARM_REG_LR, RET)
        u.emu_start(addr, RET, count=20000000)
        if u.reg_read(UC_ARM_REG_PC) != RET:
            sys.exit('%s: не вернулась (pc 0x%x)' % (name, u.reg_read(UC_ARM_REG_PC)))
        return u.reg_read(UC_ARM_REG_R0)

    def w32(self, off, v): self.u.mem_write(ISP_CORE + off, struct.pack('<I', v))
    def w16(self, off, v): self.u.mem_write(ISP_CORE + off, struct.pack('<H', v))
    def regs(self):
        return struct.unpack('<%dI' % (REGS_SZ // 4), bytes(self.u.mem_read(REGS, REGS_SZ)))

def read_live(path):
    live = {}
    for line in open(path):
        p = line.split()
        if len(p) == 2:
            live[int(p[0], 16)] = int(p[1], 16)
    return live

INTT_FULL = 2695   # 0x10dc/0x10e4 on live stock: exposure time limit in lines

def run_point(a, prof, live, mods, gain, intt, stat=(0, 0), flip=None):
    """One fresh run of stock: {module: {reg: value}}."""
    seed = dict(live)
    if flip:
        for r in flip:
            seed[r] = seed.get(r, 0) ^ 0xffffffff
    e = Emu(a.elf, a.listing, prof, seed)
    e.w32(0x100c, gain); e.w32(0x13cc, 1)
    e.w16(0x1010, intt); e.w16(0x10dc, INTT_FULL); e.w16(0x10e4, INTT_FULL)
    e.u.mem_write(STAT + 0x60c0, struct.pack('<II', *stat))
    for n in mods:
        e.call(n + '_init', FN[n][0], ISP_CORE)
    out = {}
    for n in mods:
        b = e.regs(); e.call(n, FN[n][1]); c = e.regs()
        out[n] = {i * 4: c[i] for i in range(len(b)) if b[i] != c[i]}
        out[n + '/all'] = c
    return out

# What we capture. ccm and yc (matrix, saturation) are computed by isp_iq.c itself —
# they need our white balance, which the emulator does not have.
MODS = ['blc', 'nr2d', 'nr3d', 'gb', 'cnr', 'ynr', 'dpc', 'apc', 'purple', 'fc', 'cfa']
GAINS = [64, 91, 128, 181, 256, 362, 512, 724, 1024, 1448, 2048]   # U.6, half-step increment
INTTS = [168, 337, 675, 1012, 1340]                                # steps of our AE

def final(o):
    return o[MODS[-1] + '/all']

def gen_set(a, name, path, live):
    """Tables of one profile: C lines and a summary."""
    prof = load_profile(path)
    res, touched = {}, set()
    for t in INTTS:
        for g in GAINS:
            o = run_point(a, prof, live, MODS, g, t)
            res[t, g] = final(o)
            for n in MODS: touched |= set(o[n])
    regs = sorted(touched)
    # controlled bits: those that do not depend on the previous register contents
    fl = final(run_point(a, prof, live, MODS, GAINS[0], INTTS[0], flip=regs))
    mask = {r: ~(res[INTTS[0], GAINS[0]][r // 4] ^ fl[r // 4]) & 0xffffffff for r in regs}
    val = lambda t, g, r: res[t, g][r // 4] & mask[r]
    static = [r for r in regs if len({val(t, g, r) for t in INTTS for g in GAINS}) == 1]
    bygain = [r for r in regs if r not in static and
              all(len({val(t, g, r) for t in INTTS}) == 1 for g in GAINS)]
    byboth = [r for r in regs if r not in static and r not in bygain]
    p = 'nr_' + name
    w = ['/* ---- %s: %s (md5 %s) ---- */' %
         (name, path.split('/')[-1], hashlib.md5(open(path, 'rb').read()).hexdigest())]
    w.append('static const struct nr_fix %s_fix[] = {' % p)
    for r in static:
        w.append('\t{ 0x%04x, 0x%08x, 0x%08x },' % (r, mask[r], val(INTTS[0], GAINS[0], r)))
    w.append('};')
    w.append('static const struct nr_reg %s_greg[] = {' % p)
    for r in bygain: w.append('\t{ 0x%04x, 0x%08x },' % (r, mask[r]))
    w.append('};')
    w.append('static const uint32_t %s_gval[NR_GAINS * %d] = {' % (p, len(bygain)))
    for g in GAINS:
        w.append('\t' + ', '.join('0x%08x' % val(INTTS[0], g, r) for r in bygain) + ',')
    w.append('};')
    w.append('static const struct nr_reg %s_breg[] = {' % p)
    for r in byboth: w.append('\t{ 0x%04x, 0x%08x },' % (r, mask[r]))
    w.append('};')
    w.append('static const uint32_t %s_bval[NR_INTTS * NR_GAINS * %d] = {' % (p, len(byboth)))
    for t in INTTS:
        for g in GAINS:
            w.append('\t' + ', '.join('0x%08x' % val(t, g, r) for r in byboth) + ',')
    w.append('};')
    w.append('static const struct nr_set %s = {' % p)
    w.append('\t%s_fix, %d, %s_greg, %s_gval, %d, %s_breg, %s_bval, %d,' %
             (p, len(static), p, p, len(bygain), p, p, len(byboth)))
    w.append('};')
    w.append('')
    print('%s: постоянных %d, по усилению %d, по усилению и выдержке %d (%s)' %
          (name, len(static), len(bygain), len(byboth), ' '.join('%x' % r for r in byboth)))
    return w, {r: [val(INTTS[-1], g, r) for g in GAINS] for r in regs}

if __name__ == '__main__':
    import hashlib
    ap = argparse.ArgumentParser()
    ap.add_argument('--elf', default='custom/app/doc/disasm/ipcam-stock.bin')
    ap.add_argument('--listing', default='custom/app/doc/disasm/ipcam-stock.txt')
    ap.add_argument('--sensor-dir', default='dump/appfs/sensor')
    ap.add_argument('--live', default='custom/app/doc/disasm/isp_live_regs.txt',
                    help='срез регистров ispdump с нашего потока (затравка)')
    ap.add_argument('--out', default='custom/app/src/plat/isp_nr_stock.h')
    a = ap.parse_args()
    live = read_live(a.live)
    # The regulators look at the module bypasses: setNr3dMtParam ties sharpness to the NR3D
    # motion detector only if NR3D is not bypassed. The snapshot may have been taken before noise reduction was enabled, so
    # we set the state in which the tables will work: NR3D, NR2D, YNR, CNR and APC are enabled.
    live[0x28] = live.get(0x28, 0) & ~(1 << 16 | 1 << 17)
    live[0x2c] = live.get(0x2c, 0) & ~(1 << 3 | 1 << 4 | 1 << 5)

    w = []
    w.append('/* Created by custom/tools/gen_isp_nr.py — do not edit by hand.')
    w.append(' *')
    w.append(' * Noise reduction and sharpness registers as the stock controllers compute them')
    w.append(' * (%s) from the factory sensor profiles:' % ', '.join(MODS))
    w.append(' * day and night. Obtained by executing the stock code in an emulator, see the generator. */')
    w.append('#ifndef ISP_NR_STOCK_H')
    w.append('#define ISP_NR_STOCK_H')
    w.append('#include <stdint.h>')
    w.append('')
    w.append('#define NR_GAINS %d' % len(GAINS))
    w.append('#define NR_INTTS %d' % len(INTTS))
    w.append('/* gain U.6 and exposure time in lines for which the sets were taken */')
    w.append('static const uint16_t nr_gain_grid[NR_GAINS] = { %s };' % ', '.join(map(str, GAINS)))
    w.append('static const uint16_t nr_intt_grid[NR_INTTS] = { %s };' % ', '.join(map(str, INTTS)))
    w.append('')
    w.append('struct nr_reg { uint16_t reg; uint32_t mask; };')
    w.append('struct nr_fix { uint16_t reg; uint32_t mask, val; };')
    w.append('/* fix — independent of the mode; greg/gval — depend on gain: gval[g * ngreg + i];')
    w.append(' * breg/bval — depend on gain and exposure time: bval[(t * NR_GAINS + g) * nbreg + i] */')
    w.append('struct nr_set {')
    w.append('\tconst struct nr_fix *fix; unsigned nfix;')
    w.append('\tconst struct nr_reg *greg; const uint32_t *gval; unsigned ngreg;')
    w.append('\tconst struct nr_reg *breg; const uint32_t *bval; unsigned nbreg;')
    w.append('};')
    w.append('')
    vals = {}
    for name, fn in (('day', 'cv2003_mipi_attr.hex'), ('night', 'cv2003_mipi_night_attr.hex')):
        ws, vals[name] = gen_set(a, name, a.sensor_dir + '/' + fn, live)
        w += ws
    w.append('#endif')
    open(a.out, 'w').write('\n'.join(w) + '\n')
    print('день против ночи (выдержка %d, по усилениям):' % INTTS[-1])
    for r in sorted(set(vals['day']) | set(vals['night'])):
        d, n = vals['day'].get(r), vals['night'].get(r)
        if d != n:
            print('  %04x день  %s' % (r, ' '.join('%08x' % x for x in d[::2]) if d else '-'))
            print('       ночь  %s' % (' '.join('%08x' % x for x in n[::2]) if n else '-'))
