#!/usr/bin/env python3
"""Real frames for the stand-in preview: out/store-frames/<id>.bin, 12 s each.

  pio run -e preview && python3 store/dev/record.py
"""
import json
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FPS, SECONDS, ROW = 20, 12, 48


def main():
    out = ROOT / 'out/store-frames'
    out.mkdir(parents=True, exist_ok=True)
    raw = out / 'raw.rgb'
    for e in json.loads((ROOT / 'store/dev/catalog.sample.json').read_text())['effects']:
        subprocess.run([ROOT / '.pio/build/preview/program', '--effect', e['name'], '--fps', str(FPS), '--seconds', str(SECONDS),
                        '--warmup', '30', '--time', '2026-12-29 21:40', '--out', raw], check=True, stdout=subprocess.DEVNULL)
        data = raw.read_bytes()
        # The renderer writes the top row first, the storefront wants the bottom one.
        flipped = b''.join(data[f + y * ROW:f + y * ROW + ROW] for f in range(0, len(data), 16 * ROW) for y in reversed(range(16)))
        (out / f"{e['id']}.bin").write_bytes(flipped)
    raw.unlink()
    (out / 'raw.rgb.json').unlink(missing_ok=True)


if __name__ == '__main__':
    main()
