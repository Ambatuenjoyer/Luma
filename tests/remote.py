"""Pairs with a running Core over the network and checks what a paired device may do.

  remote.py TOKEN              the owner's token, see docs/CORE.md
  remote.py TOKEN assistant    only Luma AI, with the stand-in for the model that tests/core.ps1 sets up

Needs only Python. It is also the reference for a client: see pair() below.
Turns network access on and leaves it as it was."""
import base64, hashlib, hmac, http.client, json, os, secrets, socket, ssl, struct, sys, time

LOOPBACK, OWNER = ('127.0.0.1', 17643), sys.argv[1]


def ask(connection, method, path, body=None, token=None):
    headers = {'Authorization': 'Bearer ' + token} if token else {}
    if body is not None:
        body, headers['Content-Type'] = json.dumps(body), 'application/json'
    connection.request(method, '/v1/' + path, body, headers)
    reply = connection.getresponse()
    data = reply.read()
    try:
        return reply.status, json.loads(data) if data else None
    except ValueError:
        return reply.status, data


def owner(method, path, body=None):
    c = http.client.HTTPConnection(*LOOPBACK, timeout=15)
    try:
        return ask(c, method, path, body, OWNER)
    finally:
        c.close()


class Pinned(http.client.HTTPSConnection):
    """Trusts one certificate, by its SHA-256, or any while pairing."""
    def __init__(self, address, pin=None):
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.check_hostname, context.verify_mode = False, ssl.CERT_NONE
        super().__init__(address, timeout=15, context=context)
        self.connect()
        self.seen = hashlib.sha256(self.sock.getpeercert(True)).hexdigest()
        if pin and pin != self.seen:
            raise ssl.SSLError('another certificate')


def proof(code, *parts):
    return hmac.new(code.encode(), '\n'.join(parts).encode(), hashlib.sha256).hexdigest()


def pair(address, code, name, seen=None):
    code, nonce = code.replace('-', '').upper(), secrets.token_hex(32)
    c = Pinned(address)
    seen = seen or c.seen
    status, reply = ask(c, 'POST', 'pair', {'name': name, 'nonce': nonce,
                                            'proof': proof(code, 'luma-pair-device-v1', seen, nonce, name)})
    c.close()
    if status == 200:
        # Only now is it certain that the certificate belongs to the PC that showed the code.
        assert hmac.compare_digest(reply['proof'], proof(code, 'luma-pair-core-v1', seen, nonce, reply['token']))
        reply['pin'] = seen
    return status, reply


def request(address, name, seen=None):
    """The way without a code. Returns the six digits to show, and what to ask for the answer with."""
    nonce = secrets.token_hex(32)
    c = Pinned(address)
    # Core's number comes after ours is settled, but before we tell it. So nobody can pick one to fit.
    status, opened = ask(c, 'POST', 'pair/request', {'name': name, 'commitment': hashlib.sha256(nonce.encode()).hexdigest()})
    if status != 200:
        return status, opened, None
    status, reply = ask(c, 'POST', 'pair/confirm', {'request': opened['request'], 'nonce': nonce})
    c.close()
    digits = int(proof(nonce, 'luma-pair-number-v1', seen or c.seen, opened['nonce'], name)[:8], 16) % 1000000
    return status, '%06d' % digits, {'request': opened['request']}


def answer(address, asked, pin, seconds=10):
    end = time.time() + seconds
    while True:
        c = Pinned(address, pin)
        status, reply = ask(c, 'POST', 'pair/result', asked)
        c.close()
        if status != 200 or reply['status'] != 'waiting' or time.time() > end:
            return status, reply
        time.sleep(.3)


def press(button):
    """Presses a button of Agent's question, as the owner would, and returns the digits it shows."""
    if os.name != 'nt':
        return os.popen('%s "%s"' % (os.environ['LUMA_PRESS'], button)).read().strip()
    import ctypes
    from ctypes import wintypes
    user = ctypes.windll.user32
    user.FindWindowW.restype = wintypes.HWND
    user.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    end = time.time() + 10
    while not (window := user.FindWindowW(None, 'Luma pairing request')):
        if time.time() > end:
            raise SystemExit('FAILED no question on the screen')
        time.sleep(.1)
    time.sleep(1)  # Right after it appears it takes no clicks.
    texts = {}
    kind = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def each(child, _):
        text = ctypes.create_unicode_buffer(300)
        user.GetWindowTextW(wintypes.HWND(child), text, 300)
        texts[text.value] = child
        return True
    user.EnumChildWindows(wintypes.HWND(window), kind(each), 0)
    for message in 0x201, 0x202:  # Left button down, up.
        user.SendMessageW(texts[button], message, 1, 5 | 5 << 16)
    return next((t for t in texts if len(t) == 7 and t.replace(' ', '').isdigit()), '').replace(' ', '')


class Events:
    def __init__(self, address, pin, token):
        self.c = Pinned(address, pin)
        self.s = self.c.sock
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f'GET /v1/events HTTP/1.1\r\nHost: luma\r\nAuthorization: Bearer {token}\r\nUpgrade: websocket\r\n'
                        f'Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
        self.f = self.s.makefile('rb')
        self.status = int(self.f.readline().split()[1])
        while self.f.readline().strip():
            pass

    def next(self):
        """The next event, or None once Core has closed the connection."""
        try:
            head = self.f.read(2)
            if len(head) < 2 or head[0] & 15 == 8:
                return None
            size = head[1] & 127
            if size > 125:
                size = struct.unpack('>H' if size == 126 else '>Q', self.f.read(2 if size == 126 else 8))[0]
            return json.loads(self.f.read(size))
        except (ssl.SSLError, ConnectionError):
            return None

    def until(self, name):
        while (e := self.next()) and e['event'] != name:
            pass
        return e


def check(ok, what):
    if not ok:
        raise SystemExit('FAILED ' + what)
    print('ok   ', what)


def wait(want, seconds=15):
    end = time.time() + seconds
    while time.time() < end:
        r = owner('GET', 'remote')[1]
        if want(r):
            return r
        time.sleep(.2)
    raise SystemExit(f'FAILED waiting, last seen: {r}')


def assistant():
    """What a device may do with Luma AI."""
    before = owner('GET', 'remote')[1]
    adapter, device = before['adapters'][0], None
    try:
        owner('PUT', 'remote', {'enabled': True, 'adapter': adapter['id']})
        wait(lambda r: r['listening'])
        code = owner('POST', 'remote/pairing', {'scopes': ['read', 'assistant']})[1]['code']
        device = pair('%s:%d' % (adapter['address'], before['port']), code, 'Asks Luma AI')[1]
        c = Pinned('%s:%d' % (adapter['address'], before['port']), device['pin'])
        c.sock.settimeout(60)
        def go(method, path, body=None):
            return ask(c, method, 'assistant' + path, body, device['token'])
        status, now = go('GET', '')
        check(status == 200 and now['installed'] and now['folder'] is None, 'a tablet sees whether Luma AI is ready')
        for method, body in ('POST', {}), ('PUT', {'model': None}), ('DELETE', None):
            check(go(method, '', body)[0] == 403, f'{method} stays with the owner')
        status, found = go('POST', '/ask', {'text': 'where is windows'})
        check(status == 200 and found['safe'], 'it can ask')
        status, done = go('POST', '/run', {'command': found['command']})
        check(status == 200 and done['count'] == 1, 'and look things up')
        found = go('POST', '/ask', {'text': 'test-write'})[1]
        check(go('POST', '/run', {'command': found['command']})[1] == {'error': 'needs_confirmation'}, 'a change needs a yes there too')
        check(go('POST', '/run', {'command': 'Get-Date', 'confirmed': True})[1] == {'error': 'not_offered'}, 'it cannot send a command of its own')
        status, done = go('POST', '/run', {'command': found['command'], 'confirmed': True})
        check(status == 200 and not done['errors'], 'with a yes the change is made')
        check(go('POST', '/run', {'command': found['command'], 'confirmed': True})[1] == {'error': 'not_offered'}, 'once')
        c.close()
    finally:
        if device:
            owner('DELETE', 'devices/' + device['id'])
        owner('PUT', 'remote', {'enabled': before['enabled'], 'adapter': before['adapter']})


if sys.argv[2:] == ['assistant']:
    assistant()
    sys.exit()

status, before = owner('GET', 'remote')
check(status == 200 and not before['enabled'] and not before['listening'], 'network access is off at first')
check(before['adapters'], 'there is an adapter with a private address')
adapter = before['adapters'][0]
address = (adapter['address'], before['port'])
try:
    socket.create_connection(address, 1.5).close()
    check(False, 'nothing listens while it is off')
except OSError:
    check(True, 'nothing listens while it is off')
check(owner('POST', 'remote/pairing', {'scopes': ['read']})[0] == 409, 'no code while it is off')
check(owner('PUT', 'remote', {'enabled': True, 'adapter': 'none'})[0] == 400, 'unknown adapter refused')
devices = []
try:
    check(owner('PUT', 'remote', {'enabled': True, 'adapter': adapter['id']})[0] == 204, 'turned on')
    wait(lambda r: r['listening'] == '%s:%d' % address)
    c = Pinned(address[0] + ':%d' % address[1])
    host = c.host + ':%d' % c.port
    check(c.seen == before['fingerprint'], 'the certificate is the one Core reports')
    check(ask(c, 'GET', 'state', token=OWNER)[0] == 401, "the owner's token does not work from the network")
    check(ask(c, 'GET', 'state')[0] == 401, 'no token, no access')
    c.close()
    status, local = owner('POST', 'devices', {'id': 'local-only', 'scopes': ['read']})
    c = Pinned(host)
    check(ask(c, 'GET', 'state', token=local['token'])[0] == 401, 'a local client does not work from the network')
    c.close()
    owner('DELETE', 'devices/local-only')

    check(owner('POST', 'remote/pairing', {'scopes': ['read', 'power']})[0] == 400, 'power cannot be given away')
    scopes = ['read', 'media', 'audio', 'apps', 'scripts']
    code = owner('POST', 'remote/pairing', {'scopes': scopes})[1]['code']
    check(pair(host, code, 'Middle', 'ab' * 32)[0] == 403, 'a proof for another certificate is refused')
    status, tablet = pair(host, code, 'Test tablet')
    check(status == 200 and tablet['scopes'] == scopes, 'paired with the code, and Core proved itself')
    devices.append(tablet['id'])
    c = Pinned(host, tablet['pin'])
    status, reply = ask(c, 'POST', 'pass', token=tablet['token'])
    c.close()
    check(status == 404 and reply['error'] == 'no_server', 'there is no Luma Server to give access to')
    check(pair(host, code, 'Again')[0] == 403, 'a code works once')
    code = owner('POST', 'remote/pairing', {'scopes': ['read']})[1]['code']
    for _ in range(5):
        pair(host, '0' * 12, 'Guess')
    check(pair(host, code, 'Late')[0] == 403, 'five wrong tries end a code')

    status, digits, asked = request(host, 'Tablet that asks')
    check(status == 200, 'a device can ask without a code')
    check(answer(host, asked, tablet['pin'], 0)[1]['status'] == 'waiting', 'nothing happens before somebody answers')
    check(answer(host, {'request': '0' * 64}, tablet['pin'], 0)[0] == 410, 'only the one that asked can fetch the answer')
    status, reply, _ = request(host, 'Second')
    check(status == 429 and reply['retry_in'] > 60, 'one question at a time')
    check(press('Allow') == digits, 'the PC shows the same six digits')
    status, given = answer(host, asked, tablet['pin'])
    check(status == 200 and given['scopes'] == ['read', 'apps', 'media', 'lighting', 'display', 'audio', 'sleep', 'assistant'], 'Allow pairs it')
    devices.append(given['id'])
    check(answer(host, asked, tablet['pin'], 0)[0] == 410, 'an answer is fetched once')
    c = Pinned(host, tablet['pin'])
    check(ask(c, 'GET', 'state', token=given['token'])[0] == 200, 'its token works')
    check(ask(c, 'POST', 'commands', {'op': 'system.shutdown', 'confirm': True}, given['token'])[0] == 403, 'shutting down is not part of it')
    check(ask(c, 'POST', 'commands', {'op': 'system.sleep'}, given['token'])[0] == 400, 'sleep has to be confirmed')
    check(ask(c, 'GET', 'icon/nothing', token=given['token'])[0] == 404, 'pictures only of what runs')
    check(ask(c, 'GET', 'art/steam-1/wide', token=given['token'])[0] == 404, 'and only of games Steam has')
    check(ask(c, 'DELETE', 'self', token=given['token'])[0] == 204, 'a device can remove itself')
    check(ask(c, 'GET', 'state', token=given['token'])[0] == 401, 'and is gone then')
    devices.remove(given['id'])
    c.close()
    status, digits, asked = request(host, 'Unwanted')
    press("Don't allow")
    check(answer(host, asked, tablet['pin'])[1] == {'status': 'failed', 'error': 'declined'}, "Don't allow refuses")
    check(request(host, 'Unwanted')[1]['retry_in'] > 20, 'and the next question has to wait')

    ear = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    ear.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ear.settimeout(15)
    try:
        ear.bind(('', before['port']))
        heard = ear.recv(200).decode()
    except OSError as e:
        heard = str(e)
    ear.close()
    check(heard == 'luma-core 1 ' + tablet['pin'], f'the PC says that it is awake ({heard[:40]})')

    c = Pinned(host, tablet['pin'])
    status, frame = ask(c, 'GET', 'state', token=tablet['token'])
    check(status == 200 and frame['state']['host']['wake']['mac'] == adapter['mac'], 'state, with the address to wake this PC')
    check(ask(c, 'GET', 'assistant', token=tablet['token'])[0] == 403, 'Luma AI needs its own scope')
    for path in 'settings', 'routines', 'remote':
        check(ask(c, 'GET', path, token=tablet['token'])[0] == 403, f'{path} stays with the owner')
    ops = {x['op']: x for x in ask(c, 'GET', 'commands', token=tablet['token'])[1]}
    check(ops['volume.set']['requires_value'] and ops['game.launch']['scope'] == 'apps', 'commands can be discovered')
    check(isinstance(ask(c, 'GET', 'games', token=tablet['token'])[1], list), 'games can be listed')
    check(ask(c, 'POST', 'commands', {'op': 'display.release'}, tablet['token'])[0] == 403, 'missing scope refused')
    check(ask(c, 'POST', 'commands', {'op': 'system.sleep', 'confirm': True}, tablet['token'])[0] == 403, 'no power from the network')
    check(ask(c, 'POST', 'commands', {'op': 'volume.set', 'value': 101}, tablet['token'])[0] == 400, 'values are checked')

    events = Events(host, tablet['pin'], tablet['token'])
    first = events.next()
    check(events.status == 101 and first['event'] == 'snapshot', 'events start with a snapshot')
    check(events.until('hardware.updated')['state']['hardware']['memory']['total'] > 0, 'measured hardware arrives')
    status, reply = ask(c, 'POST', 'commands', {'op': 'game.launch', 'id': 'steam-1'}, tablet['token'])
    check(reply['error'] == 'unknown_game', 'only installed games start')
    done = events.until('command.finished')
    check(done['data']['outcome']['execution'] == reply['execution'], 'the event names the same execution')
    status, reply = ask(c, 'POST', 'commands', {'op': 'script.run', 'id': 'ci-ok'}, tablet['token'])
    check(reply['status'] == ('ok' if 'ci-ok' in owner('GET', 'scripts')[1] else 'failed'), 'only approved scripts run')
    volume = frame['state']['volume']
    if volume:
        want = 40 if volume['level'] != 40 else 60
        status, reply = ask(c, 'POST', 'commands', {'op': 'volume.set', 'value': want}, tablet['token'])
        check(reply['result']['level'] == want, 'the volume Windows reports is the one asked for')
        ask(c, 'POST', 'commands', {'op': 'volume.set', 'value': volume['level']}, tablet['token'])
    else:
        print('--    no audio output here, volume not tried')
    check(owner('DELETE', 'devices/' + devices.pop())[0] == 204, 'a device can be removed')
    check(events.until('nothing') is None, 'removing a device cuts its connection')
    check(ask(c, 'GET', 'state', token=tablet['token'])[0] == 401, 'and its token')
    c.close()

    code = owner('POST', 'remote/pairing', {'scopes': ['read']})[1]['code']
    second = pair(host, code, 'Second')[1]
    devices.append(second['id'])
    events = Events(host, second['pin'], second['token'])
    events.next()
    check([d['name'] for d in owner('GET', 'remote')[1]['devices']] == ['Second'], 'paired devices are listed')
    owner('PUT', 'remote', {'enabled': False, 'adapter': adapter['id']})
    check(events.until('nothing') is None, 'turning it off cuts every connection')
    wait(lambda r: not r['listening'])
finally:
    for d in devices:
        owner('DELETE', 'devices/' + d)
    owner('PUT', 'remote', {'enabled': before['enabled'], 'adapter': before['adapter']})
print('Network access checks passed')
