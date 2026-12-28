import re
import sys
from pathlib import Path

try:
    Import("env")  # type: ignore (PlatformIO SConscript)
except Exception:
    print("Not running under PlatformIO")
    sys.exit(1)


def write(path, text):
    # Only a change: the headers are inputs of the build.
    if not path.exists() or path.read_text("utf-8") != text:
        path.write_text(text, "utf-8")


html = Path("src/sim/index.html").read_text("utf-8")
# The lamp's own «Магазин» page, served as the lamp does.
store = Path("src/net/StorePage.html")
store = store.read_text("utf-8") if store.exists() else ""

# Into the source tree (gitignored), not the build dir, so the IDE always
# indexes it and `pio run -t clean` cannot take it away. Quoted #include
# from src/sim/ finds it via the including file's own directory, no -I needed.
out = Path("src/sim/page.h")
write(
    out,
    '// Generated from src/sim/index.html by src/sim/page.py — do not edit.\n'
    '#pragma once\n'
    'const char kPage[] = R"HTML(\n' + html + '\n)HTML";\n'
    + ('const char kStorePage[] = R"HTML(' + store + ')HTML";\n')
)
print(f"sim page: {out} ({len(html)} chars)")

# Which effects are the store's is written in one place: the source filter of
# the lamp's firmware, which leaves them out.
config = env.GetProjectConfig()  # type: ignore
stems = []
for name in ("env:d1_mini", "env:d1_mini_mod"):
    if config.has_section(name):
        lines = config.get(name, "build_src_filter")
        stems = re.findall(r"-<effects/(\w+)\.cpp>", lines if isinstance(lines, str) else " ".join(lines))
    if stems:
        break
names = []
for stem in stems:
    path = Path(f"src/effects/{stem}.cpp")
    m = re.search(r'^REGISTER_EFFECT\(\w+, *"([^"]+)"', path.read_text("utf-8"), re.M) if path.exists() else None
    if m:
        names.append(m.group(1))
write(
    Path("src/sim/store_effects.h"),
    '// Generated from platformio.ini by src/sim/page.py — do not edit.\n'
    '#pragma once\n'
    'const char* const kStoreEffects[] = {\n' + "".join(f'    "{n}",\n' for n in names) + '};\n'
)
print(f"sim store: {len(names)} effects")
