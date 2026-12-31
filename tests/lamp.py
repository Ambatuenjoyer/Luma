"""A pretend Govee lamp on this PC's own network address, which answers a scan like a real one. Used by core.ps1."""
import json, socket, threading, time
state = {'onOff': 0, 'brightness': 40, 'color': {'r': 1, 'g': 2, 'b': 3}, 'colorTemInKelvin': 0}
probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); probe.connect(('8.8.8.8', 9)); me = probe.getsockname()[0] # Sends nothing.
lamp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); lamp.bind((me, 4003))
def answer(cmd, data): lamp.sendto(json.dumps({'msg': {'cmd': cmd, 'data': data}}).encode(), (me, 4002))
def here():
    while True: # Also without having heard the scan, which some networks do not pass on.
        answer('scan', {'ip': me, 'device': '1F:80:C5:32:32:36:72:4E', 'sku': 'H61B5'}); time.sleep(.2)
threading.Thread(target=here, daemon=True).start()
print('lamp on', me, flush=True)
while True:
    try: data, _ = lamp.recvfrom(4096)
    except ConnectionResetError: continue # Windows' way of saying that nobody listened to the last answer.
    m = json.loads(data)['msg']; c, d = m['cmd'], m['data']
    if c == 'turn': state['onOff'] = d['value']
    elif c == 'brightness': state['brightness'] = d['value']
    elif c == 'colorwc': state.update(d)
    elif c == 'devStatus': answer('devStatus', state)
