"""Two pretend Govee lights on loopback and a private Light Control hub for them. Used by the light tests."""
import base64, json, os, socket, subprocess, tempfile, threading, time
exe = os.environ.get('LIGHTCONTROL') or os.path.join(os.path.dirname(__file__), '..', 'local', 'lightcontrol', 'Light Control.exe')
name = 'LightControl.test%d' % os.getpid()
CONTROL, REPLY = 14003, 14002

class Fake:
    def __init__(self, ip):
        self.ip, self.on, self.bri, self.rgb, self.k, self.log = ip, 0, 40, (1, 2, 3), 0, []
        self.stream, self.seg, self.takes = False, [], True # takes: colours along its length
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); self.s.bind((ip, CONTROL))
        self.enters, self.dark = 0, 0 # how often the stream began, and how many pictures were black
        threading.Thread(target=self.run, daemon=True).start()
    def run(self):
        while True:
            data, who = self.s.recvfrom(4096)
            m = json.loads(data)['msg']; c, d = m['cmd'], m['data']
            if c == 'turn': self.on = d['value']
            elif c == 'brightness': self.bri = d['value']
            elif c == 'colorwc': self.rgb, self.k = tuple(d['color'][x] for x in 'rgb'), d['colorTemInKelvin']; self.stream = False # as measured on an H61B5
            elif c == 'razer':
                p = base64.b64decode(d['pt'])
                if p[3] == 0xB1: self.stream = p[4] == 1 and self.takes; self.enters += p[4]
                elif p[3] == 0xB0: self.seg = [tuple(p[6 + i * 3:9 + i * 3]) for i in range(p[5])]; self.dark += max(max(s) for s in self.seg) < 8
            elif c == 'status': self.s.sendto(json.dumps({'msg': {'cmd': 'status', 'data': {'onOff': self.on, 'brightness': self.bri, 'pt': 'uwABsgEJ' if self.stream else 'uwABsgAI'}}}).encode(), ('127.0.0.1', REPLY)); continue
            if c != 'devStatus': self.log.append(c); continue
            r = {'msg': {'cmd': 'devStatus', 'data': {'onOff': self.on, 'brightness': self.bri, 'color': dict(zip('rgb', self.rgb)), 'colorTemInKelvin': self.k}}}
            self.s.sendto(json.dumps(r).encode(), ('127.0.0.1', REPLY))

hub = None
def ask(raw=None, **q):
    end = time.time() + 20 # a build machine may scan the fresh program for seconds before it runs
    while time.time() < end:
        try:
            with open(r'\\.\pipe\%s' % name, 'r+b', buffering=0) as p:
                p.write(raw if raw is not None else json.dumps(q).encode())
                return json.loads(p.read(65536))
        except OSError: time.sleep(.05)
    raise SystemExit('pipe never answered, ' + ('the hub still runs' if hub.poll() is None else 'the hub ended with %d' % hub.returncode))

a, b = Fake('127.0.0.2'), Fake('127.0.0.3')
tmp = tempfile.mkdtemp(); store = os.path.join(tmp, 'lights.json')
def start():
    global hub
    hub = subprocess.Popen([exe, '--hub', name, store, str(CONTROL), str(REPLY), a.ip, b.ip])
    return hub
