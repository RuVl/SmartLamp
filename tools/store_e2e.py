#!/usr/bin/env python3
"""The whole store as a buyer meets it: the real storefront with the real catalogue
and modules, inside the lamp's own page, in front of a simulated lamp.

    uv run --with playwright tools/store_e2e.py                  # builds what is missing, then checks
    uv run --with playwright tools/store_e2e.py --no-build --only full --width 360 --shots out/shots

Everything is signed with a key made for the run and thrown away after it; the
store's own keys are not needed. Each check gets a store and a lamp of its own.
The store stands at the root of its address in half of the runs and deep under a
path in the others, always on plain http: nothing in it may care.

The browser is a phone, a tablet and a desktop. Each picture taken with --shots
is also a check that nothing is cut off or sticks out.

store/test has the same storefront against a made-up lamp, in every state;
tools/store_page_check.py has the lamp's page against a made-up storefront. This
one is for what only shows when the parts meet.
"""
import argparse
import contextlib
import hashlib
import io
import json
import random
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from argparse import Namespace
from http.server import ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import module  # noqa: E402
import store  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
SIM = ROOT / ".pio/build/sim/program"
SECTOR = 4096
MEGABYTE = 0xFF000  # what the firmware and the modules share
FORMER = ["Лавовая лампа", "Костёр", "Свеча", "Угли", "Дождь на стекле", "Небо за окном",
          "Северное сияние", "Кот на окне", "Летняя ночь", "Листопад", "Ночной поезд", "Плющ"]
SIZES = {360: 740, 768: 1024, 1440: 900}


def kb(n):
    return f"{n // 1024}\u00a0КБ"


# ---------------------------------------------------------------- the store --

def make_key(work):
    """A key pair nobody has: -> (private, public) files."""
    private, public = work / "test.pem", work / "test.pub"
    subprocess.run(["openssl", "genrsa", "-out", private, "3072"], check=True, capture_output=True)
    subprocess.run(["openssl", "rsa", "-in", private, "-pubout", "-out", public], check=True, capture_output=True)
    return private, public


def assemble(out, key):
    """out/store as `store.py build` makes it, from its own compiled parts."""
    modulus = subprocess.run(["openssl", "rsa", "-in", key, "-noout", "-modulus"], check=True, capture_output=True, text=True).stdout
    real = store.public_keys
    store.public_keys = lambda: [int(modulus.strip().removeprefix("Modulus="), 16)]
    try:
        store.cmd_assemble(Namespace(compiled=store.PARTS / "compiled", described=store.PARTS / "described", out=out,
                                     sign=key, previous=None, domain="", no_preview=False))
    finally:
        store.public_keys = real


class Shop:
    """A copy of the store on an address of its own."""

    def __init__(self, built, work, path):
        self.root = Path(tempfile.mkdtemp(dir=work))
        self.dir = self.root / path if path else self.root
        shutil.copytree(built, self.dir, dirs_exist_ok=True)
        self.path = "/" + path + "/" if path else "/"
        self.catalog = json.loads((self.dir / "catalog.json").read_text(encoding="utf-8"))
        self.missed, self.port = [], 0
        self.open()

    def open(self):
        shop = self

        class Handler(store.Handler):
            def send_error(self, code, *rest):
                shop.missed.append(self.path)
                super().send_error(code, *rest)

        class Quiet(ThreadingHTTPServer):
            daemon_threads = True

            def handle_error(self, *_):
                pass  # a browser closing its connection is not news

        self.server = Quiet(("127.0.0.1", self.port), lambda *a: Handler(*a, directory=str(self.root)))
        self.port = self.server.server_port
        self.url = f"http://127.0.0.1:{self.port}{self.path}"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()

    def effect(self, name):
        return next(e for e in self.catalog["effects"] if e["name"] == name)

    @property
    def for_sale(self):
        return [e for e in self.catalog["effects"] if not e["builtin"]]

    def flash(self, *names):
        return sum(self.effect(n)["builds"][0]["flash"] for n in names)

    def file(self, name):
        return self.dir / self.effect(name)["builds"][0]["file"]

    def publish(self, name, key, version):
        """The next version of an effect, or the same one signed by somebody else."""
        effect, path = self.effect(name), self.file(name)
        body = bytearray(path.read_bytes()[:-module.TRAILER])
        struct.pack_into("<I", body, 28, version)  # Header::version
        data = bytes(body) + module.sign(bytes(body), key)
        path.write_bytes(data)
        effect["version"] = version
        effect["builds"][0]["sha256"] = hashlib.sha256(data).hexdigest()
        (self.dir / "catalog.json").write_text(json.dumps(self.catalog, ensure_ascii=False), encoding="utf-8")


# ----------------------------------------------------------------- the lamp --

def vacant(port):
    with contextlib.suppress(OSError), socket.create_server(("127.0.0.1", port)):
        return True
    return False


class Lamp:
    """The simulator, which serves the lamp's store page as the lamp does."""

    def __init__(self, shop, public, work, *options, password=""):
        self.password = password
        self.options = [str(ARGS.sim), "--store", "--key", str(public), "--store-url", shop.url, "--restart-ms", "1200",
                        "--state", tempfile.mkdtemp(dir=work), "--password", password, *options]
        if "--firmware" not in options:
            self.options += ["--firmware", str(shop.catalog["firmware"]["size"])]
        # Below the range outgoing connections are numbered from: during a restart
        # the port is free, and one of those could take it.
        self.port = next(p for p in iter(lambda: random.randrange(20000, 32000), None) if vacant(p))
        self.url = f"http://127.0.0.1:{self.port}"
        self.on()

    def on(self):
        self.process = subprocess.Popen([*self.options, "--port", str(self.port)], stdout=subprocess.DEVNULL)
        self.state()

    def off(self):
        self.process.send_signal(signal.SIGKILL)  # the plug, not the switch
        self.process.wait()

    def ask(self, path, body=None):
        if self.password:
            path += f"?auth={module.su_hash(self.password)}"
        with urllib.request.urlopen(urllib.request.Request(self.url + path, body), timeout=5) as r:
            return r.read()

    def state(self, seconds=30):
        end = time.time() + seconds
        while time.time() < end:
            with contextlib.suppress(OSError, ValueError):
                s = json.loads(self.ask("/module"))
                if not s["done"]:
                    return s
            time.sleep(0.1)
        raise AssertionError("the simulator does not answer")

    def installed(self):
        return {m["name"]: m["state"] for m in self.state()["list"] if m["state"] != "builtin"}

    def listed(self):
        """What the panel offers to switch on."""
        self.state()
        return {e for c in json.loads(self.ask("/api/state"))["categories"] for e in c["effects"]}

    def show(self, name):
        self.ask("/api/effect", name.encode())

    def put(self, shop, *names):
        """Past the store, to prepare a check."""
        with contextlib.redirect_stdout(io.StringIO()):
            module.cmd_install(Namespace(lamp=f"127.0.0.1:{self.port}", password=self.password,
                                         file=[shop.file(n) for n in names]))
        assert set(names) <= set(self.installed())


# -------------------------------------------------------------- the browser --

# What a person would call sloppy: a page wider than its window, a word that does
# not fit its box, a button behind the window's edge.
SLOPPY = """() => {
    const out = [], root = document.documentElement;
    if (root.scrollWidth > innerWidth) out.push(`page is ${root.scrollWidth} wide in ${innerWidth}`);
    for (const e of document.querySelectorAll('h1,h2,h3,p,a,button,label,strong,span,small,dt,dd,li,output')) {
        if (!e.checkVisibility() || e.closest('.sr, .skip, .chips, svg') || !e.textContent.trim()) continue;
        const r = e.getBoundingClientRect();
        if (r.width < 2) continue;
        if (getComputedStyle(e).overflowY === 'hidden' && e.scrollHeight > e.clientHeight + 2)
            out.push(`cut below: ${e.textContent.trim().slice(0, 60)}`);
        if (e.scrollWidth > e.clientWidth + 1 && getComputedStyle(e).display !== 'inline' && getComputedStyle(e).overflowX !== 'visible')
            out.push(`cut: ${e.textContent.trim().slice(0, 60)}`);
        if (r.left < -1 || r.right > innerWidth + 1) out.push(`outside: ${e.textContent.trim().slice(0, 60)}`);
    }
    return out;
}"""


# Every message between the frames, with its time: into the browser's log.
HEAR = """addEventListener('message', (e) => {
    const m = e.data, s = m?.state;
    console.log(parent === window ? 'storefront says' : 'lamp says', JSON.stringify(s ? {...m, state:
        {next: s.next, done: s.done, error: s.error, free: s.free, list: s.list.map((x) => x.name + ' ' + x.state)}} : m));
});"""


class Tab:
    def __init__(self, context, name):
        self.page, self.name = context.new_page(), name
        self.errors, self.asked, self.shots = [], [], 0
        self.began, self.talk = time.time(), []  # what the lamp and the two pages said, for a failure
        self.page.add_init_script(HEAR)
        self.page.on("console", lambda m: self.note("console", m.text) if not m.text.startswith("[.WebGL") else None)
        self.page.on("requestfailed", lambda r: self.note("no answer", f"{r.method} {r.url} {r.failure}"))
        self.page.on("response", lambda r: self.note(r.status, f"{r.request.method} {r.url}") if "/module" in r.url else None)
        self.page.on("pageerror", lambda e: self.errors.append(str(e)))
        self.page.on("request", lambda r: self.asked.append(r.url))
        self.shop = self.page  # where the storefront is: here, or in the lamp page's frame
        self.box = self.page.locator("dialog#box")

    def note(self, kind, text):
        self.talk.append(f"{time.time() - self.began:7.2f}  {kind}  {text}")

    def visit(self, shop, tail=""):
        self.page.goto(shop.url + tail)
        self.shop.locator(".lamp").first.wait_for()
        return self

    def enter(self, lamp):
        """From the lamp's panel: its page, with the storefront in a frame."""
        self.page.goto(lamp.url + "/store")
        self.shop = self.page.frame_locator("#shop")
        return self

    def ready(self):
        self.shop.locator(".lamp").first.wait_for()
        self.shop.locator(".mem-key").wait_for()
        return self

    def card(self, name):
        return self.shop.locator(".lamp", has=self.shop.get_by_text(name, exact=True))

    def tag(self, name, text):
        self.card(name).locator(".tag", has_text=re.compile(f"^{text}$")).wait_for()

    def open(self, name):
        self.card(name).locator("a").click()
        self.shop.locator("#sheet-title", has_text=name).wait_for()
        return self.shop.locator("#sheet")

    def order(self, name):
        self.shop.locator(".sheet-do").get_by_role("button", name=name, exact=True).click()

    def dock(self, text, timeout=60000):
        self.shop.locator("#dock", has_text=text).wait_for(timeout=timeout)

    def asks(self, title, *texts, timeout=15000):
        """The lamp's own window."""
        self.box.locator("h2", has_text=title).wait_for(timeout=timeout)
        for t in texts:
            self.box.get_by_text(t).first.wait_for()

    def answer(self, name):
        self.box.get_by_role("button", name=name, exact=True).click()

    def shot(self, what):
        self.page.wait_for_timeout(350)
        for frame in self.page.frames:
            if frame == self.page.main_frame or "lamp=1" in frame.url:
                # What the open window covers is not looked at, and is not checked.
                problems = frame.evaluate(SLOPPY)
                assert not problems, f"{what}: {problems[:5]}"
        self.shots += 1
        if ARGS.shots:
            width = self.page.viewport_size["width"]
            self.page.screenshot(path=ARGS.shots / f"{self.name}-{width}-{self.shots}-{what}.png")

    def pixels(self):
        """What the open effect's lamp shows now."""
        frame = next((f for f in self.page.frames if "lamp=1" in f.url), self.page.main_frame)
        return bytes(frame.evaluate("""async () => {
            for (let i = 0; i < 200; ++i) {
                const show = document.querySelector('#sheet canvas')?.lamp?.show;
                if (show && show.pixels.some((v) => v)) return [...show.pixels];
                await new Promise((r) => setTimeout(r, 50));
            }
            return [];
        }"""))


# --------------------------------------------------------------- the checks --

def check_look(tab, shop, lamp):
    """Somebody sent a link: every effect on the shelves, alive, with its true size."""
    t = tab().visit(shop)
    t.shot("top")
    for _ in range(10):  # the big lamp's own round
        t.shop.get_by_role("button", name="Другой эффект").click()
        assert not (cut := t.page.evaluate(SLOPPY)), cut
    assert t.shop.locator(".lamp").count() == len(shop.catalog["effects"])
    for e in shop.for_sale:
        t.tag(e["name"], kb(e["builds"][0]["flash"]))
        assert 40 <= len(e["description"]) <= 200, e["name"]
    t.shop.locator("#howto").scroll_into_view_if_needed()
    t.shot("howto")

    t.shop.get_by_role("button", name="Небо", exact=True).click()
    assert t.shop.locator(".shelf h2").all_text_contents() == ["Небо"]
    t.shop.get_by_role("button", name="Все", exact=True).click()
    t.shop.locator("#search").fill("дождь")
    t.card("Дождь на стекле").wait_for()
    assert t.shop.locator(".lamp").count() < 5
    t.shot("search")
    t.shop.locator("#search").fill("")


def check_every_effect(tab, shop, lamp):
    """Each of the store's effects opens by its link, moves, and answers its knobs."""
    t = tab()
    for e in shop.for_sale:
        t.page.goto("about:blank")
        t.visit(shop, f"#/{e['id']}")
        t.shop.locator("#sheet-title", has_text=e["name"]).wait_for()
        lit = t.pixels()
        assert sum(lit) > 2500, f"{e['name']} opens on a dark lamp"
        t.page.wait_for_timeout(700)
        assert t.pixels() != lit, f"{e['name']} stands still"
        assert t.shop.locator(".knob").count() == len(e["params"]), e["name"]
        for p in e["params"]:
            told = t.page.evaluate("""([key, value]) => document.querySelector('#sheet canvas').lamp.show.set(key, value)""",
                                   [p["key"], 1 if p["kind"] == "button" else p["def"]])
            assert told, f"{e['name']}: the preview does not know {p['key']}"
        t.shot(Path(e["builds"][0]["file"]).stem)


def check_knobs(tab, shop, lamp):
    """A colour, a choice, a slider and a button change the picture; the link is short and right."""
    t = tab().visit(shop)
    sheet = t.open("Лавовая лампа")
    assert t.page.url == shop.url + "#/lavovaya-lampa"
    before = t.pixels()
    sheet.get_by_label("Жидкость").fill("#0030ff")
    t.page.wait_for_timeout(1200)
    after = t.pixels()
    assert sum(after[2::3]) > sum(before[2::3]) * 1.5, "the liquid did not turn blue"
    t.shot("blue-lava")
    sheet.get_by_role("button", name="Вернуть как было").click()
    assert sheet.get_by_label("Жидкость").input_value() != "#0030ff"
    t.page.keyboard.press("Escape")
    sheet.wait_for(state="hidden")

    sheet = t.open("Свеча")
    lit = sum(t.pixels())
    sheet.get_by_role("button", name="Задуть").click()
    t.page.wait_for_timeout(1200)
    assert sum(t.pixels()) < lit * 0.7, "the candle still burns"


def check_install(tab, shop, lamp):
    """One effect from its page. The memory shrinks by exactly what the card said."""
    t = tab().enter(lamp).ready()
    t.shot("empty-lamp")
    free = lamp.state()["free"]
    t.open("Северное сияние")
    t.shot("sheet")
    t.order("Установить")
    t.asks("Установить «Северное сияние»?", f"Займёт {shop.flash('Северное сияние') // 1024} КБ")
    t.dock("Подтвердите в окне лампы")
    t.page.wait_for_timeout(700)
    t.shot("ask")
    t.answer("Установить")
    t.dock("«Северное сияние» на лампе")
    t.shot("done")
    t.shop.locator(".sheet-do", has_text="Стоит на лампе").wait_for()
    assert lamp.installed() == {"Северное сияние": "ok"}
    assert "Северное сияние" in lamp.listed(), "the panel does not offer it"
    assert free - lamp.state()["free"] == shop.flash("Северное сияние"), "the card lied about the size"
    # Said no: nothing changes.
    t.page.keyboard.press("Escape")
    t.open("Угли")
    t.order("Установить")
    t.asks("Установить «Угли»?")
    t.answer("Отмена")
    t.dock("Ничего не изменилось")
    assert lamp.installed() == {"Северное сияние": "ok"}


def check_several(tab, shop, lamp):
    """Three picked on the shelves, one of them the store's biggest; then one goes."""
    names = ["Свеча", "Кот на окне", "Лотос"]
    t = tab().enter(lamp).ready()
    free = lamp.state()["free"]
    for n in names:
        t.card(n).locator(".pick").click()
    t.dock(f"Займут {kb(shop.flash(*names))}")
    t.shot("picked")
    t.shop.locator("#dock").get_by_role("button", name="Установить").click()
    t.asks("Установить 3 эффекта?", *names, f"Займут {shop.flash(*names) // 1024} КБ")
    t.page.wait_for_timeout(700)
    t.shot("ask")
    t.answer("Установить")
    t.asks("Устанавливаем")
    t.shot("work")
    t.dock("Готово: 3 эффекта на лампе")
    t.shot("done")
    assert lamp.installed() == dict.fromkeys(names, "ok")
    assert free - lamp.state()["free"] == shop.flash(*names)
    t.shop.locator(".mem-key", has_text=kb(lamp.state()["free"])).wait_for()

    t.shop.locator(".installed").get_by_role("button", name="Удалить «Лотос»").click()
    t.asks("Удалить «Лотос»?", f"Освободится {shop.flash('Лотос') // 1024} КБ")
    t.page.wait_for_timeout(700)
    t.shot("remove")
    t.answer("Удалить")
    t.dock("«Лотос» удалён")
    t.tag("Лотос", kb(shop.flash("Лотос")))
    assert "Лотос" not in lamp.installed() and "Лотос" not in lamp.listed()


def check_set(tab, shop, lamp):
    """The ready set of twelve on an empty lamp. The longest work there is; --repeat it to catch what is rare."""
    t = tab().enter(lamp).ready()
    t.shop.get_by_role("button", name="Поставить набор").click()
    t.asks("Установить 12 эффектов?")
    t.answer("Установить")
    t.dock("Набор на лампе")
    t.box.wait_for(state="hidden", timeout=5000)
    assert lamp.installed() == dict.fromkeys(FORMER, "ok")


def check_everything(tab, shop, lamp):
    """The twelve that used to be built in, with one button; then all the rest: they fit."""
    t = tab().enter(lamp).ready()
    t.shop.get_by_role("button", name="Поставить набор").click()
    t.asks("Установить 12 эффектов?")
    t.page.wait_for_timeout(700)
    t.shot("ask-12")
    t.answer("Установить")
    t.dock("Набор на лампе", timeout=120000)
    assert set(lamp.installed()) == set(FORMER)
    rest = [e["name"] for e in shop.for_sale if e["name"] not in FORMER]
    for n in rest:
        t.card(n).locator(".pick").click()
    t.shop.locator("#dock").get_by_role("button", name="Установить").click()
    t.asks(f"Установить {len(rest)}")
    t.answer("Установить")
    t.dock("Готово", timeout=120000)
    assert len(lamp.installed()) == len(shop.for_sale)
    t.page.evaluate("scrollTo(0, 0)")
    t.shop.locator("#mine").scroll_into_view_if_needed()
    t.shot("all-installed")


def check_update(tab, shop, lamp):
    """Two effects have a newer version: one button, the settings stay."""
    lamp.put(shop, "Угли", "Плющ", "Свеча")
    for n in ("Угли", "Плющ"):
        shop.publish(n, KEY, 2)
    t = tab().enter(lamp).ready()
    t.shop.locator(".note.new", has_text="Вышли обновления: 2").wait_for()
    t.tag("Угли", "есть обновление")
    t.shot("news")
    t.shop.get_by_role("button", name="Обновить всё").click()
    t.asks("Обновить 2 эффекта?", "Угли", "Плющ")
    t.answer("Обновить")
    t.dock("Эффекты обновлены")
    versions = {m["name"]: m["version"] for m in lamp.state()["list"]}
    assert versions == {"Угли": 2, "Плющ": 2, "Свеча": 1}, versions
    t.tag("Угли", "установлен")


def check_full(tab, shop, lamp):
    """No room: the store says so before, the lamp offers what to delete, both in one step."""
    lamp.put(shop, "Угли", "Свеча")
    assert lamp.state()["free"] < shop.flash("Кот на окне")
    t = tab().enter(lamp).ready()
    t.card("Кот на окне").locator(".tag", has_text="нет места").wait_for()
    t.shot("full")
    t.open("Кот на окне")
    t.shot("sheet")
    t.order("Освободить место и установить")
    t.asks("Установить «Кот на окне»?", "Отметьте, что удалить")
    t.page.wait_for_timeout(700)
    t.shot("choose")
    assert t.box.get_by_role("button", name="Установить", exact=True).is_disabled()
    t.box.get_by_label("Свеча").check()
    t.answer("Установить")
    t.dock("«Кот на окне» на лампе")
    assert lamp.installed() == {"Угли": "ok", "Кот на окне": "ok"}


def full_options(shop):
    return ["--firmware", str(MEGABYTE - shop.flash("Угли", "Свеча") - SECTOR)]


def check_weak_wifi(tab, shop, lamp):
    """The connection breaks once in the middle of a file: the buyer does not notice."""
    t = tab().enter(lamp).ready()
    t.open("Ночной поезд")
    t.order("Установить")
    t.asks("Установить «Ночной поезд»?")
    t.answer("Установить")
    t.dock("«Ночной поезд» на лампе", timeout=90000)
    assert lamp.installed() == {"Ночной поезд": "ok"}


weak_wifi_options = ["--fail", "drop-once"]


def check_unplugged(tab, shop, lamp):
    """The lamp is unplugged half way: the store says so, nothing is lost, and it goes on after."""
    lamp.put(shop, "Угли")
    t = tab().enter(lamp).ready()
    t.page.route("**/module?at=*", lambda r: time.sleep(0.15) or r.continue_())  # a file takes long enough to pull the plug
    t.open("Кот на окне")
    t.order("Установить")
    t.asks("Установить «Кот на окне»?")
    t.answer("Установить")
    t.box.get_by_text("Записываем").wait_for()
    lamp.off()
    t.asks("Не получилось", "Прежние эффекты целы", timeout=120000)
    t.shot("lost")
    lamp.on()
    t.answer("Понятно")
    t.dock("Установить не получилось")
    t.shot("after")
    assert lamp.installed() == {"Угли": "ok"}
    t.page.unroute("**/module?at=*")
    t.order("Установить")
    t.asks("Установить «Кот на окне»?")
    t.answer("Установить")
    t.dock("«Кот на окне» на лампе")


def check_frozen(tab, shop, lamp):
    """The lamp is silent for a while in the middle of a file and forgets it: the file goes again by itself."""
    t = tab().enter(lamp).ready()
    t.page.route("**/module?at=*", lambda r: time.sleep(0.15) or r.continue_())
    t.open("Кот на окне")
    t.order("Установить")
    t.asks("Установить «Кот на окне»?")
    t.answer("Установить")
    t.box.get_by_text("Записываем").wait_for()
    t.page.wait_for_timeout(400)
    lamp.process.send_signal(signal.SIGSTOP)
    t.page.wait_for_timeout(12000)
    lamp.process.send_signal(signal.SIGCONT)
    t.dock("«Кот на окне» на лампе")
    assert lamp.installed() == {"Кот на окне": "ok"}


def starts(t):
    """How many times a file was sent from its beginning."""
    return sum("/module?at=0&" in u for u in t.asked)


def order_only(t, name):
    t.open(name)
    t.order("Установить")
    t.asks(f"Установить «{name}»?")
    t.answer("Установить")


def check_forgotten(tab, shop, lamp):
    """The third piece is lost until the lamp drops the whole file, once: it goes again from the start and is there once."""
    t = tab().enter(lamp).ready()
    t.page.route("**/module?at=2112&*", lambda r: r.abort() if starts(t) < 2 else r.continue_())
    order_only(t, "Угли")
    t.dock("«Угли» на лампе")
    assert starts(t) == 2, starts(t)
    assert [m["name"] for m in lamp.state()["list"]] == ["Угли"]


def check_always_forgotten(tab, shop, lamp):
    """The same every time: after a few attempts the window says why it stopped."""
    t = tab().enter(lamp).ready()
    t.page.route("**/module?at=2112&*", lambda r: r.abort())
    order_only(t, "Угли")
    t.asks("Не получилось", "Связь с лампой всё время рвётся", timeout=90000)
    t.shot("gave-up")
    assert starts(t) == 4, starts(t)
    assert lamp.installed() == {}


def check_slow_lamp(tab, shop, lamp):
    """Fifteen seconds over the signature (no memory for it at first), and the answer to the last piece lost: neither is a failure."""
    t = tab().enter(lamp).ready()
    held = {}

    def last(r):
        if held:
            return r.fulfill(status=409)  # what a lamp busy with the piece says
        held["state"], held["until"] = lamp.ask("/module").decode(), time.time() + 15
        r.fetch()
        r.abort()

    size = shop.file("Угли").stat().st_size
    t.page.route(f"**/module?at={size - 384}&*", last)
    t.page.route(re.compile(r"/module\?(auth=\w+)?$"), lambda r: r.fulfill(body=held["state"], content_type="application/json")
                 if time.time() < held.get("until", 0) else r.continue_())
    order_only(t, "Угли")
    t.dock("«Угли» на лампе")
    assert held and starts(t) == 1, starts(t)
    assert [m["name"] for m in lamp.state()["list"]] == ["Угли"]


def check_slow_phone(tab, shop, lamp):
    """Every piece of the largest file takes almost as long as the page gives an answer: slow is not a failure."""
    t = tab().enter(lamp).ready()
    t.page.route("**/module?at=*", lambda r: time.sleep(4) or r.continue_())
    name = max((e["name"] for e in shop.for_sale), key=lambda n: shop.file(n).stat().st_size)
    order_only(t, name)
    t.dock(f"«{name}» на лампе", timeout=120000)
    assert starts(t) == 1, starts(t)


def check_no_way_through(tab, shop, lamp):
    """The lamp answers, but no file ever reaches it: the window does not wait for ever."""
    t = tab().enter(lamp).ready()
    t.open("Угли")
    t.order("Установить")
    t.asks("Установить «Угли»?")
    t.answer("Установить")
    t.asks("Не получилось", "файл до неё не доходит", timeout=60000)
    t.shot("stuck")
    t.page.wait_for_timeout(700)
    t.answer("Проверить снова")
    t.asks("Не получилось", "Не установлено: «Угли»")
    t.answer("Понятно")
    t.dock("Установить не получилось")
    assert lamp.installed() == {}
    assert starts(t) == 1, "the file went from the start again, though the lamp still had its beginning"


no_way_through_options = ["--fail", "drop"]


def check_lost_at_the_end(tab, shop, lamp):
    """Everything is written, and the lamp does not come back from its restart in time.
    «Проверить снова» finds out that all is well."""
    t = tab().enter(lamp).ready()
    t.open("Угли")
    t.order("Установить")
    t.asks("Установить «Угли»?")
    t.answer("Установить")
    t.box.get_by_text("перезапускается").wait_for(timeout=30000)
    lamp.off()
    t.asks("Не получилось", "не вернулась", timeout=80000)
    t.page.wait_for_timeout(700)
    t.answer("Проверить снова")
    t.asks("Не получилось", "пока не отвечает")
    lamp.on()
    t.page.wait_for_timeout(700)
    t.answer("Проверить снова")
    t.dock("«Угли» на лампе")
    t.box.wait_for(state="hidden")
    assert lamp.installed() == {"Угли": "ok"}


def check_last_answer_lost(tab, shop, lamp):
    """The last piece is written, its answer and the link are lost: «Проверить снова» restarts the lamp too."""
    t = tab().enter(lamp).ready()
    link = {"up": True}

    def pass_on(r):
        if link["up"] and f"/module?at={size - 384}&" in r.request.url:
            r.fetch()
            link["up"] = False
        return r.continue_() if link["up"] else r.abort()

    size = shop.file("Угли").stat().st_size
    t.page.route(re.compile(r"/module(/restart)?\?"), pass_on)
    order_only(t, "Угли")
    t.asks("Не получилось", "перестала отвечать", timeout=80000)
    assert lamp.state()["pending"], "the lamp restarted by itself: this checks nothing"
    link["up"] = True
    t.page.wait_for_timeout(700)
    t.answer("Проверить снова")
    t.dock("«Угли» на лампе")
    assert lamp.installed() == {"Угли": "ok"}
    assert not lamp.state()["pending"], "said to be ready without a restart"


def check_restart_lost(tab, shop, lamp):
    """The request to restart does not get through at first: it is sent until the lamp has restarted."""
    t = tab().enter(lamp).ready()
    asked = []
    t.page.route("**/module/restart*", lambda r: asked.append(True) or (r.abort() if len(asked) < 5 else r.continue_()))
    order_only(t, "Угли")
    t.dock("«Угли» на лампе", timeout=60000)
    assert len(asked) >= 5, asked
    assert lamp.installed() == {"Угли": "ok"}
    assert not lamp.state()["pending"], "said to be ready without a restart"


def check_no_store(tab, shop, lamp):
    """The store's site is down: the lamp says so and its memory can still be cleared."""
    lamp.put(shop, "Угли", "Свеча")
    shop.close()
    t = tab().enter(lamp)
    t.page.get_by_role("heading", name="Витрина не открылась").wait_for(timeout=20000)
    t.page.get_by_text("свободно").wait_for()
    t.shot("closed")
    t.page.get_by_role("listitem").filter(has_text="Свеча").get_by_role("button", name="Удалить").click()
    t.asks("Удалить «Свеча»?")
    t.answer("Удалить")
    t.asks("Готово", timeout=60000)
    t.answer("Закрыть")
    assert lamp.installed() == {"Угли": "ok"}
    shop.open()
    t.page.get_by_role("button", name="Попробовать снова").click()
    t.ready()
    t.tag("Угли", "установлен")


def check_password(tab, shop, lamp):
    """The panel's password: a wrong one, then the right one; the storefront never sees it."""
    t = tab().enter(lamp)
    t.asks("Пароль панели")
    t.box.get_by_label("Пароль панели").fill("не тот")
    t.answer("Войти")
    t.asks("Пароль панели", "Пароль не подошёл")
    t.shot("wrong")
    t.box.get_by_label("Пароль панели").fill(lamp.password)
    t.answer("Войти")
    t.ready()
    t.open("Угли")
    t.order("Установить")
    t.asks("Установить «Угли»?")
    t.answer("Установить")
    t.dock("«Угли» на лампе")
    secret = module.su_hash(lamp.password)
    assert not [u for u in t.asked if secret in u and not u.startswith(lamp.url)], "the password left the lamp"


password_options = {"password": "лампа 7"}


def check_crash(tab, shop, lamp):
    """An effect that takes the lamp down twice is switched off; the store explains and offers both ways out."""
    lamp.put(shop, "Угли", "Плющ")
    lamp.show("Угли")
    for _ in range(150):
        if lamp.installed().get("Угли") == "off":
            break
        time.sleep(0.2)
    assert lamp.installed() == {"Угли": "off", "Плющ": "ok"}
    t = tab().enter(lamp).ready()
    t.shop.locator(".note.bad", has_text="«Угли» выключен").wait_for()
    t.tag("Угли", "выключен после сбоя")
    t.shot("switched-off")
    t.shop.locator(".note.bad").get_by_role("button", name="Включить снова").click()
    t.asks("Включить «Угли» снова?")
    t.page.wait_for_timeout(700)
    t.shot("ask")
    t.answer("Включить")
    t.dock("«Угли» снова включён")
    assert lamp.installed()["Угли"] == "ok"
    t.shop.locator(".installed").get_by_role("button", name="Удалить «Угли»").click()
    t.asks("Удалить «Угли»?")
    t.answer("Удалить")
    t.dock("«Угли» удалён")
    assert lamp.installed() == {"Плющ": "ok"}


crash_options = ["--crash", "Угли", "--crash-after", "1"]


def check_forged(tab, shop, lamp):
    """A file signed by somebody else: the lamp refuses, in words a person understands."""
    other, _ = make_key(shop.root)
    shop.publish("Лотос", other, 1)
    other.unlink()
    t = tab().enter(lamp).ready()
    t.card("Лотос").locator(".pick").click()
    t.card("Свеча").locator(".pick").click()
    t.shop.locator("#dock").get_by_role("button", name="Установить").click()
    t.asks("Установить 2 эффекта?")
    t.answer("Установить")
    t.asks("Не получилось", "Лотос", timeout=60000)
    t.shot("refused")
    t.answer("Понятно")
    t.dock("Установлено 1 из 2")
    t.shot("after")
    # The other one is fine and stays.
    assert lamp.installed() == {"Свеча": "ok"}


# ------------------------------------------------------------------ the run --

def evidence(path, tab, lamp):
    """All there is to know about a failure: the picture, the lamp's state, who said what."""
    lines = []
    with contextlib.suppress(Exception):
        tab.page.screenshot(path=f"{path}.png")
        lines += ["the lamp's window: " + (tab.box.inner_text() if tab.box.is_visible() else "closed")]
    for _ in range(3):
        try:
            lines.append("GET /module: " + lamp.ask("/module").decode())
        except Exception as e:
            lines.append(f"GET /module: {e}")
        time.sleep(0.5)
    lines.append(f"the simulator: {'runs' if lamp.process.poll() is None else 'has ended, ' + str(lamp.process.returncode)}")
    Path(f"{path}.txt").write_text("\n".join(lines + tab.talk) + "\n", encoding="utf-8")


def build():
    """What out/store-parts and the simulator are made from; quick when nothing changed."""
    # The simulator last: the first build for the lamp generates a header, and
    # PlatformIO then empties .pio/build.
    for command in ([sys.executable, "tools/store.py", "compile"], [sys.executable, "tools/store.py", "describe"],
                    ["pio", "run", "-e", "sim"]):
        print("$", *command, flush=True)
        r = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if r.returncode:
            sys.exit(r.stdout[-6000:])


def main():
    global ARGS, KEY
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("--no-build", action="store_true", help="take what the last run built")
    a.add_argument("--sim", type=Path, default=SIM)
    a.add_argument("--browser", default="chromium", choices=("chromium", "firefox", "webkit"))
    a.add_argument("--width", type=int, action="append", choices=tuple(SIZES))
    a.add_argument("--only", action="append", default=[], metavar="CHECK")
    a.add_argument("--shots", type=Path)
    a.add_argument("--repeat", type=int, default=1, metavar="N", help="each check N times")
    ARGS = a.parse_args()
    checks = {n[6:]: f for n, f in globals().items() if n.startswith("check_")}
    if unknown := set(ARGS.only) - set(checks):
        a.error(f"no such check: {', '.join(unknown)}; there are {', '.join(checks)}")
    if ARGS.shots:
        ARGS.shots.mkdir(parents=True, exist_ok=True)
    if not ARGS.no_build:
        build()
    from playwright.sync_api import sync_playwright

    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))  # stopped from outside: still take the simulator along
    failed = 0
    with tempfile.TemporaryDirectory(prefix="store-e2e-") as tmp, sync_playwright() as pw:
        work = Path(tmp)
        KEY, public = make_key(work)
        with contextlib.redirect_stdout(io.StringIO()):
            assemble(work / "built", KEY)
        # Any chromium already here will do, whatever this playwright would rather have.
        shells = sorted(Path.home().glob(".cache/ms-playwright/chromium_headless_shell-*/*/*headless*shell*"))
        browser = getattr(pw, ARGS.browser).launch(executable_path=shells[-1] if shells and ARGS.browser == "chromium" else None)
        for width, name in ((w, c) for w in ARGS.width or SIZES for c in ARGS.only or checks for _ in range(ARGS.repeat)):
            options = globals().get(name + "_options", [])
            # So that every check meets both kinds of address across the widths.
            deep = (list(checks).index(name) + list(SIZES).index(width)) % 2
            shop = Shop(work / "built", work, "lamp/effects" if deep else "")
            options = options(shop) if callable(options) else options
            context = browser.new_context(viewport={"width": width, "height": SIZES[width]}, locale="ru-RU")
            context.set_default_timeout(20000)
            tabs, start, lamp = [], time.time(), None

            def tab():
                tabs.append(Tab(context, name))
                return tabs[-1]

            try:
                lamp = Lamp(shop, public, work, **options) if isinstance(options, dict) else Lamp(shop, public, work, *options)
                checks[name](tab, shop, lamp)
                assert not (errors := [e for t in tabs for e in t.errors]), errors
                assert not shop.missed, f"asked for what is not there: {shop.missed}"
                strangers = {u for t in tabs for u in t.asked
                             if not u.startswith((shop.url, lamp.url + "/", "data:", "blob:", "about:"))}
                assert not strangers, f"asked somebody else: {strangers}"
                print(f"ok    {width:5} {name:14}{time.time() - start:6.1f} s", flush=True)
            except Exception as e:
                failed += 1
                print(f"FAIL  {width:5} {name:14}{type(e).__name__}: {str(e)[:900]}", flush=True)
                if tabs and ARGS.shots:
                    evidence(ARGS.shots / f"FAIL-{name}-{width}-{int(time.time())}", tabs[-1], lamp)
            finally:
                if lamp:
                    lamp.off()  # first: the browser may already be gone
                with contextlib.suppress(Exception):
                    context.close()
                shop.close()
                shutil.rmtree(shop.root, ignore_errors=True)
        browser.close()
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
