#!/usr/bin/env python3
"""Frames for nnaprobe and parsing of the persondet.nbg network result (ST426) on a PC.

    nna_post.py prep PICTURE OUTPUT.raw [--bgr]     fit into 512x288 with gray borders, RGBA
    nna_post.py view FRAME.raw DRAWING.png          a frame from the camera (npuprobe) — into a picture
    nna_post.py show MODEL FRAME.raw FRAME.raw.out DRAWING.png [THRESHOLD]

Parsing is as in the stock ipcam (POST_PROCESSOR_Process): anchors, order and scales are taken from
section 4 of the model itself, the box is ordinary SSD with variances 0.1 and 0.2. On the camera nna_post.c does the same.
"""
import math
import struct
import sys

from PIL import Image, ImageDraw

W, H = 512, 288


def prep(src, dst, bgr):
    im = Image.open(src).convert('RGB')
    k = min(W / im.width, H / im.height)
    im = im.resize((round(im.width * k), round(im.height * k)), Image.BILINEAR)
    bg = Image.new('RGB', (W, H), (128, 128, 128))
    bg.paste(im, ((W - im.width) // 2, (H - im.height) // 2))
    open(dst, 'wb').write(bg.convert('RGBA').tobytes('raw', 'BGRA' if bgr else 'RGBA'))


def frame(path):
    return Image.frombytes('RGB', (W, H), open(path, 'rb').read(), 'raw', 'RGBX')


def sections(d):
    o, s = 0, {}
    while True:
        t, n = struct.unpack_from('<II', d, o)
        s[t] = d[o + 8:o + 8 + n]
        o += 8 + n
        if t == 6:
            return s


def params(p):
    ver, n = struct.unpack_from('<IH', p, 0)
    assert ver == 1003, ver
    o, outs = 6, []
    for _ in range(n):
        outs.append(struct.unpack_from('<9if', p, o))
        o += 40
    w, h, decode, dtype, ncls = struct.unpack_from('<5i', p, o)
    nms = struct.unpack_from('<f', p, o + 32)[0]
    assert (decode, dtype, ncls) == (1, 3, 1), (decode, dtype, ncls)
    o += 36
    fms = []
    cnt = struct.unpack_from('<H', p, o)[0]
    o += 2
    for _ in range(cnt):
        gw, gh, k = struct.unpack_from('<3H', p, o)
        o += 6
        v = struct.unpack_from('<%dH' % (3 * k), p, o)
        o += 6 * k
        ratios = []
        for r in v[2 * k:]:
            ratios.append(struct.unpack_from('<%df' % r, p, o))
            o += 4 * r
        fms.append((gw, gh, v[:k], v[k:2 * k], ratios))
    return outs, w, h, nms, fms


def decode(model, out, thr):
    s = sections(model)
    outs, w, h, nms, fms = params(s[4])
    base = struct.unpack_from('<I', s[5], 40)[0]
    found, stat = [], []
    for i, (gw, gh, sizes, dens, ratios) in enumerate(fms):
        c, b = outs[2 * i], outs[2 * i + 1]
        best = 0.0
        for y in range(gh):
            for x in range(gw):
                a = 0
                for size, d, rs in zip(sizes, dens, ratios):
                    for dy in range(d):
                        for dx in range(d):
                            for r in rs:
                                q = out[c[0] - base + y * c[7] + x * c[6] + a]
                                score = 1 / (1 + math.exp(-(q - c[8]) * c[9]))
                                best = max(best, score)
                                if score >= thr:
                                    p = b[0] - base + y * b[7] + x * b[6] + 4 * a
                                    t = [(v - b[8]) * b[9] for v in out[p:p + 4]]
                                    aw, ah = size * math.sqrt(r) / w, size / math.sqrt(r) / h
                                    cx = (x + (dx + .5) / d) / gw + t[0] * .1 * aw
                                    cy = (y + (dy + .5) / d) / gh + t[1] * .1 * ah
                                    bw, bh = aw * math.exp(.2 * t[2]), ah * math.exp(.2 * t[3])
                                    found.append((score, cx - bw / 2, cy - bh / 2, cx + bw / 2, cy + bh / 2))
                                a += 1
        stat.append('%d px: %.3f' % (sizes[0], best))
    found.sort(key=lambda f: -f[0])     # equal ones — in anchor order, as in nna_post.c
    keep = []
    for f in found:
        for k in keep:
            iw = min(f[3], k[3]) - max(f[1], k[1])
            ih = min(f[4], k[4]) - max(f[2], k[2])
            inter = iw * ih if iw > 0 and ih > 0 else 0
            area = (f[3] - f[1]) * (f[4] - f[2]) + (k[3] - k[1]) * (k[4] - k[2]) - inter
            if inter / area > nms:
                break
        else:
            keep.append(f)
    return keep, len(found), stat


def main():
    a = sys.argv[1:]
    if len(a) >= 3 and a[0] == 'prep':
        prep(a[1], a[2], '--bgr' in a)
    elif len(a) == 3 and a[0] == 'view':
        frame(a[1]).save(a[2])
    elif len(a) >= 5 and a[0] == 'show':
        boxes, raw, stat = decode(open(a[1], 'rb').read(), open(a[3], 'rb').read(), float(a[5]) if len(a) > 5 else .5)
        print('best confidence per anchor:', ', '.join(stat))
        print('boxes before NMS %d, after %d' % (raw, len(boxes)))
        im = frame(a[2])
        g = ImageDraw.Draw(im)
        for s, x0, y0, x1, y1 in boxes:
            print('  %.2f  x %.3f..%.3f  y %.3f..%.3f' % (s, x0, x1, y0, y1))
            g.rectangle((x0 * W, y0 * H, x1 * W, y1 * H), outline=(255, 0, 0), width=2)
        im.save(a[4])
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
