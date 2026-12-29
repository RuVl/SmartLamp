#!/usr/bin/env python3
"""The crash guard and the check of a new firmware on an emulated ESP8266.

The real firmware, the real bootloader and the chip's own ROM code; only the
silicon is simulated. Two builds: d1_mini_crash has effects that take the lamp
down (tools/crash), d1_mini is what people get.

    python3 tools/guard_emu.py --emulator bekensim --rom bootrom.bin [scenario ...]

  crashes   a built-in effect dies in every way there is: the lamp must come up
            with the plain one, and the choice must stay saved
  restarts  ESP.restart() again and again is not a crash
  upload    /ota refuses a cut, a damaged and a foreign image and takes a good one
  modules   no silent downgrade; two copies of one module, as a power cut leaves
            them, become one

bekensim and bootrom.bin: see tools/rollback_emu.py. `modules` needs --module, a
file made by tools/module.py. Builds without secrets.ini, or give --password and
--ap-pass. No lamp, no network.
"""
import argparse
import http.client
import os
import signal
import struct
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import store_check as sc  # noqa: E402  the module API's client

ROOT = Path(__file__).resolve().parent.parent
SECTOR = 4096
FLASH = 0x400000
MODULES_END = 0xFF000
STAMP = 0x1010
PROBE = b"PROBE!!!"
MODES = {"render()": 1, "the constructor": 2, "begin()": 3, "abort()": 4, "a deep stack": 5,
         "a failed new": 6, "an endless loop": 7}
RESTART = 8

STARTED = "state: power="  # printed at the end of setup()
CULPRIT = "effect=Виновник"
PLAIN = "effect=Белый свет"
DUMP = ">>>stack>>>"  # one for every crash the core saw


def table():
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7 if c & 0x80000000 else c << 1) & 0xFFFFFFFF
        yield c


TABLE = list(table())


def stamped(image):
    """With the length and CRC elf2bin.py writes into an image."""
    image = bytearray(image)
    struct.pack_into("<2I", image, STAMP, 0, 0)
    c = 0xFFFFFFFF
    for b in image:
        c = ((c << 8) & 0xFFFFFFFF) ^ TABLE[(c >> 24) ^ b]
    struct.pack_into("<2I", image, STAMP, len(image), c)
    return bytes(image)


def flashed(image, flash=b"\xff" * FLASH):
    size = (len(image) + SECTOR - 1) // SECTOR * SECTOR
    return image.ljust(size, b"\xff") + flash[size:]


def expect(ok, what):
    print(f"  {'ok  ' if ok else 'FAIL'} {what}", flush=True)
    if not ok:
        raise SystemExit(1)


class Machine:
    """One time in the socket: RTC memory is empty at the start."""

    def __init__(self, args, flash, wifi=False):
        self.saved, self.log = args.work / "after.bin", args.work / "uart.txt"
        (args.work / "flash.bin").write_bytes(flash)
        self.saved.unlink(missing_ok=True)
        cmd = [args.emulator, str(args.work / "flash.bin"), "--chip", "ESP8266", "--with-boot", "--only-uart",
               "--rom", args.rom, "--flash-save", str(self.saved)]
        if wifi:
            cmd += ["--wifi-peer", "sta", "--wifi-pass", args.ap_pass, "--net-forward", f"{args.port}:80"]
        self.out = open(self.log, "wb")
        # Changed images keep the old one-byte checksum, which only the emulator reads.
        self.proc = subprocess.Popen(cmd, stdout=self.out, stderr=subprocess.STDOUT,
                                     env={**os.environ, "EMU_ANY_IMAGE": "1"})

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.off()

    def uart(self):
        return self.log.read_bytes().decode(errors="replace")

    def starts(self):
        """The effect of every start that got through setup()."""
        return [line[line.index("effect="):].strip() for line in self.uart().splitlines()
                if STARTED in line and "effect=" in line]

    def until(self, ready, what, seconds=300):
        end = time.time() + seconds
        while not ready():
            if self.proc.poll() is not None or time.time() > end:
                print(self.uart()[-2500:])
                expect(False, f"waited for {what}")
            time.sleep(0.1)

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
        return self.saved.read_bytes() if self.saved.exists() else b""


# --- without a network ---

def probe(args, mode):
    image = bytearray((args.crash_build / "firmware.bin").read_bytes())
    assert image.count(PROBE) == 1
    struct.pack_into("<I", image, image.index(PROBE) + len(PROBE), mode)
    return flashed(stamped(image))


def crashes(args):
    for what, mode in MODES.items():
        if args.only and mode not in args.only:
            continue
        print(what, flush=True)
        with Machine(args, probe(args, mode)) as m:
            m.until(lambda: PLAIN in m.starts(), "the plain effect", args.patience)
            seen = m.uart()
            reasons = [line[7:47] for line in seen.splitlines() if line.startswith("reset: ")]
            time.sleep(args.quiet)
            expect(m.starts()[-1] == PLAIN and m.uart().count("reset: ") == len(reasons), "it stays up")
            flash = m.off()
        # Power on, the chooser's restart, then one start after every crash.
        expect(len(reasons) == 4, f"after {len(reasons) - 2} crashes, {seen.count(DUMP)} dumps; "
                                  f"the chip says: {' | '.join(reasons[2:])}")
        # RTC memory is gone now: this start knows nothing of the last ones.
        with Machine(args, flash) as m:
            m.until(lambda: PLAIN in m.starts(), "the plain effect after the next power-on", args.patience)
            count = m.uart().count("reset: ")
        expect(count == 3, f"the choice was still saved: the next power-on tried it {count - 1} times more")


def restarts(args):
    with Machine(args, probe(args, RESTART)) as m:
        m.until(lambda: m.starts().count(CULPRIT) >= 6, "six restarts", args.patience)
        expect(PLAIN not in m.starts() and "crashes" not in m.uart(), "six restarts in a row, none taken for a crash")


# --- over the access point ---

def network(args, m):
    """Waits for the access point, 20 s of the lamp's time, and the panel."""
    lamp = sc.Lamp(f"127.0.0.1:{args.port}", args.password)

    def there():
        try:
            lamp.state()
            return True
        except (OSError, http.client.HTTPException, sc.Failed):
            time.sleep(1)
            return False
    m.until(there, "the panel", 900)
    return lamp


def ota(args, image):
    edge = "----guard"
    body = (f'--{edge}\r\nContent-Disposition: form-data; name="ota"; filename="firmware.bin"\r\n'
            f"Content-Type: application/octet-stream\r\n\r\n").encode() + image + f"\r\n--{edge}--\r\n".encode()
    c = http.client.HTTPConnection("127.0.0.1", args.port, timeout=900)
    c.request("POST", f"/ota?auth={sc.slm.su_hash(args.password)}", body,
              {"Content-Type": f"multipart/form-data; boundary={edge}"})
    try:
        r = c.getresponse()
        return r.status, r.read().decode()
    except http.client.RemoteDisconnected:
        # The emulator's forwarding may drop what it still holds when the lamp
        # restarts, two seconds after its answer (--pcap-ip shows it leave).
        return 0, "lost on the way"
    finally:
        c.close()


def upload(args):
    good = (args.build / "firmware.bin").read_bytes()
    damaged = bytearray(good)
    damaged[len(good) // 2] ^= 1
    foreign = stamped(good.replace(b"SmartLamp v2", b"OtherThing 2"))
    # Another build that works: one letter of its log differs.
    text = "Лампа ".encode()
    assert good.count(text) >= 1
    other = stamped(good.replace(text, "лампа ".encode()))
    with Machine(args, flashed(good), wifi=True) as m:
        network(args, m)
        for what, image, why in [("cut short", good[:len(good) * 2 // 3], "не целиком"),
                                 ("one bit damaged", bytes(damaged), "не целиком"),
                                 ("another device's", foreign, "другого устройства"),
                                 ("an archive", b"\x1f\x8b\x08\x00" + good[4:20000], "не файл прошивки")]:
            code, answer = ota(args, image)
            expect(code == 400 and why in answer, f"{what}: {code} «{answer}»")
            m.until(lambda: "Прошивка не поставлена: " + answer in m.uart(), "the line in the journal", 60)
            expect(m.uart().count("reset: ") == 1, "no restart")
        code, answer = ota(args, other)
        expect(code in (200, 0), f"a good one: {code} {answer}")
        m.until(lambda: "cp:" in m.uart() and len(m.starts()) == 2, "the new firmware", 900)
        expect(m.off()[:len(other)] == other, "the new firmware is in place")


def modules_in(flash, magic, name):
    """{address: version} of the copies of one module in a flash image."""
    out = {}
    for at in range(0, MODULES_END, SECTOR):
        w = struct.unpack_from("<16I", flash, at)
        if w[0] == magic and w[10] == 0x40200000 + at and w[6] == sc.fid(name):
            out[at] = w[7]
    return out


def developer(lamp, on):
    code, _ = lamp.call("POST", "/module/dev", b"", on=int(on))
    expect(code in (200, 202), f"developer mode {'on' if on else 'off'}: {code}")
    lamp.until(lambda s: s["dev"] == on, "developer mode", 60)


def modules(args):
    base = sc.Base(args.module)
    magic = base.words[0]
    with Machine(args, flashed((args.build / "firmware.bin").read_bytes()), wifi=True) as m:
        lamp = network(args, m)
        developer(lamp, True)
        lamp.send(base.make(sc.A, version=2), more=True)
        lamp.until(lambda s: s["list"], "the module", 60)
        developer(lamp, False)
        try:
            lamp.send(base.make(sc.A, version=1))
            answer = "taken"
        except sc.Refused as e:
            answer = str(e)
        expect(answer == sc.OLDER, f"an older version: «{answer}»")
        developer(lamp, True)
        time.sleep(5)  # the setting reaches flash
        one = m.off()
    with Machine(args, one, wifi=True) as m:
        lamp = network(args, m)
        lamp.send(base.make(sc.A, version=3), more=True)
        lamp.until(lambda s: s["list"] and s["list"][0]["version"] == 3, "the newer one", 60)
        two = m.off()
    was, now = modules_in(one, magic, sc.A), modules_in(two, magic, sc.A)
    expect(list(was.values()) == [2] and list(now.values()) == [3] and was.keys() != now.keys(),
           f"an update moves the module: {was} -> {now}")
    # As if the power went after the new copy's magic, before the old one's removal.
    cut = bytearray(two)
    old = next(iter(was))
    cut[old:old + SECTOR] = one[old:old + SECTOR]
    expect(len(modules_in(cut, magic, sc.A)) == 2, "two copies after the cut")
    with Machine(args, bytes(cut)) as m:
        m.until(lambda: m.starts(), "the start")
        time.sleep(1)
        after = m.off()
    expect(modules_in(after, magic, sc.A) == now, f"the newer one stays: {modules_in(after, magic, sc.A)}")


SCENARIOS = {f.__name__: f for f in (crashes, restarts, upload, modules)}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("scenario", nargs="*", help=", ".join(SCENARIOS))
    p.add_argument("--emulator", required=True)
    p.add_argument("--rom", required=True)
    p.add_argument("--build", type=Path, default=ROOT / ".pio/build/d1_mini")
    p.add_argument("--crash-build", type=Path, default=ROOT / ".pio/build/d1_mini_crash")
    p.add_argument("--module", type=Path, default=ROOT / "out/modules/Aurora.slm")
    p.add_argument("--work", type=Path, default=ROOT / "out/guard", help="a directory for flash images and logs")
    p.add_argument("--only", type=int, nargs="*", help="of `crashes`: " + ", ".join(f"{v} {k}" for k, v in MODES.items()))
    p.add_argument("--quiet", type=float, default=20, help="seconds the plain effect has to last")
    p.add_argument("--patience", type=float, default=600)
    p.add_argument("--port", type=int, default=18090)
    p.add_argument("--password", default="smartlamp", help="of the panel, as built")
    p.add_argument("--ap-pass", default="smartlamp", help="of the access point, as built")
    args = p.parse_args()
    args.work = args.work.resolve()
    args.work.mkdir(parents=True, exist_ok=True)
    for name in args.scenario or SCENARIOS:
        print(f"== {name}", flush=True)
        SCENARIOS[name](args)


if __name__ == "__main__":
    main()
