#!/usr/bin/env python3
"""Checks the storefront's live previews (tools/wasm.py, store/site/preview.js,
store/site/lamp3d.js).

  python3 tools/wasm_check.py frames     # the same frames as the host renderer?
  python3 tools/wasm_check.py model      # the same lamp as in the simulator?
  python3 tools/wasm_check.py serve      # a page to look at: http://localhost:8267
  uv run --no-project --with playwright --with pillow tools/wasm_check.py browser

`frames` needs node. It plays every effect in WebAssembly and in the host
renderer behind tools/preview.py ([env:preview]) with the same seed, params,
clock, text and brightness, ten seconds each (--seconds): at the defaults, over a New Year's
midnight, and twice with every param set at random. The previews run
interleaved, as cards of one page do. Frames must be equal byte for byte. It
prints the module's size and the time of a frame as well.

`browser` needs a Chromium that Playwright has installed, a GPU and, for the
simulator's three.js, the internet. It draws the same frames with lamp3d.js and
with the simulator's own page and compares the pictures (they go to
out/wasm_check.png: simulator, WebGL, fallback), then counts the frames a second
each card gets on a phone's and a desktop's window with the processor slowed
down six times. A phone's GPU it cannot imitate.

`serve` shows src/wasm/test.html, which is not part of the storefront.
"""

import argparse
import calendar
import gzip
import http.server
import json
import os
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import wasm  # noqa: E402

ROOT = wasm.ROOT
HOST = os.path.join(ROOT, ".pio", "build", "preview", "program")
FRAME = 16 * 16 * 3
FPS = 60


def random_value(rng, p):
    lo, hi = p["min"], p["max"]
    kind = p["kind"]
    if kind == "color":
        return f"#{rng.randrange(1 << 24):06x}"
    if kind == "range":
        a, b = sorted((rng.randint(lo, hi), rng.randint(lo, hi)))
        return f"{a}..{b}"
    if kind == "joystick":
        return f"{rng.randint(-100, 100)},{rng.randint(-100, 100)}"
    return str(rng.randint(lo, hi))


def cases(effect):
    """(what, seed, params, presses, text, time, brightness) of each run."""
    rng = random.Random(effect["name"])
    buttons = [p["key"] for p in effect["params"] if p["kind"] == "button"]
    presses = [(key, at) for at in (1.0, 3.3, 3.4) for key in buttons]
    values = [p for p in effect["params"] if p["kind"] not in ("button", "text")]
    yield "умолчания", 1, {}, [], "Привет!", None, None
    yield "Новый год", 70001, {}, presses, "С Новым годом!", "2026-12-31 23:59:52", 50
    for n, brightness in ((1, None), (2, 7)):
        yield (f"случайные {n}", rng.randrange(1 << 32), {p["key"]: random_value(rng, p) for p in values},
               presses, "Ёлка 42 & Co", f"2026-0{rng.randint(1, 9)}-15 {rng.randint(0, 23)}:59:55", brightness)


def unix_ms(text):
    date, clock = text.split()
    return calendar.timegm((*map(int, date.split("-")), *map(int, clock.split(":")))) * 1000


def host_frames(job, out, seconds):
    cmd = [HOST, "--effect", job["effect"], "--seconds", str(seconds), "--fps", str(FPS), "--seed", str(job["seed"]),
           "--text", job["text"], "--out", out]
    if job["timeText"]:
        cmd += ["--time", job["timeText"]]
    if job["brightness"] is not None:
        cmd += ["--brightness", str(job["brightness"])]
    for key, value in job["sets"].items():
        cmd += ["--set", f"{key}={value}"]
    for key, ms in job["presses"]:
        cmd += ["--set", f"{key}=press@{ms / 1000}"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(r.stderr)


def difference(a, b):
    """First differing frame, the largest difference of a byte, the share of bytes that differ."""
    first = next(i for i in range(len(a)) if a[i] != b[i]) // FRAME
    deltas = [abs(x - y) for x, y in zip(a, b) if x != y]
    return first, max(deltas), len(deltas) / len(a)


def check_frames(module, seconds):
    subprocess.run(["pio", "run", "-e", "preview", "-s"], cwd=ROOT, check=True)
    effects = [json.loads(line) for line in
               subprocess.run([HOST, "--list"], capture_output=True, text=True, check=True).stdout.splitlines()]
    # Not in /tmp, which may be memory: two minutes of every effect is 2 GB.
    os.makedirs(os.path.join(ROOT, "out"), exist_ok=True)
    with tempfile.TemporaryDirectory(dir=os.path.join(ROOT, "out")) as tmp:
        jobs = []
        for e in effects:
            for what, seed, sets, presses, text, time, brightness in cases(e):
                jobs.append({"effect": e["name"], "what": what, "seed": seed, "sets": sets,
                             "presses": [(k, at * 1000) for k, at in presses], "text": text, "timeText": time,
                             "time": time and unix_ms(time), "brightness": brightness, "frames": seconds * FPS,
                             "out": os.path.join(tmp, f"{len(jobs)}.rgb")})
        jobs_file = os.path.join(tmp, "jobs.json")
        with open(jobs_file, "w") as f:
            json.dump(jobs, f)
        r = subprocess.run(["node", os.path.join(ROOT, "src", "wasm", "frames.mjs"), module, jobs_file],
                           capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(r.stderr)
        report = json.loads(r.stdout)
        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(lambda j: host_frames(j, j["out"] + ".host", seconds), jobs))
        bad = 0
        for job in jobs:
            with open(job["out"], "rb") as f, open(job["out"] + ".host", "rb") as g:
                ours, host = f.read(), g.read()
            if ours == host:
                continue
            bad += 1
            if len(ours) != len(host):
                print(f"  {job['effect']}, {job['what']}: {len(ours)} B against {len(host)}")
                continue
            first, worst, share = difference(ours, host)
            print(f"  {job['effect']}, {job['what']}: from frame {first}, up to {worst} levels, {share:.2%} of bytes")

    names = [(e["name"], [{k: p[k] for k in ("key", "label", "kind", "min", "max", "def")} for p in e["params"]])
             for e in effects]
    listed = [(e["name"], [{k: p[k] for k in ("key", "label", "kind", "min", "max", "def")} for p in e["params"]])
              for e in report["effects"]]
    if names != listed:
        bad += 1
        print("  the catalogue differs from preview --list")
    print(f"{len(effects)} effects, {len(jobs)} runs of {seconds * FPS} frames: "
          f"{len(jobs) - bad} equal byte for byte, {bad} not")
    with open(module, "rb") as f:
        data = f.read()
    print(f"preview.wasm: {len(data)} B, gzip {len(gzip.compress(data, 9, mtime=0))} B")
    bench = sorted(report["bench"].items(), key=lambda kv: -kv[1])
    print(f"a frame: median {bench[len(bench) // 2][1]:.1f} us, slowest "
          + ", ".join(f"{name} {us:.1f} us" for name, us in bench[:4]))
    return bad == 0


def check_model():
    """lamp3d.js and the simulator's page carry a copy each of the measured lamp
    and of the numbers its lid is estimated with."""
    def block(path):
        with open(os.path.join(ROOT, path)) as f:
            text = f.read()
        lid = dict(re.findall(r"const (LID_(?:LEVEL|REACH|SPREAD|RIM)) = ([\d.]+);", text))
        return json.loads(re.search(r"/\*camcal:model\*/(.*?)/\*camcal:end\*/", text, re.S).group(1)), lid
    ours = block("store/site/lamp3d.js")
    same = ours == block("src/sim/index.html") and len(ours[1]) == 4
    print("the lamp's model: " + ("same as in the simulator" if same else
                                  "store/site/lamp3d.js and src/sim/index.html DIFFER; copy the camcal:model block and the LID_ numbers"))
    return same


class Handler(http.server.SimpleHTTPRequestHandler):
    FILES = {"/": "src/wasm/test.html", "/preview.wasm": "out/store/preview.wasm"}

    def translate_path(self, path):
        path = path.split("?")[0].split("#")[0]
        name = self.FILES.get(path) or "store/site/" + os.path.basename(path)
        return os.path.join(ROOT, name)

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, *args):
        pass


def server(port):
    return http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)


# ---------------------------------------------------------------- browser ----
GPU = ["--use-angle=vulkan", "--enable-features=Vulkan", "--ignore-gpu-blocklist"]
SHOWN = ["Белый свет", "Огонь", "Океан", "Светлячки", "Гирлянда", "Шум 3D"]
TAKE_FRAMES = """names => names.map(name => {
    const view = lib.create(lib.effects().find(e => e.name === name).id, {seed: 3, time: 1767616496000});
    view.skip(9000);
    const pixels = [...view.pixels];
    view.free();
    return pixels;
})"""
DRAW = """([pixels, mode]) => {
    document.getElementById('shot')?.remove();
    const canvas = document.createElement('canvas');
    canvas.id = 'shot';
    canvas.style = 'position: fixed; left: 0; top: 0; width: 420px; height: 520px; z-index: 9';
    document.body.append(canvas);
    mountLamp(canvas, {mode}).draw(new Uint8Array(pixels));
}"""


def simulator_page(browser):
    """The simulator's page without the simulator: it is sent frames by hand."""
    state = json.dumps({"categories": [], "effect": "", "category": "", "brightness": 50, "limit": 3000,
                        "params": [], "text": "", "clock": ""})
    with open(os.path.join(ROOT, "src/sim/index.html")) as f:
        html = f.read()

    def answer(route):
        path = route.request.url.split(".test", 1)[1]
        if path == "/":
            route.fulfill(body=html, content_type="text/html")
        elif path == "/api/state":
            route.fulfill(body=state, content_type="application/json")
        else:
            route.fulfill(status=204)

    page = browser.new_page(viewport={"width": 1280, "height": 1100})
    page.route("http://sim.test/**", answer)
    page.goto("http://sim.test/")
    page.wait_for_selector("#view canvas", timeout=30000)
    page.evaluate("document.getElementById('reset').style.display = 'none'")
    return page


def compare_pictures(browser, url):
    from io import BytesIO

    from PIL import Image, ImageChops

    def shot(page, what):
        page.wait_for_timeout(600)
        im = Image.open(BytesIO(page.locator(what).screenshot())).convert("RGB")
        return im.crop((0, 0, 420, 520))

    ours = browser.new_page(viewport={"width": 1280, "height": 1100})
    ours.goto(url + "?cards=0")
    ours.wait_for_function("() => !!window.mountLamp")
    frames = ours.evaluate(TAKE_FRAMES, SHOWN)
    sim = simulator_page(browser)
    sheet = Image.new("RGB", (3 * 420, 520 * len(SHOWN)))
    ok = True
    for row, (name, pixels) in enumerate(zip(SHOWN, frames)):
        sim.evaluate("hex => simShowFrame(hex)", bytes(pixels).hex())
        reference = shot(sim, "#view canvas")
        sheet.paste(reference, (0, row * 520))
        line = f"  {name}:"
        for column, (mode, limit) in enumerate((("auto", 0.2), ("2d", 4)), 1):
            ours.evaluate(DRAW, [pixels, mode])
            picture = shot(ours, "#shot")
            sheet.paste(picture, (column * 420, row * 520))
            counts = ImageChops.difference(reference, picture).histogram()
            total = 420 * 520 * 3
            mean = sum((i % 256) * n for i, n in enumerate(counts)) / total
            ok = ok and mean < limit
            line += f" {'WebGL' if mode == 'auto' else 'fallback'} differs by {mean:.2f} levels on average;"
        print(line.rstrip(";"))
    sheet.save(os.path.join(ROOT, "out", "wasm_check.png"))
    return ok


def measure_cards(browser, url):
    for window, ratio in (((412, 915), 2.6), ((1280, 1100), 1)):
        for mode in ("", "&2d"):
            context = browser.new_context(viewport={"width": window[0], "height": window[1]}, device_scale_factor=ratio)
            page = context.new_page()
            page.goto(url + "?big=0" + mode)
            context.new_cdp_session(page).send("Emulation.setCPUThrottlingRate", {"rate": 6})
            page.wait_for_timeout(9000)
            f = page.evaluate("window.figures")
            print(f"  {window[0]}x{window[1]}, {'fallback' if mode else 'WebGL'}, processor 6x slower: {f['cards']} cards "
                  f"at {f['perCard']:.0f} frames/s each, the page at {f['page']:.0f}")
            context.close()


def check_browser():
    import glob
    import threading

    from playwright.sync_api import sync_playwright

    if not os.path.exists(wasm.OUT):
        wasm.build()
    http_server = server(0)
    threading.Thread(target=http_server.serve_forever, daemon=True).start()
    url = f"http://localhost:{http_server.server_port}/"
    found = sorted(glob.glob(os.path.expanduser("~/.cache/ms-playwright/chromium-*/chrome-linux*/chrome")))
    with sync_playwright() as p:
        browser = p.chromium.launch(executable_path=found[-1] if found else None, args=GPU)
        try:
            ok = compare_pictures(browser, url)
            measure_cards(browser, url)
        finally:
            browser.close()
            http_server.shutdown()
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("frames", help="compare the frames with the host renderer's")
    f.add_argument("--wasm", help="a built module; built afresh by default")
    f.add_argument("--seconds", type=int, default=10, help="of each run; more finds what happens rarely")
    sub.add_parser("model", help="compare the lamp's model with the simulator's")
    sub.add_parser("browser", help="compare the picture with the simulator's, count frames a second")
    s = sub.add_parser("serve", help="serve the test page")
    s.add_argument("--port", type=int, default=8267)
    a = ap.parse_args()
    if a.cmd == "frames":
        ok = check_frames(os.path.abspath(a.wasm) if a.wasm else wasm.build(), a.seconds)
    elif a.cmd == "model":
        ok = check_model()
    elif a.cmd == "browser":
        ok = check_browser()
    else:
        print(f"http://localhost:{a.port}")
        server(a.port).serve_forever()
        ok = True
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
