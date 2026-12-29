# Post-build heap budget for the lamp (env:d1_mini and everything that extends it).
#
# The ESP8266 has 80 KB of DRAM and no MMU. What the linker reports as "RAM" is
# only the static part; the panel, WiFi and MQTT take the rest at run time, and
# a build that links fine can still be one page load away from a crash. This
# script adds the run-time model to the exact static numbers from the ELF and
# refuses the build when the predicted margin is gone. The model and every
# measured constant are explained in docs/memory.md - update the
# constants there and here together when the firmware changes shape.
#
# Three kinds of numbers, marked in the output:
#   exact    - read from the ELF or the build flags
#   source   - derived from library or project source (formula, not a guess)
#   measured - taken on the hardware on the date given; re-measure after any
#              change to the network stack, the panel layout or the log size
try:
    Import("env")
except NameError:
    env = None  # imported by tools/stress/lampkeys.py for its parser, not run by PlatformIO

import glob
import os
import re
import subprocess

DRAM_END = 0x3FFFC000  # end of the 80 KB user DRAM; the sys stack lives above

# --- measured on the lamp, 2026-09-19, env d1_mini_mem, WS client + MQTT connected ---
# Heap taken at idle by everything that is not static: WiFi + lwIP (AP+STA,
# DHCP server), the open WebSocket, the MQTT session, LittleFS, GyverDB,
# NeoPixelBus buffers and the Logger. Measured as heap0 - ESP.getFreeHeap() at
# idle with the panel open and the broker connected, log full.
IDLE_TAKEN = 19_600
# Largest transient seen on top of idle: a full page build while the previous
# pushLog() packet was still queued (minfree from the mem: telemetry).
TRANSIENT_PEAK_MEASURED = None  # not measured yet on the 1-Log firmware; model below is used

# --- source: sizes fixed by the libraries ---
PACKET_SIZE = 1024       # sets::SettingsBase::_packet_size - page chunk before ws.binary(). A browser takes the
                         # page over HTTP; only our own tools ask for it over the WebSocket (tools/stress)
HTTP_PIECE = 512         # SettingsWs::kPiece - what the page is built of over HTTP, 16 B of heap around each
WS_MAX_QUEUED = 8        # ESPAsyncWebServer-esphome WS_MAX_QUEUED_MESSAGES on ESP8266
TCP_SND_BUF = 2 * 536    # lwip2-536-feat: TCP_MSS 536, one pbuf copy per send
HTTP_BURST = 6 * 1024    # parallel HTTP connections while the browser loads the page; net::Door keeps to it
MQTT_JSON = 2_400        # floor for one MQTT JSON message (state); the light config is modelled below
AJ_POOL_PAGE = 1024      # ArduinoJson 7 on 32-bit: pools of 128 slots x 8 B, one malloc each
AJ_POOL_SLOTS = 128
PAGE_FIXED = 1_470       # header + WiFi/MQTT/System menus without the log (calibrated: page 4790 B
                         # with 3 x 1024 log and the Тест effect on 2026-09-19)
PAGE_OWNER = 130         # "Система": "erase everything" and its question, and the matrix check (since moved to the
                         # master's page); without a value a widget is 13 B, and 4 B + the UTF-8 text for a label
PAGE_STORE = 330         # the "Эффекты" group (counted from its strings, with a developer switch that has moved)
PAGE_OFF = 2 * 90         # "Включить «...» после сбоя": two effects switched off at once, 13 + 4 B and the text each
PAGE_SELECT = 48         # one Select widget without its label and options (same as a Param widget)
PAGE_HEAD = 120          # the packet's header and the closing brackets
STATUS_TEXT = 160        # wifi::status() or mqtt::status(): the state, the last reason and an address
# On top of a Param widget's 48 B + label (source: sets::Builder in Settings 1.4.3):
# Slider2 adds id2 and a two-value array; a Joystick is a Label plus the stick
# widget; a Text is an Input whose value is the whole text slot (added below).
PAGE_KIND_EXTRA = {"Range": 16, "Joystick": 24, "Text": 8}
# Heap that is not in the 2026-09-19 measurement (estimate): the text slot as a
# GyverDB string entry (core::kTextMax + entry header), SNTP's UDP pcb, the 8 B
# database entries of 16 favourites, the carousel and its order, and those of
# the quiet hours and the alarm.
IDLE_ADDED = 64 + 16 + 48 + 18 * 8 + 2 * 24
# Likewise: the self-update's five numbers and the store's note about the
# version (net::update::kNoteMax), the address the broker knows the lamp by, the
# password of the lamp's own network and the first-start mark; the web handlers
# of our own (Gate, /ota, /module, /store, /setup) and the mDNS pcb with its group.
IDLE_ADDED += 5 * 8 + (16 + 160) + (16 + 32) + (16 + 64) + 8 + 5 * 40 + 80
# The lamp's name is the owner's; discovery is checked with the longest it can
# be: net::kNameMax bytes shown, core::kAddressMax in topics and ids.
LAMP_NAME_MAX = 48
LAMP_ADDRESS_MAX = 32

FAIL_FREE = 4 * 1024     # below this lwIP has no pbufs and WiFi falls over
WARN_FREE = 8 * 1024     # margin for fragmentation: pushLog needs one contiguous block


def B(s):
    return len(s.encode("utf-8"))


def defines(env):
    out = {}
    for d in env.get("CPPDEFINES", []):
        if isinstance(d, (tuple, list)):
            out[d[0]] = d[1]
        else:
            out[d] = None
    return out


def symbol(env, elf, name):
    nm = env.subst("$CC").replace("-gcc", "-nm")  # xtensa-lx106-elf-nm next to the compiler
    out = subprocess.check_output([nm, elf]).decode()
    m = re.search(r"^([0-9a-f]+) . %s$" % re.escape(name), out, re.M)
    if not m:
        raise RuntimeError("symbol %s not in %s" % (name, elf))
    return int(m.group(1), 16)


def dram_names(env, elf):
    nm = env.subst("$CC").replace("-gcc", "-nm")
    out = subprocess.check_output([nm, elf]).decode()
    return set(m.group(1) for m in re.finditer(r"^3ff[0-9a-f]+ [rRdDbB] (\S+)$", out, re.M))


def dram_duplicates(env, elf):
    """Static tables that sit in DRAM once per translation unit: name -> (copies, bytes).

    A `static const` array in a header (FastLED's sin8/sin16 tables are the
    known case) lands in .rodata of every .cpp that uses it, and the ESP8266
    linker keeps .rodata in DRAM. Compiler-made names (__func__, switch tables)
    are expected to repeat and are not reported.
    """
    nm = env.subst("$CC").replace("-gcc", "-nm")
    out = subprocess.check_output([nm, "-S", elf]).decode()
    seen = {}
    for m in re.finditer(r"^(3ff[0-9a-f]+) ([0-9a-f]+) [rRdD] (\S+)$", out, re.M):
        name = m.group(3).split("$")[0]
        if name in ("__func__", "CSWTCH") or not name:
            continue
        copies, size = seen.get(name, (0, 0))
        seen[name] = (copies + 1, size + int(m.group(2), 16))
    return {k: v for k, v in seen.items() if v[0] > 1}


def shared_options(root):
    """Option strings shared by many effects, e.g. core::kPaletteOptions: name -> text."""
    found = {}
    for path in glob.glob(os.path.join(root, "src", "core", "*.cpp")):
        src = open(path, encoding="utf-8").read()
        for m in re.finditer(r'const char (\w+)\[\]\s*(?:CORE_PROGMEM\s*)?=\s*((?:\s*"[^"]*")+)\s*;', src):
            found[m.group(1)] = "".join(literals(m.group(2)))
    return found


def select_options(args, strs, shared):
    """A Select's options: its own FSTR literal, or a shared core:: constant
    (core::paletteOptions() resolves to kPaletteOptions)."""
    if len(strs) > 1:
        return strs[1]
    ref = re.search(r"core::(\w+)", args.split("Select", 1)[1])
    name = ref.group(1) if ref else ""
    if name == "paletteOptions":
        name = "kPaletteOptions"
    if name in shared:
        return shared[name]
    raise RuntimeError("cannot resolve Select options in: %s" % args.strip())


def call_args(src, start):
    """Text between the parentheses opening at src[start], string literals and nesting respected."""
    depth, i, in_str = 0, start, False
    while i < len(src):
        c = src[i]
        if in_str:
            if c == "\\":
                i += 1
            elif c == '"':
                in_str = False
        elif c == '"':
            in_str = True
        elif c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return src[start + 1:i]
        i += 1
    raise RuntimeError("unbalanced parentheses at %d" % start)


def literals(text):
    return [bytes(m.group(1), "utf-8").decode("unicode_escape").encode("latin-1").decode("utf-8")
            for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', text)]


def categories(root):
    """[(enumerator, display name)] in display order, from core/Registry.{h,cpp}."""
    header = open(os.path.join(root, "src", "core", "Registry.h"), encoding="utf-8").read()
    body = re.search(r"enum class Category\s*:\s*\w+\s*\{(.*?)\};", header, re.S).group(1)
    order = re.findall(r"^\s*(\w+)\s*,", re.sub(r"//[^\n]*", "", body), re.M)
    cpp = open(os.path.join(root, "src", "core", "Registry.cpp"), encoding="utf-8").read()
    names = dict(re.findall(r'case Category::(\w+):\s*return FSTR\("([^"]+)"\)', cpp))
    return [(c, names[c]) for c in order]


def param_kind(args):
    """The declaration tag of a PARAM (core/Param.h); a bare min, max, def is a Slider."""
    m = re.search(r"\b(Hue|Switch|Select|Color|Range|Button|Joystick|Text)\s*\{", args)
    return m.group(1) if m else "Slider"


def effects(root):
    """[(name, category, [(label, select options or '', kind)])] from src/effects and the community's
    in the store, as the panel builds them: a lamp may have them all."""
    shared = shared_options(root)
    found = []
    for path in sorted(glob.glob(os.path.join(root, "src", "effects", "*.cpp")) +
                       glob.glob(os.path.join(root, "store", "community", "**", "*.cpp"), recursive=True)):
        src = re.sub(r"//[^\n]*", "", open(path, encoding="utf-8").read())
        # An effect's PARAMs are the ones above its REGISTER_EFFECT (and below
        # the previous one, should a file ever hold more than one).
        start = 0
        for reg in re.finditer(r'REGISTER_EFFECT\(\w+,\s*"([^"]+)",\s*(\w+)\s*\)', src):
            params = []
            for m in re.finditer(r"\bPARAM\(", src[start:reg.start()]):
                args = call_args(src, start + m.end() - 1)
                strs = literals(args)
                kind = param_kind(args)
                opts = select_options(args, strs, shared) if kind == "Select" else ""
                params.append((strs[0], opts, kind))
            found.append((reg.group(1), reg.group(2), params))
            start = reg.end()
    return found


def light_config(name, address, fx_names):
    """Mirror of lightConfig() in src/net/Mqtt.cpp: (payload bytes, ArduinoJson slots, copied strings).
    The slots and strings are what a JsonDocument would cost; publishLight() no longer uses one."""
    import json
    doc = {
        "name": name, "uniq_id": address, "~": "lamp/" + address, "avty_t": "~/avail",
        "dev": {"ids": [address], "name": "SmartLamp " + name, "mdl": "SmartLamp v2", "mf": "RuVl"},
        "cmd_t": "~/cmd/on", "pl_on": "1", "pl_off": "0", "stat_t": "~/state",
        "stat_val_tpl": "{{ '1' if value_json.on else '0' }}",
        "bri_cmd_t": "~/cmd/brightness", "bri_scl": 100, "bri_stat_t": "~/state",
        "bri_val_tpl": "{{ value_json.brightness }}",
        "fx_cmd_t": "~/cmd/effect", "fx_stat_t": "~/state", "fx_val_tpl": "{{ value_json.effect }}",
        "fx_list": fx_names,
    }
    payload = B(json.dumps(doc, ensure_ascii=False, separators=(",", ":")))
    # Every member is a key slot and a value slot; every array element one slot.
    slots = 2 * (len(doc) + 4) + 2 + len(fx_names) + 1
    # Values that are not literals are copied into the pool: String and F().
    copied = [v for v in doc.values() if isinstance(v, str)] + list(doc["dev"].values())[1:] + [address] + fx_names
    strings = sum(-(-(B(s) + 1 + 6) // 4) * 4 for s in copied)  # StringNode: next, length, data
    return payload, slots, strings


def state_model(root, fx, cats):
    """Mirror of publishStateNow() in src/net/Mqtt.cpp: (MQTT packet bytes, heap peak) of the largest state."""
    import json
    source = open(os.path.join(root, "src", "net", "Mqtt.cpp"), encoding="utf-8").read()
    body = function_body(re.sub(r"//[^\n]*", "", source), "publishStateNow")
    known = {"on": True, "brightness": 100, "favourite": False, "carousel": 60, "shuffle": False, "beacon": False,
             "sleep": 240, "quiet": {"limit": 100, "from": "00:00", "to": "00:00"},
             "alarm": {"days": "Каждый день", "at": "00:00", "dawn": 60, "brightness": 100, "now": False},
             "fps": 60, "rssi": -100}
    written = set(re.findall(r'doc\[(?:F\()?"(\w+)"', body))
    if written != set(known) | {"effect", "category", "params"}:
        raise RuntimeError("state_model() does not know these members of the state: %s"
                           % ", ".join(sorted(written ^ (set(known) | {"effect", "category", "params"}))))
    names = dict(cats)
    worst = (0, 0)
    for name, cat, params in fx:
        # A parameter's key is not in the list, its label is longer than any.
        doc = {**known, "effect": name, "category": names[cat], "params": {"key%05d" % i: 65535 for i, _ in enumerate(params)}}
        payload = B(json.dumps(doc, ensure_ascii=False, separators=(",", ":")))
        members = len(doc) + sum(len(v) for v in doc.values() if isinstance(v, dict))
        strings = [k for k in doc] + [name, names[cat]] + [t for v in doc.values() if isinstance(v, dict)
                                                          for kv in v.items() for t in kv if isinstance(t, str)]
        pools = -(-2 * members // AJ_POOL_SLOTS) * AJ_POOL_PAGE
        copied = sum(-(-(B(s) + 1 + 6) // 4) * 4 + 8 for s in strings)  # StringNode and the allocator's header
        topic = len("lamp//state") + LAMP_ADDRESS_MAX
        worst = max(worst, (2 + 2 + topic + 3 + payload, pools + copied + payload + 1 + 2 * topic))
    return worst


def mqtt_model(fx, cats):
    """Largest light config over the categories: (category, MQTT packet bytes, heap peak)."""
    name, address = "x" * LAMP_NAME_MAX, "x" * LAMP_ADDRESS_MAX
    topic = "homeassistant/light/%s/config" % address
    worst = None
    for cat, display in cats:
        names = [n for n, c, _ in fx if c == cat]
        if not names:
            continue
        payload, slots, strings = light_config(name, address, names)
        packet = 1 + 2 + 2 + B(topic) + 2 + payload  # header, remaining length, topic length, topic, packet id
        # publishLight() writes the JSON by hand into one exact String; the
        # topic is built as a String too, with one temporary on the way.
        heap = (payload + 1) + 2 * B(topic)
        if worst is None or packet > worst[1]:
            worst = (display, packet, heap)
    return worst


def page_model(root):
    net_cpp = open(os.path.join(root, "src", "net", "Net.cpp"), encoding="utf-8").read()
    log_bytes = int(re.search(r"kLogBytes\s*=\s*(\d+)", net_cpp).group(1))
    webui = open(os.path.join(root, "src", "net", "WebUi.cpp"), encoding="utf-8").read()
    webui = re.sub(r"//[^\n]*", "", webui)  # comments mention b.Log() too
    # A Log widget carries its whole buffer, in the page and in each push. The
    # one there is must stay on the master's page (buildServicePage()).
    service_src = function_body(webui, "buildServicePage")
    if len(re.findall(r"\bb\.Log\(", webui)) != 1 or "b.Log(kIdLog, log())" not in service_src:
        raise RuntimeError("a Log widget outside buildServicePage(): the page model does not count it")
    # The matrix check is in the registry table but in no list (Registry::service).
    registered = effects(root)
    fx = [f for f in registered if f[1] != "System"]
    cats = categories(root)
    names = dict(cats)
    shown = [c for c, _ in cats if any(fc == c for _, fc, _ in fx)]  # empty categories are not offered
    cat_options = B(";".join(names[c] for c in shown)) + PAGE_SELECT + B("Категория")
    # The effect Select carries the names of the shown effect's category only.
    fx_options = {c: B(";".join(n for n, fc, _ in fx if fc == c)) for c in shown}
    # The text effect's Input carries the whole slot (core/Env.h).
    env_h = open(os.path.join(root, "src", "core", "Env.h"), encoding="utf-8").read()
    text_max = int(re.search(r"kTextMax\s*=\s*(\d+)", env_h).group(1))
    extra = {**PAGE_KIND_EXTRA, "Text": PAGE_KIND_EXTRA["Text"] + text_max}
    # The time zone Select and the summer time Switch in "Система"; the time, in the place of the status
    # line that PAGE_FIXED counts.
    # Its options are built from the quarter-hour table as "+5:30;-3;0;...".
    zone_label = re.search(r'b\.Select\(kIdZone,\s*F\("([^"]+)"\)', webui).group(1)
    quarters = [int(q) for q in re.search(r"kZoneQuarters\[\]\s*PROGMEM\s*=\s*\{([^}]*)\}", webui)
                .group(1).replace("\n", " ").split(",") if q.strip()]

    def zone_text(minutes):
        sign = "" if minutes == 0 else ("-" if minutes < 0 else "+")
        h, m = divmod(abs(minutes), 60)
        return sign + str(h) + (":%d" % m if m else "")

    zone_options = ";".join(zone_text(q * 15) for q in quarters)
    summer_label = re.search(r'b\.Switch\(app::keys::kSummerTime,\s*F\("([^"]+)"', webui).group(1)
    service_label = re.search(r'b\.Switch\(kIdService,\s*F\("([^"]+)"', webui).group(1)
    update, update_text = update_bytes(root, webui)
    system = update + PAGE_SELECT + B(service_label) + PAGE_SELECT + B(summer_label) + PAGE_SELECT + B(zone_label) + B(zone_options) + B("Время") + B("неизвестно")
    # "В избранном", "Менять эффекты" and, with the carousel on, "Вперемешку".
    label, options = re.search(r'b\.Select\(kIdCarousel,\s*F\("([^"]+)"\),\s*F\("([^"]+)"\)', webui).groups()
    favourites = 3 * PAGE_SELECT + B(label) + B(options) + B("В избранном") + B("Вперемешку")
    # The beacon's button, in the longer of its two wordings.
    favourites += PAGE_SELECT + B("Ответить на привет")
    routine = routine_bytes(root) + B(" (сейчас тихие часы)")
    per_effect = {}
    for name, cat, params in fx:
        widgets = sum(48 + B(label) + B(opts) + extra.get(kind, 0) for label, opts, kind in params)
        per_effect[name] = (PAGE_FIXED + PAGE_OWNER + PAGE_STORE + PAGE_OFF + system + favourites + routine + cat_options + fx_options[cat]
                            + PAGE_HEAD + widgets)
    worst = max(per_effect.items(), key=lambda kv: kv[1])
    # The packet buffer grows past PACKET_SIZE by up to one widget: the longest
    # here is a text or a list of options.
    widest = max(update_text, B(zone_options), text_max, *(fx_options[c] for c in shown)) + PAGE_SELECT
    # pushLog: 2 status strings, then a copy in the WS queue
    owner = Page("owner's, " + worst[0], worst[1], widest, 24 + 2 * (16 + STATUS_TEXT))

    # The master's page: its own strings, those of the status line and of the
    # controls, the category and the effect, two states and the journal.
    parts = service_src + function_body(webui, "buildServiceControls") + function_body(webui, "statusLine")
    size = (PAGE_HEAD + len(re.findall(r"\bb\.\w+\(", parts)) * PAGE_SELECT + sum(B(s) for s in literals(parts))
            + cat_options + max(fx_options.values()) + PAGE_SELECT + B("Эффект")
            + 80  # the numbers in the status and memory lines
            + 2 * STATUS_TEXT + log_bytes + 16)
    service = Page("master's", size, log_bytes, 24 + log_bytes + 16 + 2 * (16 + STATUS_TEXT))
    pages = [owner, service]
    largest = max(shown, key=lambda c: sum(1 for _, fc, _ in fx if fc == c))
    catalogue = (len(registered), len(shown), names[largest], sum(1 for _, fc, _ in fx if fc == largest))
    return pages, per_effect, catalogue, mqtt_model(fx, cats), state_model(root, fx, cats)


class Page:
    """One of the two pages the panel builds, with the pushes that go to it."""

    def __init__(self, name, size, widest, push_packet):
        self.name, self.size, self.widest, self.push_packet = name, size, widest, push_packet
        self.chunks = -(-size // PACKET_SIZE)
        # A page build inside the WebSocket callback: the packet buffer (grows
        # past PACKET_SIZE by up to one widget), a malloc'd copy of every chunk
        # in the client's queue and one pbuf copy of the first chunk in flight.
        self.build_peak = (HTTP_PIECE + 128 + widest) + size + -(-size // HTTP_PIECE) * 16 + TCP_SND_BUF + 300
        self.push_peak = push_packet * 2 + TCP_SND_BUF
        self.peak = self.build_peak + self.push_peak


def function_body(src, name):
    """The braces of `... name(...) {...}`, comments already gone."""
    start = src.index("{", re.search(r"[\w&>*]\s+%s\([^)]*\)\s*\{" % name, src).start())
    depth, i, in_str = 0, start, False
    while i < len(src):
        c = src[i]
        if in_str:
            if c == "\\":
                i += 1
            elif c == '"':
                in_str = False
        elif c == '"':
            in_str = True
        elif c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return src[start:i + 1]
        i += 1
    raise RuntimeError("unbalanced braces in " + name)


def update_bytes(root, webui):
    """The self-update's three widgets in "Система", and the longest its text can be."""
    net = os.path.join(root, "src", "net")
    cpp = re.sub(r"//[^\n]*", "", open(os.path.join(net, "SelfUpdate.cpp"), encoding="utf-8").read())
    plan = open(os.path.join(net, "SelfUpdatePlan.h"), encoding="utf-8").read()
    note = int(re.search(r"kNoteMax\s*=\s*(\d+)", plan).group(1))
    status = function_body(cpp, "status")
    head, words = status.split("switch (g_word)")
    words, tail = words.split("if (g_seenMs", 1)
    reasons = max(B(s) for s in literals(function_body(cpp, "errorText")))
    cases = [sum(B(s) for s in literals(c)) + (reasons if "errorText" in c else 0) for c in words.split("case ")]
    text = sum(B(s) for s in literals(head)) + note + max(cases) + sum(B(s) for s in literals("if (g_seenMs" + tail)) + 20
    labels = re.findall(r'(?:kIdUpdateState|kUpdateAuto|kIdUpdate),\s*(?:F\()?"([^"]+)"', webui)
    # 13: the question of "Обновить сейчас", a widget without a value.
    return text + len(labels) * PAGE_SELECT + sum(B(s) for s in labels) + 13, text


def routine_bytes(root):
    """The widgets of src/net/RoutineMenu.h, as they are when no dawn runs (the
    stop button then takes the place of the rest, and is counted all the same)."""
    net = os.path.join(root, "src", "net")
    menu, text = (re.sub(r"//[^\n]*", "", open(os.path.join(net, f), encoding="utf-8").read())
                  for f in ("RoutineMenu.h", "RoutineText.h"))
    widgets = len(re.findall(r"\bb\.(?:Select|Slider|Button|Label)\(|timeWidget\(b, k", menu))
    strings = sum(B(s) for s in literals("".join(re.findall(r'(?:F|FSTR)\("[^"]*"\)', menu + text))))
    return widgets * PAGE_SELECT + strings


def neopixel_bytes(defs):
    w = int(defs.get("MATRIX_WIDTH", 16))
    h = int(defs.get("MATRIX_HEIGHT", 16))
    lead = int(defs.get("LED_LEAD_PIXELS", 0) or 0)
    steps = 4 if "NPB_CONF_4STEP_CADENCE" in defs else 3
    px = w * h + lead
    data = px * 3                       # NeoPixelBus's own copy of the pixels
    i2s = -(-(px * 3 * steps) // 4) * 4  # DMA bit stream, rounded to 4
    idle = 320                          # reset/idle block
    desc = 12 * 32                      # DMA descriptors
    return data + i2s + idle + desc, steps


def check(source, target, env):
    elf = str(target[0])
    root = env.subst("$PROJECT_DIR")
    defs = defines(env)

    heap0 = DRAM_END - symbol(env, elf, "_heap_start")
    neo, steps = neopixel_bytes(defs)
    (pages, per_effect, (n_effects, n_categories, largest_name, largest_count),
     (mqtt_cat, mqtt_packet, mqtt_heap), (state_packet, state_heap)) = page_model(root)
    worst = max(pages, key=lambda p: p.peak)
    chunks = max(p.chunks for p in pages)
    # One MQTT message is built at a time (tick() sends them in turn); the
    # largest is the Home Assistant light config of the largest category.
    mqtt_json = max(MQTT_JSON, mqtt_heap, state_heap)
    # The HTTP burst (browser fetching the page) precedes the WebSocket and does
    # not overlap a build; a build can overlap a queued pushLog and, from loop(),
    # the MQTT JSON that a slider change triggers.
    transient = TRANSIENT_PEAK_MEASURED or (max(HTTP_BURST, worst.peak) + mqtt_json)
    free_idle = heap0 - IDLE_TAKEN - IDLE_ADDED
    free_worst = free_idle - transient

    kind = "measured" if TRANSIENT_PEAK_MEASURED else "model"
    print("")
    print("ESP8266 heap budget (docs/memory.md)")
    print("  catalogue               %6d  effects in %d categories; largest %s (%d)" % (
        n_effects, n_categories, largest_name, largest_count))
    print("  heap at boot            %6d  exact   DRAM_END - _heap_start" % heap0)
    print("  idle, everything up    -%6d  measured 2026-09-19 (includes NeoPixelBus %d B, %d-step)" % (IDLE_TAKEN, neo, steps))
    print("  text slot, SNTP, marks -%6d  estimate (not in the measurement above)" % IDLE_ADDED)
    print("  = free at idle          %6d" % free_idle)
    for p in pages:
        print("  page build + pushLog   %s%6d  model   %d + %d: page %d B (%s) = %d chunks, push packet %d B" % (
            "-" if p is worst else " ", p.peak, p.build_peak, p.push_peak, p.size, p.name, p.chunks, p.push_packet))
    print("  HTTP burst              %6d  model   (does not overlap a build; the larger of the two counts)" % HTTP_BURST)
    print("  MQTT JSON              -%6d  model   HA light config %d B (%s, address of %d)" % (
        mqtt_json, mqtt_packet, mqtt_cat, LAMP_ADDRESS_MAX))
    print("                                  model   state %d B, heap %d while it is written" % (state_packet, state_heap))
    print("  = worst-case free       %6d  %s   (fail < %d, warn < %d)" % (free_worst, kind, FAIL_FREE, WARN_FREE))

    failed = False
    if chunks > WS_MAX_QUEUED:
        print("  !! the page needs %d WebSocket chunks, ESPAsyncWebServer queues %d: the rest is dropped and the panel comes up broken" % (chunks, WS_MAX_QUEUED))
        failed = True
    if mqtt_packet > TCP_SND_BUF:
        print("  !! the Home Assistant light config for %s is %d B; AsyncMqttClient refuses a publish larger than "
              "the TCP send buffer (%d B) and the lamp drops out of Home Assistant - split the category" % (
                  mqtt_cat, mqtt_packet, TCP_SND_BUF))
        failed = True
    if state_packet > TCP_SND_BUF:
        print("  !! the largest MQTT state is %d B; AsyncMqttClient refuses a publish larger than the TCP send buffer "
              "(%d B) and nobody would see the lamp change" % (state_packet, TCP_SND_BUF))
        failed = True
    for name, (copies, size) in sorted(dram_duplicates(env, elf).items()):
        print("  ! %s is in DRAM %d times (%d B): a static table in a header - call it through one "
              ".cpp (see core/Trig.h)" % (name, copies, size))
    reg_h = open(os.path.join(root, "src", "core", "Registry.h"), encoding="utf-8").read()
    capacity = int(defs.get("EFFECT_CAPACITY") or re.search(r"#define EFFECT_CAPACITY (\d+)", reg_h).group(1))
    if n_effects > capacity:
        print("  !! %d effects, the registry table holds %d (EFFECT_CAPACITY in core/Registry.h): "
              "the rest would be missing from the lamp - raise it" % (n_effects, capacity))
        failed = True
    if "two_over_pi" in dram_names(env, elf):
        print("  ! newlib's float trig tables (two_over_pi, npio2_hw, PIo2) are in DRAM, ~1 KB: something "
              "calls sinf/cosf/sin/cos - use core/Trig.h or a polynomial")
    if free_worst < FAIL_FREE:
        print("  !! predicted worst-case free heap %d B < %d B" % (free_worst, FAIL_FREE))
        failed = True
    elif free_worst < WARN_FREE:
        print("  ! predicted worst-case free heap %d B < %d B: little room for fragmentation" % (free_worst, WARN_FREE))
    if failed:
        env.Exit(1)


if env is not None:
    env.AddPostAction("$BUILD_DIR/${PROGNAME}.elf", check)
