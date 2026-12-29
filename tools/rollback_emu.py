#!/usr/bin/env python3
"""Runs the return to the previous firmware (docs/rollback.md) on an emulated ESP8266.

The real firmware image, the real bootloader, the chip's own ROM code; only the
silicon is simulated. New firmwares that crash are made from the good one: an
illegal instruction or an endless loop goes to the start of a function, and the
image gets its own id, as any other build has.

    python3 tools/rollback_emu.py --emulator bekensim --rom bootrom.bin [scenario ...]

bekensim: https://github.com/openshwprojects/BekenEmulator at 8b46268 with
tools/bekensim.patch (I2S registers, illegal instructions, a log of flash writes, a power cut at the
n-th of them). bootrom.bin: the ESP8266 mask ROM, jcmvbkbc/esp-elf-rom.
Neither is part of this repository. `--eboot FILE` puts another bootloader into
the images. Needs the build of env d1_mini; no network, no lamp.
"""
import argparse
import json
import os
import signal
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SECTOR = 4096
FLASH = 0x400000
IMAGE = 0xFF000          # what is saved; the numbers are those of src/rollback/Journal.h
COPY = 0x100000
JOURNAL = 0x3FA000
ID = 0x1010
ILL = bytes.fromhex("000000")
HANG = bytes.fromhex("06ffff")  # j .


# --- images ---

def crc_table():
    out = []
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7 if c & 0x80000000 else c << 1) & 0xFFFFFFFF
        out.append(c)
    return out


TABLE = crc_table()


def stamp(image):
    """The length and CRC elf2bin.py writes into an image."""
    image = bytearray(image)
    struct.pack_into("<2I", image, ID, 0, 0)
    c = 0xFFFFFFFF
    for b in image:
        c = ((c << 8) & 0xFFFFFFFF) ^ TABLE[(c >> 24) ^ b]
    struct.pack_into("<2I", image, ID, len(image), c)
    return bytes(image)


def ident(flash):
    length, crc = struct.unpack_from("<2I", flash, ID)
    return length ^ crc


def with_first(flash, image):
    """The first megabyte with `image` laid over it, whole sectors, as eboot does."""
    size = (len(image) + SECTOR - 1) // SECTOR * SECTOR
    return image.ljust(size, b"\xff") + flash[size:]


def on_trial(good, bad, failures=0):
    """The flash after an update from `good` to `bad`, before the first start.

    Written from docs/rollback.md rather than by the firmware: a second opinion
    on the format of the record.
    """
    flash = bytearray(with_first(b"\xff" * FLASH, good))
    module = bytes(range(256)) * 16
    flash[0xFE000:0xFF000] = module  # stands for an installed effect: must come back too
    first = bytes(flash[:IMAGE])
    flash[COPY:COPY + IMAGE] = first
    head = struct.pack("<6I", 0x42524C53, 1, ident(good), ident(bad), IMAGE, zlib.crc32(first))
    flash[JOURNAL:JOURNAL + 28] = head + struct.pack("<I", zlib.crc32(head))
    flash[JOURNAL + 64:JOURNAL + 64 + 4 * failures] = b"\0" * 4 * failures
    return with_first(bytes(flash), bad), first


class Record:
    def __init__(self, flash):
        w = struct.unpack_from("<176I", flash, JOURNAL)
        n = lambda a, b: sum(x != 0xFFFFFFFF for x in w[a:b])
        self.saved, self.trial = w[2], w[3]
        self.good, self.bad_copy, self.ordered = n(8, 9), n(9, 10), n(10, 13)
        self.started, self.survived = n(16, 48), n(48, 80)
        self.reached, self.late, self.excused = n(80, 112), n(112, 144), n(144, 176)

    def __str__(self):
        return (f"starts {self.started}, survived {self.survived}, reached loop() {self.reached}, "
                f"past 8 s {self.late}, excused {self.excused}, good {self.good}, "
                f"bad copy {self.bad_copy}, ordered {self.ordered}")


# --- the machine ---

class Lamp:
    """One power-on: RTC memory is empty at the start and lost at the end."""

    def __init__(self, args, flash, wifi=False, cut=0, torn=False):
        self.dir = args.work
        self.path = os.path.join(self.dir, "flash.bin")
        self.saved = os.path.join(self.dir, "after.bin")
        self.log = os.path.join(self.dir, "uart.txt")
        self.ops = os.path.join(self.dir, "flash.log")
        open(self.path, "wb").write(flash)
        for f in (self.saved, self.ops):
            if os.path.exists(f):
                os.remove(f)
        cmd = [args.emulator, self.path, "--chip", "ESP8266", "--with-boot", "--only-uart",
               "--rom", args.rom, "--flash-save", self.saved]
        if wifi:
            cmd += ["--wifi-peer", "sta", "--wifi-pass", args.ap_pass, "--net-forward", f"{args.port}:80"]
        env = {**os.environ, "EMU_ANY_IMAGE": "1", "EMU_FLASH_LOG": self.ops, "EMU_CUT_SAVE": self.saved, "EMU_CUT_OP": str(cut)}
        if torn:
            env["EMU_CUT_TORN"] = "1"
        self.out = open(self.log, "wb")
        self.proc = subprocess.Popen(cmd, stdout=self.out, stderr=subprocess.STDOUT, env=env)

    def uart(self):
        return open(self.log, "rb").read().decode(errors="replace")

    def until(self, *texts, seconds=60, after=0):
        """Waits for the texts, in this order. Returns where the last one ended."""
        end = time.time() + seconds
        while True:
            out, at = self.uart(), after
            for t in texts:
                at = out.find(t, at)
                if at < 0:
                    break
                at += len(t)
            if at >= 0:
                return at
            if self.proc.poll() is not None or time.time() > end:
                self.off()
                raise SystemExit(f"no {t!r} on the UART; the end of it:\n{out[-1500:]}")
            time.sleep(0.05)

    def noted(self, slot, seconds=300):
        """Waits for the firmware's word that this start got into loop()."""
        at, end = JOURNAL + 80 * 4 + slot * 4, time.time() + seconds
        while time.time() < end:
            if os.path.exists(self.ops) and any(int(l.split()[2], 16) == at for l in open(self.ops) if len(l.split()) == 4):
                return
            time.sleep(0.05)
        self.off()
        raise SystemExit(f"start {slot + 1} never got into loop():\n{self.uart()[-1500:]}")

    def off(self):
        """Pulls the plug; the flash as it is then."""
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGINT)
            try:
                self.proc.wait(20)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.out.close()
        return open(self.saved, "rb").read() if os.path.exists(self.saved) else b""


def su_hash(password):
    h = 0
    for b in password.encode():
        h = (h * 33 + b) & 0xFFFFFFFF
    return f"{h:x}"


def http(args, path, body=None, headers=None, timeout=300):
    url = f"http://127.0.0.1:{args.port}{path}?auth={su_hash(args.password)}"
    with urllib.request.urlopen(urllib.request.Request(url, data=body, headers=headers or {}), timeout=timeout) as r:
        return r.read()


# --- scenarios ---

ALIVE = "state: power="  # printed at the end of setup()
RETURNED = "вернулась прежняя"
HELP = "показываю сеть и пароль лампы"  # after five short power-ons (src/net/Setup.cpp)
ORDER = "\nrollback\r"  # the guard
COPIED = "0\r\nld"      # the bootloader, after "cp:" and possibly "B"


def expect(ok, what):
    print(f"  {'ok  ' if ok else 'FAIL'} {what}")
    if not ok:
        raise SystemExit(1)


def crash(args, good, symbols, name, code):
    bad = bytearray(good)
    at = symbols[name] - 0x40200000
    bad[at:at + 3] = code
    return stamp(bad)


def constructor(symbols):
    """An object of ours with a constructor: which one does not matter."""
    return next(n for n in sorted(symbols) if n.startswith("_GLOBAL__sub_I__ZN3hal"))


def images(args, good, symbols):
    """Trial images for a real lamp (docs/rollback.md); needs no emulator."""
    for name, image in {
        "works": working(good),
        "crash-constructor": crash(args, good, symbols, constructor(symbols), ILL),
        "crash-setup": crash(args, good, symbols, "setup", ILL),
        "crash-loop": crash(args, good, symbols, "loop", ILL),
        "hang-setup": crash(args, good, symbols, "setup", HANG),
    }.items():
        path = os.path.join(args.work, name + ".bin")
        open(path, "wb").write(image)
        print(f"  {path}")


def crashes(args, good, symbols):
    """Good firmware -> update that never works -> the good one is back, once."""
    ctor = constructor(symbols)
    for what, name, code in [
        ("illegal instruction in the SDK's user_init()", "user_init", ILL),
        ("illegal instruction in a global constructor", ctor, ILL),
        ("illegal instruction in setup()", "setup", ILL),
        ("illegal instruction in loop()", "loop", ILL),
        ("endless loop in a global constructor", ctor, HANG),
        ("endless loop in setup()", "setup", HANG),
        ("endless loop in loop()", "loop", HANG),
    ]:
        print(what)
        flash, first = on_trial(good, crash(args, good, symbols, name, code))
        t = time.time()
        lamp = Lamp(args, flash)
        lamp.until(ORDER, COPIED, ALIVE, RETURNED, seconds=1200)  # five watchdogs, in a hang
        out, after = lamp.uart(), lamp.off()
        r = Record(after)
        expect(after[:IMAGE] == first, "the first megabyte is the previous one, module included")
        expect(r.started == 5 and r.ordered == 1 and not r.good, f"{r}; {time.time() - t:.0f} s")
        expect(out.count(ORDER) == 1, "ordered once")


def update(args, good, symbols):
    """The whole way: the panel's /ota, saving, the bootloader, a crash, the return."""
    bad = crash(args, good, symbols, "loop", ILL)
    lamp = Lamp(args, with_first(b"\xff" * FLASH, good), wifi=True)
    lamp.until(ALIVE)
    print("waiting for the lamp's access point (20 s of its time) and the panel")
    end = time.time() + 400
    while True:
        try:
            state = http(args, "/module", timeout=30)
            break
        except (OSError, urllib.error.URLError):
            if time.time() > end:
                raise
            time.sleep(1)
    print("  /module:", state.decode()[:160])
    before = len(lamp.uart())
    edge = "----rollback"
    body = (f'--{edge}\r\nContent-Disposition: form-data; name="f"; filename="f.bin"\r\n'
            f"Content-Type: application/octet-stream\r\n\r\n").encode() + bad + f"\r\n--{edge}--\r\n".encode()
    t = time.time()
    http(args, "/ota", body, {"Content-Type": f"multipart/form-data; boundary={edge}"}, timeout=900)
    print(f"  uploaded in {time.time() - t:.0f} s")
    lamp.until("set aside: 1", COPIED, ORDER, COPIED, ALIVE, RETURNED, seconds=600, after=before)
    out, after = lamp.uart(), lamp.off()
    print("  " + next(l for l in out.splitlines() if "set aside" in l))
    r = Record(after)
    expect(after[:len(good)] == good, "the good firmware is back")
    expect(r.saved == ident(good) and r.trial == ident(bad), "the record names both builds")
    expect(r.started == 5 and r.ordered == 1, str(r))


def working(good):
    """Another build that works: one letter of its log differs."""
    text = b"led: pin "  # main.cpp
    assert good.count(text) == 1
    return stamp(good.replace(text, b"LED: pin "))


def trial(args, good, symbols):
    """A new firmware that works is kept after five minutes, and then never counted again."""
    new = working(good)
    flash, _ = on_trial(good, new)
    lamp = Lamp(args, flash)
    lamp.until("on trial, start 1", ALIVE)
    lamp.until("the new firmware stays", seconds=7000)  # five minutes of its time, slower than ours
    after = lamp.off()
    r = Record(after)
    expect(r.good == 1 and r.survived == 1 and r.started == 1, str(r))
    expect(after[:len(new)] == new, "the new firmware is in place")
    for _ in range(7):
        lamp = Lamp(args, after)
        lamp.until(ALIVE)
        after = lamp.off()
    expect(Record(after).started == 1, "seven more starts are not counted")


def switching(args, good, symbols):
    """The plug pulled after a second, five times: the password, not the return. And a damaged copy."""
    new = working(good)
    flash, first = on_trial(good, new)
    for n in range(5):
        lamp = Lamp(args, flash)
        lamp.noted(n)
        if n == 4:
            lamp.until(HELP)
        flash = lamp.off()
        r = Record(flash)
        expect(r.started == n + 1 and r.excused == n and not r.late, str(r))
    lamp = Lamp(args, flash)
    lamp.noted(5)
    out, after = lamp.uart(), lamp.off()
    r = Record(after)
    expect(ORDER not in out and after[:len(new)] == new and r.excused == 5, f"the new firmware stays: {r}")

    # On for longer than that, and switched off all the same: of no use to anybody.
    flash, first = on_trial(good, new, failures=5)
    lamp = Lamp(args, flash)
    lamp.until(ORDER, COPIED, ALIVE, seconds=120)
    expect(lamp.off()[:IMAGE] == first, "five failures and a power-on bring the previous firmware back")

    broken = bytearray(on_trial(good, new, failures=5)[0])
    broken[COPY + 0x5000] ^= 1
    lamp = Lamp(args, bytes(broken))
    lamp.until(ALIVE, seconds=120)
    out, after = lamp.uart(), lamp.off()
    expect("cp:" not in out and Record(after).bad_copy == 1, "a damaged copy is not used, the lamp runs what it has")


def cuts(args, good, symbols):
    """Power lost at chosen flash operations while the bootloader copies, there and back."""
    bad = crash(args, good, symbols, "setup", ILL)
    flash, first = on_trial(good, bad, failures=5)
    lamp = Lamp(args, flash)
    lamp.until(ORDER, COPIED, seconds=120)
    lamp.off()
    ops = [l.split() for l in open(lamp.ops)]
    copying = [int(n) for n, _, at, _ in ops if int(at, 16) < IMAGE]
    # A bootloader with a journal of its own keeps it among the SDK's sectors.
    journal = [int(n) for n, _, at, _ in ops if int(at, 16) >= 0x3FC000 and int(n) < copying[-1]]
    print(f"  the return is {len(copying)} flash operations and {len(journal)} in the bootloader's journal")
    # A mixture that does not start is a dead lamp; a whole image that was only
    # slow to start is this machine's fault and must not be counted as one.
    result = {"previous": 0, "previous, not seen starting": 0, "new": 0, "mixture": 0}
    mixed_at_cut = 0
    some = lambda all: all[::max(1, len(all) // args.cuts)] + all[-2:]
    points = [1] + some(copying) + (journal[:12] + some(journal) if journal else [])
    for n in points:
        for torn in (False, True):
            lamp = Lamp(args, flash, cut=n, torn=torn)
            lamp.proc.wait(120)
            left = lamp.off()
            lamp = Lamp(args, left)
            whole = left[:IMAGE] == first or left[:len(bad)] == bad
            mixed_at_cut += not whole
            end = time.time() + (max(args.patience, 90) if whole else args.patience)
            while time.time() < end and ALIVE not in lamp.uart() and lamp.proc.poll() is None:
                time.sleep(0.05)
            alive, after = ALIVE in lamp.uart(), lamp.off()
            if after[:IMAGE] == first:
                result["previous" if alive else "previous, not seen starting"] += 1
            elif after[:len(bad)] == bad:
                result["new"] += 1
            else:
                result["mixture"] += 1
    print(f"  {2 * len(points)} power cuts, {mixed_at_cut} of them left a mixture; what runs after the next power-on: {json.dumps(result)}")
    return result


SCENARIOS = {f.__name__: f for f in (images, crashes, switching, cuts, trial, update)}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("scenario", nargs="*", help=", ".join(SCENARIOS))
    p.add_argument("--emulator")
    p.add_argument("--rom")
    p.add_argument("--build", default=os.path.join(ROOT, ".pio", "build", "d1_mini"))
    p.add_argument("--symbols", help="nm's output for firmware.elf, if nm is not at hand")
    p.add_argument("--eboot", help="4096 bytes to put into the first sector")
    p.add_argument("--work", default="out/rollback", help="a directory for flash images and logs")
    p.add_argument("--port", type=int, default=18080)
    p.add_argument("--password", default="smartlamp", help="of the panel, as built")
    p.add_argument("--ap-pass", default="smartlamp", help="of the access point, as built")
    p.add_argument("--cuts", type=int, default=40, help="how many places to cut the power at")
    p.add_argument("--patience", type=float, default=8, help="seconds a cut lamp gets to come up")
    args = p.parse_args()
    args.work = os.path.abspath(args.work)
    os.makedirs(args.work, exist_ok=True)

    good = open(os.path.join(args.build, "firmware.bin"), "rb").read()
    if stamp(good) != good:
        sys.exit("the image's own checksum does not match: not an image of this core?")
    if args.symbols:
        listing = open(args.symbols).read()
    else:
        nm = os.path.expanduser("~/.platformio/packages/toolchain-xtensa/bin/xtensa-lx106-elf-nm")
        listing = subprocess.check_output([nm, os.path.join(args.build, "firmware.elf")], text=True)
    symbols = {l.split()[2]: int(l.split()[0], 16) for l in listing.splitlines() if len(l.split()) == 3}
    if args.eboot:
        boot = open(args.eboot, "rb").read().ljust(SECTOR, b"\xff")
        good = stamp(boot[:SECTOR] + good[SECTOR:])

    names = args.scenario or list(SCENARIOS)
    if names != ["images"] and not (args.emulator and args.rom):
        p.error("--emulator and --rom are needed for everything but images")
    for name in names:
        print(f"== {name}: {SCENARIOS[name].__doc__.splitlines()[0]}")
        SCENARIOS[name](args, good, symbols)


if __name__ == "__main__":
    main()
