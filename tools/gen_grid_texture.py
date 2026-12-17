"""Writes resource/texture/grid.png: a white 1024 px tile with a border, centre lines, a centre cross and corner brackets."""
import sys
from PIL import Image, ImageDraw

SIZE = 1024
INK = (127, 127, 127, 255)


def main(out):
    im = Image.new("RGBA", (SIZE, SIZE), (255, 255, 255, 255))
    d = ImageDraw.Draw(im)
    box = lambda x, y, w, h: d.rectangle([x, y, x + w - 1, y + h - 1], fill=INK)
    m = SIZE // 2
    box(0, 0, SIZE, 2); box(0, SIZE - 2, SIZE, 2); box(0, 0, 2, SIZE); box(SIZE - 2, 0, 2, SIZE)
    box(m - 2, 0, 4, SIZE); box(0, m - 2, SIZE, 4)
    box(m - 10, m - 41, 20, 82); box(m - 41, m - 10, 82, 20)
    for cx in (0, SIZE - 40):
        for cy in (0, SIZE - 40):
            box(cx, cy if cy == 0 else SIZE - 10, 40, 10)
            box(0 if cx == 0 else SIZE - 10, cy, 10, 40)
    im.save(out, optimize=True)


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "resource/texture/grid.png")
