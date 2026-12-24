"""Draws assets/app/DJSync.ico: the mark on a dark plate, for every size on whole pixels."""
import io, struct, sys
from PIL import Image, ImageDraw

def picture(n, k=8):
    im = Image.new("RGBA", (n * k, n * k), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    box = lambda x, y, w, h, r, c: d.rounded_rectangle((x * k, y * k, (x + w) * k - 1, (y + h) * k - 1), r * k, fill=c)
    box(0, 0, n, n, n * 0.22, (58, 58, 66, 255))
    edge = max(1, round(n / 64))
    box(edge, edge, n - 2 * edge, n - 2 * edge, n * 0.22 - edge, (13, 13, 15, 255))
    w, gap, h, step = max(2, round(n * 0.18)), max(1, round(n * 0.11)), round(n * 0.5), max(2, round(n * 0.14))
    x, y = (n - 2 * w - gap) // 2, (n - h - step) // 2
    box(x, y, w, h, w / 2, (255, 255, 255, 255))
    box(x + w + gap, y + step, w, h, w / 2, (255, 255, 255, 255))
    return im.resize((n, n), Image.BOX)

sizes = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
data = []
for n in sizes:
    b = io.BytesIO(); picture(n).save(b, "PNG"); data.append(b.getvalue())
at = 6 + 16 * len(sizes)
head = struct.pack("<HHH", 0, 1, len(sizes))
for n, b in zip(sizes, data):
    head += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(b), at); at += len(b)
open(sys.argv[1] if len(sys.argv) > 1 else "assets/app/DJSync.ico", "wb").write(head + b"".join(data))
if len(sys.argv) > 2:  # a sheet to look at
    s = Image.new("RGB", (620, 280), (90, 90, 96)); x = 8
    for n in sizes: s.paste(picture(n), (x, 8), picture(n)); x += n + 8
    s.save(sys.argv[2])
