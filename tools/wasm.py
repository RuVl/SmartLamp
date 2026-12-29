#!/usr/bin/env python3
"""Builds the storefront's live previews: src/core, src/effects, store/community
and src/wasm as one WebAssembly module, `preview.wasm`, for store/site/preview.js.

  python3 tools/wasm.py build [--out out/store/preview.wasm]
  python3 tools/wasm.py fetch          # only the toolchain, for a CI cache step

The compiler is wasi-sdk, one archive pinned by version and SHA-256, unpacked
once into ~/.cache/smartlamp-tools (or $SMARTLAMP_TOOLS); nothing is installed
into the system. In CI cache that directory with the key `wasi-sdk-35`.
FastLED comes from the PlatformIO library directory, the version platformio.ini
pins; without it `pio pkg install -e preview` is run first.

The result has no imports and does not depend on where or when it was built:
the same sources give the same bytes.

Checks against the host renderer and the browser: tools/wasm_check.py.
"""

import argparse
import fcntl
import glob
import gzip
import hashlib
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CACHE = os.environ.get("SMARTLAMP_TOOLS") or os.path.expanduser("~/.cache/smartlamp-tools")
OUT = os.path.join(ROOT, "out", "store", "preview.wasm")

SDK_VERSION = "35"
SDK_URL = "https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-{v}/{name}.tar.gz"
SDK_SHA256 = {
    "x86_64-linux": "92848e3c1e3ba924d88489232ab916af7e7ff143ae9dd5f0e437ee0ba4e88d72",
    "arm64-linux": "9f80f1cf1a9fcbcd205a9ac1f0a73b3e979b1f21a91838969429a4fd6401c76d",
    "x86_64-macos": "6499bc021cfe4d9130505ea54e3fa2334c994db8839051fb400eefbbe55f3b52",
    "arm64-macos": "257b6c4cf1fa06006418c59e7c53a5ccf7d7020a8f18698ddef5550c17db3109",
}

# The parts of FastLED that effects use. The rest of the library is drivers and
# containers that want threads and a console.
FASTLED = ["colorpalettes.cpp", "crgb.cpp", "hsv2rgb.cpp", "lib8tion.cpp", "noise.cpp", "power_mgt.cpp",
           "fl/blur.cpp", "fl/colorutils.cpp", "fl/fill.cpp"]

FLAGS = [
    "--target=wasm32-wasip1", "-std=gnu++17", "-O2",
    "-fno-exceptions", "-fno-rtti", "-ffunction-sections", "-fdata-sections",
    # The lamp and the host renderer round after every operation; so must this.
    "-ffp-contract=off",
    # Effects are never destroyed at exit: the page just goes away.
    "-fno-c++-static-destructors",
    "-DMATRIX_WIDTH=16", "-DMATRIX_HEIGHT=16", "-DMATRIX_WRAP_X=1",
    # Pointers are 4 bytes here as on the lamp, so its arena is enough.
    "-DEFFECT_ARENA_SIZE=768", "-DLED_CURRENT_LIMIT_MA=3000", "-DFASTLED_STUB_IMPL",
]
# GCC, the lamp's compiler, does not count a constexpr table used only in a
# static_assert as unused, nor asks for braces around every nested member.
WARN = ["-Wall", "-Wextra", "-Wno-unused-const-variable", "-Wno-missing-braces"]
LINK = [
    "-mexec-model=reactor", "-Wl,--gc-sections", "-Wl,--strip-all", "-Wl,--no-entry",
    # The deepest effect frame is a few hundred bytes; the rest is margin.
    "-Wl,-z,stack-size=32768",
]


def fail(text):
    sys.exit("wasm: " + text)


# -------------------------------------------------------------- toolchain ----
def sdk_name():
    machine = {"x86_64": "x86_64", "AMD64": "x86_64", "aarch64": "arm64", "arm64": "arm64"}.get(platform.machine())
    system = {"Linux": "linux", "Darwin": "macos"}.get(platform.system())
    host = f"{machine}-{system}"
    if host not in SDK_SHA256:
        fail(f"no pinned wasi-sdk for {platform.machine()} {platform.system()}")
    return host, f"wasi-sdk-{SDK_VERSION}.0-{host}"


def toolchain():
    """The unpacked wasi-sdk, fetched if missing. Under a lock: several builds
    may start at once on one machine."""
    host, name = sdk_name()
    home = os.path.join(CACHE, name)
    # Written last, so an interrupted unpack is not taken for a toolchain.
    marker = os.path.join(home, ".complete")
    if os.path.exists(marker):
        return home
    os.makedirs(CACHE, exist_ok=True)
    with open(os.path.join(CACHE, "wasi-sdk.lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if os.path.exists(marker):
            return home
        url = SDK_URL.format(v=SDK_VERSION, name=name)
        print(f"wasm: downloading {url}", file=sys.stderr)
        with tempfile.TemporaryDirectory(dir=CACHE) as tmp:
            archive = os.path.join(tmp, "sdk.tar.gz")
            digest = hashlib.sha256()
            with urllib.request.urlopen(url, timeout=60) as r, open(archive, "wb") as f:
                while block := r.read(1 << 20):
                    digest.update(block)
                    f.write(block)
            if digest.hexdigest() != SDK_SHA256[host]:
                fail(f"{name}: wrong SHA-256 {digest.hexdigest()}")
            with tarfile.open(archive) as t:
                t.extractall(tmp, filter="tar")
            shutil.rmtree(home, ignore_errors=True)
            os.rename(os.path.join(tmp, name), home)
        with open(marker, "w") as f:
            f.write(f"wasi-sdk-{SDK_VERSION}\n")
    return home


def fastled():
    home = os.path.join(ROOT, ".pio", "libdeps", "preview", "FastLED")
    if not os.path.exists(os.path.join(home, "src", "FastLED.h")):
        subprocess.run(["pio", "pkg", "install", "-e", "preview", "-s"], cwd=ROOT, check=True)
    pinned = re.search(r"fastled/FastLED@([\d.]+)", open(os.path.join(ROOT, "platformio.ini")).read()).group(1)
    found = re.search(r'"version":\s*"([\d.]+)"', open(os.path.join(home, "library.json")).read()).group(1)
    if found != pinned:
        fail(f"FastLED {found} in .pio, platformio.ini pins {pinned}")
    return os.path.join(home, "src")


def home_of(lib):
    return os.path.dirname(lib)


def headers():
    return [os.path.join(base, f) for d in ("core", "effects", "wasm")
            for base, _, files in os.walk(os.path.join(ROOT, "src", d)) for f in files if f.endswith(".h")]


# ------------------------------------------------------------------ build ----
def build(out=OUT):
    sdk = toolchain()
    lib = fastled()
    cxx = os.path.join(sdk, "bin", "clang++")
    ours = [os.path.join(ROOT, "src", d, f) for d in ("core", "effects", "wasm")
            for f in sorted(os.listdir(os.path.join(ROOT, "src", d))) if f.endswith(".cpp")]
    ours += sorted(glob.glob(os.path.join(ROOT, "store", "community", "*.cpp")))
    sources = [(s, WARN) for s in ours] + [(os.path.join(lib, f), ["-w"]) for f in FASTLED]
    # Paths end up in nothing that is shipped, but assert() texts would carry
    # them; keep the build independent of the checkout anyway.
    include = ["-I" + os.path.join(ROOT, "src"), "-isystem", lib,
               f"-ffile-prefix-map={ROOT}=.", f"-ffile-prefix-map={lib}=FastLED"]
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    # Objects are kept: FastLED's headers make every file slow to compile. One
    # is good while it is newer than its source, every header and this script.
    objects = os.path.join(ROOT, ".pio", "build", "wasm")
    os.makedirs(objects, exist_ok=True)
    common = max(os.path.getmtime(f) for f in [__file__, os.path.join(home_of(lib), "library.json")] + headers())
    with open(os.path.join(objects, "lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)

        def compile_one(job):
            src, extra = job
            obj = os.path.join(objects, os.path.relpath(src, lib if src.startswith(lib) else ROOT).replace(os.sep, "_") + ".o")
            if os.path.exists(obj) and os.path.getmtime(obj) > max(common, os.path.getmtime(src)):
                return obj, src, None
            r = subprocess.run([cxx, *FLAGS, *extra, *include, "-c", src, "-o", obj], capture_output=True, text=True)
            return obj, src, r

        with ThreadPoolExecutor(max_workers=max(1, min(4, os.cpu_count() or 1))) as pool:
            results = list(pool.map(compile_one, sources))
        for _, src, r in results:
            if r is None:
                continue
            if r.stderr:
                sys.stderr.write(r.stderr)
            if r.returncode != 0:
                fail(f"{os.path.relpath(src, ROOT)} does not compile")
        result = os.path.join(objects, "preview.wasm")
        r = subprocess.run([cxx, *FLAGS, *LINK, *[obj for obj, _, _ in results], "-o", result],
                           capture_output=True, text=True)
        sys.stderr.write(r.stderr)
        if r.returncode != 0:
            fail("link failed")
        data = open(result, "rb").read()
    imports = import_section(data)
    if imports:
        fail(f"the module asks the browser for {', '.join(imports)}: something in it wants an operating system")
    tmp_out = out + ".tmp"
    with open(tmp_out, "wb") as f:
        f.write(data)
    os.replace(tmp_out, out)
    print(f"{os.path.relpath(out, os.getcwd())}: {len(data)} B, gzip {len(gzip.compress(data, 9, mtime=0))} B")
    return out


def import_section(data):
    """Names of what the module imports, `module.name` each."""
    pos = 8

    def leb():
        nonlocal pos
        value = shift = 0
        while True:
            b = data[pos]
            pos += 1
            value |= (b & 0x7F) << shift
            shift += 7
            if not b & 0x80:
                return value

    def name():
        nonlocal pos
        n = leb()
        pos += n
        return data[pos - n:pos].decode()

    while pos < len(data):
        kind = data[pos]
        pos += 1
        size = leb()
        end = pos + size
        if kind == 2:
            found = []
            for _ in range(leb()):
                found.append(name() + "." + name())
                if data[pos] != 0:  # only functions are expected; the rest is not worth decoding
                    break
                pos += 1
                leb()
            return found
        pos = end
    return []


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build", help="build preview.wasm")
    b.add_argument("--out", default=OUT)
    sub.add_parser("fetch", help="fetch the toolchain only")
    a = ap.parse_args()
    if a.cmd == "fetch":
        print(toolchain())
    else:
        build(a.out)


if __name__ == "__main__":
    main()
