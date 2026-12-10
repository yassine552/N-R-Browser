#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
"""Generate the bundled NØR New-Tab backgrounds (1536x864 JPEG).

All images are ORIGINAL artworks generated procedurally by this script for
NØR Browser — no third-party photographs, no downloaded assets. License:
the generated IMAGES are dedicated CC0 1.0 / public domain by the NØR
authors (see resources/backgrounds/README.md); this script itself is
project code under GPL-3.0-or-later.

Design brief (matches the NØR identity): calm graphite/slate bases, quiet
violet accents, dark-cinematic and minimal-technical moods, one light pair
for light-scheme readability. No text, no logos, no watermarks.

Output: nor-browser/resources/backgrounds/nor-*.jpg (+ thumbs/*.jpg) and a
printed manifest (id, dark flag, avg luminance, file size) for C++.
"""
import os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

W, H = 1536, 864
OUT = os.path.join(os.path.dirname(__file__), "..", "resources", "backgrounds")
THUMBS = os.path.join(OUT, "thumbs")
os.makedirs(THUMBS, exist_ok=True)

rng = np.random.default_rng(20261031)


# ---------------------------------------------------------------- helpers --
def value_noise(w, h, cell=64, seed=0):
    """Smooth value noise via a small random grid upscaled bicubically."""
    g = np.random.default_rng(seed)
    gw = max(2, int(np.ceil(w / cell)) + 1)
    gh = max(2, int(np.ceil(h / cell)) + 1)
    small = g.random((gh, gw)).astype(np.float32)
    img = Image.fromarray((small * 255).astype(np.uint8), "L")
    img = img.resize((w, h), Image.BICUBIC)
    return np.asarray(img).astype(np.float32) / 255.0


def fbm(w, h, cell=64, octaves=4, seed=0):
    """Fractal Brownian motion (sum of value noise octaves)."""
    acc = np.zeros((h, w), np.float32)
    amp, total = 1.0, 0.0
    c = cell
    for o in range(octaves):
        acc += amp * value_noise(w, h, cell=c, seed=seed + 17 * o)
        total += amp
        amp *= 0.55
        c = max(4, c // 2)
    return acc / total


def to_img(arr):
    return Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), "RGB")


def add_grain(im, sigma=2.2, seed=0):
    """Subtle photographic grain (keeps big flat areas from banding)."""
    g = np.random.default_rng(seed)
    a = np.asarray(im).astype(np.float32)
    noise = g.normal(0.0, sigma, a.shape[:2])[:, :, None]
    return to_img(a + noise)


def vignette(im, strength=0.22):
    a = np.asarray(im).astype(np.float32)
    y, x = np.mgrid[0 : H, 0 : W]
    cx, cy = W / 2, H / 2
    d = np.sqrt(((x - cx) / (W / 2)) ** 2 + ((y - cy) / (H / 2)) ** 2)
    m = 1.0 - strength * np.clip(d - 0.55, 0, 1) ** 1.6
    return to_img(a * m[:, :, None])


def vertical_gradient(top, bottom):
    t = np.linspace(0.0, 1.0, H)[:, None, None]
    top = np.array(top, np.float32)
    bottom = np.array(bottom, np.float32)
    return np.repeat(top[None, None, :] + (bottom - top)[None, None, :] * t, W, axis=1)


def save(im, name, quality=80):
    path = os.path.join(OUT, name + ".jpg")
    im = im.filter(ImageFilter.GaussianBlur(0.4))  # kill single-pixel harshness
    im.save(path, "JPEG", quality=quality, optimize=True, progressive=True)
    # thumbnail: center crop to 16:9 then downscale
    th = im.copy()
    tw, thh = 240, 135
    ratio = max(tw / im.width, thh / im.height)
    nw, nh = int(im.width * ratio + 0.5), int(im.height * ratio + 0.5)
    th = th.resize((nw, nh), Image.LANCZOS).crop(((nw - tw) // 2, (nh - thh) // 2,
                                                  (nw - tw) // 2 + tw, (nh - thh) // 2 + thh))
    th.save(os.path.join(THUMBS, name + ".jpg"), "JPEG", quality=70, optimize=True)
    a = np.asarray(im.convert("L")).astype(np.float32)
    lum = float(a.mean())
    kb = os.path.getsize(path) / 1024
    print(f"{name:16s} dark={lum < 110!s:5s} lum={lum:6.1f}  {kb:7.1f} KB")
    return lum


def draw_glow(layer, xy, radius, color, alpha):
    d = ImageDraw.Draw(layer)
    x, y = xy
    d.ellipse([x - radius, y - radius, x + radius, y + radius],
              fill=color + (alpha,))


# ---------------------------------------------------------------- backgrounds --
def bg_aurora():
    """Deep graphite night with quiet violet aurora curtains + faint stars."""
    base = vertical_gradient((11, 13, 20), (23, 25, 34))
    im = to_img(base)
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(glow)
    # aurora curtains: sine-modulated bands, additive violet/indigo
    for band, (y0, amp, freq, phase, col, a, wdt) in enumerate([
        (250, 70, 3.1, 0.4, (139, 92, 246), 66, 26),   # NØR violet
        (330, 55, 2.3, 2.2, (109, 84, 210), 48, 34),
        (430, 80, 2.7, 4.0, (86, 104, 190), 34, 44),
        (560, 46, 1.9, 1.1, (139, 92, 246), 24, 60),
    ]):
        xs = np.arange(W)
        ys = y0 + amp * np.sin(xs / W * freq * np.pi * 2 + phase) \
                  + amp * 0.35 * np.sin(xs / W * freq * 5.1 * np.pi + phase * 2)
        pts = list(zip(xs.tolist(), ys.tolist()))
        d.line(pts, fill=col + (a,), width=wdt)
    glow = glow.filter(ImageFilter.GaussianBlur(46))
    im = Image.alpha_composite(im.convert("RGBA"), glow)
    # stars, upper half
    st = ImageDraw.Draw(im)
    g = np.random.default_rng(7)
    for _ in range(150):
        x, y = int(g.random() * W), int(g.random() * H * 0.62)
        b = g.random()
        if b > 0.93:
            st.point((x, y), fill=(230, 233, 245, 235))
            st.point((x + 1, y), fill=(230, 233, 245, 90))
        else:
            st.point((x, y), fill=(200, 205, 220, 70 + int(90 * b)))
    return vignette(add_grain(im.convert("RGB"), 1.8, 3), 0.20)


def bg_nebula():
    """Deep-space nebula: layered slate-blue/violet clouds over a starfield."""
    base = vertical_gradient((7, 9, 15), (13, 15, 23))
    cloud1 = fbm(W, H, cell=220, octaves=5, seed=11)
    cloud2 = fbm(W, H, cell=140, octaves=5, seed=29)
    r = base[:, :, 0] + 34 * np.clip(cloud1 - 0.35, 0, 1) ** 1.3
    g = base[:, :, 1] + 30 * np.clip(cloud1 - 0.35, 0, 1) ** 1.3
    b = base[:, :, 2] + 46 * np.clip(cloud1 - 0.35, 0, 1) ** 1.2 \
        + 30 * np.clip(cloud2 - 0.45, 0, 1) ** 1.5
    # faint violet breath in the middle-left region
    mask = np.clip(1.2 - np.sqrt(((np.mgrid[0:H, 0:W][1] - W * 0.38) / (W * 0.42)) ** 2
                                 + ((np.mgrid[0:H, 0:W][0] - H * 0.42) / (H * 0.5)) ** 2), 0, 1)
    g += 20 * mask * cloud2
    b += 34 * mask * cloud2
    im = to_img(np.stack([r, g, b], axis=2)).filter(ImageFilter.GaussianBlur(2))
    # starfield: power-law brightness, few with diffraction spikes
    st = ImageDraw.Draw(im)
    g2 = np.random.default_rng(5)
    n = 1500
    xs = g2.random(n) * W
    ys = g2.random(n) * H
    bs = g2.random(n) ** 3.0
    for x, y, b in zip(xs, ys, bs):
        v = int(90 + 160 * b)
        st.point((int(x), int(y)), fill=(v, v, min(255, v + 12)))
    for _ in range(9):  # bright ones
        x, y = g2.random() * W, g2.random() * H
        v = 235
        st.point((int(x), int(y)), fill=(v, v, 250))
        st.line([(x - 7, y), (x + 7, y)], fill=(150, 155, 190, 120), width=1)
        st.line([(x, y - 7), (x, y + 7)], fill=(150, 155, 190, 120), width=1)
    return vignette(add_grain(im, 1.6, 8), 0.24)


def bg_ridge():
    """Dark cinematic mountain ridges at violet dusk, thin moon."""
    sky = vertical_gradient((26, 28, 38), (40, 42, 54))
    # Break 8-bit gradient banding: large-scale organic drift + grain dither.
    drift = (fbm(W, H, cell=260, octaves=3, seed=37) - 0.5) * 5.0
    sky = sky + drift[:, :, None]
    im = to_img(sky)
    im = add_grain(im, 2.8, 12)
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.62, H * 0.78), 300, (124, 92, 214), 34)   # horizon violet
    draw_glow(glow, (W * 0.62, H * 0.80), 130, (150, 120, 230), 30)
    draw_glow(glow, (W * 0.80, H * 0.16), 46, (235, 238, 248), 90)   # moon core
    glow = glow.filter(ImageFilter.GaussianBlur(60))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    # ridge layers: far (lighter, atmospheric) -> near (darkest)
    xs = np.arange(W)
    for i, (base_y, amp, seed, tone) in enumerate([
        (H * 0.52, 90, 41, (44, 48, 60)),
        (H * 0.62, 110, 43, (34, 37, 47)),
        (H * 0.72, 130, 47, (25, 27, 35)),
        (H * 0.84, 150, 53, (16, 17, 23)),
    ]):
        n = fbm(W, 8, cell=90, octaves=4, seed=seed)[0]
        ys = base_y + amp * (n - 0.5)
        d = ImageDraw.Draw(im)
        pts = [(0, H)] + list(zip(xs.tolist(), ys.tolist())) + [(W, H)]
        d.polygon(pts, fill=tone)
        im = im.filter(ImageFilter.GaussianBlur(0.6))
    return vignette(add_grain(im, 1.0, 13), 0.18)


def bg_zenith():
    """Calm light dawn sky — the light-scheme counterpart. Soft, airy."""
    base = vertical_gradient((233, 236, 244), (246, 243, 237))
    c = fbm(W, H, cell=300, octaves=4, seed=71)
    w = np.clip(c - 0.42, 0, 1) ** 1.2
    a = base + np.stack([10 * w, 10 * w, 12 * w], axis=2)  # faint cloud lift
    im = to_img(a)
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.82, H * 0.18), 260, (255, 252, 244), 95)  # soft sun
    glow = glow.filter(ImageFilter.GaussianBlur(90))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    # two long cloud wisps
    d = ImageDraw.Draw(im, "RGBA")
    xs = np.arange(W)
    for y0, seed, alpha in [(H * 0.30, 91, 20), (H * 0.52, 97, 15), (H * 0.70, 101, 12)]:
        n = fbm(W, 4, cell=160, octaves=3, seed=seed)[0]
        ys = y0 + 26 * (n - 0.5)
        pts = list(zip(xs.tolist(), ys.tolist()))
        d.line(pts, fill=(255, 255, 255, alpha), width=16)
    im = im.filter(ImageFilter.GaussianBlur(18))
    return add_grain(im, 0.9, 17)


def bg_mesh():
    """Minimal technical mesh on light gray — nodes + hairlines, top-right."""
    base = np.zeros((H, W, 3), np.float32)
    base[:, :] = (239, 241, 245)
    im = to_img(base)
    g = np.random.default_rng(131)
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    nodes = []
    for _ in range(95):
        x = g.random() * W
        y = g.random() * H
        # density increases toward top-right corner
        keep = (x / W * 0.5 + (1 - y / H) * 0.5 + 0.25) > g.random() * 0.9
        if keep:
            nodes.append((x, y))
    for i, (x1, y1) in enumerate(nodes):
        for x2, y2 in nodes[i + 1:]:
            dist = ((x1 - x2) ** 2 + (y1 - y2) ** 2) ** 0.5
            if dist < 190:
                fade = 1.0 - dist / 190.0
                a = int(46 * fade)
                d.line([(x1, y1), (x2, y2)], fill=(72, 82, 98, a), width=1)
    for x, y in nodes:
        d.ellipse([x - 2.2, y - 2.2, x + 2.2, y + 2.2], fill=(96, 106, 124, 110))
    # one quiet violet node cluster accent
    ax, ay = W * 0.74, H * 0.26
    for x, y in nodes:
        if (x - ax) ** 2 + (y - ay) ** 2 < 130 ** 2:
            d.ellipse([x - 2.8, y - 2.8, x + 2.8, y + 2.8], fill=(139, 92, 246, 150))
    layer = layer.filter(ImageFilter.GaussianBlur(0.4))
    im = Image.alpha_composite(im.convert("RGBA"), layer).convert("RGB")
    return add_grain(im, 1.0, 19)


def bg_slate():
    """Abstract professional: soft slate/graphite planes + one violet tide."""
    base = np.zeros((H, W, 3), np.float32)
    base[:, :] = (35, 38, 44)
    im = to_img(base)
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    # large rotated soft planes
    for (cx, cy, wd, ht, ang, col, a) in [
        (W * 0.22, H * 0.30, 900, 520, 24, (54, 59, 69), 255),
        (W * 0.78, H * 0.24, 820, 460, -18, (28, 30, 36), 235),
        (W * 0.55, H * 0.78, 1000, 520, 8, (44, 49, 58), 205),
        (W * 0.86, H * 0.62, 560, 700, 32, (74, 64, 118), 120),  # violet tide
    ]:
        box = [(-wd / 2, -ht / 2), (wd / 2, ht / 2)]
        poly = [(cx + x * np.cos(ang) - y * np.sin(ang),
                 cy + x * np.sin(ang) + y * np.cos(ang)) for x, y in box]
        d.polygon(poly, fill=col + (a,))
    layer = layer.filter(ImageFilter.GaussianBlur(120))
    im = Image.alpha_composite(im.convert("RGBA"), layer).convert("RGB")
    # fine texture lift so planes read as material, not smudge
    tex = fbm(W, H, cell=8, octaves=2, seed=211)
    a = np.asarray(im).astype(np.float32)
    a += (tex[:, :, None] - 0.5) * 3.5
    return vignette(add_grain(to_img(a), 0.7, 23), 0.16)


def bg_dune():
    """Warm dark dunes at twilight — calm, natural, low-detail."""
    base = vertical_gradient((30, 25, 19), (48, 41, 30))
    drift = (fbm(W, H, cell=300, octaves=3, seed=303) - 0.5) * 5.0
    base = base + drift[:, :, None]
    im = add_grain(to_img(base), 2.9, 28)
    # last light on the horizon
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.30, H * 0.26), 260, (150, 116, 82), 46)
    glow = glow.filter(ImageFilter.GaussianBlur(120))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    xs = np.arange(W)
    d = ImageDraw.Draw(im)
    for i, (base_y, amp, seed, tone) in enumerate([
        (H * 0.42, 60, 307, (58, 49, 36)),
        (H * 0.58, 78, 311, (48, 40, 29)),
        (H * 0.74, 92, 313, (39, 32, 23)),
        (H * 0.90, 84, 317, (29, 24, 17)),
    ]):
        n = fbm(W, 8, cell=130, octaves=3, seed=seed)[0]
        ys = base_y + amp * (n - 0.5) + 14 * np.sin(xs / W * (1.3 + i) * np.pi)
        pts = [(0, H)] + list(zip(xs.tolist(), ys.tolist())) + [(W, H)]
        d.polygon(pts, fill=tone)
        im = im.filter(ImageFilter.GaussianBlur(1.2))
    # ridge highlights: soft crest light on each dune
    hl = ImageDraw.Draw(im, "RGBA")
    for i, (base_y, amp, seed) in enumerate([
        (H * 0.42, 60, 307), (H * 0.58, 78, 311), (H * 0.74, 92, 313),
    ]):
        n = fbm(W, 8, cell=130, octaves=3, seed=seed)[0]
        ys = base_y + amp * (n - 0.5) + 14 * np.sin(xs / W * (1.3 + i) * np.pi)
        pts = list(zip(xs.tolist(), ys.tolist()))
        hl.line(pts, fill=(126, 102, 74, 40), width=3)
    im = im.filter(ImageFilter.GaussianBlur(2.5))
    return vignette(add_grain(im, 1.8, 29), 0.20)


def bg_graphite():
    """Identity piece: graphite field with quiet topographic contours."""
    base = np.zeros((H, W, 3), np.float32)
    base[:, :] = (23, 25, 30)
    im = to_img(base)
    layer = ImageDraw.Draw(im, "RGBA")
    field = fbm(W, H, cell=180, octaves=4, seed=401)
    # horizontal contour polylines displaced by the field (topographic feel)
    accent_row = 14
    for row, y in enumerate(np.linspace(40, H - 40, 26)):
        disp = (field[int(np.clip(y, 0, H - 1)), :] - 0.5) * 120
        pts = list(zip(np.arange(W).tolist(), (y + disp).tolist()))
        if row == accent_row:
            layer.line(pts, fill=(139, 92, 246, 26), width=8)   # soft under-glow
            layer.line(pts, fill=(139, 92, 246, 70), width=4)   # smooth core
        else:
            a = 12 + int(10 * (row % 3 == 0))
            layer.line(pts, fill=(70, 76, 88, a), width=2)
    im = im.filter(ImageFilter.GaussianBlur(1.4))
    # soft corner depth
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.12, H * 0.88), 320, (16, 17, 22), 120)
    draw_glow(glow, (W * 0.90, H * 0.10), 260, (30, 33, 40), 90)
    glow = glow.filter(ImageFilter.GaussianBlur(130))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    return add_grain(im, 1.2, 31)


# ---------------------------------------------------------- expansion pack --
# 12 additional backgrounds for the expanded gallery: dark & minimalist,
# nature & landscape, abstract & geometric, soft gradients, purple-themed.


def bg_obsidian():
    """Near-black obsidian plane with one soft diagonal sheen."""
    base = vertical_gradient((13, 14, 17), (22, 23, 27))
    sheen = np.zeros((H, W), np.float32)
    y, x = np.mgrid[0:H, 0:W]
    # diagonal band from top-left to bottom-right
    d = np.abs((x / W + y / H) - 0.95)
    band = np.clip(1.0 - d / 0.35, 0, 1) ** 2.2
    a = base + np.stack([10 * band, 11 * band, 16 * band], axis=2)
    im = to_img(a)
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.85, H * 0.12), 240, (60, 62, 78), 60)
    glow = glow.filter(ImageFilter.GaussianBlur(140))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    tex = fbm(W, H, cell=7, octaves=2, seed=509)
    a = np.asarray(im).astype(np.float32)
    a += (tex[:, :, None] - 0.5) * 2.8
    return vignette(add_grain(to_img(a), 1.0, 503), 0.18)


def bg_carbon():
    """Fine carbon-fibre weave: dark cross-hatch, barely-there."""
    base = np.zeros((H, W, 3), np.float32)
    base[:, :] = (24, 25, 29)
    xs = np.arange(W)[None, :].repeat(H, 0)
    ys = np.arange(H)[:, None].repeat(W, 1)
    weave = (np.sin(xs * 0.55) * 0.5 + np.sin(ys * 0.55) * 0.5
             + np.sin((xs + ys) * 0.38) * 0.35)
    a = base + weave[:, :, None] * 2.6
    # soft directional light from upper-left
    light = np.clip(1.0 - (xs / W + ys / H) / 2.4, 0, 1) ** 1.6
    a += np.stack([6 * light, 6 * light, 8 * light], axis=2)
    im = to_img(a).filter(ImageFilter.GaussianBlur(0.5))
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.18, H * 0.85), 300, (17, 18, 22), 110)
    glow = glow.filter(ImageFilter.GaussianBlur(150))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    return vignette(add_grain(im, 1.1, 521), 0.16)


def bg_fjord():
    """Midnight fjord: still dark water, layered cliff walls, cold moonlight."""
    sky = vertical_gradient((16, 21, 30), (30, 36, 46))
    im = to_img(sky)
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.24, H * 0.18), 120, (220, 228, 244), 100)  # moon
    draw_glow(glow, (W * 0.24, H * 0.18), 300, (120, 140, 180), 26)
    glow = glow.filter(ImageFilter.GaussianBlur(70))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    d = ImageDraw.Draw(im)
    xs = np.arange(W)
    # cliff walls left and right, receding tones
    for i, (side, base_x, seed, tone) in enumerate([
        ("L", W * 0.30, 601, (22, 26, 33)),
        ("L", W * 0.18, 607, (16, 19, 25)),
        ("R", W * 0.72, 613, (24, 28, 36)),
        ("R", W * 0.83, 619, (15, 18, 24)),
    ]):
        n = fbm(W, 8, cell=110, octaves=3, seed=seed)[0]
        wall = base_x + 90 * (n - 0.5)
        pts = ([(0, 0), (0, H)] + list(zip(xs.tolist(), wall.tolist()))
               + [(W, 0)]) if side == "L" else \
              ([(W, 0), (W, H)] + list(zip(xs.tolist(), wall.tolist()))
               + [(0, 0)])
        d.polygon(pts, fill=tone)
        im = im.filter(ImageFilter.GaussianBlur(1.0))
    # water: reflection band under the moon
    water = vertical_gradient((13, 16, 22), (10, 12, 17))
    wa = np.asarray(im).astype(np.float32)
    mask = np.zeros((H, W), np.float32)
    mask[int(H * 0.66):, :] = 1.0
    ripple = fbm(W, H, cell=26, octaves=3, seed=631)
    moon_x = int(W * 0.24)
    ripple_band = np.clip(1.0 - np.abs(np.arange(W)[None, :] - moon_x) / 260.0, 0, 1)
    light_on_water = (ripple * ripple_band) ** 1.6 * mask
    wa = wa * (1 - mask[:, :, None]) + water * mask[:, :, None]
    wa += np.stack([26 * light_on_water, 30 * light_on_water, 40 * light_on_water], axis=2)
    im = to_img(wa).filter(ImageFilter.GaussianBlur(0.8))
    return vignette(add_grain(im, 1.6, 641), 0.22)


def bg_tundra():
    """Pale tundra mist — the second light-scheme nature piece."""
    base = vertical_gradient((225, 230, 236), (238, 240, 239))
    mist = fbm(W, H, cell=280, octaves=4, seed=701)
    a = base + np.stack([8 * (mist - 0.5), 8 * (mist - 0.5), 10 * (mist - 0.5)], axis=2)
    im = to_img(a)
    d = ImageDraw.Draw(im, "RGBA")
    xs = np.arange(W)
    # soft rolling ground
    for base_y, amp, seed, tone in [
        (H * 0.68, 40, 709, (208, 214, 222)),
        (H * 0.80, 52, 719, (198, 205, 214)),
        (H * 0.92, 46, 727, (188, 196, 207)),
    ]:
        n = fbm(W, 8, cell=150, octaves=3, seed=seed)[0]
        ys = base_y + amp * (n - 0.5)
        pts = [(0, H)] + list(zip(xs.tolist(), ys.tolist())) + [(W, H)]
        d.polygon(pts, fill=tone + (255,))
        im = im.filter(ImageFilter.GaussianBlur(6))
    # a few sparse grass strokes
    g = np.random.default_rng(733)
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    dl = ImageDraw.Draw(layer)
    for _ in range(90):
        x = g.random() * W
        y = H * (0.66 + g.random() * 0.30)
        dl.line([(x, y), (x + g.random() * 8 - 4, y - 14 - 18 * g.random())],
                fill=(120, 132, 148, 60), width=2)
    layer = layer.filter(ImageFilter.GaussianBlur(1.2))
    im = Image.alpha_composite(im.convert("RGBA"), layer).convert("RGB")
    return add_grain(im, 1.0, 739)


def bg_pine():
    """Pine hollow: layered forest silhouettes in blue-hour fog."""
    base = vertical_gradient((20, 26, 33), (34, 40, 48))
    fog = fbm(W, H, cell=240, octaves=4, seed=809)
    a = base + np.stack([14 * fog, 16 * fog, 18 * fog], axis=2)
    im = to_img(a).filter(ImageFilter.GaussianBlur(2))
    d = ImageDraw.Draw(im)
    g = np.random.default_rng(811)
    xs = np.arange(W)
    # four silhouette bands, far (lightest, foggiest) to near (darkest)
    for band, (base_y, scale, tone, alpha) in enumerate([
        (H * 0.40, 0.55, (52, 60, 68), 200),
        (H * 0.55, 0.8, (38, 45, 52), 225),
        (H * 0.72, 1.1, (26, 31, 37), 245),
        (H * 0.9, 1.5, (16, 19, 24), 255),
    ]):
        layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        dl = ImageDraw.Draw(layer)
        x = -30.0
        rg = np.random.default_rng(821 + band)
        while x < W + 30:
            wdt = 26 + rg.random() * 34
            hgt = (90 + rg.random() * 130) * scale
            y0 = base_y + 26 * (rg.random() - 0.5)
            # simple pine: triangle stack
            tip = (x + wdt / 2, y0 - hgt)
            dl.polygon([(tip[0], tip[1]), (tip[0] - wdt * 0.62, y0),
                        (tip[0] + wdt * 0.62, y0)], fill=tone + (alpha,))
            dl.polygon([(tip[0], tip[1] + hgt * 0.34), (tip[0] - wdt * 0.5, y0 + hgt * 0.12),
                        (tip[0] + wdt * 0.5, y0 + hgt * 0.12)], fill=tone + (alpha,))
            dl.rectangle([tip[0] - 3, y0, tip[0] + 3, y0 + 16 * scale], fill=tone + (alpha,))
            x += wdt * (0.42 + rg.random() * 0.4)
        layer = layer.filter(ImageFilter.GaussianBlur(1.0 if band < 2 else 0.4))
        im = Image.alpha_composite(im.convert("RGBA"), layer).convert("RGB")
    return vignette(add_grain(im, 1.7, 829), 0.20)


def bg_orbital():
    """Orbital: thin concentric arcs + nodes on deep graphite."""
    base = np.zeros((H, W, 3), np.float32)
    base[:, :] = (20, 22, 27)
    im = to_img(base)
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    cx, cy = W * 0.72, H * 0.38
    g = np.random.default_rng(907)
    for i in range(9):
        r = 70 + i * 78 + g.random() * 16
        a = int(38 - i * 3)
        # arc, not full circle (more technical, less target-like)
        start = -110 + g.random() * 60 + i * 8
        end = start + 200 + g.random() * 90
        d.arc([cx - r, cy - r, cx + r, cy + r], start, end,
              fill=(120, 128, 146, max(10, a)), width=2)
    # one violet arc + node accents
    d.arc([cx - 305, cy - 305, cx + 305, cy + 305], 40, 150,
          fill=(139, 92, 246, 60), width=3)
    for _ in range(7):
        r = 90 + g.random() * 330
        ang = np.deg2rad(g.random() * 360)
        x, y = cx + r * np.cos(ang), cy + r * np.sin(ang)
        d.ellipse([x - 3, y - 3, x + 3, y + 3], fill=(150, 158, 176, 140))
    layer = layer.filter(ImageFilter.GaussianBlur(0.5))
    im = Image.alpha_composite(im.convert("RGBA"), layer).convert("RGB")
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (cx, cy), 240, (50, 42, 84), 52)
    glow = glow.filter(ImageFilter.GaussianBlur(130))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    return vignette(add_grain(im, 1.1, 911), 0.17)


def bg_facets():
    """Low-poly shard field: dark triangles with quiet edge light."""
    base = np.zeros((H, W, 3), np.float32)
    base[:, :] = (26, 28, 34)
    im = to_img(base)
    d = ImageDraw.Draw(im, "RGBA")
    g = np.random.default_rng(1013)
    # jittered grid triangulation
    cols, rows = 9, 6
    pts = []
    for r in range(rows + 1):
        row = []
        for c in range(cols + 1):
            x = c * W / cols + (g.random() - 0.5) * W / cols * 0.7
            y = r * H / rows + (g.random() - 0.5) * H / rows * 0.7
            row.append((x, y))
        pts.append(row)
    for r in range(rows):
        for c in range(cols):
            quad = [pts[r][c], pts[r][c + 1], pts[r + 1][c + 1], pts[r + 1][c]]
            for tri in [(quad[0], quad[1], quad[2]), (quad[0], quad[2], quad[3])]:
                # distance from the light pole (upper right)
                centroid = tuple(sum(p[i] for p in tri) / 3 for i in (0, 1))
                dist = ((centroid[0] - W * 0.8) ** 2 + (centroid[1] - H * 0.2) ** 2) ** 0.5
                lit = max(0.0, 1.0 - dist / (W * 0.75))
                v = 14 + 34 * lit ** 1.7 + g.random() * 7
                tint = 1.0 + 0.16 * lit  # slightly violet near the light
                d.polygon(tri, fill=(int(v), int(v), int(min(255, v * tint + 6)), 255))
    im = im.filter(ImageFilter.GaussianBlur(1.2))
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.8, H * 0.2), 280, (110, 88, 190), 46)
    glow = glow.filter(ImageFilter.GaussianBlur(120))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    return vignette(add_grain(im, 1.2, 1019), 0.18)


def bg_evening():
    """Evening fade: graphite into deep indigo, pure soft gradient."""
    base = vertical_gradient((28, 30, 40), (14, 16, 26))
    # gentle horizontal drift so it is not perfectly linear
    drift = (fbm(W, H, cell=340, octaves=3, seed=1103) - 0.5) * 8.0
    a = base + drift[:, :, None]
    # a whisper of violet deep in the bottom
    y = np.linspace(0, 1, H)[:, None, None]
    violet = np.clip(y - 0.55, 0, 1) ** 2.4
    a += np.concatenate([6 * violet, 2 * violet, 14 * violet], axis=2)
    im = to_img(a)
    return add_grain(im, 2.0, 1109)


def bg_morning():
    """Morning light: warm airy gradient — the light-scheme gradient piece."""
    base = vertical_gradient((250, 246, 238), (236, 239, 246))
    drift = (fbm(W, H, cell=380, octaves=3, seed=1201) - 0.5) * 5.0
    a = base + drift[:, :, None]
    y = np.linspace(0, 1, H)[:, None, None]
    warmth = np.clip(0.5 - y, 0, 1) ** 2.0  # warmer near the top
    a += np.concatenate([14 * warmth, 8 * warmth, 2 * warmth], axis=2)
    im = to_img(a)
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.20, H * 0.10), 300, (255, 250, 240), 70)
    glow = glow.filter(ImageFilter.GaussianBlur(150))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    return add_grain(im, 0.9, 1207)


def bg_violet_tide():
    """Violet tide: slow dark waves with a restrained purple crest."""
    base = vertical_gradient((19, 17, 26), (28, 24, 38))
    im = to_img(base)
    xs = np.arange(W)
    d = ImageDraw.Draw(im, "RGBA")
    for i, (base_y, amp, seed, tone, alpha) in enumerate([
        (H * 0.34, 34, 1301, (40, 32, 62), 160),
        (H * 0.50, 44, 1303, (46, 36, 70), 185),
        (H * 0.68, 52, 1307, (52, 40, 80), 210),
        (H * 0.86, 60, 1311, (58, 44, 88), 235),
    ]):
        n = fbm(W, 8, cell=150, octaves=3, seed=seed)[0]
        ys = base_y + amp * (n - 0.5)
        pts = [(0, H)] + list(zip(xs.tolist(), ys.tolist())) + [(W, H)]
        d.polygon(pts, fill=tone + (alpha,))
        # crest highlight
        d.line(list(zip(xs.tolist(), ys.tolist())),
               fill=(139, 92, 246, 22 + 8 * i), width=3)
        im = im.filter(ImageFilter.GaussianBlur(2.2))
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.5, H * 0.1), 340, (90, 62, 150), 40)
    glow = glow.filter(ImageFilter.GaussianBlur(150))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    return vignette(add_grain(im, 1.5, 1321), 0.18)


def bg_amethyst():
    """Amethyst depth: layered purple mineral mist, deep and quiet."""
    cloud1 = fbm(W, H, cell=230, octaves=5, seed=1409)
    cloud2 = fbm(W, H, cell=120, octaves=5, seed=1421)
    base = vertical_gradient((22, 16, 32), (34, 24, 50))
    r = base[:, :, 0] + 26 * np.clip(cloud1 - 0.38, 0, 1) ** 1.2
    g = base[:, :, 1] + 14 * np.clip(cloud1 - 0.38, 0, 1) ** 1.2
    b = base[:, :, 2] + 40 * np.clip(cloud2 - 0.42, 0, 1) ** 1.1
    # a few internal crystalline facets, very soft
    im = to_img(np.stack([r, g, b], axis=2)).filter(ImageFilter.GaussianBlur(3))
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    gg = np.random.default_rng(1431)
    for _ in range(14):
        cx, cy = gg.random() * W, gg.random() * H
        size = 60 + gg.random() * 180
        ang = gg.random() * np.pi
        pts = []
        for k in range(6):
            rr = size * (0.5 + gg.random() * 0.5)
            a2 = ang + k * np.pi / 3
            pts.append((cx + rr * np.cos(a2), cy + rr * np.sin(a2)))
        d.polygon(pts, fill=(139, 92, 246, 14))
    layer = layer.filter(ImageFilter.GaussianBlur(28))
    im = Image.alpha_composite(im.convert("RGBA"), layer).convert("RGB")
    return vignette(add_grain(im, 1.6, 1439), 0.20)


def bg_lilac():
    """Lilac haze: light, soft lavender gradient — the light purple piece."""
    base = vertical_gradient((243, 240, 248), (228, 224, 240))
    drift = (fbm(W, H, cell=320, octaves=3, seed=1501) - 0.5) * 6.0
    a = base + drift[:, :, None]
    y = np.linspace(0, 1, H)[:, None, None]
    lilac = np.clip(y - 0.35, 0, 1) ** 1.8
    a += np.concatenate([10 * lilac, 6 * lilac, 16 * lilac], axis=2)
    im = to_img(a)
    glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    draw_glow(glow, (W * 0.78, H * 0.82), 300, (216, 200, 246), 66)
    glow = glow.filter(ImageFilter.GaussianBlur(140))
    im = Image.alpha_composite(im.convert("RGBA"), glow).convert("RGB")
    return add_grain(im, 0.9, 1507)


# ------------------------------------------------------------------ run --
manifest = []
for name, fn, q in [
    ("nor-aurora", bg_aurora, 84),
    ("nor-nebula", bg_nebula, 82),
    ("nor-ridge", bg_ridge, 86),
    ("nor-zenith", bg_zenith, 90),
    ("nor-mesh", bg_mesh, 88),
    ("nor-slate", bg_slate, 84),
    ("nor-dune", bg_dune, 86),
    ("nor-graphite", bg_graphite, 88),
    # ---- expansion: more dark & minimalist ----
    ("nor-obsidian", bg_obsidian, 86),
    ("nor-carbon", bg_carbon, 84),
    # ---- expansion: nature & landscape ----
    ("nor-fjord", bg_fjord, 84),
    ("nor-tundra", bg_tundra, 90),
    ("nor-pine", bg_pine, 84),
    # ---- expansion: abstract & geometric ----
    ("nor-orbital", bg_orbital, 86),
    ("nor-facets", bg_facets, 84),
    # ---- expansion: soft gradients ----
    ("nor-evening", bg_evening, 88),
    ("nor-morning", bg_morning, 90),
    # ---- expansion: subtle purple-themed ----
    ("nor-violet-tide", bg_violet_tide, 84),
    ("nor-amethyst", bg_amethyst, 84),
    ("nor-lilac", bg_lilac, 90),
]:
    lum = save(fn(), name, quality=q)
    manifest.append((name, lum < 110.0, round(lum, 1)))

print("\nmanifest:", manifest)
