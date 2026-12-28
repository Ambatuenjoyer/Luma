"""Puts Luma's preview pictures on a plain evening backdrop for the README. Needs Pillow and numpy.

    luma-shell --preview DIR
    luma-menu --render DIR/menu.png
    python docs/pictures.py DIR
"""
import sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

src, out = Path(sys.argv[1]), Path(__file__).parent
BLUR = 24


def backdrop(w, h):
    y, x = np.mgrid[0:h, 0:w].astype(float)
    y, u = y / h, x / w
    pic = np.stack([np.interp(y, [0, .55, 1], c) for c in ([38, 92, 150], [62, 92, 120], [104, 134, 160])], -1)
    for k, (base, tone) in enumerate([(.62, (70, 84, 122)), (.74, (46, 58, 90)), (.87, (26, 34, 56))]):
        ridge = base + sum(a * np.sin(u * f * 6.283 + p * (k + 1)) for a, f, p in [(.05, 1.3, 1.1), (.025, 3.7, 2.3), (.01, 9.1, .7)])
        a = np.clip((y - ridge) * h, 0, 1)[..., None]
        pic = pic * (1 - a) + np.array(tone) * a
    pic += np.random.default_rng(1).normal(0, 1.2, pic.shape)  # Keeps the sky from banding.
    return Image.fromarray(np.clip(pic, 0, 255).astype("uint8"))


def glass_mask(i, rgb, bar):
    """Where the preview drew flat grey as a stand-in for glass: the rim and the gaps between plates."""
    grey = np.clip(1 - np.abs(rgb - (54, 55, 59)).max(-1) / 14, 0, 1)
    near = Image.fromarray(((grey > .3) * 255).astype("uint8")).filter(ImageFilter.MaxFilter(3))
    if not bar:  # Only what hangs together with the rim, never a grey inside a plate.
        for p in [(i.width // 2, 6), (i.width // 2, i.height - 7), (6, i.height // 2), (i.width - 7, i.height // 2)]:
            if near.getpixel(p) == 255:
                ImageDraw.floodfill(near, p, 128)
        near = near.point(lambda v: 255 if v == 128 else 0)
    return (grey * (np.asarray(near) > 0))[..., None]


def put(pic, name, x, y, scale=1.0, glass=True, bar=False, corner=0):
    i = Image.open(src / f"{name}.png").convert("RGBA")
    if scale != 1:
        i = i.resize((round(i.width * scale), round(i.height * scale)), Image.LANCZOS)
    a = np.asarray(i).astype(float)
    rgb, alpha = a[..., :3], a[..., 3:] / 255
    box = (x, y, x + i.width, y + i.height)
    under = np.asarray(pic.crop(box)).astype(float)
    if glass:
        g = glass_mask(i, rgb, bar)
        blurred = np.asarray(pic.filter(ImageFilter.GaussianBlur(BLUR)).crop(box)).astype(float) * .62 + 14
        rgb = rgb * (1 - g) + blurred * g
    if corner:
        m = Image.new("L", (i.width * 4, i.height * 4))
        ImageDraw.Draw(m).rounded_rectangle((0, 0, m.width - 1, m.height - 1), corner * 4, 255)
        alpha = alpha * (np.asarray(m.resize(i.size, Image.LANCZOS)) / 255)[..., None]
    pic.paste(Image.fromarray(np.clip(rgb * alpha + under * (1 - alpha), 0, 255).astype("uint8")), box)


def row(file, names, scale, gap=40, margin=48):
    sizes = [tuple(round(v * scale) for v in Image.open(src / f"{n}.png").size) for n in names]
    pic = backdrop(sum(s[0] for s in sizes) + gap * (len(names) - 1) + 2 * margin, max(s[1] for s in sizes) + 2 * margin)
    x = margin
    for n, s in zip(names, sizes):
        put(pic, n, x, margin, scale)
        x += s[0] + gap
    pic.save(out / file, optimize=True)


desk = backdrop(1920, 1080)
put(desk, "bar-media-1920", 0, 0, bar=True)
put(desk, "flyout-overview-lights", 1920 - 368 - 12, 46, .5)
put(desk, "start", (1920 - 764) // 2, 1080 - 58 - 10 - 540 - 14, .5)
put(desk, "dock", (1920 - Image.open(src / "dock.png").width // 2) // 2, 1080 - 58 - 10, .5, glass=False)
put(desk, "menu", 90, 330, .8, glass=False, corner=8)
desk.save(out / "desktop.png", optimize=True)
row("panels.png", ["flyout-calendar", "flyout-notes", "flyout-downloads", "tray"], .62)
row("lighting.png", ["flyout-lights-sample", "flyout-device-dream", "flyout-device-effect", "flyout-scene-edit"], .62)
row("search.png", ["search"], .8)
