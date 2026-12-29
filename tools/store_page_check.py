#!/usr/bin/env python3
"""The lamp's store page (src/net/StorePage.html) in real browsers.

    pio run -e sim && python3 tools/module.py build --all
    uv run --with playwright tools/store_page_check.py [--browser firefox] [--only batch] [--shots DIR]

The simulator plays the lamp, a stand-in page the storefront, each on its own
port. Between the browser and the simulator sits a small proxy: it serves the
page as the firmware does and loses requests or answers when a check asks for
that. The modules are served unsigned, the simulated lamp is in developer mode.
"""
import argparse
import gzip
import hashlib
import json
import random
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MOVED = {"Лавовая лампа": "LavaLamp", "Костёр": "Bonfire", "Свеча": "Candle", "Угли": "Embers",
         "Дождь на стекле": "RainOnGlass", "Небо за окном": "SkyWindow", "Северное сияние": "Aurora",
         "Кот на окне": "WindowCat", "Летняя ночь": "SummerNight", "Листопад": "FallingLeaves",
         "Ночной поезд": "NightTrain", "Плющ": "Ivy"}


def fnv1a(text):
    h = 2166136261
    for b in text.encode():
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def su_hash(text):
    h = 0
    for b in text.encode():
        h = (h * 33 + b) & 0xFFFFFFFF
    return h


AURORA, CANDLE, TRAIN = fnv1a("Северное сияние"), fnv1a("Свеча"), fnv1a("Ночной поезд")


class Quiet(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        pass  # a browser closing its connection is not news


def serve(handler):
    s = Quiet(("127.0.0.1", 0), handler)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s, f"http://127.0.0.1:{s.server_port}"


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def answer(self, code, body=b"", kind="text/plain", **headers):
        self.send_response(code)
        for k, v in {"Content-Type": kind, "Content-Length": str(len(body)), **headers}.items():
            self.send_header(k.replace("_", "-"), v)
        self.end_headers()
        self.wfile.write(body)


SHOP = """<!doctype html><meta charset=utf-8><body style="background:#241a1b;color:#eee;font:18px sans-serif">
<h1>Витрина-заместитель</h1><script>
window.log=[];let lamp=null;
addEventListener('message',e=>{if(e.source!==parent)return;lamp=e.origin;log.push(e.data)});
window.say=m=>parent.postMessage({v:1,...m},lamp||'*');say({type:'hello'});
</script>"""


class Shop:
    """The storefront: a catalogue over the modules found in out/modules."""

    def __init__(self, modules):
        self.files, effects = {}, []
        for name, stem in MOVED.items():
            # Without the signature, if it has one: check_other_url needs a refusal.
            data = (modules / f"{stem}.slm").read_bytes()[:-384] + bytes(384)
            h = struct.unpack("<16I", data[:64])
            assert h[1] >> 16 == 2, f"{stem}.slm: not format 2, build it again"
            self.files[f"modules/{stem}-1.slm"] = data
            effects.append({"id": h[6], "name": name, "category": "Природа", "description": "", "author": "SmartLamp",
                            "version": h[7], "builtin": False, "params": [], "builds": [{
                                "target": 1, "format": 2, "abi": h[2], "matrix": [16, 16, 1], "exports": h[8],
                                "arena": h[5], "size": len(data), "flash": (h[3] + 4095) // 4096 * 4096,
                                "file": f"modules/{stem}-1.slm", "sha256": hashlib.sha256(data).hexdigest()}]})
        self.catalog = {"schema": 1, "firmware": None, "withdrawn": [], "effects": effects}
        self.redirect = None
        shop = self

        class H(Handler):
            def do_GET(self):
                path = self.path.split("?")[0].removeprefix("/shop/")
                if shop.redirect:
                    return self.answer(301, Location=shop.redirect, Access_Control_Allow_Origin="*")
                if path == "":
                    return self.answer(200, SHOP.encode(), "text/html")
                if path == "catalog.json":
                    return self.answer(200, json.dumps(shop.catalog).encode(), "application/json", Access_Control_Allow_Origin="*")
                if path in shop.files:
                    return self.answer(200, shop.files[path], Access_Control_Allow_Origin="*")
                self.answer(404)

        self.server, base = serve(H)
        self.url = base + "/shop"  # no slash at the end: the page adds it

    def build(self, id):
        return next(e for e in self.catalog["effects"] if e["id"] == id)["builds"][0]


class Lamp:
    """The simulator behind a proxy that serves the page and can lose things."""

    def __init__(self, program, shop, *options, password=""):
        self.dir = tempfile.TemporaryDirectory(prefix="store-page-")
        port = random.randrange(20000, 30000)
        self.sim = f"http://127.0.0.1:{port}"
        self.process = subprocess.Popen(
            [program, "--port", str(port), "--store", "--state", self.dir.name, "--restart-ms", "1200",
             "--password", password, *options], stdout=subprocess.DEVNULL)
        self.auth = f"auth={su_hash(password):x}" if password else ""
        self.lose = lambda method, path: None
        self.restarts, self.posts = 0, []
        page = subprocess.run([sys.executable, "src/net/StorePage.py", shop.url, "-"], cwd=ROOT, check=True,
                              capture_output=True).stdout
        lamp = self

        class H(Handler):
            def do_GET(self):
                self.go(None)

            def do_POST(self):
                self.go(self.rfile.read(int(self.headers.get("Content-Length") or 0)))

            def go(self, body):
                path = self.path.split("?")[0]
                if path == "/store":
                    return self.answer(200, page, "text/html; charset=utf-8", Content_Encoding="gzip",
                                       X_Frame_Options="DENY", Cache_Control="no-cache")
                if not path.startswith("/module"):
                    return self.answer(200, "<title>Панель</title>".encode(), "text/html")
                fate = lamp.lose(self.command, self.path)
                if fate == "request":
                    self.close_connection = True
                    return
                code, reply = lamp.ask(self.command, self.path, body)
                if self.command == "POST" and code == 202:
                    lamp.posts.append(self.path)
                    if path == "/module/restart":
                        lamp.restarts += 1
                if code == 0 or fate == "answer":
                    self.close_connection = True
                    return
                self.answer(code, reply, "application/json")

        self.server, self.url = serve(H)
        for _ in range(100):
            if self.ask("GET", "/module?" + self.auth)[0]:
                break
            time.sleep(0.05)
        self.ask("POST", "/module/dev?on=1&" + self.auth, b"")

    def ask(self, method, path, body=None):
        try:
            with urllib.request.urlopen(urllib.request.Request(self.sim + path, body, method=method), timeout=5) as r:
                return r.status, r.read()
        except urllib.error.HTTPError as e:
            return e.code, b""
        except OSError:
            return 0, b""

    def state(self):
        for _ in range(100):
            code, body = self.ask("GET", "/module?" + self.auth)
            if code == 200:
                return json.loads(body)
            time.sleep(0.1)
        raise AssertionError("the simulator is gone")

    def installed(self):
        return {m["id"]: m["state"] for m in self.state()["list"]}

    def install(self, shop, *ids):
        """Past the page, to prepare a check."""
        for id in ids:
            data = shop.files[shop.build(id)["file"]]
            body = len(data) - 384
            for at in [*range(0, body, 1056), body]:
                piece = data[at:min(at + 1056, body)] if at < body else data[at:]
                while self.ask("POST", f"/module?at={at}&more=1&{self.auth}", piece)[0] != 202:
                    time.sleep(0.02)
            while self.state()["next"]:
                time.sleep(0.02)
        self.ask("POST", "/module/restart?" + self.auth, b"")
        time.sleep(1)
        assert set(ids) <= set(self.installed())

    def close(self):
        self.server.shutdown()
        self.process.terminate()
        self.process.wait()
        self.dir.cleanup()


class Page:
    def __init__(self, context, lamp, query=""):
        self.page = context.new_page()
        self.errors = []
        self.page.on("pageerror", lambda e: self.errors.append(str(e)))
        self.console = []
        self.page.on("console", lambda m: self.console.append(m.text))
        self.page.goto(lamp.url + "/store" + query)
        self.box = self.page.locator("dialog")

    @property
    def shop(self):
        return next(f for f in self.page.frames if f != self.page.main_frame)

    def ready(self):
        self.page.locator("#cover").wait_for(state="hidden", timeout=15000)
        self.shop.wait_for_function("log.some(m => m.type === 'state')")
        return self

    def say(self, **message):
        self.shop.evaluate("m => say(m)", message)

    def heard(self):
        return self.shop.evaluate("log")

    def result(self, n=1):
        self.shop.wait_for_function("n => log.filter(m => m.type === 'result').length >= n", arg=n, timeout=60000)
        return [m for m in self.heard() if m["type"] == "result"][n - 1]

    def title(self, pattern, timeout=60000):
        self.box.locator("h2", has_text=re.compile(pattern)).wait_for(timeout=timeout)

    def click(self, name):
        self.box.get_by_role("button", name=name, exact=True).click()

    def done(self):
        """The installation has ended well: the storefront knows, the window is gone."""
        self.asked = getattr(self, "asked", 0) + 1
        assert self.result(self.asked)["ok"], self.result(self.asked)
        self.box.wait_for(state="hidden")

    def shot(self, name):
        if SHOTS:
            size = self.page.viewport_size["width"]
            self.page.screenshot(path=SHOTS / f"{name}-{size}.png")


# ---------------------------------------------------------------- checks ----

def check_one(open, shop, lamp):
    """One effect: asks here, installs, restarts once, tells the storefront."""
    p = open().ready()
    p.shot("shop")
    p.say(type="install", ids=[AURORA])
    p.title("Установить «Северное сияние»")
    assert p.box.get_by_role("button", name="Установить").is_disabled(), "clickable the moment it appears"
    p.page.wait_for_timeout(700)
    p.shot("ask")
    assert not lamp.posts, "changed before the click"
    p.click("Установить")
    p.title("Устанавливаем")
    p.done()
    assert lamp.installed().get(AURORA) == "ok" and lamp.restarts == 1
    steps = [m for m in p.heard() if m["type"] == "progress"]
    assert steps and steps[-1]["done"] == steps[-1]["total"]
    assert AURORA in [m["id"] for m in [m for m in p.heard() if m["type"] == "state"][-1]["state"]["list"]]
    p.say(type="install", ids=[AURORA])
    p.title("Всё уже на месте")


def check_batch(open, shop, lamp):
    """All twelve with one restart; then an update of one, and removal."""
    p = open().ready()
    p.say(type="restore")
    p.title("Установить 12 эффектов")
    p.shot("batch")
    p.click("Установить")
    p.box.get_by_text("Записываем").wait_for()
    p.shot("work")
    p.box.get_by_text("перезапускается").wait_for(timeout=60000)
    p.shot("restart")
    p.done()
    assert len(lamp.installed()) == 12 and lamp.restarts == 1, (len(lamp.installed()), lamp.restarts)

    newer(shop, CANDLE)
    p.say(type="update")
    p.title("Обновить «Свеча»")
    p.click("Обновить")
    p.done()
    assert next(m for m in lamp.state()["list"] if m["id"] == CANDLE)["version"] == 2

    p.say(type="remove", id=TRAIN)
    p.title("Удалить «Ночной поезд»")
    p.shot("remove")
    p.click("Удалить")
    p.done()
    assert TRAIN not in lamp.installed() and len(lamp.installed()) == 11


def newer(shop, id):
    e = next(e for e in shop.catalog["effects"] if e["id"] == id)
    build = e["builds"][0]
    data = bytearray(shop.files[build["file"]])
    struct.pack_into("<I", data, 28, 2)
    shop.files[build["file"]] = bytes(data)
    build["sha256"] = hashlib.sha256(data).hexdigest()
    e["version"] = 2


def check_cancel(open, shop, lamp):
    """«Отмена» and Esc change nothing; requests meanwhile open no second window."""
    p = open().ready()
    p.say(type="install", ids=[AURORA])
    p.say(type="remove", id=CANDLE)
    p.title("Установить")
    p.click("Отмена")
    r = p.result(1)
    assert not r["ok"] and not r["error"]
    p.say(type="install", ids=[AURORA])
    p.title("Установить")
    p.page.keyboard.press("Escape")
    assert not p.result(2)["ok"]
    p.page.wait_for_timeout(300)
    assert not p.box.is_visible() and not lamp.posts


def check_bad_wifi(open, shop, lamp):
    """Requests and answers get lost, and the installation still ends well."""
    p = open().ready()
    dice = random.Random(7)
    lamp.lose = lambda method, path: dice.choice(["request", "answer", None, None, None, None])
    p.say(type="install", ids=[AURORA, TRAIN])
    p.title("Установить 2 эффекта")
    p.click("Установить")
    p.done()
    lamp.lose = lambda method, path: None
    assert lamp.installed() == {AURORA: "ok", TRAIN: "ok"}, lamp.installed()


def check_lost(open, shop, lamp):
    """The lamp goes away half way: said so, and what it had is still there."""
    lamp.install(shop, CANDLE)
    p = open().ready()
    lamp.lose = lambda method, path: "request" if gone else None
    gone = []
    p.say(type="install", ids=[TRAIN])
    p.title("Установить")
    p.click("Установить")
    p.box.get_by_text("Записываем").wait_for()
    gone.append(1)
    p.title("Не получилось", timeout=110000)
    p.shot("lost")
    gone.clear()
    assert lamp.installed() == {CANDLE: "ok"}


def check_full(open, shop, lamp):
    """No room: names what could go, waits for a sufficient choice, does both."""
    lamp.install(shop, CANDLE, TRAIN)
    free = lamp.state()["free"]
    assert free < shop.build(AURORA)["flash"], free
    p = open().ready()
    p.say(type="install", ids=[AURORA])
    p.title("Установить")
    p.page.wait_for_timeout(700)
    p.shot("full")
    assert p.box.get_by_role("button", name="Установить").is_disabled()
    p.box.get_by_label("Свеча").check()
    p.click("Установить")
    p.done()
    assert lamp.installed() == {TRAIN: "ok", AURORA: "ok"}, lamp.installed()


full_options = ["--firmware", str(0xFF000 - 4 * 4096)]


def check_damaged(open, shop, lamp):
    """A file that is not the catalogue's: nothing reaches the lamp."""
    data = bytearray(shop.files[shop.build(AURORA)["file"]])
    data[1000] ^= 1
    shop.files[shop.build(AURORA)["file"]] = bytes(data)
    p = open().ready()
    p.say(type="install", ids=[CANDLE, AURORA])
    p.title("Установить")
    p.click("Установить")
    p.title("Не получилось")
    p.box.get_by_text("скачался с ошибкой").wait_for()
    p.shot("damaged")
    p.click("Понятно")
    assert not p.result()["ok"] and p.result()["error"] and not lamp.posts


def check_offline(open, shop, lamp):
    """No storefront: says why, and the memory can still be cleared."""
    lamp.install(shop, CANDLE, AURORA)
    shop.server.shutdown()
    shop.server.server_close()
    p = open()
    p.page.get_by_role("heading", name="Витрина не открылась").wait_for()
    p.page.get_by_text("свободно").wait_for()
    p.shot("offline")
    p.page.get_by_role("listitem").filter(has_text="Свеча").get_by_role("button", name="Удалить").click()
    p.title("Удалить «Свеча»")
    p.click("Удалить")
    p.title("Готово")
    p.click("Закрыть")
    p.page.get_by_role("listitem").filter(has_text="Свеча").wait_for(state="detached")
    assert lamp.installed() == {AURORA: "ok"}


def check_redirect(open, shop, lamp):
    """The address now leads to another site: said so, and that site is not obeyed."""
    other = Shop(ARGS.modules)
    shop.redirect = other.url + "/"
    p = open()
    p.page.get_by_role("heading", name="Витрина переехала").wait_for()
    p.shot("moved")
    p.page.wait_for_timeout(500)
    p.shop.evaluate("say({type: 'hello'}); say({type: 'install', ids: [%d]})" % AURORA)
    p.page.wait_for_timeout(500)
    assert not p.box.is_visible() and not p.heard()


def check_strangers(open, shop, lamp):
    """Messages that do not come from the storefront's frame are ignored."""
    p = open().ready()
    p.page.evaluate("id => postMessage({v: 1, type: 'install', ids: [id]}, '*')", AURORA)
    # Another site's frame next to the storefront's, saying the same words.
    p.page.evaluate("url => { const f = document.createElement('iframe'); f.src = url; document.body.append(f); }",
                    Shop(ARGS.modules).url + "/")
    p.page.wait_for_timeout(700)
    p.page.frames[-1].evaluate("id => say({type: 'install', ids: [id]})", AURORA)
    p.page.wait_for_timeout(400)
    assert not p.box.is_visible()
    p.say(type="install", ids=["<b>", -1, 1e99])
    p.title("Всё уже на месте")
    p.click("Понятно")
    p.say(type="remove", id="../x")
    p.page.wait_for_timeout(400)
    assert not p.box.is_visible() and not lamp.posts


def check_password(open, shop, lamp):
    """Asks for the panel password, keeps it as the panel does, never tells it."""
    p = open()
    p.title("Пароль панели")
    p.shot("password")
    p.box.get_by_label("Пароль панели").fill("не тот")
    p.click("Войти")
    p.box.get_by_text("Пароль не подошёл").wait_for()
    p.box.get_by_label("Пароль панели").fill("тайна 42")
    p.click("Войти")
    p.ready()
    secret = su_hash("тайна 42")
    assert p.page.evaluate("JSON.parse(localStorage.auth)") == secret
    p.say(type="install", ids=[AURORA])
    p.title("Установить")
    p.click("Установить")
    p.done()
    assert lamp.installed() == {AURORA: "ok"}
    told = json.dumps(p.heard())
    assert str(secret) not in told and f"{secret:x}" not in told
    again = open().ready()  # the panel's login is enough
    assert not again.box.is_visible()


password_options = {"password": "тайна 42"}


def check_busy(open, shop, lamp):
    """Another tab is installing: waits, and says so if it does not end."""
    p = open().ready()
    data, stop = shop.files[shop.build(TRAIN)["file"]], threading.Event()

    def other():
        while not stop.is_set():
            lamp.ask("POST", "/module?at=0&more=1", data[:1056])
            time.sleep(1)

    threading.Thread(target=other, daemon=True).start()
    time.sleep(0.3)
    p.say(type="install", ids=[AURORA])
    p.title("Не получилось", timeout=30000)
    p.box.get_by_text("с другой вкладки").wait_for()
    p.shot("busy")
    stop.set()
    assert not lamp.posts


def check_crashed(open, shop, lamp):
    """An effect the lamp switched off can be tried again."""
    lamp.install(shop, AURORA)
    lamp.ask("POST", "/api/effect", "Северное сияние".encode())
    for _ in range(100):
        if lamp.installed().get(AURORA) == "off":
            break
        time.sleep(0.2)
    p = open().ready()
    p.say(type="enable", id=AURORA)
    p.title("Включить «Северное сияние»")
    p.shot("enable")
    p.click("Включить")
    p.done()


crashed_options = ["--crash", "Северное сияние", "--crash-after", "1"]


def check_other_url(open, shop, lamp):
    """?url= works in developer mode, after a question, and not without it."""
    other = Shop(ARGS.modules)
    p = open("?url=" + other.url)
    p.title("Открыть другую витрину")
    p.shot("other-url")
    p.click("Открыть")
    p.ready()
    assert p.shop.url.startswith(other.url)
    p.page.locator("#note", has_text=other.url).wait_for()
    p.shot("dev")
    lamp.ask("POST", "/module/dev?on=0", b"")
    p = open("?url=" + other.url)
    p.title("Адрес из ссылки не открыт")
    p.click("Понятно")
    p.ready()
    assert p.shop.url.startswith(shop.url)
    p.say(type="install", ids=[AURORA])
    p.title("Установить")
    p.click("Установить")
    p.title("Не получилось")  # unsigned
    p.shot("unsigned")
    assert lamp.installed() == {}


def main():
    global SHOTS, ARGS
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("--sim", default=ROOT / ".pio/build/sim/program", type=Path)
    a.add_argument("--modules", default=ROOT / "out/modules", type=Path)
    a.add_argument("--browser", action="append", choices=("chromium", "firefox", "webkit"))
    a.add_argument("--only", action="append", default=[])
    a.add_argument("--width", type=int, default=360)
    a.add_argument("--shots", type=Path)
    ARGS = a.parse_args()
    SHOTS = ARGS.shots
    from playwright.sync_api import sync_playwright

    checks = {n[6:]: f for n, f in globals().items() if n.startswith("check_")}
    failed = 0
    with sync_playwright() as pw:
        for name in ARGS.browser or ("chromium", "firefox", "webkit"):
            browser = getattr(pw, name).launch()
            for check, fn in checks.items():
                if ARGS.only and check not in ARGS.only:
                    continue
                options = globals().get(check + "_options", [])
                shop = Shop(ARGS.modules)
                lamp = Lamp(ARGS.sim, shop, *options) if isinstance(options, list) else Lamp(ARGS.sim, shop, **options)
                context = browser.new_context(viewport={"width": ARGS.width, "height": 740 if ARGS.width < 700 else 800})
                context.set_default_timeout(15000)
                pages, start = [], time.time()

                def open(query=""):
                    pages.append(Page(context, lamp, query))
                    return pages[-1]

                try:
                    fn(open, shop, lamp)
                    errors = [e for p in pages for e in p.errors]
                    assert not errors, errors
                    print(f"ok    {name:9}{check:12}{time.time() - start:6.1f} s", flush=True)
                except Exception as e:
                    failed += 1
                    print(f"FAIL  {name:9}{check:12}{type(e).__name__}: {str(e)[:600]}", flush=True)
                    for p in pages:
                        print("      ", *p.console[-5:], *p.errors, sep="\n        ", flush=True)
                    if pages and SHOTS:
                        pages[-1].page.screenshot(path=SHOTS / f"FAIL-{name}-{check}.png")
                finally:
                    context.close()
                    lamp.close()
                    shop.server.shutdown()
            browser.close()
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
