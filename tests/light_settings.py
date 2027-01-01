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
    check('the first page leads to the others', list(pages) == ['keyboard', 'picture', 'fans', 'more'] and all(s['type'] == 'page' for s in pages.values()), main)
    for id in [*pages, 'color']: r, rows = page(id); check('page ' + id, r.get('id') == id and r['title'] and rows, r)
    r = put('color', depth=40, black=300); check('numbers are stored, within their limits', r['depth']['value'] == 40 and r['black']['value'] == 64, r)
    r = put('picture', aspect='21:9', smoothing=30); check('a choice and a share', r['aspect']['value'] == '21:9' and r['smoothing']['value'] == 30, r)
    put('fans', leds1=8, kind2='A strip'); r = put('fans', leds2=500); check('LEDs of fans and strips', [r[k]['value'] for k in ('kind1', 'leds1', 'kind2', 'leds2', 'kind3', 'leds3')] == ['Fans', 8, 'A strip', 120, 'Fans', 16] and r['leds2']['label'] != r['leds1']['label'], r)
    r = put('fans', kind2='Fans'); check('back to fans', r['kind2']['value'] == 'Fans' and r['leds2']['value'] == 60, r)
    r = put('fans', **{'lamp:a': 15}); check('segments of a lamp', r['lamp:a']['value'] == 15, r)
    r = ask(op='setup.do', id='fans', key='count'); check('the count can be shown', r['note'] == 'count', r)
    r = put('more', steel=False); check('a switch', r['steel']['value'] is False, r)
    r = ask(op='setup.do', id='keyboard', key='choose', path='C:\\a.gif'); check('a picked file is handed on and told', r['picked'] and r['note'] == 'choose C:\\a.gif', r)
    r = ask(op='setup.do', id='more', key='reload'); check('a button', r['note'] == 'reload' and not r['picked'], r)
    for bad in (dict(op='setup', id='x'), dict(op='setup.set', id='more', values={'steel': 1}), dict(op='setup.set', id='more', values={'edit': True}), dict(op='setup.set', id='more'), dict(op='setup', id='bars'),
                dict(op='setup.set', id='picture', values={'aspect': '3:1'}), dict(op='setup.do', id='more', key='steel'), dict(op='setup.do', id='more', key='firewall'), dict(op='setup.do', id='keyboard', key='choose'), dict(op='setup.x', id='main')):
        check('rejects ' + json.dumps(bad), 'error' in ask(**bad))
    check('the lights still answer', len(ask(op='list')['devices']) >= 2)
    p.kill(); p.wait(); os.environ['LIGHTCONTROL_TEST_BARE'] = '1'; p = start()
    check('nothing is offered for a keyboard or mouse that is not there', list(page('main')[1]) == ['picture', 'more'] and 'steel' not in page('more')[1])
finally: p.kill()
print('%d failed' % n); sys.exit(n > 0)
