import frida, pathlib, time, threading, sys
stop = threading.Event()
def watch():
    try:
        for line in sys.stdin:
            if line.strip() == 'stop': break
    finally: stop.set()
threading.Thread(target=watch, daemon=True).start()
source = pathlib.Path(__file__).with_name('filter.js').read_text(encoding='utf-8')
while not stop.is_set():
    session = None
    detached = threading.Event()
    try:
        session = frida.attach('SteelSeriesEngine.exe')
        session.on('detached', lambda *args: detached.set())
        script = session.create_script(source)
        def message(msg, data):
            payload = msg.get('payload', msg)
            if msg.get('type') == 'error':
                print('ERROR ' + str(payload), flush=True)
                detached.set()
            elif isinstance(payload, dict) and 'status' in payload:
                print('ATTACHED', flush=True)
            else: print(str(payload), flush=True)
        script.on('message', message)
        script.load()
        while not stop.wait(.5) and not detached.is_set(): pass
    except Exception as exc:
        print('WAITING ' + str(exc), flush=True)
    finally:
        if session:
            try: session.detach()
            except Exception: pass
    stop.wait(5)
