"""Clicks through Luma's real lighting panel, off-screen, against the pretend lights.
Mouse messages go straight to Luma's window, so the desktop is not touched. Run: python tests/lights_ui.py"""
import ctypes, sys
from fake_lights import *
u = ctypes.WinDLL('user32'); u.FindWindowW.restype = u.FindWindowExW.restype = ctypes.c_void_p
u.PostMessageW.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_size_t, ctypes.c_ssize_t]
u.GetDpiForWindow.argtypes = [ctypes.c_void_p]; u.GetClientRect.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
root = os.path.abspath(os.path.join(os.path.dirname(__file__), '..')); luma = root + r'\local\shell\luma-shell.exe'
def panel(): return u.FindWindowW('LumaFlyout', None)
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
n = 0
def check(what, ok, got=''):
    global n; print(('ok   ' if ok else 'FAIL ') + what, '' if ok else got); n += not ok
hub = start(); ask(op='list'); time.sleep(1); ask(op='list')
shell = subprocess.Popen([luma, '--smoke', '40', '--lights', name, '--theme', root + r'\themes\graphite.json'])
try:
    time.sleep(2.5); u.PostMessageW(u.FindWindowW('LumaHub', None), 0x8000 + 21, 1, 0); time.sleep(1)
    check('panel opens on the lights page', panel() and height() == 56 + 120 + 58, height() if panel() else 'no window')
    click(145, 80); check('card power button', a.on == 1 and b.on == 0)
    click(320, 28); check('all lights off', a.on == b.on == 0)
    click(320, 28); check('all lights on', a.on == b.on == 1)
    click(60, 130); check('device page', height() == 506, height())
    a.log.clear(); drag(84, 60, *range(60, 300, 2)); check('brightness follows the drag, few commands', a.bri > 85 and 2 <= a.log.count('brightness') <= 25, (a.bri, a.log))
    drag(214, 30, 187, 243); r, g, bl = a.rgb; check('hue slider gives blue', bl == max(r, g, bl) and bl > 200, a.rgb)
    drag(300, 40, 24); check('warm white', a.k == 2000 or a.k == 2100, a.k)
    click(77, 348); check('swatch', a.rgb == (0xFF, 0x6B, 0x5E) and a.k == 0, a.rgb)
    click(173, 118, .9); L = lambda: ask(op='list')['devices'][0]
    check('DreamView chip', L()['look']['ambient'] and a.rgb != (0xFF, 0x6B, 0x5E), L())
    click(100, 218); check('part of the screen', L()['area'] == 'left', L()['area'])
    click(173, 152); click(29, 222); click(77, 222); check('effect with own colors', L()['look']['effect'] == 'wave' and L()['look']['palette'] == ['#FF3B30', '#FF6B5E'], L()['look'])
    drag(324, 60, 200, 330); check('speed', L()['look']['speed'] == 100, L()['look']['speed'])
    click(65, 118); click(77, 348, .5); check('back to a plain color', L()['look']['effect'] == '' and a.rgb == (0xFF, 0x6B, 0x5E), (L()['look'], a.rgb))
    click(100, 422); type_('\b' * 20 + 'Desk'); click(319, 422)
    check('renamed', ask(op='list')['devices'][0]['name'] == 'Desk', ask(op='list')['devices'][0]['name'])
    click(147, 468); check('icon', ask(op='list')['devices'][0]['icon'] == 'desk')
    click(26, 28); check('back to the lights', height() == 234, height())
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
    hub.kill(); hub.wait(); time.sleep(4); click(26, 28); check('Light Control gone: says so', height() == 196, height())
    check('Luma still running', shell.poll() is None)
    u.PostMessageW(u.FindWindowW('LumaHub', None), 0x10, 0, 0); check('clean exit', shell.wait(5) == 0)
finally: hub.kill(); shell.kill()
print('%d failed' % n); sys.exit(n > 0)
