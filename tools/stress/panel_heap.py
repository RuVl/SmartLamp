#!/usr/bin/env python3
"""Does the lamp survive its panel being opened? The real firmware on an emulated
ESP8266, the real page in Chromium, several panels at the same moment.

    python3 tools/stress/panel_heap.py firmware.bin --emulator bekensim --rom bootrom.bin \\
        [--rounds 8] [race2 race3 race4 mute]

raceN: N browsers open the panel together and reload it five times, all at once.
mute: 24 connections that ask and never read the answer, then a browser.
A round is a power-on; the last line of each scenario is how many ended in a
restart. The emulator and its ROM are the ones of tools/first_start_emu.py,
Playwright is wanted too. Needs the port free; run it where nothing outside can
be reached, the lamp in it believes it is at home.

The emulator runs some four times slower than the chip, so the page's timers are
stretched by --slow. minfree is there only for a build with -DLAMP_MEMLOG, and
that build opens the service page, half the size of the owner's.
"""
import argparse
import os
import re
import socket
import sys
import time
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import first_start_emu as emu  # noqa: E402

TEXT = 7  # the category with the longest page: «Текст и время», its first effect the running text
DEAD = re.compile(r"Exception \(\d+\)|Panic|CUT HERE|Soft WDT|rst cause:\d")


def change(lamp, widget, value, host="192.168.1.100"):
    query = urllib.parse.urlencode({"action": "set", "auth": 0, "id": emu.key(widget), "value": value})
    assert lamp.http(f"/settings?{query}", host=host)[0] == 200, widget


def lived_in(args):
    """The flash of a lamp in use: at home, no panel password, the largest page."""
    lamp = emu.Lamp(args, emu.flashed(args.new_image))
    lamp.until(emu.ALIVE)
    time.sleep(2)
    flash = lamp.off()
    ap = emu.made_passwords(flash).pop()
    args.panel = ap
    lamp = emu.Lamp(args, flash, phone=ap)
    lamp.until(emu.ALIVE)
    for name, value in {"panel_pass": "", "wifi_ssid": emu.HOME[0], "wifi_pass": emu.HOME[1]}.items():
        assert lamp.set(name, value)[0] == 200, name
    lamp.save(ap)
    lamp = emu.Lamp(args, lamp.off(), router=emu.HOME)
    lamp.until(emu.CONNECTED)
    for name, value in {"ui_quiet": 1, "ui_alarm": 1, "ui_category": TEXT, "ui_effect": 0}.items():
        change(lamp, name, value)
        time.sleep(6)
    time.sleep(40)  # the settings are written half a minute later
    return lamp.off()


def race(pages, url, first, patience):
    """All the pages at once. Seconds until each has its settings, None for never."""
    done, start = {}, time.time()
    hooks = []
    for i, page in enumerate(pages):
        def hook(request, i=i):
            if "action=load" in request.url:
                done.setdefault(i, time.time() - start)
        page.on("requestfinished", hook)
        hooks.append(hook)
    for page in pages:
        try:
            if first:
                page.goto(url, wait_until="commit", timeout=patience * 1000)
            else:
                page.evaluate("setTimeout(() => location.reload(), 0)")
        except Exception:  # refused or cut off: it shows as a page that never came
            pass
    while len(done) < len(pages) and time.time() - start < patience:
        pages[0].wait_for_timeout(200)
    for page, hook in zip(pages, hooks):
        page.remove_listener("requestfinished", hook)
    return [done.get(i) for i in range(len(pages))]


def play(args, browser, scenario, flash):
    lamp = emu.Lamp(args, flash, router=emu.HOME)
    lamp.until(emu.CONNECTED)
    start = len(lamp.uart())
    url = f"http://127.0.0.1:{args.port}/"
    # The page looks for its WebSocket on port 80, and its timers are the lamp's.
    script = f"""(() => {{
        const t = window.setTimeout, i = window.setInterval, W = window.WebSocket, k = {args.slow};
        window.setTimeout = (f, d, ...a) => t(f, (d || 0) * k, ...a);
        window.setInterval = (f, d, ...a) => i(f, (d || 0) * k, ...a);
        window.WebSocket = class extends W {{
            constructor(u, p) {{ super(u.replace(":{args.port}:80/", ":{args.port}/"), p); }}
        }};
    }})()"""

    def panel():
        context = browser.new_context(viewport={"width": 360, "height": 740})
        context.add_init_script(script)
        return context.new_page()

    times, held, pages = [], [], []
    try:
        if scenario == "mute":
            asks = [b"GET /script.js HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n",
                    b"GET /settings?action=load HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", b"GET /set", b""]
            for k in range(24):
                held.append(socket.create_connection(("127.0.0.1", args.port), 5))
                held[-1].sendall(asks[k % 4])
                time.sleep(0.05)
            pages.append(panel())
            for _ in range(4):
                times += race(pages, url, True, 60)
                if times[-1] is not None:
                    break
        else:
            pages += [panel() for _ in range(int(scenario.removeprefix("race")))]
            for k in range(6):
                times += race(pages, url, k == 0, 60)
                if DEAD.search(lamp.uart()[start:]):
                    break
                pages[0].wait_for_timeout(500 * args.slow)
    except OSError as e:
        times.append(None)
        print("   ", e)
    finally:
        for c in held:
            c.close()
        for p in pages:
            p.context.close()
        time.sleep(1)
        log = lamp.uart()[start:]
        lamp.off()
    dead = DEAD.search(log)
    free = re.findall(r"minfree=(\d+)", log)
    print("   ", "RESTART" if dead else "lives  ", " ".join("never" if t is None else f"{t:.1f}" for t in times),
          f"| minfree {free[-1]}" if free else "", flush=True)
    if dead:
        Path(args.work, f"dead-{scenario}-{int(time.time())}.txt").write_text(log)
    return dead is not None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("firmware", type=Path)
    p.add_argument("scenario", nargs="*", default=["race2", "race3", "race4", "mute"])
    p.add_argument("--emulator", required=True)
    p.add_argument("--rom", required=True)
    p.add_argument("--rounds", type=int, default=8)
    p.add_argument("--slow", type=float, default=4)
    p.add_argument("--port", type=int, default=18181)
    p.add_argument("--work", default=".", help="where the flash and the logs go")
    args = p.parse_args()
    args.random, args.panel, args.new_image = False, "", args.firmware.read_bytes()
    from playwright.sync_api import sync_playwright

    flash = lived_in(args)
    bad = 0
    with sync_playwright() as pw:
        browser = pw.chromium.launch()
        for scenario in args.scenario:
            print(scenario)
            dead = sum(play(args, browser, scenario, flash) for _ in range(args.rounds))
            print(f"{scenario}: {dead} of {args.rounds} rounds ended in a restart")
            bad += dead
        browser.close()
    raise SystemExit(bad != 0)


if __name__ == "__main__":
    main()
