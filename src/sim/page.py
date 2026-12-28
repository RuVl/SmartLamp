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

# What the simulator says about the lamp is written in one place, platformio.ini:
# the version of the firmware, and the effects its source filter leaves out for
# the store.
config = env.GetProjectConfig()  # type: ignore
sources = config.get("env:d1_mini", "build_src_filter")
names = []
for stem in re.findall(r"-<effects/(\w+)\.cpp>", sources if isinstance(sources, str) else " ".join(sources)):
    source = Path(f"src/effects/{stem}.cpp").read_text("utf-8")
    names.append(re.search(r'^REGISTER_EFFECT\(\w+, *"([^"]+)"', source, re.M).group(1))
write(
    Path("src/sim/lamp.h"),
    '// Generated from platformio.ini by src/sim/page.py — do not edit.\n'
    '#pragma once\n'
    f'constexpr const char* kLampVersion = "{config.get("lamp", "version")}";\n'
    'constexpr const char* kStoreEffects[] = {\n' + "".join(f'    "{n}",\n' for n in names) + '};\n'
)
print(f"sim store: {len(names)} effects")
