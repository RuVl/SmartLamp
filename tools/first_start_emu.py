#!/usr/bin/env python3
"""The first start and WiFi of the real firmware on an emulated ESP8266.

The firmware image, the SDK's WiFi stack and the chip's ROM code are the real
ones; the silicon, a phone on the lamp's access point and a home router are
simulated. What the host tests cannot see: the password as the flash keeps it,
what an update does to a lamp in use, the pages as a phone gets them.

    python3 tools/first_start_emu.py --emulator bekensim --rom bootrom.bin \\
        --new firmware.bin --old firmware-before.bin [scenario ...]

bekensim: https://github.com/openshwprojects/BekenEmulator; bootrom.bin: the
ESP8266 mask ROM, jcmvbkbc/esp-elf-rom. Neither is part of this repository.
`--old`: a build from before the first-start guide, for the update scenarios.
The "router" scenario needs an emulator whose access point can be without power:
EMU_AP_OFF=<from>-<to>[,...], a patch of ours to its src/wifipeer.cpp.
Slower than the chip, and says nothing about heap or timing. No lamp, no network.
"""
import argparse
import gzip
import http.client
import json
import os
import re
import signal
import struct
import subprocess
import time
import urllib.parse

FLASH = 0x400000
FS, FS_END = 0x300000, 0x3FA000
LETTERS = "adfhkmptwxy2347"  # src/net/FirstRun.h
HOME = ("Home Net", "home-pass-1")
ALIVE = "\nWiFi: "  # the network part of the start is under way
CONNECTED = "WiFi: подключено, IP "
AP_OPEN = "сети нет, точка доступа открыта"
HELP = "показываю пароль лампы"
STALL = "цикл стоял"  # no frame for a while
SDK, SDK_END = 0x3FD000, 0x400000  # where the SDK keeps the network and the key it made of it


def crc32(data):
    """The CRC elf2bin.py writes into an image."""
    c = 0xFFFFFFFF
    for b in data:
        c ^= b << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7 if c & 0x80000000 else c << 1) & 0xFFFFFFFF
    return c


def patched(image, old, new):
    """The image with one string literal replaced by another of the same length."""
    assert len(old) == len(new) and image.count(old) >= 1
    image = bytearray(image.replace(old, new))
    struct.pack_into("<2I", image, 0x1010, 0, 0)
    struct.pack_into("<2I", image, 0x1010, len(image), crc32(image))
    return bytes(image)


def flashed(image, flash=b"\xff" * FLASH):
    size = (len(image) + 4095) // 4096 * 4096
    return image.ljust(size, b"\xff") + flash[size:]


def key(text):
    """StringUtils' hash: GyverDB's keys and Settings' ids."""
    h = 0
    for b in text.encode():
        h = (h * 33 + b) & 0xFFFFFFFF
    return f"{h:x}"


class Lamp:
    """One time in the socket."""

    def __init__(self, args, flash, phone=None, router=None, router_off=None, packets=None, cut=None):
        self.args = args
        path = lambda name: os.path.join(args.work, name)
        self.saved, self.log = path("after.bin"), path("uart.txt")
        self.ops = path("flash.log")
        with open(path("flash.bin"), "wb") as f:
            f.write(flash)
        for old in (self.saved, self.ops):
            if os.path.exists(old):
                os.remove(old)
        cmd = [args.emulator, path("flash.bin"), "--chip", "ESP8266", "--with-boot", "--only-uart",
               "--rom", args.rom, "--flash-save", self.saved]
        if phone is not None:
            cmd += ["--wifi-peer", "sta", "--wifi-pass", phone, "--net-forward", f"{args.port}:80"]
        elif router is not None:
            cmd += ["--wifi-peer", "ap", "--wifi-ssid", router[0], "--wifi-pass", router[1],
                    "--net-forward", f"{args.port}:80"]
            router = None
        elif phone is None:
            cmd += ["--wifi-peer", "sta", "--wifi-pass", "not-the-password"]
        if router is not None:
            cmd += ["--wifi-ap", ":".join(router)]
        if packets:  # what the lamp's IP stack sends and gets, and what is on the air
            cmd += ["--pcap-ip", packets + ".ip", "--pcap", packets + ".air"]
        env = {**os.environ, "EMU_ANY_IMAGE": "1", "EMU_FLASH_LOG": self.ops}
        if cut:  # the plug is pulled at the n-th change of the flash, before it or halfway through it
            env.update(EMU_CUT_OP=str(cut[0]), EMU_CUT_SAVE=self.saved, **({"EMU_CUT_TORN": "1"} if cut[1] else {}))
        if router_off:  # seconds of the lamp's time
            env["EMU_AP_OFF"] = router_off
        self.out = open(self.log, "wb")
        self.proc = subprocess.Popen(cmd, stdout=self.out, stderr=subprocess.STDOUT, env=env)

    def uart(self):
        with open(self.log, "rb") as f:
            return f.read().decode(errors="replace")

    def until(self, text, seconds=120, after=0):
        end = time.time() + seconds
        while True:
            at = self.uart().find(text, after)
            if at >= 0:
                return at + len(text)
            if self.proc.poll() is not None or time.time() > end:
                print(self.uart()[-1800:])
                self.off()
                raise SystemExit(f"FAIL: no {text!r} on the UART in {seconds} s")
            time.sleep(0.05)

    def save(self, panel):
        """The panel's restart button: saves at once, where waiting takes ten seconds of the lamp's time."""
        before = len(self.uart())
        self.press("ui_restart", panel)
        self.until(ALIVE, seconds=900, after=before)

    def press(self, name, panel):
        """A button of the panel. Once: the lamp may be off before it has answered."""
        query = urllib.parse.urlencode({"action": "click", "id": key(name), "value": "", "auth": key(panel)})
        self.http("/settings?" + query, answer=False)

    def marks(self, count, seconds=900):
        """Waits for the n-th write into the log of power-ons (src/hal/PowerLog.h)."""
        end = time.time() + seconds
        while time.time() < end:
            if os.path.exists(self.ops):
                with open(self.ops) as f:
                    if sum(0x3FB000 <= int(l.split()[2], 16) < 0x3FC000 for l in f if len(l.split()) == 4) >= count:
                        return
            time.sleep(0.2)
        self.off()
        raise SystemExit("FAIL: the power-on is not on record")

    def off(self):
        """Pulls the plug; the flash as it is then."""
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGINT)
            try:
                self.proc.wait(30)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.out.close()
        with open(self.saved, "rb") as f:
            return f.read()

    def http(self, path, form=None, host="192.168.4.1", seconds=1500, answer=True):
        """One request of the phone's; waits for the access point to take it - fifty seconds of the
        lamp's time if it has a network to look for."""
        end = time.time() + seconds
        while True:
            c = http.client.HTTPConnection("127.0.0.1", self.args.port, timeout=180)
            try:
                # As the lamp's own page sends them, or it takes no changes.
                headers = {"Host": host, "Connection": "close", "Referer": f"http://{host}/"}
                body = None
                if form is not None:
                    body = urllib.parse.urlencode(form)
                    headers["Content-Type"] = "application/x-www-form-urlencoded"
                c.request("POST" if form is not None else "GET", path, body, headers)
                r = c.getresponse()
                return r.status, r.headers, r.read()
            except (OSError, http.client.HTTPException) as e:
                # Refused: the phone is not on the network yet, nothing was sent.
                if not answer and not isinstance(e, ConnectionRefusedError):
                    return None
                if time.time() > end or self.proc.poll() is not None:
                    print(self.uart()[-1800:])
                    self.off()
                    raise SystemExit(f"FAIL: no answer to {path}")
                time.sleep(1)
            finally:
                c.close()

    def state(self):
        status, _, body = self.http("/setup/state")
        return json.loads(body) if status == 200 else status

    def set(self, name, value):
        """A field of the panel, as the page saves it."""
        query = urllib.parse.urlencode({"action": "set", "id": key(name), "value": value,
                                        "auth": key(self.args.panel)})
        return self.http(f"/settings?{query}")


def expect(ok, what):
    print(f"  {'ok  ' if ok else 'FAIL'} {what}")
    if not ok:
        raise SystemExit(1)


def expect_quietly(ok, what):
    if not ok:
        expect(ok, what)


def made_passwords(flash):
    """What looks like a made-up password in the settings."""
    pattern = rb"(?<![%s])[%s]{12}(?![%s])" % ((LETTERS.encode(),) * 3)
    return set(m.decode() for m in re.findall(pattern, flash[FS:FS_END]) if len(set(m)) > 2)


def new_lamp(args):
    """Empty flash, once in the socket: the flash and the password made."""
    lamp = Lamp(args, flashed(args.new_image))
    lamp.until(ALIVE)
    time.sleep(1)
    flash = lamp.off()
    made = made_passwords(flash)
    expect(len(made) == 1, f"one password in the settings: {made}")
    return flash, made.pop()


def first_start(args):
    """Empty flash: the password, the page a phone gets, a wrong and a right WiFi password."""
    flash, password = new_lamp(args)
    again, other = new_lamp(args)
    if args.random:
        expect(password != other, "another lamp, another password")

    lamp = Lamp(args, flash, phone=password, router=HOME)
    status, headers, _ = lamp.http("/generate_204", host="connectivitycheck.gstatic.com")
    expect((status, headers["Location"]) == (302, "http://192.168.4.1/setup"),
           "after a restart the phone gets in with the same password; Android's question is redirected")
    status, headers, _ = lamp.http("/hotspot-detect.html", host="captive.apple.com")
    expect(status == 302, "so is the iPhone's")
    status, headers, _ = lamp.http("/")
    expect(status == 302, "the bare address leads to the page")
    status, _, _ = lamp.http("/?panel")
    expect(status == 200, "and the panel is still reachable")
    status, headers, body = lamp.http("/setup")
    expect(status == 200 and "Подключим лампу".encode() in gzip.decompress(body), f"the page, {len(body)} B")

    end = time.time() + 240
    state = lamp.state()
    while not state["nets"] and time.time() < end:
        time.sleep(2)
        state = lamp.state()
    print("  state:", json.dumps(state, ensure_ascii=False))
    expect(HOME[0] in [n[0] for n in state["nets"]], "the home network is on the list")
    expect(state["panel"] == password, "the panel has the same password")

    expect(lamp.http("/setup/join", {"ssid": HOME[0], "pass": "short"})[0] == 400, "a short password is refused at once")
    expect(lamp.http("/setup/join", {"ssid": HOME[0], "pass": "wrong-password"})[0] == 202, "a wrong one is tried")
    state = wait_outcome(lamp)
    expect(state["outcome"] in ("password", "noanswer"), f"and fails: {state['outcome']}")
    lamp.http("/setup/join", {"ssid": HOME[0], "pass": HOME[1]})
    state = wait_outcome(lamp)
    expect(state["outcome"] == "joined" and state["ip"].startswith("192.168."), f"the right one works: {state['ip']}")
    flash = lamp.off()
    expect(HOME[1].encode() in flash[FS:FS_END] and b"wrong-password" not in flash[FS:FS_END],
           "only the network that works is saved")
    expect(made_passwords(flash) == {password}, "the lamp's password is unchanged")

    # Twice: the first start as a lamp in use still changes the SDK's settings.
    for _ in range(2):
        before = flash
        lamp = Lamp(args, before, router=HOME)
        lamp.until(CONNECTED)
        time.sleep(5)
        flash = lamp.off()
        expect(STALL not in lamp.uart(), "after a power cut it connects by itself, and the picture never stops")
    expect(flash[SDK:SDK_END] == before[SDK:SDK_END], "nor is anything written to the SDK's sectors")


def wait_outcome(lamp, seconds=2400):
    end = time.time() + seconds
    while time.time() < end:
        state = lamp.state()
        if state["outcome"] not in ("", "trying"):
            return state
        time.sleep(1)
    raise SystemExit("FAIL: no verdict on the network")


def used_lamp(args, image, ap):
    """A lamp set up by the firmware before this one."""
    lamp = Lamp(args, flashed(image), phone=ap)
    lamp.until(ALIVE)
    for name, value in {"wifi_ssid": HOME[0], "wifi_pass": HOME[1], "panel_pass": args.panel}.items():
        expect(lamp.set(name, value)[0] == 200, f"the old firmware takes {name}")
    lamp.save(ap)  # the new panel password counts from the restart
    flash = lamp.off()
    expect(HOME[1].encode() in flash[FS:FS_END] and args.panel.encode() in flash[FS:FS_END], "and has saved them")
    return flash


def update(args):
    """A lamp in use gets this firmware: nothing of the owner's may change."""
    for ap in ("smartlamp", "ownerpass"):
        print(f"access point password of the old firmware: {ap}")
        old = args.old_image if ap == "smartlamp" else patched(args.old_image, b"smartlamp", ap.encode())
        before = used_lamp(args, old, ap)

        # The router is there: it connects, as before.
        lamp = Lamp(args, flashed(args.new_image, before), router=HOME)
        lamp.until(CONNECTED)
        after = lamp.off()
        expect(HELP not in lamp.uart(), "connects, shows nothing on the matrix")
        expect(not made_passwords(after), "no password was made")

        # And without the router the owner gets in with what they know.
        lamp = Lamp(args, flashed(args.new_image, before), phone=ap)
        status, _, body = lamp.http("/")
        expect(status == 200, "without the router: the access point has the old password, / is the panel")
        expect(lamp.http("/setup")[1].get("Content-Length") != lamp.http("/nothing")[1].get("Content-Length")
               or lamp.http("/setup/state")[2][:1] != b"{", "no setup page")
        granted = lamp.http(f"/settings?action=load&auth={key(args.panel)}")[2]
        denied = lamp.http(f"/settings?action=load&auth={key('something-else')}")[2]
        expect(len(granted) > 4 * len(denied), f"the panel password is the owner's ({len(granted)} B against {len(denied)})")
        lamp.save(args.panel)
        after = lamp.off()
        expect(ap.encode() in after[FS:FS_END] and args.panel.encode() in after[FS:FS_END] and
               HOME[1].encode() in after[FS:FS_END], "all three passwords are in the settings")

        # A later firmware without the owner's secrets.ini: the password stays.
        lamp = Lamp(args, after, phone=ap)
        expect(lamp.http("/")[0] == 200, "and still the same after another restart")
        with open(os.path.join(args.work, "used.flash"), "wb") as f:
            f.write(lamp.off())


def lamp_after_update(args):
    path = os.path.join(args.work, "used.flash")
    if not os.path.exists(path):
        update(args)
    # Kept between runs, and so with the firmware of an earlier one.
    with open(path, "rb") as f:
        return flashed(args.new_image, f.read())


def gesture(args):
    """Five quick power-ons on a lamp in use, whose owner forgot everything."""
    used = lamp_after_update(args)
    ap = "ownerpass"
    # The scenario before this one pulled the plug twice, and quickly.
    flash = used[:0x3FB000] + b"\xff" * 4096 + used[0x3FC000:]
    for n in range(1, 5):
        lamp = Lamp(args, flash)
        # An empty sector takes an erase and a header first.
        lamp.marks(3 if n == 1 and flash[0x3FB000:0x3FB004] != b"1LWP" else 1)
        flash = lamp.off()
        expect(HELP not in lamp.uart(), f"power-on {n}: nothing")

    lamp = Lamp(args, flash, phone=ap)
    lamp.until(HELP)
    state = lamp.state()
    expect(state["help"] == 1 and state["panel"] is None, "the page is open and does not tell the panel's password")
    expect(lamp.http("/setup/ask", {"what": "panel"})[0] == 202, "reset of the panel password asked for")
    time.sleep(3)
    expect(lamp.state()["panel"] == ap, "it is the access point's now")
    granted = lamp.http(f"/settings?action=load&auth={key(ap)}")[2]
    denied = lamp.http(f"/settings?action=load&auth={key(args.panel)}")[2]
    expect(len(granted) > 4 * len(denied), "and works at once, without a restart")
    flash = lamp.off()
    expect(HOME[1].encode() in flash[FS:FS_END], "the home network is still saved")

    # The run ended with the help. Three quick ones, one evening of light - the
    # second mark says it has stayed on - and one more: not the fifth in a row.
    for n in range(5):
        lamp = Lamp(args, flash)
        lamp.marks(2 if n == 3 else 1)
        time.sleep(1)
        flash = lamp.off()
        expect(HELP not in lamp.uart(), "nothing" if n != 3 else "nothing, and it stays on")


def router(args):
    """The router needs longer than the lamp after a power cut; later it goes off and comes back."""
    used = lamp_after_update(args)
    air = os.path.join(args.work, "router")
    lamp = Lamp(args, used, router=HOME, router_off="0-60,90-160", packets=air)
    at = lamp.until(AP_OPEN, seconds=3000)
    at = lamp.until(CONNECTED, seconds=3000, after=at)
    expect(True, "the router came up after that: connected without a restart")
    at = lamp.until(AP_OPEN, seconds=6000, after=at)
    lamp.until(CONNECTED, seconds=9000, after=at)
    time.sleep(5)
    expect(lamp.uart().count("reset:") == 1, "it was gone for more than a minute: connected again, no restart")
    # used.flash has never been on the network: the first time costs the SDK the
    # making of the key, 0.7 s here. The second must not.
    uart = lamp.uart()
    expect(STALL not in uart[uart.find(CONNECTED):], "the picture did not stop when it came back")
    flash = lamp.off()
    expect(HOME[1].encode() in flash[FS:FS_END], "the network is still saved")
    # The file is complete only now, and holds nothing from while the router was
    # off. So it cannot tell when the lamp's network opened, only that it was
    # there when the router came back: the fifty seconds are test_station's.
    seen = beacons(air)
    for back in (60, 160):
        first = next(t for t in seen if t >= back)
        expect(first < back + 1, f"router back at {back} s: the lamp's own network was up already ({first:.2f} s)")
    heard = [t for t, _ in frames(air + ".air") if 75 < t < 89]
    expect(heard and not [t for t in seen if 75 < t < 89], "and it is gone while the lamp is connected")
    longest = max(b - a for a, b in zip(seen, seen[1:]) if b < 90 or a >= 160)
    print(f"  the longest pause between its beacons until the lamp was connected: {longest * 1000:.0f} ms")


def frames(path):
    """(the lamp's time in seconds, bytes) of a capture."""
    with open(path, "rb") as f:
        data = f.read()
    at = 24
    while at + 16 <= len(data):
        s, us, size = struct.unpack_from("<3I", data, at)
        yield s + us / 1e6, data[at + 16:at + 16 + size]
        at += 16 + size


def beacons(path):
    """When the lamp's access point was on the air."""
    return [t for t, p in frames(path + ".air") if p[0] == 0x80 and p[10] == 0x5E]


def alone(args):
    """No router at all: the owner gets to the panel through the lamp's own network, and is left in peace."""
    used = lamp_after_update(args)
    air = os.path.join(args.work, "alone")
    lamp = Lamp(args, used, phone="ownerpass", router=HOME, router_off="0-75", packets=air)
    lamp.until(AP_OPEN, seconds=3000)
    load = f"/settings?action=load&auth={key(args.panel)}"
    end = time.time() + 1500
    while max(t for t, _ in frames(air + ".air")) < 100 and time.time() < end:
        expect_quietly(len(lamp.http(load)[2]) > 1000, "the panel answers")
        time.sleep(1)
    expect(CONNECTED not in lamp.uart(), "the router is back, but the panel is open: the phone stays on")
    lamp.until(CONNECTED, seconds=3000)
    expect(lamp.uart().count("reset:") == 1, "the panel is closed: the lamp is on the home network")
    lamp.off()


def name(args):
    """The router goes off with the lamp in the mDNS group; then the station is switched off."""
    # Four quick power-ons on record: this one opens the access point beside the station.
    flash = bytearray(lamp_after_update(args))
    flash[0x3FB000:0x3FC000] = struct.pack("<5I", 0x50574C31, *[0x4F4E4F4E] * 4).ljust(4096, b"\xff")
    capture = os.path.join(args.work, "name")
    lamp = Lamp(args, bytes(flash), phone="ownerpass", router=HOME, router_off="25-9999", packets=capture)
    lamp.until(HELP)
    # Typed in again: an open setup page keeps the lamp from joining by itself.
    expect(lamp.http("/setup/join", {"ssid": HOME[0], "pass": HOME[1]})[0] == 202, "the network is typed in again")
    joined = lamp.until(CONNECTED, seconds=1500)
    expect(wait_outcome(lamp)["outcome"] == "joined", "joined, and the phone still has the page")
    lamp.until("WiFi: отключено", seconds=3000, after=joined)
    expect(True, "the router is gone, and the lamp's address with it")
    expect(lamp.set("wifi_ssid", "")[0] == 200, "the home network is erased in the panel")
    before = len(lamp.uart())
    lamp.press("ui_wifi_reconnect", args.panel)
    lamp.until("сеть не задана", seconds=600, after=before)
    # The access point starts over and the emulated phone does not notice, so
    # the beacons have to tell that the lamp is there. lwIP reports for its
    # groups every ten seconds at the most.
    since = max(t for t, _ in frames(capture + ".air"))
    end = time.time() + 1500
    while max(t for t, _ in frames(capture + ".air")) < since + 20 and time.time() < end:
        time.sleep(2)
    lamp.off()
    out = lamp.uart()
    count = sum(1 for t in beacons(capture) if t > since + 10)
    expect(out.count("reset:") == 1 and "Exception" not in out and count > 50,
           f"the lamp runs on without the station: {count} beacons in ten seconds, no restart")
    expect(any(p[23:24] == b"\x02" and b"\xe0\x00\x00\xfb" in p[34:] for _, p in frames(capture + ".ip")),
           "and it had been in the group")


WIPE = 0x3FBFFC  # hal/PowerLog.h, Wipe


def wipe(args):
    """"Erase everything" in the panel, with the plug pulled at every stage of it."""
    used = bytearray(lamp_after_update(args))
    # Installed effects: any data in the second megabyte will do.
    modules = bytes(i * 7 & 0xFF for i in range(0x8000))
    used[0x200000:0x208000] = modules
    ap = "ownerpass"
    secrets = [HOME[1].encode(), args.panel.encode(), ap.encode()]
    expect(all(s in used[FS:] for s in secrets), "the owner's passwords are in the flash")

    lamp = Lamp(args, bytes(used), phone=ap)
    lamp.http("/")
    lamp.press("ui_erase", args.panel)
    time.sleep(5)
    expect(struct.unpack_from("<I", lamp.off(), WIPE)[0] == 0xFFFFFFFF, "the button alone does nothing: it asks")
    lamp = Lamp(args, bytes(used), phone=ap)
    lamp.http("/")
    lamp.set("ui_erase_sure", "0")
    time.sleep(5)
    expect(struct.unpack_from("<I", lamp.off(), WIPE)[0] == 0xFFFFFFFF, "nor does the answer \"no\"")

    lamp = Lamp(args, bytes(used), phone=ap)
    lamp.http("/")
    before = len(lamp.uart())
    query = urllib.parse.urlencode({"action": "set", "id": key("ui_erase_sure"), "value": "1", "auth": key(args.panel)})
    lamp.http("/settings?" + query, answer=False)
    lamp.until("reset:", seconds=600, after=before)
    asked = lamp.off()
    expect(asked[WIPE:WIPE + 4] == b"WIPE" and asked[FS:FS_END] != b"\xff" * (FS_END - FS), "asked for, not erased yet")

    # To its end, to learn how many changes of the flash it takes.
    lamp = Lamp(args, asked)
    lamp.until("wipe: done", seconds=900)
    with open(lamp.ops) as f:
        steps = [int(l.split()[2], 16) for l in f if len(l.split()) == 4]
    lamp.off()
    last = steps.index(0x3FB000) + 1
    expect(steps[last - 1:].count(0x3FB000) >= 1 and all(at >= FS for at in steps[:last]),
           f"{last} sectors erased, the request the last of them, none below the filesystem")

    for step, torn in ((1, True), (2, False), (4, True), (last // 2, True), (last, False), (last, True)):
        lamp = Lamp(args, asked, cut=(step, torn))
        lamp.proc.wait(900)
        flash = lamp.off()
        gone = flash[WIPE:WIPE + 4] != b"WIPE" or flash[0x3FB000:0x3FB004] != b"1LWP"
        expect(gone == (step == last and torn), f"power cut {'during' if torn else 'before'} step {step}: "
               + ("a new lamp already" if gone else "the request stands"))
        lamp = Lamp(args, flash)
        lamp.until(ALIVE, seconds=900)
        time.sleep(1)
        flash = lamp.off()
        expect(("wipe: done" in lamp.uart()) != gone and len(made_passwords(flash)) == 1 and
               not any(s in flash[FS:] for s in secrets + [HOME[0].encode()]), "  and the next start ends it: nothing is left")
    made = made_passwords(flash)
    expect(len(made) == 1, f"a new lamp with a password of its own: {made}")
    # The firmware included: what a builder has compiled in from secrets.ini is
    # not a setting, and stays. Compared with the flash at the request: the new
    # firmware's first start has written its function table for modules by then.
    expect(asked[0x200000:0x208000] == modules and flash[:FS] == asked[:FS],
           "below the filesystem not a byte has changed, the installed effects included")
    lamp = Lamp(args, flash, phone=made.pop())
    status, headers, _ = lamp.http("/")
    expect(status == 302 and headers["Location"].endswith("/setup"), "and the page of the first start")
    lamp.off()


SCENARIOS = {f.__name__: f for f in (first_start, update, gesture, router, alone, name, wipe)}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("scenario", nargs="*", help=", ".join(SCENARIOS))
    p.add_argument("--emulator", required=True)
    p.add_argument("--rom", required=True)
    p.add_argument("--new", required=True)
    p.add_argument("--old")
    p.add_argument("--work", default="out/first-start", help="a directory for flash images and logs")
    p.add_argument("--port", type=int, default=18081)
    p.add_argument("--panel", default="own-panel-1", help="the owner's panel password")
    p.add_argument("--evening", type=float, default=60, help="seconds in which the emulator passes eight of the lamp's")
    p.add_argument("--random", action="store_true", help="the emulator's random generator differs between runs")
    args = p.parse_args()
    args.work = os.path.abspath(args.work)
    os.makedirs(args.work, exist_ok=True)
    args.new_image = open(args.new, "rb").read()
    args.old_image = open(args.old, "rb").read() if args.old else None
    for chosen in args.scenario or list(SCENARIOS):
        print(f"== {chosen}: {SCENARIOS[chosen].__doc__.splitlines()[0]}", flush=True)
        SCENARIOS[chosen](args)
    print("all passed")


if __name__ == "__main__":
    main()
