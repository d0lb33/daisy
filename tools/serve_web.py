#!/usr/bin/env python3
"""Serve a page made by build_web.py on this computer:  serve_web.py OUT/site [--port 8080] [--data GAME_FOLDER]

A browser lets a page run threads only when its server sends two headers, which plain file servers do not. With --data
the page also offers to copy the game's files from that folder, so nothing has to be picked. Only this computer can connect."""
import argparse, functools, http.server, json, os, sys


class Page(http.server.SimpleHTTPRequestHandler):
    data = None
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, '.wasm': 'application/wasm', '.js': 'text/javascript', '.mjs': 'text/javascript'}

    def end_headers(self):
        for k, v in (('Cross-Origin-Opener-Policy', 'same-origin'), ('Cross-Origin-Embedder-Policy', 'require-corp'), ('Cache-Control', 'no-cache')): self.send_header(k, v)
        super().end_headers()

    def translate_path(self, path):
        p = super().translate_path(path); rel = os.path.relpath(p, self.directory)
        return os.path.join(self.data, rel[5:]) if self.data and rel.startswith('data' + os.sep) else p

    def do_GET(self):
        if self.path == '/data.json' and self.data:
            rows = [{'path': os.path.relpath(os.path.join(d, f), self.data), 'size': os.path.getsize(os.path.join(d, f))} for d, _, fs in os.walk(self.data) for f in fs if not f.startswith('.')]
            body = json.dumps(rows).encode(); self.send_response(200); self.send_header('Content-Type', 'application/json'); self.send_header('Content-Length', str(len(body))); self.end_headers(); self.wfile.write(body); return
        super().do_GET()

    def log_message(self, fmt, *a):
        if len(a) > 1 and str(a[1]).startswith(('4', '5')): super().log_message(fmt, *a)


p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument('site'); p.add_argument('--port', type=int, default=8080); p.add_argument('--data', help="the game's folder")
a = p.parse_args()
if not os.path.exists(os.path.join(a.site, 'game.js')): sys.exit(f'{a.site} has no game.js: build it with tools/build_web.py')
Page.data = os.path.abspath(a.data) if a.data else None
print(f'http://localhost:{a.port}/', flush=True)
http.server.ThreadingHTTPServer(('127.0.0.1', a.port), functools.partial(Page, directory=os.path.abspath(a.site))).serve_forever()
