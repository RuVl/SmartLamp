"""The fits behind tools/camcal.py: the camera's response, the camera's pose and
the lamp's geometry, and the light profiles the simulator renders with.

No camera and no lamp here - only the arrays the capture commands saved, so a
fit can be rerun and changed without touching the hardware.
"""

from __future__ import annotations

import json
import re
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.optimize import least_squares, nnls

# The photographs are crops of the camera's 1280 x 720 frame (camcal.CROP);
# the lens centre in crop coordinates.
CROP_ORIGIN = (500, 90)  # x, y of the crop's corner in the full frame
PP = np.array([640.0 - CROP_ORIGIN[0], 360.0 - CROP_ORIGIN[1]])
TAU = 2 * np.pi
COL = TAU / 16
ROW_PITCH = 10.0


def hats(r: np.ndarray, knots: np.ndarray) -> np.ndarray:
    """Piecewise-linear basis: r -> weights on the knots, two non-zero."""
    r = np.clip(r, knots[0], knots[-1] - 1e-6)
    i = np.searchsorted(knots, r, side="right") - 1
    t = (r - knots[i]) / (knots[i + 1] - knots[i])
    out = np.zeros(r.shape + (len(knots),), np.float32)
    np.put_along_axis(out, i[..., None], (1 - t)[..., None].astype(np.float32), -1)
    np.put_along_axis(out, (i + 1)[..., None], t[..., None].astype(np.float32), -1)
    return out


def second_difference(n: int) -> np.ndarray:
    d = np.zeros((n - 2, n))
    for i in range(n - 2):
        d[i, i:i + 3] = [1, -2, 1]
    return d


# ------------------------------------------------------------ camera response --
def fit_response(data: np.ndarray, sets: list[str], exposures: list[int]) -> dict:
    """The camera's pixel value -> linear light, per channel, and the gain of
    each exposure relative to the first.

    data[e, s] is the photograph at exposure e of LED set s ("" is all dark,
    "AB" is LEDs A and B together). Light adds: AB - dark = (A - dark) +
    (B - dark) in linear units, which fixes the curve's shape without
    trusting the exposure numbers. Successive exposures then give their
    ratio, and the ratios tighten the curve in turn."""
    knots = np.arange(0, 257, 8.0)
    nk = len(knots)
    basis = lambda v: hats(np.clip(v, 0, 255.999).ravel(), knots).astype(np.float64)
    idx = {s: i for i, s in enumerate(sets)}
    rng = np.random.default_rng(1)
    thin = lambda m, n: m[rng.choice(len(m), n, replace=False)] if len(m) > n else m
    smooth = second_difference(nk)
    pin0 = np.eye(nk)[0]
    pin1 = np.eye(nk)[16]  # value 128 is 1 by definition
    big = 1e4
    out = {}
    for ch, name in enumerate("RGB"):
        sup = []
        for e in range(len(exposures)):
            img = data[e, :, ..., ch].reshape(len(sets), -1)
            for comp in [s for s in sets if len(s) > 1]:
                parts = [img[idx[c]] for c in comp]
                every = np.stack([img[idx[comp]], img[0]] + parts)
                ok = (every.max(0) < 248) & (img[idx[comp]] - img[0] > 4)
                m = basis(img[idx[comp]][ok]) + (len(comp) - 1) * basis(img[0][ok])
                for p in parts:
                    m -= basis(p[ok])
                sup.append(m)
        sup = thin(np.vstack(sup), 40000)

        def solve(rows):
            a = np.vstack([rows, 30 * smooth, big * pin0, big * pin1])
            b = np.concatenate([np.zeros(len(rows) + nk - 2), [0, big]])
            return np.linalg.lstsq(a, b, rcond=None)[0]

        g = solve(sup)
        for _ in range(4):
            lin = lambda v: np.interp(v, knots, g)
            ratios, rows = [], []
            for i in range(len(exposures) - 1):
                a_ = data[i, 1:, ..., ch].ravel()
                b_ = data[i + 1, 1:, ..., ch].ravel()
                da = np.broadcast_to(data[i, 0, ..., ch], data[i, 1:, ..., ch].shape).ravel()
                db = np.broadcast_to(data[i + 1, 0, ..., ch], data[i, 1:, ..., ch].shape).ravel()
                ok = (b_ < 248) & (a_ > 6)
                r = float(np.median((lin(b_[ok]) - lin(db[ok])) / (lin(a_[ok]) - lin(da[ok]))))
                ratios.append(r)
                m = basis(b_[ok]) - basis(db[ok]) - r * (basis(a_[ok]) - basis(da[ok]))
                rows.append(thin(m, 4000) / r)
            g = solve(np.vstack([sup] + rows))
        gains = np.cumprod([1.0] + ratios)
        out[name] = {"knots": knots.tolist(), "g": g.tolist(),
                     "exposure_gain": {str(e): float(v) for e, v in zip(exposures, gains)}}
    return out


# ------------------------------------------------------------------ geometry --
def rotation(yaw: float, pitch: float, roll: float) -> np.ndarray:
    """World -> camera. World: the lamp's axis is y, the camera stands on +z."""
    cy, sy, cp, sp, cr, sr = np.cos(yaw), np.sin(yaw), np.cos(pitch), np.sin(pitch), np.cos(roll), np.sin(roll)
    rz = np.array([[cr, -sr, 0], [sr, cr, 0], [0, 0, 1]])
    rx = np.array([[1, 0, 0], [0, cp, -sp], [0, sp, cp]])
    ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    return rz @ rx @ ry


class View:
    """The calibration camera: at (0, hc, D), turned by yaw, pitch, roll, focal
    length f in pixels."""

    def __init__(self, g: dict):
        self.g = g
        self.rot = rotation(g["yaw"], g["pitch"], g["roll"])
        self.eye = np.array([0.0, g["hc"], g["D"]])

    def project(self, p: np.ndarray):
        q = (p - self.eye) @ self.rot.T
        return PP[0] + self.g["f"] * q[..., 0] / -q[..., 2], PP[1] - self.g["f"] * q[..., 1] / -q[..., 2]

    def rays(self, u: np.ndarray, v: np.ndarray) -> np.ndarray:
        d = np.stack([(u - PP[0]) / self.g["f"], -(v - PP[1]) / self.g["f"], -np.ones_like(u)], -1) @ self.rot
        return d / np.linalg.norm(d, axis=-1, keepdims=True)

    def hit(self, d: np.ndarray, radius: float):
        """Near hit of the rays with a cylinder round the axis: mask, points."""
        c = self.eye
        a = d[:, 0] ** 2 + d[:, 2] ** 2
        b = 2 * (c[0] * d[:, 0] + c[2] * d[:, 2])
        disc = b * b - 4 * a * (c[0] ** 2 + c[2] ** 2 - radius ** 2)
        ok = disc > 0
        t = (-b - np.sqrt(np.where(ok, disc, 0))) / (2 * a)
        return ok, c + t[:, None] * d


def centroids(images: np.ndarray) -> np.ndarray:
    """Per single-LED photograph: the centre of its brightest part, and its peak."""
    ys, xs = np.mgrid[:images.shape[1], :images.shape[2]]
    out = []
    for im in images:
        lum = np.clip(np.nan_to_num(im.astype(np.float32)).sum(-1), 0, None)
        w = lum * (lum > 0.3 * lum.max())
        out.append(((w * xs).sum() / w.sum(), (w * ys).sum() / w.sum(), lum.max()))
    return np.array(out)


def silhouette(img: np.ndarray, step: int = 6):
    """Edges of the lit shade in a photograph: per row its left and right edge
    (steepest rise and fall), and the rows of its top and bottom."""
    lum = img.astype(np.float64).sum(-1) if img.ndim == 3 else img.astype(np.float64)
    h, w = lum.shape
    cols = lum.mean(0)
    lit = np.where(cols > cols.min() + 0.3 * (cols.max() - cols.min()))[0]
    centre = int(lit.mean())
    def grad(a):
        # smoothed slope, with the ends - where the smoothing runs off the
        # picture - left out
        g = np.diff(np.convolve(a, np.ones(3) / 3, mode="same"))
        g[:3] = g[-3:] = 0
        return g

    col = lum[:, max(centre - 50, 0):centre + 50].mean(1)
    gy = grad(col)
    # The steepest step near each end of the lit part - not the steepest
    # overall, which is where the matrix itself ends, inside the shade.
    rows_lit = np.where(col > col.min() + 0.12 * (col.max() - col.min()))[0]
    y0, y1 = rows_lit[0], rows_lit[-1]
    reach = max(int(0.08 * (y1 - y0)), 4)
    a, b = max(y0 - reach, 0), y0 + reach
    top = a + int(np.argmax(gy[a:b])) + 0.5
    a, b = y1 - reach, min(y1 + reach, len(gy))
    bottom = a + int(np.argmin(gy[a:b])) + 0.5
    rows = []
    # the sides away from the ends, where the rim and the lid blur them
    margin = int(0.08 * (bottom - top))
    for y in range(int(top) + margin, int(bottom) - margin, step):
        g = grad(lum[y])
        rows.append((y, int(np.argmax(g[:centre])) + 0.5, centre + int(np.argmin(g[centre:])) + 0.5))
    return np.array(rows), top, bottom


def fit_geometry(cells: np.ndarray, images: np.ndarray, shade_photo: np.ndarray) -> dict:
    """Camera pose and lamp geometry from single-LED photographs and one of the
    whole shade lit. The LEDs' centres pin the matrix (its radius, the first
    column's angle, the first row's height); the shade's outline pins the
    tube's radius and ends. Column pitch is a sixteenth of a turn, row pitch
    10 mm."""
    cent = centroids(images)
    front = cent[:, 2] > 0.15 * cent[:, 2].max()
    edges, top, bottom = silhouette(shade_photo)
    # Start with the brightest column facing the camera.
    xb = cells[np.argmax(cent[:, 2]), 0]
    names = ["D", "hc", "pitch", "roll", "th0", "rc", "z0", "yaw", "R", "f"]
    q0 = [400, 150, 0.25, 0.0, -COL * xb, 27, -10, 0.0, 50, 900]

    def resid(q):
        g = dict(zip(names, q))
        view = View(g)
        th = g["th0"] + COL * cells[front, 0]
        z = g["z0"] + ROW_PITCH * cells[front, 1]
        u, v = view.project(np.stack([g["rc"] * np.sin(th), z, g["rc"] * np.cos(th)], -1))
        out = [u - cent[front, 0], v - cent[front, 1]]
        for side in (1, 2):
            d = view.rays(edges[:, side], edges[:, 0].astype(float))
            # the outline's rays graze the tube: their distance from the axis is R
            dist = np.abs(view.eye[0] * d[:, 2] - view.eye[2] * d[:, 0]) / np.hypot(d[:, 0], d[:, 2])
            out.append((dist - g["R"]) * g["f"] / g["D"])
        return np.concatenate(out)

    lo = [150, -300, -1, -1, -2 * TAU, 15, -60, -0.8, 30, 400]
    hi = [2000, 500, 1, 1, 2 * TAU, 45, 60, 0.8, 90, 2000]
    r = least_squares(resid, q0, bounds=(lo, hi), x_scale=[50, 20, 0.05, 0.02, 0.05, 1, 2, 0.02, 2, 50])
    g = dict(zip(names, map(float, r.x)))
    view = View(g)

    # the image column the lamp's axis stands on
    axis_u = float(view.project(np.array([0.0, g["z0"] + 7.5 * ROW_PITCH, 0.0]))[0])

    def height(v):  # where the ray at image row v, on the axis's column, meets the tube
        ok, p = view.hit(view.rays(np.array([axis_u]), np.array([v])), g["R"])
        return float(p[0, 1])

    g["shade_top"], g["shade_bottom"] = height(top), height(bottom)
    g["rms_px"] = float(np.sqrt((r.fun ** 2).mean()))
    return g


# ------------------------------------------------------------------ profiles --
# How the strip turns a byte into light, as the page's level() and the
# firmware's core::toStrip() have it (measured with camcal.py tone).
LOW = {0: [0, 0.14, 0.86], 1: [0, 0.27, 1.03], 2: [0, 0.2, 1.0]}
LOSS = [1.2, 1.0, 1.0]
# The camera's summed channels per unit of each LED colour: fitted once, and
# only the balance between frames of different colours depends on it.
CAMERA_SEES = np.array([1.3, 1.0, 2.3])


def led_light(frames: np.ndarray) -> np.ndarray:
    """(n, 16, 16, 3) bytes -> (n, 256) light the camera sees, cell y * 16 + x."""
    f = frames.astype(np.float64)
    out = 0
    for c in range(3):
        v = np.maximum(0, f[..., c] - LOSS[c])
        if c in LOW:
            for k in (1, 2):
                v = np.where(f[..., c] == k, LOW[c][k], v)
        out = out + CAMERA_SEES[c] * np.where(f[..., c] == 0, 0, v) / 255
    return out.reshape(len(frames), 256)


KD = np.array([0, 2, 4, 6, 8, 10, 12, 14, 17, 20, 24, 28, 33, 39, 46, 54, 64, 76, 90, 106, 124, 144, 165.0])
KC = np.array([0, 1, 2, 3, 4, 5, 6, 7.5, 9, 11, 13.5, 16.5, 20, 24.0])
HALO_STRETCH = 1.25


class Scene:
    """The shade's visible pixels and, for each, every LED's halo and core
    basis - built once, used for every frame."""

    def __init__(self, g: dict, shape: tuple[int, int], step: int = 4):
        view = View(g)
        h, w = shape
        vv, uu = np.mgrid[0:h:step, 0:w:step]
        d = view.rays(uu.ravel().astype(float), vv.ravel().astype(float))
        ok, p = view.hit(d, g["R"])
        phi = np.arctan2(p[:, 0], p[:, 2])
        slant = -(np.stack([np.sin(phi), 0 * phi, np.cos(phi)], -1) * d).sum(-1)
        z = p[:, 1]
        vis = ok & (slant > 0.15) & (z > g["shade_bottom"] + 2) & (z < g["shade_top"] - 2)
        self.idx, self.step, self.shape = np.where(vis)[0], step, shape
        p, d, phi, z = p[vis], d[vis], phi[vis], z[vis]
        x, y = np.arange(256) % 16, np.arange(256) // 16
        th = g["th0"] + COL * x
        zl = g["z0"] + ROW_PITCH * y
        # halo: on the shade, by distance from the LED's point straight out
        ds = g["R"] * np.angle(np.exp(1j * (phi[None] - th[:, None]))) / HALO_STRETCH
        self.halo = hats(np.hypot(ds, z[None] - zl[:, None]), KD)
        # core: by the LED's distance from the line of sight
        leds = np.stack([g["rc"] * np.sin(th), zl, g["rc"] * np.cos(th)], -1)
        normals = np.stack([np.sin(th), 0 * th, np.cos(th)], -1)
        v = leds[:, None, :] - p[None]
        rho = np.linalg.norm(v - (v * d[None]).sum(-1)[..., None] * d[None], axis=-1)
        self.facing = np.clip(-(normals[:, None, :] * d[None]).sum(-1), 0, 1)
        self.core = hats(rho, KC) * ((self.facing > 0) & (rho < KC[-1]))[..., None]
        self.zknots = np.linspace(g["shade_bottom"], g["shade_top"], 12)
        self.zbasis = hats(z, self.zknots)
        self.g = g

    def pixels(self, photos: np.ndarray) -> np.ndarray:
        s = self.step
        flat = np.nan_to_num(photos.astype(np.float32))[:, ::s, ::s].reshape(len(photos), -1, 3)
        return flat[:, self.idx].sum(-1)

    def designs(self, light: np.ndarray, fall: float):
        n = self.halo.shape[1]
        hd = np.tensordot(light, self.halo.reshape(256, -1), 1).reshape(len(light), n, len(KD))
        cd = np.tensordot(light, (self.core * (self.facing ** fall)[..., None]).reshape(256, -1), 1)
        return hd, cd.reshape(len(light), n, len(KC))


def weights(y: np.ndarray) -> np.ndarray:
    """Between absolute and relative error; every frame counts the same."""
    w = 1 / np.sqrt(np.maximum(y, 0) + 0.05 * np.maximum(y.mean(1, keepdims=True), 0) + 1e-4)
    return w / np.sqrt(((y * w) ** 2).sum(1, keepdims=True))


def fit_profiles(scene: Scene, light: np.ndarray, y: np.ndarray, fall: float, iters: int = 5) -> dict:
    """Halo(rho) x shade(z) + core(rho) x facing^fall, both kernels falling
    with distance, to frames whose LED light and photographs are given. Each
    frame gets its own overall scale - the camera's gain drifts a little."""
    w = weights(y)
    hd, cd = scene.designs(light, fall)
    ud, uc = np.triu(np.ones((len(KD),) * 2)), np.triu(np.ones((len(KC),) * 2))
    nz = len(scene.zknots)
    shade = np.ones(nz)
    amp = np.ones(len(light))
    for _ in range(iters):
        az = scene.zbasis @ shade
        # monotone kernels: solve for the non-negative steps down
        m = np.concatenate([(hd * az[None, :, None]) @ ud, cd @ uc], -1) * amp[:, None, None]
        steps, _ = nnls((m * w[..., None]).reshape(-1, m.shape[-1]), (y * w).ravel())
        halo, core = ud @ steps[:len(KD)], uc @ steps[len(KD):]
        hh, cc = hd @ halo, cd @ core
        a = hh[..., None] * scene.zbasis[None] * amp[:, None, None]
        shade, _ = nnls((a * w[..., None]).reshape(-1, nz), ((y - cc * amp[:, None]) * w).ravel())
        shade /= shade.max()
        pred = hh * (scene.zbasis @ shade)[None] + cc
        amp = (pred * y * w * w).sum(1) / (pred * pred * w * w).sum(1)
        amp /= np.median(amp)
    return {"halo": halo, "core": core, "shade": shade, "fall": fall, "amp": amp}


def profile_error(scene: Scene, light: np.ndarray, y: np.ndarray, p: dict) -> np.ndarray:
    """Per frame: weighted relative error, the frame's scale fitted."""
    w = weights(y)
    hd, cd = scene.designs(light, p["fall"])
    pred = (hd @ p["halo"]) * (scene.zbasis @ p["shade"])[None] + cd @ p["core"]
    amp = (pred * y * w * w).sum(1) / (pred * pred * w * w).sum(1)
    return np.sqrt((((pred * amp[:, None] - y) * w) ** 2).sum(1) / ((y * w) ** 2).sum(1))


def page_model(g: dict, p: dict) -> dict:
    """The fit in the page's form: tables at fixed steps, gently smoothed -
    the fit's knots leave corners that show as rings round a single LED; the
    smoothing costs under 1 % of error."""

    def table(knots, v, step, sigma):
        r = np.arange(0, knots[-1] + step / 2, step)
        t = np.interp(r, knots, v)
        pad = int(4 * sigma / step) + 1
        t = gaussian_filter1d(np.concatenate([t[1:pad + 1][::-1], t]), sigma / step, mode="nearest")[pad:]
        return np.minimum.accumulate(t)

    halo = table(KD, p["halo"], 1.0, 6.0)
    core = table(KC, p["core"], 0.25, 1.5)
    unit = halo[0]
    halo, core = halo / unit, core / unit
    halo[-1] = core[-1] = 0
    height = g["shade_top"] - g["shade_bottom"]
    zs = np.arange(0, height + 1e-9, 2.0)
    return {
        "halo": [round(float(v), 5) for v in halo],
        "core": [round(float(v), 4) for v in core],
        "shade": [round(float(v), 3) for v in np.interp(zs, scene_z(g), p["shade"])],
        "haloStretch": HALO_STRETCH,
        "coreFalloff": p["fall"],
        "ledRadius": round(g["rc"], 1),
        "shadeRadius": round(g["R"], 1),
        "row0": round(g["z0"] - g["shade_bottom"], 1),
        "shadeHeight": round(height, 1),
    }


def scene_z(g: dict) -> np.ndarray:
    """The shade profile's knots, measured from the shade's bottom."""
    return np.linspace(0, g["shade_top"] - g["shade_bottom"], 12)


def splice(page: Path, model: dict) -> None:
    """Write the model into a page that draws the lamp, between its markers."""
    text = page.read_text()
    new, n = re.subn(r"/\*camcal:model\*/.*?/\*camcal:end\*/",
                     lambda _: "/*camcal:model*/" + json.dumps(model) + "/*camcal:end*/", text, flags=re.S)
    if n != 1:
        raise SystemExit(f"{page}: no /*camcal:model*/ ... /*camcal:end*/ block")
    page.write_text(new)
