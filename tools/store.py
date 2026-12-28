#!/usr/bin/env python3
"""The effect store: builds what goes to the storefront, checks it, serves it here.

  python3 tools/store.py build --sign ~/.config/smartlamp/keys/working.pem
  python3 tools/store.py build --no-firmware         # unsigned: for a lamp in developer mode
  python3 tools/store.py check                       # everything in out/store
  python3 tools/store.py serve                       # http://127.0.0.1:8270
  python3 tools/store.py bump Candle Ivy             # raises // store-version
  python3 tools/store.py address https://example.ru/ # can lamps use this address?
  uv run tools/store_review.py store/community/Name.cpp   # also: store.py review

`build` is three steps, which the publishing workflow runs in separate jobs so
that the one holding the key neither compiles nor runs anybody's code:

  compile    modules and the release firmware, unsigned   (out/store-parts/compiled)
  describe   parameters of every effect and preview.wasm  (out/store-parts/described)
  assemble   storefront + catalogue + signatures + check  (out/store)

What the store says about an effect stands in its own source, right above
REGISTER_EFFECT (docs/store-authors.md):

  // store: <one sentence in Russian>
  // store-version: 3          store effects; raise it whenever the module changes
  // store-author: <name>      default «SmartLamp»

An effect goes to the store when the firmware leaves it out: `-<effects/X.cpp>`
in [env:d1_mini], or any file in store/community. The firmware's version is in
platformio.ini, [lamp]; its note and the withdrawn versions in store/release.json.

Only the standard library, PlatformIO and openssl. Messages are Russian: the
owner of the store and the authors of effects read them.
"""
import argparse
import base64
import configparser
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import module  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
EFFECTS = ROOT / "src/effects"
COMMUNITY = ROOT / "store/community"
SITE = ROOT / "store/site"
RELEASE = ROOT / "store/release.json"
OUT = ROOT / "out/store"
RELEASE_DEFINE = "LAMP_RELEASE"
PARTS = ROOT / "out/store-parts"
WORK = ROOT / ".pio/store"  # generated configs and builds that must not mix with the usual ones

SCHEMA = 1
TARGET = module.TARGET_ESP8266
SECTOR = 4096
FIRMWARE_ENV = "d1_mini"
UPDATE = f"update-{TARGET}.slu"  # docs/self-update.md
OWN_AUTHOR = "SmartLamp"


class StoreError(Exception):
    """Something the publication must not go on with."""


def say(text):
    print(text, flush=True)


# ------------------------------------------------------- what the sources say
REGISTER = re.compile(r'^REGISTER_EFFECT\((\w+), *"([^"\\]+)", *(\w+)\)$')
FACT = re.compile(r"^// (store(?:-[a-z]+)?): *(.*?) *$")
NAME = re.compile(r"[А-Яа-яЁёA-Za-z0-9 «»\-.,!?]{2,40}")
AUTHOR = re.compile(r"[А-Яа-яЁёA-Za-z0-9 .\-_]{2,40}")
# Latin letters that look like Russian ones: «Свечa» is not «Свеча».
LOOKALIKE = str.maketrans("aceopxykmtbhABCEHKMOPTXY", "асеорхукмтвнАВСЕНКМОРТХУ")


@dataclass
class Effect:
    path: Path
    type: str
    name: str
    category: str  # the enumerator, `Flame`
    description: str
    version: int
    author: str
    community: bool
    builtin: bool

    @property
    def stem(self):
        return self.path.stem

    @property
    def id(self):
        return module.fnv1a(self.name.encode())

    @property
    def file(self):
        return f"modules/{self.stem}-{self.version}.slm"

    @property
    def hidden(self):
        return self.category == "System"  # «Тест» is a button in «Система», not an effect to pick


def folded(name):
    """Names that a person would take for one and the same."""
    return " ".join(name.translate(LOOKALIKE).casefold().replace("ё", "е").split())


def read_effect(path, *, community=False, builtin=False):
    """The registration line and the facts above it; every complaint names the file."""
    problems = []
    lines = path.read_text(encoding="utf-8").splitlines()
    at = [i for i, line in enumerate(lines) if line.lstrip().startswith("REGISTER_EFFECT")]
    m = REGISTER.match(lines[at[0]]) if len(at) == 1 else None
    if not m:
        raise StoreError(f"{path.name}: нужна ровно одна строка REGISTER_EFFECT(Тип, \"Имя\", Категория), "
                         "целиком на одной строке и без ничего после неё")
    facts, first = {}, at[0]
    while first > 0 and (f := FACT.match(lines[first - 1])):
        first -= 1
        if f[1] in facts:
            problems.append(f"строка «// {f[1]}:» повторяется")
        facts[f[1]] = f[2]
    if any(FACT.match(line) for line in lines[:first]):
        problems.append("строки «// store…:» должны стоять подряд прямо над REGISTER_EFFECT")
    if unknown := set(facts) - {"store", "store-version", "store-author"}:
        problems.append(f"незнакомая строка «// {sorted(unknown)[0]}:»")

    text = facts.get("store", "")
    if not text:
        problems.append("нет описания: «// store: <одно предложение>» над REGISTER_EFFECT")
    elif not 20 <= len(text) <= 200:
        problems.append(f"в описании {len(text)} знаков, нужно от 20 до 200")
    elif re.search(r"[<>\x00-\x1f\x7f-\x9f\u200b-\u200f\u2028-\u202e\u2060-\u2069\ufeff]", text):
        problems.append("в описании есть «<», «>» или невидимые знаки")
    elif not text.endswith(".") or re.search(r"[.!?…] +[А-ЯЁA-Z]", text):
        problems.append("описание — одно предложение с точкой в конце")
    version = facts.get("store-version")
    if version is None and not builtin:
        problems.append("нет версии: «// store-version: 1» над REGISTER_EFFECT")
    if version is not None and not re.fullmatch(r"[1-9]\d{0,5}", version):
        problems.append("версия — целое число от 1")
    author = facts.get("store-author", "" if community else OWN_AUTHOR)
    if not author:
        problems.append("нет автора: «// store-author: <имя>» над REGISTER_EFFECT")
    elif not AUTHOR.fullmatch(author):
        problems.append("имя автора — от 2 до 40 букв, цифр, пробелов и знаков . - _")
    elif community and folded(author) == folded(OWN_AUTHOR):
        problems.append(f"автор «{OWN_AUTHOR}» — это владелец магазина, укажи своё имя")
    if not NAME.fullmatch(m[2]) or m[2] != " ".join(m[2].split()):
        problems.append("имя эффекта — от 2 до 40 русских или латинских букв, цифр и пробелов")
    elif any(re.search("[А-Яа-яЁё]", w) and re.search("[A-Za-z]", w) for w in m[2].split()):
        problems.append("в одном слове имени смешаны русские и латинские буквы")
    if problems:
        raise StoreError(f"{path.name}: " + "; ".join(problems))
    return Effect(path, m[1], m[2], m[3], text, int(version or 1), author, community, builtin)


def read_ini():
    ini = configparser.ConfigParser(interpolation=None, comment_prefixes=(";", "#"), delimiters=("=",))
    ini.optionxform = str
    ini.read(ROOT / "platformio.ini", encoding="utf-8")
    return ini


def left_out():
    """Stems of the effects the firmware does not carry: the store's own."""
    return set(re.findall(r"-<effects/(\w+)\.cpp>", read_ini()[f"env:{FIRMWARE_ENV}"]["build_src_filter"]))


def read_effects():
    """Every effect, or StoreError with everything that is wrong."""
    store, effects, problems = left_out(), [], []
    sources = [(p, False) for p in sorted(EFFECTS.glob("*.cpp"))] + \
              [(p, True) for p in sorted(COMMUNITY.glob("*.cpp"))]
    if missing := store - {p.stem for p, _ in sources}:
        problems.append(f"platformio.ini исключает эффекты, которых нет: {', '.join(sorted(missing))}")
    for path, community in sources:
        try:
            effects.append(read_effect(path, community=community, builtin=not community and path.stem not in store))
        except StoreError as e:
            problems.append(str(e))
    problems += clashes(effects)
    if problems:
        raise StoreError("\n".join(problems))
    return effects


def clashes(effects):
    """Two effects that a lamp, a file name or a person cannot tell apart."""
    found = []
    for what, key in (("имя", lambda e: folded(e.name)), ("id", lambda e: e.id), ("имя файла", lambda e: e.stem.lower())):
        seen = {}
        for e in effects:
            other = seen.setdefault(key(e), e)
            if other is not e:
                found.append(f"{e.path.name} и {other.path.name}: одинаковое {what}")
    return found


def read_release():
    """The firmware's version from platformio.ini, [lamp], and what the owner
    writes about it by hand in store/release.json."""
    r = json.loads(RELEASE.read_text(encoding="utf-8"))
    if set(r) != {"note", "withdrawn"}:
        raise StoreError("release.json: нужны поля note и withdrawn, и только они")
    r["version"] = read_ini()["lamp"]["version"]
    for v in [r["version"], *r["withdrawn"]]:
        version_key(v)
    if len(r["withdrawn"]) > 32:
        raise StoreError("release.json: отозванных версий больше 32, лампа столько не читает")
    if r["version"] in r["withdrawn"]:
        raise StoreError(f"версия {r['version']} стоит в platformio.ini и при этом отозвана в release.json")
    if "\n" in r["note"] or len(r["note"].encode()) > 160:
        raise StoreError("release.json: note — одна строка до 160 байт")
    return r


def version_key(text):
    m = re.fullmatch(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)", text)
    key = tuple(map(int, m.groups())) if m else ()
    if not m or key[0] > 255 or max(key[1:]) > 4095:
        raise StoreError(f"«{text}» — не версия вида 2.1.0")
    return key


# ------------------------------------------------------------------- building
def pio_environment(build_dir):
    """Flags of the shell must not slip into a release unseen."""
    kept = {k: v for k, v in os.environ.items() if not re.fullmatch(r"PLATFORMIO_\w*FLAGS", k)}
    return {**kept, "PLATFORMIO_BUILD_DIR": str(build_dir)}


def pio(ini, env, build_dir, *targets):
    """Runs an environment of a derived config, in a build directory of its own."""
    r = subprocess.run(["pio", "run", "-s", "-d", str(ROOT), "-c", str(ini), "-e", env, *targets], cwd=ROOT,
                       env=pio_environment(build_dir), capture_output=True, text=True)
    if r.returncode:
        raise StoreError(f"pio run -e {env} не собрался:\n{(r.stdout + r.stderr).strip()[-6000:]}")
    return build_dir / env


def derived_ini(path, change=None):
    """platformio.ini without the owner's secrets.ini, optionally changed. A
    release must hold only the defaults that are in the repository."""
    ini = read_ini()
    ini.remove_option("platformio", "extra_configs")
    if change:
        change(ini)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        ini.write(f)
    return path


def as_release(ini):
    """The define that tells a lamp its firmware came from the store. Without it
    the lamp takes the firmware for somebody's own build and never replaces it
    by itself, so no other build may have it (docs/self-update.md)."""
    if RELEASE_DEFINE in (ROOT / "platformio.ini").read_text(encoding="utf-8"):
        raise StoreError(f"{RELEASE_DEFINE} стоит в platformio.ini: он только для прошивки магазина, её собирает store.py")
    ini[f"env:{FIRMWARE_ENV}"]["build_flags"] += f"\n-D{RELEASE_DEFINE}"


def build_record(ini, image):
    """What the image was built with, as PlatformIO resolved it: nothing in the
    image itself tells a release from a build of one's own."""
    r = subprocess.run(["pio", "project", "metadata", "-d", str(ROOT), "-c", str(ini), "-e", FIRMWARE_ENV, "--json-output"],
                       cwd=ROOT, env=pio_environment(WORK / "release"), capture_output=True, text=True)
    try:
        defines = json.loads(r.stdout[r.stdout.index("{"):])[FIRMWARE_ENV]["defines"]
    except (ValueError, KeyError):
        raise StoreError(f"PlatformIO не сказал, с чем собрана прошивка:\n{(r.stdout + r.stderr).strip()[-2000:]}") from None
    # The version and the marks only: the defines hold passwords too.
    return {"version": read_release()["version"], "sha256": sha(image.read_bytes()),
            "release": RELEASE_DEFINE in defines, "built_version": next(
                (d.split("=", 1)[1].strip('\\"') for d in defines if d.startswith("LAMP_VERSION=")), None)}


def record_name(version):
    """Beside the published image, so that `check` can ask it later."""
    return f"firmware/{version}.json"


def record_problems(record, version, digest):
    if not isinstance(record, dict):
        return ["прошивка: нет записи о сборке"]
    p = []
    if record.get("sha256") != digest:
        p.append("прошивка: запись о сборке от другого файла")
    if record.get("release") is not True:
        p.append(f"прошивка собрана без {RELEASE_DEFINE}: лампа не станет обновляться сама")
    if {record.get("version"), record.get("built_version")} != {version}:
        p.append(f"прошивка: собрана с версией {record.get('built_version')}, а в каталоге {version}")
    return p


def secrets():
    """The owner's private values that differ from what the repository shows."""
    path = ROOT / "secrets.ini"
    if not path.exists():
        return {}
    ini = configparser.ConfigParser(interpolation=None, comment_prefixes=(";", "#"), delimiters=("=",))
    ini.read(path, encoding="utf-8")
    public = {v for s in read_ini().values() for v in s.values()}
    return {k: v.strip().strip('"') for s in ini.values() for k, v in s.items() if v.strip() and v not in public}


def refuse_secrets(files):
    """Never names the value, only its key."""
    found = secrets()
    for f in files:
        data = Path(f).read_bytes()
        for key, value in found.items():
            # Two or three bytes are found in any binary; those are told apart by
            # the build not having read secrets.ini at all.
            if len(value.encode()) >= 4 and value.encode() in data:
                raise StoreError(f"в {f} попало значение {key} из secrets.ini, публиковать нельзя")


def cmd_compile(args):
    effects = [e for e in read_effects() if not e.builtin]
    out = args.compiled
    shutil.rmtree(out, ignore_errors=True)
    (out / "modules").mkdir(parents=True)
    if effects:
        # Paths without the suffix: that is how module.py takes a source.
        r = subprocess.run([sys.executable, str(ROOT / "tools/module.py"), "build", "--out", str(out / "modules"),
                            *(str(e.path.with_suffix("")) for e in effects)], cwd=ROOT, capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        if r.returncode:
            raise StoreError(f"не все эффекты собираются модулями, публикация остановлена\n{r.stderr.strip()}")
    for e in effects:
        (out / f"modules/{e.stem}.slm").rename(out / e.file)
    if not args.no_firmware:
        ini = derived_ini(WORK / "release.ini", as_release)
        built = pio(ini, FIRMWARE_ENV, WORK / "release")
        shutil.copy(built / "firmware.bin", out / "firmware.bin")
        (out / "firmware.json").write_text(json.dumps(build_record(ini, out / "firmware.bin")), encoding="utf-8")
        say(f"прошивка {read_release()['version']}: {(out / 'firmware.bin').stat().st_size} Б, без secrets.ini")
    refuse_secrets(p for p in out.rglob("*") if p.is_file())


def cmd_describe(args):
    """Runs the effects (on this computer) to learn their parameters."""
    out = args.described
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    ini = derived_ini(WORK / "preview.ini", with_community)
    program = pio(ini, "preview", WORK / "preview") / "program"
    listed = subprocess.run([str(program), "--list"], capture_output=True, text=True, check=True, timeout=60).stdout
    known = {}
    for line in listed.splitlines():
        e = json.loads(line)
        known[e["name"]] = {"category": e["tag"], "params": [public_param(p) for p in e["params"]]}
    (out / "effects.json").write_text(json.dumps(known, ensure_ascii=False, indent=1), encoding="utf-8")
    if not args.no_preview:
        r = subprocess.run([sys.executable, str(ROOT / "tools/wasm.py"), "build", "--out", str(out / "preview.wasm")],
                           cwd=ROOT, capture_output=True, text=True)
        if r.returncode:
            raise StoreError(f"превью не собралось:\n{(r.stdout + r.stderr).strip()[-6000:]}")
        sys.stdout.write(r.stdout)
    say(f"описаны {len(known)} эффектов")


def with_community(ini):
    """A preview that also has the effects sent by other people."""
    s = ini["env:preview"]
    if "store/community" not in s["build_src_filter"]:
        s["build_src_filter"] += " +<../store/community/>"


def public_param(p):
    """As the preview prints it, so that the catalogue and preview.js agree: a
    default in the form --set takes, the options one ;-separated string."""
    r = {k: p[k] for k in ("key", "label", "kind", "min", "max", "def")}
    if p["kind"] == "select":
        r["options"] = p["options"]
    if p["kind"] == "joystick":
        r["spring"] = p["spring"]
    return r


# ------------------------------------------------------------------- the keys
def public_keys():
    """The moduli the lamp trusts, from src/modules/Keys.h."""
    text = (ROOT / "src/modules/Keys.h").read_text(encoding="utf-8")
    words = [int(w, 16) for w in re.findall(r"0x[0-9a-f]{8}", text)]
    n = module.TRAILER // 4
    return [int.from_bytes(struct.pack(f"<{n}I", *words[i:i + n]), "big") for i in range(0, len(words), n)]


SHA256_INFO = bytes.fromhex("3031300d060960864801650304020105000420")  # DER, RFC 8017


def signed(data, signature, keys):
    """RSASSA-PKCS1-v1_5 with SHA-256, as the lamp checks it."""
    if len(signature) != module.TRAILER:
        return False
    tail = SHA256_INFO + hashlib.sha256(data).digest()
    good = b"\x00\x01" + b"\xff" * (module.TRAILER - 3 - len(tail)) + b"\x00" + tail
    return any(pow(int.from_bytes(signature, "big"), 65537, n).to_bytes(module.TRAILER, "big") == good for n in keys)


def body_and_signature(data):
    return data[:-module.TRAILER], data[-module.TRAILER:]


# ----------------------------------------------------- what is published now
class Previous:
    """The store as it stands: a directory or an address. Nothing there yet is
    said by a 404 on catalog.json; any other trouble stops the publication, so
    that a broken network does not switch the version check off."""

    def __init__(self, base):
        self.base = base
        raw = self.read("catalog.json")
        self.catalog = json.loads(raw) if raw else {"effects": [], "firmware": None}
        self.update = self.read(UPDATE) if raw else None

    def read(self, name):
        if not re.match(r"https?://", self.base):
            path = Path(self.base) / name
            return path.read_bytes() if path.is_file() else None
        try:
            return fetch(urllib.parse.urljoin(self.base.rstrip("/") + "/", name))
        except urllib.error.HTTPError as e:
            e.close()
            if e.code == 404:
                return None
            raise StoreError(f"{self.base}: HTTP {e.code} на {name}") from None
        except OSError as e:
            raise StoreError(f"{self.base} не отвечает: {e}") from None

    def field(self, name):
        """A line of the published update file."""
        m = re.search(rf"^{name} (\d+)$".encode(), body_and_signature(self.update)[0], re.M) if self.update else None
        return int(m[1]) if m else 0


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        raise StoreError(redirect_text(req.full_url, newurl))


def redirect_text(url, target):
    return (f"{url} переадресует на {target}. Лампа за переадресацией не идёт: в прошивку надо зашить конечный "
            "адрес. Выбери его, впиши в STORE_URL и проверь: python3 tools/store.py address <адрес>")


def fetch(url, headers=None):
    req = urllib.request.Request(url, headers={"User-Agent": "effect-store", "Cache-Control": "no-cache", **(headers or {})})
    with urllib.request.build_opener(NoRedirect).open(req, timeout=30) as r:
        return r.read(8 << 20)


def cmd_address(args):
    base = args.url.rstrip("/") + "/"
    end = time.time() + args.wait
    while True:
        try:
            catalog = json.loads(fetch(base + "catalog.json"))
            # The lamp has no room for a whole file and reads it in pieces.
            piece = fetch(base + "catalog.json", {"Range": "bytes=0-15"})
            break
        except urllib.error.HTTPError as e:
            trouble = f"{base}catalog.json: HTTP {e.code}. Витрина ещё не опубликована, или адрес не тот"
        except OSError as e:
            trouble = f"{base} не отвечает: {e}"
        except ValueError:
            trouble = f"{base}catalog.json: это не каталог магазина"
        if time.time() > end:
            raise StoreError(trouble)
        time.sleep(5)
    if len(piece) != 16:
        raise StoreError(f"{base} не отдаёт файл частями (Range), лампа не сможет обновляться")
    say(f"адрес годится: {base}, эффектов {len(catalog['effects'])}, переадресации нет")


# ------------------------------------------------------------------ assembling
def sha(data):
    return hashlib.sha256(data).hexdigest()


def module_build(e, data):
    """The `builds` entry of a module file, from its own header."""
    h = struct.unpack_from("<16I", data)
    matrix = h[12]
    return {"target": h[1] & 0xFFFF, "format": h[1] >> 16, "abi": h[2],
            "matrix": [matrix & 0xFF, matrix >> 8 & 0xFF, matrix >> 16 & 1],
            "exports": h[8], "arena": h[5], "size": len(data), "flash": -(-h[3] // SECTOR) * SECTOR,
            "file": e.file, "sha256": sha(data)}


def cmd_assemble(args):
    effects = read_effects()
    release = read_release()
    known = json.loads((args.described / "effects.json").read_text(encoding="utf-8"))
    previous = Previous(args.previous) if args.previous else None
    out = args.out
    shutil.rmtree(out, ignore_errors=True)
    shutil.copytree(SITE, out, ignore=shutil.ignore_patterns("*.test.*", "*.md", ".*"))
    (out / "modules").mkdir()

    entries = []
    for e in effects:
        if e.hidden:
            continue
        if e.name not in known:
            raise StoreError(f"{e.path.name}: эффекта «{e.name}» нет в превью")
        entry = {"id": e.id, "name": e.name, "category": known[e.name]["category"], "description": e.description,
                 "author": e.author, "version": e.version, "builtin": e.builtin, "params": known[e.name]["params"],
                 "builds": []}
        if not e.builtin:
            if not (args.compiled / e.file).is_file():
                raise StoreError(f"{e.path.name}: нет собранного модуля {e.file}, сначала store.py compile")
            body, _ = body_and_signature((args.compiled / e.file).read_bytes())
            data = body + module.sign(body, args.sign)
            (out / e.file).write_bytes(data)
            entry["builds"].append(module_build(e, data))
        entries.append(entry)
    # The order of the lamp's own list: by category, then by name.
    order = list(dict.fromkeys(v["category"] for v in known.values()))
    entries.sort(key=lambda x: (order.index(x["category"]), x["name"]))

    now = int(time.time())
    firmware, released = None, now
    if (args.compiled / "firmware.bin").exists():
        data, signature = (args.compiled / "firmware.bin").read_bytes(), None
        try:
            record = json.loads((args.compiled / "firmware.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            record = None
        before = previous and previous.catalog.get("firmware")
        if before and before["version"] == release["version"]:
            # Publishing effects does not release firmware: lamps have already
            # taken this version, so its file stays byte for byte.
            data = previous.read(before["file"])
            signature = base64.b64decode(before["sig"])
            if data is None or sha(data) != before["sha256"] or not signed(data, signature, public_keys()):
                raise StoreError(f"опубликованная прошивка {before['version']} повреждена: подними version в platformio.ini, [lamp]")
            record = json.loads(previous.read(record_name(before["version"])) or "null")
            released = previous.field("released") or now
        elif before and version_key(before["version"]) > version_key(release["version"]):
            raise StoreError(f"версия прошивки {release['version']} старше опубликованной {before['version']}")
        signature = signature or module.sign(data, args.sign)
        firmware = {"version": release["version"], "file": f"firmware/{release['version']}.bin", "size": len(data),
                    "sha256": sha(data), "sig": base64.b64encode(signature).decode(), "notes": release["note"]}
        (out / "firmware").mkdir()
        (out / firmware["file"]).write_bytes(data)
        (out / record_name(release["version"])).write_text(json.dumps(record), encoding="utf-8")
        issued = max(now, previous.field("issued") + 1 if previous else 0)
        text = update_text(firmware, release["withdrawn"], entries, released, issued)
        (out / UPDATE).write_bytes(text + module.sign(text, args.sign))

    catalog = {"schema": SCHEMA, "firmware": firmware, "withdrawn": release["withdrawn"], "effects": entries}
    (out / "catalog.json").write_text(json.dumps(catalog, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
    if (args.described / "preview.wasm").exists():
        shutil.copy(args.described / "preview.wasm", out / "preview.wasm")
    elif not args.no_preview:
        raise StoreError("нет preview.wasm")
    if args.domain:
        if not re.fullmatch(r"(?=.{4,253}$)([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z]{2,}|(?=.*xn--)[a-z0-9.-]+", args.domain):
            raise StoreError(f"«{args.domain}» — не имя домена (нужно вида lamp.example.ru, без https://)")
        (out / "CNAME").write_text(args.domain + "\n")

    report(check(out, previous, unsigned=args.sign is None, preview=not args.no_preview))


def update_text(firmware, withdrawn, entries, released, issued):
    """The small file a lamp reads instead of catalog.json, docs/self-update.md."""
    abi = module.constant("kAbi")
    lines = ["smartlamp-update 1", f"target {TARGET}", "matrix 16x16x1", f"issued {issued}",
             f"version {firmware['version']}", f"released {released}", f"abi {abi}", f"size {firmware['size']}",
             f"sha256 {firmware['sha256']}", f"file {firmware['file']}"]
    if firmware["notes"]:
        lines.append(f"note {firmware['notes']}")
    lines += [f"withdrawn {v}" for v in withdrawn]
    lines += [f"module {e['id']} {e['version']} {b['size']} {b['sha256']} {b['file']}"
              for e in entries for b in e["builds"] if b["target"] == TARGET and b["abi"] == abi]
    text = "".join(line + "\n" for line in lines).encode()
    if len(text) + module.TRAILER > 64 * 1024 or any(len(line.encode()) > 255 for line in lines):
        raise StoreError(f"{UPDATE} больше, чем лампа читает")
    return text


# -------------------------------------------------------------------- checking
def check(out, previous=None, *, unsigned=False, preview=True):
    """Everything that can be told about a built store without a lamp. Returns
    the list of problems; reads the files anew, trusting nothing it was told."""
    p = []
    try:
        catalog = json.loads((out / "catalog.json").read_text(encoding="utf-8"))
        effects = {e.id: e for e in read_effects()}
    except (OSError, ValueError, StoreError) as e:
        return [str(e)]
    keys = public_keys()
    if catalog.get("schema") != SCHEMA:
        p.append(f"схема каталога {catalog.get('schema')}, нужна {SCHEMA}")
    used = {"catalog.json"}

    def file(entry, what):
        """The file an entry names, if it is there and is what the entry says."""
        rel = entry["file"]
        if not re.fullmatch(r"(modules|firmware)/[A-Za-z0-9._-]+", rel) or ".." in rel or len(rel) > 95:
            p.append(f"{what}: путь «{rel}» должен быть относительным, внутри modules/ или firmware/")
            return None
        used.add(rel)
        if not (out / rel).is_file():
            p.append(f"{what}: нет файла {rel}")
            return None
        data = (out / rel).read_bytes()
        if len(data) != entry["size"]:
            p.append(f"{what}: длина {len(data)}, в каталоге {entry['size']}")
        if sha(data) != entry["sha256"]:
            p.append(f"{what}: sha256 не сходится")
        return data

    entries, seen, names = catalog["effects"], set(), set()
    for x in entries:
        what, e = f"«{x['name']}»", effects.get(x["id"])
        if x["id"] != module.fnv1a(x["name"].encode()):
            p.append(f"{what}: id не от этого имени")
        if x["id"] in seen or folded(x["name"]) in names:
            p.append(f"{what}: такое имя или id уже есть")
        seen.add(x["id"])
        names.add(folded(x["name"]))
        if e is None:
            p.append(f"{what}: нет исходника")
            continue
        for key in ("description", "author", "version", "builtin"):
            if x[key] != getattr(e, key):
                p.append(f"{what}: {key} не как в исходнике")
        if x["builtin"] != (not x["builds"]):
            p.append(f"{what}: у встроенного не бывает модуля, у остальных он обязателен")
        if len({q["key"] for q in x["params"]}) != len(x["params"]):
            p.append(f"{what}: повторяется ключ параметра")
        for b in x["builds"]:
            data = file(b, what)
            if data is None:
                continue
            body, signature = body_and_signature(data)
            if not (unsigned and not any(signature)) and not signed(body, signature, keys):
                p.append(f"{what}: подпись не от ключей из src/modules/Keys.h")
            head = struct.unpack_from("<16I", data)
            if head[0] != module.MAGIC or head[6] != x["id"] or head[7] != x["version"]:
                p.append(f"{what}: в файле другой эффект или другая версия")
            elif {**module_build(e, data), "file": b["file"]} != b:
                p.append(f"{what}: каталог расходится с заголовком модуля")
            else:
                try:
                    module.load(data, module.BASES[0])
                except (module.ModuleError, struct.error, IndexError) as err:
                    p.append(f"{what}: модуль повреждён, {err}")
    for e in effects.values():
        if not e.hidden and e.id not in seen:
            p.append(f"«{e.name}»: есть в исходниках, нет в каталоге")

    if fw := catalog["firmware"]:
        data = file(fw, "прошивка")
        if data is not None:
            signature = base64.b64decode(fw["sig"])
            if not (unsigned and not any(signature)) and not signed(data, signature, keys):
                p.append("прошивка: подпись не от ключей из src/modules/Keys.h")
            if data[:1] != b"\xe9":
                p.append("прошивка: это не образ ESP8266")
            used.add(record_name(fw["version"]))
            try:
                record = json.loads((out / record_name(fw["version"])).read_text(encoding="utf-8"))
            except (OSError, ValueError):
                record = None
            p += record_problems(record, fw["version"], sha(data))
        if fw["version"] in catalog["withdrawn"]:
            p.append(f"прошивка {fw['version']} отозвана")
        used.add(UPDATE)
        if not (out / UPDATE).is_file():
            p.append(f"нет файла {UPDATE}")
        else:
            text, signature = body_and_signature((out / UPDATE).read_bytes())
            if not (unsigned and not any(signature)) and not signed(text, signature, keys):
                p.append(f"{UPDATE}: подпись не от ключей из src/modules/Keys.h")
            stamps = [int(m) for m in re.findall(rb"^(?:issued|released) (\d+)$", text, re.M)]
            if len(stamps) != 2 or text != update_text(fw, catalog["withdrawn"], entries, stamps[1], stamps[0]):
                p.append(f"{UPDATE}: расходится с каталогом")

    if preview and not ((out / "preview.wasm").is_file() and (out / "preview.wasm").read_bytes()[:4] == b"\0asm"):
        p.append("нет preview.wasm")
    if not (out / "index.html").is_file():
        p.append("нет index.html")
    for f in (f for d in ("modules", "firmware") for f in (out / d).glob("**/*") if f.is_file()):
        if f.relative_to(out).as_posix() not in used:
            p.append(f"лишний файл {f.relative_to(out)}")
    try:
        refuse_secrets(f for f in out.rglob("*") if f.is_file())
    except StoreError as e:
        p.append(str(e))
    if previous:
        p += compare(catalog, previous, out)
    return p


def compare(catalog, previous, out):
    """A lamp downloads an effect again only when its version grows: a module
    that changed quietly would never reach the lamps that have the old one."""
    p, now = [], {x["id"]: x for x in catalog["effects"]}
    for old in previous.catalog["effects"]:
        x = now.get(old["id"])
        if x is None:
            say(f"внимание: «{old['name']}» пропадает из магазина; на лампах он останется")
            continue
        if not old["builds"] or not x["builds"]:
            continue
        if x["version"] < old["version"]:
            p.append(f"«{x['name']}»: версия {x['version']} меньше опубликованной {old['version']}")
        for b in x["builds"]:
            was = next((o for o in old["builds"] if o["target"] == b["target"]), None)
            if not was or was["sha256"] == b["sha256"] or x["version"] != old["version"]:
                continue
            # Another key signs differently; what is signed may still be the same.
            published = previous.read(was["file"])
            if published and body_and_signature(published)[0] == body_and_signature((out / b["file"]).read_bytes())[0]:
                continue
            p.append(f"«{x['name']}»: модуль изменился, а версия осталась {x['version']}. Подними её: "
                     f"python3 tools/store.py bump {Path(b['file']).name.rsplit('-', 1)[0]}")
    return p


def report(problems):
    if problems:
        raise StoreError("\n".join(problems))
    say("проверка пройдена")


def cmd_check(args):
    previous = Previous(args.previous) if args.previous else None
    report(check(args.out, previous, unsigned=args.unsigned, preview=not args.no_preview))


def cmd_build(args):
    cmd_compile(args)
    cmd_describe(args)
    cmd_assemble(args)
    files = [f for f in args.out.rglob("*") if f.is_file()]
    say(f"{args.out}: {len(files)} файлов, {sum(f.stat().st_size for f in files) / 1024:.0f} КБ"
        + ("" if args.sign else ", БЕЗ ПОДПИСИ: такие модули берёт только лампа в режиме разработчика"))


def cmd_bump(args):
    for stem in args.effect:
        path = next((d / f"{stem}.cpp" for d in (EFFECTS, COMMUNITY) if (d / f"{stem}.cpp").exists()), None)
        if not path:
            raise StoreError(f"нет эффекта {stem}")
        text, n = re.subn(r"^// store-version: *(\d+)", lambda m: f"// store-version: {int(m[1]) + 1}",
                          path.read_text(encoding="utf-8"), flags=re.M)
        if n != 1:
            raise StoreError(f"{path.name}: нет строки «// store-version:»")
        path.write_text(text, encoding="utf-8")
        say(f"{path.name}: версия {read_effect(path, community=path.parent == COMMUNITY).version}")


# --------------------------------------------------------------------- serving
class Handler(SimpleHTTPRequestHandler):
    """GitHub Pages as a lamp and its page see it: any origin may read, a file
    can be asked for in pieces."""
    extensions_map = {**SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm", ".js": "text/javascript",
                      ".slm": "application/octet-stream", ".slu": "application/octet-stream"}

    def end_headers(self):
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def do_GET(self):
        m = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        path = Path(self.translate_path(self.path))
        if not m or not path.is_file():
            return super().do_GET()
        data = path.read_bytes()
        first, last = int(m[1]), min(int(m[2] or len(data)), len(data) - 1)
        if first > last:
            self.send_response(416)
            self.send_header("Content-Range", f"bytes */{len(data)}")
            self.send_header("Content-Length", "0")
            return self.end_headers()
        self.send_response(206)
        self.send_header("Content-Type", self.guess_type(str(path)))
        self.send_header("Content-Range", f"bytes {first}-{last}/{len(data)}")
        self.send_header("Content-Length", str(last - first + 1))
        self.end_headers()
        self.wfile.write(data[first:last + 1])

    def log_message(self, *args):
        pass


def server(directory, host="127.0.0.1", port=8270):
    return ThreadingHTTPServer((host, port), lambda *a: Handler(*a, directory=str(directory)))


def cmd_serve(args):
    if not (args.out / "catalog.json").exists():
        raise StoreError(f"в {args.out} ничего нет, сначала: python3 tools/store.py build")
    with server(args.out, args.host, args.port) as s:
        say(f"http://{args.host}:{args.port}/   (Ctrl+C — остановить)")
        try:
            s.serve_forever()
        except KeyboardInterrupt:
            pass


def cmd_review(args):
    # Its own script: it needs libraries (uv installs them), the rest does not.
    sys.exit(subprocess.run(["uv", "run", "--quiet", str(ROOT / "tools/store_review.py"), *args.rest]).returncode)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)

    def command(name, run, *groups):
        c = sub.add_parser(name)
        c.set_defaults(run=run)
        if "compiled" in groups:
            c.add_argument("--compiled", type=Path, default=PARTS / "compiled")
        if "described" in groups:
            c.add_argument("--described", type=Path, default=PARTS / "described")
        if "firmware" in groups:
            c.add_argument("--no-firmware", action="store_true", help="modules only")
        if "preview" in groups:
            c.add_argument("--no-preview", action="store_true", help="without preview.wasm")
        if "out" in groups:
            c.add_argument("--out", type=Path, default=OUT)
        if "previous" in groups:
            c.add_argument("--previous", metavar="URL|DIR", help="the store as published, to compare versions with")
        if "sign" in groups:
            c.add_argument("--sign", type=lambda s: Path(s).expanduser(), metavar="KEY.PEM",
                           help="RSA-3072 private key; without it nothing is signed")
            c.add_argument("--domain", default="", help="own domain, written to CNAME")
        return c

    command("build", cmd_build, "compiled", "described", "firmware", "preview", "out", "previous", "sign")
    command("compile", cmd_compile, "compiled", "firmware")
    command("describe", cmd_describe, "described", "preview")
    command("assemble", cmd_assemble, "compiled", "described", "preview", "out", "previous", "sign")
    c = command("check", cmd_check, "out", "previous", "preview")
    c.add_argument("--unsigned", action="store_true", help="accept files with no signature")
    c = command("serve", cmd_serve, "out")
    c.add_argument("--host", default="127.0.0.1", help="0.0.0.0 to let a lamp in the same network read it")
    c.add_argument("--port", type=int, default=8270)
    c = command("bump", cmd_bump)
    c.add_argument("effect", nargs="+", help="source file name without .cpp")
    c = command("address", cmd_address)
    c.add_argument("url")
    c.add_argument("--wait", type=int, default=0, metavar="SECONDS", help="keep asking: Pages takes a while to appear")
    c = command("review", cmd_review)
    c.add_argument("rest", nargs=argparse.REMAINDER)
    args = p.parse_args()
    try:
        args.run(args)
    except StoreError as e:
        sys.exit(f"store: {e}")


if __name__ == "__main__":
    main()
