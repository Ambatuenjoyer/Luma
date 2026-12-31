"""Reads and changes the pages behind Settings in the lighting panel, over the hub's real pipe. Nothing is stored and no
light is needed. Run: python tests/light_settings.py"""
import sys
from fake_lights import *
p = start(); n = 0
def check(what, ok, got=''):
    global n; print(('ok   ' if ok else 'FAIL ') + what, '' if ok else got); n += not ok
def page(id): r = ask(op='setup', id=id); return r, {s['key']: s for s in r.get('settings', [])}
def put(id, **values): r = ask(op='setup.set', id=id, values=values); return {s['key']: s for s in r.get('settings', [])} or r
try:
    main, pages = page('main')
    check('the first page leads to the others', len(pages) == 7 and all(s['type'] == 'page' for s in pages.values()), main)
    for id in pages: r, rows = page(id); check('page ' + id, r.get('id') == id and r['title'] and rows, r)
    r = put('color', brightness=40, black=300); check('numbers are stored, within their limits', r['brightness']['value'] == 40 and r['black']['value'] == 64, r)
    check('gamma only without colors as on the screen', 'gamma' not in page('color')[1] and 'gamma' in put('color', adaptive=False))
    r = put('color', gamma=.85); check('small steps', abs(r['gamma']['value'] - .85) < 1e-9 and r['gamma']['step'] == .05, r)
    r = put('picture', aspect='21:9', smoothing=30); check('a choice and a share', r['aspect']['value'] == '21:9' and r['smoothing']['value'] == 30, r)
    r = put('bars', swap=True); check('a switch', r['swap']['value'] is True, r)
    r = ask(op='setup.do', id='keyboard', key='choose', path='C:\\a.gif'); check('a picked file is handed on and told', r['picked'] and r['note'] == 'choose C:\\a.gif', r)
    r = ask(op='setup.do', id='calibrate', key='calibrate'); check('calibration shows the address', r['settings'][0]['label'].startswith('https://') and not r['picked'], r)
    check('and can be stopped', ask(op='setup.do', id='calibrate', key='cancel')['settings'][0]['key'] == 'calibrate')
    for bad in (dict(op='setup', id='x'), dict(op='setup.set', id='bars', values={'swap': 1}), dict(op='setup.set', id='bars', values={'find': True}), dict(op='setup.set', id='bars'),
                dict(op='setup.set', id='picture', values={'aspect': '3:1'}), dict(op='setup.do', id='bars', key='swap'), dict(op='setup.do', id='bars', key='firewall'), dict(op='setup.do', id='keyboard', key='choose'), dict(op='setup.x', id='main')):
        check('rejects ' + json.dumps(bad), 'error' in ask(**bad))
    check('the lights still answer', len(ask(op='list')['devices']) >= 2)
finally: p.kill()
print('%d failed' % n); sys.exit(n > 0)
