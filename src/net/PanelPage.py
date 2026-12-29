# Pre-build script: the first page of the Settings library with
# src/net/PanelGuard.js in front of the library's script, gzipped into
# src/net/PanelPageData.h (gitignored). Taken from the library at every build:
# the address of its script changes with its version, and browsers keep the
# script for a week.
import gzip
import re
from pathlib import Path

Import("env")  # noqa: F821

GUARD = Path("src/net/PanelGuard.js")
OUT = Path("src/net/PanelPageData.h")
LIBRARY = Path(env.subst("$PROJECT_LIBDEPS_DIR/$PIOENV/Settings/src/web/settings.h"))  # noqa: F821

array = re.search(r"settings_index_gz\[\] PROGMEM = \{(.*?)\}", LIBRARY.read_text("utf-8"), re.S)
index = gzip.decompress(bytes(int(b, 0) for b in re.findall(r"\w+", array[1]))).decode()
lines = (re.sub(r"(^|\s+)//( .*)?$", "", line).strip() for line in GUARD.read_text("utf-8").splitlines())
guard = "<script>" + "\n".join(line for line in lines if line) + "</script>"
if index.count("<script ") != 1:
    raise SystemExit(f"{LIBRARY}: the page is not as src/net/PanelPage.py knows it")
page = gzip.compress(index.replace("<script ", guard + "<script ").encode(), 9, mtime=0)
text = ("// Generated from src/net/PanelGuard.js by src/net/PanelPage.py - do not edit.\n"
        "#pragma once\n#include <pgmspace.h>\n#include <stdint.h>\n"
        f"const uint8_t kPanelPage[{len(page)}] PROGMEM = {{\n"
        + "\n".join(",".join(map(str, page[i:i + 32])) + "," for i in range(0, len(page), 32)) + "\n};\n")
# Left alone when nothing changed, or every build would recompile the panel.
if not OUT.exists() or OUT.read_text("utf-8") != text:
    OUT.write_text(text, "utf-8")
print(f"panel page: {len(page)} B gzipped")
