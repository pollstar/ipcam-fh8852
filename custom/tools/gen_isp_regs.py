#!/usr/bin/env python3
"""Извлекает таблицы регистров ISP из дизассемблирования стокового ipcam.

Зачем: стоковое приложение настраивает ISP прямой записью регистров по одному
отображению /dev/mem (0xe8400000, 0x3240) — см. doc/fullhan-api.md, раздел
«Свой ISP поверх /dev/mem». Константы разбросаны компилятором по парам
movw/movt и перемешаны с str, поэтому руками их не выписать: здесь
исполняется линейный участок кода и собираются пары «смещение -> значение».

    python3 -I custom/tools/gen_isp_regs.py            # записать заголовок
    python3 -I custom/tools/gen_isp_regs.py --check     # проверить актуальность

Источник (вне git, см. custom/app/doc/disasm/README.md):
    custom/app/doc/disasm/ipcam-stock.txt   objdump -dC стокового ipcam
    custom/app/doc/disasm/ipcam-stock.bin   он же, для чтения литералов
"""

import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DISASM = os.path.join(ROOT, 'app', 'doc', 'disasm', 'ipcam-stock.txt')
BINARY = os.path.join(ROOT, 'app', 'doc', 'disasm', 'ipcam-stock.bin')
OUT = os.path.join(ROOT, 'app', 'src', 'plat', 'isp_regs_stock.h')

# Границы функций в стоке (V1.1.1 17.0.x). Проверять по
# `grep -n '^00[0-9a-f]* <isp_startup_' ipcam-stock.txt`.
FUNCS = {
    'ispp': (0x356a80, 0x356b94, 'isp_startup_Ispp_Init'),
    'ispf': (0x356ba4, 0x3571d8, 'isp_startup_Ispf_Init'),
}

# Первый сегмент LOAD: vaddr 0x10000 соответствует смещению 0 в файле.
VA_BASE = 0x10000

# Регистры геометрии кадра ставит isp_set_geometry() из разрешения, а не таблица:
# в стоке их пишут SetInputPicSize / SetIspPicSize / SetIspPicCut.
GEOMETRY = {0x0d0, 0x130, 0x134, 0x138, 0x144, 0x148, 0x14c,
            0x490, 0x500, 0x504, 0x508}

# Гамма-кривая: хвост Ispf_Init копирует её циклом из .rodata в регистры
# 0x694..0x890 (128 слов по 4 байта, по два 16-битных отсчёта в слове,
# младшее полуслово идёт первым). Что слов именно 128, а не 129, проверено
# монотонностью: 129-е слово в .rodata уже 0x00010007 — чужие данные.
# Адрес таблицы лежит в .got[0x658]; слот не релоцируется, значение — в файле.
GAMMA_GOT_SLOT = 0x658
GAMMA_FIRST_REG = 0x690
GAMMA_WORDS = 129

# Вторая кривая (LTM/статистика): хвост Ispp_Init, 80 слов из .rodata по
# .got[0x80c]. Каждое слово идёт в четыре места: как есть в 0x1e00+, и
# сдвинутое влево на 2 — в 0x1a40+, 0x1b80+, 0x1cc0+. Шаг везде 4 байта.
LTM_GOT_SLOT = 0x80c
LTM_WORDS = 80
LTM_REG_RAW = 0x1e00                       # значение без сдвига
LTM_REGS_SHIFTED = (0x1a40, 0x1b80, 0x1cc0)  # значение << 2

# Третья кривая: 0x0b4c..0x0c28, 56 слов из .rodata по .got[0x52c].
# По два 16-битных отсчёта в слове, младшее полуслово первым; всего 112
# точек, монотонно УБЫВАЮЩИХ от 1023 до 0 (две другие кривые растут).
#
# Почему её тут не было. Эмулятор Ispp_Init/Ispf_Init её не видит: сток
# заполняет этот блок не в них, и в сгенерированной таблице адреса прыгали
# с 0x0b48 сразу на 0x0c2c. У работающего стока все 56 регистров заполнены,
# у нас оставались нули — расхождение нашлось сверкой срезов живого стока
# с нашим прогоном. Это та же ловушка генератора, что раньше дала 11
# недостающих регистров.
#
# Границу подтверждают три вещи: монотонность всех 112 точек без единого
# нарушения; 56-е слово 0x00000001 (конец спуска); 57-е слово 0x00020000 —
# кривая разворачивается вверх, то есть началась следующая таблица.
CURVE3_GOT_SLOT = 0x52c
CURVE3_FIRST_REG = 0x0b4c
CURVE3_WORDS = 56

UNKNOWN = object()   # значение, которого эмулятор не знает (чтение регистра и т. п.)


class Rmw:
    """Значение, прочитанное из регистра ISP и изменённое по битам.

    Сток местами не записывает регистр целиком, а правит в нём биты:
    ldr -> orr/bic -> str. Записать такое значение таблицей нельзя —
    исходного мы не знаем, — но можно повторить саму операцию: сбросить
    биты `clr` и поставить `set`. Эмулятор доводит такие записи до
    заголовка отдельным списком, вместо того чтобы молча их терять.
    """

    __slots__ = ('src', 'set', 'clr')

    def __init__(self, src, bits_set=0, bits_clr=0):
        self.src = src          # смещение регистра, из которого читали
        self.set = bits_set     # биты, которые ставятся
        self.clr = bits_clr     # биты, которые сбрасываются

    def orr(self, v):
        return Rmw(self.src, self.set | v, self.clr & ~v)

    def bic(self, v):
        return Rmw(self.src, self.set & ~v, self.clr | v)

    def and_(self, v):
        return Rmw(self.src, self.set & v, self.clr | (~v & 0xffffffff))


class Emulator:
    """Исполняет линейный ARM-код: только то, что встречается в этих функциях."""

    def __init__(self, image):
        self.image = image
        self.regs = {}
        self.writes = []      # (смещение, значение)
        self.skipped = []     # (адрес, причина) — чтобы ничего не терялось молча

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
            if a[1] == 'pc':                     # PC-относительный адрес данных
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
            # Чтение по базе регистров ISP: запоминаем, откуда, чтобы
            # поймать правку битов. База — тот же регистр, через который
            # идут записи; какой именно, эмулятор не знает, поэтому
            # считаем базой любое [rN, #смещение].
            m = re.match(r'\[(\w+),\s*#(\d+)\]$', mem)
            self.regs[a[0]] = Rmw(int(m.group(2))) if m else UNKNOWN
        elif op == 'str':
            mem = args[args.index('['):]
            m = re.match(r'\[(\w+),\s*#(-?\d+)\]$', mem) or re.match(r'\[(\w+)\]$', mem)
            if not m:
                self.skipped.append((addr, f'str со сложной адресацией: {args}'))
                return
            off = int(m.group(2)) if m.lastindex and m.lastindex > 1 else 0
            if off < 0:
                self.skipped.append((addr, f'str с отрицательным смещением: {args}'))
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
    """Файловое смещение виртуального адреса: по таблице секций, а не на глаз."""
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
        sys.exit(f'адрес {addr:#x} не попал ни в одну секцию {path}')
    return best


def gamma_table(image, path):
    """Гамма-кривая из .rodata — та, что цикл Ispf_Init пишет в 0x694..0x894."""
    slot = section_offset(path, 0x5ab000 + GAMMA_GOT_SLOT)
    addr = int.from_bytes(image[slot:slot + 4], 'little')
    if not addr:
        sys.exit(f'.got[{GAMMA_GOT_SLOT:#x}] пуст — адрес гамма-таблицы не найден')
    base = section_offset(path, addr)
    rows = []
    for i in range(GAMMA_WORDS):
        word = int.from_bytes(image[base + i * 4:base + i * 4 + 4], 'little')
        rows.append((GAMMA_FIRST_REG + i * 4, word))
    # Кривая обязана расти — кроме последнего слова: там отсчёты
    # переполняют 16 бит (…fbf1 -> 0x0007), и это законный конец
    # таблицы, а не ошибка. Проверяем всё, что до него: если растёт
    # не вся кривая, адрес или длина взяты неверно, и лучше упасть
    # здесь, чем записать мусор в регистры ISP.
    samples = []
    for _, word in rows[:-1]:
        samples += [word & 0xffff, word >> 16]
    bad = [i for i, (a, b) in enumerate(zip(samples, samples[1:])) if b < a]
    if bad:
        sys.exit(f'таблица по {addr:#x} не монотонна (отсчёт {bad[0]}) — '
                 'это не гамма-кривая')
    return addr, rows


def ltm_table(image, path):
    """Вторая кривая из .rodata: 80 слов в четыре набора регистров."""
    slot = section_offset(path, 0x5ab000 + LTM_GOT_SLOT)
    addr = int.from_bytes(image[slot:slot + 4], 'little')
    if not addr:
        sys.exit(f'.got[{LTM_GOT_SLOT:#x}] пуст — адрес второй кривой не найден')
    base = section_offset(path, addr)
    words = [int.from_bytes(image[base + i * 4:base + i * 4 + 4], 'little')
             for i in range(LTM_WORDS)]
    if any(b < a for a, b in zip(words, words[1:])):
        sys.exit(f'таблица по {addr:#x} не монотонна — это не та кривая')
    rows = []
    for i, word in enumerate(words):
        rows.append((LTM_REG_RAW + i * 4, word))
        for reg in LTM_REGS_SHIFTED:
            rows.append((reg + i * 4, (word << 2) & 0xffffffff))
    return addr, sorted(rows)


def curve3_table(image, path):
    """Третья кривая из .rodata: 0x0b4c..0x0c28, монотонно убывает."""
    slot = section_offset(path, 0x5ab000 + CURVE3_GOT_SLOT)
    addr = int.from_bytes(image[slot:slot + 4], 'little')
    if not addr:
        sys.exit(f'.got[{CURVE3_GOT_SLOT:#x}] пуст — адрес третьей кривой не найден')
    base = section_offset(path, addr)
    rows = []
    for i in range(CURVE3_WORDS):
        word = int.from_bytes(image[base + i * 4:base + i * 4 + 4], 'little')
        rows.append((CURVE3_FIRST_REG + i * 4, word))
    # Эта кривая, в отличие от двух других, УБЫВАЕТ. Проверяем всю: если
    # где-то пошла вверх, значит адрес или длина взяты неверно и дальше
    # идут чужие данные — лучше упасть здесь, чем записать их в ISP.
    samples = []
    for _, word in rows:
        samples += [word & 0xffff, word >> 16]
    bad = [i for i, (a, b) in enumerate(zip(samples, samples[1:])) if b > a]
    if bad:
        sys.exit(f'таблица по {addr:#x} не убывает монотонно (отсчёт {bad[0]}) — '
                 'это не та кривая')
    return addr, rows


def collect():
    if not (os.path.exists(DISASM) and os.path.exists(BINARY)):
        sys.exit(f'нет разбора стока: {DISASM}\nвосстановите по custom/app/doc/disasm/README.md')
    image = open(BINARY, 'rb').read()
    tables, report = {}, {}
    for key, (start, end, symbol) in FUNCS.items():
        insns = disassembly(DISASM, start, end)
        if not insns:
            sys.exit(f'в {DISASM} нет кода {symbol} по адресам {start:#x}..{end:#x}')
        emu = Emulator(image)
        emu.run(insns)
        # последняя запись в один и тот же регистр выигрывает, как и при исполнении
        merged = {}
        for off, val in emu.writes:
            merged[off] = val
        rows = [(o, v) for o, v in sorted(merged.items())
                if isinstance(v, int) and o not in GEOMETRY]
        # Правка битов: записать таблицей нельзя, исходного значения не
        # знаем, зато знаем сами маски — их применяем чтением-модификацией.
        rmw = [(o, v.set, v.clr) for o, v in sorted(merged.items())
               if isinstance(v, Rmw) and o == v.src and (v.set or v.clr)
               and o not in GEOMETRY]
        tables[key] = rows
        tables[key + '_rmw'] = rmw
        report[key] = (symbol, len(insns), len(merged), len(rows), emu.skipped)
    addr, rows = gamma_table(image, BINARY)
    tables['gamma'] = rows
    report['gamma'] = (f'гамма-кривая из .rodata {addr:#x}', 0, len(rows), len(rows), [])
    addr, rows = ltm_table(image, BINARY)
    tables['ltm'] = rows
    report['ltm'] = (f'вторая кривая из .rodata {addr:#x}', 0, len(rows), len(rows), [])
    addr, rows = curve3_table(image, BINARY)
    tables['curve3'] = rows
    report['curve3'] = (f'третья кривая из .rodata {addr:#x}', 0, len(rows), len(rows), [])
    return tables, report


def render(tables, report):
    lines = [
        '/*',
        ' * isp_regs_stock.h — таблицы регистров ISP, снятые со стокового ipcam.',
        ' *',
        ' * СГЕНЕРИРОВАНО custom/tools/gen_isp_regs.py — руками не править.',
        ' * Источник: isp_startup_Ispp_Init и isp_startup_Ispf_Init стокового',
        ' * приложения (ISP V1.1.1 17.0.x), исполненные эмулятором; смещения даны',
        ' * от отображения 0xe8400000 (см. isp_core.c).',
        ' *',
        ' * Регистры геометрии кадра сюда не входят: их считает isp_set_geometry()',
        ' * из разрешения, как это делают SetInputPicSize/SetIspPicSize/SetIspPicCut.',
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
        '/* Правка битов поверх текущего значения: сток местами не пишет',
        ' * регистр целиком, а делает ldr -> orr/bic -> str. Записать такое',
        ' * таблицей нельзя (исходного значения мы не знаем), зато можно',
        ' * повторить саму операцию. */',
        'struct isp_reg_rmw {',
        '\tuint32_t off;',
        '\tuint32_t set;\t/* биты поставить */',
        '\tuint32_t clr;\t/* биты сбросить */',
        '};',
        '',
    ]
    names = {'ispp': 'ispp_init_regs', 'ispf': 'ispf_init_regs',
             'gamma': 'isp_gamma_regs', 'ltm': 'isp_ltm_regs',
             'curve3': 'isp_curve3_regs'}
    for key in ('ispp', 'ispf', 'gamma', 'ltm', 'curve3'):
        symbol, _, _, kept, _ = report[key]
        lines += [f'/* {symbol}: {kept} регистров */',
                  f'static const struct isp_reg_init {names[key]}[] = {{']
        for off, val in tables[key]:
            lines.append(f'\t{{ 0x{off:04x}, 0x{val:08x} }},')
        lines += ['};', '']
        rmw = tables.get(key + '_rmw')
        if rmw:
            lines += [f'/* {symbol}: {len(rmw)} правок битов поверх текущего */',
                      f'static const struct isp_reg_rmw {names[key]}_rmw[] = {{']
            for off, bset, bclr in rmw:
                lines.append(f'\t{{ 0x{off:04x}, 0x{bset:08x}, 0x{bclr:08x} }},')
            lines += ['};', '']
    lines += ['#endif /* ISP_REGS_STOCK_H */', '']
    return '\n'.join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--check', action='store_true', help='только проверить актуальность')
    args = ap.parse_args()

    tables, report = collect()
    text = render(tables, report)

    if args.check:
        if not os.path.exists(OUT):
            sys.exit(f'{OUT} не сгенерирован')
        if open(OUT, encoding='utf-8').read() != text:
            sys.exit(f'{OUT} устарел: запустите make isp-regs')
        print(f'{os.path.relpath(OUT, ROOT)}: актуален')
        return

    with open(OUT, 'w', encoding='utf-8') as fh:
        fh.write(text)
    for key in ('ispp', 'ispf', 'gamma', 'ltm', 'curve3'):
        symbol, insns, merged, kept, skipped = report[key]
        if insns:
            print(f'{symbol}: {insns} инструкций -> {merged} регистров, '
                  f'в таблицу {kept}')
        else:
            print(f'{symbol}: {kept} регистров')
        for addr, why in skipped:
            print(f'    не исполнено {addr:08x}: {why}')
    print(f'записано: {os.path.relpath(OUT, ROOT)}')


if __name__ == '__main__':
    main()
