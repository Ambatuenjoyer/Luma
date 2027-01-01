"""The lamps on the network, shared with Luma Server: nothing may be sent to them before Luma Core says so.
Against two fake Govee lights on loopback, with this test in Core's place. Run: python tests/lamps.py   (about 90 s)"""
import os, sys, time
from fake_lights import *
os.environ['LIGHTCONTROL_TEST_SHARED'] = '1'
home = os.path.join(tmp, 'effects'); os.makedirs(home); n = 0
open(os.path.join(home, 'plain.html'), 'w').write('''<html><head><title>Plain</title><meta property="tone" label="Tone" type="color" default="#ff0000"/></head>
<body><canvas id="exCanvas" width="320" height="200"></canvas><script>
var c=document.getElementById('exCanvas').getContext('2d');function draw(){requestAnimationFrame(draw);c.fillStyle=tone;c.fillRect(0,0,320,200);}draw();</script></body></html>''')
open(os.path.join(home, 'loud.html'), 'w').write('<html><canvas id="exCanvas"></canvas><script>engine.audio.level;</script></html>')
def check(what, ok):
    global n; print(('ok   ' if ok else 'FAIL ') + what, flush=True); n += not ok
def soon(f, wait=15):
    end = time.time() + wait
    while time.time() < end:
        if f(): return True
        time.sleep(.1)
    return False
def sent(light): return [c for c in light.log if c != 'status']
def look(id): return next(x['look'] for x in ask(op='list')['devices'] if x['id'] == id)
def plan(id): return next(x for x in ask(op='lamps.plan')['lamps'] if x['id'] == id)
p = start()
try:
    ask(op='list'); time.sleep(1)
    A, B = [x['id'] for x in ask(op='list')['devices'] if not x['usb']]
    ask(op='set', id=A, color='#FF8000'); ask(op='set', id=A, brightness=70); time.sleep(3)
    check('nothing is sent before Core has asked the server', sent(a) == [] == sent(b))
    check('what was set meanwhile is shown', look(A)['color'] == '#FF8000' and look(A)['brightness'] == 70 and look(A)['on'])
    ask(op='lamps.take', leased=False)
    check('and sent once the lamps are ours', soon(lambda: a.on == 1 and a.rgb == (255, 128, 0) and a.bri == 70))
    ask(op='set', id=A, effect='wave', palette=['#FF0000', '#0000FF']); ask(op='set', id=B, effect='wave')
    check('effects run as usual', soon(lambda: a.stream and b.stream and a.seg and b.seg))
    time.sleep(2.5) # until it is written down
    effects = {e['id']: e for e in ask(op='lamps.plan')['effects']}
    check('the plan for the server', plan(A)['look']['effect'] == 'wave' and plan(A)['segments'] == 10 and plan(A)['ip'] == a.ip and os.path.exists(effects['html:plain.html']['path']))
    check('with the settings of an effect', effects['html:plain.html']['settings'][0]['value'] == '#ff0000' and effects['html:plain.html']['only_pc'] == '')
    check('and what only works here', 'sound' in effects['html:loud.html']['only_pc'])

    # The server has gone on meanwhile, as the lamps see it: they still take the stream.
    p.kill(); p.wait(); a.log.clear(); b.log.clear(); a.enters = b.enters = 0; p = start(); ask(op='list'); time.sleep(4)
    check('after a start nothing is sent either', sent(a) == [] == sent(b))
    check('though the effects are known', look(A)['effect'] == 'wave' and plan(B)['look']['effect'] == 'wave')
    ask(op='set', id=B, brightness=55)
    def set_(**more): return dict({'on': True, 'brightness': 30, 'color': '#FFFFFF', 'kelvin': 0, 'effect': '', 'palette': [], 'speed': 40.0}, **more)
    ask(op='lamps.take', leased=True, changed=[{'id': A, 'look': set_(effect='html:plain.html'), 'own': {'tone': '#00ff00'}}, {'id': B, 'look': set_(), 'own': None}])
    check('what was set at the server goes on here', soon(lambda: a.seg and a.seg[0] == (0, 255, 0) and a.bri == 30, 45))
    check('without beginning the stream again', a.enters == 0 and 'turn' not in a.log)
    check('what was set here meanwhile wins', soon(lambda: b.bri == 55) and look(B)['effect'] == 'wave')
    check('its own settings came along', next(e for e in ask(op='lamps.plan')['effects'] if e['id'] == 'html:plain.html')['own'] == {A: {'tone': '#00ff00'}})
    def silent(light):
        before = len(light.log); time.sleep(1); return len(light.log) == before
    check('when Core falls silent the lamps are left to the server', soon(lambda: silent(a) and silent(b), 30) and a.stream)
    time.sleep(22); check('for as long as it is', silent(a))
    ask(op='set', id=A, brightness=44)
    check('until somebody sets a lamp here', soon(lambda: a.bri == 44) and not silent(a))
    time.sleep(2.5); p.kill(); p.wait(); a.log.clear(); p = start(); ask(op='list'); time.sleep(8)
    check('without Core the lamps wait', sent(a) == [])
    check('but not for ever', soon(lambda: 'razer' in a.log, 25))
finally: p.kill()
print('%d failed' % n); sys.exit(n > 0)
