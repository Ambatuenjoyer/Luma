"""Puts a copy of Luma's setup back on an installed Luma, with a stand-in for Luma Server on this PC.

  setup.py TOKEN    the owner's token, see docs/CORE.md

For a disposable Windows machine: it closes and starts Luma, and changes the pinned apps. Needs Python and openssl."""
import hashlib, hmac, http.client, json, os, pathlib, secrets, shutil, ssl, subprocess, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

OWNER, CODE = sys.argv[1], '0123456789ABCDEFGHJK'
LUMA = pathlib.Path(os.environ['LOCALAPPDATA'], 'Luma')
LIGHTS = LUMA.parent / 'GoveeDreamView'
copies, tokens = [], set()
held, plans, pages = [], [], {} # when this PC said that it drives its lamps, what they show, and its effects


def check(ok, what):
    print('ok   ' if ok else 'FAILED', what, flush=True)
    if not ok:
        raise SystemExit(1)


def serve():
    openssl = shutil.which('openssl') or r'C:\Program Files\Git\usr\bin\openssl.exe'
    cert, key = (os.path.join(tempfile.mkdtemp(), n) for n in ('cert.pem', 'key.pem'))
    subprocess.run([openssl, 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-days', '30', '-subj', '/CN=luma-server',
                    '-out', cert, '-keyout', key], check=True, capture_output=True)
    pin = hashlib.sha256(ssl.PEM_cert_to_DER_cert(open(cert).read())).hexdigest()
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)

    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        def log_message(self, *_): pass

        def answer(self):
            body = self.rfile.read(int(self.headers.get('Content-Length', 0)))
            body, path = json.loads(body) if body else None, self.path.split('?')[0]
            if path == '/v1/pair':
                token = secrets.token_hex(32)
                tokens.add(token)
                return 200, {'token': token, 'proof': hmac.new(CODE.encode(), '\n'.join(('luma-server-v1', pin, body['nonce'], token)).encode(), hashlib.sha256).hexdigest()}
            if self.headers.get('Authorization', '')[7:] not in tokens:
                return 401, {'error': 'unauthorized'}
            if path == '/v1/backups' and self.command == 'POST':
                if not copies or copies[-1] != body:
                    copies.append(body)
                return 201, None
            if path == '/v1/backups':
                return 200, [{'id': i, 'at': 1798000000000 + i, 'pc': 'PC', 'own': True, 'size': 1} for i in range(len(copies))][::-1]
            if path.endswith('/pc'):
                return 409, {'error': 'still_another_pc'}
            if path.startswith('/v1/backups/'):
                return 200, copies[int(path.rsplit('/')[-1])]
            if path == '/v1/lamps':
                if self.command == 'PUT':
                    plans.append(body)
                    return 200, {'missing': [e['sha'] for e in body['effects'] if e['sha'] not in pages]}
                held.append((time.time(), self.command))
                return (200, {'changed': [], 'empty': not plans}) if self.command == 'POST' else (204, None)
            if path.startswith('/v1/lamps/pages/'):
                pages[path.rsplit('/')[-1]] = body['html']
                return 204, None
            if path == '/v1/insights':
                return 200, {'findings': []}
            return (200, {}) if path == '/v1/sync' else (204, None)

        def do_GET(self):
            status, body = self.answer()
            data = json.dumps(body).encode() if body is not None else b''
            self.send_response(status)
            if status != 204:
                self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        do_POST = do_PUT = do_DELETE = do_GET

    class Server(ThreadingHTTPServer):
        daemon_threads = True
        def handle_error(self, *_): pass
        def finish_request(self, request, address):
            with context.wrap_socket(request, server_side=True) as tls:
                self.RequestHandlerClass(tls, address, self)

    server = Server(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return '127.0.0.1:%d' % server.server_port


def ask(method, path, body=None):
    c = http.client.HTTPConnection('127.0.0.1', 17643, timeout=15)
    c.request(method, '/v1/' + path, json.dumps(body) if body is not None else None, {'Authorization': 'Bearer ' + OWNER, 'Content-Type': 'application/json'})
    reply = c.getresponse()
    data = reply.read()
    c.close()
    return reply.status, json.loads(data) if data[:1] in (b'{', b'[') else None


def wait(what, look, seconds=60):
    end = time.time() + seconds
    while time.time() < end:
        found = look()
        if found:
            check(True, what)
            return found
        time.sleep(.5)
    check(False, what)


def processes(name):
    out = subprocess.run(['tasklist', '/NH', '/FO', 'CSV', '/FI', f'IMAGENAME eq {name}'], capture_output=True, text=True).stdout
    return {l.split('","')[1] for l in out.splitlines() if l.lower().startswith(f'"{name}')}


def restore(number, programs):
    before = {n: processes(n) for n in ('luma-shell.exe', 'luma-agent.exe')}
    check(ask('POST', f'setup/{number}/restore', {'programs': programs})[0] == 202, 'a copy is being put back')
    done = wait('it is finished', lambda: (lambda r: r if r['status'] != 'running' else None)(ask('GET', 'setup')[1]['restored']))
    check(done['status'] == 'done', f'without an error: {done["error"]}')
    for name, old in before.items():
        if old:
            wait(f'{name} was started again', lambda: processes(name) and not processes(name) & old)
    wait('Agent answers Core', lambda: ask('GET', 'state')[1]['state']['quality'] == 'confirmed')


def put(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode())


check(ask('GET', 'setup')[1]['error'] == 'no_server', 'no copies without a server')
dock, tool, scripts = LUMA / 'dock.txt', LUMA / 'plugins' / 'ci.json', LUMA / 'core' / 'scripts.json'
lamps, effect = LIGHTS / 'lights.json', LIGHTS / 'effects' / 'ci-lamp.html'
own = {p: p.read_bytes() if p.exists() else None for p in (dock, tool, scripts, lamps, effect)}
put(effect, '<title>CI lamp</title><canvas></canvas>')
def lamp(): put(lamps, json.dumps({'Devices': [{'Id': '1F:80:C5:32:32:36:61:C3', 'Ip': '127.0.0.9', 'Sku': 'H61C3', 'Name': 'CI lamp', 'Icon': 'strip', 'Split': True, 'Look': {'On': True, 'Effect': 'wave'}}]}))
check(ask('PUT', 'server', {'address': serve(), 'code': CODE})[0] == 204, 'connected')
try:
    wait('the first copy is made by itself', lambda: copies)
    put(tool, '{"name":"CI","items":[]}')
    put(scripts, '{"ci":{"path":"C:\\\\Windows\\\\System32\\\\whoami.exe"}}')
    lamp() # Agent may have written its own list meanwhile
    check(ask('POST', 'setup')[0] == 204, 'and one when asked')
    number = len(copies) - 1
    first = copies[number]
    check('CI lamp' in json.dumps(first['files']['lights/lights.json']), 'with the lamp in it')
    check(not any(word in name for name in first['files'] for word in ('dpapi', 'sqlite', 'pfx')), 'no keys in it: ' + ', '.join(first['files']))
    seen = ask('GET', f'setup/{number}')[1]
    check({p['name'] for p in seen['programs']} >= {'ci', 'ci.json'}, 'programs are named')

    tool.unlink(); scripts.unlink()
    lights = LIGHTS / 'config.ini'
    changed = lights.read_bytes()
    put(lights, changed.decode() + '\r\nFps=7\r\n')
    restore(number, False)
    check(lights.exists() and b'Fps=7' not in lights.read_bytes(), 'the settings of the lights are back')
    check(not tool.exists() and not scripts.exists(), 'programs only when asked for')
    # Agent has just read the lamp.
    wait('Core says that it drives the lamps', lambda: held)
    plan = wait('and what they show', lambda: next((p for p in reversed(plans) if p['lamps']), None))
    check([(l['name'], l['look']['effect'], l['segments']) for l in plan['lamps']] == [('CI lamp', 'wave', 10)], 'the lamp with its effect')
    sha = next(e['sha'] for e in plan['effects'] if e['name'] == 'CI lamp')
    wait('the effect arrives', lambda: sha in pages)
    check(hashlib.sha256(pages[sha].encode()).hexdigest() == sha and 'path' not in json.dumps([list(e) for e in plan['effects']]), 'whole, and without its place on this PC')
    at = len(held)
    wait('it says so again and again', lambda: len(held) >= at + 2, 20)
    check(len(copies) > number + 1, 'what was there is a copy as well')
    restore(number, True)
    check(tool.exists() and scripts.exists(), 'now with the programs')

    copies.append(dict(first, files={'core/owner.dpapi': 'x'}))
    check(ask('POST', f'setup/{len(copies) - 1}/restore', {'programs': True})[1]['error'] == 'unusable_copy', 'a copy with something else in it is refused')
finally:
    ask('DELETE', 'server')
    for path, data in own.items():
        if data is not None:
            path.write_bytes(data)
        elif path.exists():
            path.unlink()
print('Setup checks passed')
