"""Tries the tablet app on an Android emulator or device, against a stand-in for Core.

  tablet.py Luma-Tablet.apk    installs the app, pairs, presses buttons, and puts "the PC" to sleep
  tablet.py --serve CODE       only the stand-in, for example for the tests of android/link

The stand-in speaks the protocol in docs/CORE.md with sample data. It needs Python, openssl and adb.
Do not run it against a tablet in use: it clears the app's data."""
import base64, hashlib, hmac, json, os, re, secrets, socket, ssl, struct, subprocess, sys, tempfile, threading, time, zlib
import xml.etree.ElementTree as XML
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT, APP = 17644, 'io.github.ambatuenjoyer.luma'
now = lambda: int(time.time() * 1000)


class Pc:
    def __init__(self, code):
        self.ran = [] # What Luma AI was allowed to do.
        self.question, self.answer = None, 'waiting' # What the PC would show, and what its owner pressed.
        self.code, self.tokens, self.commands, self.lock, self.streams = code, set(), [], threading.Condition(), []
        self.revision, start, self.shown, self.own = 1, now(), False, False
        self.state = {
            'host': {'name': 'Sample PC', 'api': 1, 'wake': {'mac': '0123456789ab', 'broadcast': '10.0.2.255'}}, 'uptime': 15000, 'outputs_at': start,
            'modules': {'agent': 'ready', 'frames': 'ready'}, 'game': None, 'play': None, 'allowed': ['editor'], 'wallpaper': 'one', 'hotkeys': [{'id': 'Ctrl-Shift-M', 'name': 'Mute Discord', 'keys': 'Ctrl+Shift+M'}],
            'hardware': {'at': start, 'cpu': {'percent': 34, 'temperature': None}, 'memory': {'used': 15400000000, 'total': 34000000000},
                         'gpu': {'percent': 91, 'temperature': 68, 'memory_used': 7900000000, 'memory_total': 12800000000}},
            'volume': {'level': 66, 'muted': False}, 'display': {'active': 'Desk Gaming', 'profiles': [{'name': 'Desk Gaming'}, {'name': 'TV Gaming'}]},
            'audio': {'defaults': {'multimedia': 'a'}, 'devices': []}, 'lighting': {'scene': 's1', 'dirty': False, 'scenes': [{'id': 's1', 'name': 'Movie night'}, {'id': 's2', 'name': 'Focus'}],
                'lights': [dict(id='1F:80:C5:32:32:36:72:4E', name='Shelf', online=True, usb=False, own=True, busy='', on=False, brightness=70, color='#FF8000', kelvin=0, ambient=False, effect='', effect_name='')]},
            'media': {'title': 'Sample song', 'artist': 'Sample artist', 'album': None, 'playing': True, 'position_ms': 61000, 'duration_ms': 215000, 'position_at': start, 'can_next': True, 'can_previous': True}}

    def change(self, event, **new):
        with self.lock:
            self.state.update(new)
            self.revision += 1
            self.frame = json.dumps({'event': event, 'revision': self.revision, 'data': None, 'state': self.state})
            self.lock.notify_all()

    def run(self, c):
        self.commands.append(c)
        op, id = c['op'], c.get('id')
        if op == 'media.toggle':
            self.change('media.changed', media=dict(self.state['media'], playing=not self.state['media']['playing']))
        elif op == 'lighting.apply':
            self.change('lighting.changed', lighting=dict(self.state['lighting'], scene=id))
        elif op == 'lighting.set':
            self.own = 'settings' in c['light'] or self.own and 'shared' not in c['light']
            lamp = dict(self.state['lighting']['lights'][0], **{k: v for k, v in c['light'].items() if k not in ('settings', 'shared')})
            self.change('lighting.changed', lighting=dict(self.state['lighting'], lights=[lamp]))
        elif op == 'volume.set':
            self.change('volume.changed', volume={'level': c['value'], 'muted': False})
        elif op == 'display.apply':
            return {'status': 'failed', 'error': 'output_command_failed'}
        elif op == 'game.launch':
            if id != 'steam-440':
                return {'status': 'failed', 'error': 'unknown_game'}
            recent = [{'at': now(), 'fps': 120 + i % 7, 'low': 80 + i % 5} for i in range(30)]
            self.change('game.started', game='sample.exe', play={'name': 'Sample game', 'since': now(), 'fps': 121, 'average': 118, 'low': 84, 'recent': recent})
        elif op == 'system.sleep' and not c.get('confirm'):
            return {'status': 'failed', 'error': 'invalid_parameters_or_confirmation'}
        return {'status': 'ok', 'result': {}, 'execution': len(self.commands)}

    def picture(self):
        """A plain orange square."""
        part = lambda kind, data: struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
        rows = (b'\0' + b'\xf0\x65\x2a' * 64) * 64
        return b'\x89PNG\r\n\x1a\n' + part(b'IHDR', struct.pack('>IIBBBBB', 64, 64, 8, 2, 0, 0, 0)) + part(b'IDAT', zlib.compress(rows)) + part(b'IEND', b'')

    def report(self):
        return {'now': {'apps': [{'title': 'Sample app', 'cpu': 3, 'gpu': 1, 'memory': 2100000000}]}, 'unusual': [], 'apps': [], 'games': [], 'game': None,
                'plays': [], 'frames': [], 'fps': 'ready', 'daily': [{'day': '2026-12-%d' % d, 'seconds': 3600, 'games': 600} for d in range(25, 32)]}


def identity():
    """A new certificate: what the server needs of it, and its fingerprint."""
    folder = tempfile.mkdtemp()
    files = folder + '/cert.pem', folder + '/key.pem'
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-days', '30', '-subj', '/CN=Luma Core',
                    '-out', files[0], '-keyout', files[1]], check=True, capture_output=True)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(*files)
    return context, hashlib.sha256(ssl.PEM_cert_to_DER_cert(open(files[0]).read())).hexdigest()


def keep(pc):
    """A stand-in for Luma Server, which is there while the PC is not."""
    context, pin = identity()
    pc.woken, pc.passes, pc.deck = 0, set(), None
    pc.lamps, pc.lit = [], set()
    pc.plays, pc.mode, pc.wishes = '', 'Right', [] # Effects without the PC.
    pc.managed, pc.online, pc.reports, pc.accepts = False, False, [], True

    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1' # As the real one: it keeps the connection.
        def log_message(self, *_): pass

        def reply(self, status, body=None):
            if self.headers.get('Authorization', '').removeprefix('Bearer ') not in pc.passes:
                status, body = 401, {'error': 'unauthorized'}
            data = json.dumps(body).encode() if body is not None else b''
            self.send_response(status)
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            if self.path == '/v1/last':
                return self.reply(200, {'name': 'Sample PC', 'at': now() - 60000, 'can_wake': True, 'body': {'state': pc.state, 'reports': {'1': pc.report(), '7': pc.report()}}})
            if self.path == '/v1/house':
                return self.reply(200, {'at': now(), 'unraid': {'state': 'STARTED', 'used': 1e12, 'total': 2e12, 'check': None, 'drives': [], 'containers': None},
                    'services': [{'name': 'Sample service', 'up': True, 'ms': 3, 'since': now(), 'away': 0, 'outages': 0}]})
            if self.path == '/v1/tablet':
                return self.reply(200, {'managed': pc.managed, 'online': pc.online})
            if self.path == '/v1/lights': # Home Assistant knows the same lamp under another name, and one more.
                lamp = lambda id, name, names: {'id': id, 'name': name, 'names': names, 'online': True, 'on': id in pc.lit, 'brightness': 70, 'color': '#FF8000', 'kelvin': None, 'dims': True, 'colors': True, 'whites': [2000, 9000]}
                return self.reply(200, {'at': now(), 'scenes': [], 'lights': [lamp('light.h61b5', 'H61B5', ['1F:80:C5:32:32:36:72:4E']), lamp('light.hall', 'Hall', [])]})
            if self.path == '/v1/effects':
                return self.reply(200, {'here': False, 'effects': [{'id': 'wave', 'name': 'Wave', 'favorite': False}, {'id': 'html:b', 'name': 'Deep sea', 'favorite': True}],
                    'lamps': [{'id': '1F:80:C5:32:32:36:72:4E', 'name': 'Shelf', 'effect': pc.plays, 'effect_name': 'Deep sea' if pc.plays else '', 'brightness': 70, 'playing': bool(pc.plays)}]})
            if self.path == '/v1/effects/1F:80:C5:32:32:36:72:4E':
                return self.reply(200, {'effect': pc.plays, 'name': 'Deep sea', 'own': pc.mode != 'Right', 'missing': [], 'error': '',
                    'settings': [{'key': 'mode', 'label': 'Direction', 'type': 'combobox', 'min': 0, 'max': 100, 'values': ['Left', 'Right'], 'value': pc.mode}]})
            if self.path == '/v1/decks':
                return self.reply(200, [{'at': now(), 'own': True, 'deck': pc.deck}] if pc.deck else [])
            self.reply(200, {'known': 50, 'unit': 'day', 'now': {'seconds': 7200, 'games': 3600}, 'before': None, 'bars': [], 'findings': [], 'apps': [{'title': 'An older app', 'seconds': 7200, 'before': None}]})

        def do_PUT(self):
            pc.deck = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            self.reply(204)

        def do_DELETE(self):
            if self.path == '/v1/tablet':
                pc.managed = pc.online = False
            self.reply(204)

        def do_POST(self):
            body = self.rfile.read(int(self.headers.get('Content-Length', 0)))
            pc.woken += self.path == '/v1/wake'
            if self.path == '/v1/effects/1F:80:C5:32:32:36:72:4E':
                pc.wishes.append(json.loads(body))
                pc.plays = pc.wishes[-1].get('effect', pc.plays)
                pc.mode = pc.wishes[-1].get('settings', {}).get('mode', pc.mode)
                return self.reply(200, {})
            if self.path.startswith('/v1/lights/'):
                pc.lamps.append((self.path[11:], json.loads(body)))
                (pc.lit.discard if pc.lamps[-1][1].get('on') is False else pc.lit.add)(self.path[11:])
            if self.path == '/v1/tablet':
                report = json.loads(body)
                pc.reports.append(report)
                # The real one tries the port. Here it only counts whether it was paired.
                if not pc.managed and 'pair' not in report:
                    return self.reply(409, {'status': 'failed', 'error': 'not_paired'})
                pc.managed = pc.online = True
            self.reply(204)

    class Server(ThreadingHTTPServer):
        daemon_threads = True
        def handle_error(self, *_): pass
        def finish_request(self, request, address):
            with context.wrap_socket(request, server_side=True) as tls:
                self.RequestHandlerClass(tls, address, self)

    threading.Thread(target=Server(('0.0.0.0', PORT + 1), Handler).serve_forever, daemon=True).start()
    pc.server = {'address': f'10.0.2.2:{PORT + 1}', 'pin': pin}


def serve(pc):
    context, pin = identity()
    prove = lambda *parts: hmac.new(pc.code.encode(), '\n'.join(parts).encode(), hashlib.sha256).hexdigest()

    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        def log_message(self, *_): pass

        def reply(self, status, body):
            data = json.dumps(body).encode()
            self.send_response(status)
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def known(self):
            if 'Origin' in self.headers:
                self.reply(403, {'error': 'browser_origin'})
            elif self.headers.get('Authorization', '').removeprefix('Bearer ') not in pc.tokens:
                self.reply(401, {'error': 'unauthorized'})
            else:
                return True

        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            if self.path == '/v1/pair':
                if not hmac.compare_digest(body['proof'], prove('luma-pair-device-v1', pin, body['nonce'], body['name'])):
                    return self.reply(403, {'status': 'failed', 'error': 'wrong_or_expired_code'})
                token = secrets.token_hex(32)
                pc.tokens.add(token)
                self.reply(200, {'id': 'tablet-1', 'token': token, 'proof': prove('luma-pair-core-v1', pin, body['nonce'], token), 'scopes': ['read', 'apps', 'media', 'lighting', 'display', 'audio']})
            elif self.path == '/v1/pair/request':
                pc.answer, pc.question = 'waiting', dict(body, request=secrets.token_hex(32), theirs=secrets.token_hex(32), number=None)
                self.reply(200, {'request': pc.question['request'], 'nonce': pc.question['theirs']})
            elif self.path.startswith('/v1/pair/'):
                q = pc.question
                if not q or q['request'] != body['request']:
                    return self.reply(410, {'status': 'failed', 'error': 'request_expired'})
                if self.path == '/v1/pair/confirm':
                    assert hashlib.sha256(body['nonce'].encode()).hexdigest() == q['commitment']
                    mac = hmac.new(body['nonce'].encode(), '\n'.join(['luma-pair-number-v1', pin, q['theirs'], q['name']]).encode(), hashlib.sha256)
                    q['number'] = '%06d' % (int(mac.hexdigest()[:8], 16) % 1000000)
                    self.reply(200, {'expires_in': 90})
                elif self.path == '/v1/pair/cancel' or pc.answer == 'declined':
                    pc.question = None
                    self.reply(403, {'status': 'failed', 'error': 'declined'})
                elif pc.answer == 'allowed':
                    pc.question, token = None, secrets.token_hex(32)
                    pc.tokens.add(token)
                    self.reply(200, {'status': 'ok', 'id': 'tablet-2', 'token': token, 'scopes': ['read', 'apps', 'media', 'lighting', 'display', 'audio', 'sleep', 'assistant']})
                else:
                    self.reply(200, {'status': 'waiting'})
            elif not self.known():
                pass
            elif self.path == '/v1/assistant/ask':
                self.reply(200, {'valid': True, 'safe': False, 'undo': True, 'unsure': [], 'note': 'Makes a sample folder.', 'command': "New-Item -ItemType Directory 'C:\\Sample'"})
            elif self.path == '/v1/assistant/run':
                pc.ran.append(body)
                self.reply(200, {'files': [{'name': 'Sample', 'path': 'C:\\Sample', 'size': -1, 'at': '2027-01-01 12:00'}], 'count': 1, 'text': '', 'errors': [], 'deleted': 0, 'kept': 0})
            elif self.path == '/v1/pass':
                if 'server' not in pc.state:
                    return self.reply(404, {'error': 'no_server'})
                token = secrets.token_hex(32)
                pc.passes.add(token)
                self.reply(200, dict(pc.state['server'], token=token))
            else:
                self.reply(200, pc.run(body))

        def do_GET(self):
            if not self.known():
                return
            path = self.path.split('?')[0]
            if path == '/v1/events':
                return self.events()
            if path == '/v1/wallpaper':
                pc.shown = True
                return self.reply(200, {'id': 'one', 'jpg': base64.b64encode(pc.picture()).decode()})
            answer = {'/v1/lights/1F:80:C5:32:32:36:72:4E/effect': lambda: {'effect': 'html:a', 'name': 'Aurora', 'own': pc.own, 'error': '', 'missing': [],
                          'settings': [{'key': 'mode', 'label': 'Direction', 'type': 'combobox', 'min': 0, 'max': 100, 'values': ['Left', 'Right'], 'value': 'Left' if pc.own else 'Right'}]},
                      '/v1/lights/effects': lambda: [{'id': 'html:a', 'name': 'Aurora', 'favorite': True}], '/v1/state': lambda: {'event': 'snapshot', 'revision': pc.revision, 'state': pc.state}, '/v1/scripts': list, '/v1/assistant': lambda: {'installed': True, 'downloading': False, 'game': None}, '/v1/activity/report': pc.report,
                      '/v1/activity/recap': lambda: {'seconds': 90000, 'games_seconds': 40000, 'before': None, 'daily': [{'day': f'2026-12-{21 + i}', 'seconds': 9000, 'games': 4000} for i in range(7)],
                          'changed': [], 'crashes': 1, 'power_losses': 0, 'games': [], 'apps': []},
                      '/v1/activity/timeline': lambda: [{'at': now() - 60000, 'until': None, 'kind': 'driver', 'title': 'Sample card', 'text': 'Updated to 2.0, was 1.0'}],
                      '/v1/games': lambda: [{'id': 'steam-440', 'name': 'Sample game', 'source': 'steam'}, {'id': 'steam-1', 'name': 'Gone game', 'source': 'steam'}]}.get(path)
            self.reply(200, answer()) if answer else self.reply(404, {'error': 'unknown'})

        def events(self):
            accept = base64.b64encode(hashlib.sha1((self.headers['Sec-WebSocket-Key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()).decode()
            self.wfile.write(f'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {accept}\r\n\r\n'.encode())
            sending = threading.Lock()
            def send(kind, data):
                head = bytes([0x80 | kind]) + (bytes([len(data)]) if len(data) < 126 else b'\x7e' + struct.pack('>H', len(data)))
                with sending:
                    self.connection.sendall(head + data)
            def listen():
                try:
                    while len(head := self.rfile.read(2)) == 2:
                        size, mask = head[1] & 127, self.rfile.read(4)
                        data = bytes(b ^ mask[i % 4] for i, b in enumerate(self.rfile.read(size)))
                        if head[0] & 15 == 9:
                            send(10, data)
                except (OSError, ValueError):
                    pass
            threading.Thread(target=listen, daemon=True).start()
            self.close_connection = True
            try:
                send(1, json.dumps({'event': 'snapshot', 'revision': pc.revision, 'state': pc.state}).encode())
                while True:
                    with pc.lock:
                        pc.lock.wait()
                        frame = pc.frame
                    send(1, frame.encode())
            except OSError:
                pass

    class Server(ThreadingHTTPServer):
        daemon_threads = True
        def handle_error(self, *_): pass # A refused certificate, or somebody who only looked if the port is open.
        def finish_request(self, request, address):
            tls = context.wrap_socket(request, server_side=True)
            pc.streams.append(tls) # All of them: a connection kept from an earlier request would go on working.
            try:
                self.RequestHandlerClass(tls, address, self)
            finally:
                tls.close()

    server = Server(('0.0.0.0', PORT), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    def measure():
        while True:
            time.sleep(3)
            pc.change('hardware.updated', hardware=dict(pc.state['hardware'], at=now()))
    threading.Thread(target=measure, daemon=True).start()
    return server


def adb(*args, check=True):
    return subprocess.run(['adb', *args], check=check, capture_output=True, timeout=120).stdout


def screen():
    """Everything on the screen as (texts, middle, enabled)."""
    tries = []
    for _ in range(8):
        began = time.time()
        said = adb('shell', 'rm -f /sdcard/w.xml; uiautomator dump /sdcard/w.xml 2>&1', check=False).decode(errors='replace').strip()
        tries.append(f'{time.time() - began:.1f} s: {said}')
        raw = adb('exec-out', 'cat /sdcard/w.xml', check=False)
        if raw.startswith(b'<?xml'):
            found = []
            for n in XML.fromstring(raw).iter('node'):
                a, b, c, d = map(int, re.findall(r'\d+', n.get('bounds')))
                found.append(({n.get('text'), n.get('content-desc')} - {''}, ((a + c) // 2, (b + d) // 2), n.get('enabled') == 'true'))
            # Android's own hint about full screen, which the setting below does not always keep away.
            hint = next((n for n in found if 'Got it' in n[0]), None)
            if not hint:
                return found
            adb('shell', 'input tap %d %d' % hint[1])
        time.sleep(1)
    # It wants a second without any change. What changes, and whose window it is, says why it never got one.
    shot('failed')
    print('\n'.join(tries))
    for what in ('dumpsys window | grep -E "mCurrentFocus|mFocusedApp"', 'timeout 6 uiautomator events 2>&1 | cut -c1-400 | tail -n 25', 'uptime', 'logcat -d -t 400 *:W | cut -c1-250 | tail -n 60'):
        print('--   ', what, '\n' + adb('shell', what, check=False).decode(errors='replace').strip(), flush=True)
    raise SystemExit('FAILED the screen cannot be read')


def find(text, seconds=30):
    end = time.time() + seconds
    while True:
        seen = screen()
        # The sidebar comes first, so a tab wins over a word on the page.
        hits = [n for n in seen if text in n[0]] or [n for n in seen if any(text in t for t in n[0])]
        if hits:
            return hits[0]
        if time.time() > end:
            shot('failed')
            print(sorted({t for n in seen for t in n[0]}))
            log = adb('logcat', '-d', '*:E', check=False).decode(errors='replace').splitlines()
            print('\n'.join(l for l in log if 'AndroidRuntime' in l or 'luma' in l.lower()) or '\n'.join(log[-40:]))
            raise SystemExit(f'FAILED "{text}" does not appear')
        time.sleep(.5)


def tap(text, seconds=30):
    x, y = find(text, seconds)[1]
    adb('shell', f'input tap {x} {y}')


def shot(name):
    os.makedirs('local/tablet', exist_ok=True)
    open(f'local/tablet/{name}.png', 'wb').write(adb('exec-out', 'screencap', '-p', check=False))


def wait(want, what, seconds=20):
    end = time.time() + seconds
    while not want():
        if time.time() > end:
            shot('failed')
            raise SystemExit('FAILED ' + what)
        time.sleep(.2)
    print('ok   ', what, flush=True)


def write(field, text):
    """Types like a slow person. A simulated tablet loses keys while its keyboard is still opening."""
    for _ in range(4):
        tap(field)
        time.sleep(2)
        adb('shell', 'input keyevent MOVE_END ' + ' '.join(['DEL'] * 20))
        for part in re.findall('.{1,3}', text):
            adb('shell', 'input text ' + part)
        if any(text in n[0] for n in screen()):
            return adb('shell', 'input keyevent ENTER')
    raise SystemExit(f'FAILED cannot type into "{field}"')


def ok(what): print('ok   ', what, flush=True)


def managed(pc):
    """Lets the server manage the tablet, the way a person does it in Android's own settings, and restarts it."""
    def setting(): return adb('shell', 'settings get global adb_wifi_enabled').strip()
    def port():
        """Where wireless debugging listens. 5555 is the emulator's own."""
        return next((int(p) for p in re.findall(r'\*:(\d+) ', adb('shell', 'ss -ltn').decode()) if p != '5555'), 0)
    adb('shell', 'settings put global development_settings_enabled 1; svc wifi enable')
    tap('Settings')
    tap('Set it up')
    tap("Open Android's page")
    tap('Allow')
    find('Developer options')
    time.sleep(3)
    shot('android-page')
    end, last, ways = time.time() + 240, None, [(1300, 600), (600, 1300)] # There and back takes a slow machine over two minutes.
    while True:
        seen = screen()
        if any('Wireless debugging' in n[0] for n in seen): break
        if time.time() > end: find('Wireless debugging', 1)
        # Slowly, or the list flies past it. It still does on a busy machine, so at an end of the list it goes back.
        if seen == last: ways.reverse()
        last = seen
        adb('shell', 'input swipe 1200 %d 1200 %d 1500' % ways[0])
    # The switch asks about the network first. Setting it asks the same question.
    adb('shell', 'settings put global adb_wifi_enabled 1')
    tap('Always allow on this network')
    tap('Allow')
    wait(lambda: port(), "Android's wireless debugging is on")
    main_door = port()
    tap('Wireless debugging')
    tap('Pair device with pairing code')
    find('Wi')
    code = next(t for n in screen() for t in n[0] if re.fullmatch(r'\d{6}', t))
    door = next(int(m[1]) for n in screen() for t in n[0] if (m := re.fullmatch(r'[\d.]+:(\d+)', t)) and int(m[1]) != main_door)
    adb('shell', 'cmd statusbar expand-notifications')
    shot('code')
    tap('Type the code')
    time.sleep(2)
    adb('shell', 'input text ' + code)
    time.sleep(1)
    shot('code-typed')
    tap('Send')
    wait(lambda: pc.managed, 'the code goes to Luma Server from the notification', 30)
    told = pc.reports[-1]
    if (told['port'], told['pair']) != (main_door, {'port': door, 'code': code}):
        raise SystemExit(f'FAILED other ports than Android has: {told["port"]} {told["pair"]}, {main_door} {door}')
    ok('with the ports that Android uses at the moment')
    if told['names'].get('com.android.settings') != 'Settings':
        raise SystemExit(f'FAILED the names of the apps: {told["names"]}')
    ok('and the names of the apps')
    adb('shell', f'pm grant {APP} android.permission.WRITE_SECURE_SETTINGS') # What the real server does now.
    adb('shell', 'cmd statusbar collapse; input keyevent HOME')
    tap('Settings')
    find('Manages this tablet')
    shot('managed')
    pc.online, count = False, len(pc.reports)
    adb('shell', 'settings put global adb_wifi_enabled 0')
    adb('reboot')
    adb('wait-for-device', 'shell', 'while [ "$(getprop sys.boot_completed)" != 1 ]; do sleep 1; done')
    wait(lambda: len(pc.reports) > count and pc.online, 'after a restart it switches wireless debugging on again and says where', 100)
    if pc.reports[-1].get('pair') or pc.reports[-1]['port'] != port():
        raise SystemExit(f'FAILED another port than Android has: {pc.reports[-1]["port"]}, {port()}')
    ok('on the new port, without a code')
    adb('shell', 'input keyevent WAKEUP; wm dismiss-keyguard; input keyevent HOME')
    tap('Settings', 60)
    tap('Stop managing')
    wait(lambda: not pc.managed and setting() == b'0', 'ends it, and switches wireless debugging off')


def main(apk):
    pc = Pc('7K3MQ2ZD81VX')
    server = serve(pc)
    keep(pc)
    adb('install', '-r', apk)
    adb('shell', 'pm', 'clear', APP)
    adb('logcat', '-c', check=False)
    adb('shell', 'settings put secure immersive_mode_confirmations confirmed') # Android's own hint about full screen covers everything.
    adb('shell', 'am', 'start', '-W', '-n', f'{APP}/luma.tablet.MainActivity')
    def question():
        """One PC is asked by itself. An emulator's own name server answers at .3 as well, then somebody has to choose."""
        wait(lambda: pc.question or any('0.2.2' in t for n in screen() for t in n[0]), 'looks for the PC', 60)
        time.sleep(3)
        if not pc.question:
            many = any('Connect to 10' in t for n in screen() for t in n[0])
            tap('Connect to 10.0.2.2' if many else 'Connect')
        wait(lambda: pc.question and pc.question['number'], 'finds the PC and asks it')
        find(pc.question['number'][:3] + ' ' + pc.question['number'][3:])
        ok('shows the same number as the PC')
        shot('asking')
    question()
    pc.answer = 'declined'
    find('The PC said no')
    ok("Don't allow is respected")
    tap('Use a code')
    write('Code, such as', '0000-0000-0000')
    find('That code is wrong')
    ok('a wrong code is refused')
    adb('shell', 'input keyevent BACK') # The keyboard.
    tap('Without a code')
    question()
    pc.answer = 'allowed'
    find('Sample PC')
    find('34%')
    ok('let in with one click, and shows what the PC measures')
    find('Sample song'); find('66%')
    ok('shows what is playing')
    wait(lambda: pc.shown, "fetches the PC's desktop background")
    shot('home')
    tap('Pause')
    wait(lambda: not pc.state['media']['playing'], 'pauses the music on the PC')
    find('Movie night')
    ok('a first deck was made from what the PC has')
    tap('Deck')
    find('Edit')
    tap('Focus')
    wait(lambda: pc.state['lighting']['scene'] == 's2', 'a deck button switches the lights')
    tap('TV Gaming')
    find('could not switch')
    ok("a refused switch is shown with the PC's reason")
    shot('deck')
    tap('Edit')
    tap('Empty place')
    write('Search', 'Discord')
    tap('Mute Discord')
    tap('Save')
    tap('Done')
    tap('Mute Discord')
    wait(lambda: any(c['op'] == 'hotkey.press' and c['id'] == 'Ctrl-Shift-M' for c in pc.commands), 'a saved hotkey becomes a button and is pressed')
    tap('Games')
    find('Gone game')
    time.sleep(6) # The message above covers part of the screen for five seconds.
    tap('Sample game')
    wait(lambda: pc.state['game'], 'starts a game')
    tap('Home')
    find('121 fps')
    ok('shows the running game with its frame rate')
    shot('game')
    tap('Activity')
    find('Sample app')
    ok('shows activity')
    pc.change('server.changed', server=pc.server) # Only now, while the tablet is connected.
    wait(lambda: pc.passes, 'gets its access to Luma Server as soon as the PC has one')
    tap('History')
    find('An older app')
    ok('shows the long history from Luma Server')
    tap('Timeline')
    find('Sample card')
    ok('shows the week and what happened')
    tap('Lights')
    find('Hall')
    if any('H61B5' in t for n in screen() for t in n[0]):
        raise SystemExit('FAILED the same lamp appears twice')
    ok('shows the lamps of the PC and of Home Assistant, each once')
    tap('Switch Shelf')
    wait(lambda: pc.lamps == [('light.h61b5', {'on': True})], 'switches a lamp through Home Assistant')
    tap('Effects')
    tap('Aurora')
    wait(lambda: pc.commands[-1] == {'op': 'lighting.set', 'id': '1F:80:C5:32:32:36:72:4E', 'light': {'effect': 'html:a'}}, 'and leaves an effect to the PC')
    wait(lambda: pc.state['lighting']['lights'][0]['effect'] == 'html:a', 'which the PC shows')
    tap('Adjust')
    tap('Left')
    wait(lambda: pc.commands[-1] == {'op': 'lighting.set', 'id': '1F:80:C5:32:32:36:72:4E', 'light': {'settings': {'mode': 'Left'}}}, 'sets the effect for one lamp alone')
    shot('lights')
    tap('Use the shared settings again')
    wait(lambda: pc.commands[-1] == {'op': 'lighting.set', 'id': '1F:80:C5:32:32:36:72:4E', 'light': {'shared': True}}, 'and gives that up again')
    tap('Luma AI')
    write('What should Luma AI', 'folder') # Enter asks.
    find("New-Item -ItemType Directory 'C:\\Sample'")
    if pc.ran:
        raise SystemExit('FAILED a change ran without a yes')
    shot('assistant')
    time.sleep(1)
    tap('Run')
    wait(lambda: pc.ran == [{'command': "New-Item -ItemType Directory 'C:\\Sample'", 'confirmed': True}], 'Luma AI shows a change and makes it after a yes')
    find('1 result')
    tap('Server')
    find('Sample service')
    ok('shows Unraid and services from Luma Server')
    wait(lambda: pc.deck, 'leaves a copy of its deck on Luma Server')
    pc.change('activity.changed', activity={'unusual': [{'id': 7, 'title': 'Drive D:', 'text': 'Only 8.2 GB of 931.5 GB free', 'open': True}]})
    find('Drive D:')
    ok('says that a drive is full')
    tap('Drive D:')
    wait(lambda: not any('Drive D:' in t for n in screen() for t in n[0]), 'and is quiet once somebody has seen it')
    tap('Apps')
    find('Apps on this tablet'); find('Settings')
    ok("opens the way to the tablet's own apps")
    tap('Settings')
    tap('1 min')
    print('--    waiting for the idle screen', flush=True)
    time.sleep(66)
    seen = {t for n in screen() for t in n[0]}
    shot('idle')
    if 'Settings' in seen or not {'Sample game', '121', '34%'} <= seen:
        raise SystemExit(f'FAILED the game and the readings should be there: {seen}')
    ok('shows the game and the readings when nobody touches it')
    adb('shell', 'input tap 100 100') # Where the sidebar's Home is.
    find('Stay on while charging', 10)
    ok('the first touch only ends that')
    tap('Sleep PC')
    find('Put the PC to sleep')
    if any(c['op'] == 'system.sleep' for c in pc.commands):
        raise SystemExit('FAILED it slept without a yes')
    tap('Cancel')
    count = len(pc.commands)
    adb('shell', 'am', 'force-stop', APP)
    adb('shell', 'cmd', 'package', 'set-home-activity', f'{APP}/luma.tablet.MainActivity')
    adb('shell', 'input keyevent HOME')
    find('34%')
    ok('works as the home screen and still knows the PC')
    if int(adb('shell', 'getprop ro.build.version.sdk')) >= 30:
        managed(pc)
        adb('shell', 'input keyevent HOME')
    tap('Sleep PC')
    tap('Sleep')
    wait(lambda: pc.commands[-1] == {'op': 'system.sleep', 'confirm': True}, 'puts the PC to sleep after a yes')
    count += 1
    server.shutdown(); server.server_close()
    for s in pc.streams:
        try: s.shutdown(socket.SHUT_RDWR)
        except OSError: pass
    find('Off, asleep', 60)
    if any('34%' in t for n in screen() for t in n[0]):
        raise SystemExit('FAILED old readings stay on the screen')
    ok('sees that the PC is gone, and shows no old readings')
    find('Last seen', 90)
    ok('shows from Luma Server what the PC did last')
    tap('Lights')
    tap('Effects')
    if any('DreamView' in t for n in screen() for t in n[0]):
        raise SystemExit('FAILED offers to follow the screen of a PC that is off')
    tap('Deep sea')
    wait(lambda: pc.wishes == [{'effect': 'html:b'}], 'starts an effect on Luma Server while the PC is off')
    tap('Adjust')
    tap('Left')
    wait(lambda: pc.wishes[-1] == {'settings': {'mode': 'Left'}}, 'and sets it there for this lamp')
    shot('lights-away')
    tap('Home')
    tap('Wake PC')
    find('Waking up')
    wait(lambda: pc.woken, 'asks Luma Server to wake the PC as well')
    shot('waking')
    ok('sends the wake-up call without Core')
    if len(pc.commands) != count:
        raise SystemExit('FAILED a command was sent twice')
    server = serve(pc)
    find('Another device answers', 60)
    ok('refuses a PC with another certificate')
    tap('Settings')
    print('--    waiting until it rests', flush=True)
    time.sleep(66)
    seen = {t for n in screen() for t in n[0]}
    shot('rest')
    if 'Settings' in seen or not any(re.fullmatch(r'\d\d:\d\d', t) for t in seen):
        raise SystemExit(f'FAILED only the clock should be left: {seen}')
    ok('only a clock is left after a while')
    x, y = 100, 100 # Where the sidebar's Home is.
    adb('shell', f'input tap {x} {y}')
    find('Stay on while charging', 10)
    ok('the first touch only wakes the screen')
    if b'FATAL EXCEPTION' in adb('logcat', '-d', check=False):
        raise SystemExit('FAILED the app crashed on the way')
    print('Tablet checks passed')


if sys.argv[1] == '--serve':
    serve(Pc(sys.argv[2]))
    threading.Event().wait()
main(sys.argv[1])
