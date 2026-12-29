# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "pillow", "playwright", "scipy"]
# ///
"""Fit the simulator's look to photographs of the real lamp.

The lamp shows frames pushed from here (src/net/RawFrame.h), the laptop's
camera photographs them with exposure and white balance locked, and the
measurements become the parameters the simulator's page renders with
(the LAMP block in src/sim/index.html). The order, and what each step
measures, is in docs/sim-calibration.md:

    response  psf  geometry  tone  compare ...  fit ...

The fits themselves are in camcal_fit.py and work from what the capture
commands saved in out/camcal, without the lamp.

The camera is opened once per run and left streaming; frames are averaged to
beat sensor noise. Every run hands the camera back with its automatic
settings, so it still works for calls afterwards.
"""

from __future__ import annotations

import argparse
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np
from PIL import Image

W, H = 16, 16
PORT = 4211


def su_hash(text: str) -> int:
    """The Settings library's password hash: what the panel and /ota take."""
    h = 0
    for b in text.encode():
        h = (h * 33 + b) & 0xFFFFFFFF
    return h


class Lamp:
    """The lamp in override mode. The frame is resent every second: the lamp
    lets go of an override that stops arriving (and UDP may drop one)."""

    def __init__(self, host: str, password: str = "smartlamp"):
        self.addr = (host, PORT)
        self.auth = su_hash(password) if password else 0
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.packet: bytes | None = None
        self.mutex = threading.Lock()
        threading.Thread(target=self._keepalive, daemon=True).start()

    def _keepalive(self) -> None:
        while True:
            time.sleep(1.0)
            with self.mutex:
                if self.packet is not None:
                    self.sock.sendto(self.packet, self.addr)

    def _head(self) -> bytes:
        return b"SLRF" + struct.pack("<I", self.auth)

    def show(self, frame: np.ndarray) -> None:
        """frame: (H, W, 3) uint8, row 0 at the bottom, like the firmware's at(x, y)."""
        assert frame.shape == (H, W, 3)
        with self.mutex:
            self.packet = self._head() + np.ascontiguousarray(frame, dtype=np.uint8).tobytes()
            self.sock.sendto(self.packet, self.addr)

    def release(self) -> None:
        with self.mutex:
            self.packet = None
            self.sock.sendto(self._head(), self.addr)


class Camera:
    """A v4l2 webcam streamed through ffmpeg as raw RGB."""

    def __init__(self, dev: str = "/dev/video0", size=(1280, 720)):
        self.dev, self.w, self.h = dev, size[0], size[1]
        self.proc: subprocess.Popen | None = None

    def ctl(self, **controls) -> None:
        args = ",".join(f"{k}={v}" for k, v in controls.items())
        subprocess.run(["v4l2-ctl", "-d", self.dev, "-c", args], check=True)

    def lock(self, exposure: int, wb: int = 6500, gamma: int | None = None) -> None:
        # Sharpening off: it rings around a bright spot and fakes a halo edge.
        # The rest pinned to the defaults so every run sees the same pipeline.
        self.ctl(white_balance_automatic=0, auto_exposure=1, exposure_dynamic_framerate=0,
                 backlight_compensation=0, sharpness=0, brightness=128, contrast=32, saturation=64,
                 hue=0, gamma=120)
        c = dict(white_balance_temperature=wb, exposure_time_absolute=exposure)
        if gamma is not None:
            c["gamma"] = gamma
        self.ctl(**c)

    def exposure(self, value: int) -> None:
        self.ctl(exposure_time_absolute=value)

    def unlock(self) -> None:
        self.ctl(auto_exposure=3, white_balance_automatic=1, backlight_compensation=1,
                 exposure_dynamic_framerate=1)

    def __enter__(self):
        self.proc = subprocess.Popen(
            ["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "v4l2", "-input_format", "yuyv422",
             "-video_size", f"{self.w}x{self.h}", "-i", self.dev, "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
            stdout=subprocess.PIPE, bufsize=0)
        # Read without pause in the background: a reader that stops lets frames
        # queue up in the driver, and the next "fresh" frame is seconds old.
        self.lock_ = threading.Condition()
        self.frames: list[tuple[float, np.ndarray]] = []
        self.thread = threading.Thread(target=self._pump, daemon=True)
        self.thread.start()
        self.after(time.monotonic(), 1)
        return self

    def __exit__(self, *exc):
        if self.proc:
            # Killed, not terminated: on SIGTERM ffmpeg first flushes into a
            # pipe that may no longer be read.
            self.proc.kill()
            self.proc.wait()
            self.proc.stdout.close()
        self.unlock()

    def _pump(self) -> None:
        n = self.w * self.h * 3
        out = self.proc.stdout
        while True:
            buf = bytearray()
            while len(buf) < n:
                try:
                    chunk = out.read(n - len(buf))
                except (OSError, ValueError):
                    chunk = b""
                if not chunk:
                    with self.lock_:
                        self.frames.append((float("inf"), None))
                        self.lock_.notify_all()
                    return
                buf += chunk
            img = np.frombuffer(bytes(buf), np.uint8).reshape(self.h, self.w, 3)
            with self.lock_:
                self.frames.append((time.monotonic(), img))
                del self.frames[:-64]
                self.lock_.notify_all()

    def after(self, t0: float, n: int) -> list[np.ndarray]:
        """The first n frames that arrived after t0."""
        with self.lock_:
            while True:
                got = [f for t, f in self.frames if t > t0]
                if any(f is None for f in got):
                    raise RuntimeError("camera stream ended")
                if len(got) >= n:
                    return got[:n]
                self.lock_.wait(5)

    def grab(self, n: int = 4, latency: float = 0.35) -> np.ndarray:
        """Mean of n frames that started exposing after now: frames arrive at
        least `latency` after the light they saw."""
        t0 = time.monotonic() + latency
        return np.mean(np.stack(self.after(t0, n)).astype(np.float64), axis=0)


# Where the lamp sits in the camera frame; everything is cropped to it.
CROP = (slice(90, 620), slice(500, 900))
OUT = Path(__file__).resolve().parent.parent / "out" / "camcal"


class Response:
    """The camera's inverse response per channel (out/camcal/camera.json):
    pixel value -> linear light, and the relative gain of each exposure.

    Fitted from light superposition: two LEDs together are exactly the sum of
    each alone, which pins the curve down without trusting the camera's
    exposure numbers - those come in uneven steps."""

    def __init__(self, path: Path = OUT / "camera.json"):
        import json
        d = json.loads(path.read_text())
        self.knots = [np.array(d[c]["knots"]) for c in "RGB"]
        self.g = [np.array(d[c]["g"]) for c in "RGB"]
        self.gain = {int(e): np.array([d[c]["exposure_gain"][e] for c in "RGB"]) for e in d["G"]["exposure_gain"]}

    def linear(self, img: np.ndarray) -> np.ndarray:
        return np.stack([np.interp(img[..., c], self.knots[c], self.g[c]) for c in range(3)], axis=-1)


def hdr(cam: Camera, lamp: Lamp, frames: list[np.ndarray], exposures: list[int], resp: Response,
        n: int = 6, sat: float = 235) -> list[np.ndarray]:
    """Linear images of each frame, merged over the exposures, in units of
    the shortest. A pixel takes all three channels from the same exposures -
    a channel taken from a longer one than its neighbours shifts the hue by
    the ten per cent the gains disagree - and each exposure fades out over
    the last 40 levels below clipping, so no contour marks where one hands
    over to the next. Exposure is the outer loop: switching it costs half a
    second."""
    num = [0.0] * len(frames)
    den = [0.0] * len(frames)
    for e in exposures:
        cam.exposure(e)
        time.sleep(0.3)
        lamp.show(np.zeros((H, W, 3), np.uint8))
        dark = resp.linear(cam.grab(n, latency=0.5)[CROP])
        for i, f in enumerate(frames):
            lamp.show(f)
            raw = cam.grab(n, latency=0.5)[CROP]
            lin = (resp.linear(raw) - dark) / resp.gain[e]
            # Longer exposures weigh more: they carry less noise per unit.
            w = np.clip((sat - raw.max(-1)) / 40, 0, 1)[..., None] * resp.gain[e].mean()
            if e == exposures[0]:
                w = np.maximum(w, 1e-6)  # the shortest is the fallback, clipped or not
            num[i] = num[i] + w * lin
            den[i] = den[i] + w
    return [a / d for a, d in zip(num, den)]


def pattern(spec: str) -> np.ndarray:
    """pixel:x,y:r,g,b | fill:r,g,b | col:x:r,g,b | row:y:r,g,b | black"""
    f = np.zeros((H, W, 3), np.uint8)
    kind, *args = spec.split(":")
    rgb = lambda s: [int(v) for v in s.split(",")]
    if kind == "pixel":
        x, y = rgb(args[0])
        f[y, x] = rgb(args[1])
    elif kind == "fill":
        f[:, :] = rgb(args[0])
    elif kind == "col":
        f[:, int(args[0])] = rgb(args[1])
    elif kind == "row":
        f[int(args[0]), :] = rgb(args[1])
    elif kind != "black":
        raise SystemExit(f"unknown pattern {spec}")
    return f


def save(img: np.ndarray, path: str) -> None:
    Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).save(path)


def cmd_shoot(a) -> None:
    lamp = Lamp(a.host, a.password)
    with Camera(a.camera) as cam:
        cam.lock(a.exposure)
        for i, spec in enumerate(a.pattern):
            lamp.show(pattern(spec))
            time.sleep(a.settle)
            img = cam.grab(a.frames)
            out = a.output if len(a.pattern) == 1 else f"{Path(a.output).with_suffix('')}-{i}.png"
            save(img, out)
            print(out, spec, f"max {img.max():.0f}")
    lamp.release()


def cmd_psf(a) -> None:
    """One lit LED at a time over a sample of the matrix, HDR, saved for fitting."""
    lamp = Lamp(a.host, a.password)
    resp = Response()
    xs = range(16)
    ys = [int(v) for v in a.rows.split(",")]
    cells = [(x, y) for y in ys for x in xs]
    frames = []
    for x, y in cells:
        f = np.zeros((H, W, 3), np.uint8)
        f[y, x] = a.value
        frames.append(f)
    exps = [int(v) for v in a.exposures.split(",")]
    with Camera(a.camera) as cam:
        cam.lock(exps[0])
        out = []
        for k in range(0, len(frames), a.batch):
            out += [im.astype(np.float16) for im in hdr(cam, lamp, frames[k:k + a.batch], exps, resp)]
            print(f"{min(k + a.batch, len(frames))}/{len(frames)}", flush=True)
    lamp.release()
    OUT.mkdir(parents=True, exist_ok=True)
    np.savez_compressed(OUT / a.output, cells=np.array(cells), value=np.array(a.value),
                        images=np.stack(out).astype(np.float16))


def cmd_tone(a) -> None:
    """A ladder of values per channel, HDR, the light summed over the whole
    lamp. By default the whole matrix is lit: at a value of 1 one LED is too
    little light to measure, and that is the value that matters - the fit
    below is what core::toStrip() undoes."""
    lamp = Lamp(a.host, a.password)
    resp = Response()
    values = [int(v) for v in a.values.split(",")]
    chans = {"R": (1, 0, 0), "G": (0, 1, 0), "B": (0, 0, 1), "W": (1, 1, 1)}
    specs, frames = [], []
    for name, mask in chans.items():
        for v in values:
            f = np.zeros((H, W, 3), np.uint8)
            if a.led == "all":
                f[:, :] = [v * m for m in mask]
            else:
                x, y = [int(c) for c in a.led.split(",")]
                f[y, x] = [v * m for m in mask]
            specs.append((name, v))
            frames.append(f)
    exps = [int(v) for v in a.exposures.split(",")]
    sums = []
    with Camera(a.camera) as cam:
        cam.lock(exps[0])
        for k in range(0, len(frames), a.batch):
            for im in hdr(cam, lamp, frames[k:k + a.batch], exps, resp, n=a.frames):
                sums.append(im.reshape(-1, 3).sum(0))
            print(f"{min(k + a.batch, len(frames))}/{len(frames)}", flush=True)
    lamp.release()
    OUT.mkdir(parents=True, exist_ok=True)
    np.savez(OUT / a.output, specs=np.array([s[0] for s in specs]), values=np.array([s[1] for s in specs]),
             sums=np.array(sums), led=np.array(a.led))
    for (name, v), s_ in zip(specs, sums):
        print(name, v, np.round(s_, 2))
    # Light = slope * (v - loss) through the low part of the ladder, and what
    # 1 and 2 give in steps of that slope: the numbers for core::toStrip().
    vals = np.array(values, float)
    for c, name in enumerate("RGB"):
        s_ = np.array([s[c] for (n, _), s in zip(specs, sums) if n == name])
        k = (vals >= 2) & (vals <= 8)
        slope, icept = np.polyfit(vals[k], s_[k], 1)
        low = {v: s_[list(values).index(v)] / slope for v in (1, 2) if v in values}
        print(f"{name}: loss {-icept / slope:.2f} steps; " + ", ".join(f"{v} -> {l:.2f}" for v, l in low.items()))


def sim_pose(geom: dict) -> dict:
    """The calibration camera in the simulator's 3D scene: same place, same
    lens, same picture size. The fit's frame has the lamp axis as y and the
    shade's bottom at shade_bottom; the scene has the table at 0 and column x
    at (x + 0.5 - 8) / 16 of a turn, where the fit found it at th0 + x / 16."""
    yaw, pitch, roll = geom["yaw"], geom["pitch"], geom["roll"]
    cy, sy, cp, sp, cr, sr = np.cos(yaw), np.sin(yaw), np.cos(pitch), np.sin(pitch), np.cos(roll), np.sin(roll)
    Ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    Rx = np.array([[1, 0, 0], [0, cp, -sp], [0, sp, cp]])
    Rz = np.array([[cr, -sr, 0], [sr, cr, 0], [0, 0, 1]])
    Rw = Rz @ Rx @ Ry  # world -> camera, rows: right, up, back
    alpha = geom["th0"] + 7.5 * 2 * np.pi / 16
    ca, sa = np.cos(-alpha), np.sin(-alpha)
    Rl = np.array([[ca, 0, sa], [0, 1, 0], [-sa, 0, ca]])  # fit -> scene
    pos = Rl @ np.array([0.0, geom["hc"], geom["D"]]) - np.array([0, geom["shade_bottom"], 0])
    m = Rl @ Rw.T  # camera axes as scene vectors, in columns
    # matrix -> quaternion (x, y, z, w)
    t = np.trace(m)
    if t > 0:
        k = 0.5 / np.sqrt(t + 1)
        q = [(m[2, 1] - m[1, 2]) * k, (m[0, 2] - m[2, 0]) * k, (m[1, 0] - m[0, 1]) * k, 0.25 / k]
    else:
        i = int(np.argmax(np.diag(m)))
        j, l = (i + 1) % 3, (i + 2) % 3
        k = np.sqrt(m[i, i] - m[j, j] - m[l, l] + 1) * 2
        q = [0.0] * 4
        q[i] = 0.25 * k
        q[j] = (m[j, i] + m[i, j]) / k
        q[l] = (m[l, i] + m[i, l]) / k
        q[3] = (m[l, j] - m[j, l]) / k
    fov = float(np.degrees(2 * np.arctan(360 / geom["f"])))
    return {"position": pos.tolist(), "quaternion": [float(v) for v in q], "fov": fov, "width": 1280, "height": 720}


def sim_frame(base: str) -> str:
    """One frame off the simulator's SSE stream, as the page receives it."""
    import urllib.request
    with urllib.request.urlopen(base + "/events", timeout=5) as r:
        for line in r:
            line = line.decode().strip()
            if line.startswith("data:"):
                return line[5:].strip()
    raise RuntimeError("no frame from the simulator")


def sim_post(base: str, path: str, body: str) -> None:
    import urllib.request
    urllib.request.urlopen(urllib.request.Request(base + path, data=body.encode(), method="POST"), timeout=5).read()


def chromium() -> str | None:
    import glob, os
    if os.environ.get("CAMCAL_CHROME"):
        return os.environ["CAMCAL_CHROME"]
    found = sorted(glob.glob(str(Path.home() / ".cache/ms-playwright/chromium-*/chrome-linux64/chrome")))
    return found[-1] if found else None


def tone_display(lin: np.ndarray, k: float = 6.0) -> np.ndarray:
    """The page's display(): exposure with a soft knee, then sRGB."""
    e = k * np.clip(lin, 0, None)
    t = np.clip(e * (1 + e / (k * k)) / (1 + e), 0, 1)
    return np.where(t <= 0.0031308, 12.92 * t, 1.055 * t ** (1 / 2.4) - 0.055)


def cmd_compare(a) -> None:
    """Real lamp against the simulator's 3D view, frame for frame, from the
    calibration camera's place. Effects come from a running simulator
    (`.pio/build/sim/program PORT`); each frame goes to the lamp and to the
    page, and the photograph and the render are put side by side."""
    import json, asyncio
    from playwright.async_api import async_playwright
    geom = json.loads((OUT / "geom.json").read_text())
    pose = sim_pose(geom)
    lamp = Lamp(a.host, a.password)
    resp = Response()
    exps = [int(v) for v in a.exposures.split(",")]
    sim_post(a.sim, "/api/brightness", str(a.brightness))
    frames = []
    for name in a.effect:
        sim_post(a.sim, "/api/effect", name)
        time.sleep(a.warmup)
        frames.append(sim_frame(a.sim))
    photos = []
    with Camera(a.camera) as cam:
        cam.lock(exps[0])
        decoded = []
        for hx in frames:
            b = bytes.fromhex(hx)
            decoded.append(np.frombuffer(b, np.uint8).reshape(H, W, 3))
        photos = hdr(cam, lamp, decoded, exps, resp)
    lamp.release()

    async def render():
        out = []
        async with async_playwright() as p:
            b = await p.chromium.launch(executable_path=chromium(), args=["--use-angle=vulkan", "--enable-features=Vulkan", "--ignore-gpu-blocklist"])
            pg = await b.new_page(viewport={"width": 2200, "height": 1200})
            await pg.goto(a.sim + "/")
            await pg.wait_for_function("window.simView !== undefined", timeout=30000)
            await pg.evaluate("p => window.simView(p)", pose)
            import io
            for hx in frames:
                await pg.evaluate("h => window.simShowFrame(h)", hx)
                pair = []
                # As shown, and linear: at exposure 1 the knee is a straight
                # line, so sRGB undone gives the model's light back.
                for k in (6, 1):
                    await pg.evaluate("k => { settings.exposure = k }", k)
                    await pg.wait_for_timeout(400)
                    png = await pg.locator("#view canvas").screenshot()
                    pair.append(np.asarray(Image.open(io.BytesIO(png)).convert("RGB")))
                out.append(pair)
            await b.close()
        return out
    renders = asyncio.run(render())

    OUT.mkdir(parents=True, exist_ok=True)
    rows = []
    # The data under the sheet's name: tools/camcal.py fit takes it from there.
    np.savez_compressed(OUT / (Path(a.output).stem + ".npz"), names=np.array(a.effect), frames=np.array([bytes.fromhex(h) for h in frames], dtype=object),
                        photos=np.array(photos, np.float32), shown=np.array([r[0][CROP] for r in renders]),
                        linear=np.array([r[1][CROP] for r in renders]))
    for name, photo, (rend, _) in zip(a.effect, photos, renders):
        sim = rend[CROP].astype(np.float64) / 255
        # One scale for the photograph, so its mean on the lamp matches the
        # render's: the eye adapts, and what is compared is the picture.
        lit = sim.mean(-1) > 0.02
        target = sim[lit].mean()
        lo, hi = 1e-4, 1e3
        for _ in range(60):
            mid = np.sqrt(lo * hi)
            if tone_display(photo * mid)[lit].mean() < target:
                lo = mid
            else:
                hi = mid
        shot = tone_display(photo * mid)
        pair = np.hstack([shot, sim])
        rows.append(pair)
        save(pair * 255, str(OUT / f"compare-{name}.png"))
        print(name, "photo scale", f"{mid:.3g}")
    sheet = np.vstack(rows)
    save(sheet * 255, str(OUT / a.output))
    print(OUT / a.output)


def cmd_response(a) -> None:
    """Photograph three LEDs alone, in pairs and all together over the whole
    exposure range, and fit the camera's response from how their light adds."""
    import json
    import camcal_fit
    leds = [tuple(int(v) for v in s_.split(",")) for s_ in a.leds.split(";")]
    names = "ABC"[:len(leds)]
    sets = [""] + ["".join(c) for k in range(1, len(names) + 1) for c in __import__("itertools").combinations(names, k)]
    exps = [int(v) for v in a.exposures.split(",")]
    lamp = Lamp(a.host, a.password)
    data = np.zeros((len(exps), len(sets), CROP[0].stop - CROP[0].start, CROP[1].stop - CROP[1].start, 3), np.float32)
    with Camera(a.camera) as cam:
        cam.lock(exps[0])
        for i, e in enumerate(exps):
            cam.exposure(e)
            for j, st in enumerate(sets):
                f = np.zeros((H, W, 3), np.uint8)
                for k in st:
                    x, y = leds[names.index(k)]
                    f[y, x] = a.value
                lamp.show(f)
                data[i, j] = cam.grab(a.frames, latency=0.5)[CROP]
            print(f"exposure {e}: max {data[i].max():.0f}", flush=True)
    lamp.release()
    OUT.mkdir(parents=True, exist_ok=True)
    np.savez_compressed(OUT / "response.npz", data=data.astype(np.float16), sets=np.array(sets), exposures=np.array(exps))
    out = camcal_fit.fit_response(data[:, :, ::2, ::2], sets, exps)
    (OUT / "camera.json").write_text(json.dumps(out, indent=1))
    for c in "RGB":
        print(c, "exposure gains", {e: round(v, 2) for e, v in out[c]["exposure_gain"].items()})


def cmd_geometry(a) -> None:
    """Camera pose and lamp geometry from psf.npz and a photograph of the
    whole shade lit (taken now unless --photo gives one)."""
    import json
    import camcal_fit
    psf = np.load(OUT / "psf.npz")
    if a.photo:
        shade = np.asarray(Image.open(a.photo).convert("RGB"), np.float32)[CROP]
    else:
        lamp = Lamp(a.host, a.password)
        with Camera(a.camera) as cam:
            cam.lock(a.exposure)
            lamp.show(pattern(f"fill:{a.fill},{a.fill},{a.fill}"))
            shade = cam.grab(a.frames, latency=0.5)[CROP]
        lamp.release()
        save(shade, str(OUT / "shade.png"))
    g = camcal_fit.fit_geometry(psf["cells"], psf["images"], shade)
    (OUT / "geom.json").write_text(json.dumps(g, indent=1))
    for k, v in g.items():
        print(f"  {k:12s} {v:.4f}")


def cmd_fit(a) -> None:
    """The simulator's light profiles from compare datasets, written into
    src/sim/index.html. With --hold, those datasets are left out of the fit
    and scored against it - the honest measure of a change to the model."""
    import json
    import camcal_fit as cf
    g = json.loads((OUT / "geom.json").read_text())
    load = lambda names: [np.load(OUT / n, allow_pickle=True) for n in names]
    train, held = load(a.data), load(a.hold)
    shape = train[0]["photos"].shape[1:3]
    scene = cf.Scene(g, shape)

    def stack(sets):
        if not sets:
            return np.zeros((0, 256)), np.zeros((0, scene.idx.size))
        fr = np.concatenate([[np.frombuffer(b, np.uint8).reshape(H, W, 3) for b in d["frames"]] for d in sets])
        return cf.led_light(fr), np.concatenate([scene.pixels(d["photos"]) for d in sets])

    lt, yt = stack(train)
    lh, yh = stack(held)
    print(f"{len(lt)} frames to fit, {len(lh)} held out, {scene.idx.size} pixels each", flush=True)
    best = None
    for fall in [float(v) for v in a.falloff.split(",")]:
        p = cf.fit_profiles(scene, lt, yt, fall)
        et = cf.profile_error(scene, lt, yt, p)
        eh = cf.profile_error(scene, lh, yh, p) if len(lh) else et
        score = float(np.sqrt((eh ** 2).mean()))
        print(f"core falloff {fall}: fitted {np.sqrt((et ** 2).mean()):.3f}"
              + (f", held out {score:.3f} ({' '.join(f'{v:.2f}' for v in eh)})" if len(lh) else ""), flush=True)
        if best is None or score < best[0]:
            best = (score, p)
    model = cf.page_model(g, best[1])
    (OUT / "model.json").write_text(json.dumps(model))
    if not a.dry_run:
        # The storefront draws the same lamp (tools/wasm_check.py model compares).
        for page in ("src/sim/index.html", "store/site/lamp3d.js"):
            cf.splice(Path(__file__).resolve().parent.parent / page, model)
            print(f"{page} updated")
        print("rebuild the simulator")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--host", default="192.168.31.219")
    p.add_argument("--password", default="smartlamp")
    p.add_argument("--camera", default="/dev/video0")
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("shoot", help="show patterns and photograph each")
    s.add_argument("--pattern", action="append", required=True)
    s.add_argument("--exposure", type=int, default=15)
    s.add_argument("--frames", type=int, default=4)
    s.add_argument("--settle", type=float, default=0.1)
    s.add_argument("-o", "--output", default="shot.png")
    s.set_defaults(func=cmd_shoot)
    s = sub.add_parser("psf", help="single-LED HDR images for fitting the diffuser")
    s.add_argument("--rows", default="0,1,2,4,8,12,14,15")
    s.add_argument("--value", type=int, nargs=3, default=[40, 40, 40])
    s.add_argument("--exposures", default="4,18,100")
    s.add_argument("--batch", type=int, default=16)
    s.add_argument("-o", "--output", default="psf.npz")
    s.set_defaults(func=cmd_psf)
    s = sub.add_parser("tone", help="light per byte value, per channel, of the whole matrix")
    s.add_argument("--led", default="all", help="all, or x,y for one LED")
    s.add_argument("--values", default="1,2,3,4,5,6,8,12,16,24,32")
    s.add_argument("--exposures", default="160,56,18,8,4")
    s.add_argument("--frames", type=int, default=8)
    s.add_argument("--batch", type=int, default=17)
    s.add_argument("-o", "--output", default="tone.npz")
    s.set_defaults(func=cmd_tone)
    s = sub.add_parser("compare", help="photograph effects and put them beside the simulator's 3D view")
    s.add_argument("effect", nargs="+")
    s.add_argument("--sim", default="http://localhost:8266")
    s.add_argument("--brightness", type=int, default=40)
    s.add_argument("--warmup", type=float, default=3.0)
    s.add_argument("--exposures", default="4,18,100")
    s.add_argument("-o", "--output", default="compare.png")
    s.set_defaults(func=cmd_compare)
    s = sub.add_parser("response", help="fit the camera's response from LEDs whose light adds")
    s.add_argument("--leds", default="10,8;11,8;10,10", help="three LEDs facing the camera, x,y;x,y;x,y")
    s.add_argument("--value", type=int, nargs=3, default=[40, 40, 40])
    s.add_argument("--exposures", default="4,8,13,18,26,36,56,100,160")
    s.add_argument("--frames", type=int, default=6)
    s.set_defaults(func=cmd_response)
    s = sub.add_parser("geometry", help="fit the camera pose and the lamp's geometry")
    s.add_argument("--photo", help="a photograph of the lit shade instead of taking one")
    s.add_argument("--fill", type=int, default=20)
    s.add_argument("--exposure", type=int, default=26)
    s.add_argument("--frames", type=int, default=6)
    s.set_defaults(func=cmd_geometry)
    s = sub.add_parser("fit", help="fit the light profiles and write them into the simulator")
    s.add_argument("data", nargs="+", help="compare datasets in out/camcal, e.g. compare16.npz")
    s.add_argument("--hold", nargs="*", default=[], help="datasets to score the fit on instead")
    s.add_argument("--falloff", default="1.0,1.5,2.0")
    s.add_argument("--dry-run", action="store_true", help="write out/camcal/model.json only")
    s.set_defaults(func=cmd_fit)
    a = p.parse_args()
    a.func(a)


if __name__ == "__main__":
    sys.exit(main())
