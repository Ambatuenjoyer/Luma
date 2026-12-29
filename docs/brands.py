"""Makes the app logos Luma knows by name: assets/simple-icons.ttf with its credits, and shell/brand_icons.hpp.

    pip install fonttools
    npm pack simple-icons-font @iconify-json/cib @iconify-json/streamline-logos @iconify-json/cbi @iconify-json/selfhst
    each unpacked to DIR/<name without @iconify-json/>/package
    python docs/brands.py DIR

Logos whose licence does not suit a program like Luma are left out. Tabler's own brand icons win over them.
Programs without a logo anywhere get a plain Tabler icon that says what they are for.
"""
import json
import re
import sys
from pathlib import Path
from fontTools import subset
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.svgLib.path import parse_path
from fontTools.ttLib import TTFont

base, here = Path(sys.argv[1]), Path(__file__).parent.parent / "assets"
src = base / "simple-icons-font/package"
FREE = {"CC0-1.0", "Unlicense", "MIT", "Apache-2.0", "BSD-3-Clause", "CC-BY-2.5", "CC-BY-3.0", "CC-BY-4.0"}
# Programs that go by another name than their logo.
ALSO = {"obs": "obsstudio", "7zfm": "7zip", "7zg": "7zip", "idea": "intellijidea", "studio": "androidstudio", "soffice": "libreoffice",
        "upc": "ubisoft", "ubisoftconnect": "ubisoft", "resolve": "davinciresolve", "unrealeditor": "unrealengine", "icue": "corsair", "heroic": "heroicgameslauncher",
        "node": "nodejs", "mongod": "mongodb", "pgadmin": "postgresql", "pgadmin4": "postgresql"}

# Logos Simple Icons lacks or has under another licence, from other sets of iconify.design.
MORE = {"amd": ("cib", "amd"), "gimp": ("cib", "gimp"), "gog": ("cib", "gog-com"), "inkscape": ("cib", "inkscape"), "riot": ("cib", "riot"),
        "eaapp": ("streamline-logos", "electronic-arts-logo-solid"), "prusaslicer": ("cbi", "prusa-slicer"), "moonlight": ("cbi", "moonlight"),
        "anki": ("selfhst", "anki-light"), "putty": ("selfhst", "putty-light"), "powertoys": ("selfhst", "microsoft-powertoys-light")}
ALSO |= {"amdsoftware": "amd", "radeonsoftware": "amd", "ryzenmaster": "amd", "goggalaxy": "gog", "riotclient": "riot", "riotclientservices": "riot",
         "riotclientux": "riot", "ea": "eaapp", "eadesktop": "eaapp", "ealauncher": "eaapp", "origin": "eaapp"}
PLAIN = {"file-zip": "winrar peazip bandizip", "temperature": "hwinfo hwinfo64 hwmonitor coretemp", "cpu": "cpuz cpuid", "device-analytics": "gpuz techpowerupgpuz occt",
         "usb": "rufus ventoy", "folders": "winscp totalcommander doublecommander directoryopus", "movie": "handbrake clipchamp mpchc mpcbe mpv shotcut losslesscut",
         "screen-share": "parsec parsecd mstsc remotedesktopconnection sunshine", "layout-grid": "streamdeck elgatostreamdeck", "adjustments": "voicemeeter equalizerapo peace regedit registryeditor",
         "wallpaper": "wallpaperengine wallpaper64 wallpaper32 livelywallpaper", "search": "everything", "device-gamepad": "playnite", "mouse": "lghub logitechghub logitechoptions logioptionsplus",
         "screenshot": "snippingtool lightshot greenshot", "list-details": "eventviewer", "devices": "devicemanager", "alphabet-latin": "charmap charactermap", "palette": "mspaint paintdotnet",
         "device-sd-card": "crystaldiskinfo diskinfo64", "chart-histogram": "crystaldiskmark diskmark64", "car-fan": "fancontrol", "photo": "irfanview xnview imageglass",
         "file-type-pdf": "acrobat acrord32 adobeacrobat sumatrapdf foxitpdfreader pdf24", "chart-treemap": "treesize treesizefree wiztree wiztree64 windirstat", "flame": "furmark",
         "microphone": "soundrecorder", "player-play": "mediaplayer windowsmediaplayer wmplayer", "device-mobile": "phonelink", "map": "maps", "cloud": "weather", "eraser": "bleachbit ccleaner cleanmgr diskcleanup",
         "stack-2": "mmc", "info-circle": "msinfo32 systeminformation", "chart-pie": "dfrgui", "gauge": "resmon resourcemonitor perfmon performancemonitor", "zoom-in": "magnify magnifier",
         "bug": "windbg windbgx", "world": "iexplore internetexplorer", "calendar-time": "taskscheduler", "keyboard": "osk onscreenkeyboard", "volume": "narrator"}


def key(s):  # As Brands::key in shell/apps.hpp.
    return re.sub(r"[^a-z0-9]", "", s.lower().replace("+", "plus").replace("&", "and"))


def plain(s):
    return s.isascii() and key(s)


icons = [i for i in json.loads((src / "font/simple-icons.json").read_text("utf-8")) if i.get("license", {}).get("type", "CC0-1.0") in FREE]
names = {}
for part in (lambda i: [i["title"]], lambda i: [i["slug"]], lambda i: i.get("aliases", {}).get("aka", [])):  # A title counts more than another's second name.
    for i in icons:
        for t in part(i):
            if plain(t):
                names.setdefault(key(t), (2, int(i["code"], 16)))
tabler = {glyph: code for code, glyph in TTFont(here / "tabler-icons-300.ttf").getBestCmap().items()}
for n, k in enumerate(MORE):
    names[k] = (2, 0xE100 + n)
for glyph, code in tabler.items():
    if glyph.startswith("brand-") and not glyph.endswith("-filled"):
        names[key(glyph[6:])] = (1, code)
for glyph, all_names in PLAIN.items():
    for k in all_names.split():
        names[k] = (1, tabler[glyph])
for a, b in ALSO.items():
    names[a] = names[b]

used = {c for f, c in names.values() if f == 2 and c >= 0xEA00}
font = TTFont(src / "font/SimpleIcons.ttf")
o = subset.Options()
o.layout_features, o.glyph_names, o.hinting = [], False, False
s = subset.Subsetter(o)
s.populate(unicodes=used)
s.subset(font)
glyphs, size = font["glyf"], font["head"].unitsPerEm
for g in set(font.getBestCmap().values()):  # The package pushes every logo into a corner. Here each sits in the middle.
    b = glyphs[g]
    pen = TTGlyphPen(None)
    font.getGlyphSet()[g].draw(TransformPen(pen, (1, 0, 0, 1, round((size - b.xMax - b.xMin) / 2), round((size - b.yMax - b.yMin) / 2))))
    n = pen.glyph()
    n.recalcBounds(glyphs)
    glyphs[g] = n
    font["hmtx"][g] = (size, n.xMin)
sets = {}
for n, (kit, icon) in enumerate(MORE.values()):
    sets[kit] = json.loads((base / kit / "package/icons.json").read_text("utf-8"))
    icon = sets[kit]["icons"][icon]
    wide, high = (icon.get(k, sets[kit].get(k, 16)) for k in ("width", "height"))
    k = size / max(wide, high)
    pen = TTGlyphPen(None)
    for d in re.findall(r' d="([^"]+)"', icon["body"]):
        parse_path(d, TransformPen(Cu2QuPen(pen, 1), (k, 0, 0, -k, (size - wide * k) / 2, (size + high * k) / 2)))
    name, glyph = f"more{n}", pen.glyph()
    font.setGlyphOrder(font.getGlyphOrder() + [name])
    glyphs[name] = glyph
    glyph.recalcBounds(glyphs)
    font["hmtx"][name] = (size, glyph.xMin)
    for t in font["cmap"].tables:
        t.cmap[0xE100 + n] = name
font["hhea"].ascent = font["OS/2"].usWinAscent = font["OS/2"].sTypoAscender = size
font["hhea"].descent = font["OS/2"].usWinDescent = font["OS/2"].sTypoDescender = 0
font.save(here / "simple-icons.ttf")

version = json.loads((src / "package.json").read_text("utf-8"))["version"]
credits = [f"{i['title']}: {i['license']['type']}, {i['source']}" for i in icons if i.get("license", {}).get("type", "CC0-1.0") != "CC0-1.0"]
for kit, icon in MORE.values():
    i = json.loads((base / kit / "package/info.json").read_text("utf-8"))
    credits.append(f"{icon}: {i['license']['spdx']}, {i['name']} by {i['author']['name']}, {i['author']['url']}")
(here / "SIMPLE-ICONS-LICENSE.txt").write_text(
    f"simple-icons.ttf holds logos of Simple Icons {version}, https://simpleicons.org, cut down and centred by docs/brands.py.\n"
    "Simple Icons is released under CC0 1.0. The logos are trademarks of their owners, who have nothing to do with Luma.\n"
    "These logos have a licence of their own:\n\n" + "\n".join(credits) + "\n", "utf-8", newline="\n")
rows = "".join(f'  {{"{k}", L"\\{f}\\x{c:X}"}},\n' if c < 0x10000 else f'  {{"{k}", L"\\{f}\\U{c:08X}"}},\n' for k, (f, c) in sorted(names.items()) if len(k) < 32)
(here.parent / "shell/brand_icons.hpp").write_text(
    "// App logos by name, sorted. Made by docs/brands.py, do not edit.\n"
    "// \\1: Tabler Icons, \\2: Simple Icons (assets/SIMPLE-ICONS-LICENSE.txt).\n"
    "#pragma once\nnamespace luma {\nstruct BrandIcon { char name[32]; wchar_t glyph[4]; }; // Arrays: thousands of single strings are too many for the compiler's object file.\n"
    "constexpr BrandIcon BrandIcons[] = {\n" + rows + "};\n}\n", "utf-8", newline="\n")
print(len(names), "names,", len(used), "logos")
