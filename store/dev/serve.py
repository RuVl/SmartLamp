#!/usr/bin/env python3
"""The storefront and a make-believe lamp around it, to see every state by eye.

  python3 store/dev/serve.py            # then open http://localhost:8270/

Two addresses, as in life: the lamp's page on --port, the storefront on the next
one. The storefront is taken from store/site; what the site build adds
(catalog.json, preview.wasm) from out/store when it is there, and otherwise the
sample catalogue and a made-up picture from this directory. --fake always takes
the stand-ins, which is what the tests want.

The first part of the storefront's path chooses what happens to its catalogue:
/shop/ is a healthy one; /broken/, /newer/, /empty/, /offline/, /slow/ and
/nopreview/ are the troubles.
"""
import argparse
import json
import threading
import time
from functools import partial
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import unquote, urlsplit

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SITE = HERE.parent / 'site'
TYPES = {'.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json',
         '.wasm': 'application/wasm', '.svg': 'image/svg+xml', '.woff2': 'font/woff2'}
FAKES = {'catalog.json': 'catalog.sample.json', 'preview.js': 'fake-preview.js', 'lamp3d.js': 'fake-lamp3d.js'}


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def __init__(self, shop, fake, *args):
        self.shop, self.fake = shop, fake
        super().__init__(*args)

    def answer(self, code, body, kind='text/plain; charset=utf-8'):
        self.send_response(code)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)

    def file(self, path):
        if path is None or not path.is_file():
            return self.answer(404, b'no such file')
        self.answer(200, path.read_bytes(), TYPES.get(path.suffix, 'application/octet-stream'))

    def find(self, name):
        if name.startswith('frames/'):
            return ROOT / 'out/store-frames' / Path(name).name
        site, built = SITE / name, ROOT / 'out/store' / name
        # Real pictures need the wasm; without it the module would only fail.
        fake = self.fake or not (built.parent / 'preview.wasm').is_file()
        if name in FAKES and (self.fake or (not built.is_file() if name == 'catalog.json' else fake or not site.is_file())):
            return HERE / FAKES[name]
        for path in (site, built):
            if path.is_file() and (SITE in path.resolve().parents or ROOT / 'out/store' in path.resolve().parents):
                return path
        return None

    def do_GET(self):
        path = unquote(urlsplit(self.path).path).lstrip('/')
        if not self.shop:
            return self.file(HERE / 'lamp.html' if path == '' else SITE / 'catalog.js' if path == 'catalog.js'
                             else self.find('catalog.json') if path == 'catalog.json' else None)
        mood, slash, name = path.partition('/')
        if not slash:
            return self.answer(404, b'open /shop/')
        name = name or 'index.html'
        if name == 'catalog.json':
            if mood == 'offline':
                return self.answer(503, b'')
            if mood == 'broken':
                return self.answer(200, b'{"schema":1,"effects":[{"id":', TYPES['.json'])
            if mood in ('newer', 'empty'):
                return self.answer(200, json.dumps({'schema': 2 if mood == 'newer' else 1, 'effects': []}).encode(), TYPES['.json'])
            if mood == 'slow':
                time.sleep(4)
        if mood == 'nopreview' and name == 'preview.js':
            return self.answer(404, b'')
        self.file(self.find(name))

    def log_message(self, *args):
        pass


def start(port=8270, fake=False):
    """Both servers in the background; port 0 takes free ones. -> (lamp's port, shop's port)"""
    lamp = ThreadingHTTPServer(('127.0.0.1', port), partial(Handler, False, fake))
    shop = ThreadingHTTPServer(('127.0.0.1', port and port + 1), partial(Handler, True, fake))
    for server in (lamp, shop):
        server.daemon_threads = True
        threading.Thread(target=server.serve_forever, daemon=True).start()
    return lamp.server_port, shop.server_port


if __name__ == '__main__':
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.add_argument('--port', type=int, default=8270)
    args.add_argument('--fake', action='store_true')
    a = args.parse_args()
    lamp_port, shop_port = start(a.port, a.fake)
    print(f'лампа   http://localhost:{lamp_port}/\nвитрина http://localhost:{shop_port}/shop/')
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        pass
