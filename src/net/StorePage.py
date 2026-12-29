# Pre-build script: src/net/StorePage.html, the lamp's store page, gzipped into
# src/net/StorePageData.h (gitignored). Also run by itself:
#
#     python3 src/net/StorePage.py [STORE_URL]      # the header
#     python3 src/net/StorePage.py STORE_URL -      # the gzipped page, to stdout
import base64
import gzip
import hashlib
import re
import shlex
import sys
from pathlib import Path
from urllib.parse import urlsplit

try:
    Import("env")  # type: ignore (PlatformIO SConscript)
except NameError:
    env = None

SOURCE = Path("src/net/StorePage.html")
OUT = Path("src/net/StorePageData.h")


def store_url():
    """The build's STORE_URL, or the default in StoreUrl.h."""
    if env is None:
        given = sys.argv[1] if len(sys.argv) > 1 else None
    else:
        # Not CPPDEFINES: a pre-script runs before PlatformIO has put the flags there.
        flags = env.get("BUILD_FLAGS", [])
        flags = env.subst(" ".join(flags if isinstance(flags, list) else [flags]))
        words = shlex.split(re.sub(r"(^|\s)-D\s+", r"\1-D", flags))
        found = [w.split("=", 1)[1] for w in words if w.startswith("-DSTORE_URL=")]
        given = found[-1].strip('"') if found else None
    url = given or re.search(r'#define STORE_URL "([^"]+)"', Path("src/net/StoreUrl.h").read_text("utf-8")).group(1)
    parts = urlsplit(url)
    if parts.scheme not in ("http", "https") or not parts.hostname or re.search(r'["\\<>\s]', url):
        sys.exit(f"STORE_URL is not an http(s) address: {url}")
    return url


def render(url):
    html = SOURCE.read_text("utf-8").replace("__STORE_URL__", url)
    # The comments are for this repository, not for the lamp's flash.
    lines = (re.sub(r"(^|\s+)// .*$", "", line).strip() for line in html.splitlines())
    html = "\n".join(line for line in lines if line)

    # Nothing but the page's own script runs, even if a name from the catalogue
    # ever reached the markup. Any http address may be framed and fetched: in
    # developer mode the storefront can be anywhere.
    def digest(tag):
        body = re.search(rf"<{tag}>(.*?)</{tag}>", html, re.S).group(1)
        return "'sha256-" + base64.b64encode(hashlib.sha256(body.encode()).digest()).decode() + "'"

    policy = (f"default-src 'none'; script-src {digest('script')}; style-src {digest('style')}; img-src 'self'; "
              "connect-src http: https:; frame-src http: https:; base-uri 'none'; form-action 'none'")
    return html.replace('<meta charset="utf-8">',
                        f'<meta charset="utf-8">\n<meta http-equiv="Content-Security-Policy" content="{policy}">')


url = store_url()
page = gzip.compress(render(url).encode(), 9, mtime=0)
if env is None and sys.argv[2:] == ["-"]:
    sys.stdout.buffer.write(page)
    sys.exit()
text = ("// Generated from src/net/StorePage.html by src/net/StorePage.py - do not edit.\n"
        "#pragma once\n"
        "#include <stdint.h>\n"
        "#ifndef PROGMEM\n#define PROGMEM\n#endif\n"
        f"// Storefront: {url}\n"
        f"const uint8_t kStorePage[{len(page)}] PROGMEM = {{\n"
        + "\n".join(",".join(map(str, page[i:i + 32])) + "," for i in range(0, len(page), 32)) + "\n};\n")
# Left alone when nothing changed, or every build would recompile the panel.
if not OUT.exists() or OUT.read_text("utf-8") != text:
    OUT.write_text(text, "utf-8")
print(f"store page: {OUT} ({len(page)} B gzipped, storefront {url})")
