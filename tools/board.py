#!/usr/bin/env python3
"""Tries the firmware on a bare Wemos D1 mini over USB: the real chip, no matrix, no network.

    python3 tools/board.py --mac 84:f3:eb:d8:ec:0a [scenario ...]

The board is ERASED. Its MAC address is compared before every write, so a lamp
that happens to be on the same port is not touched. What the emulator
(tools/rollback_emu.py, tools/first_start_emu.py) can only model is real here:
the flash chip's times, the watchdog, the radio's random numbers, the heap.

There is nobody to pull the plug. A power cut is played as a reset into the
chip's loader followed by noise in the RTC memory, which is what a power cut
leaves there. The flash chip keeps its power all along and finishes the
operation it is at: a sector half erased by a dying supply is not tried.

Needs the builds of d1_mini and d1_mini_board. `--eboot FILE` is another
bootloader (its first 4096 bytes are taken) to compare with the stock one.
"""
import argparse
import contextlib
import fcntl
import glob
import hashlib
import io
import json
import os
import random
import re
import select
import struct
import subprocess
import sys
import termios
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.environ.get("ESPTOOL_DIR", os.path.expanduser("~/.platformio/packages/tool-esptoolpy")))
import rollback_emu as images  # noqa: E402  the record and the crashing images are the same
from esptool.targets.esp8266 import ESP8266ROM  # noqa: E402
from esptool.util import FatalError  # noqa: E402

FLASH, SECTOR, IMAGE = images.FLASH, images.SECTOR, images.IMAGE
COPY, JOURNAL, STAGE = images.COPY, images.JOURNAL, 0x200000
FS, FS_END, POWER_LOG = 0x300000, 0x3FA000, 0x3FB000
RTC = 0x60001200         # the user's 128 words
POWER_SLOT, POWER_KEPT = 52, 0x4B455054  # src/rollback/Journal.h
MAIL_SLOT, MAIL = 100, 0x44524F42        # tools/board/BoardProbe.cpp
INSTALL, WIPE, SETTINGS, NOWHERE, REOPEN, REOPEN_RAW, RESTART = range(1, 8)
ALIVE = images.ALIVE


def crc_msb(words):
    data = struct.pack(f"<{len(words)}I", *words)
    c = 0xFFFFFFFF
    for b in data:
        c = ((c << 8) & 0xFFFFFFFF) ^ images.TABLE[(c >> 24) ^ b]
    return c


def copy_command(source, size):
    """What Update.end() leaves for the bootloader (eboot_command.h)."""
    w = [0xEB001000, 1, source, 0, size] + [0] * 26
    return w + [crc_msb(w)]


class Board:
    def __init__(self, port, mac):
        self.mac = mac.lower()
        self.rom = ESP8266ROM(port, 115200)
        self.port = self.rom._port
        self.stub = None
        self.raw, self.text, self.t0 = b"", "", 0.0

    # --- the chip's loader ---

    def loader(self, hold=0.12):
        """Resets into the ROM's loader: the firmware stops here and now."""
        self._lines(dtr=False, rts=True)
        time.sleep(hold)
        self._lines(dtr=True, rts=False)
        time.sleep(0.06)
        self._lines(dtr=False, rts=False)
        self.port.baudrate = 115200
        self.stub = None
        with contextlib.redirect_stdout(io.StringIO()):
            self.rom.connect("no_reset", attempts=5, detecting=True)
        found = ":".join(f"{b:02x}" for b in self.rom.read_mac())
        if found != self.mac:
            raise SystemExit(f"this is {found}, not {self.mac}: nothing written")

    def _lines(self, dtr, rts):
        """Both at once: RTS alone holds the chip in reset, DTR alone pulls GPIO0."""
        bits = struct.unpack("I", fcntl.ioctl(self.port.fileno(), termios.TIOCMGET, b"\0" * 4))[0]
        bits &= ~(termios.TIOCM_DTR | termios.TIOCM_RTS)
        bits |= termios.TIOCM_DTR * dtr | termios.TIOCM_RTS * rts
        fcntl.ioctl(self.port.fileno(), termios.TIOCMSET, struct.pack("I", bits))

    def flash(self):
        if self.stub is None:
            self.loader()
            with contextlib.redirect_stdout(io.StringIO()):
                self.stub = self.rom.run_stub()
                self.stub.change_baud(460800)
                self.stub.flash_set_parameters(FLASH)
        return self.stub

    def write(self, at, data):
        f = self.flash()
        data = data.ljust((len(data) + 3) // 4 * 4, b"\xff")
        packed = zlib.compress(data, 9)
        with contextlib.redirect_stdout(io.StringIO()):
            f.flash_defl_begin(len(data), len(packed), at)
        for n in range(0, len(packed), f.FLASH_WRITE_SIZE):
            f.flash_defl_block(packed[n:n + f.FLASH_WRITE_SIZE], n // f.FLASH_WRITE_SIZE, timeout=30)
        if self.md5(at, len(data)) != hashlib.md5(data).hexdigest():
            raise SystemExit(f"{at:#x}: written wrong")
        time.sleep(0.5)  # a USB controller died in the middle of these transfers once

    def md5(self, at, size):
        return self.flash().flash_md5sum(at, size)

    def read(self, at, size):
        return self.flash().read_flash(at, size)

    def erase(self, at=0, size=FLASH):
        if size == FLASH:
            self.flash().erase_flash()
            self.power_lost()  # or a command left for the bootloader is carried out on the empty flash
        else:
            self.flash().erase_region(at, size)

    def record(self):
        return images.Record(b"\xff" * JOURNAL + self.read(JOURNAL, 176 * 4))

    # --- RTC memory ---

    def rtc(self, slot, words):
        for i, w in enumerate(words):
            (self.stub or self.rom).write_reg(RTC + 4 * (slot + i), w)

    def rtc_read(self, slot):
        return (self.stub or self.rom).read_reg(RTC + 4 * slot)

    def power_lost(self):
        """What the RTC memory holds after the plug: noise."""
        self.stub or self.loader()
        self.rtc(0, [random.getrandbits(32) for _ in range(128)])

    def order(self, what, a=0, b=0):
        self.stub or self.loader()
        self.rtc(MAIL_SLOT, [MAIL, what, a, b])

    # --- running ---

    def run(self):
        """Lets the firmware start; the UART is recorded from here."""
        self._lines(dtr=False, rts=True)
        time.sleep(0.12)
        self.port.baudrate = 74880
        self.port.reset_input_buffer()
        self.stub = None
        self.raw, self.text = b"", ""
        self._lines(dtr=False, rts=False)
        self.t0 = time.monotonic()

    def listen(self, seconds):
        # Not through pyserial: its timeout is a setting of the port, and the
        # adapter spoils the byte under way when it is set.
        end = time.monotonic() + seconds
        while True:
            left = max(0, end - time.monotonic())
            if select.select([self.port.fd], [], [], left)[0]:
                got = os.read(self.port.fd, 4096)
                if not got:
                    raise OSError("the cable is out")
                self.raw += got
                self.text = self.raw.decode("utf-8", errors="replace")
            if time.monotonic() >= end:
                return

    def boot_speed(self, on):
        """After a restart by software the chip's ROM and the bootloader talk at
        115200: the clock is still the firmware's, and they reckon with the crystal's.
        """
        self.port.baudrate = 115200 if on else 74880

    def until(self, *texts, seconds=30, after=0):
        """Waits for the texts in this order; the time since the start, None if they do not come."""
        end, at = time.monotonic() + seconds, after
        for t in texts:
            while (i := self.text.find(t, at)) < 0:
                if time.monotonic() > end:
                    return None
                self.listen(0.002)
            at = i + len(t)
        self.at = at
        return time.monotonic() - self.t0

    def need(self, *texts, **how):
        t = self.until(*texts, **how)
        if t is None:
            raise SystemExit(f"FAIL: no {texts!r} on the UART; the end of it:\n{self.text[-2500:]}")
        return t


# --- images ---

LETTERS = b"adfhkmptwxy2347"  # src/net/FirstRun.h


class Builds:
    def __init__(self, args):
        self.good = open(os.path.join(args.build, "d1_mini", "firmware.bin"), "rb").read()
        self.dir = args.build
        nm = os.path.expanduser("~/.platformio/packages/toolchain-xtensa/bin/xtensa-lx106-elf-nm")
        elf = os.path.join(args.build, "d1_mini", "firmware.elf")
        lines = subprocess.check_output([nm, elf], text=True).splitlines()
        self.symbols = {l.split()[2]: int(l.split()[0], 16) for l in lines if len(l.split()) == 3}
        self.module = open(args.module, "rb").read() if args.module else None

    @property
    def probe(self):
        return open(os.path.join(self.dir, "d1_mini_board", "firmware.bin"), "rb").read()

    def crash(self, name, code):
        name = images.constructor(self.symbols) if name == "constructor" else name
        return images.crash(None, self.good, self.symbols, name, code)


def with_boot(eboot, image):
    return images.stamp(eboot[:SECTOR].ljust(SECTOR, b"\xff") + image[SECTOR:])


def placed(module, top=0xFF000):
    """A module file as the lamp lays it into flash (src/modules/Store.cpp): (offset, bytes, effect id)."""
    size = struct.unpack_from("<I", module, 12)[0]
    at = top - (size + SECTOR - 1) // SECTOR * SECTOR
    out = bytearray()
    for n in range(0, size, 1024):
        part = min(1024, size - n)
        chunk = module[n // 1024 * 1056:][:part + 32]
        words = list(struct.unpack(f"<{part // 4}I", chunk[:part]))
        for i in range(len(words)):
            if chunk[part + i // 8] >> (i % 8) & 1:
                words[i] += 0x40200000 + at
        out += struct.pack(f"<{len(words)}I", *words)
    struct.pack_into("<2I", out, 40, 0x40200000 + at, zlib.crc32(out[64:]))
    return at, bytes(out), struct.unpack_from("<I", out, 24)[0]


def passwords(b):
    """The lamp's own password, as the settings file keeps it."""
    pattern = rb"(?<![%s])[%s]{12}(?![%s])" % ((LETTERS,) * 3)
    return {m.decode() for m in re.findall(pattern, b.read(FS, 0x10000)) if len(set(m)) > 2}


def say(what, **facts):
    print(json.dumps({"what": what, **facts}, ensure_ascii=False), flush=True)


def expect(ok, what):
    print(f"  {'ok  ' if ok else 'FAIL'} {what}", flush=True)
    if not ok:
        FAILED.append(what)


FAILED = []
STATE = re.compile(r"state: power=(\d) brightness=(\d+) effect=([^\r\n]*)")


def state(text):
    found = STATE.findall(text)
    return found[-1] if found else None


# --- scenarios ---

def settled(b, builds):
    """The probe build with settings and a module of its own, as a lamp in use."""
    b.erase()
    b.write(0, builds.probe)
    at, data, effect = placed(builds.module)
    b.write(at, data)
    b.run()
    b.need("board: up=", seconds=40)
    b.loader()
    b.order(SETTINGS, 37, effect)
    b.run()
    b.need("board: restart", ALIVE, seconds=40)
    b.listen(1)
    was = state(b.text)
    expect(was is not None and was[1] == "37", f"brightness and the module's effect are saved: {was}")
    return was


def install(b, image):
    """As after an upload: the image staged, the bootloader told, the running firmware set aside."""
    at = 0x300000 - (len(image) + SECTOR - 1) // SECTOR * SECTOR
    b.write(at, image)
    b.order(INSTALL, at, len(image))
    b.run()
    b.need("set aside: 1", "board: restart", "\n", seconds=90)
    b.boot_speed(True)
    t = b.need("cp:", seconds=10, after=b.at)
    copied = int(re.search(r"set aside: 1, (\d+) ms", b.text)[1])
    done = b.need("0\r\nld", seconds=60, after=b.at)
    b.boot_speed(False)
    say("installed", aside_ms=copied, bootloader_s=round(done - t, 2))


def rollback(b, builds):
    """Updates that do not work: the previous firmware, the module and the settings are back."""
    was = settled(b, builds)
    for what, name, code in [("crash in setup()", "setup", images.ILL),
                             ("crash in a constructor, before setup()", "constructor", images.ILL),
                             ("crash in the SDK's user_init()", "user_init", images.ILL),
                             ("crash in loop()", "loop", images.ILL),
                             ("hang in setup()", "setup", images.HANG),
                             ("hang in a constructor", "constructor", images.HANG),
                             ("hang in loop()", "loop", images.HANG)]:
        print(what, flush=True)
        before = b.md5(0, IMAGE)
        bad = builds.crash(name, code)
        install(b, bad)
        start = time.monotonic() - b.t0
        t = b.until(images.RETURNED, seconds=400, after=b.at)
        out = b.text
        if t is None:
            expect(False, "it did not come back by itself")
            print(out[-3000:])
            b.loader()
            print("  ", b.record())
            settled(b, builds)
            continue
        b.listen(1)
        now = state(b.text)
        after = b.md5(0, IMAGE)
        r = b.record()
        say(what, back_after_s=round(t - start, 1), record=str(r))
        expect(after == before, "the first megabyte is the one from before, module included")
        expect(now == was, f"settings: {now}")
        expect(r.started == 5 and r.ordered == 1 and not r.good, "five starts, ordered once")
        with open(os.path.join(b.work, f"rollback-{name}-{'hang' if code == images.HANG else 'crash'}.txt"), "w") as f:
            f.write(out)


def returns(b, builds):
    """The return, again and again: does it always come, and does anything else restart on the way?"""
    was = settled(b, builds)
    before = b.md5(0, IMAGE)
    # Whoever ends the start decides at what speed the chip then talks: a crash
    # and the SDK's own watchdog restart by software, the chip's watchdog resets it.
    kinds = [("crash in setup()", "setup", images.ILL, True), ("crash in a constructor", "constructor", images.ILL, True),
             ("hang in setup()", "setup", images.HANG, True), ("hang in a constructor", "constructor", images.HANG, False)]
    for n in range(b.args.rounds):
        kind, name, code, software = kinds[n % len(kinds)]
        install(b, builds.crash(name, code))
        began = time.monotonic() - b.t0
        b.boot_speed(software)
        ordered = b.until("rollback\r", seconds=120, after=b.at)
        copied = b.until("0\r\nld", seconds=30, after=b.at) if ordered else None
        b.boot_speed(False)
        after = b.at
        up = b.until(images.RETURNED, seconds=60, after=after)
        b.listen(1)
        tail = b.text[after:]
        extra = tail.count("rst cause:")
        r, now = b.record(), b.md5(0, IMAGE)
        say("return", round=n + 1, kind=kind, five_starts_s=ordered and round(ordered - began, 1),
            copy_s=copied and round(copied - ordered, 1), start_s=up and copied and round(up - copied, 1),
            resets_after_the_copy=extra, record=str(r))
        expect(up is not None and now == before and r.started == 5 and r.ordered == 1, f"round {n + 1}: back by itself")
        expect(copied is not None and extra == 0, f"round {n + 1}: seen from the order to the start, no reset after the copy")
        if up is None:
            raise SystemExit(tail[-1500:])
        expect(state(b.text) == was, f"settings: {state(b.text)}")


def accepted(b, builds):
    """An update that works stays after five minutes, and is not counted again."""
    was = settled(b, builds)
    install(b, builds.good)
    b.need("on trial, start 1", ALIVE, seconds=30)
    t = b.until("the new firmware stays", seconds=330)
    b.listen(0.5)
    expect(t is not None, f"accepted {t and round(t)} s after the last reset by hand")
    expect(state(b.text) == was, f"settings: {state(b.text)}")
    for _ in range(3):
        b.loader()
        b.power_lost()
        b.run()
        b.need(ALIVE, seconds=30)
    r = b.record()
    expect(r.good == 1 and r.started == 1 and b.md5(0, len(builds.good)) == hashlib.md5(builds.good).hexdigest(), str(r))


def switching(b, builds):
    """Five short power-ons on trial are no failures; five resets with the power on are."""
    settled(b, builds)
    install(b, builds.good)
    # The first start stays on past 8 s: that closes the row of power-ons the preparation left.
    helped = []
    for n in range(6):
        if n:
            b.loader()
            b.power_lost()
            b.run()
        b.need(f"on trial, start {n + 1}", ALIVE, seconds=30, after=b.at if not n else 0)
        b.listen(3 if n else 9)
        if images.HELP in b.text:
            helped.append(n)
    expect(helped == [5], f"the fifth short one asks for the password, no other: {helped}")
    b.loader()
    b.power_lost()
    b.run()
    b.need("on trial, start 7", ALIVE, seconds=30)
    b.listen(2)
    expect("\nrollback\r" not in b.text, "the start after them is still the new firmware")
    r = b.record()
    expect(r.excused == 5 and r.ordered == 0, str(r))
    for n in range(5):
        b.run()
        if b.until("\nrollback\r", seconds=4) is not None:
            break
        b.until(ALIVE, seconds=20)
    b.need("0\r\nld", ALIVE, images.RETURNED, seconds=60)
    r = b.record()
    expect(r.ordered == 1 and r.started - r.excused == 5, f"resets with the power on count as crashes: {r}")


def cuts(b, builds):
    """The power goes while the bootloader copies: which boards come up by themselves."""
    a, z = builds.good, builds.probe
    differ = sum(a[i:i + SECTOR] != z[i:i + SECTOR] for i in range(SECTOR, len(a), SECTOR))
    say("images", sectors=len(a) // SECTOR + 1, differ=differ)
    boots = {"stock": a[:SECTOR]}
    if b.args.eboot:
        boots["9354"] = open(b.args.eboot, "rb").read(SECTOR)
    fractions = [0.002, 0.005, 0.01, 0.02, 0.03] + [(i + 0.5) / (b.args.cuts - 8) for i in range(b.args.cuts - 8)] + [0.985, 0.995, 1.002]
    moments = None
    for name, boot in boots.items():
        pair = [(COPY, with_boot(boot, a)), (STAGE, with_boot(boot, z))]
        b.erase()
        for at, image in pair:
            b.write(at, image)
        b.write(0, pair[0][1])
        md5 = [hashlib.md5(i).hexdigest() for _, i in pair]
        running = 0

        def copy(n, until_done):
            b.flash()
            b.rtc(0, copy_command(pair[n][0], len(pair[n][1])))
            b.run()
            t = b.need("cp:", seconds=10)
            return (b.need("0\r\nld", seconds=60, after=b.at) - t) if until_done else t

        times = [copy(1, True), copy(0, True)]
        say("uncut copy", bootloader=name, seconds=[round(t, 2) for t in times])
        if moments is None:
            moments = [f * max(times) for f in fractions]
        for keep in (False, True):
            for t in moments if not keep else moments[4::6]:
                new = 1 - running
                began = copy(new, False)
                while time.monotonic() - b.t0 < began + t:
                    pass
                b.loader(hold=0.3)
                b.listen(0)
                done = "0\r\nld" in b.text
                if not keep:
                    b.power_lost()
                b.run()
                up = b.until(ALIVE, seconds=35)
                tail = b.text
                now = b.md5(0, len(pair[new][1]))
                left = "new" if now == md5[new] else "old" if now == md5[running] else "mixture"
                say("cut", bootloader=name, rtc="kept" if keep else "lost", at_s=round(t, 3), copied_already=done,
                    up_s=up and round(up, 1), flash=left, resumed="Jcp:" in tail.replace("\r", "").replace("\n", ""),
                    uart="" if up else tail[-160:])
                if up and left != "mixture":
                    running = new if left == "new" else running
                    continue
                # Over USB, as the owner would have to: any whole image will do.
                b.write(0, pair[new][1])
                running = new


# --- with a hand on the cable ---

GONE = (OSError, termios.error)  # what a port says once its cable is out; pyserial's errors are OSErrors


def plugged_in(b, seconds=3600):
    """Waits for the cable, opens the port at once; the board has been running for a second by then."""
    with contextlib.suppress(*GONE):
        b.port.close()
    end = time.monotonic() + seconds
    while True:
        if time.monotonic() > end:
            raise SystemExit("nobody plugged the board in")
        for path in sorted(glob.glob("/dev/ttyUSB*")):
            with contextlib.suppress(FatalError, *GONE):
                fresh = Board(path, b.mac)
                fresh.args, fresh.work = b.args, b.work
                b.__dict__.update(fresh.__dict__)
                b.boot_speed(False)
                b.t0 = time.monotonic()
                return
        time.sleep(0.05)


def pulled(b, seconds):
    """Waits for the cable to be pulled; None if nobody does."""
    end = time.monotonic() + seconds
    with contextlib.suppress(*GONE):
        while time.monotonic() < end:
            b.listen(0.5)
            if not os.path.exists(b.port.name):
                return time.monotonic()
        return None
    return time.monotonic()


def still_there(b):
    """After an error of the port: the cable has to be out, anything else is a fault to look into."""
    end = time.monotonic() + 2
    while os.path.exists(b.port.name):
        if time.monotonic() > end:
            raise SystemExit("the port fails with the cable in: stopped")
        time.sleep(0.02)


def by_hand_trial(b, builds):
    """BY HAND: a new firmware on trial, the cable pulled six times, the last five after three seconds: it must stay."""
    while True:
        print("готовлю вторую часть, кабель пока не трогайте, около минуты", flush=True)
        try:
            settled(b, builds)
            install(b, builds.good)
            b.need("on trial, start 1", ALIVE, seconds=30, after=b.at)
            break
        except GONE + (FatalError,):
            still_there(b)
            plugged_in(b)
    print("ГОТОВО: выдёргивайте кабель, 6 раз. В розетке 3 секунды, снаружи 3 секунды", flush=True)
    for n in range(6):  # the first ends a start that has been on for long: that one is a failure
        out = pulled(b, 240)
        if out is None and n == 0:  # in a minute it would have proved itself
            return by_hand_trial(b, builds)
        if out is None:
            raise SystemExit("the cable was left in half way")
        on = out - b.t0
        plugged_in(b)
        say("cable", n=n + 1, was_on_s=round(on, 1) if n else None, off_s=round(b.t0 - out, 1))
    print("ХВАТИТ, кабель оставьте в порту", flush=True)
    b.listen(12)
    r = b.record()
    w = struct.unpack("<176I", b.read(JOURNAL, 176 * 4))
    had = lambda first, slot: w[first + slot] != 0xFFFFFFFF
    starts = [(had(80, i), had(112, i), had(144, i)) for i in range(r.started - 1)]  # reached loop(), past 8 s, excused
    marks = {0x4F4E4F4E: "on", 0x53544159: "stayed", 0x50574C31: "log:"}  # src/hal/PowerLog.h
    log = [marks.get(w, hex(w)) for w in struct.unpack("<32I", b.read(POWER_LOG, 128)) if w != 0xFFFFFFFF]
    expect(b.md5(0, len(builds.good)) == hashlib.md5(builds.good).hexdigest(), f"the new firmware stays: {r}")
    expect(r.ordered == 0 and all(excused == (reached and not late) for reached, late, excused in starts),
           f"the plug is told from a crash: {starts}")
    expect(" ".join(log).count("on on on on on stayed") == 1, f"five short ones in a row are in the log: {log}")


def by_hand_cuts(b, builds):
    """BY HAND: the bootloader copies again and again, the cable is pulled at any moment."""
    other = open(b.args.other, "rb").read()  # a probe build too: it speaks every half second, whenever the port opens
    z = builds.probe
    say("images", differ=sum(other[i:i + SECTOR] != z[i:i + SECTOR] for i in range(SECTOR, len(z), SECTOR)), sectors=len(z) // SECTOR + 1)
    boots = [("stock", z[:SECTOR], 2), ("9354", open(b.args.eboot, "rb").read(SECTOR), 6)]
    for name, boot, wanted in boots:
        pair = [(COPY, with_boot(boot, other)), (STAGE, with_boot(boot, z))]
        md5 = [hashlib.md5(i).hexdigest() for _, i in pair]
        prepared, hits, touched = False, 0, time.monotonic()
        while hits < wanted:
            try:
                if not prepared:
                    b.erase()
                    for at, image in pair:
                        b.write(at, image)
                    b.write(0, pair[0][1])
                    running, prepared, touched = 0, True, time.monotonic()
                    print(f"ГОТОВО ({name}, осталось {wanted - hits}): выдерните кабель, через 3 секунды верните и ждите", flush=True)
                began = None
                new = 1 - running
                b.flash()
                b.rtc(0, copy_command(pair[new][0], len(pair[new][1])))
                b.run()
                b.need("cp:", seconds=10)
                began = time.monotonic()
                b.need("0\r\nld", seconds=60, after=b.at)
                began, running = None, new
                # Nobody at the cable: spare the flash. The first pull will miss
                # the copy then, and brings the pace back.
                b.listen(0.3 if time.monotonic() - touched < 300 else 30)
            except GONE + (FatalError,):
                out = time.monotonic()
                still_there(b)
                plugged_in(b)
                touched = time.monotonic()
                off = b.t0 - out
                if not prepared or began is None:
                    say("cable", bootloader=name, hit="not during the copy", off_s=round(off, 1))
                    if prepared:
                        print(f"ГОТОВО ({name}, осталось {wanted - hits}): мимо копирования, ещё раз", flush=True)
                    continue  # the next round starts from a whole image or prepares anew
                try:
                    up = b.until("board: up=", seconds=25)
                    b.listen(1)
                    text = b.text
                    now = b.md5(0, len(pair[new][1]))
                except GONE + (FatalError,):
                    say("cable", bootloader=name, hit="pulled again before it was judged")
                    prepared = False
                    plugged_in(b)
                    continue
                hits += 1
                left = "new" if now == md5[new] else "old" if now == md5[running] else "mixture"
                say("cable", bootloader=name, n=hits, at_s=round(out - began, 2), off_s=round(off, 1),
                    up_s=up and round(up, 1), flash=left, uart="" if up else text[-200:])
                if up and left != "mixture":
                    running = new if left == "new" else running
                    print(f"ГОТОВО ({name}, осталось {wanted - hits}): ещё раз", flush=True)
                else:
                    prepared = False
                    print("подождите, плата не поднялась сама, восстанавливаю", flush=True)
    print("ВСЁ: кабель больше не нужен", flush=True)


def first_start(b, builds):
    """An empty chip makes itself a password, another one after each erase, and is on the air."""
    seen = []
    for n in range(4):
        b.erase()
        b.write(0, builds.good)
        b.power_lost()
        b.run()
        b.need(ALIVE, seconds=60)
        b.listen(3)
        name = re.search(r"адрес (\S+)", b.text)[1]
        air = []
        if n in (0, 3):
            for _ in range(4):
                b.listen(4)
                out = subprocess.run(["nmcli", "-t", "-f", "SSID,CHAN,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", "yes"],
                                     capture_output=True, text=True).stdout
                air = [l for l in out.splitlines() if l.startswith(name + ":")]  # the neighbours' are nobody's business
                if air:
                    break
            expect(bool(air), f"the laptop hears it: {air}")
        resets = b.text.count("rst cause")
        found = passwords(b)
        expect(len(found) == 1 and not found & set(seen), f"{name}: a password of its own: {found}")
        expect(resets == 1, f"one start, no crash: {resets}")
        seen += found
    b.power_lost()
    b.run()
    b.need(ALIVE, seconds=60)
    b.listen(3)
    expect(passwords(b) == found, "the next start keeps it")


def power_ons(b, builds):
    """Five short power-ons in a row ask for the password; a long one between them starts the count anew."""
    b.erase()
    b.write(0, builds.probe)
    b.run()
    b.need("board: up=", seconds=60)
    b.listen(11)  # stays on: the first word in the log is followed by "stayed"
    for round_ in ("lost", "kept"):
        for n in range(1, 6):
            b.loader()
            if round_ == "lost":
                b.power_lost()
            b.run()
            b.need(ALIVE, seconds=30)
            b.listen(2.5)
            expect((images.HELP in b.text) == (n == 5), f"RTC memory {round_}, short power-on {n}: help {images.HELP in b.text}")
        b.listen(8)
    for n in range(1, 6):
        b.run()
        b.need(ALIVE, seconds=30)
        b.listen(9 if n == 3 else 2.5)
    expect(images.HELP not in b.text, "one longer than 8 s in between: no help")


def wipe(b, builds):
    """"Erase everything", with the plug pulled at several moments: always a new lamp in the end."""
    for at in (None, 0.0, 0.05, 0.2, 0.5, 1.0, 2.0, "restart"):
        settled(b, builds)
        old, first = passwords(b), b.md5(0, IMAGE)
        b.order(WIPE)
        b.run()
        b.need("board: wipe noted 1", seconds=30)
        if at != "restart":
            b.need("wipe: erasing", seconds=30)
        if at is None:
            t = b.need("wipe: done", seconds=60)
        else:
            t = 0
            b.listen(0 if at == "restart" else at)
            done = "wipe: done" in b.text
            b.loader(hold=0.3)
            b.power_lost()
            b.run()
        began = b.text.find("wipe: erasing")
        b.need(ALIVE, seconds=60, after=b.text.rfind("wipe: done") if "wipe: done" in b.text else 0)
        b.listen(3)
        again = b.text.count("wipe: done")
        now, new = state(b.text), passwords(b)
        expect(len(new) == 1 and not new & old and now[1] != "37",
               f"cut {at}: {'finished before the cut, ' if at is not None and at != 'restart' and done else ''}"
               f"wiped at the next start {again if at is not None else '-'}: {now}, another password {new != old}")
        expect(b.md5(0, IMAGE) == first, "firmware and module untouched")


def heap(b, builds):
    """Free heap on a new lamp while its access point and the list of networks come up."""
    b.erase()
    b.write(0, builds.probe)
    b.power_lost()
    b.run()
    b.need("board: up=60", seconds=90)
    rows = [tuple(map(int, m)) for m in re.findall(r"up=(\d+) free=(\d+) blk=(\d+) minfree=(\d+) minblk=(\d+) mode=(\d)", b.text)]
    for r in rows[:14] + rows[14::20]:
        say("heap", **dict(zip(("up", "free", "block", "minfree", "minblock", "mode"), r)))
    say("heap at the lowest", free=rows[-1][3], block=rows[-1][4])


def access_point(b, builds):
    """The access point opened late, after minutes without a router: does the watchdog bite?"""
    for order, what in ((REOPEN_RAW, "the SDK alone"), (REOPEN, "the lamp's code")):
        for late in (60, 150):
            b.erase()
            b.write(0, builds.probe)
            b.run()
            b.need("board: up=", seconds=60)
            b.loader()
            b.order(NOWHERE)
            b.run()
            b.need("board: restart", "board: up=", seconds=40)
            b.loader()
            b.order(order, late * 1000)
            b.run()
            b.need(f"board: done {order}", seconds=late + 30)
            b.listen(60)
            tail = b.text[b.at:]
            resets = re.findall(r"rst cause:(\d)", tail)
            clocks = [int(c) for c in re.findall(r"clock=(\d+)", b.text)]
            falls = [(x, y) for x, y in zip(clocks, clocks[1:]) if y < x]
            reason = re.findall(r"reset: ([^\r\n]*)", tail)
            say(what, opened_at_s=late, clock_fell_us=falls[:3], resets_in_the_next_minute=resets, reason=reason[:1],
                last_up=re.findall(r"up=(\d+)", tail)[-1:])
            expect(order == REOPEN_RAW or not resets, "no restart with the lamp's code" if order == REOPEN else "seen")


def leave(b, builds):
    """The board as it is to be left: the ordinary build, nothing else in the flash."""
    b.erase()
    b.write(0, builds.good)
    b.run()
    b.need(ALIVE, seconds=60)
    b.listen(4)
    name = re.search(r"адрес (\S+)", b.text)[1]
    say("left", network=name, password=sorted(passwords(b)), image=b.md5(0, len(builds.good)))
    b.run()
    b.need(ALIVE, seconds=60)


SCENARIOS = {f.__name__: f for f in (returns, rollback, accepted, switching, cuts, first_start, power_ons, wipe, heap, access_point, leave)}
BY_HAND = {f.__name__: f for f in (by_hand_trial, by_hand_cuts)}  # only by name


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("scenario", nargs="*", help=", ".join(SCENARIOS | BY_HAND))
    p.add_argument("--port", default="/dev/ttyUSB0")
    p.add_argument("--mac", required=True, help="the board's; any other is refused")
    p.add_argument("--build", default=os.path.join(images.ROOT, ".pio", "build"))
    p.add_argument("--module", help="an effect module (tools/module.py build), for the scenarios with settings")
    p.add_argument("--eboot", help="a file that starts with another bootloader, for `cuts`")
    p.add_argument("--other", help="another build of d1_mini_board, for `by_hand_cuts`")
    p.add_argument("--cuts", type=int, default=36, help="moments per bootloader")
    p.add_argument("--rounds", type=int, default=12, help="of `returns`")
    p.add_argument("--work", default="out/board", help="a directory for the logs")
    args = p.parse_args()
    os.makedirs(args.work, exist_ok=True)
    end = time.monotonic() + (3600 if set(args.scenario) & BY_HAND.keys() else 0)
    while not os.path.exists(args.port) and time.monotonic() < end:
        time.sleep(0.5)
    builds, b = Builds(args), Board(args.port, args.mac)
    b.args, b.work = args, args.work
    for name in args.scenario or list(SCENARIOS):
        print(f"== {name}: {(SCENARIOS | BY_HAND)[name].__doc__.splitlines()[0]}", flush=True)
        try:
            (SCENARIOS | BY_HAND)[name](b, builds)
        except SystemExit as e:
            FAILED.append(name)
            print(e, flush=True)
    print(f"{len(FAILED)} failed: {FAILED}" if FAILED else "all as expected")
    sys.exit(bool(FAILED))


if __name__ == "__main__":
    main()
