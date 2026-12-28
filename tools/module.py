#!/usr/bin/env python3
"""Effects as modules: build one, put it on a lamp.

  python3 tools/module.py build Aurora                 # out/modules/Aurora.slm
  python3 tools/module.py build --all
  python3 tools/module.py list 192.168.31.219
  python3 tools/module.py install 192.168.31.219 out/modules/Aurora.slm
  python3 tools/module.py remove 192.168.31.219 "Северное сияние"

The lamp must run a firmware with the loader (pio run -e d1_mini_mod). The
panel password goes in --password or LAMP_PASS; the default is the firmware's.

A module is the effect's own .cpp, compiled with the firmware's flags and linked
on its own. It is linked three times: the words that differ between the first
two are the addresses the lamp has to fix, and the third proves that fixing them
gives what the linker would have. The format is src/modules/Format.h.
"""
import argparse
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MODULES = ROOT / "src/modules"
ENV = "d1_mini"  # the flags are the same as in d1_mini_mod, and this one is always built

MAGIC = 0x444D4C53
FORMAT = 1
TARGET_ESP8266 = 1
HEADER = 64
CHUNK = 1024
CHUNK_MAP = CHUNK // 32
TABLE_ADDRESS = 0x402FF000  # kTableAddress in Store.cpp
BASES = (0x40200000, 0x40280000, 0x402B7000)


class ModuleError(Exception):
    pass


def fnv1a(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def constant(name):
    m = re.search(rf"\b{name} = (\w+);", (MODULES / "Format.h").read_text(encoding="utf-8"))
    return int(m.group(1), 0)


def exports():
    return re.findall(r"^EXPORT\((\w+)\)", (MODULES / "exports.inc").read_text(encoding="utf-8"), re.M)


def run(cmd):
    r = subprocess.run([str(c) for c in cmd], cwd=ROOT, capture_output=True, text=True)
    if r.returncode:
        raise ModuleError(r.stderr.strip() or r.stdout.strip())
    return r.stdout


class Toolchain:
    """The firmware's own compiler and flags, as PlatformIO reports them."""

    def __init__(self):
        path = ROOT / f".pio/build/{ENV}/idedata.json"
        if not path.exists() or path.stat().st_mtime < (ROOT / "platformio.ini").stat().st_mtime:
            run(["pio", "run", "-e", ENV, "-t", "idedata"])
        d = json.loads(path.read_text())
        self.cxx = d["cxx_path"]
        self.prefix = self.cxx.removesuffix("g++")
        inc = d["includes"]
        dirs = [p for group in ("build", "compatlib", "toolchain") for p in inc.get(group, [])] \
            if isinstance(inc, dict) else inc
        self.flags = list(d["cxx_flags"]) if isinstance(d["cxx_flags"], list) else d["cxx_flags"].split()
        self.flags += [f"-D{x}" for x in d["defines"]] + [f"-I{p}" for p in dirs]

    def compile(self, src, out, extra=()):
        run([self.cxx, *self.flags, *extra, "-c", src, "-o", out])

    def tool(self, name, *args):
        return run([self.prefix + name, *args])


def write_stubs(path, names):
    # A call goes on to the address in the table. a9 is a scratch register of
    # the call0 ABI: neither an argument nor kept across a call.
    lines = []
    for i, s in enumerate(names):
        lines += [f'    .section .text.{s}, "ax"', "    .align 4", "    .literal_position",
                  f"    .global {s}", f"    .type {s}, @function", f"{s}:",
                  f"    movi a9, 0x{TABLE_ADDRESS + 4 + 4 * i:08x}", "    l32i a9, a9, 0", "    jx a9"]
    path.write_text("\n".join(lines) + "\n")


def forbidden(tc, elf, work):
    """The constants a module cannot have, as the numbers their author wrote."""
    tc.tool("objcopy", "-O", "binary", "-j", ".forbidden", elf, work / "forbidden.bin")
    data = (work / "forbidden.bin").read_bytes()
    return " ".join(map(str, data[:24])) + (" ..." if len(data) > 24 else "")


def build(tc, src, out_dir, version, tmp):
    text = src.read_text(encoding="utf-8")
    m = re.search(r'^REGISTER_EFFECT\((\w+), *"([^"]+)", *(\w+)\)', text, re.M)
    if not m:
        raise ModuleError("no REGISTER_EFFECT")
    name = m.group(2)
    work = tmp / src.stem
    work.mkdir()
    tc.compile(src, work / "effect.o", ["-include", MODULES / "ModulePrefix.h"])

    images = []
    for n, base in enumerate(BASES):
        script = work / f"{n}.ld"
        script.write_text((MODULES / "module.ld").read_text().replace("BASE", hex(base), 1))
        elf = work / f"{n}.elf"
        # The stubs come first: a function that is both in the table and in
        # core's constants objects is then called, not copied in.
        run([tc.cxx, "-nostdlib", "-Wl,--gc-sections", "-Wl,-z,muldefs", f"-Wl,-T{script}",
             work / "effect.o", tmp / "stubs.o", *tmp.glob("const_*.o"), "-o", elf])
        sizes = tc.tool("size", "-A", elf)
        if re.search(r"^\.forbidden\s+[1-9]", sizes, re.M):
            raise ModuleError(f"has data that needs RAM, bytes {forbidden(tc, elf, work)}: write a colour as "
                              "core::rgb(), a list in a loop as a plain loop, a table as CORE_PROGMEM")
        binary = work / f"{n}.bin"
        tc.tool("objcopy", "-O", "binary", "-j", ".image", elf, binary)
        images.append(binary.read_bytes())

    a, b, c = images
    if not len(a) == len(b) == len(c) or len(a) % 4:
        raise ModuleError("the image changes size with its address")
    words = [list(struct.unpack(f"<{len(a) // 4}I", x)) for x in images]
    marked = [x != y for x, y in zip(words[0], words[1])]
    for i, mark in enumerate(marked):
        if mark and words[1][i] - words[0][i] != BASES[1] - BASES[0]:
            raise ModuleError(f"word {i} is no plain address")

    symbols = tc.tool("nm", work / "0.elf")
    desc = re.search(r"^(\w+) \w _ZL\d+desc_\w+$", symbols, re.M)
    if not desc:
        raise ModuleError("no effect descriptor in the image")
    desc = int(desc.group(1), 16) - BASES[0]
    flat = [w - BASES[0] if mark else w for w, mark in zip(words[0], marked)]
    effect_id, arena = flat[desc // 4 + 1], flat[desc // 4 + 4]
    if effect_id != fnv1a(name.encode()):
        raise ModuleError("the descriptor does not hold the effect's id")

    names = exports()
    used = {s for s in re.findall(r"^\w+ T (\w+)$", symbols, re.M)}
    needs = max((i + 1 for i, s in enumerate(names) if s in used), default=0)

    body = b""
    for at in range(0, len(flat), CHUNK // 4):
        chunk, bits = flat[at:at + CHUNK // 4], marked[at:at + CHUNK // 4]
        bitmap = bytearray(CHUNK_MAP)
        for i, mark in enumerate(bits):
            if mark:
                bitmap[i >> 3] |= 1 << (i & 7)
        body += struct.pack(f"<{len(chunk)}I", *chunk) + bitmap
    header = struct.pack("<16I", MAGIC, FORMAT << 16 | TARGET_ESP8266, constant("kAbi"), len(a), desc, arena,
                         effect_id, version, needs, zlib.crc32(body[HEADER:]), *[0xFFFFFFFF] * 6)
    data = header + body[HEADER:]
    if load(data, BASES[2]) != c[HEADER:]:
        raise ModuleError("relocated image differs from the linker's")
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / f"{src.stem}.slm"
    out.write_bytes(data)
    return out, name, len(a), sum(marked), arena, needs


def load(data, base):
    """What the lamp does with a file, chunk by chunk; the image after its header."""
    size = struct.unpack_from("<I", data, 12)[0]
    image, at = b"", 0
    while len(image) < size:
        n = min(CHUNK, size - len(image))
        words = list(struct.unpack_from(f"<{n // 4}I", data, at))
        bitmap = data[at + n:at + n + CHUNK_MAP]
        for i in range(len(words)):
            if bitmap[i >> 3] >> (i & 7) & 1:
                words[i] += base
        image += struct.pack(f"<{n // 4}I", *words)
        at += n + CHUNK_MAP
    if at != len(data):
        raise ModuleError("file length does not match the header")
    return image[HEADER:]


def cmd_build(args):
    effects = ROOT / "src/effects"
    sources = sorted(effects.glob("*.cpp")) if args.all else [effects / f"{n}.cpp" for n in args.effect]
    if not sources:
        sys.exit("name an effect's source file (Aurora), or --all")
    tc = Toolchain()
    failed = 0
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        write_stubs(tmp / "stubs.S", exports())
        tc.tool("gcc", "-mlongcalls", "-mtext-section-literals", "-c", tmp / "stubs.S", "-o", tmp / "stubs.o")
        # Fonts and option lists are data, which cannot go through the table:
        # a module carries its own copy of the ones it uses.
        for n in ("FontData", "Palettes"):
            tc.compile(ROOT / f"src/core/{n}.cpp", tmp / f"const_{n}.o")

        def one(src):
            try:
                return src, build(tc, src, args.out, args.version, tmp), None
            except ModuleError as e:
                return src, None, str(e)

        with ThreadPoolExecutor(max_workers=min(4, os.cpu_count() or 1)) as pool:
            for src, r, error in pool.map(one, sources):
                if error:
                    failed += 1
                    print(f"{src.stem:14} FAILED  {error}")
                else:
                    out, name, size, relocs, arena, needs = r
                    print(f"{src.stem:14} {size:6} B  {relocs:4} addresses  arena {arena:4}  "
                          f"exports {needs:3}  «{name}»")
    if failed:
        sys.exit(f"{failed} of {len(sources)} failed")


# --- talking to a lamp ---

def su_hash(password):
    """The hash the panel authenticates with (StringUtils)."""
    h = 0
    for b in password.encode():
        h = (h * 33 + b) & 0xFFFFFFFF
    return f"{h:x}"


def request(args, method, path, body=None, **query):
    if args.password:
        query["auth"] = su_hash(args.password)
    url = f"http://{args.lamp}{path}?{urllib.parse.urlencode(query)}"
    req = urllib.request.Request(url, data=body, method=method,
                                 headers={"Content-Type": "application/octet-stream"} if body is not None else {})
    try:
        with urllib.request.urlopen(req, timeout=5) as r:
            return r.read().decode(errors="replace")  # another firmware answers with its gzipped page
    except urllib.error.HTTPError as e:
        sys.exit(f"lamp: HTTP {e.code} {e.read().decode(errors='replace')}")


def state(args):
    text = request(args, "GET", "/module")
    try:
        return json.loads(text)
    except ValueError:
        sys.exit("this firmware has no module loader (pio run -e d1_mini_mod)")


def show(s):
    kb = lambda n: f"{n / 1024:.0f} KB"
    print(f"firmware {kb(s['firmware'])}, modules {kb(s['modules'])}, free {kb(s['free'])}")
    for m in s["list"]:
        print(f"  «{m['name']}»  {m['size']} B  v{m['version']}")
    if s["error"]:
        print("last error:", s["error"])


def wait(args, ready, seconds=5):
    end = time.time() + seconds
    while time.time() < end:
        s = state(args)
        if s["error"]:
            sys.exit(f"lamp: {s['error']}")
        if ready(s):
            return s
        time.sleep(0.05)
    sys.exit("the lamp does not answer in time")


def after_restart(args, seconds=40):
    """The state once the lamp is back: until it goes down it still answers "done"."""
    end = time.time() + seconds
    while time.time() < end:
        try:
            s = state(args)
            if not s["done"]:
                return s
        except OSError:
            pass
        time.sleep(0.5)
    sys.exit("the lamp has not come back")


def cmd_list(args):
    show(state(args))


def cmd_install(args):
    data = args.file.read_bytes()
    size = struct.unpack_from("<I", data, 12)[0]
    step = CHUNK + CHUNK_MAP
    state(args)
    for n, at in enumerate(range(0, len(data), step)):
        request(args, "POST", "/module", data[at:at + step], at=at)
        last = at + step >= len(data)
        s = wait(args, lambda s: s["done"] if last else s["next"] == at + step)
        print(f"\r{min((n + 1) * CHUNK, size)} / {size} B", end="", flush=True)
    print("\ninstalled, the lamp restarts")
    show(after_restart(args))


def cmd_remove(args):
    request(args, "POST", "/module/remove", b"", id=fnv1a(args.name.encode()))
    wait(args, lambda s: s["done"])
    print("removed, the lamp restarts")
    show(after_restart(args))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("effect", nargs="*")
    b.add_argument("--all", action="store_true")
    b.add_argument("--version", type=int, default=1)
    b.add_argument("--out", type=Path, default=ROOT / "out/modules")
    b.set_defaults(run=cmd_build)
    for name, fn in (("list", cmd_list), ("install", cmd_install), ("remove", cmd_remove)):
        c = sub.add_parser(name)
        c.add_argument("lamp", help="address of the lamp")
        if name == "install":
            c.add_argument("file", type=Path)
        if name == "remove":
            c.add_argument("name", help="the effect's name")
        c.add_argument("--password", default=os.environ.get("LAMP_PASS", "smartlamp"))
        c.set_defaults(run=fn)
    args = p.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
