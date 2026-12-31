"""Turns GIFs into pictures for the keyboard's screen and looks at the dots. Needs no keyboard.
Run: python tests/oled.py"""
import os, subprocess, sys, tempfile
exe = os.environ.get('LIGHTCONTROL') or os.path.join(os.path.dirname(__file__), '..', 'local', 'agent', 'luma-agent.exe')
runner = os.environ.get('LIGHTCONTROL_RUNNER', '').split() # mono, away from Windows
tmp = tempfile.mkdtemp(); n = 0
def check(what, ok):
    global n; print(('ok   ' if ok else 'FAIL ') + what); n += not ok

def gif(w, h, frames):
    """frames: (hundredths of a second, dot(x, y) -> 0 black, 1 white, 2 see-through)"""
    out = b'GIF89a' + w.to_bytes(2, 'little') + h.to_bytes(2, 'little') + b'\x81\0\0' + b'\0\0\0\xff\xff\xff' + b'\0' * 6
    out += b'!\xff\x0bNETSCAPE2.0\x03\x01\0\0\0'
    for delay, dot in frames:
        out += b'!\xf9\x04\x05' + delay.to_bytes(2, 'little') + b'\x02\0,' + b'\0' * 4 + w.to_bytes(2, 'little') + h.to_bytes(2, 'little') + b'\0\x02'
        bits = at = 0; codes = []
        for i in range(w * h):      # a clear code before every second dot keeps all codes three bits wide
            if i % 2 == 0: codes.append(4)
            codes.append(dot(i % w, i // w))
        for c in codes + [5]: bits |= c << at; at += 3
        data = bits.to_bytes((at + 7) // 8, 'little')
        for i in range(0, len(data), 255): out += bytes([len(data[i:i + 255])]) + data[i:i + 255]
        out += b'\0'
    return out + b';'

def play(data, fit=0): # 0 stretched, 1 all of it, 2 edges cut off
    source, to = '-', os.path.join(tmp, 'out.txt')
    if data:
        source = os.path.join(tmp, 'in.gif')
        with open(source, 'wb') as f: f.write(data)
    if os.path.exists(to): os.remove(to)
    subprocess.run(runner + [exe, '--oled', source, to, str(fit)], check=True, timeout=60)
    ends, *pictures = open(to).read().split('\n')
    return [int(e) for e in ends.split()], [bytes.fromhex(p) for p in pictures if p]
def dots(p): return {(x, y) for y in range(40) for x in range(128) if p[y // 8 * 128 + x] >> y % 8 & 1}

corner = lambda x, y: int(x < 3 and y == 9)
ends, p = play(gif(128, 40, [(5, corner), (20, lambda x, y: int(x == 127)), (0, lambda x, y: 0)]))
check('every picture, with its own time', ends == [50, 250, 350] and len(p) == 3)
check('a GIF of the right size keeps its exact dots', dots(p[0]) == {(0, 9), (1, 9), (2, 9)} and dots(p[1]) == {(127, y) for y in range(40)} and not dots(p[2]))
check('eight dots to a byte, lowest bit on top', p[0][128:131] == b'\x02\x02\x02' and len(p[0]) == 640)
white = gif(20, 20, [(10, lambda x, y: 1)])
half = gif(20, 20, [(10, lambda x, y: int(x < 10))])
_, p = play(half)
d = dots(p[0]); check('a square GIF is stretched to the whole screen', all((x, y) in d for x in range(60) for y in range(40)) and not any(x > 68 for x, y in d))
_, p = play(white, 1)
check('or shown whole, in the middle', {x for x, y in dots(p[0]) if y == 20} == set(range(44, 84)))
_, p = play(gif(20, 20, [(10, lambda x, y: int(5 < y < 14))]), 2)
check('or fills the screen without its edges', len(dots(p[0])) == 128 * 40)
_, p = play(gif(128, 40, [(10, lambda x, y: 2)]))
check('see-through is black', not dots(p[0]))
ends, p = play(None)
check('the GIF that comes with Luma', len(p) == 32 and ends[-1] == 2560 and all(200 < len(dots(x)) < 4000 for x in p) and p[0] != p[8])
print('%d failed' % n); sys.exit(n > 0)
