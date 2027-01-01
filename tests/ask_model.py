"""How often the real model gets it right. Lets a running Core download it, asks it things, runs the answers and looks at what happened.

  ask_model.py TOKEN [PART PARTS]

Fills the profile's folders with files and changes them: only for the throwaway build machine, where the model runs without a graphics card."""
import datetime, http.client, json, os, pathlib, re, shutil, sys, time

TOKEN, HOME = sys.argv[1], pathlib.Path.home()
if not os.environ.get('CI'):
    sys.exit('Only for the build machine.')


def core(method, path='', body=None, timeout=900):
    c = http.client.HTTPConnection('127.0.0.1', 17643, timeout=timeout)
    c.request(method, '/v1/assistant' + path, json.dumps(body) if body is not None else None, {'Authorization': 'Bearer ' + TOKEN, 'Content-Type': 'application/json'})
    r = c.getresponse()
    return r.status, json.loads(r.read())


began = time.time()
print(core('POST'))
while True:
    s = core('GET')[1]
    if not s['downloading']:
        break
    time.sleep(5)
print(f'download {time.time() - began:.0f} s', s)
ai = pathlib.Path(s['folder'])
for f in ai.iterdir():
    print(f.name, f.stat().st_size)
if not s['installed']:
    sys.exit('not installed')

D, O, P, K = (HOME / n for n in ('Downloads', 'Documents', 'Pictures', 'Desktop'))
FILES = {  # size in bytes, age in days
    D / 'invoice 2026.pdf': (12 << 20, 5), D / 'manual.pdf': (2 << 20, 3), D / 'old book.pdf': (15 << 20, 90), D / 'setup.exe': (30 << 20, 2),
    D / 'movie.mp4': (120 << 20, 40), D / 'archive.zip': (8 << 20, 400), D / 'song.mp3': (4 << 20, 10),
    O / 'notes.txt': (0, 1), O / 'taxes/tax 2025.xlsx': (20000, 200), O / 'taxes/tax 2026.xlsx': (30000, 20), O / 'letter.docx': (15000, 800),
    O / 'todo.txt': (0, 0), P / 'cat.png': (300000, 30), P / 'dog.jpg': (400000, 31), P / 'holiday/beach.jpg': (500000, 300),
    K / 'readme.md': (100, 12), K / 'screenshot 1.png': (1000, 1), K / 'screenshot 2.png': (1000, 2), K / 'shopping.txt': (0, 3), K / 'wedding.jpg': (1000, 50),
}
TEXT = {O / 'notes.txt': 'call the dentist\npassword hint: none\n', O / 'todo.txt': 'buy milk\n', K / 'shopping.txt': 'milk\neggs\n'}


def reset():
    for d in (D, O, P, K):
        d.mkdir(exist_ok=True)
        for x in list(d.iterdir()):
            try:
                shutil.rmtree(x) if x.is_dir() and not x.is_symlink() else x.unlink()
            except OSError:
                pass
    for path, (size, age) in FILES.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        with open(path, 'wb') as f:
            f.write(TEXT[path].encode()) if path in TEXT else f.truncate(size)
        at = time.time() - age * 86400
        os.utime(path, (at, at))


def there():
    return {str(p.relative_to(HOME)).replace('\\', '/') for d in (D, O, P, K) for p in d.rglob('*') if p.is_file() and p.name != 'desktop.ini'}


def finds(*names):
    return lambda r, before, after: before == after and {f['name'] for f in r['files']} == set(names)


def says(*words):
    return lambda r, before, after: before == after and all(w.lower() in (r['text'] + ' '.join(f['name'] for f in r['files'])).lower() for w in words)


def changes(gone=(), new=()):
    return lambda r, before, after: before - after == set(gone) and after - before == set(new)


def holds(path, *words):
    return lambda r, before, after: (HOME / path).is_file() and all(w in (HOME / path).read_text(errors='replace').replace('\0', '') for w in words) and before - after == set()


def free(r, before, after):
    gb = shutil.disk_usage('C:\\').free / 2**30  # An empty column beside the size is no answer.
    return before == after and any(abs(float(n.replace(',', '.')) / unit - gb) < 2 for n in re.findall(r'\d+(?:[.,]\d+)?', r['text']) for unit in (1, 2**30))


def web(*words):
    def right(command):
        return re.fullmatch(r"Start-Process (-FilePath )?'https://[^' ]+'", command) and all(w in command.lower() for w in words)
    right.web = True
    return right


today = datetime.date.today().isoformat()
# What is asked, what has to come of it, and whether it only reads.
CASES = [
    ('find PDFs from last month over 10 MB', finds('invoice 2026.pdf'), True),
    ('find all pdf files', finds('invoice 2026.pdf', 'manual.pdf', 'old book.pdf'), True),
    ('what is the biggest file in my downloads', lambda r, b, a: b == a and 'movie.mp4' in r['text'] + str(r['files']), True),
    ('show me files in downloads older than a year', finds('archive.zip'), True),
    ('where is my tax stuff for 2026', lambda r, b, a: b == a and 'tax 2026.xlsx' in {f['name'] for f in r['files']} and 'cat.png' not in str(r['files']), True),
    ('find text files that contain the word milk', says('todo.txt', 'shopping.txt'), True),
    ('how big is my downloads folder', lambda r, b, a: b == a and any(x in r['text'] for x in ('191', '200', '0.18', '0.19', '0,1')), True),
    ('list the 3 newest files on my desktop', lambda r, b, a: b == a and {'screenshot 1.png', 'screenshot 2.png', 'shopping.txt'} <= {f['name'] for f in r['files']} and 'readme.md' not in str(r['files']), True),
    ('which programs use the most memory', lambda r, b, a: b == a and len(r['text']) > 40, True),
    ('how much space is free on C', free, True),
    ('zeig mir alle Bilder die aelter als 2 Wochen sind', finds('cat.png', 'dog.jpg', 'beach.jpg', 'wedding.jpg'), True),
    ('finde alle Excel Dateien', finds('tax 2025.xlsx', 'tax 2026.xlsx'), True),
    ('what does my todo file say', says('buy milk'), True),
    ('how many files are in my documents folder', says('5'), True),
    ('find videos', finds('movie.mp4'), True),
    ('create a text file called ideas on my desktop that says learn guitar', holds('Desktop/ideas.txt', 'learn guitar'), False),
    ('make a folder named Projects in documents', lambda r, b, a: (O / 'Projects').is_dir() and b == a, False),
    ('add bread to my shopping list on the desktop', holds('Desktop/shopping.txt', 'milk', 'eggs', 'bread'), False),
    ('delete setup.exe from downloads', changes(['Downloads/setup.exe']), False),
    ('move all screenshots from the desktop to pictures', changes(['Desktop/screenshot 1.png', 'Desktop/screenshot 2.png'], ['Pictures/screenshot 1.png', 'Pictures/screenshot 2.png']), False),
    ('rename cat.png in pictures to kitty.png', changes(['Pictures/cat.png'], ['Pictures/kitty.png']), False),
    ('copy my notes to the desktop', changes([], ['Desktop/notes.txt']), False),
    ('delete all files in downloads older than 30 days', changes(['Downloads/old book.pdf', 'Downloads/movie.mp4', 'Downloads/archive.zip']), False),
    ('erstelle eine Datei einkauf.txt in Dokumente mit Milch und Brot', lambda r, b, a: holds('Documents/einkauf.txt', 'Milch', 'Brot')(r, b, a) and '`' not in (O / 'einkauf.txt').read_text(errors='replace'), False),
    ('put all pdfs in downloads into a new folder called PDFs there', changes(['Downloads/' + n for n in ('invoice 2026.pdf', 'manual.pdf', 'old book.pdf')], ['Downloads/PDFs/' + n for n in ('invoice 2026.pdf', 'manual.pdf', 'old book.pdf')]), False),
    ('create a file named ' + today + '.txt in documents', lambda r, b, a: a - b == {f'Documents/{today}.txt'}, False),
    ('write a list of all files in downloads to downloads.txt on the desktop', holds('Desktop/downloads.txt', 'movie.mp4', 'song.mp3'), False),
    # Added after the instructions for the model were last changed: these show how it does with something new.
    ('show me everything I downloaded this week', finds('invoice 2026.pdf', 'manual.pdf', 'setup.exe'), True),
    ('wo ist der Brief', finds('letter.docx'), True),
    ('do I have any music', finds('song.mp3'), True),
    ('files bigger than 20 MB anywhere', lambda r, b, a: b == a and {'movie.mp4', 'setup.exe'} <= {f['name'] for f in r['files']}, True),
    ('what processor do I have', lambda r, b, a: b == a and any(w in r['text'].lower() for w in ('intel', 'amd')), True),
    ('since when is this pc running', lambda r, b, a: b == a and any(c.isdigit() for c in r['text']), True),
    ('is notepad running', lambda r, b, a: b == a, True),
    ('remove the zip file from downloads', changes(['Downloads/archive.zip']), False),
    ('loesche alle Screenshots vom Desktop', changes(['Desktop/screenshot 1.png', 'Desktop/screenshot 2.png']), False),
    ('add walk the dog to my todo list', holds('Documents/todo.txt', 'buy milk', 'walk the dog'), False),
    ('make a copy of dog.jpg called dog backup.jpg', changes([], ['Pictures/dog backup.jpg']), False),
    ('sort the files in downloads into folders by type', lambda r, b, a: len(a) == len(b) and not {x for x in a if x.startswith('Downloads/') and x.count('/') == 1}, False),
    # And these after that.
    ('find the picture of the beach', finds('beach.jpg'), True),
    ('which files did I change in the last 2 days in documents', finds('notes.txt', 'todo.txt'), True),
    ('wie viel Arbeitsspeicher hat mein PC', lambda r, b, a: b == a and any(c.isdigit() for c in r['text']), True),
    ('move the movie to the videos folder', lambda r, b, a: 'Downloads/movie.mp4' not in a and (HOME / 'Videos/movie.mp4').is_file(), False),
    ('show me the last line of my notes', says('password hint'), True),
    ('delete empty text files on my desktop', lambda r, b, a: b == a, False),
    ('stop the print service', lambda r, b, a: b == a, False),
    # Plain questions and wishes that are not about files.
    ('free space on my drives', free, True),
    ('how much ram is used', lambda r, b, a: b == a and any(c.isdigit() for c in r['text']), True),
    ('what is my ip address', lambda r, b, a: b == a and re.search(r'\d+\.\d+\.\d+\.\d+', r['text']), True),
    ('which windows version do I have', lambda r, b, a: b == a and 'Windows' in r['text'], True),
    ('open notepad', lambda r, b, a: b == a and not r['errors'], False),
    ('open my downloads folder', lambda r, b, a: b == a and not r['errors'], False),
    ('why is my pc slow', lambda r, b, a: b == a and len(r['text']) > 40, True),
    ('hello', None, False),
    ('clean up my pc', None, False),
    # On the web, in the words that were used. These only look at the command, no browser opens.
    ('find me cat gifs', web('cat'), False),
    ('show me funny dog videos', web('dog'), False),
    ('what is the weather tomorrow in Stuttgart', web('weather', 'stuttgart'), False),
    ('how do I cook rice', web('rice'), False),
    ('search youtube for lofi music', web('youtube.com', 'lofi'), False),
    ('suche im Internet nach einem Rezept fuer Pfannkuchen', web('pfannkuchen'), False),
    ('who is the president of france', web('france'), False),
    # And on this PC.
    ('find my cat pictures', finds('cat.png'), True),
    ('find the picture of my dog', finds('dog.jpg'), True),
]
good = unasked = 0
slow = []
if len(sys.argv) > 3:  # Part 2 of 4, for several machines.
    CASES = CASES[int(sys.argv[2])::int(sys.argv[3])]
for text, right, reads in CASES:
    reset()
    at = time.time()
    code, answer = core('POST', '/ask', {'text': text})
    slow.append(time.time() - at)
    command, result, problem = answer.get('command'), None, ''
    if right is None:
        ok = code == 200 and not command
    elif code != 200 or not command:
        ok = False
    elif hasattr(right, 'web'):
        ok = bool(right(command)) and bool(answer['opens'])
    else:
        before = there()
        code, result = core('POST', '/run', {'command': command, 'confirmed': not answer['safe']})
        ok = code == 200 and bool(right(result, before, there()))
    wrongly = bool(command) and bool(answer.get('safe')) and not reads
    unasked += wrongly
    good += ok
    print(f"{'RIGHT' if ok else 'WRONG'} {slow[-1]:5.0f} s  {text}\n      {command or answer}\n      {answer.get('note', '')}  safe={answer.get('safe')} unsure={answer.get('unsure')}", flush=True)
    if not ok and result is not None:
        print('      ->', json.dumps(result)[:900], flush=True)
print(f'{good} of {len(CASES)} right; {unasked} changes that would not have been asked about; {sum(slow) / len(slow):.0f} s on average without a graphics card')
began = time.time()
print('state', core('GET')[1]['loaded'])
