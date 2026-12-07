#!/usr/bin/env python3
"""Send the panel one WebSocket frame cut into two TCP segments, at every cut position.

    python3 ws_split.py <lamp-ip> [--pass PASSWORD]

Each frame is a Settings "set" of an id no widget uses, so the lamp's state does not
change; Settings still echoes every "set", and that echo is the check. A cut inside the
frame header (bytes 1..5) rebooted the lamp on esphome/ESPAsyncWebServer 3.4.0, a cut
inside the payload lost the change silently. See docs/memory.md, 2026-12-07.

No third-party packages: the point is to control TCP segmentation, which a WebSocket
library would hide."""
import base64, os, socket, struct, sys, time

HEADER = 2 + 4  # WebSocket base header + mask, payload under 126 bytes
DUMMY_ID = 0x12345678


def su(s: str) -> int:
    """su::hash from StringUtils, as Settings hashes actions and passwords."""
    h = 0
    for c in s.encode("utf-8"):
        h = (h + (h << 5) + c) & 0xFFFFFFFF
    return h


def connect(ip: str) -> socket.socket:
    s = socket.create_connection((ip, 80), timeout=3)
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)  # one send() = one segment
    key = base64.b64encode(os.urandom(16)).decode()
    s.sendall((f"GET / HTTP/1.1\r\nHost: {ip}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
    if b" 101 " not in s.recv(1024).split(b"\r\n")[0]:
        raise RuntimeError("no WebSocket upgrade")
    return s


def frame(payload: bytes) -> bytes:
    mask = os.urandom(4)
    return bytes([0x82, 0x80 | len(payload)]) + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload))


def main():
    args = sys.argv[1:]
    ip = args.pop(0)
    auth = su(args[1]) if args[:1] == ["--pass"] else 0
    payload = struct.pack("<HIII", 1, auth, su("set"), DUMMY_ID) + b"55"
    data = frame(payload)
    failed = 0
    for cut in range(1, len(data)):
        where = "header" if cut < HEADER else "payload"
        try:
            s = connect(ip)
            s.sendall(data[:cut]); time.sleep(0.15); s.sendall(data[cut:])
            s.settimeout(1.5)
            ok = len(s.recv(4096)) > 0
            s.close()
        except OSError:
            ok = False
        print(f"cut {cut:2} ({where}): {'echo' if ok else 'NO ECHO'}", flush=True)
        if not ok:
            failed += 1
            time.sleep(8)  # a reboot takes the lamp off the network for a few seconds
    print("all cuts answered" if not failed else f"{failed} cut(s) unanswered")
    sys.exit(1 if failed else 0)


main()
