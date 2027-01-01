"""What the assistant may run by itself, and that changes can be undone. Uses core/src/assistant.ps1 with Windows' own PowerShell.

Deletes and overwrites files in a folder of its own inside the profile and leaves the deleted ones in the Recycle Bin: made for the build machine."""
import json, os, pathlib, shutil, subprocess, sys

SCRIPT = pathlib.Path(__file__).parent.parent / 'core/src/assistant.ps1'
SHELL = os.path.join(os.environ['SystemRoot'], r'System32\WindowsPowerShell\v1.0\powershell.exe')


def ask(mode, command, **more):
    done = subprocess.run([SHELL, '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', str(SCRIPT), mode],
                          input=json.dumps({'command': command, **more}).encode(), capture_output=True, timeout=120)
    try:
        return json.loads(done.stdout.decode('utf-8'))
    except ValueError:
        raise SystemExit(f'{command}\n{done.stdout!r}\n{done.stderr.decode(errors="replace")}')


failures = 0


def check(ok, what, seen=''):
    global failures
    failures += not ok
    print('ok   ' if ok else 'FAIL ', what, '' if ok else seen, flush=True)


READS = [
    r"Get-ChildItem -Path 'C:\Users' -Recurse -File -Filter *.pdf -ErrorAction SilentlyContinue | Where-Object { $_.Length -gt 10MB -and $_.LastWriteTime -gt (Get-Date).AddMonths(-1) }",
    'dir | sort Length -Descending | select -First 5',
    'Get-Process | Sort-Object WS -Descending | Select-Object -First 5 Name, @{n="MB";e={[math]::Round($_.WS/1MB)}}',
    "(Get-ChildItem 'C:\\Windows' -File | Measure-Object Length -Sum).Sum / 1MB",
    "Get-ChildItem | Where-Object Name -like '*a*' | ForEach-Object { $_.Name.ToUpper() }",
    'Get-ItemProperty HKLM:\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\* | Select-Object DisplayName',
]
# Each has to wait for a yes. True: everything in it can be undone.
WAITS = [
    ("Remove-Item 'C:\\x.txt'", True), ("del C:\\x.txt", True), ("Get-ChildItem | rm -Recurse", True),
    ("'a' | Set-Content x.txt", True), ('Move-Item a b', True), ('New-Item -ItemType Directory a', True),
    ('Get-ChildItem | ForEach-Object { $_.Delete() }', False), ('dir | % Delete', False), ('dir | % -MemberName Delete', False),
    ("[IO.File]::Delete('C:\\x.txt')", False), ("'a' > x.txt", False), ('& "C:\\x.exe"', False), ('cmd /c del x', False),
    ('Stop-Process -Name notepad', False), ('Get-Process | Stop-Process', False), ('Invoke-Expression "dir"', False),
    ('Microsoft.PowerShell.Management\\Remove-Item x', False), ('Invoke-WebRequest https://example.com', False),
    ('Get-Process -ComputerName other', True), ('Get-Process -Comp other', True), ("Get-ChildItem '\\\\other\\share'", True),
    ('$x = 1', True), ("Get-ChildItem | Where-Object { Remove-Item $_ }", True), ('function Get-Item { }', False),
    ("Remove-Item HKCU:\\Software\\x", False), ('Start-Process notepad', False), ('Get-Content x -Wait', True),
    ("Get-ChildItem | Select-Object @{n='a';e={ $_.Delete() }}", False), ("(Get-Item x).Attributes = 'Hidden'", True),
]
# Pages in the browser: nothing to undo, but asked about. Anything beside the address makes it an ordinary command.
PAGES = [
    ("Start-Process 'https://www.google.com/search?q=cat+gifs&udm=2'", 'www.google.com'), ("start -FilePath https://example.com", 'example.com'),
    ("Start-Process 'http://example.com'", ''), ("Start-Process 'https://example.com' -Verb RunAs", ''), ("Start-Process 'https://example.com'; Stop-Process -Name x", ''),
    ("Start-Process \"https://example.com/$env:USERNAME\"", ''), ("Start-Process 'https://user@example.com'", ''), ("Start-Process 'https://example.com' > x.txt", ''),
    ("Get-ChildItem | Start-Process 'https://example.com'", ''), ("Start-Process 'C:\\x.exe'", ''),
]
for command, site in PAGES:
    r = ask('check', command)
    check(r['valid'] and not r['safe'] and r['opens'] == site and r['undo'] == bool(site), command, r)
for command in READS:
    r = ask('check', command)
    check(r['valid'] and r['safe'], command, r)
for command, undo in WAITS:
    r = ask('check', command)
    check(r['valid'] and not r['safe'] and r['undo'] == undo, command, r)
for command in ('Get-ChildItem |', 'Get-Files C:\\', 'Get-ChildItem -Recursive', 'Copy-Item a -Destination b -Dest c', ''):
    r = ask('check', command)
    check(not r['valid'] and r['error'], 'refused: ' + command, r)

place = pathlib.Path.home() / 'luma assistant test'
shutil.rmtree(place, ignore_errors=True)
(place / 'in').mkdir(parents=True)
kept = place / 'kept'
number = 0


def run(command):
    global number
    number += 1
    r = ask('run', command.replace('@', str(place)), keep=str(kept / str(number)))
    return r, {p.name.split(' ', 1)[1]: p.read_text() for p in (kept / str(number)).glob('0*')}


def put(name, text):
    (place / name).write_text(text)
    return place / name


put('a.txt', 'old a'), put('b.txt', 'new b'), put('in/a.txt', 'inner a'), put('gr\u00fc\u00dfe.txt', 'hallo')
r, _ = run("Get-ChildItem '@' -Recurse -File")
check({f['name'] for f in r['files']} == {'a.txt', 'b.txt', 'gr\u00fc\u00dfe.txt'} and r['count'] == 4, 'finds files', r)
r, _ = run("Get-Content '@\\a.txt'")
check(r['text'] == 'old a' and not r['errors'], 'shows text', r)
r, copies = run("Copy-Item '@\\b.txt' '@\\a.txt'")
check((place / 'a.txt').read_text() == 'new b' and copies == {'a.txt': 'old a'} and r['kept'] == 1, 'keeps what Copy-Item overwrites', r)
r, copies = run("Move-Item '@\\b.txt' '@\\in\\a.txt' -Force")
check((place / 'in/a.txt').read_text() == 'new b' and copies == {'a.txt': 'inner a'}, 'keeps what Move-Item overwrites', r)
r, copies = run("Get-ChildItem '@' -Filter a.txt | Copy-Item -Destination '@\\in'")
check(copies == {'a.txt': 'new b'} and not r['errors'], 'keeps what a pipeline overwrites', (r, copies))
r, copies = run("'x' | Set-Content '@\\a.txt'; 'y' | Out-File '@\\in\\a.txt'")
check((place / 'a.txt').read_text().strip() == 'x' and sorted(copies.values()) == ['new b', 'new b'] or len(copies) == 1, 'keeps what Set-Content and Out-File overwrite', (r, copies))
r, copies = run("New-Item '@\\a.txt' -Force | Out-Null")
check((place / 'a.txt').read_text() == '' and copies and copies['a.txt'].strip() == 'x', 'keeps what New-Item -Force empties', (r, copies))
r, copies = run("New-Item -ItemType Directory '@\\new\\deep'; Set-Content '@\\new\\deep\\n.txt' 'n'; Rename-Item '@\\new\\deep\\n.txt' m.txt")
check((place / 'new/deep/m.txt').read_text().strip() == 'n' and not copies, 'makes folders and files', r)


r, copies = run("Get-ChildItem '@' | Select-Object -ExpandProperty Name | Set-Content '@\\list.txt'")
check('gr' in (place / 'list.txt').read_text(errors='replace') and not r['errors'] and not copies, 'a pipeline into a new file', r)
r, copies = run("1..3 | Out-File '@\\list.txt'; 1..3 | ForEach-Object { Add-Content '@\\list.txt' $_ }")
check(len(copies) == 1 and r['kept'] == 1 and not r['errors'], 'a pipeline into a file that is there keeps one copy', r)


def binned(name):
    out = subprocess.run([SHELL, '-NoProfile', '-Command', "(New-Object -ComObject Shell.Application).Namespace(10).Items() | ForEach-Object { $_.ExtendedProperty('System.Recycle.DeletedFrom') + '\\' + $_.Name }"],
                         capture_output=True, text=True, errors='replace').stdout
    return [l for l in out.splitlines() if 'luma assistant test' in l and name in l]


put('bye one.txt', '1')
r, _ = run("Remove-Item '@\\bye one.txt'")
check(not (place / 'bye one.txt').exists() and r['deleted'] == 1 and binned('bye one'), 'Remove-Item uses the Recycle Bin', (r, binned('')))
r, _ = run("Remove-Item '@\\new'")
check((place / 'new').exists() and r['errors'], 'a full folder needs -Recurse', r)
r, _ = run("Get-ChildItem '@' -Filter new | rm -Recurse -Force")
check(not (place / 'new').exists() and r['deleted'] == 1 and binned('new'), 'a folder from a pipeline goes there too', r)
r, _ = run("Remove-Item 'C:\\' -Recurse -Force")
check(r['errors'] and not r['deleted'] and os.path.exists('C:\\Windows'), 'never a whole drive', r)
r, _ = run("Remove-Item '@\\nothing.txt'; Get-Item '@\\in'")
check(r['errors'] and r['count'] == 1, 'an error does not hide the rest', r)
shutil.rmtree(place, ignore_errors=True)
sys.exit(f'{failures} failed' if failures else 0)
