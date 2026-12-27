"""What every bench script needs to address the lamp: the panel's hashes, the
lamp's own keys and the effect catalogue with parameter ranges.

Hashes mirror the firmware - su() is su::hash from StringUtils (Settings
widget ids, actions), fnv() is hal::paramKey from src/hal/Storage.h. The
catalogue is read from src/effects the way the firmware orders it
(core/Registry.h: by category, then by name), so it never goes stale."""

import glob
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

sys.path.insert(0, os.path.join(ROOT, "tools"))
from memory_budget import call_args, literals, param_kind, select_options, shared_options  # noqa: E402


def su(s: str) -> int:
    h = 0
    for c in s.encode("utf-8"):
        h = (h + (h << 5) + c) & 0xFFFFFFFF
    return h


def fnv(effect: str, key: str) -> int:
    h = 2166136261
    for c in (effect + "." + key).encode("utf-8"):
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


APP = {"lamp": 0x6C616D70, "brgt": 0x62726774}  # src/app/Keys.h; 'efcx' is no longer a widget


def key_id(k: str) -> int:
    """'lamp' | 'brgt' -> app key; 'Effect.param' -> paramKey; else a widget id or db key by name."""
    if k in APP:
        return APP[k]
    if "." in k:
        return fnv(*k.split(".", 1))
    return su(k)


def _number(text: str, src: str) -> int:
    """A slider bound: a literal, a constexpr of the same file (kMaxFish), or one off it (kMaxLen - 1)."""
    m = re.fullmatch(r"\s*(-?\w+)\s*(?:([+-])\s*(\d+))?\s*", text)
    name, sign, by = m.groups()
    if not re.fullmatch(r"-?\d+", name):
        name = re.search(r"\b%s\s*=\s*(-?\d+)" % name, src).group(1)
    return int(name) + (int(sign + by) if by else 0)


def _catalogue():
    header = open(os.path.join(ROOT, "src", "core", "Registry.h"), encoding="utf-8").read()
    body = re.search(r"enum class Category\s*:\s*\w+\s*\{(.*?)\};", header, re.S).group(1)
    order = re.findall(r"^\s*(\w+)\s*,", re.sub(r"//[^\n]*", "", body), re.M)
    effects, params = [], {}
    shared = shared_options(ROOT)
    for path in sorted(glob.glob(os.path.join(ROOT, "src", "effects", "*.cpp"))):
        src = re.sub(r"//[^\n]*", "", open(path, encoding="utf-8").read())
        reg = re.search(r'REGISTER_EFFECT\(\w+,\s*"([^"]+)",\s*(\w+)\s*\)', src)
        if not reg:
            continue
        name, cat = reg.group(1), reg.group(2)
        effects.append((order.index(cat), name.encode("utf-8"), name, cat))
        ranges = {}
        for m in re.finditer(r"\bPARAM\(", src):
            args = call_args(src, m.end() - 1)
            # The label may hold a comma of its own («Температура, K»).
            key, rest = re.match(r'\s*(\w+)\s*,\s*"(?:[^"\\]|\\.)*"\s*,(.*)', args, re.S).groups()
            kind = param_kind(args)
            if kind == "Select":
                ranges[key] = (0, select_options(args, literals(args), shared).count(";"))
            elif kind == "Switch":
                ranges[key] = (0, 1)
            elif kind == "Hue":
                ranges[key] = (0, 255)
            elif kind == "Slider":
                ranges[key] = tuple(_number(x, src) for x in rest.split(",")[:2])
            # Color, Range, Joystick pack two halves into the word and Button and
            # Text have no value: none has a single range to drive.
        params[name] = ranges
    effects.sort()  # category, then UTF-8 bytes: the firmware's order
    return [(name, cat) for _, _, name, cat in effects], params


_CAT, PARAMS = _catalogue()  # PARAMS: effect -> {key: (min, max)}; Switch/Select as 0..n
# The bright test patterns blind the bench camera; the first four are enough.
PARAMS.get("Тест", {}).update({"pattern": (0, 3)})

EFF = [name for name, _ in _CAT]          # catalogue order, as "next effect" walks it
CATEGORIES = list(dict.fromkeys(cat for _, cat in _CAT))  # non-empty, as the panel offers them


def effect_sets(index: int):
    """The panel's two Selects for EFF[index]: [(widget, position), ...].

    The panel indexes the effect within the category of the owner's last choice,
    so the category goes first; picking it switches the lamp to an effect in it."""
    name, cat = _CAT[index % len(_CAT)]
    in_cat = [n for n, c in _CAT if c == cat]
    return [("ui_category", CATEGORIES.index(cat)), ("ui_effect", in_cat.index(name))]


# What a browser fetches when the panel is opened; all served from PROGMEM.
STATIC = ["/", "/script.js", "/style.css", "/favicon.svg"]
