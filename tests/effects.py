"""Runs HTML Lightscripts in Light Control's hub: sandbox, settings, events, screen colours, USB lights.
Also runs every effect in Documents/WhirlwindFX/Effects, if there are any, and lists what each one lacks.
Real lights and settings stay untouched. Run: python tests/effects.py   (about 30 s)"""
import glob, os, sys, time, base64, urllib.request, urllib.error
from fake_lights import *
os.environ['LIGHTCONTROL_TEST_USB'] = '1'
home = os.path.join(tmp, 'effects'); os.makedirs(home); n = 0
def check(what, ok, more=''):
    global n; print(('ok   ' if ok else 'FAIL ') + what, more); n += not ok
open(os.path.join(home, 'plain.html'), 'w').write('''<html><head><title>Plain &amp; simple</title><meta publisher="Test"/>
<meta property="tone" label="Tone" type="color" default="#ff0000"/><meta property="size" label="Size" type="number" min="1" max="10" default="5"/>
<meta property="mode" label="Mode" type="combobox" values="One,Two" default="Two"/><meta property="wild" type="boolean" default="1"/></head>
<body><canvas id="exCanvas" width="320" height="200"></canvas><script>
var c=document.getElementById('exCanvas').getContext('2d'),right='#0000ff',seen=tone+size+mode+wild,times=0;
function onCanvasApiEvent(e){if(e.sender==='T')right=e.event;}
function onsizeChanged(){if(size===7)right='#00ff00';}
setInterval(function(){times++;},100);
function draw(){requestAnimationFrame(draw);c.fillStyle=tone;c.fillRect(0,0,160,200);c.fillStyle=seen==='#ff00005Twotrue'&&times>1?right:'#000';c.fillRect(160,0,160,200);}
draw();</script></body></html>''')
open(os.path.join(home, 'nosy.html'), 'w').write('''<html><canvas id="exCanvas" width="320" height="200"></canvas><script>
var c=document.getElementById('exCanvas').getContext('2d'),bad=0,done=0;c.fillStyle='#00f';c.fillRect(0,0,320,200);
function out(){bad=1;}
fetch('http://127.0.0.1:%d/x').then(out,function(){done++;});
var i=new Image();i.onload=out;i.onerror=function(){done++;};i.src='http://127.0.0.1:%d/y.png';
fetch('file:///C:/Windows/win.ini').then(out,function(){done++;});
if(typeof RTCPeerConnection!=='undefined'&&RTCPeerConnection)bad=1;
try{if(window.chrome.webview.hostObjects.sync.x)bad=1;}catch(e){}
engine.vision;engine.getSensorValue;
function draw(){requestAnimationFrame(draw);c.fillStyle=bad?'#f00':done===3?'#0f0':'#00f';c.fillRect(0,0,320,200);}draw();</script></html>''' % (CONTROL + 200, CONTROL + 200))
open(os.path.join(home, 'hang.html'), 'w').write('<html><canvas id="exCanvas" width="320" height="200"></canvas><script>requestAnimationFrame(function(){for(;;);});</script></html>')
# A bright band across the middle, and below and above it the other way round: averaged over the height every segment would be the same.
open(os.path.join(home, 'band.html'), 'w').write('''<html><canvas id="exCanvas" width="320" height="200"></canvas><script>
var c=document.getElementById('exCanvas').getContext('2d');function r(a,b,y,h){c.fillStyle=a;c.fillRect(0,y,160,h);c.fillStyle=b;c.fillRect(160,y,160,h);}
function draw(){requestAnimationFrame(draw);r('#00f','#f00',0,200);r('#f00','#00f',60,80);}draw();</script></html>''')
# Copies the screen, as Adaptive Gaming does: green is its own colour.
open(os.path.join(home, 'copies.html'), 'w').write('''<html><canvas id="exCanvas" width="320" height="200"></canvas><script>
var c=document.getElementById('exCanvas').getContext('2d'),palette=['00FF00','00FF00','00FF00'];
function onCanvasApiEvent(e){if(e.event.indexOf('palette:')===0)palette=e.event.split(':').slice(1);}
function draw(){requestAnimationFrame(draw);for(var i=0;i<3;i++){c.fillStyle='#'+palette[i];c.fillRect(i*107,0,107,200);}}draw();</script></html>''')
# Takes a while to show something, as effects do that load or fade in.
open(os.path.join(home, 'late.html'), 'w').write('''<html><canvas id="exCanvas" width="320" height="200"></canvas><script>
var c=document.getElementById('exCanvas').getContext('2d'),from=Date.now();
function draw(){requestAnimationFrame(draw);c.fillStyle=Date.now()-from<1000?'#000':'#00f';c.fillRect(0,0,320,200);}draw();</script></html>''')
mine = glob.glob(os.path.expanduser('~/Documents/WhirlwindFX/Effects/*.html'))
for f in mine: open(os.path.join(home, os.path.basename(f)), 'wb').write(open(f, 'rb').read())
knocks = []
def door():
    s = socket.socket(); s.bind(('127.0.0.1', CONTROL + 200)); s.listen(5)
    while True: c, _ = s.accept(); knocks.append(c.recv(100)); c.close()
threading.Thread(target=door, daemon=True).start()
def frame(id, wait=8):
    end = time.time() + wait
    while time.time() < end:
        r = base64.b64decode(ask(op='effect.frame', id=id)['rgb'])
        if r: return [tuple(r[i:i + 3]) for i in range(0, len(r), 3)]
        time.sleep(.1)
    return []
def at(p, x, y=.5): return p[int(y * 39) * 64 + int(x * 63)] if p else None
def playing(): return ask(op='list')['game']['now'] # not the lights: they still show what came before for a moment
def near(p, q): return p is not None and all(abs(x - y) < 12 for x, y in zip(p, q))
def look(id): return next(d for d in ask(op='list')['devices'] if d['id'] == id)
def soon(f, wait=4):
    end = time.time() + wait
    while time.time() < end:
        if f(): return True
        time.sleep(.1)
    return False
def hold(path): # as a program that shares the file with nobody
    import ctypes; from ctypes import wintypes; k = ctypes.WinDLL('kernel32', use_last_error=True)
    k.CreateFileW.restype = wintypes.HANDLE; k.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]; k.CloseHandle.argtypes = [wintypes.HANDLE]
    for _ in range(50):
        h = k.CreateFileW(path, 0x80000000, 0, None, 3, 0, None)
        if h != wintypes.HANDLE(-1).value: return lambda: k.CloseHandle(h)
        time.sleep(.05)
    raise SystemExit('could not hold ' + path)
def show(): # what the engine knew, for a failure that only happens on the build machine
    print('lights.json:', open(store).read()[:3000]); log = os.path.expandvars(r'%LOCALAPPDATA%\GoveeDreamView\govee.log')
    if os.path.exists(log): print(*open(log, errors='replace').read().splitlines()[-25:], sep='\n')
p = start()
try:
    ask(op='list'); time.sleep(1); devices = ask(op='list')['devices']
    A = next(d['id'] for d in devices if d['id'].endswith(a.ip)); B = next(d['id'] for d in devices if d['id'].endswith(b.ip))
    all_ = {e['id']: e for e in ask(op='effects')['effects']}
    check('library lists the effects', 'plain.html' in all_ and all_['plain.html']['title'] == 'Plain & simple' and all_['plain.html']['by'] == 'Test')
    t = time.time(); f = frame('plain.html', 45); check('effect draws', near(at(f, .2), (255, 0, 0)), 'first picture after %.1f s' % (time.time() - t)); f or show()
    check('settings are typed as SignalRGB does, timers run', soon(lambda: near(at(frame('plain.html'), .8), (0, 0, 255))))
    ask(op='set', id=A, split=True); ask(op='set', id=A, effect='html:plain.html'); ask(op='set', id=B, split=False, area='right'); ask(op='set', id=B, effect='html:plain.html')
    check('light with segments shows both halves', soon(lambda: len(a.seg) == 10 and near(a.seg[0], (255, 0, 0)) and near(a.seg[9], (0, 0, 255))), a.seg[:1] + a.seg[-1:])
    check('plain light shows its side', soon(lambda: near(b.rgb, (0, 0, 255))), b.rgb)
    time.sleep(4); a.enters = a.dark = 0; a.log.clear(); ask(op='set', id=A, effect='html:late.html')
    check('from one effect to the next without a gap', soon(lambda: near(a.seg[0], (0, 0, 255)) and near(a.seg[9], (0, 0, 255)), 20) and a.dark == a.enters == 0 and set(a.log) == {'razer'}, (a.seg[:1], a.dark, a.enters, set(a.log)))
    ask(op='set', id=A, effect='html:plain.html'); check('and back', soon(lambda: near(a.seg[0], (255, 0, 0)), 20) and a.dark == a.enters == 0, (a.seg[:1], a.dark, a.enters))
    u = look('usb:test'); check('USB light is left alone at first', not u['own'] and u['online'])
    ask(op='set', id='usb:test', effect='html:plain.html'); check('USB light joins in', look('usb:test')['own'] and look('usb:test')['look']['effectName'] == 'Plain & simple')
    ask(op='effect.set', id='plain.html', values={'tone': '#00FF00', 'size': 7})
    check('a setting changes the running effect', soon(lambda: near(a.seg[0], (0, 255, 0)) and near(a.seg[9], (0, 255, 0))))
    ask(op='event', sender='T', event='#ffffff'); check('event arrives over the pipe', soon(lambda: near(a.seg[9], (255, 255, 255))))
    url = 'http://127.0.0.1:%d/canvas/event?sender=T&event=%%23ff00ff' % (CONTROL + 100)
    urllib.request.urlopen(urllib.request.Request(url, method='POST'), timeout=3); check('event arrives at the address SignalRGB add-ons use', soon(lambda: near(a.seg[9], (255, 0, 255))))
    try: urllib.request.urlopen(urllib.request.Request(url, method='POST', headers={'Origin': 'http://evil.example'}), timeout=3); ok = False
    except urllib.error.HTTPError as e: ok = e.code == 403
    check('a web page cannot send events', ok)
    ask(op='effect.preset', id='plain.html', name='Green', do='save'); ask(op='effect.defaults', id='plain.html'); back = soon(lambda: near(a.seg[0], (255, 0, 0)))
    r = ask(op='effect.preset', id='plain.html', name='Green', do='apply'); check('presets and defaults', back and r['presets'] == ['Green'] and soon(lambda: near(a.seg[0], (0, 255, 0))))
    check('favorite', ask(op='effect.favorite', id='plain.html', on=True)['favorite'])
    for bad in ({'tone': 'red'}, {'size': 'x'}, {'mode': 'Three'}, {'nope': 1}): check('rejects %s' % bad, 'error' in ask(op='effect.set', id='plain.html', values=bad))
    check('rejects unknown effects', 'error' in ask(op='set', id=A, effect='html:../x.html') and 'error' in ask(op='effect.info', id='..'))
    ask(op='set', id=A, place=[.5, 0, .5, 1]); check('place on the picture', soon(lambda: near(a.seg[0], (0, 255, 0)) and near(a.seg[9], a.seg[0]))); ask(op='set', id=A, place=None)
    ask(op='set', id=A, gain=[1, .5, 1]); check('colour matching', soon(lambda: near(a.seg[0], (0, 127, 0))), a.seg[:1]); ask(op='set', id=A, gain=None)
    v = lambda **q: next(x['value'] for x in ask(op='effect.info', id='plain.html', **q)['settings'] if x['key'] == 'tone')
    ask(op='set', id='usb:test', effect='html:plain.html'); shared = v(); r = ask(op='effect.set', id='plain.html', light=A, values={'tone': '#ffff00'})
    check('own settings for one light', r['own'] and v(light=A) == '#ffff00' and v() == v(light='usb:test') == shared and soon(lambda: near(a.seg[0], (255, 255, 0)), 8), (a.seg[:1], shared))
    r = ask(op='effect.defaults', id='plain.html', light=A); check('and back to the shared ones', not r['own'] and soon(lambda: near(a.seg[0], (0, 255, 0))), a.seg[:1])
    ask(op='match', color='#8040C0'); check('comparison colour on every moving light', soon(lambda: near(a.seg[0], (128, 64, 192)) and near(a.seg[-1], (128, 64, 192))) and ask(op='list')['match'] == '#8040C0', a.seg[:1])
    ask(op='set', id=A, vivid=0); check('colour strength', soon(lambda: max(a.seg[0]) - min(a.seg[0]) < 3), a.seg[:1])
    ask(op='set', id=A, vivid=100); ask(op='match'); check('and back to the effect', soon(lambda: near(a.seg[0], (0, 255, 0))), a.seg[:1])
    check('sandbox: no network, no files', soon(lambda: near(at(frame('nosy.html'), .5), (0, 255, 0)), 8) and not knocks, '%s %s' % (at(frame('nosy.html'), .5), knocks))
    ask(op='set', id=A, effect='html:band.html'); check('segments come from the middle of the picture', soon(lambda: near(a.seg[0], (255, 0, 0)) and near(a.seg[9], (0, 0, 255)), 8), a.seg[:1] + a.seg[-1:])
    open(store + '.grey', 'w').close(); ask(op='set', id=A, effect='html:copies.html'); time.sleep(4)
    check('a grey screen leaves an effect its own colours', near(a.seg[0], (0, 255, 0)) and near(a.seg[9], (0, 255, 0)), a.seg[:1] + a.seg[-1:])
    os.remove(store + '.grey'); check('a colourful one is copied', soon(lambda: near(a.seg[0], (255, 0, 0)) and near(a.seg[9], (0, 0, 255))), a.seg[:1] + a.seg[-1:])
    ask(op='set', id=A, effect='html:plain.html')
    m = ask(op='effect.info', id='nosy.html')['missing']; check('missing functions are named', 'engine.vision' in m and 'engine.getSensorValue' in m, m)
    k = ask(op='effect.info', id='plain.html')['frames']; time.sleep(2); k = (ask(op='effect.info', id='plain.html')['frames'] - k) / 2; check('steady pace', 22 < k < 36, '%.0f pictures a second' % k)
    ask(op='effect.frame', id='hang.html'); time.sleep(3); k = ask(op='effect.info', id='plain.html')['frames']; time.sleep(1); check('a hanging effect does not stop the others', ask(op='effect.info', id='plain.html')['frames'] - k > 15)
    ask(op='game', id='plain.html', on=True); ask(op='set', id=A, color='#102030'); ask(op='set', id=B, on=False); open(store + '.game', 'w').close()
    check('a game starts: its effect on the lights that are on', soon(lambda: playing() and a.stream and near(a.seg[0], (0, 255, 0)) and look(A)['look']['effect'] == 'html:plain.html') and b.on == 0 and look('usb:test')['look']['effectName'] == 'Plain & simple')
    os.remove(store + '.game'); check('it closes: back to before', soon(lambda: not playing() and a.rgb == (0x10, 0x20, 0x30) and not a.stream) and look(A)['look']['color'] == '#102030', a.rgb)
    ask(op='set', id=A, effect='html:plain.html'); ask(op='set', id=B, effect='html:plain.html')
    time.sleep(3); check('the others go on after it was closed', near(at(frame('plain.html'), .2), (0, 255, 0)))
    ask(op='set', id=B, color='#102030'); time.sleep(3); p.kill(); p.wait(); a.seg = [(0, 0, 0)]; a.enters = 0; p = start()
    check('after a restart the effect goes on, a plain light stays plain', soon(lambda: near(a.seg[0], (0, 255, 0)), 45) and look(A)['look']['effect'] == 'html:plain.html' and look(B)['look']['effect'] == '', (a.seg[:1], look(A)['look']['effect'], look(B)['look']['effect'])) # the browser starts anew, as slowly as at first
    check('and the lamp, still in the stream, does not begin anew', a.enters == 0, a.enters)
    if n: show()
    # A virus scanner has the files for a moment, while they are read at the start and while they are written.
    p.kill(); p.wait(); a.seg = [(0, 0, 0)]; free = [hold(store), hold(os.path.join(home, 'plain.html'))]; p = start(); time.sleep(2); free[0](); time.sleep(.5); free[1]()
    check('files that are taken at the start cost nothing', soon(lambda: near(a.seg[0], (0, 255, 0)), 45) and look(B)['look']['color'] == '#102030', (a.seg[:1], look(A)['look']['effect'], look(B)['look']['color']))
    free = hold(store); ask(op='set', id=A, color='#405060'); ask(op='set', id=A, name='Kept'); time.sleep(3); free(); time.sleep(4); p.kill(); p.wait(); p = start()
    check('nor when something is saved', look(A)['name'] == 'Kept' and json.load(open(store))['Devices'][0]['Look']['Color'] == '#405060', look(A))
    if n: show()
    ask(op='set', id=A, color='#FFFFFF'); ask(op='set', id=B, color='#FFFFFF'); ask(op='release', id='usb:test')
    check('USB light goes back to its own lighting', not look('usb:test')['own']); time.sleep(6)
    check('nothing runs when no light shows it', not ask(op='effect.info', id='plain.html')['running'])
    for path in mine:
        id = os.path.basename(path); s = set(frame(id, 15)); time.sleep(1); f2 = frame(id); i = ask(op='effect.info', id=id)
        check('yours: ' + i['title'], len(s) > 20 and i['error'] == '', '%d settings, %d colours, moves: %s, lacks: %s' % (len(i['settings']), len(s), set(f2) != s, i['missing'] or 'nothing'))
        if '--shots' in sys.argv:
            from PIL import Image
            im = Image.new('RGB', (64, 40)); im.putdata(f2); im.resize((640, 400), 3).save(os.path.join(os.path.dirname(__file__), '..', 'local', 'fx-' + id + '.png'))
finally: p.kill()
print('%d failed' % n); sys.exit(n > 0)
