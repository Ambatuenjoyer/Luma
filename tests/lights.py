"""Drives Light Control's hub over its real pipe against two fake Govee lights on loopback.
Never touches real lights, the tray app or its settings. Run: python tests/lights.py"""
import json, os, sys, time
from fake_lights import *
p = start(); n = 0
def check(what, ok):
    global n; print(('ok   ' if ok else 'FAIL ') + what); n += not ok
try:
    ask(op='list'); time.sleep(1)
    r = ask(op='list'); d = [x for x in r['devices'] if not x['usb']]
    check('both lights found with their real state', len(d) == 2 and all(x['online'] and not x['look']['on'] and x['look']['brightness'] == 40 for x in d) and d[0]['look']['color'] == '#010203')
    A, B = d[0]['id'], d[1]['id']
    ask(op='set', id=A, color='#FF8000'); time.sleep(.2)
    check('color turns the light on', a.on == 1 and a.rgb == (255, 128, 0) and a.k == 0)
    a.log.clear(); ask(op='set', id=A, brightness=70); time.sleep(.2)
    check('brightness sends only brightness', a.log == ['brightness'] and a.bri == 70)
    ask(op='set', id=B, kelvin=2700); time.sleep(.2)
    check('white temperature', b.on == 1 and b.k == 2700)
    r = ask(op='scene.save', name='Evening'); s = r['scene']
    check('scene saved and active', r['scenes'][0]['name'] == 'Evening' and not r['dirty'])
    r = ask(op='all', on=False); time.sleep(.2)
    check('all off, scene marked changed', a.on == b.on == 0 and r['dirty'])
    r = ask(op='scene.apply', id=s); time.sleep(.2)
    check('scene restores both lights', a.on and a.rgb == (255, 128, 0) and a.bri == 70 and b.k == 2700 and not r['dirty'])
    ask(op='set', id=A, color='#0000FF'); ask(op='scene.update', id=s); ask(op='set', id=A, color='#FFFFFF')
    ask(op='scene.apply', id=s); time.sleep(.2)
    check('edited scene keeps the change', a.rgb == (0, 0, 255))
    ask(op='set', id=A, name='Desk lamp', icon='desk'); ask(op='scene.rename', id=s, name='Night')
    a.on, a.bri = 1, 33; time.sleep(4); ask(op='list'); time.sleep(1)
    check('change made elsewhere is picked up', ask(op='list')['devices'][0]['look']['brightness'] == 33)
    # An automation of Home Assistant gets in between, and has been ended since.
    ask(op='set', id=A, color='#102030', brightness=60); time.sleep(.2); a.bri, a.rgb = 5, (9, 9, 9)
    ask(op='again', id=A); time.sleep(.3)
    check('a light gets once more what was chosen by hand', a.on == 1 and a.bri == 60 and a.rgb == (16, 32, 48))
    ask(op='set', id=A, on=False); time.sleep(.2); a.on = 1; ask(op='again', id=A); time.sleep(.2)
    check('also when that was off', a.on == 0)
    # DreamView: one light with segments on the left of the screen, one plain light on the right.
    ask(op='set', id=A, split=True, area='left'); ask(op='set', id=B, split=False, area='right')
    ask(op='set', id=A, ambient=True); ask(op='set', id=B, ambient=True); time.sleep(1)
    check('segment light shows the left of the screen', a.stream and len(a.seg) == 10 and all(r > 150 and b_ < 60 for r, g, b_ in a.seg), )
    check('plain light shows the right of the screen', b.rgb[2] > 150 and b.rgb[0] < 60)
    check('both report DreamView', all(x['look']['ambient'] for x in ask(op='list')['devices'] if not x['usb']))
    r = ask(op='scene.save', name='Film'); film = r['scene']
    ask(op='set', id=A, color='#00FF00'); time.sleep(.4)
    check('a color ends DreamView', not a.stream and a.rgb == (0, 255, 0))
    b.log.clear(); ask(op='set', id=B, effect='wave', palette=['#FF0000', '#0000FF'], speed=100); time.sleep(2.2)
    check('effect moves, about 8 commands a second', 8 <= b.log.count('colorwc') <= 24)
    ask(op='set', id=A, effect='wave', palette=['#FF0000', '#0000FF']); time.sleep(.5)
    check('wave differs along the segments', len(set(a.seg)) > 4)
    ask(op='set', id=A, on=False); time.sleep(.4); n0 = len(a.log); time.sleep(.4)
    check('off stops the stream', a.on == 0 and not a.stream and len(a.log) == n0)
    ask(op='scene.apply', id=film); time.sleep(.8)
    check('scene brings DreamView back', a.on and a.stream and a.seg[0][0] > 150 and b.rgb[2] > 150)
    # Somebody else at a light that shows an effect: Alexa, Home Assistant, the Govee app.
    def other(light, cmd, data): light.s.sendto(json.dumps({'msg': {'cmd': cmd, 'data': data}}).encode(), (light.ip, CONTROL))
    def look(id): return next(x['look'] for x in ask(op='list')['devices'] if x['id'] == id)
    def soon(f, wait=20):
        end = time.time() + wait
        while time.time() < end:
            if f(): return True
            time.sleep(1)
        return False
    ask(op='set', id=A, color='#00FF00'); time.sleep(1); a.enters = 0; a.log.clear()
    ask(op='set', id=A, effect='wave', palette=['#FF0000', '#0000FF']); ask(op='set', id=B, effect='wave', palette=['#FF0000', '#0000FF']); time.sleep(25)
    check('the stream begins once', a.enters == 1 and a.log.count('turn') == 1)
    check('left alone, an effect goes on', a.stream and look(A)['effect'] == look(B)['effect'] == 'wave')
    other(a, 'colorwc', {'color': {'r': 9, 'g': 200, 'b': 9}, 'colorTemInKelvin': 0}); other(b, 'turn', {'value': 0})
    check('a color from elsewhere ends the effect', soon(lambda: look(A)['effect'] == '') and look(A)['color'] == '#09C809' and look(A)['on'] and not a.stream)
    n0 = a.log.count('razer'); time.sleep(3); check('and is not painted over', a.rgb == (9, 200, 9) and a.log.count('razer') == n0)
    check('switched off elsewhere stays off', soon(lambda: not look(B)['on']) and b.on == 0)
    ask(op='set', id=A, effect='wave'); time.sleep(.6); check('until an effect is started again', a.stream and look(A)['effect'] == 'wave')
    time.sleep(12); a.stream = False; check('a scene from the Govee app counts too', soon(lambda: look(A)['effect'] == ''))
    ask(op='scene.apply', id=film); time.sleep(.8)
    # Editing one light inside a scene.
    ask(op='scene.open', id=film); r = ask(op='scene.light', id=film, light=A, color='#123456'); time.sleep(.4)
    check('edit in the active scene shows in the room', r['open'][A]['color'] == '#123456' and a.rgb == (0x12, 0x34, 0x56))
    ask(op='scene.apply', id=s); time.sleep(.4); ask(op='scene.light', id=film, light=A, brightness=11); time.sleep(.3)
    check('edit in another scene leaves the room alone', a.bri != 11 and ask(op='list')['open'][A]['brightness'] == 11)
    r = ask(op='scene.light', id=film, light=B, **{'in': False}); check('light taken out of a scene', list(r['open']) == [A])
    ask(op='scene.delete', id=film)
    for bad in (b'{"op":"set","id":"%s","effect":"boom"}' % A.encode(), b'{"op":"set","id":"%s","palette":["red"]}' % A.encode(), b'{"op":"set","id":"%s","area":"x"}' % A.encode(), b'nonsense', b'[]', b'{}', b'{"op":"set","id":"x","on":true}', b'{"op":"set","id":"%s","color":"red"}' % A.encode(), b'{"op":"set","id":"%s","brightness":"lots"}' % A.encode()):
        check('rejects ' + bad.decode()[:40], 'error' in ask(raw=bad))
    silent = open(r'\\.\pipe\%s' % name, 'r+b', buffering=0)
    t = time.time(); ask(op='list'); check('a silent client does not block others', time.time() - t < 1); silent.close()
    p.kill(); p.wait(); p = start(); r = ask(op='list')
    check('names and scenes survive a restart', r['devices'][0]['name'] == 'Desk lamp' and r['scenes'][0]['name'] == 'Night')
    r = ask(op='remove', id=A)
    check('remove light from active list', A not in [x['id'] for x in r['devices']] and r['removed'][0]['id'] == A)
    check('removed light ignores commands', 'error' in ask(op='set', id=A, on=True))
    check('removed light leaves saved scenes', A not in ask(op='scene.open', id=s)['open'])
    p.kill(); p.wait(); p = start()
    r = ask(op='scan')
    check('restart and scan respect removal', A not in [x['id'] for x in r['devices']])
    r = ask(op='restore', id=A)
    check('restore only selected light', r['removed'] == [] and sum(x['id'] == A for x in r['devices']) == 1)
    check('scene deleted', ask(op='scene.delete', id=s)['scenes'] == [])
    # A light nobody has seen before: whether it takes colours along its length shows with its first effect.
    p.kill(); p.wait(); os.remove(store); b.takes = False; b.log.clear(); p = start(); ask(op='list'); time.sleep(1)
    def one(id): return next(x for x in ask(op='list')['devices'] if x['id'] == id)
    ask(op='set', id=A, effect='wave', segments=12); ask(op='set', id=B, effect='wave')
    check('a new light keeps its segments when it takes them', soon(lambda: a.stream and len(a.seg) == 12) and one(A)['split'] and one(A)['segments'] == 12)
    check('and shows one colour when it does not', soon(lambda: not one(B)['split'], 40) and one(B)['look']['effect'] == 'wave' and soon(lambda: b.log.count('colorwc') > 5))
    check('the other one stays as it is', one(A)['split'] and a.stream)
finally: p.kill()
print('%d failed' % n); sys.exit(n > 0)
