"""Clicks through Luma's real lighting panel, off-screen, against the pretend lights.
Mouse messages go straight to Luma's window, so the desktop is not touched. Run: python tests/lights_ui.py"""
import ctypes, sys
from fake_lights import *
u = ctypes.WinDLL('user32'); u.FindWindowW.restype = u.FindWindowExW.restype = ctypes.c_void_p
u.PostMessageW.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_size_t, ctypes.c_ssize_t]
u.GetDpiForWindow.argtypes = [ctypes.c_void_p]; u.GetClientRect.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
root = os.path.abspath(os.path.join(os.path.dirname(__file__), '..')); luma = root + r'\local\shell\luma-shell.exe'
u.FindWindowExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p]; u.GetWindowThreadProcessId.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
def own(cls): # Only windows of the copy under test: the Luma in daily use has the same ones.
    w, pid = None, ctypes.c_ulong()
    while w := u.FindWindowExW(None, w, cls, None):
        u.GetWindowThreadProcessId(w, ctypes.byref(pid))
        if pid.value == shell.pid: return w
def panel(): return own('LumaFlyout') or sys.exit('FAIL the panel under test is closed')
def xy(x, y):
    s = u.GetDpiForWindow(panel()) / 96; return int((y + 10) * s) << 16 | int((x + 10) * s) # 10 = glass around the cards
def click(x, y, wait=.35):
    u.PostMessageW(panel(), 0x201, 1, xy(x, y)); u.PostMessageW(panel(), 0x202, 0, xy(x, y)); time.sleep(wait)
def drag(y, *xs):
    u.PostMessageW(panel(), 0x201, 1, xy(xs[0], y))
    for x in xs[1:]: u.PostMessageW(panel(), 0x200, 1, xy(x, y)); time.sleep(.012)
    u.PostMessageW(panel(), 0x202, 0, xy(xs[-1], y)); time.sleep(.4)
def type_(t):
    for c in t: u.PostMessageW(panel(), 0x102, ord(c), 0)
    time.sleep(.1)
def height():
    r = (ctypes.c_long * 4)(); u.GetClientRect(panel(), r); return round(r[3] * 96 / u.GetDpiForWindow(panel())) - 20
def near_(p, q): return all(abs(x - y) < 12 for x, y in zip(p, q))
def wait_for(what, seconds):
    end = time.time() + seconds
    while not what() and time.time() < end: time.sleep(.1)
n = 0
def check(what, ok, got=''):
    global n; print(('ok   ' if ok else 'FAIL ') + what, '' if ok else got); n += not ok
def settings():
    click(100, 56 + 120 + 88 + 29, .8); check('settings page', height() == 56 + 3 * 50 + 10, height())
    click(100, 177, .8); check('a page of settings opens', height() == 56 + 6 * 50 + 10, height())
    click(316, 125, .8); steel = next(s['value'] for s in ask(op='setup', id='more')['settings'] if s['key'] == 'steel')
    check('a switch there reaches the engine, and the page tells it', steel is False and height() == 56 + 44 + 6 * 50 + 10, (steel, height()))
    click(26, 28); click(26, 28); check('back to the lights', height() == 322, height())
def menu(): # Luma's own settings, from the button in the top bar.
    u.PostMessageW(own('LumaHub'), 0x8000 + 21, 11, 0); time.sleep(1.5); check('Luma settings open', height() == 56 + 8 * 50 + 10, height())
    click(100, 77, .8); check('its Lighting row opens the light settings', height() == 56 + 44 + 3 * 50 + 10, height()) # 44: the note about the switch changed before
    click(26, 28, .6); check('and leads back', height() == 56 + 8 * 50 + 10, height())
    click(100, 327, .8); check('weather opens there', height() != 56 + 8 * 50 + 10, height()); click(26, 28, .6); check('and leads back too', height() == 56 + 8 * 50 + 10, height())
os.makedirs(os.path.join(tmp, 'effects')); open(os.path.join(tmp, 'effects', 'flat.html'), 'w').write('''<title>Flat</title><meta property="tone" label="Tone" type="color" default="#ff0000"/>
<meta property="dim" label="Dim" type="number" min="0" max="100" default="100"/><canvas id="exCanvas" width="320" height="200"></canvas><script>var c=document.getElementById('exCanvas').getContext('2d');
(function f(){requestAnimationFrame(f);c.globalAlpha=1;c.fillStyle='#000';c.fillRect(0,0,320,200);c.globalAlpha=dim/100;c.fillStyle=tone;c.fillRect(0,0,320,200);})();</script>''')
hub = start(); ask(op='list'); time.sleep(1); ask(op='list')
shell = subprocess.Popen([luma, '--smoke', '55', '--lights', name, '--theme', root + r'\themes\graphite.json'])
try:
    # A busy machine takes longer to start Luma, to answer with the lights and to finish the opening animation.
    wait_for(lambda: own('LumaHub'), 20); time.sleep(2.5)
    u.PostMessageW(own('LumaHub'), 0x8000 + 21, 1, 0)
    wait_for(lambda: own('LumaFlyout') and height() == 56 + 120 + 146, 10)
    check('panel opens on the lights page', panel() and height() == 56 + 120 + 146, height() if panel() else 'no window')
    if '--removal' in sys.argv:
        original = ask(op='list')['devices'][0]['id']
        click(60, 130)
        check('device page has room for removal', height() == 548, height())
        click(140, 512)
        check('remove requires confirmation', not ask(op='list')['removed'])
        click(140, 512, .8)
        r = ask(op='list')
        check('only the selected device is removed', len(r['devices']) == 1 and r['removed'][0]['id'] == original)
        click(155, 340)
        click(275, 70, .8)
        r = ask(op='list')
        check('restore from removed lights', len(r['devices']) == 2 and not r['removed'])
        time.sleep(1); settings(); menu()
        u.PostMessageW(own('LumaHub'), 0x10, 0, 0)
        check('clean exit', shell.wait(5) == 0)
        sys.exit(n > 0)
    settings()
    click(145, 80); check('card power button', a.on == 1 and b.on == 0)
    click(320, 28); check('all lights off', a.on == b.on == 0)
    click(320, 28); check('all lights on', a.on == b.on == 1)
    click(60, 130); check('device page', height() == 548, height())
    a.log.clear(); drag(84, 60, *range(60, 300, 2)); check('brightness follows the drag, few commands', a.bri > 85 and 2 <= a.log.count('brightness') <= 25, (a.bri, a.log))
    drag(214, 30, 187, 243); r, g, bl = a.rgb; check('hue slider gives blue', bl == max(r, g, bl) and bl > 200, a.rgb)
    drag(300, 40, 24); check('warm white', a.k == 2000 or a.k == 2100, a.k)
    click(77, 348); check('swatch', a.rgb == (0xFF, 0x6B, 0x5E) and a.k == 0, a.rgb)
    click(133, 118, .9); L = lambda: ask(op='list')['devices'][0]
    check('DreamView chip', L()['look']['ambient'] and a.rgb != (0xFF, 0x6B, 0x5E), L())
    click(100, 218); check('part of the screen', L()['area'] == 'left', L()['area'])
    click(50, 152); click(29, 222); click(77, 222); check('effect with own colors', L()['look']['effect'] == 'wave' and L()['look']['palette'] == ['#FF3B30', '#FF6B5E'], L()['look'])
    drag(324, 60, 200, 330); check('speed', L()['look']['speed'] == 100, L()['look']['speed'])
    click(65, 118); click(77, 348, .5); check('back to a plain color', L()['look']['effect'] == '' and a.rgb == (0xFF, 0x6B, 0x5E), (L()['look'], a.rgb))
    click(100, 422); type_('\b' * 20 + 'Desk'); click(319, 422)
    check('renamed', ask(op='list')['devices'][0]['name'] == 'Desk', ask(op='list')['devices'][0]['name'])
    click(147, 468); check('icon', ask(op='list')['devices'][0]['icon'] == 'desk')
    click(26, 28); check('back to the lights', height() == 322, height())
    click(100, 56 + 120 + 28); check('scenes page', height() == 174, height())
    click(150, 56 + 56 + 30, .8); r = ask(op='list'); check('new scene opens for naming', len(r['scenes']) == 1 and height() == 368, (r['scenes'], height()))
    type_('\b' * 20 + 'Movie night'); click(319, 96); check('scene named', ask(op='list')['scenes'][0]['name'] == 'Movie night')
    click(100, 147); check('light inside the scene opens', height() == 390, height())
    click(222, 348); S = lambda: ask(op='list')['open'][ask(op='list')['devices'][0]['id']]
    check('scene light changed, room follows', S()['color'] == '#25B7EF' and a.rgb == (0x25, 0xB7, 0xEF), (S(), a.rgb))
    click(77, 348); click(26, 28); check('back to the scene', height() == 368, height())
    click(316, 193); check('second light taken out', len(ask(op='list')['open']) == 1); click(316, 193); check('and put back', len(ask(op='list')['open']) == 2)
    ask(op='all', on=False); time.sleep(.3); check('(lights off again)', a.on == 0)
    click(26, 28); click(100, 76); check('scene applied by click', a.on == b.on == 1 and a.rgb == (0xFF, 0x6B, 0x5E), (a.on, b.on, a.rgb))
    ask(op='set', id=ask(op='list')['devices'][1]['id'], color='#00FF00'); click(316, 76); click(150, 291); ask(op='all', on=False); click(26, 28); click(100, 76)
    check('scene replaced with the changed room', b.rgb == (0, 255, 0), b.rgb)
    click(316, 76); click(150, 337); check('delete asks first', len(ask(op='list')['scenes']) == 1)
    click(150, 337); check('scene deleted', ask(op='list')['scenes'] == [])
    click(26, 28); a.rgb = b.rgb = (9, 9, 9); click(100, 56 + 120 + 72, .8); check('effects page', height() == 82 + 48 + 62, height())
    click(100, 104, 2.5); check('effect on every light that is on', a.rgb == b.rgb == (255, 0, 0), (a.rgb, b.rgb))
    click(282, 104); check('star', ask(op='effects')['effects'][0]['favorite'])
    click(320, 104, .8); check('its settings', height() == 56 + 100 + 108, height())
    drag(87, 24, 100, 235); drag(137, 324, 200, 174); time.sleep(.6); check('sliders change the running effect', a.rgb[2] > 90 and a.rgb[0] < 30 and a.rgb[2] < 180, a.rgb)
    click(316, 182, .5); g = ask(op='list')['game']; check('shown while a game runs', g['on'] and g['effect'] == 'flat.html', g); click(170, 231, 1); check('back to its own settings', a.rgb == (255, 0, 0), a.rgb)
    click(26, 28); click(26, 28); check('back to the lights again', height() == 322, height())
    click(60, 130); check('light shows the effect', height() == 548); click(90, 262, .8); check('its settings from the light', height() == 56 + 100 + 82, height())
    drag(111, 24, 100, 235); time.sleep(2.5); check('changes only this light', a.rgb[2] > 200 and a.rgb[0] < 80 and b.rgb == (255, 0, 0), (a.rgb, b.rgb))
    click(170, 205, 1.5); check('shared settings again', a.rgb == (255, 0, 0), a.rgb); click(26, 28, .7)
    click(170, 304, 1); check('match page: white on the lights', height() == 408 and near_(a.rgb, (255, 255, 255)) and near_(b.rgb, (255, 255, 255)), (height(), a.rgb, b.rgb))
    drag(209, 324, 250, 173); check('green turned down on this light only', near_(a.rgb, (255, 127, 255)) and near_(b.rgb, (255, 255, 255)), (a.rgb, b.rgb))
    click(170, 375, .7); check('start over', near_(a.rgb, (255, 255, 255)), a.rgb); click(26, 28, .7); check('back shows the effect', height() == 548 and a.rgb == (255, 0, 0), (height(), a.rgb)); click(215, 152, .8); check('Effects button on the light', height() == 192, height()); click(26, 28); click(65, 118); click(77, 348, .5); check('and leaves it for a color', a.rgb == (0xFF, 0x6B, 0x5E) and b.rgb == (255, 0, 0), (a.rgb, b.rgb))
    click(26, 28); hub.kill(); hub.wait(); time.sleep(4); check('Light Control gone: says so', height() == 196, height())
    check('Luma still running', shell.poll() is None)
    u.PostMessageW(own('LumaHub'), 0x10, 0, 0); check('clean exit', shell.wait(5) == 0)
finally: hub.kill(); shell.kill()
print('%d failed' % n); sys.exit(n > 0)
