#!/usr/bin/env python3
"""Offline effect preview: PNG contact sheets, parameter sweeps and motion
metrics for any registered effect, without the lamp or a browser.

Drives the [env:preview] renderer (src/preview/main.cpp), which runs an effect
for simulated time and dumps raw frames; this script draws them as a lamp
would look and measures them. See docs/writing-effects.md, "Предпросмотр".

  python3 tools/preview.py list
  python3 tools/preview.py sheet "Огонь" --set speed=100 --out out/preview
  python3 tools/preview.py sweep "Огонь" speed --out out/preview
  python3 tools/preview.py sweep "Огонь" --out out/preview      # every param
  python3 tools/preview.py all --out out/preview
  python3 tools/preview.py perf "Огонь"                         # render() cost
  python3 tools/preview.py perf --all                           # every effect, ranked

Values of the composite kinds go as MQTT takes them; a button is pressed at a
moment of simulated time (repeat --set for more presses); text and clock are
the lamp's, not a param's:

  --set color=#ff8000   --set glow=20..80   --set wind=30,-50
  --set splash=press@1.5 --set splash=press@3
  --text "Привет"   --time 12:34:56   --time "2026-12-31 23:59:50"

Without --time the clock is not valid, as on a lamp before its first NTP sync.

How to read the metrics. They are computed on the frames as rendered (raw
effect colours, or after PostFX with --brightness), before the display
transform, frame to frame at --fps. Keep --fps at 60 when comparing numbers:
motion, still, jumps and strobe depend on it. Values in brackets are what the
effects show - "stock" is the first firmware, before the ranges were tuned.

  bright   mean pixel brightness, max(R,G,B)/255, over all pixels and frames.
           [sparse sprites 0.01-0.05, fills 0.6-0.8, full white 1.0]
  lit      mean share of pixels that are visibly on (max channel >= 8).
  motion   mean |change| of every colour channel between consecutive frames,
           in % of full scale. [calm 0.1-1.5, busy 1.5-6; Fire 0.5 at default
           and 1.8 at speed 100; stock Fire at speed 100 was 9.6 and stock
           Noise 21 - the picture was mostly noise]
  still    share of consecutive frame pairs that are identical; (1 - still)
           * fps is how many times a second the picture changes. A slow
           sprite is often still (it can only move a whole LED); a full-frame
           simulation that is still >= 0.3 while each change repaints >= 5 %
           moves in visible steps and is marked "steps" (Fire at speed 1:
           still 0.82, 11 steps a second).
  jumps    share of pixel transitions where a bright pixel (>= 64) halves or
           doubles in one frame: sprites, sparkles, hard cuts. Not bad by
           itself - falling snow is 0.034 - it says how "digital" motion is.
  strobe   the "machine gun" indicator: share of places where brightness,
           averaged over a 3x3 patch, goes up and straight back down (or the
           reverse) by >= 16 levels on consecutive frames. A dot moving up to
           2 LEDs a frame does not count, a patch blinking in place does.
           [smooth 0, sprites < 0.01, Fire 0 at default and 0.0003 at speed
           100; stock Fire was 0.011 and 0.075, stock Noise 0.14 and 0.46 -
           the machine gun]. Above ~0.03 look
           at the consecutive frames on the sheet; it is marked in colour.
  hues     how many of 12 hue sectors (30 deg each) hold >= 3 % of the lit,
           saturated pixels: 1-2 is a monochrome palette, 10-12 a rainbow.
  sat      mean saturation of lit pixels: 0 is white/grey, 1 is pure colour.
  seam     the lamp is a cylinder: column 15 touches column 0. The colour
           step across that joint divided by the mean step between
           neighbouring columns: ~1 (or below) is seamless. "step" is the
           joint's mean |dR|+|dG|+|dB|. Marked "seam" at >= 1.8 with a step
           of >= 24. It sees a picture cut at the joint, not a sprite that
           bounces off it - look with --roll 8, which turns the lamp so the
           joint is in the middle of every picture.

How to read perf. Host time per render() is measured (best of several blocks,
warm cache, defaults and each single param change); the lamp's time is that
times a factor from micro-benchmarks whose LX106 cycle counts are estimated
from the code (src/preview/Calibrate.cpp). The ranking is solid; the device
milliseconds are +-2x. The host divides and does float in hardware, the
LX106 in ROM routines, so effects flagged float/div cost more than estimated.
An effect should stay under ~2.5 ms of the 16.7 ms frame. Once the lamp shows
its own figure for one effect (panel: Система -> Состояние), --device
"Огонь=1.4" replaces the estimated factor with that measurement.

The image is upright: the top row of the picture is the top of the lamp, so a
flame must rise and snow must fall in the sheets. Colours go through an sRGB
encode by default (--display srgb) because the strip is linear and a monitor
is not; dim tails look on screen roughly as they do on the lamp.
"""

import argparse
import colorsys
import fcntl
import json
import math
import operator
import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

from PIL import Image, ImageChops, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BINARY = os.path.join(ROOT, ".pio", "build", "preview", "program")
SOURCES = [os.path.join(ROOT, d) for d in ("src/core", "src/effects", "src/preview", "store/community")]

BG = (12, 12, 16)
TEXT = (220, 220, 220)
DIM = (140, 140, 150)
WARN = (255, 120, 90)
LIT = 8  # max channel at which a LED counts as visibly on


# ------------------------------------------------------------------ build ----
def ensure_binary():
    """Rebuild the renderer when any effect, core or preview source is newer.
    Under a lock: several agents may call the script at once in one checkout."""
    def stale():
        newest = os.path.getmtime(os.path.join(ROOT, "platformio.ini"))
        for d in SOURCES:
            for base, _, files in os.walk(d):
                for f in files:
                    newest = max(newest, os.path.getmtime(os.path.join(base, f)))
        return not os.path.exists(BINARY) or os.path.getmtime(BINARY) < newest

    if not stale():
        return
    os.makedirs(os.path.join(ROOT, ".pio"), exist_ok=True)
    with open(os.path.join(ROOT, ".pio", "preview.lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not stale():  # someone else built it while we waited
            return
        print("preview: building [env:preview] ...", file=sys.stderr)
        r = subprocess.run(["pio", "run", "-e", "preview", "-s"], cwd=ROOT,
                           capture_output=True, text=True)
        if r.returncode != 0 or not os.path.exists(BINARY):
            sys.stderr.write(r.stdout + r.stderr)
            sys.exit("preview: build failed")
        # pio may decide nothing needed relinking (a comment-only edit); the
        # binary is current either way, so stop asking.
        os.utime(BINARY)


def list_effects():
    out = subprocess.run([BINARY, "--list"], capture_output=True, text=True, check=True).stdout
    return [json.loads(line) for line in out.splitlines() if line.strip()]


def find_effect(effects, name):
    for e in effects:
        if e["name"] == name:
            return e
    sys.exit(f"preview: no effect \"{name}\"; known: " + ", ".join(e["name"] for e in effects))


def options_of(p):
    return p.get("options", "").split(";") if p["kind"] == "select" else []


# Kinds whose value the renderer takes as text and checks itself
# (core::Param::parse): "#ff8000", "20..80", "30,-50".
TEXT_KINDS = ("color", "range", "joystick")


def parse_value(p, text):
    """A number, or for a Select the option's label; the packed kinds as text;
    a Button as a list of press times ("press@1.5")."""
    if p["kind"] in TEXT_KINDS:
        return text
    if p["kind"] == "button":
        if not text.startswith("press@"):
            sys.exit(f"preview: {p['key']} is a button: --set {p['key']}=press@SECONDS (repeatable)")
        return [text]
    if p["kind"] == "text":
        sys.exit(f"preview: {p['key']} shows the lamp's text; use --text \"...\"")
    try:
        return int(float(text))
    except ValueError:
        opts = options_of(p)
        if text in opts:
            return opts.index(text)
        sys.exit(f"preview: bad value \"{text}\" for {p['key']}" +
                 (f"; options: {', '.join(opts)}" if opts else ""))


def parse_sets(effect, sets):
    params = {p["key"]: p for p in effect["params"]}
    result = {}
    for kv in sets or []:
        key, sep, value = kv.partition("=")
        if not sep or key not in params:
            sys.exit(f"preview: bad --set \"{kv}\"; {effect['name']} has: {', '.join(params) or 'no params'}")
        v = parse_value(params[key], value)
        if isinstance(v, list):  # presses add up
            v = result.get(key, []) + v
        result[key] = v
    return result


class Run:
    """One rendered run: raw frames plus the renderer's description of them."""

    def __init__(self, raw, meta):
        self.raw = raw
        self.meta = meta
        self.w, self.h = meta["width"], meta["height"]
        self.frames = meta["frames"]
        self.fps = meta["fps"]
        self.size = self.w * self.h * 3

    def frame(self, i):
        return self.raw[i * self.size:(i + 1) * self.size]

    def time_of(self, i):
        return self.meta["warmup"] + (i + 1) / self.fps


def render(args, name, values, tmp, tag):
    path = os.path.join(tmp, f"{tag}.rgb")
    cmd = [BINARY, "--effect", name, "--out", path, "--seconds", str(args.seconds),
           "--warmup", str(args.warmup), "--fps", str(args.fps), "--seed", str(args.seed)]
    for k, v in values.items():
        for one in (v if isinstance(v, list) else [v]):  # a Button: one --set per press
            cmd += ["--set", f"{k}={one}"]
    if args.text is not None:
        cmd += ["--text", args.text]
    if args.time is not None:
        cmd += ["--time", args.time]
    if args.jitter:
        cmd.append("--jitter")
    if args.brightness is not None:
        cmd += ["--brightness", str(args.brightness)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stderr.strip())
    with open(path, "rb") as f:
        raw = f.read()
    with open(path + ".json") as f:
        meta = json.load(f)
    return Run(raw, meta)


# ---------------------------------------------------------------- metrics ----
def metrics(run):
    n = run.w * run.h
    vals = []  # per frame: brightness (max channel) of every pixel
    for i in range(run.frames):
        f = run.frame(i)
        vals.append(list(map(max, f[0::3], f[1::3], f[2::3])))

    total = run.frames * n
    bright = sum(map(sum, vals)) / (total * 255)
    lit = sum(sum(1 for x in v if x >= LIT) for v in vals) / total

    motion_sum = 0
    still = 0
    jumps = 0
    for i in range(1, run.frames):
        a, b = run.frame(i - 1), run.frame(i)
        d = sum(map(abs, map(operator.sub, b, a)))
        motion_sum += d
        still += d == 0
        jumps += sum(1 for p, q in zip(vals[i - 1], vals[i])
                     if (q if q > p else p) >= 64 and 2 * (q if q < p else p) <= (q if q > p else p))
    pairs = max(1, run.frames - 1)

    # Brightness averaged over each 3x3 neighbourhood: a sprite moving up to 2
    # LEDs a frame stays inside a window for 2+ frames and makes no reversal
    # there, a patch blinking in place does. Per-pixel reversals could not tell
    # a falling snowflake from a strobe.
    near = [[yy * run.w + xx
             for yy in range(max(0, y - 1), min(run.h, y + 2))
             for xx in range(max(0, x - 1), min(run.w, x + 2))]
            for y in range(run.h) for x in range(run.w)]
    blurred = [[sum(v[k] for k in ks) / len(ks) for ks in near] for v in vals]
    strobe = 0
    for i in range(2, run.frames):
        strobe += sum(1 for a, b, c in zip(blurred[i - 2], blurred[i - 1], blurred[i])
                      if (b - a) * (c - b) < 0 and abs(b - a) >= 16 and abs(c - b) >= 16)
    triples = max(1, run.frames - 2)

    # Seam: the lamp is a cylinder, its last column touches column 0. The
    # colour step across that joint against the mean step between
    # neighbouring columns inside the picture: ~1 is seamless, a picture
    # drawn for a flat square shows a step there.
    edge = inner = 0
    w3 = run.w * 3
    for i in range(0, run.frames, 3):
        f = run.frame(i)
        for row in range(0, run.size, w3):
            a, b = row + w3 - 3, row
            edge += abs(f[a] - f[b]) + abs(f[a + 1] - f[b + 1]) + abs(f[a + 2] - f[b + 2])
            inner += sum(map(abs, map(operator.sub, f[row:row + w3 - 3], f[row + 3:row + w3])))
    seam_rows = max(1, len(range(0, run.frames, 3)) * run.h)
    seam = edge * (run.w - 1) / inner if inner else (0.0 if edge == 0 else 99.0)

    # Colour statistics on every third frame: the palette does not change
    # faster than that, and colorsys is the slow part of this script.
    bins = [0] * 12
    sats = 0.0
    lit_samples = 0
    for i in range(0, run.frames, 3):
        f = run.frame(i)
        for j in range(0, run.size, 3):
            r, g, b = f[j], f[j + 1], f[j + 2]
            if max(r, g, b) < LIT:
                continue
            h, s, _ = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
            lit_samples += 1
            sats += s
            if s >= 0.25:
                bins[int(h * 12) % 12] += 1
    saturated = sum(bins)
    hues = sum(1 for c in bins if saturated and c >= 0.03 * saturated)

    return {
        "bright": round(bright, 3),
        "lit": round(lit, 3),
        "motion": round(100 * motion_sum / (pairs * run.size * 255), 2),
        "still": round(still / pairs, 3),
        "jumps": round(jumps / (pairs * n), 4),
        "strobe": round(strobe / (triples * n), 4),
        "hues": hues,
        "sat": round(sats / lit_samples, 2) if lit_samples else 0.0,
        "seam": round(seam, 2),
        "seamstep": round(edge / seam_rows, 1),
    }


STROBE_WARN = 0.03
SEAM_WARN = 1.8      # joint step vs the mean step inside the picture
SEAM_MIN_STEP = 24   # sum of |dR|+|dG|+|dB| across the joint: below it nobody sees it
STILL_WARN = 0.3
STEP_WARN = 5.0  # % of full scale changed per frame that does change


def warnings(m):
    """What deserves a second look, by the thresholds in the module docstring."""
    w = []
    if m["strobe"] >= STROBE_WARN:
        w.append("strobe")
    if m["seam"] >= SEAM_WARN and m["seamstep"] >= SEAM_MIN_STEP:
        w.append("seam")
    # Many identical frames are fine for a slow sprite (it can only move a
    # whole LED) or a static picture; they are not when every change that
    # does happen repaints a large part of the matrix - that reads as steps.
    moving = 1 - m["still"]
    if m["still"] >= STILL_WARN and moving > 0.01 and m["motion"] / moving >= STEP_WARN:
        w.append("steps")
    return w


def metrics_lines(m):
    """Lines of (text, colour); the line holding a warning is drawn in WARN."""
    warn = warnings(m)
    return [(f"bright {m['bright']:.2f}  lit {m['lit']:.2f}", DIM),
            (f"motion {m['motion']:.2f}%  still {m['still']:.2f}", WARN if "steps" in warn else DIM),
            (f"jumps {m['jumps']:.3f}  strobe {m['strobe']:.3f}", WARN if "strobe" in warn else DIM),
            (f"hues {m['hues']}  sat {m['sat']:.2f}", DIM),
            (f"seam {m['seam']:.2f}  step {m['seamstep']:.0f}", WARN if "seam" in warn else DIM)]


def metrics_text(m):
    warn = warnings(m)
    return "  ".join(f"{k} {v}" for k, v in m.items()) + (f"  ! {', '.join(warn)}" if warn else "")


# ---------------------------------------------------------------- drawing ----
_fonts = {}


def font(size):
    if size not in _fonts:
        candidates = []
        try:
            path = subprocess.run(["fc-match", "-f", "%{file}", "DejaVu Sans:lang=ru"],
                                  capture_output=True, text=True).stdout.strip()
            candidates.append(path)
        except OSError:
            pass
        candidates += ["/usr/share/fonts/TTF/DejaVuSans.ttf",
                       "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"]
        for c in candidates:
            try:
                _fonts[size] = ImageFont.truetype(c, size)
                break
            except OSError:
                continue
        else:
            _fonts[size] = ImageFont.load_default(size)
    return _fonts[size]


def display_lut(mode):
    if mode == "linear":
        return list(range(256)) * 3

    def enc(c):
        return 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055

    return [round(255 * enc(i / 255)) for i in range(256)] * 3


class LedPainter:
    """Draws a frame as round LEDs on a dark panel, not as a blurry upscale."""

    def __init__(self, w, h, pitch, display, roll=0):
        self.w, self.h, self.p = w, h, pitch
        self.roll = roll % w
        self.lut = display_lut(display)
        dot = Image.new("L", (pitch, pitch))
        base = Image.new("L", (pitch, pitch))
        c = (pitch - 1) / 2
        for y in range(pitch):
            for x in range(pitch):
                d = math.hypot(x - c, y - c) / (pitch / 2)
                # Full core, soft rim: reads as a diffused LED at any pitch.
                t = min(1.0, max(0.0, (0.95 - d) / 0.35))
                dot.putpixel((x, y), round(255 * t * t * (3 - 2 * t)))
                base.putpixel((x, y), 34 if d < 0.55 else 0)
        size = (w * pitch, h * pitch)
        self.mask = Image.new("RGB", size)
        self.unlit = Image.new("RGB", size, BG)
        dot_rgb = Image.merge("RGB", (dot, dot, dot))
        base_rgb = Image.merge("RGB", (base, base, base))
        for y in range(h):
            for x in range(w):
                self.mask.paste(dot_rgb, (x * pitch, y * pitch))
                box = (x * pitch, y * pitch, (x + 1) * pitch, (y + 1) * pitch)
                self.unlit.paste(ImageChops.lighter(self.unlit.crop(box), base_rgb), box)

    def paint(self, raw):
        img = Image.frombytes("RGB", (self.w, self.h), bytes(raw)).point(self.lut)
        if self.roll:  # turn the cylinder: the joint moves into view
            img = ImageChops.offset(img, self.roll, 0)
        img = img.resize((self.w * self.p, self.h * self.p), Image.NEAREST)
        return ImageChops.lighter(ImageChops.multiply(img, self.mask), self.unlit)


def text_block(draw, xy, lines, size=13, color=TEXT, spacing=3):
    """Each line is a string, a (text, colour) pair, or a list of such pairs
    drawn side by side."""
    x0, y = xy
    for line in lines:
        segments = line if isinstance(line, list) else [line]
        x = x0
        for seg in segments:
            text, c = seg if isinstance(seg, tuple) else (seg, color)
            draw.text((x, y), text, fill=c, font=font(size))
            x += font(size).getlength(text + "    ")
        y += size + spacing
    return y


def wrap(text, width_px, size):
    words, lines, cur = text.split(" "), [], ""
    for w in words:
        trial = (cur + " " + w).strip()
        if font(size).getlength(trial) <= width_px or not cur:
            cur = trial
        else:
            lines.append(cur)
            cur = w
    if cur:
        lines.append(cur)
    return lines


def pick_frames(run, spread, burst):
    """`spread` frames over the whole run, then `burst` consecutive frames from
    the middle of the run: the spread shows what the effect looks like, the
    burst shows how much it changes from one 60 fps frame to the next."""
    n = run.frames
    spread_idx = [min(n - 1, round((k + 1) * n / spread) - 1) for k in range(spread)] if spread else []
    start = max(0, min(n - burst, n // 2))
    burst_idx = list(range(start, start + min(burst, n)))
    return spread_idx, burst_idx


def describe_params(effect, values):
    parts = []
    for p in effect["params"]:
        if p["kind"] in ("button", "text"):  # no value; presses and text are in the header
            continue
        v = values[p["key"]]
        opts = options_of(p)
        shown = f"{v} «{opts[v]}»" if opts and isinstance(v, int) and 0 <= v < len(opts) else str(v)
        mark = "" if v == p["def"] else " *"
        parts.append(f"{p['key']}={shown}{mark}")
    return ", ".join(parts) if parts else "без параметров"


def header_lines(args, effect, run):
    mode = "raw colours" if args.brightness is None else f"PostFX {args.brightness}%"
    extra = f", warmup {args.warmup:g}s" if args.warmup else ""
    jitter = ", jittered dt" if args.jitter else ""
    lines = [f"{effect['name']}   [{effect['tag']}]",
             f"{run.frames} frames @ {run.fps:g} fps{extra}{jitter}, seed {args.seed}, {mode}, display {args.display}"]
    # What the lamp would supply (core/Env.h), when the effect can see it.
    world = []
    if any(p["kind"] == "text" for p in effect["params"]):
        world.append(f"text «{run.meta.get('text', '')}»")
    if run.meta.get("time"):
        world.append(f"clock from {run.meta['time']}")
    if run.meta.get("presses"):
        world.append(f"{run.meta['presses']} press(es)")
    if world:
        lines.append(", ".join(world))
    return lines


def contact_sheet(args, effect, run, m):
    pitch = args.pitch
    painter = LedPainter(run.w, run.h, pitch, args.display, args.roll)
    spread_idx, burst_idx = pick_frames(run, args.frames, args.burst)
    cols = args.cols
    fw, fh = run.w * pitch, run.h * pitch
    gap, cap = 8, 18
    cell_w, cell_h = fw + gap, fh + cap + gap
    width = cols * cell_w + gap

    params_lines = wrap("params: " + describe_params(effect, run.meta["params"]), width - 2 * gap, 13)
    hl = header_lines(args, effect, run)
    head = [(hl[0], TEXT)] + [(l, DIM) for l in hl[1:] + params_lines] + [metrics_lines(m)]
    head_h = gap + len(head) * 17 + 6

    spread_rows = math.ceil(len(spread_idx) / cols)
    burst_rows = math.ceil(len(burst_idx) / cols)
    burst_title = 20 if burst_idx else 0
    height = head_h + (spread_rows + burst_rows) * cell_h + burst_title + gap
    sheet = Image.new("RGB", (width, height), BG)
    draw = ImageDraw.Draw(sheet)
    text_block(draw, (gap, gap), head, size=13, spacing=4)

    def place(indices, top, label):
        for k, i in enumerate(indices):
            x = gap + (k % cols) * cell_w
            y = top + (k // cols) * cell_h
            sheet.paste(painter.paint(run.frame(i)), (x, y))
            draw.text((x, y + fh + 2), label(k, i), fill=DIM, font=font(12))

    place(spread_idx, head_h, lambda k, i: f"t = {run.time_of(i):.2f} s")
    if burst_idx:
        top = head_h + spread_rows * cell_h
        draw.text((gap, top + 2), f"consecutive frames from t = {run.time_of(burst_idx[0]):.2f} s:",
                  fill=TEXT, font=font(13))
        frame_ms = 1000 / run.fps
        place(burst_idx, top + burst_title,
              lambda k, i: f"t = {run.time_of(i):.2f} s" if k == 0 else f"+{k * frame_ms:.0f} ms")
    return sheet


def animation(args, run, path):
    """For humans; the sheets are what an agent should read. Smaller LEDs than
    the sheet: 360 frames at sheet pitch make a 5 MB file."""
    painter = LedPainter(run.w, run.h, 8, args.display, args.roll)
    # GIF timing is in 10 ms units and browsers clamp below 20 ms: 30 fps.
    step = max(1, round(run.fps / 30)) if args.anim == "gif" else 1
    frames = [painter.paint(run.frame(i)) for i in range(0, run.frames, step)]
    # Per-frame durations from rounded timestamps, so 60 fps plays as the
    # lamp's 17/17/16 ms cadence instead of drifting.
    stamps = [round(1000 * k * step / run.fps) for k in range(len(frames) + 1)]
    durations = [b - a for a, b in zip(stamps, stamps[1:])]
    if args.anim == "gif":
        durations = [max(20, round(d / 10) * 10) for d in durations]
        kw = {"optimize": False}
    else:
        kw = {"lossless": False, "quality": 70, "method": 4}
    frames[0].save(path, save_all=True, append_images=frames[1:], duration=durations, loop=0, **kw)


# ---------------------------------------------------------------- outputs ----
TRANSLIT = dict(zip("абвгдеёжзийклмнопрстуфхцчшщъыьэюя",
                    ["a", "b", "v", "g", "d", "e", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o",
                     "p", "r", "s", "t", "u", "f", "h", "ts", "ch", "sh", "sch", "", "y", "", "e",
                     "yu", "ya"]))


def slug(text):
    out = "".join(TRANSLIT.get(c, c) for c in text.lower())
    out = "".join(c if c.isascii() and (c.isalnum() or c in "-.") else "_" for c in out)
    return "_".join(filter(None, out.split("_"))) or "effect"


def run_suffix(args):
    """Non-default run settings in the file name, so a variant never
    overwrites the plain sheet."""
    parts = []
    if args.brightness is not None:
        parts.append(f"b{args.brightness}")
    if args.jitter:
        parts.append("jitter")
    if args.seed != 1:
        parts.append(f"seed{args.seed}")
    if args.fps != 60:
        parts.append(f"{args.fps:g}fps")
    if args.roll:
        parts.append(f"roll{args.roll}")
    if args.warmup:
        parts.append(f"warm{args.warmup:g}")
    if args.seconds != 6:
        parts.append(f"{args.seconds:g}s")
    if args.display != "srgb":
        parts.append(args.display)
    return parts


def defaults_of(effect):
    """A Button (no presses) and a Text (the lamp's slot, --text) have no default to pass."""
    return {p["key"]: p["def"] for p in effect["params"] if p["def"] is not None}


def cmd_list(args, effects):
    for e in effects:
        print(f"{e['name']}  [{e['tag']}, {e['size']} B]")
        for p in e["params"]:
            rng = f"{p['min']}..{p['max']}"
            opts = f"  options: {p['options']}" if p["kind"] == "select" else ""
            if p["kind"] == "joystick":
                rng = "x,y -100..100 " + ("spring" if p.get("spring") else "hold")
            elif p["kind"] == "range":
                rng = f"lo..hi in {p['min']}..{p['max']}"
            elif p["kind"] in ("color", "button", "text"):
                rng = ""
            default = "" if p["def"] is None else f"def {p['def']}"
            print(f"    {p['key']:<12} {p['kind']:<8} {rng:<9} {default:<8} «{p['label']}»{opts}")


def cmd_sheet(args, effects):
    effect = find_effect(effects, args.effect)
    values = {**defaults_of(effect), **parse_sets(effect, args.set)}
    changed = [slug(f"{k}-{'+'.join(v) if isinstance(v, list) else v}") for k, v in values.items()
               if v != defaults_of(effect).get(k)]
    if args.text is not None:
        changed.append("text")
    if args.time is not None:
        changed.append(slug("t" + args.time))
    base = os.path.join(args.out, "__".join([slug(effect["name"])] + changed + run_suffix(args)))
    with tempfile.TemporaryDirectory() as tmp:
        run = render(args, effect["name"], values, tmp, "sheet")
    m = metrics(run)
    contact_sheet(args, effect, run, m).save(base + ".png", optimize=True)
    written = [base + ".png"]
    if args.anim != "none":
        animation(args, run, f"{base}.{args.anim}")
        written.append(f"{base}.{args.anim}")
    with open(base + ".json", "w") as f:
        json.dump({"effect": effect["name"], "params": run.meta["params"], "metrics": m}, f,
                  ensure_ascii=False, indent=1)
    print(f"{effect['name']}: {metrics_text(m)}")
    for w in written:
        print("wrote", os.path.relpath(w))


def sweep_values(p):
    """What a sweep shows by default: the extremes and the default, per kind."""
    if p["kind"] == "color":
        return list(dict.fromkeys([p["def"], "#ff0000", "#00ff00", "#0000ff", "#ffffff"]))
    if p["kind"] == "range":
        lo, hi = p["min"], p["max"]
        return list(dict.fromkeys([f"{lo}..{lo}", p["def"], f"{lo}..{hi}", f"{hi}..{hi}"]))
    if p["kind"] == "joystick":
        return list(dict.fromkeys([p["def"], "-100,0", "100,0", "0,100", "0,-100"]))
    if p["kind"] == "button":
        return [[], ["press@1"], ["press@1", "press@1.2", "press@1.4"]]
    if p["kind"] in ("switch", "select"):
        return list(range(p["min"], p["max"] + 1))
    lo, hi = p["min"], p["max"]
    vals = [lo, lo + round(0.25 * (hi - lo)), p["def"], lo + round(0.75 * (hi - lo)), hi]
    return sorted(set(vals))


def value_label(p, v):
    if isinstance(v, list):
        return f"{p['key']}: " + (", ".join(v) if v else "no press")
    opts = options_of(p)
    if opts and isinstance(v, int) and 0 <= v < len(opts):
        return f"{p['key']} = {v} «{opts[v]}»"
    notes = [n for n, x in (("min", p["min"]), ("def", p["def"]), ("max", p["max"])) if x == v]
    return f"{p['key']} = {v}" + (f" ({', '.join(notes)})" if notes else "")


def sweep_sheet(args, effect, param, rows):
    """rows: list of (value, run, metrics)."""
    pitch = args.sweep_pitch
    run0 = rows[0][1]
    spread_idx, burst_idx = pick_frames(run0, args.sweep_frames, args.sweep_burst)
    fw, fh = run0.w * pitch, run0.h * pitch
    gap, label_w = 6, 250
    cols = len(spread_idx) + len(burst_idx)
    sep = 10 if burst_idx else 0
    width = label_w + cols * (fw + gap) + sep + gap
    rest = {**run0.meta["params"]}
    rest.pop(param["key"])
    others = describe_params({"params": [p for p in effect["params"] if p["key"] in rest]}, rest)
    # min..max means nothing for a colour, a press or a stick.
    bounds = "" if param["kind"] in ("color", "button", "joystick") else f" {param['min']}..{param['max']}"
    head = header_lines(args, effect, run0) + wrap(
        f"sweep {param['key']} «{param['label']}»{bounds}"
        + (f"; others: {others}" if rest else ""),
        width - 2 * gap, 13)
    head_h = gap + len(head) * 17 + 20
    row_h = fh + gap + 4
    sheet = Image.new("RGB", (width, head_h + len(rows) * row_h + gap), BG)
    draw = ImageDraw.Draw(sheet)
    text_block(draw, (gap, gap), [(head[0], TEXT)] + [(l, DIM) for l in head[1:]], size=13, spacing=4)

    # Column captions once, at the top: every row samples the same instants.
    xs = []
    for k in range(cols):
        x = label_w + k * (fw + gap) + (sep if k >= len(spread_idx) else 0)
        xs.append(x)
        i = (spread_idx + burst_idx)[k]
        if k < len(spread_idx) or k == len(spread_idx):
            caption = f"{run0.time_of(i):.2f} s"
        else:
            caption = f"+{(k - len(spread_idx)) * 1000 / run0.fps:.0f} ms"
        draw.text((x, head_h - 18), caption, fill=DIM, font=font(12))

    for r, (value, run, m) in enumerate(rows):
        painter = LedPainter(run.w, run.h, pitch, args.display, args.roll)
        y = head_h + r * row_h
        lines = [(value_label(param, value), TEXT)] + metrics_lines(m)
        text_block(draw, (gap, y + 4), lines, size=13, spacing=5)
        for k, i in enumerate(spread_idx + burst_idx):
            sheet.paste(painter.paint(run.frame(i)), (xs[k], y))
    return sheet


def cmd_sweep(args, effects):
    effect = find_effect(effects, args.effect)
    fixed = {**defaults_of(effect), **parse_sets(effect, args.set)}
    by_key = {p["key"]: p for p in effect["params"]}
    if not effect["params"]:
        sys.exit(f"preview: {effect['name']} has no params to sweep")
    # The text marker has no value to sweep; --text sets the lamp's text instead.
    keys = args.params or [p["key"] for p in effect["params"] if p["kind"] != "text"]
    for k in keys:
        if k not in by_key:
            sys.exit(f"preview: {effect['name']} has no param {k}; it has: {', '.join(by_key)}")

    report = {}
    for key in keys:
        p = by_key[key]
        values = [parse_value(p, v) for v in args.values.split(";" if p["kind"] == "joystick" else ",")] if args.values else sweep_values(p)
        with tempfile.TemporaryDirectory() as tmp:
            with ThreadPoolExecutor() as pool:
                runs = list(pool.map(lambda iv: render(args, effect["name"], {**fixed, key: iv[1]}, tmp, f"v{iv[0]}"),
                                     enumerate(values)))
        rows = [(v, run, metrics(run)) for v, run in zip(values, runs)]
        base = os.path.join(args.out, "__".join([slug(effect["name"]), f"sweep-{key}"] + run_suffix(args)))
        sweep_sheet(args, effect, p, rows).save(base + ".png", optimize=True)
        report[key] = [{"value": v, "metrics": m} for v, _, m in rows]
        print(f"{effect['name']} / {key}:")
        for v, _, m in rows:
            shown = ("+".join(v) or "-") if isinstance(v, list) else v
            print(f"  {key}={shown:<5} {metrics_text(m)}")
        print("wrote", os.path.relpath(base + ".png"))
    name = "__".join([slug(effect["name"]), "sweep"] + run_suffix(args)) + ".json"
    with open(os.path.join(args.out, name), "w") as f:
        json.dump({"effect": effect["name"], "fixed": fixed, "sweeps": report}, f,
                  ensure_ascii=False, indent=1)


def cmd_all(args, effects):
    results = []
    with tempfile.TemporaryDirectory() as tmp:
        with ThreadPoolExecutor() as pool:
            runs = list(pool.map(lambda ie: render(args, ie[1]["name"], defaults_of(ie[1]), tmp, f"e{ie[0]}"),
                                 enumerate(effects)))
        for effect, run in zip(effects, runs):
            m = metrics(run)
            path = os.path.join(args.out, slug(effect["name"]) + ".png")
            contact_sheet(args, effect, run, m).save(path, optimize=True)
            results.append((effect, run, m, path))
            print(f"{effect['name']:<20} {metrics_text(m)}")

    # Index: one frame from the second half of each run, name and key numbers.
    pitch, cols, gap = 7, 8, 8
    fw = 16 * pitch
    cell_w, cell_h = 142, fw + 64
    width = cols * cell_w + gap
    sheet = Image.new("RGB", (width, 40 + math.ceil(len(results) / cols) * cell_h), BG)
    draw = ImageDraw.Draw(sheet)
    draw.text((gap, 10), f"{len(results)} effects at defaults, frame at ~2/3 of {args.seconds:g} s; "
                         f"m = motion %, j = jumps, s = strobe", fill=TEXT, font=font(13))
    for k, (effect, run, m, _) in enumerate(results):
        painter = LedPainter(run.w, run.h, pitch, args.display, args.roll)
        x, y = gap + (k % cols) * cell_w, 40 + (k // cols) * cell_h
        sheet.paste(painter.paint(run.frame(run.frames * 2 // 3)), (x, y))
        lines = wrap(effect["name"], cell_w - gap, 12)[:2]
        lines.append((f"m {m['motion']:.1f} j {m['jumps']:.3f} s {m['strobe']:.3f}",
                      WARN if warnings(m) else TEXT))
        text_block(draw, (x, y + fw + 3), lines, size=11, color=TEXT, spacing=3)
    index = os.path.join(args.out, "index.png")
    sheet.save(index, optimize=True)
    with open(os.path.join(args.out, "index.json"), "w") as f:
        json.dump([{"effect": e["name"], "tag": e["tag"], "png": os.path.relpath(p, args.out), "metrics": m}
                   for e, _, m, p in results], f, ensure_ascii=False, indent=1)
    print("wrote", os.path.relpath(index), f"and {len(results)} sheets in", os.path.relpath(args.out))


# ------------------------------------------------------------------- perf ----
LX106_HZ = 80e6
EFFECT_BUDGET_MS = 2.5  # of the 16.7 ms frame; the rest is WiFi, the web server, PostFX
NM = os.path.expanduser("~/.platformio/packages/toolchain-xtensa/bin/xtensa-lx106-elf-nm")
D1_OBJ = os.path.join(ROOT, ".pio", "build", "d1_mini")

# What the board build calls for work the LX106 has no instruction for. The ROM
# provides them; each call is tens to hundreds of cycles (Calibrate.cpp).
DIV_HELPERS = {"__divsi3", "__udivsi3", "__modsi3", "__umodsi3",
               "__divdi3", "__udivdi3", "__moddi3", "__umoddi3"}
SOFT_FLOAT = re.compile(r"^__\w+[sd]f\d$")  # __mulsf3, __adddf3, __fixsfsi, __floatsisf ...
LIBM = re.compile(r"^(sqrt|sin|cos|tan|asin|acos|atan|atan2|pow|exp|log|log10|fmod|floor|ceil|round|"
                  r"lround|hypot|fabs)f?$")
SRC_FLOAT = re.compile(r"\b(float|double)\b|\b\d+\.\d*f?\b|\b(sqrt|sin|cos|tan|atan2?|pow|exp|log|fmod|"
                       r"floor|ceil|round|lround|hypot)f?\s*\(")
# "/ x", "% (a + b)", "/= n": a runtime divisor. A literal, kConstant or MACRO
# divides at compile time or by a multiply, and is not counted.
SRC_DIV = re.compile(r"[^/*\s]\s*[/%]=?\s*(?![0-9]|k[A-Z]|[A-Z][A-Z0-9_]+\b)[A-Za-z_(]")


def effect_sources():
    """Display name -> source file, from the REGISTER_EFFECT lines."""
    found = {}
    for folder in (os.path.join(ROOT, "src", "effects"), os.path.join(ROOT, "store", "community")):
        for base, _, files in os.walk(folder):
            for f in files:
                if f.endswith(".cpp"):
                    path = os.path.join(base, f)
                    with open(path, encoding="utf-8") as src:
                        for m in re.finditer(r'REGISTER_EFFECT\(\s*\w+\s*,\s*"([^"]+)"', src.read()):
                            found[m.group(1)] = path
    return found


def strip_comments(code):
    code = re.sub(r"/\*.*?\*/", " ", code, flags=re.S)
    code = re.sub(r"//[^\n]*", " ", code)
    return re.sub(r'"(\\.|[^"\\])*"', '""', code)


def balanced(code, i, open_ch, close_ch):
    """Index of the bracket closing the one at code[i]."""
    depth = 0
    for j in range(i, len(code)):
        if code[j] == open_ch:
            depth += 1
        elif code[j] == close_ch:
            depth -= 1
            if depth == 0:
                return j
    return len(code) - 1


def loop_bodies(code):
    """Header and body of every for/while loop, nested ones included: in an
    effect those are the per-pixel and per-particle paths."""
    for m in re.finditer(r"\b(for|while)\s*\(", code):
        head_end = balanced(code, m.end() - 1, "(", ")")
        k = head_end + 1
        while k < len(code) and code[k].isspace():
            k += 1
        end = balanced(code, k, "{", "}") if k < len(code) and code[k] == "{" else code.find(";", k)
        yield code[m.start():end + 1]


def cost_flags(path):
    """("float,div", "src+obj"|"src"): float or a runtime division inside a
    loop of the effect's source - one op per pixel or particle, cheap on the
    host and tens to hundreds of cycles on the LX106. With a current d1_mini
    object, a flag stands only if the board build really calls the ROM helper
    (a division by a constant becomes a multiply). Heuristic either way: a
    helper function called from a loop is not followed."""
    if path is None:
        return "", ""
    with open(path, encoding="utf-8") as f:
        code = strip_comments(f.read())
    in_loops = list(loop_bodies(code))
    flags = []
    if any(SRC_FLOAT.search(b) for b in in_loops):
        flags.append("float")
    if any(SRC_DIV.search(b) for b in in_loops):
        flags.append("div")
    obj = os.path.join(D1_OBJ, os.path.relpath(path, ROOT) + ".o")
    if not (os.path.exists(NM) and os.path.exists(obj) and os.path.getmtime(obj) >= os.path.getmtime(path)):
        return ",".join(flags), "src"
    out = subprocess.run([NM, "-u", obj], capture_output=True, text=True).stdout
    syms = {line.split()[-1] for line in out.splitlines() if line.strip()}
    confirmed = []
    if "float" in flags and any(SOFT_FLOAT.match(s) or LIBM.match(s) for s in syms):
        confirmed.append("double" if any(SOFT_FLOAT.match(s) and "df" in s for s in syms) else "float")
    if "div" in flags and syms & DIV_HELPERS:
        confirmed.append("div")
    return ",".join(confirmed), "src+obj"


def calibration(before=None):
    """The micro-benchmarks; given an earlier run, each kernel keeps the faster
    of the two, so a clock change during a long --all does not skew it."""
    out = subprocess.run([BINARY, "--calibrate"], capture_output=True, text=True, check=True).stdout
    kernels = [json.loads(line) for line in out.splitlines() if line.strip()]
    for k, b in zip(kernels, before or []):
        k["host_ns"] = min(k["host_ns"], b["host_ns"])
    for k in kernels:
        k["factor"] = k["lx106_cycles"] / LX106_HZ * 1e9 / k["host_ns"]
    ints = sorted(k["factor"] for k in kernels if k["class"] == "int")
    return kernels, ints[len(ints) // 2], ints[0], ints[-1]


def perf_configs(effect):
    """Defaults, then one change at a time: each slider at max, each switch
    flipped, each select option, each range at its widest. Cost often hangs on
    one of them (particle count, a mode); combinations are not tried."""
    configs = [("defaults", {})]
    for p in effect["params"]:
        key, kind = p["key"], p["kind"]
        if kind == "slider" and p["max"] != p["def"]:
            configs.append((f"{key}=max", {key: p["max"]}))
        elif kind == "switch":
            configs.append((f"{key}={1 - p['def']}", {key: 1 - p["def"]}))
        elif kind == "select":
            for i, label in enumerate(options_of(p)):
                if i != p["def"]:
                    configs.append((f"{key}={label}", {key: i}))
        elif kind == "range" and p["def"] != f"{p['min']}..{p['max']}":
            configs.append((f"{key}={p['min']}..{p['max']}", {key: f"{p['min']}..{p['max']}"}))
    return configs


def bench(args, name, values):
    cmd = [BINARY, "--effect", name, "--bench", str(args.blocks),
           "--seconds", str(args.blocks * args.frames / 60.0), "--warmup", str(args.warmup),
           "--seed", str(args.seed), "--time", args.time]
    for k, v in values.items():
        cmd += ["--set", f"{k}={v}"]
    if args.text is not None:
        cmd += ["--text", args.text]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stderr.strip())
    return json.loads(r.stdout)


def host_cpu():
    try:
        with open("/proc/cpuinfo") as f:
            for line in f:
                if line.startswith("model name"):
                    return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return "this host"


def cmd_perf(args, effects):
    if args.effect is None and not args.all:
        sys.exit("preview: perf wants an effect name or --all")
    chosen = effects if args.all else [find_effect(effects, args.effect)]
    device = None
    if args.device:
        dname, sep, dms = args.device.rpartition("=")
        if not sep:
            sys.exit("preview: --device wants NAME=MS, the panel's «кадр эффекта» average for that effect")
        # The panel prints 1,4.
        device = (find_effect(effects, dname)["name"], float(dms.replace(",", ".")))

    kernels, factor, lo, hi = calibration()
    sources = effect_sources()
    rows = []
    for n, effect in enumerate(chosen):
        if args.all:
            print(f"\rperf: {n + 1}/{len(chosen)} {effect['name']:<30}", end="", file=sys.stderr, flush=True)
        runs = [(label, bench(args, effect["name"], values)) for label, values in perf_configs(effect)]
        worst_label, worst = max(runs, key=lambda r: r[1]["best_ns"])
        flags, how = cost_flags(sources.get(effect["name"]))
        rows.append({"effect": effect, "default": runs[0][1], "worst": worst, "worst_at": worst_label,
                     "configs": len(runs), "flags": flags, "how": how})
    if args.all:
        print(file=sys.stderr)
    kernels, factor, lo, hi = calibration(kernels)

    if device is not None:
        ref = next((r for r in rows if r["effect"]["name"] == device[0]), None)
        ref_ns = ref["default"]["best_ns"] if ref else bench(args, device[0], {})["best_ns"]
        calibrated = factor
        factor = device[1] * 1e6 / ref_ns
        lo = hi = factor

    def ms(ns):
        return ns * factor / 1e6

    print(f"perf: {host_cpu()}; render() timed per frame, best of {args.blocks} blocks x "
          f"{args.frames} frames after {args.warmup:g} s warm-up; [env:preview] at -Os like the board")
    print("calibration: device cycles are estimates from the code (src/preview/Calibrate.cpp), "
          "host ns measured now")
    print(f"  {'kernel':<17} {'class':<6} {'LX106 cyc':>9} {'host ns':>8} {'device/host':>12}")
    for k in kernels:
        print(f"  {k['kernel']:<17} {k['class']:<6} {k['lx106_cycles']:>9} {k['host_ns']:>8.2f} "
              f"{k['factor']:>12.0f}")
    if device is not None:
        print(f"  => device = host x {factor:.0f}, from the lamp: {device[0]} = {device[1]:g} ms "
              f"(the kernels said x {calibrated:.0f})")
    else:
        print(f"  => device ~ host x {factor:.0f} (median of the int kernels, which span {lo:.0f}..{hi:.0f}): "
              f"an estimate, +-2x.")
    by_class = {k["class"]: k["factor"] for k in kernels}
    if "div" in by_class and "float" in by_class:
        print(f"     A division costs {by_class['div'] / factor:.0f}x and a float op "
              f"{by_class['float'] / factor:.0f}x more on the lamp than this factor assumes: an effect")
        print("     flagged float/double/div is underestimated by however much of its time those take.")
    print(f"     Budget: {EFFECT_BUDGET_MS:g} ms of the 16.7 ms frame. The lamp's own figure is in the panel, "
          "Система -> Для мастера, Состояние («кадр эффекта»).")
    print()

    rows.sort(key=lambda r: r["worst"]["best_ns"], reverse=True)
    name_w = max([len(r["effect"]["name"]) for r in rows] + [6])
    at_w = min(28, max([len(r["worst_at"]) for r in rows] + [8]))
    print(f" #  {'effect':<{name_w}}  {'category':<10} {'def us':>7} {'worst us':>8}  {'worst at':<{at_w}}"
          f" {'~dev ms':>7} {'p99 ms':>7}  flags")
    for i, r in enumerate(rows, 1):
        w = r["worst"]
        est = ms(w["best_ns"])
        mark = " OVER" if est > EFFECT_BUDGET_MS else (" half" if est > EFFECT_BUDGET_MS / 2 else "")
        flags = r["flags"]
        if flags:
            flags += f" in a loop ({r['how']}): check on device"
        print(f"{i:>2}  {r['effect']['name']:<{name_w}}  {r['effect']['tag']:<10} "
              f"{r['default']['best_ns'] / 1000:>7.2f} {w['best_ns'] / 1000:>8.2f}  "
              f"{r['worst_at'][:at_w]:<{at_w}} {est:>7.2f} {ms(w['p99_ns']):>7.2f}  "
              f"{(mark.strip() + ' ' if mark else '')}{flags}")
    print()
    print("def/worst us: host time per render() at defaults and at the costliest single change; "
          "~dev ms: worst x factor;")
    print("p99 ms: the slowest 1 % of frames at the worst setting, same factor. OVER: above "
          f"{EFFECT_BUDGET_MS:g} ms, half: above {EFFECT_BUDGET_MS / 2:g} ms.")
    print("flags: float or a runtime division inside a loop of the effect's file (source scan; src+obj: "
          "confirmed by the d1_mini object, which `pio run -e d1_mini` brings up to date).")
    dropped = sum(r["worst"]["dropped"] + r["default"]["dropped"] for r in rows)
    frames = sum(r["worst"]["frames"] + r["default"]["frames"] for r in rows)
    if dropped * 100 > frames:
        print(f"note: the host preempted {dropped} of {frames} timed frames (dropped from the figures); "
              "a busy machine - run again when it is idle for steadier numbers.")


def main():
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--out", default=os.path.join(ROOT, "out", "preview"), help="output directory")
    common.add_argument("--seconds", type=float, default=6.0, help="recorded time, default 6")
    common.add_argument("--warmup", type=float, default=0.0,
                        help="simulated seconds run before recording starts (skip start-up)")
    common.add_argument("--fps", type=float, default=60.0, help="frame rate, default 60 like the lamp")
    common.add_argument("--roll", type=int, default=0, metavar="N",
                        help="turn the lamp by N columns in the pictures: --roll 8 puts the joint "
                             "of column 15 and column 0 in the middle")
    common.add_argument("--seed", type=int, default=1, help="random8() seed, same seed = same frames")
    common.add_argument("--jitter", action="store_true", help="uneven dt with occasional 200 ms stalls")
    common.add_argument("--brightness", type=int, default=None,
                        help="apply the lamp's PostFX at this brightness %% (gamma + 3 A limit); "
                             "default off: raw effect colours")
    common.add_argument("--display", choices=["srgb", "linear"], default="srgb",
                        help="srgb (default) shows linear LED light on a monitor; linear = raw bytes")
    common.add_argument("--text", default=None,
                        help="the lamp's text slot for text effects, UTF-8 (default «Привет!»)")
    common.add_argument("--time", default=None, metavar="[YYYY-MM-DD ]HH:MM[:SS]",
                        help="wall clock at the start of the run; without it the clock is not "
                             "valid, as on a lamp before NTP")

    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list", parents=[common], help="effects and their params")

    sheet_args = argparse.ArgumentParser(add_help=False)
    sheet_args.add_argument("--frames", type=int, default=18, help="frames spread over the run")
    sheet_args.add_argument("--burst", type=int, default=6, help="consecutive frames from mid-run, at the end of the sheet")
    sheet_args.add_argument("--cols", type=int, default=6)
    sheet_args.add_argument("--pitch", type=int, default=12, help="pixels per LED")

    s = sub.add_parser("sheet", parents=[common, sheet_args], help="contact sheet + animation of one run")
    s.add_argument("effect")
    s.add_argument("--set", action="append", metavar="KEY=VALUE", help="param value, repeatable")
    s.add_argument("--anim", choices=["webp", "gif", "none"], default="webp")

    w = sub.add_parser("sweep", parents=[common], help="rows = param values, columns = time")
    w.add_argument("effect")
    w.add_argument("params", nargs="*", help="param keys; default: every param in turn")
    w.add_argument("--set", action="append", metavar="KEY=VALUE", help="fixed value for the other params")
    w.add_argument("--values", help="comma-separated values instead of min,25%%,def,75%%,max; joystick positions by semicolon: '30,-50;0,0'")
    w.add_argument("--sweep-frames", dest="sweep_frames", type=int, default=5)
    w.add_argument("--sweep-burst", dest="sweep_burst", type=int, default=3)
    w.add_argument("--pitch", dest="sweep_pitch", type=int, default=9)

    a = sub.add_parser("all", parents=[common, sheet_args], help="a sheet per effect at defaults + index.png")
    a.set_defaults(anim="none")

    # Not on `common`: nothing is drawn, and the defaults differ (a warm-up, a
    # valid clock so clock faces draw their digits).
    pf = sub.add_parser("perf", help="render() cost, ranked, with an estimate for the lamp")
    pf.add_argument("effect", nargs="?")
    pf.add_argument("--all", action="store_true", help="every effect")
    pf.add_argument("--frames", type=int, default=90, help="frames per timed block, default 90 (1.5 s)")
    pf.add_argument("--blocks", type=int, default=10, help="timed blocks, the best one counts; default 10")
    pf.add_argument("--warmup", type=float, default=2.0, help="simulated seconds before timing, default 2")
    pf.add_argument("--seed", type=int, default=1)
    pf.add_argument("--text", default=None, help="the lamp's text slot (default «Привет!»)")
    pf.add_argument("--time", default="12:34:56", help="wall clock at the start, default 12:34:56")
    pf.add_argument("--device", metavar="NAME=MS",
                    help="calibrate from the lamp: the panel's «кадр эффекта» average for NAME at defaults")

    args = ap.parse_args()
    ensure_binary()
    effects = list_effects()
    if hasattr(args, "out"):
        os.makedirs(args.out, exist_ok=True)
    {"list": cmd_list, "sheet": cmd_sheet, "sweep": cmd_sweep, "all": cmd_all,
     "perf": cmd_perf}[args.cmd](args, effects)


if __name__ == "__main__":
    main()
