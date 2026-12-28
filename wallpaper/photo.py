# Gives a photo depth: sky, mountains and a forest in front, for luma-wallpaper.
#   py wallpaper/photo.py PHOTO OUT_FOLDER WIDTHxHEIGHT      size of the whole desktop, all monitors together
# Finds the ridge and the treetops by contrast, so it fits this kind of picture, not every one. Needs numpy and Pillow.
import sys, os
import numpy as np
from PIL import Image, ImageFilter
Image.MAX_IMAGE_PIXELS = None
ROOM = 48  # spare picture on every side, the same as in main.cpp

def blur(a, r):  # two box filters, close to a soft Gaussian
    for axis in (0, 1, 0, 1):
        pad = [(0, 0), (0, 0)]; pad[axis] = (r + 1, r)
        c = np.cumsum(np.pad(a, pad, mode='edge'), axis=axis, dtype=np.float64)
        n = c.shape[axis]; q = 2 * r + 1
        a = ((np.take(c, range(q, n), axis) - np.take(c, range(0, n - q), axis)) / q).astype(np.float32)
    return a

def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)

def median1(a, n):
    p = np.pad(a, n, mode='edge')
    return np.median(np.lib.stride_tricks.sliding_window_view(p, 2 * n + 1), axis=1)

photo, out, size = sys.argv[1:4]
W, H = (int(v) + 2 * ROOM for v in size.split('x'))
im = Image.open(photo).convert('RGB')
k = min(im.width / W, im.height / H)
w, h = W * k, H * k
im = im.resize((W, H), Image.LANCZOS, box=((im.width - w) / 2, (im.height - h) / 2, (im.width + w) / 2, (im.height + h) / 2))
folder = os.path.join(out, 'span'); os.makedirs(folder, exist_ok=True)
im.save(os.path.join(folder, 'color.jpg'), quality=95, subsampling=0)

s = im.resize((W // 2, H // 2), Image.LANCZOS)
rgb = np.asarray(s).astype(np.float32); light = rgb @ np.float32([.3, .59, .11]); hh, ww = light.shape
Y = np.arange(hh)[:, None] / hh
# Ridge: from the top, the first row where the picture leaves the smooth sky, column by column.
soft = np.stack([blur(rgb[..., c], 3) for c in range(3)], -1)
step = np.abs(np.roll(soft, -6, 0) - np.roll(soft, 6, 0)).sum(-1); step[:12] = 0; step[-12:] = 0
hit = step > 20
ridge = np.where(hit.any(0), hit.argmax(0), hh).astype(np.float32)
ok = ridge < hh * .62  # where mist hides the ridge, go on from what is seen beside it
ridge = np.interp(np.arange(ww), np.arange(ww)[ok], ridge[ok]) if ok.any() else np.full(ww, hh * .6)
ridge = median1(ridge, 25)
# Trees: dark against the mist right above them, and everything below their tips.
near = blur(light, 60)
dark = smooth(6, 16, near - light) * smooth(.615, .635, Y)
solid = smooth(.70, .75, Y)
trees = np.clip(np.maximum(dark, solid), 0, 1)
trees = np.asarray(Image.fromarray((trees * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.GaussianBlur(1.2))).astype(np.float32) / 255
land = smooth(-3, 3, np.arange(hh)[:, None] - ridge[None, :])
mountain = .14 + .36 * smooth(.25, .66, Y)
forest = .62 + .38 * smooth(.60, 1., Y)
depth = land * mountain; depth = depth * (1 - trees) + forest * trees
d = Image.fromarray((np.clip(depth, 0, 1) * 255).astype(np.uint8)).resize((W, H), Image.BICUBIC)
d.save(os.path.join(folder, 'depth.png'))
if len(sys.argv) > 4: d.resize((W // 4, H // 4)).save(sys.argv[4])
