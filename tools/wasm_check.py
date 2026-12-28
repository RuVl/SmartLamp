#!/usr/bin/env python3
"""Checks the storefront's live previews (tools/wasm.py, store/site/preview.js,
store/site/lamp3d.js).

  python3 tools/wasm_check.py frames     # the same frames as the host renderer?
  python3 tools/wasm_check.py model      # the same lamp as in the simulator?
  python3 tools/wasm_check.py serve      # a page to look at: http://localhost:8267

`frames` needs node. It plays every effect in WebAssembly and in the host
renderer behind tools/preview.py ([env:preview]) with the same seed, params,
clock, text and brightness, ten seconds each (--seconds): at the defaults, over a New Year's
midnight, and twice with every param set at random. The previews run
interleaved, as cards of one page do. Frames must be equal byte for byte. It
prints the module's size and the time of a frame as well.

`serve` shows src/wasm/test.html, which is not part of the storefront.
"""

import argparse
import calendar
import functools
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
    """lamp3d.js and the simulator's page carry a copy each of the measured lamp."""
    def block(path):
        with open(os.path.join(ROOT, path)) as f:
            return re.search(r"/\*camcal:model\*/(.*?)/\*camcal:end\*/", f.read(), re.S).group(1)
    same = json.loads(block("src/sim/index.html")) == json.loads(block("store/site/lamp3d.js"))
    print("the lamp's model: " + ("same as in the simulator" if same else
                                  "store/site/lamp3d.js and src/sim/index.html DIFFER; copy the camcal:model block"))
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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("frames", help="compare the frames with the host renderer's")
    f.add_argument("--wasm", help="a built module; built afresh by default")
    f.add_argument("--seconds", type=int, default=10, help="of each run; more finds what happens rarely")
    sub.add_parser("model", help="compare the lamp's model with the simulator's")
    s = sub.add_parser("serve", help="serve the test page")
    s.add_argument("--port", type=int, default=8267)
    a = ap.parse_args()
    if a.cmd == "frames":
        ok = check_frames(os.path.abspath(a.wasm) if a.wasm else wasm.build(), a.seconds)
    elif a.cmd == "model":
        ok = check_model()
    else:
        print(f"http://localhost:{a.port}")
        http.server.ThreadingHTTPServer(("127.0.0.1", a.port), functools.partial(Handler)).serve_forever()
        ok = True
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
