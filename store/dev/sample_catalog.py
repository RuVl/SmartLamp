#!/usr/bin/env python3
"""A sample catalog.json out of src/effects, for working on the storefront alone.

  python3 store/dev/sample_catalog.py            # writes store/dev/catalog.sample.json

The real one is made by tools/store.py from built and signed modules. This one
takes names, categories and parameters from the preview renderer (pio run -e
preview), the `// store:` comments from the sources, and makes the sizes up.
"""
import hashlib
import json
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FORMER = ('Лавовая лампа', 'Костёр', 'Свеча', 'Угли', 'Дождь на стекле', 'Небо за окном', 'Северное сияние',
          'Кот на окне', 'Летняя ночь', 'Листопад', 'Ночной поезд', 'Плющ')
# Until the effects carry their own `// store:` lines.
ABOUT = {
    'Лавовая лампа': 'Тёплый воск поднимается со дна, делится на капли и медленно тонет обратно.',
    'Костёр': 'Живое пламя на углях; иногда вверх улетает искра.',
    'Свеча': 'Огонёк на фитиле тянется вверх, а от сквозняка клонится и дрожит.',
    'Угли': 'Печь в конце вечера: пламени уже нет, угли дышат жаром каждый в своём ритме.',
    'Дождь на стекле': 'Ночное окно, за ним огни города. Капли копятся и срываются вниз.',
    'Небо за окном': 'Небо идёт за настоящим временем: рассвет, облака, закат, луна в своей фазе.',
    'Северное сияние': 'Зелёные занавеси колышутся над еловым лесом и изредка вспыхивают розовым.',
    'Кот на окне': 'Кот сидит на подоконнике, провожает взглядом снежинки и понемногу засыпает.',
    'Летняя ночь': 'Луг в сумерках: ветер идёт по высокой траве, над ней светлячки.',
    'Листопад': 'Большие листья качаются в воздухе и ложатся в светящийся ворох.',
    'Ночной поезд': 'За стеклом поля и редкие станции, а свет фонарей проходит по стене купе.',
    'Плющ': 'Лоза растёт, пока никто не смотрит: листья, цветы, осень, и всё сначала.',
}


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
            out[name[1]] = dict(re.findall(r'^// store(?:-(\w+))?: *(.+)$', source, re.M))
    return out


def main():
    listed = subprocess.run([ROOT / '.pio/build/preview/program', '--list'], capture_output=True, text=True, check=True)
    lines = store_lines()
    effects = []
    for e in map(json.loads, listed.stdout.splitlines()):
        if e['tag'] == 'Система':
            continue
        name, own = e['name'], lines.get(e['name'], {})
        builtin = name not in FORMER
        entry = {'id': fnv1a(name), 'name': name, 'category': e['tag'], 'author': own.get('author', 'SmartLamp'),
                 'description': own.get('', ABOUT.get(name, '')), 'version': int(own.get('version', 1)),
                 'builtin': builtin, 'params': e['params'], 'builds': []}
        if not builtin:
            size = 2600 + entry['id'] % 5200
            entry['builds'].append({
                'target': 1, 'format': 2, 'abi': 1, 'matrix': [16, 16, 1], 'exports': 77, 'arena': e['size'],
                'size': size, 'flash': -(-size // 4096) * 4096, 'file': f"modules/{entry['id']:08x}-{entry['version']}.slm",
                'sha256': hashlib.sha256(name.encode()).hexdigest()})
        effects.append(entry)
    out = Path(__file__).with_name('catalog.sample.json')
    head = {'schema': 1, 'firmware': None, 'withdrawn': []}
    body = ',\n'.join(json.dumps(e, ensure_ascii=False) for e in effects)
    out.write_text(json.dumps(head, ensure_ascii=False)[:-1] + f', "effects": [\n{body}\n]}}\n')
    print(f'{out}: {len(effects)} effects')


if __name__ == '__main__':
    main()
