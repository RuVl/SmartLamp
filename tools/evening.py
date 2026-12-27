# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "pillow"]
# ///
"""An evening with an effect: what it looks like on the lamp, over minutes.

preview.py shows the bare matrix for six seconds, which is how one catches a
bug. This shows the frosted shade - the light model measured on the real lamp
(docs/sim-calibration.md, the LAMP block of src/sim/index.html) - for three
minutes, which is how one finds out whether an effect can stay on. The rules
it helps to judge by are in docs/effect-design.md.

  uv run tools/evening.py "Огонь"
  uv run tools/evening.py "Огонь" --set speed=20 --time 21:30 --seconds 300
  uv run tools/evening.py --rank                  # every effect, a table
  uv run tools/evening.py --rank "Огонь" "Жизнь"

The sheet, top to bottom: the evening (24 views from the front, evenly over
the run), a moment (12 views half a second apart, from the middle), and the
whole lamp unrolled (6 moments; the seam x = 15|0 is at both edges).

The numbers are taken on the shade, not on the LEDs, in L* (0 black, 100 the
lamp all white at the same brightness setting):

  glow     mean L*: how much light the lamp gives
  dark     share of the shade that looks unlit (L* < 8)
  pace     mean |change| of L* per second: how busy the picture is
  jolt     the largest mean |change| in 1/20 s: a flash, a cut, a redraw
  flicker  places a second (of 256) that go up and straight back down, or the
           reverse, by 3 L* within 1/10 s: trembling
  novelty  mean distance (CIE Lab) between the picture now and a minute later
  loop     how close the picture ever comes back to an earlier one, against
           that distance: 0 is an exact loop, 1 never returns
"""

import argparse
import json
import math
import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import preview  # noqa: E402

PAGE = os.path.join(preview.ROOT, "src", "sim", "index.html")
VIEW_W, VIEW_H = 50, 100      # pixels of one front view of the shade (100 x 203 mm)
FLAT_W = 150                  # the shade unrolled
STEP = 3                      # metrics look at every third frame, 20 a second


def lamp_model():
    text = open(PAGE, encoding="utf-8").read()
    return json.loads(re.search(r"/\*camcal:model\*/(\{.*?\})", text, re.S).group(1))


def led_to_srgb():
    """The strip's crystals on a monitor, as src/sim/index.html has it."""
    prim, mcd = [[0.69, 0.31], [0.17, 0.72], [0.14, 0.06]], [550, 1400, 250]
    cols = np.array([[x / y, 1, (1 - x - y) / y] for x, y in prim]).T * (np.array(mcd) / sum(mcd))
    m = np.array([[3.2406, -1.5372, -0.4986], [-0.9689, 1.8758, 0.0415], [0.0557, -0.2040, 1.0570]]) @ cols
    return m / (m @ np.ones(3)).max()


def kernel(model, phi, z, view=None):
    """Light at each (phi, z) of the shade from each LED: points x 256, LED
    order as the renderer writes it (top row first). view: the horizontal
    direction the eye looks from, None for straight on everywhere."""
    halo, core, shade = (np.array(model[k]) for k in ("halo", "core", "shade"))
    x = np.tile(np.arange(16), 16)
    row = np.repeat(np.arange(15, -1, -1), 16)
    ang = (x + 0.5 - 8) * math.tau / 16
    h = model["row0"] + 10 * row
    dphi = (phi[:, None] - ang + math.pi) % math.tau - math.pi
    dz = z[:, None] - h
    rho = np.hypot(dphi * model["shadeRadius"] / model["haloStretch"], dz)
    out = np.interp(rho, np.arange(len(halo)), halo, right=0) * np.interp(z, np.arange(len(shade)) * 2.0, shade)[:, None]
    # The LED itself through the plastic, along the line of sight.
    look = phi if view is None else np.full_like(phi, view)
    side = model["shadeRadius"] * np.sin(phi - look)[:, None] - model["ledRadius"] * np.sin(ang - look[:, None])
    facing = np.cos(ang - look[:, None])
    r = np.hypot(side, dz)
    seen = np.interp(r, np.arange(len(core)) * 0.25, core, right=0) * np.clip(facing, 0, 1) ** model["coreFalloff"]
    return (out + seen).astype(np.float32)


class Shade:
    def __init__(self):
        m = lamp_model()
        self.srgb = led_to_srgb().astype(np.float32)
        zs = (np.arange(VIEW_H)[::-1] + 0.5) / VIEW_H * m["shadeHeight"]
        s = (np.arange(VIEW_W) + 0.5) / VIEW_W * 2 - 1
        p, z = np.meshgrid(np.arcsin(s), zs)
        self.front = kernel(m, p.ravel(), z.ravel(), 0.0)
        p, z = np.meshgrid(((np.arange(FLAT_W) + 0.5) / FLAT_W - 0.5) * math.tau, zs)
        self.flat = kernel(m, p.ravel(), z.ravel())
        # Metrics: one point in front of every LED.
        p, z = np.meshgrid((np.arange(16) + 0.5 - 8) * math.tau / 16, m["row0"] + 10 * np.arange(15, -1, -1))
        self.points = kernel(m, p.ravel(), z.ravel())
        self.white = float(np.median(self.points.sum(1)))

    def light(self, k, frames):
        """Linear light on the shade, 1 = a full-white lamp: frames x points x RGB of the strip."""
        return np.einsum("pl,flc->fpc", k, frames, optimize=True) / self.white

    def picture(self, k, frame, width, exposure):
        c = np.clip(self.light(k, frame[None])[0] @ self.srgb.T, 0, None) * exposure
        c = np.where(c < 0.6, c, 0.6 + 0.4 * (1 - np.exp(-(c - 0.6) / 0.4)))  # soft knee, as the page
        c = np.where(c <= 0.0031308, 12.92 * c, 1.055 * np.maximum(c, 1e-6) ** (1 / 2.4) - 0.055)
        return Image.fromarray((np.clip(c, 0, 1) * 255).astype(np.uint8).reshape(-1, width, 3))


def lab(light, srgb):
    rgb = np.clip(light @ srgb.T, 0, None)
    to_xyz = np.array([[0.4124, 0.3576, 0.1805], [0.2126, 0.7152, 0.0722], [0.0193, 0.1192, 0.9505]], np.float32)
    t = rgb @ to_xyz.T / (to_xyz @ (srgb @ np.ones(3, np.float32)))
    f = np.where(t > 0.008856, np.cbrt(t), 7.787 * t + 16 / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def metrics(shade, frames, fps):
    look = lab(shade.light(shade.points, frames[::STEP]), shade.srgb).astype(np.float32)
    rate = fps / STEP
    lum = look[..., 0]
    d = np.diff(lum, axis=0)
    a, b = d[:-1], d[1:]
    trembling = (a * b < 0) & (np.abs(a) >= 3) & (np.abs(b) >= 3)
    slow = look[::int(rate)].reshape(len(look[::int(rate)]), -1, 3)  # one a second
    n = len(slow)
    # Row by row: all pairs at once take gigabytes on a ten-minute run.
    dist = np.stack([np.sqrt(((slow - s) ** 2).sum(-1)).mean(-1) for s in slow])
    lag = min(60, n // 2)
    novelty = float(np.mean([dist[i, i + lag] for i in range(n - lag)]))
    back = [dist[i, : i - 20].min() for i in range(21, n)]
    return {
        "glow": round(float(lum.mean()), 1),
        "dark": round(float((lum < 8).mean()), 2),
        "pace": round(float(np.abs(d).mean() * rate), 2),
        "jolt": round(float(np.abs(d).mean(1).max()), 2),
        "flicker": round(float(trembling.sum() / (len(d) / rate)), 2),
        "novelty": round(novelty, 1),
        "loop": round(float(np.median(back)) / novelty, 2) if back and novelty > 0.5 else "-",
    }


def text(m):
    return "  ".join(f"{k} {v}" for k, v in m.items())


def run_effect(args, effect, sets, seconds):
    values = {**preview.defaults_of(effect), **preview.parse_sets(effect, sets)}
    with tempfile.TemporaryDirectory() as tmp:
        run = preview.render(args, effect["name"], values, tmp, "evening")
    raw = np.frombuffer(run.raw, np.uint8).reshape(run.frames, 256, 3)
    return run, raw.astype(np.float32) / 255


def sheet(args, shade, effect, frames, fps, m):
    gap, head = 6, 44
    n = len(frames)
    evening = [int((i + 0.5) * n / 24) for i in range(24)]
    mid = n // 2
    moment = [min(n - 1, mid + int(i * fps / 2)) for i in range(12)]
    flat = [int((i + 0.5) * n / 6) for i in range(6)]
    width = 12 * (VIEW_W * 2 + gap) + gap
    vh = VIEW_H * 2
    img = Image.new("RGB", (width, head + 3 * (vh + 18) + VIEW_H + 40), (10, 10, 12))
    draw = ImageDraw.Draw(img)
    changed = " ".join(args.set or [])
    draw.text((gap, 6), f"{effect['name']}  {changed}  {args.seconds:g} s", fill=(220, 220, 220), font=preview.font(14))
    draw.text((gap, 25), text(m), fill=(150, 150, 160), font=preview.font(13))
    y = head
    for k, i in enumerate(evening + moment):
        if k and k % 12 == 0:
            y += vh + 18
        x = gap + (k % 12) * (VIEW_W * 2 + gap)
        v = shade.picture(shade.front, frames[i], VIEW_W, args.exposure)
        img.paste(v.resize((VIEW_W * 2, vh), Image.BICUBIC), (x, y))
        label = f"{i / fps:.0f} s" if k < 24 else f"+{(k - 24) / 2:g} s"
        draw.text((x, y + vh + 1), label, fill=(120, 120, 130), font=preview.font(11))
    y += vh + 22
    fw = (width - gap) // 6 - gap
    for k, i in enumerate(flat):
        v = shade.picture(shade.flat, frames[i], FLAT_W, args.exposure)
        img.paste(v.resize((fw, VIEW_H), Image.BICUBIC), (gap + k * (fw + gap), y))
    return img


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("effects", nargs="*")
    ap.add_argument("--rank", action="store_true", help="a table of metrics instead of a sheet; no names = every effect")
    ap.add_argument("--set", action="append", help="key=value, as preview.py")
    ap.add_argument("--seconds", type=float, default=180)
    ap.add_argument("--warmup", type=float, default=5)
    ap.add_argument("--exposure", type=float, default=2.5, help="of the pictures only")
    ap.add_argument("--time", default="21:30", help="the lamp's clock at the start, default 21:30; 'none' for no clock")
    ap.add_argument("--text")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--out", default=os.path.join(preview.ROOT, "out", "evening"))
    args = ap.parse_args()
    args.fps, args.jitter, args.brightness = 60, False, None
    if args.time == "none":
        args.time = None
    preview.ensure_binary()
    catalogue = preview.list_effects()
    shade = Shade()
    os.makedirs(args.out, exist_ok=True)
    names = args.effects or ([e["name"] for e in catalogue] if args.rank else ap.error("name an effect"))

    def one(name):
        effect = preview.find_effect(catalogue, name)
        _, frames = run_effect(args, effect, args.set, args.seconds)
        m = metrics(shade, frames, args.fps)
        if args.rank:
            return name, m, None
        tag = "__".join([preview.slug(name)] + [preview.slug(s) for s in args.set or []])
        path = os.path.join(args.out, tag + ".png")
        sheet(args, shade, effect, frames, args.fps, m).save(path)
        return name, m, path

    with ThreadPoolExecutor(4) as pool:
        rows = list(pool.map(one, names))
    if args.rank:
        rows.sort(key=lambda r: r[1]["pace"])
        keys = list(rows[0][1])
        print(f"{'':22}" + "".join(f"{k:>9}" for k in keys))
        for name, m, _ in rows:
            print(f"{name:22}" + "".join(f"{m[k]:>9}" for k in keys))
    else:
        for name, m, path in rows:
            print(f"{name}: {text(m)}\nwrote {os.path.relpath(path)}")


if __name__ == "__main__":
    main()
