#!/usr/bin/env python3
"""A sample catalog.json out of src/effects, for working on the storefront alone.

  python3 store/dev/sample_catalog.py            # writes store/dev/catalog.sample.json

The real one is made by tools/store.py from built and signed modules. This one
takes names, categories and parameters from out/store/preview.wasm (python3
tools/wasm.py build), the `// store:` comments from the sources, what the
firmware leaves to the store from platformio.ini, and makes the sizes up.
"""
import hashlib
import json
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
# preview.js reads the module by fetch(); node has no server to ask.
LIST = """
import {readFileSync} from 'node:fs';
globalThis.fetch = async (url) => ({ok: true, arrayBuffer: async () => readFileSync(url)});
const {loadPreview} = await import(process.argv[1]);
console.log(JSON.stringify((await loadPreview(process.argv[2])).effects()));
"""


def fnv1a(text):
    h = 0x811C9DC5
    for b in text.encode():
        h = (h ^ b) * 0x01000193 & 0xFFFFFFFF
    return h


def store_lines():
    """name -> {'': description, 'version': n, 'author': name} from the sources"""
    out = {}
    for path in (ROOT / 'src/effects').glob('*.cpp'):
        source = path.read_text()
        name = re.search(r'REGISTER_EFFECT\(\w+,\s*"([^"]+)"', source)
        if name:
            out[name[1]] = dict(re.findall(r'^// store(?:-(\w+))?: *(.+)$', source, re.M), stem=path.stem)
    return out


def main():
    listed = subprocess.run(['node', '--input-type=module', '-e', LIST, ROOT / 'store/site/preview.js',
                             ROOT / 'out/store/preview.wasm'], capture_output=True, text=True, check=True)
    left_out = set(re.findall(r'^\s*-<effects/(\w+)\.cpp>', (ROOT / 'platformio.ini').read_text(), re.M))
    lines = store_lines()
    # An effect without a `// store:` line keeps the words it had here.
    out = Path(__file__).with_name('catalog.sample.json')
    before = {e['name']: e['description'] for e in json.loads(out.read_text())['effects']} if out.exists() else {}
    effects = []
    for e in json.loads(listed.stdout):
        if e['category'] == 'Система':
            continue
        name, own = e['name'], lines.get(e['name'], {})
        builtin = own.get('stem') not in left_out
        entry = {'id': fnv1a(name), 'name': name, 'category': e['category'], 'author': own.get('author', 'SmartLamp'),
                 'description': own.get('') or before.get(name, ''), 'version': int(own.get('version', 1)),
                 'builtin': builtin, 'params': e['params'], 'builds': []}
        if not builtin:
            size = 2600 + entry['id'] % 5200
            entry['builds'].append({
                'target': 1, 'format': 2, 'abi': 1, 'matrix': [16, 16, 1], 'exports': 77, 'arena': 768,
                'size': size, 'flash': -(-size // 4096) * 4096, 'file': f"modules/{entry['id']:08x}-{entry['version']}.slm",
                'sha256': hashlib.sha256(name.encode()).hexdigest()})
        effects.append(entry)
    head = {'schema': 1, 'firmware': None, 'withdrawn': []}
    body = ',\n'.join(json.dumps(e, ensure_ascii=False) for e in effects)
    out.write_text(json.dumps(head, ensure_ascii=False)[:-1] + f', "effects": [\n{body}\n]}}\n')
    print(f'{out}: {len(effects)} effects')


if __name__ == '__main__':
    main()
