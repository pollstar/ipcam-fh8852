"""Resolve PC-relative string references in an ARM disassembly.

Pattern emitted by gcc for -fPIC string literals:
    ldr  rX, [pc, #N]   ; <addr-of-literal>   -> rX = word (an offset)
    add  rX, pc, rX                            -> rX = (addr_of_add + 8) + word
"""
import re, subprocess, sys

class Lib:
    def __init__(self, path):
        self.path = path
        self.data = open(path, 'rb').read()
        self.secs = []
        out = subprocess.run(['readelf','-SW',path],capture_output=True,text=True).stdout
        for line in out.splitlines():
            t = line.strip()
            if t.startswith('['):
                p = t.split(']',1)[1].split()
                if len(p) >= 5:
                    try: self.secs.append((int(p[2],16), int(p[3],16), int(p[4],16)))
                    except ValueError: pass

    def v2o(self, v):
        for a,o,sz in self.secs:
            if a and a <= v < a+sz: return o + (v-a)
        return None

    def cstr(self, v):
        o = self.v2o(v)
        if o is None or o >= len(self.data): return None
        e = self.data.find(b'\0', o)
        if e < 0: return None
        return self.data[o:e].decode('latin1')

    def word(self, v):
        o = self.v2o(v)
        if o is None: return None
        return int.from_bytes(self.data[o:o+4], 'little')

RE_LINE = re.compile(r'^\s*([0-9a-f]+):\s+(.*)$')

def annotate(dis_lines, lib):
    """Yield (addr, text, note) where note resolves strings/ioctls."""
    # first pass: ldr rX,[pc,#..] ; <target>  -> remember literal value per (addr)
    lit = {}   # insn addr -> (reg, value)
    for ln in dis_lines:
        m = RE_LINE.match(ln)
        if not m: continue
        a = int(m.group(1),16); txt = m.group(2)
        mm = re.match(r'ldr\s+(\w+), \[pc, #(-?\d+)\]', txt)
        if mm:
            reg = mm.group(1); off = int(mm.group(2))
            v = lib.word(a+8+off)
            if v is not None: lit[a] = (reg, v)
    out = []
    regval = {}
    for ln in dis_lines:
        m = RE_LINE.match(ln)
        if not m:
            out.append((None, ln, '')); continue
        a = int(m.group(1),16); txt = m.group(2); note = ''
        if a in lit:
            reg, v = lit[a]; regval[reg] = v
            note = f'= 0x{v:08x} ({v})'
        mm = re.match(r'add\s+(\w+), pc, (\w+)', txt)
        if mm and mm.group(2) in regval:
            tgt = (a+8+regval[mm.group(2)]) & 0xffffffff
            st = lib.cstr(tgt)
            if st is not None:
                note = f'-> 0x{tgt:x} "{st}"'
            else:
                note = f'-> 0x{tgt:x}'
            regval[mm.group(1)] = None
        mm = re.match(r'mov\s+(\w+), #(\d+)', txt)
        if mm: regval[mm.group(1)] = int(mm.group(2))
        out.append((a, ln, note))
    return out

def decode_ioctl(v):
    d = (v >> 30) & 3; size = (v >> 16) & 0x3fff
    t = (v >> 8) & 0xff; nr = v & 0xff
    dirs = {0:'NONE',1:'W',2:'R',3:'RW'}
    ch = chr(t) if 32 <= t < 127 else '?'
    return f"_IO{dirs[d]}('{ch}',{nr},{size})"

if __name__ == '__main__':
    libpath, disfile, func = sys.argv[1], sys.argv[2], sys.argv[3]
    lib = Lib(libpath)
    lines = open(disfile).read().splitlines()
    # slice out the function
    start = None
    for i,l in enumerate(lines):
        if re.match(r'^[0-9a-f]+ <'+re.escape(func)+r'>:', l): start = i; break
    if start is None: sys.exit(f'{func} not found')
    end = start+1
    while end < len(lines) and lines[end].strip(): end += 1
    for a, ln, note in annotate(lines[start:end], lib):
        extra = ''
        if note.startswith('= 0x'):
            try:
                v = int(note.split()[1],16)
                if (v>>30)&3 and 0 < ((v>>16)&0x3fff) <= 4096 and 32 <= ((v>>8)&0xff) < 127:
                    extra = '  ' + decode_ioctl(v)
            except Exception: pass
        print(f'{ln:<60} {note}{extra}')
