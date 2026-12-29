#!/usr/bin/env python3
"""One set of checks for the lamp's module API, run against a simulator or a lamp.

  .pio/build/sim/program 8300 --store --key test.pub &
  python3 tools/store_check.py localhost:8300 out/modules/Aurora.slm --key test.pem
  python3 tools/store_check.py 192.168.1.50 out/modules/Aurora.slm --password ... --fast

The file is any built module (tools/module.py build). The checks do not install
it as it is: they make their own effects from it, «Проба А» and so on, which are
nobody else's, so the effects and settings of the lamp's owner stay as they are.
Whatever happens, the lamp is left as it was found: the test effects removed,
the active effect and developer mode put back.

Without --key the installs go through developer mode, and the checks that need a
valid signature are skipped. The key's public half must be known to the lamp.

--fast leaves out what is slow: waiting for timeouts and filling the flash.
--crash adds the effect that takes the lamp down twice; a simulator needs
--crash "Проба А" of its own for that, having no processor to run the crash on.
"""
import argparse
import http.client
import json
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.parse
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import module as slm  # noqa: E402  the format, the signature and the panel's hashes

SECTOR = 4096
MEGABYTE = 1024 * 1024
PIECE = slm.CHUNK + slm.CHUNK_MAP
MAX_IMAGE = 32 * 1024  # kMaxImage in Format.h

A, B, C = "Проба А", "Проба Б", "Проба В"
FILL = [f"Проба {n:02}" for n in range(64)]
OURS = {slm.fnv1a(n.encode()): n for n in (A, B, C, *FILL)}

# What the lamp says, word for word: the storefront shows these to people.
NOT_MODULE = "это не модуль эффекта"
OTHER_LAMP = "модуль для другой лампы"
OTHER_FIRMWARE = "модуль для другой версии прошивки"
TOO_BIG = "эффект слишком большой"
TOO_SHORT = "файл слишком короткий"
DAMAGED = "файл повреждён"
UNSIGNED = "эффект без подписи магазина"
BAD_SIGNATURE = "подпись не от магазина, или файл изменён"
NO_SPACE = "не хватает места"
OLDER = "на лампе уже более новая версия эффекта"
BUILT_IN = "этот эффект уже есть в прошивке"
NO_SUCH = "такого эффекта нет"
BROKEN_OFF = "загрузка прервалась"


class Failed(Exception):
    pass


class Skipped(Exception):
    pass


class Refused(Exception):
    """The lamp answered an install or a request with an error."""


def expect(condition, message):
    if not condition:
        raise Failed(message)


def fid(name):
    return slm.fnv1a(name.encode())


class Base:
    """A built module taken apart, to make others from it."""

    HEADER = ("magic", "format_target", "abi", "size", "desc", "arena", "id", "version", "exports", "crc",
              "load", "image_crc", "matrix", "toggles")

    def __init__(self, path):
        data = path.read_bytes()
        size = struct.unpack_from("<I", data, 12)[0]
        if len(data) != slm.trailer_at(size) + slm.TRAILER:
            sys.exit(f"{path}: not a module of format {slm.FORMAT}")
        self.words, self.marks = [], []
        for at in range(0, slm.trailer_at(size), PIECE):
            n = min(slm.CHUNK, size - len(self.words) * 4)
            self.words += struct.unpack_from(f"<{n // 4}I", data, at)
            bits = data[at + n:at + n + slm.CHUNK_MAP]
            self.marks += [bool(bits[i >> 3] >> (i & 7) & 1) for i in range(n // 4)]
        self.desc = self.words[4] // 4
        image = struct.pack(f"<{size // 4}I", *self.words)
        self.name_at = self.words[self.desc]
        self.name = image[self.name_at:image.index(0, self.name_at)]
        if len(self.name) < max(len(n.encode()) for n in OURS.values()):
            sys.exit(f"{path}: the effect's name is too short to be replaced, take another module")

    def make(self, name, key=None, pad_to=0, crash=False, **header):
        """The same effect under another name, as a module file."""
        words, marks = list(self.words), list(self.marks)
        raw = bytearray(struct.pack(f"<{len(words)}I", *words))
        raw[self.name_at:self.name_at + len(self.name)] = name.encode().ljust(len(self.name), b"\0")
        words = list(struct.unpack(f"<{len(words)}I", raw))
        words[self.desc + 1] = fid(name)
        if crash:
            words[self.desc + 2] = len(words) * 4  # the constructor: zeros are an illegal instruction
            pad_to = max(pad_to, len(words) * 4 + 16)
        extra = max(0, pad_to // 4 - len(words))
        words += [0] * extra
        marks += [False] * extra

        fields = dict(zip(self.HEADER, words), id=fid(name), size=len(words) * 4)
        fields.update({k: v for k, v in header.items() if k != "crc"})
        words[:len(self.HEADER)] = [fields[k] for k in self.HEADER]

        body = b""
        for at in range(0, len(words), slm.CHUNK // 4):
            chunk, bits = words[at:at + slm.CHUNK // 4], marks[at:at + slm.CHUNK // 4]
            bitmap = bytearray(slm.CHUNK_MAP)
            for i, mark in enumerate(bits):
                bitmap[i >> 3] |= mark << (i & 7)
            body += struct.pack(f"<{len(chunk)}I", *chunk) + bitmap
        crc = header.get("crc", zlib.crc32(body[slm.HEADER:]))
        body = body[:36] + struct.pack("<I", crc) + body[40:]
        return body + slm.sign(body, key)


class Lamp:
    def __init__(self, address, password):
        host, _, port = address.partition(":")
        self.host, self.port = host, int(port or 80)
        self.auth = slm.su_hash(password) if password else None

    def call(self, method, path, body=None, auth=None, headers=None, **query):
        auth = auth or self.auth
        if auth:
            query["auth"] = auth
        url = path + ("?" + urllib.parse.urlencode(query) if query else "")
        c = http.client.HTTPConnection(self.host, self.port, timeout=10)
        try:
            c.request(method, url, body, headers or {})
            r = c.getresponse()
            return r.status, r.read()
        finally:
            c.close()

    def state(self):
        code, text = self.call("GET", "/module")
        expect(code == 200, f"GET /module: HTTP {code}")
        try:
            return json.loads(text)
        except ValueError:
            raise Failed("GET /module is not JSON: no module loader in this firmware?") from None

    def until(self, ready, what, seconds=20):
        end = time.time() + seconds
        lost = 0
        while time.time() < end:
            try:
                s = self.state()
                lost = 0
                if ready(s):
                    return s
            except (OSError, http.client.HTTPException) as e:
                # WiFi may swallow an answer; three in a row is a lamp gone.
                lost += 1
                if lost == 3:
                    raise Failed(f"the lamp went away before {what} could be read ({e})") from None
                time.sleep(0.2)
            time.sleep(0.03)
        raise Failed(f"waited {seconds} s for {what}")

    def ask(self, path, **query):
        """A request that ends in done or in an error."""
        code, _ = self.call("POST", path, b"", **query)
        expect(code == 202, f"POST {path}: HTTP {code}, expected 202")

    def piece(self, data, at, more=False):
        return self.call("POST", "/module", data, at=at, **({"more": 1} if more else {}))[0]

    def send(self, data, more=False):
        """A whole file; the state after its last piece. Raises Refused."""
        trailer = len(data) - slm.TRAILER
        at = 0
        while True:
            end = len(data) if at >= trailer else min(at + PIECE, trailer)
            code = self.piece(data[at:end], at, more)
            expect(code == 202, f"piece at {at}: HTTP {code}, expected 202")
            s = self.until(lambda s: s["error"] or s["done"] or s["next"] != at, f"the piece at {at}")
            if s["error"]:
                raise Refused(s["error"])
            if end == len(data):
                return s
            expect(s["next"] == end, f"after the piece at {at} the lamp waits for {s['next']}, not {end}")
            at = end

    def back(self, seconds=60):
        """The state after the restart that has been announced with done."""
        self.until(lambda s: s["done"], "done")
        end = time.time() + seconds
        while time.time() < end:
            try:
                s = self.state()
                if not s["done"]:
                    return s
            except (OSError, http.client.HTTPException):
                pass
            time.sleep(0.2)
        raise Failed(f"the lamp has not come back in {seconds} s")

    def install(self, *files):
        for f in files[:-1]:
            s = self.send(f, more=True)
            expect(not s["done"], "a restart in the middle of a batch")
        self.send(files[-1])
        return self.back()

    def remove(self, *names):
        for i, name in enumerate(names):
            more = i + 1 < len(names)
            self.ask("/module/remove", id=fid(name), **({"more": 1} if more else {}))
            s = self.until(lambda s: s["error"] or fid(name) not in ids(s), f"«{name}» to go")
            if s["error"]:
                raise Refused(s["error"])
        return self.back()


def ids(state):
    return {m["id"] for m in state["list"]}


def entry(state, name):
    found = [m for m in state["list"] if m["id"] == fid(name)]
    expect(len(found) == 1, f"«{name}» is listed {len(found)} times, expected once")
    return found[0]


# --- the panel: which effect is on, and its sliders ---

class SimPanel:
    """The simulator's own page API."""

    def __init__(self, lamp):
        self.lamp = lamp

    def _state(self):
        return json.loads(self.lamp.call("GET", "/api/state")[1])

    def effect(self):
        return self._state()["effect"]

    def has(self, name):
        return any(name in c["effects"] for c in self._state()["categories"])

    def select(self, name, near=None):
        self.lamp.call("POST", "/api/effect", name.encode())

    def slider(self):
        """(key, value, min, max) of the active effect's first slider."""
        p = next(p for p in self._state()["params"] if p["kind"] == "slider")
        return p["key"], int(p["value"]), int(p["min"]), int(p["max"])

    def set(self, key, value):
        self.lamp.call("POST", "/api/param", f"{key}={value}".encode())


class LampPanel:
    """The Settings panel over its HTTP twin of the WebSocket (GET /settings).

    The page comes as BSON, as GyverLibs has it: a byte of type and length, then
    the bytes. Widgets are the objects in it, found by id."""

    # sets::Code (Settings/src/core/codes.h), by position.
    ID, TEXT, VALUE, MIN, MAX = 0, 25, 26, 29, 30

    def __init__(self, lamp):
        self.lamp = lamp
        sources = "".join(p.read_text(encoding="utf-8") for p in (slm.ROOT / "src/effects").glob("*.cpp"))
        self.keys = sorted(set(re.findall(r"\bPARAM\(\s*(\w+)", sources)))

    def _action(self, action, ident=0, value=""):
        # The lamp takes a change only from its own page, told by the Referer.
        host = self.lamp.host if self.lamp.port == 80 else f"{self.lamp.host}:{self.lamp.port}"
        return self.lamp.call("GET", "/settings", headers={"Referer": f"http://{host}/"},
                              action=action, id=f"{ident:x}", value=value)[1]

    @staticmethod
    def tokens(data):
        at = 0

        def take(n):
            nonlocal at
            if at + n > len(data):
                raise ValueError("the page breaks off")
            at += n
            return data[at - n:at]

        def extended(head):
            return head & 31 | (take(1)[0] << 5 if head & 32 else 0)

        while at < len(data):
            head = take(1)[0]
            kind, sub = head >> 6, head >> 3 & 7
            if kind == 1:
                if head & 32:
                    yield "value", head & 31
                else:
                    n = int.from_bytes(take(head & 15), "little")
                    yield "value", -n if head & 16 else n
            elif kind == 2:
                yield "value", take(extended(head)).decode(errors="replace")
            elif kind == 3:
                yield "code", extended(head)
            elif sub == 1:
                yield "value", bool(head & 1)
            elif sub == 2:
                yield "open" if head & 2 else "close", None
            elif sub == 3:
                yield "value", struct.unpack("<f", take(4))[0]
            elif sub == 4:
                yield "value", take(int.from_bytes(take(head & 7), "little"))
            else:
                yield "value", None

    @classmethod
    def widgets(cls, page):
        """{id: {code: value}} of every object that has an id."""
        found, stack, key = {}, [{}], None
        for kind, value in cls.tokens(page):
            if kind == "open":
                stack.append({})
                key = None
            elif kind == "close":
                done = stack.pop() if len(stack) > 1 else {}
                if cls.ID in done:
                    found[done[cls.ID]] = done
                key = None
            elif key is None:
                key = value if kind == "code" else None
            else:
                stack[-1][key] = value
                key = None
        return found

    def _page(self):
        return self.widgets(self._action("load", 0, f"{int(time.time()):x}"))

    def _choice(self, page, widget):
        w = page.get(int(slm.su_hash(widget), 16))
        expect(w is not None, f"the panel has no {widget}")
        return w[self.TEXT].split(";"), int(w[self.VALUE])

    def effect(self):
        names, at = self._choice(self._page(), "ui_effect")
        return names[at]

    def _find(self, name):
        """Walks the categories to the one with this effect. Lights others on the way."""
        page = self._page()
        categories, now = self._choice(page, "ui_category")
        for at in [now, *(i for i in range(len(categories)) if i != now)]:
            if at != now:
                self._action("set", int(slm.su_hash("ui_category"), 16), str(at))
                page = self._page()
            names, _ = self._choice(page, "ui_effect")
            if name in names:
                return names.index(name)
        return None

    def has(self, name):
        was = self.effect()
        found = self._find(name) is not None
        if self.effect() != was:
            self.select(was)
        return found

    def select(self, name):
        at = self._find(name)
        expect(at is not None, f"«{name}» is not in the panel")
        self._action("set", int(slm.su_hash("ui_effect"), 16), str(at))

    def slider(self):
        page = self._page()
        names, at = self._choice(page, "ui_effect")
        for key in self.keys:
            w = page.get(slm.fnv1a(f"{names[at]}.{key}".encode()))
            if w and self.MIN in w and isinstance(w.get(self.VALUE), int):
                return key, w[self.VALUE], int(w[self.MIN]), int(w[self.MAX])
        raise StopIteration

    def set(self, key, value):
        self._action("set", slm.fnv1a(f"{self.effect()}.{key}".encode()), str(value))


# --- the checks ---

CASES = []


def case(slow=False, crash=False):
    def add(fn):
        CASES.append((fn.__name__.removeprefix("check_"), fn, slow, crash))
        return fn
    return add


class Suite:
    def __init__(self, args):
        self.args = args
        self.lamp = Lamp(args.lamp, args.password)
        self.base = Base(args.module)
        self.key = args.key
        self.found = self.lamp.state()
        if ids(self.found) & set(OURS):
            print("removing what an earlier run left behind")
            self.lamp.remove(*[OURS[i] for i in ids(self.found) & set(OURS)])
            self.found = self.lamp.state()
        code, text = self.lamp.call("GET", "/api/state")
        self.simulated = code == 200 and text[:1] == b"{"
        self.panel = SimPanel(self.lamp) if self.simulated else LampPanel(self.lamp)
        self.active = self.panel.effect()
        # Without a key every install here goes through developer mode.
        self.dev = self.key is None
        self.set_dev(self.dev)

    def set_dev(self, on):
        self.lamp.ask("/module/dev", on=int(on))
        expect(self.lamp.state()["dev"] == on, "developer mode did not change")

    def make(self, name, **kw):
        return self.base.make(name, self.key, **kw)

    def refused(self, data, why):
        before = self.lamp.state()
        try:
            self.lamp.send(data)
        except Refused as e:
            expect(str(e) == why, f"refused with «{e}», expected «{why}»")
        else:
            raise Failed(f"accepted, expected «{why}»")
        after = self.lamp.state()
        expect(after["list"] == before["list"] and after["free"] == before["free"], "a refused file changed something")
        expect(after["next"] == 0 and not after["done"], "the lamp still waits for a refused file")

    def clean(self):
        ours = [OURS[i] for i in ids(self.lamp.state()) & set(OURS)]
        if ours:
            self.lamp.remove(*ours)

    def restore(self):
        end = time.time() + 60
        while True:  # the check may have ended with the lamp on its way down
            try:
                if not self.lamp.state()["done"]:
                    break
            except (OSError, http.client.HTTPException):
                pass
            if time.time() > end:
                raise Failed("the lamp is gone")
            time.sleep(0.5)
        self.clean()
        self.set_dev(self.found["dev"])
        if self.panel.effect() != self.active:
            self.select(self.active)
        now = self.lamp.state()
        same = ("list", "firmware", "modules", "free", "dev", "builtin")
        changed = [k for k in same if now[k] != self.found[k]]
        expect(not changed, f"not as it was found: {', '.join(changed)}")

    def select(self, name):
        self.panel.select(name)
        end = time.time() + 5
        while self.panel.effect() != name:
            expect(time.time() < end, f"«{name}» does not come on")
            time.sleep(0.1)
        time.sleep(0.8)  # the fade; only then are the parameters the new effect's

    # ----

    @case()
    def check_state(self):
        s = self.lamp.state()
        kinds = {"target": int, "format": int, "abi": int, "exports": int, "arena": int, "matrix": list, "fw": str,
                 "dev": bool, "firmware": int, "modules": int, "free": int, "next": int, "done": bool, "error": str,
                 "builtin": list, "list": list}
        for k, t in kinds.items():
            expect(type(s.get(k)) is t, f"{k}: {s.get(k)!r}, expected {t.__name__}")
        expect(s["format"] == slm.FORMAT, f"format {s['format']}, these files are {slm.FORMAT}")
        expect(re.fullmatch(r"\d+\.\d+\.\d+\S*", s["fw"]), f"firmware version {s['fw']!r}")
        expect(len(s["matrix"]) == 3 and s["matrix"][:2] == [16, 16], f"matrix {s['matrix']}")
        total = s["firmware"] + s["modules"] + s["free"]
        expect(total == MEGABYTE - SECTOR, f"firmware + modules + free = {total}, not the megabyte less the table")
        expect(all(s[k] % SECTOR == 0 for k in ("firmware", "modules", "free")), "not whole sectors")
        expect(s["modules"] == sum(m["flash"] for m in s["list"]), "modules is not the sum of the list")
        expect(len(set(s["builtin"])) == len(s["builtin"]) > 0, "the built-in effects")
        for m in s["list"]:
            expect({"id", "size", "flash", "version", "name", "state"} <= set(m), f"fields of {m}")
            expect(m["state"] in ("ok", "off", "abi", "broken", "builtin"), f"state {m['state']}")
            expect(m["flash"] % SECTOR == 0 and 0 < m["size"] - slm.TRAILER, f"sizes of {m}")
            expect(m["name"] == "?" or fid(m["name"]) == m["id"], f"id of «{m['name']}»")

    @case()
    def check_password(self):
        if self.lamp.call("GET", "/module", auth="1")[0] == 200:
            raise Skipped("the lamp has no password")
        before = self.lamp.state()
        for method, path, query in (("GET", "/module", {}), ("POST", "/module", {"at": 0}),
                                    ("POST", "/module/remove", {"id": 1}), ("POST", "/module/enable", {"id": 1}),
                                    ("POST", "/module/restart", {}), ("POST", "/module/dev", {"on": 1})):
            body = None if method == "GET" else self.make(A)[:PIECE] if path == "/module" else b""
            code, _ = self.lamp.call(method, path, body, auth="1", **query)
            expect(code == 401, f"{method} {path} with a wrong password: HTTP {code}, expected 401")
        time.sleep(1)
        expect(self.lamp.state() == before, "something happened all the same")

    @case()
    def check_foreign_files(self):
        noise = bytes((i * 7 + 3) & 0xFF for i in range(3000)) + bytes(slm.TRAILER)
        self.refused(noise, NOT_MODULE)
        expect(self.lamp.piece(b"SLMD", 0) == 202, "a short first piece is taken and judged")
        s = self.lamp.until(lambda s: s["error"], "an error")
        expect(s["error"] == TOO_SHORT, f"a short file: «{s['error']}»")

        s = self.lamp.state()
        target = slm.FORMAT << 16
        self.refused(self.make(A, format_target=target | 2), OTHER_LAMP)
        self.refused(self.make(A, matrix=0x00010810), OTHER_LAMP)
        self.refused(self.make(A, matrix=0x00001010), OTHER_LAMP)
        self.refused(self.make(A, format_target=1 << 16 | s["target"]), OTHER_FIRMWARE)
        self.refused(self.make(A, abi=s["abi"] + 1), OTHER_FIRMWARE)
        self.refused(self.make(A, exports=s["exports"] + 1), OTHER_FIRMWARE)
        self.refused(self.make(A, arena=s["arena"] + 1), TOO_BIG)
        self.refused(self.make(A, pad_to=MAX_IMAGE + 4), TOO_BIG)
        self.refused(self.make(A, desc=3), DAMAGED)

    @case()
    def check_damaged(self):
        good = self.make(A)
        for at in (slm.HEADER + 8, len(good) - slm.TRAILER - slm.CHUNK_MAP - 5):
            bad = bytearray(good)
            bad[at] ^= 0x10
            self.refused(bytes(bad), DAMAGED)
        self.refused(self.make(A, crc=0x12345678), DAMAGED)

    @case()
    def check_signature(self):
        self.set_dev(False)
        try:
            self.refused(self.base.make(A), UNSIGNED)
            with tempfile.TemporaryDirectory() as t:
                other = Path(t) / "other.pem"
                subprocess.run(["openssl", "genrsa", "-out", other, "3072"], check=True, capture_output=True)
                self.refused(self.base.make(A, other), BAD_SIGNATURE)
            if self.key is None:
                raise Skipped("a changed file needs --key; unsigned and foreign ones are refused")
            # The header is outside the checksum: only the signature guards it.
            changed = bytearray(self.make(A))
            struct.pack_into("<I", changed, 28, 99)
            self.refused(bytes(changed), BAD_SIGNATURE)
        finally:
            self.set_dev(self.dev)

    @case()
    def check_order(self):
        f = self.make(A)
        lamp = self.lamp
        expect(lamp.piece(f[PIECE:PIECE * 2], PIECE) == 409, "a second piece without a first is refused")
        expect(lamp.piece(b"", 0) == 409, "an empty piece is refused")
        expect(lamp.piece(f[:PIECE + 1], 0) == 409, "a piece over the limit is refused")
        expect(lamp.piece(f[:PIECE], 0) == 202, "the first piece")
        lamp.until(lambda s: s["next"] == PIECE, "the second piece to be asked for")
        expect(lamp.piece(f[PIECE * 2:PIECE * 3] or f[-slm.TRAILER:], PIECE * 2) == 409, "a skipped piece is refused")
        expect(lamp.call("POST", "/module/remove", b"", id=fid(B))[0] == 409, "a removal during an install is refused")
        s = lamp.state()
        expect(s["next"] == PIECE and s["error"] == "", "refused pieces do not disturb the install")
        lamp.install(f)  # from the start again, over the unfinished one
        entry(lamp.state(), A)
        lamp.remove(A)

    def break_off(self, f):
        """The first piece, then half of the second and no more."""
        expect(self.lamp.piece(f[:PIECE], 0) == 202, "the first piece")
        self.lamp.until(lambda s: s["next"] == PIECE, "the second piece to be asked for")
        rest = f[PIECE:min(PIECE * 2, len(f) - slm.TRAILER)] or f[PIECE:]
        query = urllib.parse.urlencode({"at": PIECE, **({"auth": self.lamp.auth} if self.lamp.auth else {})})
        with socket.create_connection((self.lamp.host, self.lamp.port), timeout=10) as s:
            s.sendall(f"POST /module?{query} HTTP/1.1\r\nHost: {self.lamp.host}\r\nContent-Type: "
                      f"application/octet-stream\r\nContent-Length: {len(rest)}\r\n\r\n".encode() + rest[:len(rest) // 2])
            time.sleep(0.3)

    @case()
    def check_broken_off(self):
        before = self.lamp.state()
        self.break_off(self.make(A))
        s = self.lamp.state()
        expect(s["list"] == before["list"], "half a module is listed")
        self.lamp.install(self.make(A))
        entry(self.lamp.state(), A)
        self.lamp.remove(A)

    @case(slow=True)
    def check_broken_off_timeout(self):
        before = self.lamp.state()
        self.break_off(self.make(A))
        s = self.lamp.until(lambda s: s["error"], "the lamp to give up", 25)
        expect(s["error"] == BROKEN_OFF, f"«{s['error']}», expected «{BROKEN_OFF}»")
        expect(s["next"] == 0 and s["list"] == before["list"] and s["free"] == before["free"], "something is left of it")

    @case()
    def check_install_and_remove(self):
        before = self.lamp.state()
        f = self.make(A)
        s = self.lamp.install(f)
        m = entry(s, A)
        expect(m["name"] == A and m["state"] == "ok" and m["version"] == self.base.words[7], f"listed as {m}")
        expect(m["size"] == len(f), f"size {m['size']}, the file has {len(f)}")
        flash = -(-len(self.base.words) * 4 // SECTOR) * SECTOR
        expect(m["flash"] == flash, f"flash {m['flash']}, expected {flash}")
        expect(before["free"] - s["free"] == flash, "free did not go down by the module's sectors")
        expect(self.panel.has(A), "not in the catalogue")

        s = self.lamp.install(self.make(A, version=7))
        expect(entry(s, A)["version"] == 7, "the newer version is not the one listed")
        expect(before["free"] - s["free"] == flash, "the older version still takes space")

        if not s["dev"]:
            self.refused(self.make(A, version=6), OLDER)

        s = self.lamp.remove(A)
        expect(s["list"] == before["list"] and s["free"] == before["free"], "not everything is gone")
        expect(not self.panel.has(A), "still in the catalogue")

    @case()
    def check_settings(self):
        self.lamp.install(self.make(A))
        self.select(A)
        try:
            key, default, low, high = self.panel.slider()
        except StopIteration:
            raise Skipped("the effect has no slider") from None
        value = high if default != high else low
        self.panel.set(key, value)
        time.sleep(0.5)
        expect(self.panel.slider()[1] == value, f"the slider {key} did not move")

        self.lamp.install(self.make(A, version=2))
        expect(self.panel.effect() == A, "an updated effect does not stay on")
        time.sleep(0.8)
        expect(self.panel.slider()[1] == value, "an update lost the settings")

        self.lamp.remove(A)
        expect(self.panel.effect() != A, "a removed effect is still on")
        self.lamp.install(self.make(A))
        self.select(A)
        expect(self.panel.slider()[1] == default, "the settings outlived the effect")
        self.select(self.active)
        self.lamp.remove(A)

    @case()
    def check_batch(self):
        before = self.lamp.state()
        for name in (A, B):
            s = self.lamp.send(self.make(name), more=True)
            expect(not s["done"] and s["next"] == 0, "more=1 restarts, or waits for more of the same file")
            entry(s, name)
        time.sleep(1.5)
        expect(not self.lamp.state()["done"], "the lamp restarts before the batch is over")
        self.lamp.ask("/module/restart")
        s = self.lamp.back()
        expect(all(entry(s, n)["state"] == "ok" for n in (A, B)), "the batch is not all there")
        expect(self.panel.has(A) and self.panel.has(B), "not in the catalogue")

        # Removals and an install in one go.
        self.lamp.ask("/module/remove", id=fid(A), more=1)
        s = self.lamp.until(lambda s: fid(A) not in ids(s), "the removal")
        expect(not s["done"], "a removal with more=1 restarts")
        s = self.lamp.install(self.make(C))
        expect(fid(A) not in ids(s) and {fid(B), fid(C)} <= ids(s), "the mixed batch")
        s = self.lamp.remove(B, C)
        expect(s["list"] == before["list"] and s["free"] == before["free"], "not everything is gone")

    @case(slow=True)
    def check_left_batch(self):
        """The client is gone after the last piece, before it asked for the restart."""
        self.lamp.send(self.make(A), more=True)
        expect(self.lamp.state()["pending"] and not self.panel.has(A), "in the catalogue without a restart")
        time.sleep(75)
        expect(self.lamp.state()["pending"], "the lamp did not wait for the rest of the batch")
        end = time.time() + 60
        while time.time() < end:
            try:
                s = self.lamp.state()
                if not s["pending"] and not s["done"]:
                    break
            except (OSError, http.client.HTTPException):
                pass
            time.sleep(0.5)
        else:
            raise Failed("the lamp never finished what was begun")
        expect(entry(s, A)["state"] == "ok" and self.panel.has(A), "not in the catalogue after the restart")
        self.lamp.remove(A)

    @case()
    def check_unknown_ids(self):
        for path in ("/module/remove", "/module/enable"):
            self.lamp.ask(path, id=fid(B))
            s = self.lamp.until(lambda s: s["error"] or s["done"], "an answer")
            expect(s["error"] == NO_SUCH, f"{path}: «{s['error']}», expected «{NO_SUCH}»")
        expect(self.lamp.call("POST", "/module/nonsense", b"")[0] != 202, "an unknown request is taken")

    @case()
    def check_built_in(self):
        # Under the name of an effect the lamp has: its text must fit.
        for name in ("Огонь", "Жизнь", "Маяк"):
            if fid(name) in self.lamp.state()["builtin"]:
                return self.refused(self.make(name), BUILT_IN)
        raise Skipped("none of the usual built-in effects")

    @case()
    def check_developer(self):
        self.set_dev(True)
        try:
            bad = bytearray(self.base.make(A))
            bad[slm.HEADER + 8] ^= 0x10
            self.refused(bytes(bad), DAMAGED)
            self.refused(self.base.make(A, abi=slm.constant("kAbi") + 1), OTHER_FIRMWARE)
            s = self.lamp.install(self.base.make(A))
            expect(s["dev"], "developer mode did not survive a restart")
            expect(entry(s, A)["state"] == "ok", "an unsigned effect does not run")
            self.set_dev(False)
            self.refused(self.base.make(B), UNSIGNED)
            expect(entry(self.lamp.state(), A)["state"] == "ok", "what is installed stays")
            self.lamp.remove(A)
        finally:
            self.set_dev(self.dev)

    @case(slow=True)
    def check_no_space(self):
        before = self.lamp.state()
        if before["free"] // MAX_IMAGE >= len(FILL):
            raise Failed("more space than a lamp can have")
        installed = []
        try:
            for name in FILL:
                f = self.make(name, pad_to=MAX_IMAGE)
                if self.lamp.state()["free"] < MAX_IMAGE:
                    self.refused(f, NO_SPACE)
                    break
                self.lamp.send(f, more=True)
                installed.append(name)
            expect(self.lamp.state()["free"] < MAX_IMAGE, "never full")
        except Refused as e:
            # Free space in pieces: enough altogether, no gap is.
            expect(str(e) == NO_SPACE, f"refused with «{e}»")
        s = self.lamp.state()
        expect(ids(before) < ids(s) or not installed, "a full flash lost effects")
        if installed:
            s = self.lamp.remove(*installed)
        expect(s["free"] == before["free"] and s["list"] == before["list"], "not everything is gone")

    @case(crash=True)
    def check_crash(self):
        self.lamp.install(self.make(B), self.make(A, crash=True))
        self.panel.select(A)
        end = time.time() + 120
        while True:
            expect(time.time() < end, "the lamp did not switch the effect off")
            try:
                s = self.lamp.state()
                if entry(s, A)["state"] == "off":
                    break
                # The lamp remembers a choice ten seconds later, so one that
                # crashes at once is not there after the restart: choose again.
                if self.panel.effect() != A:
                    self.panel.select(A)
                    time.sleep(1)
            except (OSError, http.client.HTTPException):
                pass
            time.sleep(0.5)
        expect(entry(s, B)["state"] == "ok", "the other effect went off too")
        expect(self.panel.effect() != A and not self.panel.has(A), "the crashing effect is still in the catalogue")
        self.lamp.ask("/module/enable", id=fid(A))
        s = self.lamp.back()
        expect(entry(s, A)["state"] == "ok", "enabling did not switch it on")
        expect(self.panel.effect() != A, "it came on by itself")
        self.lamp.remove(A, B)

    def run(self):
        only = set(self.args.only.split(",")) if self.args.only else None
        skip = set(self.args.skip.split(",")) if self.args.skip else set()
        unknown = (skip | (only or set())) - {c[0] for c in CASES}
        if unknown:
            sys.exit(f"no such check: {', '.join(sorted(unknown))}")
        failed = 0
        for name, fn, slow, crash in CASES:
            if name in skip or only is not None and name not in only:
                continue
            if only is None and (slow and self.args.fast or crash and not self.args.crash):
                print(f"skip  {name}: {'slow' if slow else 'only with --crash'}")
                continue
            t = time.time()
            try:
                fn(self)
                print(f"ok    {name}  {time.time() - t:.1f} s", flush=True)
            except Skipped as e:
                print(f"skip  {name}: {e}", flush=True)
            except (Failed, Refused, OSError, http.client.HTTPException) as e:
                failed += 1
                print(f"FAIL  {name}: {type(e).__name__ + ': ' if not isinstance(e, Failed) else ''}{e}", flush=True)
                self.restore()  # the next one starts from a clean lamp
                self.set_dev(self.dev)
        return failed


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("lamp", help="address of the lamp or simulator, host[:port]")
    p.add_argument("module", type=Path, help="a built module (.slm) to make the test effects from")
    p.add_argument("--key", type=Path, metavar="KEY.PEM", help="private key whose public half the lamp knows")
    p.add_argument("--password", default="", help="panel password; none by default")
    p.add_argument("--fast", action="store_true", help="leave the slow checks out")
    p.add_argument("--crash", action="store_true", help="also take the lamp down, twice")
    p.add_argument("--only", metavar="A,B", help="just these: " + ", ".join(c[0] for c in CASES))
    p.add_argument("--skip", metavar="A,B", help="all but these")
    args = p.parse_args()

    try:
        suite = Suite(args)
    except (Failed, OSError, http.client.HTTPException) as e:
        sys.exit(f"{args.lamp}: {e}")
    failed = 1
    try:
        failed = suite.run()
    finally:
        try:
            suite.restore()
            print("the lamp is as it was found")
        except (Failed, Refused, OSError, http.client.HTTPException) as e:
            failed += 1
            print(f"FAIL  the lamp could not be put back: {e}")
    sys.exit(f"{failed} failed" if failed else 0)


if __name__ == "__main__":
    main()
