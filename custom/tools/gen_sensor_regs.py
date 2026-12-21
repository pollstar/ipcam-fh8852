#!/usr/bin/env python3
"""Генерирует cv2003_regs.h из custom/sensor/cv2003_regs.txt.

Таблицы регистров сняты с ipcam (Sensor_Cfg_CV2003_MIPI_*). Переписывать 208 пар
«регистр — значение» руками — верный способ посадить опечатку, которую потом будешь
искать осциллографом, поэтому заголовок делается из текстового файла.

    custom/tools/gen_sensor_regs.py            обновить заголовок
    custom/tools/gen_sensor_regs.py --check    проверить, что он не отстал (для CI)

Текстовый файл остаётся источником правды: он читаем, в нём комментарии про VTS и fps,
и его удобно сверять со сторонними дампами того же сенсора.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "custom/sensor/cv2003_regs.txt"
DST = ROOT / "custom/app/src/plat/cv2003_regs.h"
AGAIN_SRC = ROOT / "custom/sensor/cv2003_again.txt"
AGAIN_DST = ROOT / "custom/app/src/plat/cv2003_again.h"


# Соответствие «геометрия + fps -> значение enum FORMAT» (custom/app/sdk/include/isp/isp_enum.h).
# Таблица явная, а не вычисляемая: в enum у Fullhan кодировка «幅面 << 8 | fps-индекс»,
# где индекс fps НЕ равен самому fps (0x03 = 25 к/с, 0x04 = 30), так что арифметика здесь
# только запутала бы. Чего нет в enum — того драйвер не примет, и генератор об этом скажет.
FORMATS = {
    (1920, 1080, 15): "0x0201 /* FORMAT_1080P15 */",
    (1920, 1080, 20): "0x0202 /* FORMAT_1080P20 */",
    (1920, 1080, 25): "0x0203 /* FORMAT_1080P25 */",
    (1920, 1080, 30): "0x0204 /* FORMAT_1080P30 */",
}


def parse_geometry(name, comment):
    """Геометрия и fps: из комментария («1920x1080@25»), иначе из имени («1080P25»)."""
    m = re.search(r"(\d+)\s*[xX]\s*(\d+)\s*@\s*(\d+)", comment)
    if m:
        return int(m.group(1)), int(m.group(2)), int(m.group(3))
    m = re.match(r"^(\d+)[Pp](\d+)$", name)
    if m:
        h, fps = int(m.group(1)), int(m.group(2))
        return h * 16 // 9, h, fps
    raise SystemExit(f"не разобрать геометрию режима {name!r} (комментарий: {comment!r})")


def parse_vts(comment):
    """VTS из комментария; 0 — если не указан (тогда предел выдержки спросим у драйвера)."""
    m = re.search(r"VTS\s*=\s*(\d+)", comment)
    return int(m.group(1)) if m else 0


def parse_hts(comment):
    """Период строки в тактах: в комментариях он записан как «поле2».

    В ISP_VI_ATTR_S это поле зовётся u16WndWidth, но шириной не является (ширина — в
    u16PicWidth = 1920). Имя оставляем вендорское там, где заполняем структуру, а здесь
    держим под понятным именем, чтобы при чтении кода не путать с шириной кадра.
    """
    m = re.search(r"поле2\s*=\s*(\d+)", comment)
    return int(m.group(1)) if m else 0


def parse(text):
    """-> [(имя режима, комментарий, [(reg, val, комментарий), ...]), ...]"""
    modes = []
    cur = None
    for line in text.splitlines():
        m = re.match(r"^\[(\w+)\]\s*(?:#\s*(.*))?$", line.strip())
        if m:
            cur = (m.group(1), (m.group(2) or "").strip(), [])
            modes.append(cur)
            continue
        m = re.match(r"^(0x[0-9a-fA-F]+)\s+(0x[0-9a-fA-F]+)\s*(?:#\s*(.*))?$", line.strip())
        if m:
            if cur is None:
                raise SystemExit(f"регистр вне режима: {line!r}")
            cur[2].append((int(m.group(1), 16), int(m.group(2), 16),
                           (m.group(3) or "").strip()))
    if not modes:
        raise SystemExit(f"в {SRC} не нашлось ни одного режима")
    return modes


def render(modes):
    out = [
        "/*",
        " * cv2003_regs.h — регистровые таблицы сенсора CV2003 (MIPI, 1 lane).",
        " *",
        " * СГЕНЕРИРОВАНО custom/tools/gen_sensor_regs.py из custom/sensor/cv2003_regs.txt.",
        " * Руками не править: правки затрутся. Менять надо текстовый файл и перегенерировать.",
        " *",
        " * Источник чисел — стоковый ipcam (Sensor_Cfg_CV2003_MIPI_*), снято реверсом.",
        " * Шина: /dev/i2c-0, slave 0x35, адрес регистра 16 бит, значение 8 бит.",
        " */",
        "#ifndef CV2003_REGS_H_",
        "#define CV2003_REGS_H_",
        "",
        "#include <stdint.h>",
        "",
        "struct cv2003_reg {",
        "    uint16_t addr;",
        "    uint8_t  val;",
        "};",
        "",
    ]
    for name, comment, regs in modes:
        low = name.lower()
        out.append(f"/* {name}{': ' + comment if comment else ''} */")
        out.append(f"static const struct cv2003_reg cv2003_regs_{low}[] = {{")
        for addr, val, c in regs:
            tail = f"  /* {c} */" if c else ""
            out.append(f"    {{ 0x{addr:04x}, 0x{val:02x} }},{tail}")
        out.append("};")
        out.append("")
    out += [
        "struct cv2003_mode {",
        "    const char               *name;",
        "    uint32_t                  format;   /* значение enum FORMAT (isp/isp_enum.h) */",
        "    uint16_t                  width;",
        "    uint16_t                  height;",
        "    uint16_t                  fps;",
        "    uint16_t                  vts;      /* строк в кадре: им ограничена выдержка */",
        "    uint16_t                  hts;      /* период строки в тактах; в ISP_VI_ATTR_S",
        "                                         * это u16WndWidth — ШИРИНОЙ НЕ ЯВЛЯЕТСЯ */",
        "    const struct cv2003_reg  *regs;",
        "    unsigned                  nregs;",
        "};",
        "",
        "/* Все режимы, что есть у этого сенсора. Их ровно четыре, и все 1080p:",
        " * в стоковом ipcam нет таблиц крупнее (есть только Sensor_Cfg_CV2003_MIPI_1080P{15,20,25,30}),",
        " * а регистры размера в самих таблицах дают 0x0780 x 0x0438 = 1920 x 1080.",
        " * Стоковые venc_width0=2560 x 1440 получаются апскейлом в VPSS, а не с сенсора. */",
        "static const struct cv2003_mode cv2003_modes[] = {",
    ]
    for name, comment, regs in modes:
        low = name.lower()
        w, h, fps = parse_geometry(name, comment)
        vts = parse_vts(comment)
        hts = parse_hts(comment)
        if not vts or not hts:
            raise SystemExit(
                f"у режима {name} в комментарии нет VTS или «поле2»: "
                f"ISP_VI_ATTR_S без них не заполнить")
        fmt = FORMATS.get((w, h, fps))
        if fmt is None:
            raise SystemExit(
                f"для режима {name} ({w}x{h}@{fps}) нет значения в enum FORMAT: "
                f"добавьте его в FORMATS")
        out.append(
            f'    {{ "{name}", {fmt}, {w}, {h}, {fps}, {vts}, {hts}, '
            f"cv2003_regs_{low}, "
            f"(unsigned)(sizeof cv2003_regs_{low} / sizeof cv2003_regs_{low}[0]) }},")
    out += [
        "};",
        "",
        "#define CV2003_NMODES  (sizeof cv2003_modes / sizeof cv2003_modes[0])",
        "",
        "#endif /* CV2003_REGS_H_ */",
    ]
    return "\n".join(out)


def render_again(values):
    out = [
        "/*",
        " * cv2003_again.h — таблица аналогового усиления сенсора CV2003.",
        " *",
        " * СГЕНЕРИРОВАНО custom/tools/gen_sensor_regs.py из custom/sensor/cv2003_again.txt.",
        " * Руками не править.",
        " *",
        " * Значения в U.6 (0x40 = x1.0), по возрастанию. Индекс записи — это то, что",
        " * драйвер пишет в регистр 0x3154; само значение нужно, чтобы по запрошенному",
        " * усилению найти подходящий индекс. Снято из стокового ipcam (@0x5b9008).",
        " */",
        "#ifndef CV2003_AGAIN_H_",
        "#define CV2003_AGAIN_H_",
        "",
        "#include <stdint.h>",
        "",
        "static const uint16_t cv2003_again[] = {",
    ]
    for i in range(0, len(values), 8):
        chunk = ", ".join(f"0x{v:04x}" for v in values[i:i + 8])
        out.append(f"    {chunk},")
    out += [
        "};",
        "",
        "#define CV2003_NAGAIN  (sizeof cv2003_again / sizeof cv2003_again[0])",
        "",
        "#endif /* CV2003_AGAIN_H_ */",
    ]
    return "\n".join(out)


def parse_again(text):
    vals = []
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) != 2:
            raise SystemExit(f"не разобрать строку таблицы усиления: {line!r}")
        idx, val = int(parts[0]), int(parts[1], 16)
        if idx != len(vals):
            raise SystemExit(
                f"таблица усиления идёт не подряд: ожидался индекс {len(vals)}, в файле {idx}")
        vals.append(val)
    if not vals:
        raise SystemExit(f"в {AGAIN_SRC} нет ни одного значения")
    if vals != sorted(vals):
        raise SystemExit("таблица усиления не возрастает — поиск индекса по ней сломается")
    return vals


def main():
    modes = parse(SRC.read_text(encoding="utf-8"))
    again = parse_again(AGAIN_SRC.read_text(encoding="utf-8"))
    files = {
        DST: render(modes) + "\n",
        AGAIN_DST: render_again(again) + "\n",
    }
    print(f"режимов: {len(modes)}, регистров: {sum(len(m[2]) for m in modes)}, "
          f"записей усиления: {len(again)}", file=sys.stderr)

    if "--check" in sys.argv:
        stale = [p for p, body in files.items()
                 if not p.exists() or p.read_text(encoding="utf-8") != body]
        if stale:
            raise SystemExit("отстали от custom/sensor/: "
                             + ", ".join(str(p) for p in stale)
                             + " — перегенерируйте")
        print("заголовки актуальны", file=sys.stderr)
        return

    for path, body in files.items():
        path.write_text(body, encoding="utf-8")
        print(f"записан {path}", file=sys.stderr)


if __name__ == "__main__":
    main()
