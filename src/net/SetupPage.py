# Pre-build script: src/net/SetupPage.html, the first-start page, gzipped into
# src/net/SetupPageData.h (gitignored). Also run by itself:
#
#     python3 src/net/SetupPage.py
import gzip
import re
from pathlib import Path

SOURCE = Path("src/net/SetupPage.html")
OUT = Path("src/net/SetupPageData.h")

# The comments are for this repository, not for the lamp's flash.
lines = (re.sub(r"(^|\s+)// .*$", "", line).strip() for line in SOURCE.read_text("utf-8").splitlines())
page = gzip.compress("\n".join(line for line in lines if line).encode(), 9, mtime=0)
text = ("// Generated from src/net/SetupPage.html by src/net/SetupPage.py - do not edit.\n"
        "#pragma once\n#include <pgmspace.h>\n#include <stdint.h>\n"
        f"const uint8_t kSetupPage[{len(page)}] PROGMEM = {{\n"
        + "\n".join(",".join(map(str, page[i:i + 32])) + "," for i in range(0, len(page), 32)) + "\n};\n")
# Left alone when nothing changed, or every build would recompile the panel.
if not OUT.exists() or OUT.read_text("utf-8") != text:
    OUT.write_text(text, "utf-8")
print(f"setup page: {len(page)} B gzipped")
