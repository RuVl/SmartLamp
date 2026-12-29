#!/usr/bin/env python3
"""Does the lamp keep its settings when a browser brings an old panel tab back?
The real firmware on an emulated ESP8266, the real page in the real browser.

    unshare -Urn python3 tools/stress/panel_restore.py firmware.bin \\
        --emulator bekensim --rom bootrom.bin --browser /opt/zen-browser-bin/zen-bin

Firefox and what is made from it (Zen) remember the sliders of a tab. When the
tab is unloaded to save memory and shown again, or closed and reopened, they put
the values back and fire "input", as if the owner had moved every slider. The
panel used to send them all to the lamp.

The browser starts headless with a profile of its own, made in --work. unshare: the
page looks for its WebSocket on port 80, and the lamp in the emulator believes
it is at home. A tab can only be unloaded from the browser's own side, hence
Marionette with system access rather than Playwright.
"""
import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import first_start_emu as emu  # noqa: E402
import panel_heap  # noqa: E402

HOST = "127.0.0.1"
URL = f"http://{HOST}/"
BRIGHTNESS = 0x62726774  # app::keys::kBrightness
SLIDER = "document.querySelector('.main_col input.slider')"  # the first one is the brightness
PREFS = {
    "app.update.enabled": False,
    "browser.aboutwelcome.enabled": False,
    "browser.shell.checkDefaultBrowser": False,
    "browser.startup.homepage": "about:blank",
    "browser.startup.homepage_override.mstone": "ignore",
    "datareporting.policy.dataSubmissionEnabled": False,
    "marionette.port": 2828,
    "startup.homepage_welcome_url": "",
    "zen.welcome-screen.seen": True,
}


class Browser:
    """As much of Marionette's protocol as this needs."""

    def __init__(self, binary, profile):
        shutil.rmtree(profile, ignore_errors=True)
        profile.mkdir(parents=True)
        (profile / "user.js").write_text(
            "".join(f"user_pref({json.dumps(k)}, {json.dumps(v)});\n" for k, v in PREFS.items()))
        self.process = subprocess.Popen(
            [binary, "--headless", "--marionette", "--no-remote", "--profile", str(profile)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            env={**os.environ, "MOZ_REMOTE_ALLOW_SYSTEM_ACCESS": "1"})
        for _ in range(300):
            try:
                self.socket = socket.create_connection(("127.0.0.1", PREFS["marionette.port"]))
                break
            except OSError:
                time.sleep(0.1)
        else:
            self.process.kill()
            raise SystemExit("FAIL: the browser does not start")
        self.stream, self.count = self.socket.makefile("rb"), 0
        self._read()  # the greeting
        self.command("WebDriver:NewSession", {"capabilities": {"alwaysMatch": {}}})
        self.command("WebDriver:SetTimeouts", {"script": 120000})

    def _read(self):
        length = b""
        while (c := self.stream.read(1)) != b":":
            if not c:
                raise SystemExit("FAIL: the browser is gone")
            length += c
        return json.loads(self.stream.read(int(length)))

    def command(self, name, params=None):
        self.count += 1
        message = json.dumps([0, self.count, name, params or {}]).encode()
        self.socket.sendall(b"%d:%s" % (len(message), message))
        _, _, error, result = self._read()
        if error:
            raise SystemExit(f"FAIL: {name}: {error['message']}")
        return result

    def window(self, script):
        """In the browser's own window, where the tabs are; `await` works."""
        self.command("Marionette:SetContext", {"value": "chrome"})
        body = ("const done = arguments[arguments.length - 1];"
                "const win = Services.wm.getMostRecentWindow('navigator:browser'), tabs = win.gBrowser;"
                "const pause = ms => new Promise(r => win.setTimeout(r, ms));"
                f"(async () => {{ {script} }})().then(done, e => done('error: ' + e));")
        result = self.command("WebDriver:ExecuteAsyncScript", {"script": body, "args": []})["value"]
        self.command("Marionette:SetContext", {"value": "content"})
        return result

    def page(self, script):
        """In the lamp's page, whichever tab has it by now; None while none does."""
        for handle in self.command("WebDriver:GetWindowHandles"):
            self.command("WebDriver:SwitchToWindow", {"handle": handle})
            if self.command("WebDriver:GetCurrentURL")["value"] == URL:
                return self.command("WebDriver:ExecuteScript", {"script": script, "args": []})["value"]
        return None

    def close(self):
        self.process.terminate()
        try:
            self.process.wait(20)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()


SHOW = f"const t = tabs.addTrustedTab('{URL}'); tabs.selectedTab = t;"
UNLOAD = ("const t = tabs.selectedTab; tabs.selectedTab = tabs.addTrustedTab('about:blank'); await pause(1500);"
          "if (!tabs.discardBrowser(t, true)) return 'error: not unloaded'; await pause(1500); tabs.selectedTab = t;")
REOPEN = ("const t = tabs.selectedTab; tabs.addTrustedTab('about:blank'); await pause(1500); tabs.removeTab(t);"
          "await pause(1500); tabs.selectedTab = win.SessionStore.undoCloseTab(win, 0);")


def brightness(lamp):
    page = lamp.http("/settings?action=load&auth=0", host=HOST)[2]
    # Settings' packed JSON: the key "value" after the widget's id, then a small number or a one-byte one.
    m = re.search(rb"\x44" + BRIGHTNESS.to_bytes(4, "little") + rb"\xda(?:\x41(.)|([\x60-\x7f]))", page, re.S)
    assert m, "no brightness on the page"
    return m[1][0] if m[1] else m[2][0] & 31


def set_brightness(lamp, percent):
    lamp.http(f"/settings?action=set&auth=0&id={BRIGHTNESS:x}&value={percent}", host=HOST)


def until(what, probe, seconds=90):
    end = time.time() + seconds
    while not probe():
        if time.time() > end:
            raise SystemExit(f"FAIL: never saw {what}")
        time.sleep(1)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("firmware", type=Path)
    p.add_argument("--emulator", required=True)
    p.add_argument("--rom", required=True)
    p.add_argument("--browser", required=True, help="Firefox or Zen, the program itself")
    p.add_argument("--work", type=Path, default=Path("."), help="where the flash, the log and the profile go")
    args = p.parse_args()
    args.port, args.random, args.panel, args.new_image = 80, False, "", args.firmware.read_bytes()
    subprocess.run(["ip", "link", "set", "lo", "up"], check=False)

    flash = panel_heap.lived_in(args)
    lamp = emu.Lamp(args, flash, router=emu.HOME)
    lamp.until(emu.CONNECTED)
    browser = Browser(args.browser, args.work / "browser-profile")
    shown = lambda value: browser.page(f"return {SLIDER}?.value") == str(value)
    failed = 0

    def check(ok, what):
        nonlocal failed
        failed += not ok
        print(f"  {'ok  ' if ok else 'FAIL'} {what}", flush=True)

    try:
        set_brightness(lamp, 65)
        browser.window(SHOW)
        for name, script in {"unloaded and shown again": UNLOAD, "closed and reopened": REOPEN}.items():
            until("65 % on the page", lambda: shown(65))
            time.sleep(3)
            set_brightness(lamp, 5)  # the phone
            error = browser.window(script)
            assert not error, error
            time.sleep(25)  # the emulator is slow: the page, then whatever it sends
            now = brightness(lamp)
            check(now == 5, f"{name}: the lamp is at {now} %, was at 5")
            check(shown(now), "and so says the page")
            set_brightness(lamp, 65)
            browser.window("tabs.reloadTab(tabs.selectedTab);")

        # A guard that also stops the owner would pass everything above.
        until("65 % on the page", lambda: shown(65))
        browser.page("[...document.querySelectorAll('.main_col *')].find(e => e.childElementCount == 0 &&"
                     " e.innerText == 'Лампа').id = 'to-lamp'")
        press(browser, "document.getElementById('to-lamp')")
        time.sleep(2)
        press(browser, SLIDER)  # in the middle of it
        time.sleep(8)
        now = brightness(lamp)
        check(45 <= now <= 55, f"a click on the middle of the slider: {now} %")
    finally:
        browser.close()
        lamp.off()
    raise SystemExit(failed != 0)


def press(browser, element):
    """A press of the mouse, not a click() of a script: the page has to see a person."""
    at = browser.page(f"const r = {element}.getBoundingClientRect();"
                        "return [Math.round(r.x + r.width / 2), Math.round(r.y + r.height / 2)]")
    if at is None:
        raise SystemExit("FAIL: the panel's tab is not there")
    x, y = at
    browser.command("WebDriver:PerformActions", {"actions": [{
        "type": "pointer", "id": "mouse", "parameters": {"pointerType": "mouse"}, "actions": [
            {"type": "pointerMove", "duration": 0, "x": x, "y": y, "origin": "viewport"},
            {"type": "pointerDown", "button": 0}, {"type": "pointerUp", "button": 0}]}]})


if __name__ == "__main__":
    main()
