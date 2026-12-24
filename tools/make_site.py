"""Makes the pictures and fonts of the download page (index.html).

  out/x64/Release/djsync-shots.exe local/site site-
  python tools/make_site.py local/site

Needs: pip install pillow fonttools brotli
"""
import os, subprocess, sys
from PIL import Image, ImageChops, ImageDraw, ImageFont

shots, out, fonts = sys.argv[1], "site", "assets/fonts"
canvas = (13, 13, 15)
os.makedirs(out, exist_ok=True)

def shot(k, name): return Image.open(f"{shots}/site-{k}-{name}.png").convert("RGB")
def save(im, name): im.save(f"{out}/{name}.webp", lossless=True, quality=100, method=6)

for k in (1, 2):
    tail = "" if k == 1 else "@2x"
    for name in ("library", "review", "found", "conflicts", "history"):
        im = shot(k, name)
        # The first step of the setup without the empty part of the window.
        if name == "found": im = im.crop((210 * k, 148 * k, 910 * k, 628 * k))
        save(im, name + tail)
    for name in ("synced", "syncing", "waiting"):
        im = shot(k, "tray-" + name)
        # The small window itself: everything its border encloses.
        line = im.convert("L").point(lambda v: 255 if v > 24 else 0).getbbox()
        save(im.crop(line), "tray-" + name + tail)

# The ones that open in full: two small sizes for the page, and the full one.
for name in ("folder", "syncing", "waiting", "libraries", "settings", "update"):
    im = shot(2, name).crop((0, 0, 2240, 1280))
    save(im, name + "-full")
    for k, tail in ((1, ""), (2, "@2x")): save(im.resize((548 * k, 313 * k), Image.LANCZOS, box=(0, 0, 2240, 1279.4)), name + tail)

latin = "U+0020-007E,U+00A9,U+00B7,U+2013,U+2018-2019,U+201C-201D,U+2026"
for name in ("Inter-Regular", "Inter-SemiBold", "Sora-SemiBold"):
    subprocess.run([sys.executable, "-m", "fontTools.subset", f"{fonts}/{name}.ttf", f"--unicodes={latin}", "--flavor=woff2", "--layout-features=kern,liga,calt,ccmp,locl,mark,tnum", f"--output-file={out}/{name}.woff2"], check=True)

# The mark: one cue, in both programs. The same drawing as in the title bar, at its size of 12 by 18 logical pixels.
mark = '<rect width="4" height="12" rx="2"/><rect x="7" y="6" width="4" height="12" rx="2"/>'
open(f"{out}/icon.svg", "w", newline="\n").write(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32"><rect width="32" height="32" rx="7" fill="#0d0d0f"/><g fill="#fff" transform="translate(10.5 7)">{mark}</g></svg>\n')

def plate(n):
    im = Image.new("RGB", (n * 4, n * 4), canvas); d = ImageDraw.Draw(im); u = n * 4 / 32
    for x, y in ((10.5, 7), (17.5, 13)): d.rounded_rectangle((x * u, y * u, (x + 4) * u, (y + 12) * u), 2 * u, fill="white")
    return im.resize((n, n), Image.LANCZOS)
plate(180).save(f"{out}/icon-180.png", optimize=True)

# What a link to the page shows in chats and on social sites.
card = Image.new("RGB", (1200, 630), canvas); d = ImageDraw.Draw(card)
glow = Image.radial_gradient("L").resize((1500, 760)); glow = ImageChops.invert(glow).point(lambda v: int(v * 0.17))
card.paste((255, 255, 255), (-150, -120), glow)
u = 4.2
for x, y in ((64, 62), (64 + 7 * u, 62 + 6 * u)): d.rounded_rectangle((x, y, x + 4 * u, y + 12 * u), 2 * u, fill="white")
d.text((64 + 17 * u, 62 + 9 * u), "DJSync", "white", ImageFont.truetype(f"{fonts}/Sora-SemiBold.ttf", 68), anchor="lm")
d.text((64, 186), "Your hot cues, the same in Serato and rekordbox", (196, 196, 202), ImageFont.truetype(f"{fonts}/Inter-Regular.ttf", 31), anchor="lm")
app = shot(2, "library").crop((0, 0, 2240, 830)).resize((1072, 397), Image.LANCZOS)
mask = Image.new("L", app.size, 0); ImageDraw.Draw(mask).rounded_rectangle((0, 0, app.width - 1, app.height + 40), 12, fill=255)
card.paste(app, (64, 240), mask); d.rounded_rectangle((63, 239, 1136, 690), 13, outline=(58, 58, 66), width=1)
card.save(f"{out}/card.png", optimize=True)

print(sum(os.path.getsize(f"{out}/{f}") for f in os.listdir(out)) // 1024, "KB in", out)
