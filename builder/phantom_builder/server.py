"""The builder's page: a small web server on this computer only (127.0.0.1), and the browser opened on it.

The page (web/index.html) asks for everything through /api/..., each call with the token that is in the page's
address, so that no other web page open in the same browser can drive it. One build at a time, on a thread; the page
asks for its state every second.
"""
import http.server
import json
import os
import secrets
import socketserver
import subprocess
import threading
import time
import webbrowser

from . import VERSION, build, finish, rom, vita_ftp

WEB = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'web')
TYPES = {'.html': 'text/html; charset=utf-8', '.png': 'image/png', '.js': 'text/javascript', '.css': 'text/css'}
MOST_UPLOAD = rom.MOST + 2 ** 20


class State:
    """What the page shows. Changed by the build and send threads, read by the page."""

    def __init__(self, layout):
        self.layout = layout
        self.lock = threading.Lock()
        self.rom = None        # {'ok', 'name' | 'code', 'text', 'details'}
        self.rom_path = None
        self.task = None       # 'build' | 'send'
        self.step = None
        self.done = self.of = self.jobs = 0
        self.started = None
        self.error = None
        self.vpk = os.path.join(layout.out, 'phantom.vpk') if os.path.exists(os.path.join(layout.out, 'phantom.vpk')) else None
        self.sent = None       # (bytes sent, total) while sending
        self.stop = threading.Event()

    def view(self):
        with self.lock:
            return {'version': VERSION, 'rom': self.rom, 'task': self.task, 'step': self.step, 'done': self.done,
                    'of': self.of, 'jobs': self.jobs, 'error': self.error, 'vpk': self.vpk, 'sent': self.sent,
                    'seconds': int(time.time() - self.started) if self.started else 0,
                    'cores': os.cpu_count() or 1, 'memory': round(finish.memory_gb() or 0, 1),
                    'default_jobs': finish.default_jobs(), 'missing': self.layout.missing()}


def run_build(state, jobs):
    def say(step, **more):
        with state.lock:
            state.step = step
            if step == 'compiling':
                state.done, state.of, state.jobs = more['done'], more['of'], more['jobs']
            if step == 'done':
                state.vpk = more['vpk']
    try:
        build.build(state.rom_path, state.layout, jobs, say, state.stop)
    except (finish.Failed, rom.Refused, OSError) as e:
        with state.lock:
            state.error = 'stopped' if str(e) == 'stopped' else str(e)
    finally:
        with state.lock:
            state.task = None


def run_send(state, host, with_rom):
    def say(sent, total, name):
        with state.lock:
            state.sent = [sent, total]
    try:
        files = [(state.vpk, vita_ftp.VPK_TO)]
        if with_rom and state.rom_path:
            nds = os.path.join(state.layout.out, 'rom-to-send.nds')
            with open(nds, 'wb') as f:
                f.write(rom.check(state.rom_path)['data'])
            files.append((nds, vita_ftp.ROM_TO))
        vita_ftp.send(host, files, say)
        with state.lock:
            state.step = 'sent'
    except (OSError, EOFError, rom.Refused) as e:
        with state.lock:
            state.error = 'send: %s' % e
    finally:
        nds = os.path.join(state.layout.out, 'rom-to-send.nds')
        if os.path.exists(nds):
            os.remove(nds)
        with state.lock:
            state.task = None


def open_folder(path):
    if os.name == 'nt':
        subprocess.Popen(['explorer', '/select,', path] if os.path.isfile(path) else ['explorer', path])
    else:
        subprocess.Popen(['xdg-open', os.path.dirname(path) if os.path.isfile(path) else path])


def handler(state, token):
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def reply(self, code, body, kind='application/json'):
            data = body if isinstance(body, bytes) else json.dumps(body).encode()
            self.send_response(code)
            self.send_header('Content-Type', kind)
            self.send_header('Content-Length', str(len(data)))
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            self.wfile.write(data)

        def allowed(self):
            if self.headers.get('X-Token') != token:
                self.reply(403, {'error': 'token'})
                return False
            return True

        def do_GET(self):
            path = self.path.split('?')[0]
            if path in ('/', '/' + token):
                path = '/index.html'
            if path == '/api/state':
                return self.reply(200, state.view()) if self.allowed() else None
            name = os.path.basename(path)
            file = os.path.join(WEB, name)
            if os.path.splitext(name)[1] in TYPES and os.path.isfile(file):
                return self.reply(200, open(file, 'rb').read(), TYPES[os.path.splitext(name)[1]])
            self.reply(404, {'error': 'not found'})

        def do_POST(self):
            if not self.allowed():
                return
            path = self.path.split('?')[0]
            length = int(self.headers.get('Content-Length') or 0)
            if path == '/api/rom':
                return self.take_rom(length)
            body = json.loads(self.rfile.read(length) or b'{}') if length < 65536 else {}
            with state.lock:
                busy = state.task is not None
            if path == '/api/build':
                if busy or not state.rom or not state.rom.get('ok'):
                    return self.reply(409, {'error': 'busy or no ROM'})
                jobs = body.get('jobs')
                with state.lock:
                    state.task, state.step, state.error, state.started = 'build', 'checking', None, time.time()
                    state.done = state.of = 0
                    state.stop.clear()
                threading.Thread(target=run_build, args=(state, int(jobs) if jobs else None), daemon=True).start()
                return self.reply(200, {'ok': True})
            if path == '/api/stop':
                state.stop.set()
                return self.reply(200, {'ok': True})
            if path == '/api/send':
                if busy or not state.vpk:
                    return self.reply(409, {'error': 'busy or no package'})
                with state.lock:
                    state.task, state.step, state.error, state.sent = 'send', 'sending', None, None
                threading.Thread(target=run_send, args=(state, str(body.get('host', '')).strip(), bool(body.get('rom'))),
                                 daemon=True).start()
                return self.reply(200, {'ok': True})
            if path == '/api/open':
                if state.vpk:
                    open_folder(state.vpk)
                return self.reply(200, {'ok': True})
            self.reply(404, {'error': 'not found'})

        def take_rom(self, length):
            """The ROM, sent by the page as the request's body: kept in the work folder, then checked."""
            with state.lock:
                if state.task:
                    return self.reply(409, {'error': 'busy'})
            if length <= 0 or length > MOST_UPLOAD:
                self.rfile.read(min(length, MOST_UPLOAD))
                return self.reply(200, {'ok': False, 'code': 'size', 'text': 'too big'})
            name = os.path.basename(self.headers.get('X-File-Name') or 'rom.nds')
            os.makedirs(state.layout.work, exist_ok=True)
            path = os.path.join(state.layout.work, 'upload.zip' if name.lower().endswith('.zip') else 'upload.nds')
            with open(path, 'wb') as f:
                left = length
                while left:
                    block = self.rfile.read(min(left, 1 << 20))
                    if not block:
                        break
                    f.write(block)
                    left -= len(block)
            try:
                found = rom.check(path)
                result = {'ok': True, 'name': found['name'], 'sha1': found['sha1'], 'file': name}
                with state.lock:
                    state.rom, state.rom_path = result, path
            except rom.Refused as e:
                result = {'ok': False, 'code': e.code, 'text': str(e), 'details': e.details, 'file': name}
                with state.lock:
                    state.rom, state.rom_path = result, None
                os.remove(path)
            self.reply(200, result)
    return Handler


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


def serve(layout, open_browser=True):
    upload = (os.path.join(layout.work, 'upload.nds'), os.path.join(layout.work, 'upload.zip'))
    for p in upload:  # (one left by a window closed the last time)
        if os.path.exists(p):
            os.remove(p)
    state = State(layout)
    token = secrets.token_urlsafe(16)
    server = Server(('127.0.0.1', 0), handler(state, token))
    url = 'http://127.0.0.1:%d/%s' % (server.server_address[1], token)
    print('Phantom Vita builder %s: %s' % (VERSION, url), flush=True)
    print('(Leave this window open while you use the page; close it to quit.)', flush=True)
    if open_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        state.stop.set()
        with state.lock:
            idle = state.task is None
        if idle:  # (the uploaded ROM is not left behind)
            for p in upload:
                if os.path.exists(p):
                    os.remove(p)
        server.server_close()
        if os.path.isdir(layout.work) and not os.listdir(layout.work):
            os.rmdir(layout.work)
