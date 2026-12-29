#!/usr/bin/env python3
"""tools/store.py without a compiler: modules and firmware are made up here, the
rest - facts, catalogue, signatures, versions, the server - is the real thing.

  python3 tools/tests/test_store.py
"""
import contextlib
import io
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
import zlib
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import module  # noqa: E402
import store  # noqa: E402

GOOD = """namespace {}

// store: Тёплый свет медленно обходит лампу кругом.
// store-version: 3
// store-author: Аня
REGISTER_EFFECT(Mine, "Мой свет", Light)
"""


def fake_module(e, salt=0):
    """A file of the right format that no lamp would enjoy."""
    image = struct.pack("<48I", *range(salt, salt + 48))
    body = image + bytes(module.CHUNK_MAP)
    size = module.HEADER + len(image)
    data = struct.pack("<16I", module.MAGIC, module.FORMAT << 16 | module.TARGET_ESP8266, module.constant("kAbi"), size,
                       64, 100, e.id, e.version, 10, zlib.crc32(body), 0xFFFFFFFF, 0xFFFFFFFF, 0x00011010,
                       *[0xFFFFFFFF] * 3) + body
    return data + bytes(module.TRAILER)


class Case(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp())
        cls.key, cls.other = cls.tmp / "key.pem", cls.tmp / "other.pem"
        for k in (cls.key, cls.other):
            subprocess.run(["openssl", "genrsa", "-out", str(k), "3072"], check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp)

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(dir=self.tmp))
        self.saved = {n: getattr(store, n) for n in ("SITE", "public_keys", "read_release", "secrets", "read_effects")}
        (self.dir / "site").mkdir()
        (self.dir / "site/index.html").write_text("<!doctype html>")
        store.SITE = self.dir / "site"
        n = subprocess.run(["openssl", "rsa", "-in", str(self.key), "-noout", "-modulus"], capture_output=True, text=True)
        store.public_keys = lambda: [int(n.stdout.strip().removeprefix("Modulus="), 16)]
        self.release = {"version": "2.1.0", "note": "Стало лучше.", "withdrawn": ["2.0.9"]}
        store.read_release = lambda: self.release
        store.secrets = lambda: {}
        self.effects = self.saved["read_effects"]()
        store.read_effects = lambda: self.effects

    def tearDown(self):
        for n, v in self.saved.items():
            setattr(store, n, v)

    def build(self, name="out", previous=None, sign="key", salts=None, firmware=b"\xe9firmware", domain="", lost=None, record=None):
        """compile and describe as they would leave their files, then the real assemble."""
        parts = self.dir / "parts"
        shutil.rmtree(parts, ignore_errors=True)
        (parts / "c/modules").mkdir(parents=True)
        (parts / "d").mkdir()
        for e in self.effects:
            if not e.builtin and e.stem != lost:
                (parts / "c" / e.file).write_bytes(fake_module(e, (salts or {}).get(e.stem, 0)))
        if firmware:
            (parts / "c/firmware.bin").write_bytes(firmware)
            v = self.release["version"]
            (parts / "c/firmware.json").write_text(json.dumps(
                {"version": v, "built_version": v, "sha256": store.sha(firmware), "release": True, **(record or {})}))
        known = {e.name: {"category": e.category, "params": []} for e in self.effects}
        (parts / "d/effects.json").write_text(json.dumps(known))
        (parts / "d/preview.wasm").write_bytes(b"\0asm")
        out = self.dir / name
        with contextlib.redirect_stdout(io.StringIO()):
            store.cmd_assemble(SimpleNamespace(compiled=parts / "c", described=parts / "d", out=out, no_preview=False,
                                               previous=previous and str(previous), domain=domain,
                                               sign=self.key if sign == "key" else sign))
        return out

    def refuses(self, text, call, *args, **kw):
        with self.assertRaises(store.StoreError) as c:
            call(*args, **kw)
        self.assertIn(text, str(c.exception))


class Facts(Case):
    def read(self, text, **kw):
        path = self.dir / "Mine.cpp"
        path.write_text(text, encoding="utf-8")
        return store.read_effect(path, **kw)

    def test_all_facts(self):
        e = self.read(GOOD, community=True)
        self.assertEqual((e.name, e.version, e.author, e.category, e.file), ("Мой свет", 3, "Аня", "Light", "modules/Mine-3.slm"))

    def test_defaults(self):
        e = self.read(GOOD.replace("// store-author: Аня\n", "").replace("// store-version: 3\n", ""), builtin=True)
        self.assertEqual((e.version, e.author), (1, "SmartLamp"))

    def test_complaints(self):
        for old, new, answer in (
                ("// store: Тёплый свет медленно обходит лампу кругом.\n", "", "нет описания"),
                ("кругом.", "кругом. Ещё одно предложение.", "одно предложение"),
                ("кругом.", "кругом", "одно предложение"),
                ("Тёплый свет", "Тёплый <b>свет", "«<»"),
                ("медленно", "\u202eмедленно", "невидимые"),
                ("// store-version: 3\n", "", "нет версии"),
                ("version: 3", "version: 0", "от 1"),
                ("version: 3", "version: 1.2", "от 1"),
                ("// store-author: Аня\n", "", "нет автора"),
                ("Аня", "SmartLamр", "владелец"),  # the last letter is Russian
                ("store-author", "store-autor", "незнакомая"),
                ("namespace {}\n", "// store: Первое описание эффекта.\nnamespace {}\n", "подряд"),
                ("// store-author: Аня\n", "// store-author: Аня\n// store-author: Оля\n", "повторяется"),
                ("Мой свет", "Мой/свет", "имя эффекта"),
                ("Мой свет", "Мoй свет", "смешаны"),
                (', Light)', ', Light) int x;', "ровно одна строка")):
            with self.subTest(new or "без " + old):
                self.refuses(answer, self.read, GOOD.replace(old, new), community=True)

    def test_every_effect_in_the_repository_has_facts(self):
        self.assertGreaterEqual(len(self.effects), 40)
        self.assertEqual(len({e.description for e in self.effects}), len(self.effects))
        self.assertTrue(any(not e.builtin for e in self.effects))

    def test_clashes(self):
        a = self.read(GOOD, community=True)
        b = SimpleNamespace(path=Path("Other.cpp"), name="мой  СВЕТ", id=5, stem="Other")
        self.assertEqual(len(store.clashes([a, b])), 1)
        self.assertEqual(store.clashes([a]), [])


class Catalogue(Case):
    def test_built_store_passes_its_own_check(self):
        out = self.build()
        c = json.loads((out / "catalog.json").read_text())
        self.assertEqual(store.check(out), [])
        self.assertNotIn("Тест", [e["name"] for e in c["effects"]])
        for e in c["effects"]:
            self.assertEqual(e["builtin"], not e["builds"])
            for b in e["builds"]:
                self.assertEqual((b["target"], b["format"], b["matrix"], b["flash"]), (1, 2, [16, 16, 1], 4096))
        self.assertFalse(any(v.startswith(("http", "/")) for e in c["effects"] for b in e["builds"] for v in [b["file"]]))

    def test_update_file_is_what_docs_describe(self):
        data = (self.build() / "update-1.slu").read_bytes()
        text, signature = store.body_and_signature(data)
        self.assertTrue(store.signed(store.UPDATE_SIGNED_AS + text, signature, store.public_keys()))
        self.assertFalse(store.signed(text, signature, store.public_keys()))  # the way a module is signed
        plan = (store.ROOT / "src/net/SelfUpdatePlan.h").read_text(encoding="utf-8")
        said = re.search(r'signedAs\(\) \{ return FSTR\("(.*)"\)', plan)[1].encode().decode("unicode_escape")
        self.assertEqual(said.encode(), store.UPDATE_SIGNED_AS)  # and the lamp hashes the same
        lines = text.decode().split("\n")
        self.assertEqual([x.split()[0] for x in lines[:12]],
                         ["smartlamp-update", "target", "matrix", "issued", "version", "released", "abi", "size", "sha256",
                          "file", "note", "withdrawn"])
        self.assertEqual(sum(x.startswith("module ") for x in lines), sum(not e.builtin for e in self.effects))
        self.assertEqual(lines[-1], "")

    def test_damage_is_seen(self):
        e = next(x for x in self.effects if not x.builtin)

        def flip(path, at):
            data = bytearray(path.read_bytes())
            data[at] ^= 1
            path.write_bytes(data)

        def edit(out, change):
            c = json.loads((out / "catalog.json").read_text())
            change(c, next(x for x in c["effects"] if x["id"] == e.id))
            (out / "catalog.json").write_text(json.dumps(c))

        def twice(c, x):
            c["effects"].append(x)

        for name, harm, answer in (
                ("byte", lambda o: flip(o / e.file, 100), "sha256"),
                ("signature", lambda o: flip(o / e.file, -1), "подпись"),
                ("firmware", lambda o: flip(o / "firmware/2.1.0.bin", 3), "прошивка: подпись"),
                ("update", lambda o: flip(o / "update-1.slu", 60), "update-1.slu: подпись"),
                ("lost", lambda o: (o / e.file).unlink(), "нет файла"),
                ("extra", lambda o: (o / "modules/x.slm").write_bytes(b""), "лишний"),
                ("wasm", lambda o: (o / "preview.wasm").unlink(), "preview.wasm"),
                ("path", lambda o: edit(o, lambda c, x: x["builds"][0].update(file="https://e.ru/x.slm")), "относительным"),
                ("up", lambda o: edit(o, lambda c, x: x["builds"][0].update(file="modules/..")), "относительным"),
                ("id", lambda o: edit(o, lambda c, x: x.update(id=7)), "id не от этого имени"),
                ("twice", lambda o: edit(o, twice), "уже есть"),
                ("gone", lambda o: edit(o, lambda c, x: c["effects"].remove(x)), "нет в каталоге"),
                ("text", lambda o: edit(o, lambda c, x: x.update(description="Другое.")), "description"),
                ("arena", lambda o: edit(o, lambda c, x: x["builds"][0].update(arena=1)), "расходится")):
            with self.subTest(name):
                out = self.build()
                harm(out)
                self.assertTrue(any(answer in x for x in store.check(out)), store.check(out))

    def test_somebody_elses_key(self):
        self.refuses("подпись не от ключей", self.build, sign=self.other)

    def test_unsigned_is_never_taken_for_signed(self):
        out = self.build(sign=None)
        self.assertEqual(store.check(out, unsigned=True), [])
        self.assertTrue(any("подпись" in x for x in store.check(out)))

    def test_effect_without_a_module_stops_everything(self):
        self.refuses("нет собранного модуля", self.build, lost="Candle")

    def test_only_the_release_build_has_the_release_define(self):
        self.refuses("без LAMP_RELEASE", self.build, record={"release": False})
        self.refuses("от другого файла", self.build, record={"sha256": "0" * 64})
        self.refuses("собрана с версией 2.0.0", self.build, record={"built_version": "2.0.0"})
        out = self.build()
        (out / "firmware/2.1.0.json").unlink()
        self.assertIn("прошивка: нет записи о сборке", store.check(out))
        self.assertNotIn(store.RELEASE_DEFINE, (store.ROOT / "platformio.ini").read_text())
        ini = store.configparser.ConfigParser(interpolation=None)
        ini.read(store.derived_ini(self.dir / "r.ini", store.as_release))
        having = [s for s in ini.sections() if store.RELEASE_DEFINE in ini[s].get("build_flags", "")]
        self.assertEqual(having, ["env:d1_mini"])

    def test_secret_in_a_file(self):
        store.secrets = lambda: {"ap_pass": "correct horse"}
        with self.assertRaises(store.StoreError) as c:
            self.build(firmware=b"\xe9..correct horse..")
        self.assertIn("ap_pass", str(c.exception))
        self.assertNotIn("horse", str(c.exception))

    def test_domain(self):
        self.assertEqual((self.build(domain="lamp.example.ru") / "CNAME").read_text(), "lamp.example.ru\n")
        self.refuses("не имя домена", self.build, domain="https://lamp.example.ru/")


class Versions(Case):
    def test_a_changed_module_needs_a_version(self):
        first = self.build("first")
        self.refuses("store.py bump Candle", self.build, "second", first, salts={"Candle": 9})
        candle = next(e for e in self.effects if e.stem == "Candle")
        candle.version += 1
        self.build("second", first, salts={"Candle": 9})
        candle.version -= 2
        self.refuses("меньше опубликованной", self.build, "third", first)

    def test_nothing_changed(self):
        first = self.build("first")
        self.build("second", first)

    def test_another_key_is_not_a_change(self):
        first = self.build("first")
        keys = store.public_keys()
        n = subprocess.run(["openssl", "rsa", "-in", str(self.other), "-noout", "-modulus"], capture_output=True, text=True)
        store.public_keys = lambda: keys + [int(n.stdout.strip().removeprefix("Modulus="), 16)]
        self.build("second", first, sign=self.other)

    def test_firmware_is_released_only_by_its_version(self):
        first = self.build("first")
        second = self.build("second", first, firmware=b"\xe9other")
        self.assertEqual((second / "firmware/2.1.0.bin").read_bytes(), b"\xe9firmware")

        def stamp(out, name):
            return store.Previous(str(out)).field(name)
        self.assertEqual(stamp(first, "released"), stamp(second, "released"))
        self.assertGreater(stamp(second, "issued"), stamp(first, "issued"))
        self.release["version"] = "2.2.0"
        third = self.build("third", second, firmware=b"\xe9other")
        self.assertEqual((third / "firmware/2.2.0.bin").read_bytes(), b"\xe9other")
        self.release["version"] = "2.0.10"
        self.refuses("старше опубликованной", self.build, "fourth", third)

    def test_versions_compare_as_numbers(self):
        self.assertLess(store.version_key("2.9.0"), store.version_key("2.10.0"))
        for bad in ("2.1", "2.01.0", "v2.1.0", "256.0.0", "1.4096.0"):
            self.refuses("не версия", store.version_key, bad)


class StorePage(unittest.TestCase):
    """src/net/StorePage.py inside a build: the page must ask the address the rest of the firmware does."""

    def built_with(self, *flags):
        class Env(dict):
            subst = staticmethod(lambda text: text)

        with tempfile.TemporaryDirectory() as tmp, contextlib.chdir(tmp):
            net = Path("src/net")
            net.mkdir(parents=True)
            for name in ("StorePage.html", "StoreUrl.h"):
                shutil.copy(store.ROOT / net / name, net)
            code = (store.ROOT / net / "StorePage.py").read_text("utf-8")
            # What PlatformIO has at that moment: the flags as they are written, no CPPDEFINES yet.
            with contextlib.redirect_stdout(io.StringIO()):
                exec(code, {"env": Env(BUILD_FLAGS=list(flags)), "Import": lambda name: None})
            return re.search(r"// Storefront: (\S+)", (net / "StorePageData.h").read_text("utf-8")).group(1)

    def test_address_from_the_build(self):
        self.assertEqual(self.built_with("-DX=1", r'-DSTORE_URL=\"http://192.168.1.2:8270/\" -DY'), "http://192.168.1.2:8270/")

    def test_address_by_default(self):
        self.assertIn(f'STORE_URL "{self.built_with("-DX=1")}"', (store.ROOT / "src/net/StoreUrl.h").read_text("utf-8"))


class Web(Case):
    def serve(self, server):
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return f"http://127.0.0.1:{server.server_address[1]}/"

    def test_as_pages_serves_it(self):
        url = self.serve(store.server(self.build(), port=0))
        piece = store.fetch(url + "update-1.slu", {"Range": "bytes=0-15"})
        self.assertEqual(piece, b"smartlamp-update")
        with urllib.request.urlopen(url + "preview.wasm") as r:
            self.assertEqual((r.headers["Content-Type"], r.headers["Access-Control-Allow-Origin"]), ("application/wasm", "*"))
        with contextlib.redirect_stdout(io.StringIO()) as said:
            store.cmd_address(SimpleNamespace(url=url, wait=0))
        self.assertIn("адрес годится", said.getvalue())

    def test_previous_by_address(self):
        first = self.build("first")
        self.build("second", self.serve(store.server(first, port=0)))
        empty = self.dir / "empty"
        empty.mkdir()
        self.build("third", self.serve(store.server(empty, port=0)))  # nothing published yet: fine
        self.refuses("не отвечает", self.build, "fourth", "http://127.0.0.1:9/")

    def answer(self, code, headers):
        class H(BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(code)
                for k, v in headers.items():
                    self.send_header(k, v)
                self.end_headers()

            def log_message(self, *a):
                pass
        return self.serve(HTTPServer(("127.0.0.1", 0), H))

    def test_redirect_is_explained(self):
        url = self.answer(301, {"Location": "https://example.ru/SmartLamp/catalog.json"})
        self.refuses("переадресует на https://example.ru/", store.cmd_address, SimpleNamespace(url=url, wait=0))
        self.refuses("переадресует", self.build, "x", url)

    def test_trouble_is_not_an_empty_store(self):
        self.refuses("HTTP 503", self.build, "x", self.answer(503, {}))


if __name__ == "__main__":
    unittest.main()
