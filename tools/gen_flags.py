#!/usr/bin/env python3
"""Generate 24x16 RGB565 country flag bitmaps for LVGL (components/ui/ui_flags_img.c)."""

import argparse
import math
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

FLAG_W = 24
FLAG_H = 16
SCALE = 16
HI_W = FLAG_W * SCALE  # 384
HI_H = FLAG_H * SCALE  # 256

INK = (0x10, 0x1F, 0x30)
HAIRLINE = (0x6E, 0x8A, 0xA8)

FLAGS = [
    ("SG", "UI_FLAG_SG"),
    ("JP", "UI_FLAG_JP"),
    ("IN", "UI_FLAG_IN"),
    ("CA", "UI_FLAG_CA"),
    ("HK", "UI_FLAG_HK"),
    ("TW", "UI_FLAG_TW"),
    ("US", "UI_FLAG_US"),
    ("KR", "UI_FLAG_KR"),
    ("DE", "UI_FLAG_DE"),
    ("FR", "UI_FLAG_FR"),
    ("AU", "UI_FLAG_AU"),
    ("GB", "UI_FLAG_GB"),
]


def star_poly(cx, cy, r_outer, r_inner=None, points=5, start_deg=-90.0):
    if r_inner is None:
        r_inner = r_outer * 0.382
    pts = []
    for i in range(points * 2):
        r = r_outer if i % 2 == 0 else r_inner
        ang = math.radians(start_deg + i * (180.0 / points))
        pts.append((cx + r * math.cos(ang), cy + r * math.sin(ang)))
    return pts


def draw_union_jack(draw, x0, y0, w, h):
    navy = (0x01, 0x21, 0x69)
    white = (0xFF, 0xFF, 0xFF)
    red = (0xC8, 0x10, 0x2E)

    draw.rectangle([x0, y0, x0 + w, y0 + h], fill=navy)

    # White St Andrew diagonal saltire
    dw = max(4, int(round(h * 0.21)))
    draw.line([(x0, y0), (x0 + w, y0 + h)], fill=white, width=dw)
    draw.line([(x0 + w, y0), (x0, y0 + h)], fill=white, width=dw)

    # Red St Patrick saltire (slightly narrower so white border stays clean)
    dr = max(2, int(round(h * 0.10)))
    draw.line([(x0, y0), (x0 + w, y0 + h)], fill=red, width=dr)
    draw.line([(x0 + w, y0), (x0, y0 + h)], fill=red, width=dr)

    # White fimbriation for St George cross
    cw = max(6, int(round(h * 0.32)))
    cx = x0 + w / 2.0
    cy = y0 + h / 2.0
    draw.rectangle([cx - cw / 2.0, y0, cx + cw / 2.0, y0 + h], fill=white)
    draw.rectangle([x0, cy - cw / 2.0, x0 + w, cy + cw / 2.0], fill=white)

    # Red St George cross
    cr = max(4, int(round(h * 0.19)))
    draw.rectangle([cx - cr / 2.0, y0, cx + cr / 2.0, y0 + h], fill=red)
    draw.rectangle([x0, cy - cr / 2.0, x0 + w, cy + cr / 2.0], fill=red)


def make_sg():
    img = Image.new("RGB", (HI_W, HI_H), (0xFF, 0xFF, 0xFF))
    d = ImageDraw.Draw(img)
    red = (0xEF, 0x33, 0x40)
    white = (0xFF, 0xFF, 0xFF)
    d.rectangle([0, 0, HI_W, HI_H // 2], fill=red)
    # Crescent
    cx, cy, r = HI_W * 0.18, HI_H * 0.25, HI_H * 0.17
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=white)
    cx2, r2 = cx + HI_H * 0.068, r * 0.88
    d.ellipse([cx2 - r2, cy - r2, cx2 + r2, cy + r2], fill=red)
    # 5 stars in pentagon (brighter discs so they read clearly at 24x16)
    pcx, pcy, pr = HI_W * 0.30, HI_H * 0.25, HI_H * 0.105
    sr = HI_H * 0.043
    for i in range(5):
        ang = math.radians(-90 + i * 72)
        sx = pcx + pr * math.cos(ang)
        sy = pcy + pr * math.sin(ang)
        d.ellipse([sx - sr, sy - sr, sx + sr, sy + sr], fill=white)
    return img


def make_jp():
    img = Image.new("RGB", (HI_W, HI_H), (0xFF, 0xFF, 0xFF))
    d = ImageDraw.Draw(img)
    r = HI_H * 0.30
    cx, cy = HI_W / 2.0, HI_H / 2.0
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(0xBC, 0x00, 0x2D))
    return img


def make_in():
    img = Image.new("RGB", (HI_W, HI_H), (0xFF, 0xFF, 0xFF))
    d = ImageDraw.Draw(img)
    h3 = HI_H / 3.0
    d.rectangle([0, 0, HI_W, h3], fill=(0xFF, 0x99, 0x33))
    d.rectangle([0, 2 * h3, HI_W, HI_H], fill=(0x13, 0x88, 0x08))
    navy = (0x00, 0x00, 0x80)
    cx, cy = HI_W / 2.0, HI_H / 2.0
    r = HI_H * 0.125
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=navy, width=max(5, int(round(HI_H * 0.036))))
    ri = HI_H * 0.030
    d.ellipse([cx - ri, cy - ri, cx + ri, cy + ri], fill=navy)
    return img


def make_ca():
    img = Image.new("RGB", (HI_W, HI_H), (0xFF, 0xFF, 0xFF))
    d = ImageDraw.Draw(img)
    red = (0xD8, 0x06, 0x21)
    d.rectangle([0, 0, HI_W * 0.25, HI_H], fill=red)
    d.rectangle([HI_W * 0.75, 0, HI_W, HI_H], fill=red)
    # Bold stylized maple leaf centered in middle 1:2:1 panel
    cx, cy = HI_W / 2.0, HI_H / 2.0
    s = HI_H * 0.34
    leaf = [
        (0.0, -1.00),
        (0.18, -0.58),
        (0.42, -0.68),
        (0.32, -0.22),
        (0.78, -0.34),
        (0.66, -0.05),
        (0.88, 0.12),
        (0.42, 0.28),
        (0.48, 0.48),
        (0.08, 0.42),
        (0.08, 0.88),
        (-0.08, 0.88),
        (-0.08, 0.42),
        (-0.48, 0.48),
        (-0.42, 0.28),
        (-0.88, 0.12),
        (-0.66, -0.05),
        (-0.78, -0.34),
        (-0.32, -0.22),
        (-0.42, -0.68),
        (-0.18, -0.58),
    ]
    pts = [(cx + px * s, cy + py * s) for px, py in leaf]
    d.polygon(pts, fill=red)
    return img


def make_hk():
    red = (0xDE, 0x29, 0x10)
    white = (0xFF, 0xFF, 0xFF)
    img = Image.new("RGB", (HI_W, HI_H), red)
    d = ImageDraw.Draw(img)
    cx, cy = HI_W / 2.0, HI_H / 2.0
    # 5 distinct petals around a red center so notches survive 24x16
    pr = HI_H * 0.21
    rx = HI_H * 0.115
    ry = HI_H * 0.115
    for i in range(5):
        ang = math.radians(-90 + i * 72)
        px = cx + pr * math.cos(ang)
        py = cy + pr * math.sin(ang)
        d.ellipse([px - rx, py - ry, px + rx, py + ry], fill=white)
    # Red separating lines between petals + red center
    for i in range(5):
        ang = math.radians(-54 + i * 72)
        d.line([(cx, cy), (cx + HI_H * 0.25 * math.cos(ang), cy + HI_H * 0.25 * math.sin(ang))],
               fill=red, width=max(6, int(round(HI_H * 0.032))))
    cr = HI_H * 0.065
    d.ellipse([cx - cr, cy - cr, cx + cr, cy + cr], fill=red)
    return img


def make_tw():
    red = (0xFE, 0x00, 0x00)
    blue = (0x00, 0x00, 0x95)
    white = (0xFF, 0xFF, 0xFF)
    img = Image.new("RGB", (HI_W, HI_H), red)
    d = ImageDraw.Draw(img)
    cw, ch = HI_W / 2.0, HI_H / 2.0
    d.rectangle([0, 0, cw, ch], fill=blue)
    sx, sy = cw / 2.0, ch / 2.0
    # 12-point sun + disc
    d.polygon(star_poly(sx, sy, ch * 0.34, ch * 0.17, points=12, start_deg=-90), fill=white)
    r_inner = ch * 0.19
    d.ellipse([sx - r_inner, sy - r_inner, sx + r_inner, sy + r_inner], outline=blue, width=max(3, int(round(ch * 0.045))))
    r_disc = ch * 0.15
    d.ellipse([sx - r_disc, sy - r_disc, sx + r_disc, sy + r_disc], fill=white)
    return img


def make_us():
    red = (0xB2, 0x22, 0x34)
    white = (0xFF, 0xFF, 0xFF)
    navy = (0x3C, 0x3B, 0x6E)
    img = Image.new("RGB", (HI_W, HI_H), white)
    d = ImageDraw.Draw(img)
    # 13 stripes (7 red, 6 white), or 9 bold stripes for 24x16 clarity?
    # Let's test 13 true stripes vs slightly crisper spacing; 13 stripes on 16px creates nice pink/red alternation,
    # while 7-9 stripes reads cleaner at 16px. Let's check 11 stripes (6 red, 5 white) - even red top & bottom!
    # Wait: 16px height with 11 stripes -> 1.45px per stripe; 9 stripes (5 red, 4 white) -> 1.78px per stripe!
    # Let's use 9 stripes (5 red, 4 white) so red-white contrast survives 24x16 downsampling without washing into pink!
    n_stripes = 9
    sh = HI_H / n_stripes
    for i in range(n_stripes):
        if i % 2 == 0:
            d.rectangle([0, i * sh, HI_W, (i + 1) * sh], fill=red)
    cw = HI_W * 0.44
    ch = sh * 5.0
    d.rectangle([0, 0, cw, ch], fill=navy)
    # Crisp 3x3 / 3-2-3 staggered white star dots in canton
    rows = [(0.24, 3), (0.50, 2), (0.76, 3)]
    sr = HI_H * 0.036
    for ry, count in rows:
        for j in range(count):
            fx = (j + 0.5) / 3.0 if count == 3 else (j + 1.0) / 3.0
            sx = cw * (0.12 + 0.76 * fx)
            sy = ch * ry
            d.ellipse([sx - sr, sy - sr, sx + sr, sy + sr], fill=white)
    return img


def make_kr():
    white = (0xFF, 0xFF, 0xFF)
    red = (0xCD, 0x2E, 0x3A)
    blue = (0x00, 0x47, 0xA0)
    black = (0x11, 0x11, 0x11)
    img = Image.new("RGB", (HI_W, HI_H), white)
    d = ImageDraw.Draw(img)
    cx, cy = HI_W / 2.0, HI_H / 2.0
    r = HI_H * 0.27
    # Taegeuk: top half red, bottom half blue, tilted ~-34 deg
    tilt = math.radians(-34)
    # Draw circle split along tilted axis
    d.pieslice([cx - r, cy - r, cx + r, cy + r], start=180 - 34, end=360 - 34, fill=red)
    d.pieslice([cx - r, cy - r, cx + r, cy + r], start=-34, end=180 - 34, fill=blue)
    r2 = r / 2.0
    lx = cx - r2 * math.cos(tilt)
    ly = cy - r2 * math.sin(tilt)
    rx = cx + r2 * math.cos(tilt)
    ry = cy + r2 * math.sin(tilt)
    d.ellipse([lx - r2, ly - r2, lx + r2, ly + r2], fill=red)
    d.ellipse([rx - r2, ry - r2, ry + r2 if False else rx + r2, ry + r2], fill=blue)

    # 4 simplified bold corner trigrams (2 well-spaced crisp bars each so they don't mush into a blob)
    def trigram(bx, by, ux, uy):
        px, py = -uy, ux
        blen = HI_H * 0.11
        bw = max(6, int(round(HI_H * 0.048)))
        for k in (-0.8, 0.8):
            ox = bx + ux * k * HI_H * 0.068
            oy = by + uy * k * HI_H * 0.068
            d.line([(ox - px * blen, oy - py * blen), (ox + px * blen, oy + py * blen)],
                   fill=black, width=bw)

    dist = HI_H * 0.44
    diag = math.atan2(2, 3)
    for sx, sy in [(-1, -1), (1, -1), (-1, 1), (1, 1)]:
        ux = sx * math.cos(diag)
        uy = sy * math.sin(diag)
        trigram(cx + ux * dist, cy + uy * dist, ux, uy)
    return img


def make_de():
    img = Image.new("RGB", (HI_W, HI_H))
    d = ImageDraw.Draw(img)
    h3 = HI_H / 3.0
    d.rectangle([0, 0, HI_W, h3], fill=(0x11, 0x11, 0x11))
    d.rectangle([0, h3, HI_W, 2 * h3], fill=(0xDD, 0x00, 0x00))
    d.rectangle([0, 2 * h3, HI_W, HI_H], fill=(0xFF, 0xCE, 0x00))
    return img


def make_fr():
    img = Image.new("RGB", (HI_W, HI_H))
    d = ImageDraw.Draw(img)
    w3 = HI_W / 3.0
    d.rectangle([0, 0, w3, HI_H], fill=(0x00, 0x23, 0x95))
    d.rectangle([w3, 0, 2 * w3, HI_H], fill=(0xFF, 0xFF, 0xFF))
    d.rectangle([2 * w3, 0, HI_W, HI_H], fill=(0xED, 0x29, 0x39))
    return img


def make_au():
    navy = (0x00, 0x00, 0x8B)
    white = (0xFF, 0xFF, 0xFF)
    img = Image.new("RGB", (HI_W, HI_H), navy)
    d = ImageDraw.Draw(img)
    draw_union_jack(d, 0, 0, HI_W / 2.0, HI_H / 2.0)
    # Commonwealth star (lower-left)
    d.polygon(star_poly(HI_W * 0.25, HI_H * 0.74, HI_H * 0.145, HI_H * 0.062, points=7), fill=white)
    # Southern Cross (right half)
    for fx, fy, r in [
        (0.75, 0.80, 0.075),
        (0.75, 0.20, 0.075),
        (0.62, 0.45, 0.070),
        (0.87, 0.39, 0.070),
        (0.81, 0.56, 0.045),
    ]:
        d.polygon(star_poly(HI_W * fx, HI_H * fy, HI_H * r, points=5), fill=white)
    return img


def make_gb():
    img = Image.new("RGB", (HI_W, HI_H))
    d = ImageDraw.Draw(img)
    draw_union_jack(d, 0, 0, HI_W, HI_H)
    return img


BUILDERS = {
    "SG": make_sg,
    "JP": make_jp,
    "IN": make_in,
    "CA": make_ca,
    "HK": make_hk,
    "TW": make_tw,
    "US": make_us,
    "KR": make_kr,
    "DE": make_de,
    "FR": make_fr,
    "AU": make_au,
    "GB": make_gb,
}


def blend(c1, c2, t):
    return tuple(int(round(c1[i] * (1.0 - t) + c2[i] * t)) for i in range(3))


def finalize_flag(hi_img):
    sm = hi_img.resize((FLAG_W, FLAG_H), Image.Resampling.LANCZOS)
    px = sm.load()
    # Subtle 1 px perimeter hairline (blended 25% toward #6e8aa8)
    for x in range(FLAG_W):
        for y in (0, FLAG_H - 1):
            px[x, y] = blend(px[x, y], HAIRLINE, 0.25)
    for y in range(1, FLAG_H - 1):
        for x in (0, FLAG_W - 1):
            px[x, y] = blend(px[x, y], HAIRLINE, 0.25)
    # 1 px soft rounded corners blended onto INK (#101f30)
    for cx, cy in [(0, 0), (FLAG_W - 1, 0), (0, FLAG_H - 1), (FLAG_W - 1, FLAG_H - 1)]:
        px[cx, cy] = INK
    for cx, cy in [(1, 0), (FLAG_W - 2, 0), (0, 1), (FLAG_W - 1, 1),
                   (0, FLAG_H - 2), (FLAG_W - 1, FLAG_H - 2), (1, FLAG_H - 1), (FLAG_W - 2, FLAG_H - 1)]:
        px[cx, cy] = blend(px[cx, cy], INK, 0.22)
    return sm


def to_rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def write_c(images, out_path):
    lines = [
        "// Generated by tools/gen_flags.py -- do not edit by hand.",
        '#include "ui_flags_img.h"',
        "#include <stdint.h>",
        "",
        "#if LV_COLOR_DEPTH != 16 || LV_COLOR_16_SWAP != 0",
        '#error "ui_flags_img.c requires LV_COLOR_DEPTH == 16 and LV_COLOR_16_SWAP == 0"',
        "#endif",
        "",
    ]

    for code, _ in FLAGS:
        im = images[code]
        vals = [to_rgb565(*im.getpixel((x, y))) for y in range(FLAG_H) for x in range(FLAG_W)]
        lines.append(f"static const uint16_t flag_{code.lower()}_px[{FLAG_W * FLAG_H}] = {{")
        for row in range(0, len(vals), 12):
            chunk = ", ".join(f"0x{v:04x}" for v in vals[row : row + 12])
            lines.append(f"    {chunk},")
        lines.append("};")
        lines.append(f"static const lv_img_dsc_t flag_{code.lower()}_dsc = {{")
        lines.append("    .header.cf = LV_IMG_CF_TRUE_COLOR,")
        lines.append("    .header.always_zero = 0,")
        lines.append("    .header.reserved = 0,")
        lines.append("    .header.w = UI_FLAG_W,")
        lines.append("    .header.h = UI_FLAG_H,")
        lines.append(f"    .data_size = sizeof(flag_{code.lower()}_px),")
        lines.append(f"    .data = (const uint8_t *)flag_{code.lower()}_px,")
        lines.append("};")
        lines.append("")

    lines.append("const lv_img_dsc_t *ui_flag_img(ui_flag_t flag)")
    lines.append("{")
    lines.append("    static const lv_img_dsc_t *const map[UI_FLAG_COUNT] = {")
    lines.append("        [UI_FLAG_NONE] = NULL,")
    for code, enum_name in FLAGS:
        lines.append(f"        [{enum_name}] = &flag_{code.lower()}_dsc,")
    lines.append("    };")
    lines.append("    unsigned idx = (unsigned)flag;")
    lines.append("    if (idx >= UI_FLAG_COUNT) return NULL;")
    lines.append("    return map[idx];")
    lines.append("}")
    lines.append("")
    Path(out_path).write_text("\n".join(lines), encoding="utf-8")


def write_preview(images, preview_path):
    cols = 4
    rows = 3
    cell_w = 240
    cell_h = 180
    sheet = Image.new("RGB", (cols * cell_w + 20, rows * cell_h + 20), INK)
    d = ImageDraw.Draw(sheet)
    font = ImageFont.load_default()
    for idx, (code, _) in enumerate(FLAGS):
        im = images[code]
        r, c = divmod(idx, cols)
        ox = 20 + c * cell_w
        oy = 20 + r * cell_h
        d.text((ox, oy), f"{code} (24x16 + 8x)", fill=(0xF2, 0xF7, 0xFF), font=font)
        sheet.paste(im, (ox, oy + 20))
        zoomed = im.resize((FLAG_W * 8, FLAG_H * 8), Image.Resampling.NEAREST)
        sheet.paste(zoomed, (ox + 34, oy + 20))
    Path(preview_path).parent.mkdir(parents=True, exist_ok=True)
    sheet.save(preview_path)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="components/ui/ui_flags_img.c")
    parser.add_argument("--preview", default="")
    args = parser.parse_args()

    images = {code: finalize_flag(BUILDERS[code]()) for code, _ in FLAGS}
    write_c(images, args.out)
    if args.preview:
        write_preview(images, args.preview)


if __name__ == "__main__":
    main()
