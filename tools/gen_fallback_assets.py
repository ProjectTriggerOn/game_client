#!/usr/bin/env python3
"""Generate the stand-in art in resource/fallback/.

The licensed art (Low Poly Shooter Pack) and a few textures from other sources
live in a private repository. A public clone lacks them, and the loaders then
fall back to these files, so the game still runs and stays readable:

  fallback_mono_32.fnt, fallback_mono_32_0.png
      BMFont text descriptor and page, in place of rfont.fnt / rfont_0.png
      (Core/font.cpp). lineHeight is 32 because Font_LineHeight assumes it.
  fallback_mono_ascii_512.png
      16x16 grid ASCII atlas, in place of consolab_ascii_512.png
      (Core/debug_text.cpp): cell (c - 32) holds character c, 32 px cells,
      glyphs centred on the 16 px column pitch the callers use.
  sparks.png        soft round glow for the impact sparks
  bullet_hole.png   dark disk for the bullet-hole decals
  stone.png         grey noise for box brushes and the mesh field
  cube_tex.png      neutral grey grid substituted for texture/cube_tex.png
                    in the asset pak (same 4000x2000 size as the original)

The two fonts are rendered from ui_src/fonts/share-tech-mono-400.ttf (SIL OFL
1.1, see resource/fallback/OFL.txt). They are Modified Versions under the OFL,
so they do not carry its Reserved Font Name.

model_bounds.txt is not made here; it comes from tools/fallback_bounds.cpp.

Run from the client repo root:  python tools/gen_fallback_assets.py
"""

import math
import os
import random

from PIL import Image, ImageDraw, ImageFont

OUT_DIR = os.path.join("resource", "fallback")
TTF = os.path.join("ui_src", "fonts", "share-tech-mono-400.ttf")
FIRST, LAST = 32, 126


def glyph_mask(font, ch):
    """Coverage of one glyph drawn with its baseline at y = 0, and the ink box
    relative to the pen position (left, top, right, bottom), or None if blank."""
    pad = 64
    img = Image.new("L", (pad * 2, pad * 2), 0)
    ImageDraw.Draw(img).text((pad, pad), ch, font=font, fill=255, anchor="ls")
    box = img.getbbox()
    if box is None:
        return None, None
    return img.crop(box), (box[0] - pad, box[1] - pad, box[2] - pad, box[3] - pad)


def white_with_alpha(mask):
    out = Image.new("RGBA", mask.size, (255, 255, 255, 0))
    out.putalpha(mask)
    return out


def make_bmfont(name, size, line_height, page_w, page_h):
    font = ImageFont.truetype(TTF, size)
    ascent, _ = font.getmetrics()
    base = ascent
    page = Image.new("RGBA", (page_w, page_h), (255, 255, 255, 0))

    chars = []
    x, y, row_h = 1, 1, 0
    for code in range(FIRST, LAST + 1):
        ch = chr(code)
        advance = int(round(font.getlength(ch)))
        mask, box = glyph_mask(font, ch)
        if mask is None:
            # font.cpp drops entries with a zero size, so a blank glyph keeps a
            # transparent 1x1 cell to keep its advance.
            mask, box = Image.new("L", (1, 1), 0), (0, 0, 1, 1)
        w, h = mask.size
        if x + w + 1 > page_w:
            x, y, row_h = 1, y + row_h + 1, 0
        if y + h + 1 > page_h:
            raise SystemExit(f"{name}: glyphs do not fit a {page_w}x{page_h} page")
        page.paste(white_with_alpha(mask), (x, y))
        chars.append((code, x, y, w, h, box[0], base + box[1], advance))
        x += w + 1
        row_h = max(row_h, h)

    page_file = f"{name}_0.png"
    lines = [
        f'info face="fallback mono" size={size} bold=0 italic=0 charset="" unicode=1 '
        f"stretchH=100 smooth=1 aa=1 padding=0,0,0,0 spacing=1,1 outline=0",
        f"common lineHeight={line_height} base={base} scaleW={page_w} scaleH={page_h} "
        f"pages=1 packed=0 alphaChnl=0 redChnl=4 greenChnl=4 blueChnl=4",
        f'page id=0 file="{page_file}"',
        f"chars count={len(chars)}",
    ]
    for code, cx, cy, w, h, xo, yo, adv in chars:
        lines.append(f"char id={code:<4} x={cx:<5} y={cy:<5} width={w:<5} height={h:<5} "
                     f"xoffset={xo:<5} yoffset={yo:<5} xadvance={adv:<5} page=0  chnl=15")
    with open(os.path.join(OUT_DIR, f"{name}.fnt"), "w") as f:
        f.write("\n".join(lines) + "\n")
    page.save(os.path.join(OUT_DIR, page_file))


def make_grid_atlas(name, size, cell, centre_x, baseline_y):
    font = ImageFont.truetype(TTF, size)
    atlas = Image.new("RGBA", (cell * 16, cell * 16), (0, 0, 0, 0))
    for code in range(FIRST + 1, LAST + 1):
        mask, box = glyph_mask(font, chr(code))
        if mask is None:
            continue
        index = code - FIRST
        # Centre the advance box, not the ink, so the column pitch stays even.
        pen_x = centre_x - int(round(font.getlength(chr(code)))) // 2
        ox = (index % 16) * cell + pen_x + box[0]
        oy = (index // 16) * cell + baseline_y + box[1]
        atlas.alpha_composite(white_with_alpha(mask), (ox, oy))
    atlas.save(os.path.join(OUT_DIR, f"{name}.png"))


def make_sparks(size=256):
    img = Image.new("RGBA", (size, size))
    px = img.load()
    c = (size - 1) / 2.0
    for y in range(size):
        for x in range(size):
            r = math.hypot(x - c, y - c) / (size / 2.0)
            a = max(0.0, 1.0 - r) ** 1.8
            # White-hot centre, warmer towards the rim; ImpactFx tints it orange.
            g = int(255 - 70 * min(1.0, r * 1.6))
            b = int(255 - 150 * min(1.0, r * 1.6))
            px[x, y] = (255, g, b, int(255 * a))
    return img


def make_bullet_hole(size=256):
    img = Image.new("RGBA", (size, size))
    px = img.load()
    c = (size - 1) / 2.0
    outer, inner, soft = 0.70, 0.32, 0.08
    for y in range(size):
        for x in range(size):
            r = math.hypot(x - c, y - c) / (size / 2.0)
            alpha = min(1.0, max(0.0, (outer - r) / soft))
            t = min(1.0, max(0.0, (r - inner) / (outer - inner)))
            shade = int(18 + 42 * t)
            px[x, y] = (shade, int(shade * 0.92), int(shade * 0.85), int(255 * alpha))
    return img


def make_stone(size=256, seed=4242):
    rng = random.Random(seed)
    img = Image.new("RGB", (size, size))
    px = img.load()

    # Tileable value noise: a few octaves of lattice noise on a wrapping grid.
    def octave(cells):
        lattice = [[rng.random() for _ in range(cells)] for _ in range(cells)]
        step = size / cells

        def sample(x, y):
            gx, gy = x / step, y / step
            x0, y0 = int(gx) % cells, int(gy) % cells
            x1, y1 = (x0 + 1) % cells, (y0 + 1) % cells
            fx, fy = gx - int(gx), gy - int(gy)
            fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
            top = lattice[y0][x0] * (1 - fx) + lattice[y0][x1] * fx
            bot = lattice[y1][x0] * (1 - fx) + lattice[y1][x1] * fx
            return top * (1 - fy) + bot * fy
        return sample

    octaves = [(octave(4), 0.5), (octave(8), 0.25), (octave(16), 0.15), (octave(64), 0.10)]
    for y in range(size):
        for x in range(size):
            n = sum(f(x, y) * w for f, w in octaves)
            v = int(96 + 70 * n)
            px[x, y] = (v, v - 2, v - 6)
    return img


def make_cube_tex(width=4000, height=2000, cell=100):
    img = Image.new("RGB", (width, height), (128, 128, 128))
    draw = ImageDraw.Draw(img)
    grid = (138, 138, 138)
    for x in range(0, width, cell):
        draw.line([(x, 0), (x, height - 1)], fill=grid, width=2)
    for y in range(0, height, cell):
        draw.line([(0, y), (width - 1, y)], fill=grid, width=2)
    return img


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    make_bmfont("fallback_mono_32", size=28, line_height=32, page_w=256, page_h=256)
    make_grid_atlas("fallback_mono_ascii_512", size=23, cell=32, centre_x=16, baseline_y=23)
    make_sparks().save(os.path.join(OUT_DIR, "sparks.png"))
    make_bullet_hole().save(os.path.join(OUT_DIR, "bullet_hole.png"))
    make_stone().save(os.path.join(OUT_DIR, "stone.png"))
    make_cube_tex().save(os.path.join(OUT_DIR, "cube_tex.png"))
    print(f"wrote {OUT_DIR}")


if __name__ == "__main__":
    main()
