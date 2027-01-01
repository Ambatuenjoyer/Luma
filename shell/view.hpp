// What Luma's surfaces look like. Pure drawing from a Model: no Windows state,
// so --preview renders exactly the code the live windows use.
#pragma once
#include "canvas.hpp"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
namespace luma {
enum class Act {
  None, Launcher, Desktop, Clock, Quick, Mute, Volume, Network, Bluetooth, Sound, Settings, Notifications,
  Back, LightsPage, LightsAll, LightToggle, LightOpen, LightBrightness, LightColor, LightHue, LightSat, LightKelvin,
  LightFollow, LightIcon, Field, ScenesPage, SceneApply, SceneOpen, SceneNew, SceneUpdate, SceneDelete, Search, LumaAI, Result, AskGo, AskKept,
  SetupOpen, SetupDo, SetupPage, // The settings of the lighting engine. SetupPage: a row that leads to another page of them
  LightMode, LightArea, LightSplit, LightFlip, LightSpeed, LightPalette, SceneLight, SceneLightOpen, SceneShow,
  Downloads, Plugin, PluginItem, GamesOpen, GamesSwitch, NoteOpen, NoteDrop, NoteClear, NoteSettings, NoteAllow, DownloadOpen, DownloadShow, DownloadFolder,
  Month, Today, Day, EventDrop, StartPin, StartItem, StartTab, Folder,
  Tray, TrayItem, Clipboard, Snip, DesktopAdd, NextEvent, WeatherOpen, OutputPick, MediaPlay, EffectsAll, EffectsOne, EffectPick, EffectStar, EffectOpen, EffectAdd, EffectSet, EffectSlide, EffectDefaults, EffectGame, MatchOpen, MatchShow, MatchSlide, MatchReset, LightRelease, LightRemove, RemovedPage, LightRestore, ScreenMove, MediaBack, MediaSkip,
  Activity, ActivityTab, ActivitySpan, ActivitySort, ActivityGame, ActivityMark, ActivityAllow, ActivityCourse, // Mark: a place in a chart, only for pointing at
  LumaSettings, LumaSetting, // The settings of Luma itself; Settings is the one of Windows.
  Lock, Sleep, SignOut, Restart, Shutdown, App
};
struct Hit { Rect rect; Act act; int arg = 0; };
struct Light { std::wstring id, name; bool on = false; unsigned color = 0xffffff; int brightness = 100;
  int kelvin = 0; bool online = true, follow = false; std::wstring icon = L"bulb";
  std::wstring effect, area = L"all"; std::vector<unsigned> palette; int speed = 40;
  bool split = false, flip = false, in = true;  // in: part of the scene that is being edited
  bool usb = false, own = false, screen = false; float match[4] = {1, 1, 1, .5f}; std::wstring busy, effect_name; }; // screen: has one that plays a GIF; match: red, green, blue, colour strength (half = unchanged); busy: the other program that drives it
struct Fx { std::wstring id, title, by; bool favorite = false; int missing = 0; };
// A monitor in an arrangement, in pixels of the desktop. dx and dy: how far it is being dragged right now.
struct Screen { std::wstring id, name; int x = 0, y = 0, w = 1, h = 1; bool main = false; int dx = 0, dy = 0; };
inline bool overlap(Screen const& a, Screen const& b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; }
inline bool touch(Screen const& a, Screen const& b) {
  bool level = a.y < b.y + b.h && b.y < a.y + a.h, above = a.x < b.x + b.w && b.x < a.x + a.w;
  return (level && (a.x + a.w == b.x || b.x + b.w == a.x)) || (above && (a.y + a.h == b.y || b.y + b.h == a.y));
}
// Windows wants all screens to touch and none to cover another. What was dropped goes to the nearest such place,
// and lines up with its neighbour when it is almost level. Screens it held together move up to the others.
inline void settle(std::vector<Screen>& all, int moved) {
  std::vector<int> rest, done;
  for (int i = 0; i < int(all.size()); i++) if (i != moved) { if (all[i].main) rest.insert(rest.begin(), i); else rest.push_back(i); }
  auto fits = [&](Screen const& s) {
    return std::none_of(done.begin(), done.end(), [&](int i) { return overlap(s, all[i]); }) && std::any_of(done.begin(), done.end(), [&](int i) { return touch(s, all[i]); });
  };
  auto place = [&](Screen& s) {
    if (done.empty() || fits(s)) return;
    auto along = [](int at, int size, int o, int other) { // Beside the other one: at least a quarter of the smaller side in common.
      int common = (std::max)(1, (std::min)(size, other) / 4);
      at = std::clamp(at, o - size + common, o + other - common);
      for (int line : {o, o + other - size, o + (other - size) / 2}) if (std::abs(at - line) < 160) return line;
      return at;
    };
    Screen best = s; double least = -1;
    for (int i : done) {
      auto& o = all[i];
      int x = along(s.x, s.w, o.x, o.w), y = along(s.y, s.h, o.y, o.h);
      std::pair<int, int> const spots[] = {{o.x - s.w, y}, {o.x + o.w, y}, {x, o.y - s.h}, {x, o.y + o.h}, {o.x - s.w, o.y}, {o.x + o.w, o.y}, {o.x, o.y - s.h}, {o.x, o.y + o.h}};
      for (auto [sx, sy] : spots) {
        Screen t = s; t.x = sx; t.y = sy;
        double away = std::hypot(double(sx - s.x), double(sy - s.y));
        if (fits(t) && (least < 0 || away < least)) { best = t; least = away; }
      }
    }
    s = best;
  };
  while (!rest.empty()) {
    auto next = done.empty() ? rest.begin() : std::find_if(rest.begin(), rest.end(), [&](int i) { return fits(all[i]); });
    if (next == rest.end()) next = rest.begin();
    int i = *next;
    rest.erase(next);
    place(all[i]);
    done.push_back(i);
  }
  if (moved >= 0 && moved < int(all.size())) place(all[moved]);
}
struct FxSetting { std::vector<Screen> screens; std::wstring key, label, type, text, hint; double min = 0, max = 100, number = 0, step = 0; unsigned color = 0; float hue = 0, sat = 1, val = 1; std::vector<std::wstring> values; };
struct FxPage { std::wstring id, title, missing, error, light, note; bool own = false, picked = false; std::vector<FxSetting> settings; };
struct Scene { std::wstring id, name; };
struct App {
  std::wstring id, path, name, launch;
  bool pinned = false, active = false;
  std::vector<HWND> windows;
  com_ptr<IWICBitmap> icon;
  wchar_t const* glyph = nullptr; // Drawn instead of the icon where a matching line icon exists.
};
struct Found { std::wstring name, note, target; wchar_t const* glyph = nullptr; com_ptr<IWICBitmap> icon; bool file = false; };
// "Ask Luma" in the search window, filled in ask.hpp.
struct Ask {
  enum { None, Offer, Fetching, Thinking, Review, Running, Done, Failed } state = None;
  std::wstring note, warning, message, kept; // kept: folder with copies of what was overwritten
  std::vector<std::wstring> command, text; // line by line
  std::wstring whole; // the command as it will run
  std::wstring site; // that it opens in the browser
  bool safe = false, files = false;
  float share = 0; // of the download
  unsigned long long since = 0; // when Review came up
};
struct Query { std::wstring text; Ask ask; std::vector<Found> found; int pick = 0;
  bool ai = false; // Only for Luma AI, opened from its icon.
  // Only for the Start menu, which is the search window with more around it.
  bool start = false; std::vector<Found> pins, all, recent; int tab = 0, scroll = 0; Act confirm = Act::None; std::wstring user;
  std::vector<Found>& list() { return !text.empty() ? found : tab ? recent : all; }
  std::vector<Found> const& list() const { return const_cast<Query*>(this)->list(); }
};
struct Note { unsigned id = 0; std::wstring app, aumid, title, text, when; long long at = 0; com_ptr<IWICBitmap> icon; wchar_t const* glyph = nullptr; };
struct Download { std::wstring name, note, path; bool busy = false; wchar_t const* glyph = icon::File; };
struct Event { int day = 0, minute = -1; std::wstring text; bool told = false; }; // day is yyyymmdd, minute -1 = all day
struct PluginItem { std::wstring title, note, open, args; wchar_t const* glyph = nullptr; com_ptr<IWICBitmap> icon; std::wstring symbol; };
struct Playing { std::wstring name; int seconds = 0; bool recording = false; com_ptr<IWICBitmap> cover; };
struct Plugin { std::wstring name, note, source; com_ptr<IWICBitmap> icon; std::wstring symbol; std::vector<PluginItem> items; bool busy = false;
  // Only for the games from Nexus. app: the program itself; other: Steam's own menu could stand in this place.
  std::wstring app; Playing now; bool online = false, other = false; int missed = 0; }; // missed: questions in a row without an answer
struct TrayIcon { std::wstring key, tip; HWND owner = nullptr; UINT id = 0, message = 0, version = 0; GUID guid{}; bool has_guid = false, hidden = false; com_ptr<IWICBitmap> image; wchar_t const* glyph = nullptr; };
struct Output { std::wstring id, name; bool on = false; };
struct Weather {
  enum { None, Loading, Ready, Failed, Unknown } state = None; // Unknown: no such place
  struct Hour { int hour = 0, temp = 0, code = 0, rain = 0; bool day = true; };
  std::wstring place, error;
  Hour now;
  std::vector<Hour> hours;
};
// Filled in activity.hpp. Numbers below zero are not known.
struct Used { std::wstring title; wchar_t const* glyph = nullptr; double seconds = 0, cpu = -1, gpu = -1, memory = -1; bool front = false, game = false; double visible = -1; }; // visible: seconds on a screen
struct Rate { double fps = -1, low = -1; std::wstring when; };
struct Played { std::wstring app, title, when; double seconds = 0, fps = -1; int sessions = 0; };
struct Play { std::wstring when; double seconds = 0, fps = -1, low = -1, gpu = -1, heat = -1; };
struct Level { double cpu = -1, gpu = -1, heat = -1, memory = -1, vram = -1; }; // percent, degrees or bytes
struct Moment { std::wstring when, mark; Level mean, high; double games = 0; }; // mark: written under the chart; games: share of the time in a game
struct Unusual { long long id = 0; std::wstring title, text, when; bool open = false; };
struct Workday { std::wstring name; double seconds = 0, games = 0; };
// What Luma Server remembers, over months. Before: the span of the same length before this one.
struct Shift { std::wstring title; wchar_t const* glyph = nullptr; double seconds = 0, before = -1; };
struct Finding { std::wstring title, text, since; bool open = false; };
struct Past {
  enum { Loading, Ready, NoServer, Away } state = Loading;
  double seconds = 0, games = 0, before = -1;
  int known = 0; // days since the first one it knows
  std::vector<Workday> bars;
  std::vector<Shift> apps;
  std::vector<Finding> findings;
};
// What happened on this PC, and a week of it.
struct Happening { std::wstring title, text, when, kind; };
struct Week {
  bool ready = false, failed = false;
  double seconds = 0, games = 0, before = -1;
  std::vector<Workday> days;
  std::vector<std::wstring> lines; // What there is to say, the worst first. A leading ! marks what is not good.
  std::vector<Happening> events;
};
struct Activity {
  bool online = false, asked = false, granted = false; // granted: the right to read frame rates was just given
  int tab = 0, days = 7, span = 30; // span: the days of the History tab
  Past past;
  int ago = 1, sort = 0; // Timeline: which week, 0 is this one, and which kinds
  Week week;
  std::wstring fps, game; // fps: ready, denied, missing or failed; game: the one shown
  double cpu = -1, gpu = -1, heat = -1, memory = -1, memory_all = -1, vram = -1, vram_all = -1;
  std::vector<Used> now, apps;
  std::wstring visible_since; // set if the time on a screen was not recorded over the whole span
  std::vector<Workday> daily;
  std::vector<Played> games;
  std::vector<Play> plays;
  std::vector<Rate> frames;
  bool across = false; // The chart of a game: across its sessions, or the latest one.
  std::vector<Moment> trend;
  Level gaming, other, peak;
  std::vector<Unusual> unusual;
  struct { std::wstring title; double seconds = 0, fps = -1, average = -1, low = -1; std::vector<Rate> frames; } live;
};
enum class Net { None, Wired, Wifi };
enum class Page { Overview, Lights, Device, Removed, Scenes, SceneEdit, Notes, Calendar, Downloads, Plugin, Tray, Effects, Effect, Match, Outputs, Weather, Activity, Setup, Settings };
struct Model {
  std::wstring title, time, date, network = L"Offline";
  Net net = Net::None;
  int desktops = 1, current = 0;
  bool audio = false, muted = false;
  float volume = 0, cpu = 0, memory = 0, disk = 0;
  static constexpr size_t Past = 30;
  float gpu = -1, down = 0, up = 0; // gpu -1: Windows does not tell. down, up: bytes a second.
  std::vector<float> past[4];       // Processor, graphics card, memory, network. The newest is last.
  std::vector<Output> outputs;
  luma::Weather weather;
  com_ptr<IWICBitmap> cover;
  double song_at = 0, song_length = 0; // Seconds
  int battery = -1;
  int bluetooth = -1; // -1 no radio or off, 1 on.
  std::wstring track, artist; // What is playing, from Windows' media controls. Empty when nothing is.
  bool playing = false;
  bool lightsOnline = false;
  std::vector<Light> lights;
  std::vector<Fx> effects;
  FxPage fx;
  std::wstring match; // the colour every light shows for comparison
  bool gaming = false; std::wstring game; // the effect that is shown while a game runs
  bool fx_back = false; // the settings were opened from the light, not from the list
  Page setup_from = Page::Lights; // where the light settings were opened
  std::wstring version = L"Luma";
  int fx_light = -1; // which light an effect is being chosen for, -1 = all
  std::vector<App> apps;
  Page page = Page::Overview;
  int device = 0, scroll = 0;
  std::vector<Scene> scenes, removed;
  std::wstring scene, editing, field; // Active scene id, scene id being edited, text being typed.
  bool dirty = false, typing = false;
  float hue = 0, sat = 1; // Kept apart from the colour, so grey does not lose its hue.
  Act confirm = Act::None;
  // While a light inside a scene is being edited, the device page shows the scene's copy of it.
  bool in_scene = false;
  std::vector<Light> open;
  std::vector<Light> const& set() const { return in_scene ? open : lights; }
  std::vector<Light>& set() { return in_scene ? open : lights; }
  Page root = Page::Overview; // The page the panel was opened on: it has no way back.
  std::vector<Note> notes;
  int access = 0, unseen = 0;  // access: 0 not asked, 1 allowed, 2 refused
  std::vector<Download> downloads;
  bool downloading = false, downloaded = false;
  int minute = 0; // Of the day, for the next appointment.
  int year = 2026, month = 1, day = 0, today = 0, first = 0; // first: weekday the week starts with, 0 = Monday
  std::wstring month_name, day_name, long_date, weekday[7];
  std::vector<Event> events;
  std::vector<Plugin> plugins;
  int plugin = 0;
  Activity activity;
  bool alarm = false; // something unusual that has not been looked at
  std::vector<TrayIcon> tray;
  // What lies on the bar beside Start, by key, and the order of the rest in the tray panel. See Painter::key.
  std::vector<std::wstring> shelf, tray_order;
};
struct View {
  std::vector<Hit> hits;
  int hover = -1, focus = -1;
  // Motion state: the last hovered control fades out, the new one in, and the workspace mark glides.
  int last = -1;
  float lit = 1, mark = -1;
  double at = 0;
  void point(int i) { if (i == hover) return; last = hover; hover = i; lit = 0; }
  // Moves on to `now` (ms). Returns true while another frame is needed, so an idle bar draws nothing.
  bool step(double now, float current, bool animate) {
    float dt = at ? (std::min)(float(now - at), 40.f) : 16.f;
    if (!animate || mark < 0) mark = current;
    if (!animate) lit = 1;
    lit = (std::min)(1.f, lit + dt / 120);
    mark += (current - mark) * (1 - std::exp(-dt / 55));
    if (std::abs(current - mark) < .01f) mark = current;
    bool more = lit < 1 || mark != current;
    at = more ? now : 0;
    return more;
  }
};

constexpr float BarHeight = 36, FlyoutWidth = 348, DockHeight = 58, DockGap = 8;
// From this width the main bar also shows the open windows, music buttons and the next appointment.
constexpr float WideBar = 2200;
constexpr struct { wchar_t const *id, *glyph; } LightIcons[] = {{L"bulb", icon::Bulb}, {L"ceiling", icon::Light}, {L"desk", icon::Desk},
  {L"bars", icon::Bars}, {L"strip", icon::Strip}, {L"monitor", icon::Monitor}};
constexpr int KelvinLow = 2000, KelvinHigh = 9000, LightRows = 5, SceneRows = 8, EditRows = 5, NoteRows = 6, DownloadRows = 7, PluginRows = 10, EventRows = 3, StartRows = 10, FxRows = 7, SettingRows = 7;
constexpr struct { wchar_t const *id, *name; } LightModes[] = {{L"", L"Color"}, {L"screen", L"DreamView"}, {L"breathe", L"Breathe"},
  {L"cycle", L"Cycle"}, {L"wave", L"Wave"}, {L"candle", L"Candle"}, {L"html:", L"Effects"}};
constexpr unsigned MatchColors[] = {0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0x853DDD, 0xED4575};
constexpr struct { wchar_t const *id, *name; } Areas[] = {{L"all", L"All"}, {L"left", L"Left"}, {L"right", L"Right"}, {L"top", L"Top"}, {L"bottom", L"Bottom"}};
inline wchar_t const* light_icon(Light const& l) {
  for (auto& i : LightIcons) if (l.icon == i.id) return i.glyph;
  return icon::Bulb;
}
inline unsigned white(int k) { float t = float(k - KelvinLow) / (KelvinHigh - KelvinLow); return t < .5f ? mix(0xFFB05E, 0xFFFFFF, t * 2) : mix(0xFFFFFF, 0xBFD6FF, t * 2 - 1); }
inline unsigned shown(Light const& l) { return l.kelvin ? white(l.kelvin) : l.color; }
inline std::wstring mode(Light const& l) {
  if (!l.online) return L"Not reachable";
  if (!l.busy.empty()) return L"Used by " + l.busy;
  if (l.usb && !l.own) return L"Its own lighting";
  if (!l.on) return L"Off";
  if (l.follow) return L"DreamView";
  if (!l.effect_name.empty()) return l.effect_name;
  for (auto& e : LightModes) if (!l.effect.empty() && l.effect == e.id) return e.name;
  if (l.kelvin) return l.kelvin < 3500 ? L"Warm white" : l.kelvin < 5500 ? L"White" : L"Cool white";
  float h = 0, s, v;
  to_hsv(l.color, h, s, v);
  if (s < .15f) return L"White";
  constexpr wchar_t const* names[] = {L"Red", L"Orange", L"Yellow", L"Green", L"Green", L"Teal", L"Cyan", L"Blue", L"Blue", L"Purple", L"Pink", L"Rose"};
  return names[int(h * 12 + .5f) % 12];
}
constexpr unsigned Paints[] = {0xFF3B30, 0xFF6B5E, 0xFF8A2B, 0xFFB000, 0xFFD6A5, 0xFFFFFF, 0x34C759, 0x5FD39A, 0x25B7EF, 0x3D6BFF, 0x5565E8, 0xAA89EF, 0xE05CC8, 0xF2BDB8};
constexpr unsigned Swatches[] = {0xFFD6A5, 0xFF6B5E, 0xF2BDB8, 0xAA89EF, 0x25B7EF, 0x5FD39A, 0xFFFFFF};

inline wchar_t const* volume_icon(Model const& m) {
  return !m.audio || m.muted || m.volume <= 0 ? icon::Mute : m.volume < .34f ? icon::Vol1 : m.volume < .67f ? icon::Vol2 : icon::Vol3;
}
inline wchar_t const* network_icon(Model const& m) {
  return m.net == Net::Wifi ? icon::Wifi : m.net == Net::Wired ? icon::Wired : icon::Offline;
}
inline std::wstring percent(float v) { return std::to_wstring(int(std::lround(v * 100))) + L"%"; }

class Painter {
  Canvas& c;
  View& v;
 public:
  Painter(Canvas& canvas, View& view) : c(canvas), v(view) { v.hits.clear(); }
  bool hot() const { return v.hover == int(v.hits.size()) - 1; }
  float glow() const { return hot() ? v.lit : v.last == int(v.hits.size()) - 1 ? 1 - v.lit : 0; }
  // Corners: 24 for the glass of a panel, 12 for what floats (the theme's radius), 8 for what lies on it.
  // Only the bar's pills, switches and round marks are fully round, as they are in Windows.
  float inner() const { return c.theme.radius * 2 / 3; }
  // Registers a control and draws its shared hover and keyboard focus treatment.
  void control(Rect r, Act a, int arg = 0, float rest = 0) { control(r, a, arg, rest, inner()); }
  void control(Rect r, Act a, int arg, float rest, float radius) {
    v.hits.push_back({r, a, arg});
    float alpha = rest + .09f * glow();
    if (alpha > 0) c.layer(r, radius, alpha);
    if (v.focus == int(v.hits.size()) - 1) c.outline(r, radius, c.theme.accent, 1, 2);
  }
  // A track that shows what each position gives, for colours.
  void picker(Rect r, float value, Act a, std::vector<unsigned> const& colors, unsigned now, bool active) {
    v.hits.push_back({r, a});
    float y = (r.top + r.bottom) / 2, x = r.left + (r.right - r.left) * std::clamp(value, 0.f, 1.f);
    c.gradient({r.left - 5, y - 5, r.right + 5, y + 5}, 5, colors);
    if (active) { c.dot(x, y, hot() ? 10.f : 9.f, 0xFFFFFF); c.dot(x, y, 6.5f, now); }
    if (v.focus == int(v.hits.size()) - 1) c.outline({r.left - 9, y - 10, r.right + 9, y + 10}, 10, c.theme.accent, 1, 2);
  }
  void slider(Rect r, float value, Act a, bool enabled) {
    if (enabled) v.hits.push_back({r, a});
    float y = (r.top + r.bottom) / 2, x = r.left + (r.right - r.left) * std::clamp(value, 0.f, 1.f);
    c.layer({r.left, y - 2, r.right, y + 2}, 2, .16f);
    c.fill({r.left, y - 2, x, y + 2}, 2, c.theme.accent, enabled ? 1 : .35f);
    if (enabled) {
      bool on = hot() || v.focus == int(v.hits.size()) - 1;
      c.dot(x, y, on ? 8.f : 7.f, c.theme.accent);
    }
  }
  void toggle(float right, float y, bool on, Act a, int arg) {
    Rect r{right - 36, y - 10, right, y + 10};
    v.hits.push_back({r, a, arg});
    if (on) c.fill(r, 10, c.theme.accent); else c.layer(r, 10, hot() ? .26f : .18f);
    c.dot(on ? right - 10 : right - 26, y, 6, on ? c.theme.surface : c.theme.text, on ? 1.f : .8f);
    if (v.focus == int(v.hits.size()) - 1) c.outline({r.left - 3, r.top - 3, r.right + 3, r.bottom + 3}, 13, c.theme.accent, 1, 2);
  }

  static constexpr float Top = 4, Bottom = 32;
  // The one surface everything floats on: near-black, a fine light edge, no box around the whole.
  void plate(Rect r) { plate(r, c.theme.radius); }
  void plate(Rect r, float radius) {
    c.fill(r, radius, c.theme.dark() ? mix(c.theme.surface, 0, .3f) : c.theme.surface, (std::max)(c.theme.opacity, .94f));
    c.outline(r, radius, c.theme.text, .1f);
  }
  void pill(float x0, float x1) {
    plate({x0, Top, x1, Bottom}, 14);
  }
  // DWM blurs what is behind the window; this darkens it a little, so the plates stand out on any wallpaper.
  // With transparency off there is no sheet, only the plates.
  void glass() { if (c.theme.drawn_glass) c.clear(.97f, mix(c.theme.surface, c.theme.text, .16f)); else if (c.theme.opacity < 1) c.clear(.28f); else c.clear_transparent(); }
  void bar(Model const& m, float width, bool primary) {
    glass();
    float x = 8, right = width - 8;
    bool wide_bar = primary && width >= WideBar;

    // The switcher is on the main monitor only: Windows switches all monitors at once.
    int n = std::clamp(m.desktops, 1, 10);
    float cw = c.measure(m.time, true), dw = c.measure(m.date), all = cw + dw + 36;
    float w = n * 25.f + 15 + 24, d = (width - w) / 2, middle = primary ? d - 4 : right - all; // Where the left part has to end.
    if (primary) {
      // Numbered chips. The active one is a wide light pill that glides to the next; + adds a workspace.
      pill(d - 4, d + w + 4);
      float at = v.mark < 0 ? float(m.current) : std::clamp(v.mark, 0.f, float(n - 1));
      c.fill({d + at * 25, Top + 4, d + at * 25 + 37, Bottom - 4}, 10, c.theme.accent);
      for (int i = 0; i < n; i++) {
        float now = (std::max)(0.f, 1 - std::abs(i - at)), cell = 22 + 15 * now;
        control({d, Top + 4, d + cell, Bottom - 4}, Act::Desktop, i, .1f * (1 - now), 10);
        c.draw(std::to_wstring(i + 1), {d, Top, d + cell, Bottom}, Align::Center, mix(c.theme.text, c.theme.surface, now), .7f + .3f * now, c.theme.size - 2, true, false);
        d += cell + 3;
      }
      control({d, Top + 4, d + 22, Bottom - 4}, Act::DesktopAdd, 0, 0, 10);
      c.glyph(icon::Add, {d, Top, d + 22, Bottom}, c.theme.text, .6f, 9);
    }
    pill(x, x + 76);
    control({x, Top, x + 38, Bottom}, Act::Launcher, 0, 0, 14);
    c.glyph(icon::Apps, {x, Top, x + 38, Bottom}, c.theme.accent, 1, 15);
    control({x + 38, Top, x + 76, Bottom}, Act::Search, 0, 0, 14);
    c.glyph(icon::Search, {x + 38, Top, x + 76, Bottom}, c.theme.text, .9f, 13);
    x += 84;
    // The tray first, then plugins: one icon each, with its own dropdown.
    {
      auto slots = shelf(m);
      while (slots.size() > 1 && x + slots.size() * 34.f + 16 > middle) slots.pop_back();
      int k = int(slots.size());
      pill(x, x + k * 34 + 8);
      for (int i = 0; i < k; i++) {
        Rect r{x + 4 + i * 34, Top, x + 38 + i * 34, Bottom};
        control(r, slots[i].act, slots[i].arg, 0, 14);
        if (slots[i].act == Act::Tray) c.glyph(icon::Chevron, r, c.theme.accent, 1, 12); else slot(m, slots[i], r, 16);
        if (slots[i].act == Act::Plugin && m.plugins[slots[i].arg].busy) c.dot(r.right - 8, Top + 7, 2.5f, c.theme.inactive);
      }
      x += k * 34 + 16;
    }
    // What is playing. A click plays or pauses.
    if (wide_bar) x += music(m, x, (middle - x) * .6f);
    auto song = m.artist.empty() ? m.track : m.track + L" \u00B7 " + m.artist;
    float p = (std::min)({c.measure(song, false, -1) + 48, 300.f, middle - 20 - x});
    if (primary && !wide_bar && !m.track.empty() && p > 90) {
      pill(x, x + p);
      control({x, Top, x + p, Bottom}, Act::MediaPlay, 0, 0, 14);
      c.glyph(m.playing ? icon::Pause : icon::Play, {x + 6, Top, x + 32, Bottom}, c.theme.accent, 1, 12);
      c.text(song, {x + 36, Top, x + p - 12, Bottom}, Align::Left, .8f, false, -1);
    }
    if (wide_bar) open_apps(m, x + 12, middle - 8);

    x = right;
    pill(x - all, x);
    control({x - all, Top, x, Bottom}, Act::Clock, 0, 0, 15);
    c.text(m.date, {x - all + 14, Top, x - cw - 14, Bottom}, Align::Left, .7f);
    c.text(m.time, {x - cw - 14, Top, x, Bottom}, Align::Left, 1, true);
    x -= all + 8;
    if (!primary) return;

    float limit = middle + w + 20; // Parts are left out, least important last in line, where the bar is short.
    // Shortcuts sit bare on the glass, so the pills stay the things with a value.
    for (auto [g, act] : {std::pair{icon::Bell, Act::Notifications}, {icon::Down, Act::Downloads}, {icon::Snip, Act::Snip}, {icon::Clipboard, Act::Clipboard}, {icon::Gear, Act::LumaSettings}, {icon::Sparkles, Act::LumaAI}}) {
      if (width < 1200 && (act == Act::Snip || act == Act::Clipboard)) continue;
      control({x - 28, Top, x, Bottom}, act, 0, 0, 14);
      c.glyph(g, {x - 28, Top, x, Bottom}, c.theme.text, .9f, g[0] == 1 ? 17.f : 14.f); // Tabler leaves a margin around its icons.
      if (act == Act::Notifications && m.unseen) c.dot(x - 8, Top + 7, 3, 0xFF6B5E);
      if (act == Act::Downloads && (m.downloading || m.downloaded)) c.dot(x - 8, Top + 7, 3, m.downloading ? 0x25B7EF : 0x5FD39A);
      x -= 30;
    }
    x -= 6;

    // One button for everything the panel holds: connection, sound, battery, and the room's real light colours.
    std::vector<unsigned> lit;
    for (auto& l : m.lights) if (l.on && l.online && lit.size() < 4) lit.push_back(shown(l));
    struct Part { wchar_t const* g; std::wstring text; bool on; };
    std::vector<Part> parts{{network_icon(m), L"", m.net != Net::None}};
    if (m.bluetooth > 0) parts.push_back({icon::Bluetooth, L"", true});
    parts.push_back({volume_icon(m), m.audio && !m.muted ? percent(m.volume) : L"", m.audio && !m.muted});
    if (m.battery >= 0) parts.push_back({icon::Battery, std::to_wstring(m.battery) + L"%", true});
    parts.push_back({icon::Bulb, L"", !lit.empty()});
    auto wide = [&](Part const& p) { return p.text.empty() ? 26.f : 30 + (p.g == icon::Battery ? c.measure(p.text, true, -1) : c.measure(L"100%", true, -1)); };
    float all_w = 14 + (lit.empty() ? 0 : lit.size() * 9.f + 3);
    for (auto& p : parts) all_w += wide(p);
    pill(x - all_w, x);
    control({x - all_w, Top, x, Bottom}, Act::Quick, 0, 0, 14);
    float q = x - all_w + 7;
    for (auto& p : parts) {
      c.glyph(p.g, {q, Top, q + 26, Bottom}, c.theme.text, p.on ? 1 : .5f, 14);
      if (!p.text.empty()) c.text(p.text, {q + 27, Top, q + wide(p), Bottom}, Align::Left, .9f, true, -1);
      q += wide(p);
    }
    for (size_t i = 0; i < lit.size(); i++) c.dot(q + 5 + i * 9.f, (Top + Bottom) / 2, 3, lit[i]);
    x -= all_w + 8;
    if (x - 236 < limit) return; // No room beside the workspaces.
    if (wide_bar) {
      if (float all = stats_width(m); x - all - 340 > limit) { stats(m, x - all, x); x -= all; }
      else { load_pill(m, x - 236, x); x -= 236; meter(L"MEM", m.memory, x += 224); meter(L"CPU", m.cpu, x); x -= 12; }
      float left = middle + w + 16;
      left = weather_pill(m, left, x - 12);
      next_event(m, left, x - 12);
      return;
    }
    load_pill(m, x - 236, x);
    x -= 12;
    meter(L"MEM", m.memory, x);
    meter(L"CPU", m.cpu, x);
  }
  static std::wstring clock(double t) { wchar_t s[16]; swprintf_s(s, L"%d:%02d", int(t) / 60, int(t) % 60); return s; }
  // Cover, buttons, title and how far the song is. Returns the width it took.
  float music(Model const& m, float x, float room) {
    if (m.track.empty() || room < 260) return 0;
    float y = (Top + Bottom) / 2, name = c.measure(m.track, true, -1) + 2, by = m.artist.empty() ? 0 : c.measure(m.artist, false, -1) + 10;
    float line = m.song_length > 0 && room > 440 ? 214.f : 0, w = (std::min)({126 + (std::max)(name + by, 180.f) + 14 + line, 680.f, room}), end = x + w - 14 - line;
    pill(x, x + w);
    control({x, Top, x + 34, Bottom}, Act::MediaPlay, 0, 0, 14);
    if (m.cover) c.picture(m.cover, {x + 6, Top + 2, x + 30, Bottom - 2}, 5);
    else { c.dot(x + 18, y, 12, c.theme.text, .16f); c.dot(x + 18, y, 8, c.theme.surface, .7f); c.dot(x + 18, y, 4.5f, c.theme.accent, .9f); c.dot(x + 18, y, 1.3f, c.theme.surface); } // A record, where the player gives no cover.
    float b = x + 34;
    for (auto [g, a] : {std::pair{icon::Previous, Act::MediaBack}, {m.playing ? icon::Pause : icon::Play, Act::MediaPlay}, {icon::Skip, Act::MediaSkip}}) {
      control({b, Top + 2, b + 28, Bottom - 2}, a, 0, 0, 12);
      c.glyph(g, {b, Top, b + 28, Bottom}, a == Act::MediaPlay ? c.theme.accent : c.theme.text, .95f, 12);
      b += 28;
    }
    b += 6;
    float cut = (std::min)(b + name, end);
    c.text(m.track, {b, Top, cut, Bottom}, Align::Left, 1, true, -1);
    if (by && end - cut > 40) c.text(m.artist, {cut + 8, Top, end, Bottom}, Align::Left, .6f, false, -1);
    if (line) {
      float l = end + 52, r = x + w - 52;
      c.text(clock(m.song_at), {end + 6, Top, l - 8, Bottom}, Align::Right, .7f, false, -2);
      c.layer({l, y - 1.5f, r, y + 1.5f}, 2, .16f);
      c.fill({l, y - 1.5f, l + (r - l) * float(std::clamp(m.song_at / m.song_length, 0., 1.)), y + 1.5f}, 2, c.theme.accent);
      c.text(clock(m.song_length), {r + 8, Top, x + w - 8, Bottom}, Align::Left, .7f, false, -2);
    }
    return w + 8;
  }
  // Small live graphs. Each bar is one reading, two seconds apart; the network's height goes by its own busiest moment.
  static constexpr float Cell = 142, NetCell = 172;
  // What the PC is doing. It opens the Activity panel, and has a dot while something there is unusual.
  void load_pill(Model const& m, float x, float right) {
    pill(x, right);
    control({x, Top, right, Bottom}, Act::Activity, 0, 0, 14);
    if (m.alarm) c.dot(x + 8, Top + 7, 3, 0xFFB000);
  }
  static float stats_width(Model const& m) { return Cell * (m.gpu < 0 ? 2 : 3) + NetCell + 12; }
  static std::wstring speed(float bytes) {
    wchar_t s[32];
    float k = bytes / 1024;
    if (k < 1000) swprintf_s(s, L"%.0f KB/s", k); else swprintf_s(s, k < 102400 ? L"%.1f MB/s" : L"%.0f MB/s", k / 1024);
    return s;
  }
  void stats(Model const& m, float x, float right) {
    load_pill(m, x, right);
    x += 12;
    float busiest = 128 * 1024;
    for (float v : m.past[3]) busiest = (std::max)(busiest, v);
    struct Part { wchar_t const* name; int i; float now; unsigned color; } const parts[] = {{L"CPU", 0, m.cpu, 0x2FB4C6}, {L"GPU", 1, m.gpu, 0xF2A65A}, {L"MEM", 2, m.memory, c.theme.inactive}, {L"NET", 3, 0, 0xB9A3EB}};
    for (auto& p : parts) {
      if (p.now < 0) continue;
      c.text(p.name, {x, Top, x + 28, Bottom}, Align::Left, .5f, false, -2);
      float l = x + 30, low = Bottom - 7, high = low - Top - 7;
      auto& past = m.past[p.i];
      c.layer({l, low, l + Model::Past * 2.f, low + 1}, 0, .14f);
      for (size_t k = 0; k < past.size(); k++) {
        float v = std::clamp(p.i == 3 ? past[k] / busiest : past[k], 0.f, 1.f), at = l + (Model::Past - past.size() + k) * 2.f;
        c.fill({at, low - (std::max)(1.f, high * v), at + 1.5f, low}, 0, p.i != 3 && v > .9f ? 0xFF6B5E : p.color, .9f);
      }
      l += Model::Past * 2.f;
      c.text(p.i == 3 ? speed(m.down + m.up) : percent(p.now), {l + 6, Top, x + (p.i == 3 ? NetCell : Cell) - 8, Bottom}, Align::Left, .85f, false, -1);
      x += p.i == 3 ? NetCell : Cell;
    }
  }
  // WMO weather codes, as Open-Meteo gives them. Tabler icons; without that font there are only words.
  static wchar_t const* sky(Weather::Hour const& h) {
    if (h.code <= 1) return h.day ? L"\x1\xEB30" : L"\x1\xEAF8";
    if (h.code <= 3) return L"\x1\xEA76";
    if (h.code <= 48) return L"\x1\xECD9";
    if (h.code >= 95) return L"\x1\xEA74";
    return (h.code >= 71 && h.code <= 77) || h.code == 85 || h.code == 86 ? L"\x1\xEA73" : L"\x1\xEA72";
  }
  static wchar_t const* words(int code) {
    return code == 0 ? L"Clear" : code == 1 ? L"Mostly clear" : code == 2 ? L"Partly cloudy" : code == 3 ? L"Cloudy" : code <= 48 ? L"Fog" : code <= 57 ? L"Drizzle" : code <= 67 ? L"Rain" :
      code <= 77 ? L"Snow" : code <= 82 ? L"Showers" : code <= 86 ? L"Snow showers" : L"Thunderstorm";
  }
  static std::wstring degrees(int t) { return std::to_wstring(t) + L"\u00B0"; }
  static std::wstring hour(int h) { wchar_t s[8]; swprintf_s(s, L"%02d:00", h); return s; }
  // Now and, with room, every third hour. Returns where the next pill may begin.
  float weather_pill(Model const& m, float left, float right) {
    auto& f = m.weather;
    bool ready = f.state == Weather::Ready;
    auto now = ready ? degrees(f.now.temp) : f.state == Weather::None ? std::wstring(L"Set weather") : std::wstring(L"Weather");
    float text = c.measure(now, true, -1) + 2, w = 46 + text;
    if (right - left < w) return left;
    std::vector<Weather::Hour> later;
    if (ready) for (size_t i = 2; i < f.hours.size() && right - left - w - 84 > 290; i += 3) { later.push_back(f.hours[i]); w += 84; }
    pill(left, left + w);
    control({left, Top, left + w, Bottom}, Act::WeatherOpen, 0, 0, 14);
    c.glyph(sky(ready ? f.now : Weather::Hour{0, 0, 3}), {left + 6, Top, left + 32, Bottom}, c.theme.accent, 1, 16);
    c.text(now, {left + 35, Top, left + 36 + text, Bottom}, Align::Left, 1, true, -1);
    float x = left + 46 + text;
    for (auto& h : later) {
      c.text(std::to_wstring(h.hour) + L"h", {x - 2, Top, x + 24, Bottom}, Align::Right, .5f, false, -2);
      c.glyph(sky(h), {x + 25, Top, x + 47, Bottom}, c.theme.text, .8f, 14);
      c.text(degrees(h.temp), {x + 48, Top, x + 82, Bottom}, Align::Left, .8f, false, -1);
      x += 84;
    }
    return left + w + 8;
  }
  // The programs with a window, beside the workspaces. Without room for every name only the active one keeps its own.
  void open_apps(Model const& m, float left, float right) {
    std::vector<int> open;
    for (int i = 0; i < int(m.apps.size()); i++) if (!m.apps[i].windows.empty()) open.push_back(i);
    bool names = true;
    auto cell = [&](App const& a) { return names || a.active ? 44 + (std::min)(c.measure(a.name, a.active, -1) + 1, 150.f) : 36.f; };
    auto total = [&] { float t = 8; for (int i : open) t += cell(m.apps[i]); return t; };
    if (total() > right - left) names = false;
    while (!open.empty() && total() > right - left) open.pop_back();
    if (open.empty()) return;
    float x = right - total();
    pill(x, right);
    x += 4;
    for (int i : open) {
      auto& a = m.apps[i];
      float w = cell(a);
      control({x, Top + 3, x + w, Bottom - 3}, Act::App, i, a.active ? .14f : 0, 11);
      mark(a.icon, a.glyph, a.name, {x + 4, Top, x + 32, Bottom}, 16, a.active ? 1 : .8f);
      if (names || a.active) c.text(a.name, {x + 35, Top, x + w - 6, Bottom}, Align::Left, a.active ? 1 : .7f, a.active, -1);
      x += w;
    }
  }
  // The first entry that has not begun, up to a week ahead. -1 when there is none.
  static int days_until(int from, int to) {
    using namespace std::chrono;
    auto at = [](int d) { return sys_days(year(d / 10000) / month(unsigned(d / 100 % 100)) / day(unsigned(d % 100))); };
    return int((at(to) - at(from)).count());
  }
  static int next_of(Model const& m) {
    int best = -1;
    for (int i = 0; i < int(m.events.size()); i++) {
      auto& e = m.events[i];
      if (e.day < m.today || (e.day == m.today && e.minute >= 0 && e.minute < m.minute) || days_until(m.today, e.day) > 7) continue;
      // An entry with a time goes before one for the whole day.
      auto rank = [](Event const& v) { return std::pair(v.day, v.minute < 0 ? 24 * 60 : v.minute); };
      if (best < 0 || rank(e) < rank(m.events[best])) best = i;
    }
    return best;
  }
  void next_event(Model const& m, float left, float right) {
    int i = next_of(m);
    if (i < 0) return;
    auto& e = m.events[i];
    int ahead = days_until(m.today, e.day);
    wchar_t t[8]{};
    if (e.minute >= 0) swprintf_s(t, L"%02d:%02d", e.minute / 60, e.minute % 60);
    std::wstring when = ahead == 0 ? L"Today" : ahead == 1 ? L"Tomorrow" : ahead == 7 ? L"In a week" : m.weekday[(std::chrono::weekday(std::chrono::sys_days(std::chrono::year(e.day / 10000) / std::chrono::month(unsigned(e.day / 100 % 100)) / std::chrono::day(unsigned(e.day % 100)))).iso_encoding()) - 1];
    if (t[0]) when = ahead ? when + L" " + t : t;
    float ww = c.measure(when, true, -1), w = (std::min)({ww + c.measure(e.text, false, -1) + 58, 380.f, right - left});
    if (w < ww + 90) return;
    pill(left, left + w);
    control({left, Top, left + w, Bottom}, Act::NextEvent, i, 0, 14);
    c.glyph(icon::Calendar, {left + 6, Top, left + 32, Bottom}, c.theme.accent, 1, 13);
    c.text(when, {left + 36, Top, left + 37 + ww, Bottom}, Align::Left, 1, true, -1);
    c.text(e.text, {left + 45 + ww, Top, left + w - 10, Bottom}, Align::Left, .8f, false, -1);
  }
  // The movable things: the tray button, plugins and the programs' tray icons.
  struct Slot { Act act; int arg; };
  static std::wstring key(Model const& m, Act a, int i) {
    if (a == Act::Tray) return L"tray";
    // The games from Nexus take the place of Steam's menu, also where that was moved to.
    if (a == Act::Plugin && i < int(m.plugins.size())) return L"plugin:" + (m.plugins[i].source == L"nexus" ? L"Steam" : m.plugins[i].name);
    return a == Act::TrayItem && i < int(m.tray.size()) ? m.tray[i].key : L"";
  }
  // A plugin stands for its program: Steam shows once, a left click opens Luma's menu, a right click the program's own.
  static bool stands_for(Plugin const& p, TrayIcon const& t) { return !_wcsicmp(t.key.substr(0, t.key.find(L'|')).c_str(), (p.source == L"nexus" ? L"Nexus Launcher.exe" : p.name + L".exe").c_str()); }
  static bool doubled(Model const& m, TrayIcon const& t) { return std::any_of(m.plugins.begin(), m.plugins.end(), [&](auto& p) { return stands_for(p, t); }); }
  static int tray_of(Model const& m, Hit const& h) {
    if (h.act == Act::TrayItem) return h.arg < int(m.tray.size()) ? h.arg : -1;
    if (h.act == Act::Plugin && h.arg < int(m.plugins.size())) for (int i = 0; i < int(m.tray.size()); i++) if (stands_for(m.plugins[h.arg], m.tray[i])) return i;
    return -1;
  }
  static std::vector<Slot> shelf(Model const& m) { // A closed program's icon is skipped but keeps its place.
    std::vector<Slot> out;
    for (auto& k : m.shelf) {
      if (k == L"tray") out.push_back({Act::Tray, 0});
      for (int i = 0; i < int(m.plugins.size()); i++) if (key(m, Act::Plugin, i) == k) out.push_back({Act::Plugin, i});
      for (int i = 0; i < int(m.tray.size()); i++) if (m.tray[i].key == k && !doubled(m, m.tray[i])) out.push_back({Act::TrayItem, i});
    }
    return out;
  }
  static std::vector<Slot> drawer(Model const& m) {
    std::vector<Slot> out;
    auto on_bar = [&](Slot s) { return std::find(m.shelf.begin(), m.shelf.end(), key(m, s.act, s.arg)) != m.shelf.end(); };
    auto rank = [&](Slot s) { return std::find(m.tray_order.begin(), m.tray_order.end(), key(m, s.act, s.arg)) - m.tray_order.begin(); };
    for (int i = 0; i < int(m.plugins.size()); i++) if (Slot s{Act::Plugin, i}; !on_bar(s)) out.push_back(s);
    for (int i = 0; i < int(m.tray.size()); i++) if (Slot s{Act::TrayItem, i}; !on_bar(s) && !doubled(m, m.tray[i])) out.push_back(s);
    std::stable_sort(out.begin(), out.end(), [&](Slot a, Slot b) { return rank(a) < rank(b); });
    return out;
  }
  void slot(Model const& m, Slot s, Rect r, float size) {
    if (s.act == Act::Plugin) { auto& g = m.plugins[s.arg]; mark(g.icon, g.symbol.empty() ? nullptr : g.symbol.c_str(), g.name, r, size); }
    else { auto& t = m.tray[s.arg]; mark(t.image, t.glyph, t.key, r, size); }
  }
  // An app's mark: its line icon, else its own picture, else a box.
  void mark(com_ptr<IWICBitmap> const& image, wchar_t const* glyph, std::wstring const& /*name*/, Rect r, float size, float alpha = 1) {
    float x = (r.left + r.right) / 2, y = (r.top + r.bottom) / 2;
    if (glyph) c.glyph(glyph, r, c.theme.accent, alpha, size + (glyph[0] == 1 ? 2.f : glyph[0] == 2 ? -3.f : 0)); // Tabler leaves a margin around its icons, logos fill theirs.
    else if (image) c.image(image, {x - size / 2 - 1, y - size / 2 - 1, x + size / 2 + 1, y + size / 2 + 1}, 0, alpha);
    else c.glyph(icon::Box, r, c.theme.accent, alpha, size);
  }
  void meter(wchar_t const* name, float value, float& x) {
    float y = (Top + Bottom) / 2;
    c.text(percent(value), {x - 32, Top, x, Bottom}, Align::Right, .8f, false, -1);
    x -= 38;
    c.layer({x - 36, y - 1.5f, x, y + 1.5f}, 2, .16f);
    c.fill({x - 36, y - 1.5f, x - 36 + (std::max)(2.f, 36 * value), y + 1.5f}, 2, value > .9f ? 0xFF6B5E : c.theme.inactive);
    x -= 42;
    c.text(name, {x - 26, Top, x, Bottom}, Align::Right, .5f, false, -2);
    x -= 34;
  }

  static float dock_cell(size_t n, float room) { return std::clamp((room - 24) / (n + 1), 30.f, 54.f); }
  static float dock_width(Model const& m, float room) { return dock_cell(m.apps.size(), room) * (m.apps.size() + 1) + 24; }
  // One near-black pill like those on the top bar, with nothing around it.
  void dock(Model const& m, float room) {
    c.clear_transparent();
    plate({0, 0, dock_width(m, room), DockHeight});
    float cell = dock_cell(m.apps.size(), room), x = 6;
    control({x, 6, x + cell, 52}, Act::Launcher);
    c.glyph(icon::Apps, {x, 6, x + cell, 52}, c.theme.accent, 1, 22);
    x += cell + 5;
    c.layer({x, 17, x + 1, 41}, 0, .2f);
    x += 6;
    for (int i = 0; i < int(m.apps.size()); i++, x += cell) {
      auto& a = m.apps[i];
      control({x + 1, 6, x + cell - 1, 52}, Act::App, i, a.active ? .12f : 0);
      float lift = 2 * glow(), mid = x + cell / 2;
      mark(a.icon, a.glyph, a.name, {x, 4 - lift, x + cell, 50 - lift}, 24 + lift, a.windows.empty() ? .75f : 1);
      if (a.active) c.fill({mid - 7, 47.5f, mid + 7, 50}, 1.25f, c.theme.accent);
      else if (a.windows.size() == 1) c.dot(mid, 48.5f, 1.8f, c.theme.text, .7f);
      else if (a.windows.size() > 1) { c.dot(mid - 3, 48.5f, 1.8f, c.theme.text, .7f); c.dot(mid + 3, 48.5f, 1.8f, c.theme.text, .7f); }
    }
  }

  static constexpr float SearchWidth = 620, PopupWidth = 260, PopupHeight = 46, NoticeWidth = 340, NoticeHeight = 62, StartWidth = 744, StartHeight = 520;
  static constexpr int AskRows = 8, AskLines = 16;
  static float ask_height(Query const& q) {
    auto& a = q.ask;
    float h = 64 + 12 + 12;
    if (!a.note.empty()) h += 24;
    if (!a.command.empty()) h += a.command.size() * 17.f + 20;
    if (!a.warning.empty()) h += 24;
    if (a.state == Ask::Done && a.files) h += (std::min)(AskRows, int(q.found.size())) * 48.f + 4;
    if (!a.text.empty()) h += (std::min)(AskLines, int(a.text.size())) * 17.f + 8;
    if (a.state == Ask::Fetching) h += 16;
    return h + 30;
  }
  void asking(Query const& q) {
    auto& a = q.ask;
    plate({0, 64, SearchWidth, ask_height(q)});
    float y = 76, L = 20, R = SearchWidth - 20;
    if (!a.note.empty()) { c.text(a.note, {L, y, R, y + 20}, Align::Left, 1, true); y += 24; }
    if (!a.command.empty()) {
      c.layer({L - 8, y, R + 8, y + a.command.size() * 17.f + 12}, inner(), .07f);
      for (auto& l : a.command) { c.code(l, {L, y + 6, R + 6, y + 23}, .9f); y += 17; }
      y += 20;
    }
    if (!a.warning.empty()) {
      c.glyph(L"\xE7BA", {L - 4, y, L + 16, y + 20}, 0xFFB000, 1, 13);
      c.text(a.warning, {L + 22, y, R, y + 20}, Align::Left, .9f, false, -1); y += 24;
    }
    if (a.state == Ask::Done && a.files) {
      for (int i = q.scroll; i < (std::min)(q.scroll + AskRows, int(q.found.size())); i++) { found_row(q, i, y); y += 48; }
      y += 4;
    }
    if (!a.text.empty()) {
      for (int i = a.files ? 0 : q.scroll; i < (std::min)((a.files ? 0 : q.scroll) + AskLines, int(a.text.size())); i++) { c.code(a.text[i], {L, y, R + 6, y + 17}, .9f); y += 17; }
      y += 8;
    }
    if (a.state == Ask::Fetching) { c.layer({L, y + 2, R, y + 6}, 2, .2f); c.fill({L, y + 2, L + (R - L) * a.share, y + 6}, 2, c.theme.accent); y += 16; }
    bool go = a.state == Ask::Review || a.state == Ask::Offer || a.state == Ask::Failed;
    wchar_t const* press = a.state == Ask::Review ? L"Run   \x21B5" : a.state == Ask::Offer ? L"Download   \x21B5" : L"Try again   \x21B5";
    c.text(a.message, {L, y + 2, go ? R - 130 : R, y + 28}, Align::Left, .6f, false, -1);
    if (!a.kept.empty()) { control({R - 150, y + 2, R + 8, y + 28}, Act::AskKept, 0, .08f); c.text(L"Overwritten files", {R - 150, y + 2, R + 8, y + 28}, Align::Center, 1, false, -1); }
    if (go) { control({R - 118, y + 2, R + 8, y + 28}, Act::AskGo, 0, .14f); c.text(press, {R - 118, y + 2, R + 8, y + 28}, Align::Center, 1, true, -1); }
  }
  void found_row(Query const& q, int i, float y) {
    auto& f = q.found[i];
    control({6, y, SearchWidth - 6, y + 46}, Act::Result, i, i == q.pick ? .12f : 0);
    mark(f.icon, f.glyph, f.name, {14, y, 50, y + 46}, 19);
    c.text(f.name, {60, y, 360, y + 46}, Align::Left, 1, i == q.pick);
    c.text(f.note, {370, y, SearchWidth - 20, y + 46}, Align::Right, .5f, false, -1);
  }
  static float search_width(Query const& q) { return q.start ? StartWidth : SearchWidth; }
  static float search_height(Query const& q) { return q.start ? StartHeight : q.ask.state ? ask_height(q) : q.text.empty() || q.ai ? 56.f : 64 + (std::max)(1, int(q.found.size())) * 48.f + 12; }
  void search(Query const& q) { on_glass(search_width(q), search_height(q), [&] { if (q.start) start(q); else results(q); }); }
  void typed(Query const& q, float width) {
    plate({0, 0, width, 52});
    c.glyph(icon::Search, {8, 0, 48, 52}, c.theme.text, .7f, 16);
    if (q.text.empty()) c.text(L"Type to search", {56, 0, width - 16, 52}, Align::Left, .45f, false, 1);
    else c.text(q.text, {50, 0, width - 16, 52}, Align::Left, 1, false, 1);
    float at = 50 + (q.text.empty() ? 0 : (std::min)(c.measure(q.text, false, 1) + 1, width - 70));
    c.fill({at, 16, at + 1.5f, 36}, 0, c.theme.accent);
  }
  // Left: search, pinned apps, session. Right: every app or recent file, or what the search finds.
  void start(Query const& q) {
    constexpr float L = 360, R = 368;
    typed(q, L);
    plate({0, 60, L, 424});
    c.text(L"Pinned", {18, 68, L, 92}, Align::Left, .6f, false, -1);
    if (q.pins.empty()) c.text(L"Right-click an app to pin it here", {0, 200, L, 230}, Align::Center, .5f, false, -1);
    for (int i = 0; i < int(q.pins.size()) && i < 16; i++) {
      float x = 8 + i % 4 * 86.f, y = 94 + i / 4 * 81.f;
      control({x, y, x + 86, y + 79}, Act::StartPin, i);
      mark(q.pins[i].icon, q.pins[i].glyph, q.pins[i].name, {x, y + 6, x + 86, y + 50}, 24 + 2 * glow());
      c.text(q.pins[i].name, {x + 5, y + 52, x + 81, y + 72}, Align::Center, .85f, false, -2);
    }
    float x = 0, w = (L - 32) / 5;
    std::wstring ask;
    for (auto& b : Session) {
      bool now = q.confirm == b.a;
      if (now) ask = b.name;
      plate({x, 432, x + w, 474});
      if (now) c.fill({x, 432, x + w, 474}, c.theme.radius, c.theme.accent);
      control({x, 432, x + w, 474}, b.a, 0, 0, c.theme.radius);
      c.glyph(b.g, {x, 432, x + w, 474}, now ? c.theme.surface : c.theme.text, .95f, 16);
      x += w + 8;
    }
    plate({0, 482, L, 520});
    if (!ask.empty()) c.text(L"Press again to " + ask, {0, 482, L, 520}, Align::Center, .9f, true, -1);
    else {
      c.glyph(icon::User, {10, 482, 38, 520}, c.theme.text, .7f, 14);
      c.text(q.user, {44, 482, 210, 520}, Align::Left, .9f, true, -1);
      x = L - 8;
      for (auto [g, i] : {std::pair{icon::Gear, 3}, {icon::Image, 2}, {icon::Down, 1}, {icon::Folder, 0}}) {
        control({x - 34, 485, x, 517}, Act::Folder, i);
        c.glyph(g, {x - 34, 485, x, 517}, c.theme.text, .85f, 15);
        x -= 36;
      }
    }

    plate({R, 0, StartWidth, StartHeight});
    auto& all = q.list();
    if (q.text.empty()) for (int i = 0; i < 2; i++) {
      Rect r{R + 8 + i * 92, 9, R + 96 + i * 92, 39};
      control(r, Act::StartTab, i, i == q.tab ? .14f : 0);
      c.text(i ? L"Recent" : L"All apps", r, Align::Center, i == q.tab ? 1 : .6f, true, -1);
    } else c.text(L"Results", {R + 20, 9, StartWidth, 39}, Align::Left, .6f, false, -1);
    if (all.empty()) c.text(q.text.empty() ? q.tab ? L"No recent files" : L"Loading" : L"Nothing found", {R, 60, StartWidth, 100}, Align::Center, .5f);
    for (int i = q.scroll; i < (std::min)(int(all.size()), q.scroll + StartRows); i++) {
      float y = 50 + (i - q.scroll) * 46.f;
      control({R + 6, y, StartWidth - 6, y + 44}, Act::StartItem, i, i == q.pick ? .12f : 0);
      mark(all[i].icon, all[i].glyph, all[i].name, {R + 12, y, R + 50, y + 44}, 18);
      auto& note = all[i].note;
      float side = q.text.empty() && !q.tab ? 0.f : 96.f;
      c.text(all[i].name, {R + 58, y, StartWidth - 18 - side, y + 44}, Align::Left, 1, i == q.pick);
      if (side) c.text(note, {StartWidth - 112, y, StartWidth - 18, y + 44}, Align::Right, .5f, false, -2);
    }
    track(StartWidth - 6, 50, 508, StartRows, int(all.size()), q.scroll);
  }
  void track(float x, float top, float bottom, int seen, int all, int at) {
    if (all <= seen) return;
    float h = (std::max)(18.f, (bottom - top) * seen / all), y = top + (bottom - top - h) * at / (all - seen);
    c.layer({x, y, x + 3, y + h}, 1.5f, .3f);
  }
  void notice(std::wstring const& title, std::wstring const& text) {
    c.clear_transparent();
    plate({0, 0, NoticeWidth, NoticeHeight});
    c.glyph(icon::Clock, {10, 0, 50, NoticeHeight}, c.theme.accent, 1, 18);
    c.text(title, {58, 10, NoticeWidth - 16, 32}, Align::Left, 1, true);
    c.text(text, {58, 31, NoticeWidth - 16, 51}, Align::Left, .7f, false, -1);
  }
  void results(Query const& q) {
    plate({0, 0, SearchWidth, 56});
    c.glyph(q.ai ? icon::Sparkles : icon::Search, {10, 0, 54, 56}, c.theme.text, .7f, q.ai ? 20.f : 17.f);
    if (q.text.empty()) c.text(q.ai ? L"Ask Luma AI to find, create or tidy something" : L"Search apps, settings and files", {64, 0, SearchWidth - 20, 56}, Align::Left, .45f, false, 3);
    std::wstring shown = q.text; // A long request shows its end, where the typing goes on.
    while (shown.size() > 20 && c.measure(shown, false, 3) > SearchWidth - (q.ai ? 162 : 82)) shown.erase(0, 4);
    if (!q.text.empty()) c.text(shown, {58, 0, SearchWidth - 20, 56}, Align::Left, 1, false, 3);
    float at = 58 + (q.text.empty() ? 0 : (std::min)(c.measure(shown, false, 3) + 1, SearchWidth - 80));
    c.fill({at, 17, at + 1.5f, 39}, 0, c.theme.accent);
    if (q.text.empty()) return;
    if (q.ask.state) { asking(q); return; }
    if (q.ai) { control({SearchWidth - 92, 12, SearchWidth - 12, 44}, Act::Result, 0, .14f); c.text(L"Ask   \x21B5", {SearchWidth - 92, 12, SearchWidth - 12, 44}, Align::Center, 1, true, -1); return; }
    plate({0, 64, SearchWidth, search_height(q)});
    if (q.found.empty()) c.text(L"Nothing found", {0, 70, SearchWidth, 118}, Align::Center, .6f);
    for (int i = 0; i < int(q.found.size()); i++) found_row(q, i, 70 + i * 48.f);
  }
  void popup(wchar_t const* glyph, float value, bool off) {
    c.clear_transparent();
    plate({0, 0, PopupWidth, PopupHeight});
    c.glyph(glyph, {10, 0, 46, PopupHeight}, c.theme.text, off ? .5f : 1, 16);
    c.layer({54, 21, 202, 25}, 2, .2f);
    if (!off) c.fill({54, 21, 54 + 148 * value, 25}, 2, c.theme.accent);
    c.text(off ? L"Muted" : percent(value), {200, 0, PopupWidth - 16, PopupHeight}, Align::Right, .9f, true, -1);
  }
  static int light_rows(Model const& m) { return (std::min)(LightRows, int(m.lights.size() + 1) / 2); }
  static int scene_rows(Model const& m) { return (std::min)(SceneRows, int(m.scenes.size())); }
  static int max_scroll(Model const& m) {
    return m.page == Page::Activity ? (std::max)(0, activity_length(m.activity) - activity_rows(m.activity))
      : m.page == Page::Lights ? (std::max)(0, int(m.lights.size() + 1) / 2 - LightRows)
      : m.page == Page::Effects ? (std::max)(0, int(m.effects.size()) - FxRows)
      : m.page == Page::Effect || m.page == Page::Setup ? (std::max)(0, int(m.fx.settings.size()) - SettingRows)
      : m.page == Page::Removed ? (std::max)(0, int(m.removed.size()) - SceneRows)
      : m.page == Page::Scenes ? (std::max)(0, int(m.scenes.size()) - SceneRows)
      : m.page == Page::SceneEdit ? (std::max)(0, int(m.open.size()) - EditRows) : m.page == Page::Notes ? (std::max)(0, int(m.notes.size()) - NoteRows)
      : m.page == Page::Downloads ? (std::max)(0, int(m.downloads.size()) - DownloadRows)
      : m.page == Page::Plugin && has_plugin(m) ? (std::max)(0, int(m.plugins[m.plugin].items.size()) - PluginRows) : 0;
  }
  static constexpr float ScreensHeight = 200; // instead of the 50 of other rows
  static bool has_screens(Model const& m) { return std::any_of(m.fx.settings.begin(), m.fx.settings.end(), [](auto& s) { return s.type == L"screens"; }); }
  // How the arrangement is shown: pixels of the desktop times .scale, from .x and .y on. Room is left around it for dragging.
  struct Fit { float scale, x, y; };
  static Fit fit(std::vector<Screen> const& all, float top) {
    int l = INT_MAX, t = INT_MAX, r = INT_MIN, b = INT_MIN;
    for (auto& s : all) { l = (std::min)(l, s.x); t = (std::min)(t, s.y); r = (std::max)(r, s.x + s.w); b = (std::max)(b, s.y + s.h); }
    if (all.empty()) return {1, 0, 0};
    float scale = (std::min)((Wide - 60) / float((std::max)(1, r - l)), (ScreensHeight - 62) / float((std::max)(1, b - t)));
    return {scale, FlyoutWidth / 2 - (l + r) / 2.f * scale, top + (ScreensHeight - 12) / 2 - (t + b) / 2.f * scale};
  }
  static bool has_device(Model const& m) { return m.device >= 0 && m.device < int(m.set().size()); }
  static bool has_plugin(Model const& m) { return m.plugin >= 0 && m.plugin < int(m.plugins.size()); }
  // The panel and the search window lie on a sheet of the same glass as the top bar, this wide around the cards.
  static constexpr float Glass = 10, SheetRadius = 24; // Glass::Radius.
  void sheet(float w, float h, float radius) { sheet(w, h, radius, mix(c.theme.surface, c.theme.text, .16f), .97f); }
  void sheet(float w, float h, float radius, unsigned rgb, float alpha) {
    c.clear_transparent();
    c.fill({0, 0, w, h}, radius, rgb, alpha);
    c.outline({0, 0, w, h}, radius, c.theme.text, .12f);
  }
  template <class F> void on_glass(float w, float h, F&& draw) {
    if (c.theme.drawn_glass) sheet(w + 2 * Glass, h + 2 * Glass, SheetRadius); else if (c.theme.own_corners) sheet(w + 2 * Glass, h + 2 * Glass, SheetRadius, c.theme.surface, .37f); else glass();
    c.origin(Glass, Glass);
    draw();
    c.origin(0, 0);
    for (auto& hit : v.hits) { hit.rect.left += Glass; hit.rect.right += Glass; hit.rect.top += Glass; hit.rect.bottom += Glass; }
  }
  static float flyout_height(Model const& m) {
    switch (m.page) {
      case Page::Lights: return (m.lightsOnline && !m.lights.empty() ? 56 + light_rows(m) * 120.f + 146 : m.lightsOnline ? 214.f : 196.f) + (m.removed.empty() ? 0.f : 42.f);
      case Page::Removed: return 66 + 44.f * (std::min)(SceneRows, int(m.removed.size()));
      case Page::Effects: return 82 + (m.effects.empty() ? 60 : (std::min)(FxRows, int(m.effects.size())) * 48.f) + 62;
      case Page::Effect: return 56 + (m.fx.missing.empty() && m.fx.error.empty() ? 0 : 40) + (std::min)(SettingRows, int(m.fx.settings.size())) * 50.f + (m.fx.light.empty() ? 108 : 82); // light: its own settings, a line of text more and a row less
      case Page::Setup: return (has_screens(m) ? ScreensHeight - 50 : 0) + 56 + (m.fx.note.empty() ? 0 : 44) + (m.fx.settings.empty() ? 46 : (std::min)(SettingRows, int(m.fx.settings.size())) * 50.f) + 10;
      case Page::Settings: return 56 + std::size(LumaRows) * 50.f + 10;
      case Page::Device: return m.in_scene ? 390.f : has_device(m) && m.set()[m.device].screen ? 590.f : 548.f;
      case Page::Activity: return ActivityHeight;
      case Page::Match: return 408.f;
      case Page::Scenes: return 56 + (m.scenes.empty() ? 56 : scene_rows(m) * 44.f) + 8 + 44 + 10;
      case Page::SceneEdit: return 126 + (std::min)(EditRows, int(m.open.size())) * 46.f + 3 * 46 + 12;
      case Page::Notes: return m.notes.empty() ? 156.f : 56 + (std::min)(NoteRows, int(m.notes.size())) * 72.f + 6;
      case Page::Calendar: return 380 + agenda(m).size() * 38.f + 48;
      case Page::Downloads: return (m.downloads.empty() ? 120.f : 56 + (std::min)(DownloadRows, int(m.downloads.size())) * 50.f) + 54;
      case Page::Tray: return drawer(m).empty() ? 116.f : 56 + tray_rows(m) * TrayCell + 40;
      case Page::Plugin: if (is_games(m)) { auto& g = m.plugins[m.plugin]; return now_height(g) + 54 + (std::max)(1.f, float(g.items.size())) * 46 + 58; }
        return 58 + (has_plugin(m) ? (std::min)(PluginRows, int(m.plugins[m.plugin].items.size())) : 0) * 46.f + 8;
      case Page::Outputs: return 56 + (std::max)(size_t(1), m.outputs.size()) * 46.f + 52;
      case Page::Weather: return 56 + (m.weather.state == Weather::Ready ? 72 + m.weather.hours.size() * 32.f : 44) + 74;
      default: return (m.track.empty() ? 428.f : 494.f) + (m.confirm == Act::None ? 0 : 42);
    }
  }
  static bool is_games(Model const& m) { return has_plugin(m) && m.plugins[m.plugin].source == L"nexus"; }
  static float now_height(Plugin const& g) { return g.now.name.empty() ? 0.f : 100.f; }
  static constexpr int TrayColumns = 6;
  static constexpr float TrayCell = 53;
  static int tray_rows(Model const& m) { return (int(drawer(m).size()) + TrayColumns - 1) / TrayColumns; }
  static std::vector<int> agenda(Model const& m) { // Indexes of the chosen day's entries, by time.
    std::vector<int> out;
    for (int i = 0; i < int(m.events.size()); i++) if (m.events[i].day == m.day) out.push_back(i);
    std::stable_sort(out.begin(), out.end(), [&](int a, int b) { return m.events[a].minute < m.events[b].minute; });
    if (int(out.size()) > EventRows) out.resize(EventRows);
    return out;
  }
  static constexpr float ActivityWidth = 744, ActivityHeight = 560;
  static float flyout_width(Model const& m) { return m.page == Page::Activity ? ActivityWidth : FlyoutWidth; }
  static int activity_rows(Activity const& a);
  static int activity_length(Activity const& a);
  void flyout(Model const& m) { on_glass(flyout_width(m), flyout_height(m), [&] { page(m); }); }
  void page(Model const& m) {
    if (m.page == Page::Overview) return overview(m);
    if (m.page == Page::Calendar) return calendar(m);
    if (m.page == Page::Activity) { scrolled = m.scroll; return activity(m); }
    if (m.page == Page::Plugin && is_games(m)) return games(m);
    plate({0, 0, FlyoutWidth, flyout_height(m)});
    switch (m.page) {
      case Page::Device: return device(m);
      case Page::Removed: return removed_lights(m);
      case Page::Scenes: return scenes(m);
      case Page::Effects: return effects(m);
      case Page::Match: return match(m);
      case Page::Effect: return settings(m);
      case Page::Setup: return setup(m);
      case Page::Settings: return luma_settings(m);
      case Page::SceneEdit: return scene_edit(m);
      case Page::Notes: return notes(m);
      case Page::Downloads: return downloads(m);
      case Page::Tray: return tray(m);
      case Page::Plugin: if (has_plugin(m)) plugin(m); return;
      case Page::Outputs: return outputs(m);
      case Page::Weather: return weather(m);
      default: return lights(m);
    }
  }

 private:
  static constexpr float Pad = 14, Wide = FlyoutWidth - 2 * 14;
  struct Button { wchar_t const *g, *name; Act a; };
  static constexpr Button Session[] = {{icon::Power, L"shut down", Act::Shutdown}, {icon::Restart, L"restart", Act::Restart}, {icon::Lock, L"", Act::Lock},
    {icon::Sleep, L"", Act::Sleep}, {icon::SignOut, L"sign out", Act::SignOut}};
  // The Activity panel, in activity.hpp.
  int scrolled = 0;
  void activity(Model const& m);
  void activity_now(Activity const& a);
  void activity_apps(Activity const& a);
  void activity_games(Activity const& a);
  void activity_history(Activity const& a); void activity_week(Activity const& a);
  void workdays(std::vector<Workday> const& all, Rect r, int every);
  void used_rows(std::vector<Used> const& all, int from, int rows, Rect r, bool time, std::wstring const& note = {});
  void activity_performance(Activity const& a);
  struct Curve { unsigned rgb; std::vector<double> values; };
  int plot(std::vector<Curve> const& all, Rect r, float top, float step, float label, wchar_t const* unit);
  std::wstring rates(std::vector<Rate> const& all, Rect r, float label);
  void key_line(float x, float y, unsigned rgb, std::wstring const& name);
  void frame_note(Activity const& a, Rect r);
  void title(std::wstring const& text, std::wstring const& note = L"") {
    c.text(text, {Pad + 4, 12, 220, 44}, Align::Left, 1, true, 1);
    if (!note.empty()) c.text(note, {150, 12, FlyoutWidth - Pad - 4, 44}, Align::Right, .6f, false, -1);
  }
  void tool(float& right, wchar_t const* g, Act a, float y = 12, int arg = 0) {
    control({right - 34, y, right, y + 32}, a, arg);
    c.glyph(g, {right - 34, y, right, y + 32}, c.theme.text, .75f, 13);
    right -= 36;
  }
  void notes(Model const& m) {
    title(L"Notifications");
    float x = FlyoutWidth - Pad + 4;
    tool(x, icon::Gear, Act::NoteSettings);
    if (!m.notes.empty()) tool(x, icon::Delete, Act::NoteClear);
    if (m.notes.empty()) {
      bool no = m.access == 2;
      c.glyph(icon::Bell, {0, 60, FlyoutWidth, 90}, c.theme.text, .4f, 22);
      c.text(no ? L"Windows does not let Luma read notifications" : L"All caught up", {Pad, 94, FlyoutWidth - Pad, 116}, Align::Center, .9f, true, -1);
      if (no) { control({90, 118, FlyoutWidth - 90, 146}, Act::NoteAllow, 0, .08f); c.text(L"Open privacy settings", {90, 118, FlyoutWidth - 90, 146}, Align::Center, 1, false, -1); }
      return;
    }
    for (int i = m.scroll; i < (std::min)(int(m.notes.size()), m.scroll + NoteRows); i++) {
      auto& n = m.notes[i];
      float y = 54 + (i - m.scroll) * 72.f;
      control({Pad - 6, y, FlyoutWidth - Pad + 6, y + 68}, Act::NoteOpen, i, .05f);
      mark(n.icon, n.glyph, n.app, {Pad, y + 8, Pad + 32, y + 40}, 17);
      c.text(n.app, {Pad + 42, y + 6, 220, y + 22}, Align::Left, .6f, false, -2);
      c.text(n.when, {200, y + 6, FlyoutWidth - Pad - 24, y + 22}, Align::Right, .5f, false, -2);
      c.text(n.title, {Pad + 42, y + 23, FlyoutWidth - Pad - 4, y + 43}, Align::Left, 1, true, -1);
      c.text(n.text, {Pad + 42, y + 43, FlyoutWidth - Pad - 4, y + 61}, Align::Left, .7f, false, -2);
      control({FlyoutWidth - Pad - 20, y + 2, FlyoutWidth - Pad + 4, y + 26}, Act::NoteDrop, i);
      c.glyph(icon::Close, {FlyoutWidth - Pad - 20, y + 2, FlyoutWidth - Pad + 4, y + 26}, c.theme.text, .6f, 9);
    }
    track(FlyoutWidth - 5, 54, flyout_height(m) - 8, NoteRows, int(m.notes.size()), m.scroll);
  }
  void downloads(Model const& m) {
    title(L"Downloads", m.downloading ? L"In progress" : L"");
    float y = 54;
    if (m.downloads.empty()) c.text(L"The Downloads folder is empty", {0, y, FlyoutWidth, 110}, Align::Center, .6f);
    for (int i = m.scroll; i < (std::min)(int(m.downloads.size()), m.scroll + DownloadRows); i++, y += 50) {
      auto& d = m.downloads[i];
      control({Pad - 6, y, FlyoutWidth - Pad + 6, y + 48}, Act::DownloadOpen, i);
      c.glyph(d.busy ? icon::Down : d.glyph, {Pad, y, Pad + 32, y + 48}, d.busy ? 0x25B7EF : c.theme.accent, .9f, 17);
      c.text(d.name, {Pad + 42, y + 5, FlyoutWidth - Pad - 34, y + 25}, Align::Left, 1, false, -1);
      c.text(d.note, {Pad + 42, y + 24, FlyoutWidth - Pad - 34, y + 42}, Align::Left, .55f, false, -2);
      control({FlyoutWidth - Pad - 30, y + 8, FlyoutWidth - Pad + 2, y + 40}, Act::DownloadShow, i);
      c.glyph(icon::Folder, {FlyoutWidth - Pad - 30, y + 8, FlyoutWidth - Pad + 2, y + 40}, c.theme.text, .6f, 13);
    }
    float h = flyout_height(m);
    track(FlyoutWidth - 5, 54, h - 58, DownloadRows, int(m.downloads.size()), m.scroll);
    control({Pad - 4, h - 50, FlyoutWidth - Pad + 4, h - 10}, Act::DownloadFolder, 0, .07f);
    c.text(L"Open the folder", {Pad, h - 50, FlyoutWidth - Pad, h - 10}, Align::Center, 1, true, -1);
  }
  // Icons the running programs put in the tray, and plugins taken off the bar. Clicks go to the program.
  void tray(Model const& m) {
    auto all = drawer(m);
    title(L"Tray", all.empty() ? L"" : std::to_wstring(all.size()));
    if (all.empty()) return c.text(L"No program has an icon here", {Pad, 50, FlyoutWidth - Pad, 100}, Align::Center, .5f, false, -1);
    std::wstring tip = L"Drag icons here or onto the top bar";
    for (int i = 0; i < int(all.size()); i++) {
      float x = Pad + (i % TrayColumns) * TrayCell, y = 52 + (i / TrayColumns) * TrayCell;
      control({x + 2, y + 2, x + TrayCell - 2, y + TrayCell - 2}, all[i].act, all[i].arg, .05f);
      if (hot()) { if (all[i].act == Act::Plugin) tip = m.plugins[all[i].arg].name; else { auto& t = m.tray[all[i].arg]; tip = t.tip.empty() ? t.key.substr(0, t.key.find(L'|')) : t.tip; } std::replace(tip.begin(), tip.end(), L'\n', L' '); std::erase(tip, L'\r'); }
      slot(m, all[i], {x + 2, y + 2, x + TrayCell - 2, y + TrayCell - 2}, 20);
    }
    float h = flyout_height(m);
    c.text(tip, {Pad, h - 38, FlyoutWidth - Pad, h - 10}, Align::Center, .6f, false, -1);
  }
  void plugin(Model const& m) {
    auto& g = m.plugins[m.plugin];
    title(g.name, g.note);
    for (int i = m.scroll; i < (std::min)(int(g.items.size()), m.scroll + PluginRows); i++) {
      auto& t = g.items[i];
      float y = 54 + (i - m.scroll) * 46.f;
      control({Pad - 6, y, FlyoutWidth - Pad + 6, y + 44}, Act::PluginItem, i);
      auto glyph = !t.symbol.empty() ? t.symbol.c_str() : t.icon ? nullptr : icon::Next;
      if (t.icon && !glyph) c.image(t.icon, {Pad + 5, y + 11, Pad + 27, y + 33}); else c.glyph(glyph, {Pad, y, Pad + 32, y + 44}, c.theme.accent, .9f, 16);
      c.text(t.title, {Pad + 42, y, FlyoutWidth - Pad - (t.note.empty() ? 0.f : 86.f), y + 44}, Align::Left, 1, false, -1);
      c.text(t.note, {FlyoutWidth - Pad - 84, y, FlyoutWidth - Pad - 2, y + 44}, Align::Right, .5f, false, -2);
    }
    track(FlyoutWidth - 5, 54, flyout_height(m) - 8, PluginRows, int(g.items.size()), m.scroll);
  }
  // The running game, then the ones played last. All of it comes from Nexus.
  void games(Model const& m) {
    auto& g = m.plugins[m.plugin];
    float y = now_height(g), h = flyout_height(m), right = FlyoutWidth - Pad;
    if (y) {
      plate({0, 0, FlyoutWidth, y - 8}, 16);
      control({4, 4, FlyoutWidth - 4, y - 12}, Act::GamesOpen, 0, 0, 13);
      float edge = right - (g.now.cover ? 60 : 4);
      c.text(g.now.name, {Pad + 4, 14, edge, 36}, Align::Left, 1, true, 1);
      int minutes = g.now.seconds / 60;
      auto time = minutes < 1 ? L"" : L" \u00B7 " + (minutes < 60 ? L"" : std::to_wstring(minutes / 60) + L" h ") + std::to_wstring(minutes % 60) + L" min";
      c.draw(L"Playing now" + time, {Pad + 4, 36, edge, 56}, Align::Left, c.theme.inactive, 1, c.theme.size - 1, false, false);
      c.text(g.now.recording ? L"Recording this session" : L"Not recording this session", {Pad + 4, 56, edge, 76}, Align::Left, .6f, false, -1);
      if (g.now.cover) c.image(g.now.cover, {right - 48, 12, right, 80}, 7);
    }
    plate({0, y, FlyoutWidth, h}, 16);
    c.text(g.name, {Pad + 4, y + 12, 220, y + 44}, Align::Left, 1, true, 1);
    c.text(g.note, {150, y + 12, right - 4, y + 44}, Align::Right, .6f, false, -1);
    y += 54;
    if (g.items.empty()) c.text(g.online ? L"No installed games yet" : L"Nexus is not running", {Pad, y, right, y + 46}, Align::Center, .6f, false, -1);
    for (int i = 0; i < int(g.items.size()); i++, y += 46) {
      auto& t = g.items[i];
      control({Pad - 6, y, right + 6, y + 44}, Act::PluginItem, i, 0, 12);
      if (t.icon) c.image(t.icon, {Pad + 3, y + 9, Pad + 29, y + 35}, 6); else c.glyph(t.symbol.c_str(), {Pad, y, Pad + 32, y + 44}, c.theme.accent, .9f, 16);
      c.text(t.title, {Pad + 42, y, right - 86, y + 44}, Align::Left, 1, false, -1);
      c.text(t.note, {right - 84, y, right - 2, y + 44}, Align::Right, .5f, false, -2);
    }
    float split = g.other ? right - 96 : right + 4;
    control({Pad - 4, h - 50, split, h - 10}, Act::GamesOpen, 0, .07f, 12);
    c.text(L"Open Nexus", {Pad - 4, h - 50, split, h - 10}, Align::Center, 1, true, -1);
    if (!g.other) return;
    control({split + 6, h - 50, right + 4, h - 10}, Act::GamesSwitch, 0, .07f, 12);
    c.text(L"Steam menu", {split + 6, h - 50, right + 4, h - 10}, Align::Center, .8f, false, -1);
  }
  // Time, the month and what is planned on the chosen day. Entries are Luma's own.
  void calendar(Model const& m) {
    using namespace std::chrono;
    plate({0, 0, FlyoutWidth, 68});
    c.text(m.time, {18, 6, 170, 62}, Align::Left, 1, true, 17);
    c.text(m.long_date, {130, 14, FlyoutWidth - 18, 36}, Align::Right, .9f, true, -1);
    auto days = [](int d) { return sys_days(year(d / 10000) / month(unsigned(d / 100 % 100)) / day(unsigned(d % 100))); };
    auto week = [](sys_days d) { // ISO 8601: the week belongs to the year of its Thursday.
      auto thu = d - (weekday(d) - Monday) + std::chrono::days(3);
      return int((thu - sys_days(year_month_day(thu).year() / January / 1)).count() / 7 + 1);
    };
    if (m.today) c.text(L"Week " + std::to_wstring(week(days(m.today))), {130, 35, FlyoutWidth - 18, 54}, Align::Right, .55f, false, -2);

    plate({0, 76, FlyoutWidth, 332});
    control({12, 82, 220, 112}, Act::Today);
    c.text(m.month_name, {20, 82, 220, 112}, Align::Left, 1, true);
    float x = FlyoutWidth - 12;
    tool(x, icon::Chevron, Act::Month, 81, 1);
    tool(x, icon::Up, Act::Month, 81, -1);
    constexpr float W = 43, X = 34;
    for (int i = 0; i < 7; i++) c.text(m.weekday[(i + m.first) % 7], {X + i * W, 114, X + (i + 1) * W, 132}, Align::Center, .5f, false, -2);
    auto one = sys_days(year(m.year) / month(unsigned(m.month)) / 1);
    int lead = int((weekday(one) - Monday).count()) - m.first;
    auto cell = one - std::chrono::days(lead < 0 ? lead + 7 : lead);
    for (int i = 0; i < 42; i++, cell += std::chrono::days(1)) {
      year_month_day d(cell);
      int id = int(d.year()) * 10000 + int(unsigned(d.month())) * 100 + int(unsigned(d.day()));
      float cx = X + (i % 7 + .5f) * W, cy = 148 + i / 7 * 32.f;
      if (i % 7 == 0) c.text(std::to_wstring(week(cell + std::chrono::days(3))), {8, cy - 10, 32, cy + 10}, Align::Center, .3f, false, -3);
      bool now = id == m.today, in = unsigned(d.month()) == unsigned(m.month);
      control({cx - 17, cy - 15, cx + 17, cy + 15}, Act::Day, id, 0, 15);
      if (now) c.dot(cx, cy, 14, c.theme.accent);
      if (id == m.day) c.outline({cx - 15.5f, cy - 15.5f, cx + 15.5f, cy + 15.5f}, 15.5f, c.theme.accent, .8f, 1.5f);
      c.draw(std::to_wstring(unsigned(d.day())), {cx - 16, cy - 15, cx + 16, cy + 15}, Align::Center, now ? c.theme.surface : c.theme.text, now ? 1.f : in ? .95f : .35f, c.theme.size - 1, now, false);
      if (std::any_of(m.events.begin(), m.events.end(), [&](auto& e) { return e.day == id; })) c.dot(cx, cy + 11, 1.8f, now ? c.theme.surface : 0xFFB000);
    }

    float y = 340, bottom = flyout_height(m);
    plate({0, y, FlyoutWidth, bottom});
    c.text(m.day_name, {18, y + 6, FlyoutWidth - 16, y + 34}, Align::Left, .7f, true, -1);
    y += 36;
    for (int i : agenda(m)) {
      auto& e = m.events[i];
      wchar_t t[8] = L"";
      if (e.minute >= 0) swprintf_s(t, L"%02d:%02d", e.minute / 60, e.minute % 60);
      c.text(e.minute < 0 ? L"All day" : t, {18, y, 74, y + 36}, Align::Left, .6f, false, -1);
      c.text(e.text, {76, y, FlyoutWidth - 50, y + 36});
      control({FlyoutWidth - 44, y + 3, FlyoutWidth - 14, y + 33}, Act::EventDrop, i);
      c.glyph(icon::Close, {FlyoutWidth - 44, y + 3, FlyoutWidth - 14, y + 33}, c.theme.text, .6f, 10);
      y += 38;
    }
    entry(m, L"", bottom - 46);
    if (!m.typing) c.text(L"Add, for example: 19:30 Dinner", {Pad + 12, bottom - 46, FlyoutWidth - 50, bottom - 10}, Align::Left, .45f, false, -1);
  }
  void header(std::wstring const& title) {
    control({Pad - 4, 12, Pad + 28, 44}, Act::Back);
    c.glyph(icon::Back, {Pad - 4, 12, Pad + 28, 44}, c.theme.text, .9f, 13);
    c.text(title, {Pad + 38, 12, FlyoutWidth - Pad, 44}, Align::Left, 1, true, 1);
  }
  void tile(int i, float y, wchar_t const* g, std::wstring const& title, std::wstring const& note, bool on, Act a, bool page) {
    float w = (Wide - 8) / 2, x = Pad + i % 2 * (w + 8);
    Rect r{x, y, x + w, y + 52};
    control(r, a, 0, .06f);
    c.glyph(g, {x + 8, y, x + 36, y + 52}, on ? c.theme.accent : c.theme.text, on ? 1 : .7f, 16);
    float end = r.right - (page ? 24 : 8);
    c.text(title, {x + 44, y + 7, end, y + 27}, Align::Left, 1, true);
    c.text(note, {x + 44, y + 26, end, y + 44}, Align::Left, .6f, false, -2);
    if (page) c.glyph(icon::Next, {r.right - 24, y, r.right - 6, y + 52}, c.theme.text, .5f, 10);
  }
  // Separate floating cards rather than one box: controls, room, load, session.
  static std::wstring output_name(Model const& m) {
    for (auto& o : m.outputs) if (o.on) return o.name;
    return L"None";
  }
  void outputs(Model const& m) {
    header(L"Sound output");
    float y = 56;
    if (m.outputs.empty()) { c.text(L"No output device found", {Pad, y, FlyoutWidth - Pad, y + 42}, Align::Center, .6f); y += 46; }
    for (int i = 0; i < int(m.outputs.size()); i++, y += 46) {
      auto& o = m.outputs[i];
      control({Pad, y, FlyoutWidth - Pad, y + 42}, Act::OutputPick, i, o.on ? .1f : 0);
      c.glyph(icon::Vol3, {Pad + 6, y, Pad + 36, y + 42}, o.on ? c.theme.accent : c.theme.text, o.on ? 1 : .6f, 15);
      c.text(o.name, {Pad + 44, y, FlyoutWidth - Pad - 38, y + 42}, Align::Left, o.on ? 1 : .8f, o.on, -1);
      if (o.on) c.glyph(icon::Check, {FlyoutWidth - Pad - 34, y, FlyoutWidth - Pad - 6, y + 42}, c.theme.accent, 1, 13);
    }
    control({Pad, y + 4, FlyoutWidth - Pad, y + 40}, Act::OutputPick, -1, .06f);
    c.text(L"Windows sound settings", {Pad, y + 4, FlyoutWidth - Pad, y + 40}, Align::Center, .8f, false, -1);
  }
  void weather(Model const& m) {
    auto& f = m.weather;
    float y = 56, bottom = flyout_height(m);
    auto name = f.place.empty() ? std::wstring(L"Weather") : f.place;
    if (m.root == Page::Settings) header(name); else title(name);
    if (f.state == Weather::Ready) {
      c.glyph(sky(f.now), {Pad, y - 4, Pad + 60, y + 60}, c.theme.accent, 1, 38);
      c.draw(degrees(f.now.temp), {Pad + 72, y - 4, Pad + 172, y + 60}, Align::Left, c.theme.text, 1, 30, true, false);
      c.text(words(f.now.code), {Pad + 150, y - 4, FlyoutWidth - Pad, y + 60}, Align::Right, .7f);
      y += 72;
      for (auto& h : f.hours) {
        c.text(hour(h.hour), {Pad + 4, y, Pad + 60, y + 32}, Align::Left, .6f, false, -1);
        c.glyph(sky(h), {Pad + 66, y, Pad + 96, y + 32}, c.theme.text, .9f, 18);
        c.text(degrees(h.temp), {Pad + 108, y, Pad + 160, y + 32}, Align::Left, 1, true, -1);
        c.text(h.rain >= 10 ? std::to_wstring(h.rain) + L"% rain" : L"", {Pad + 160, y, FlyoutWidth - Pad, y + 32}, Align::Right, .6f, false, -1);
        y += 32;
      }
    } else c.text(f.state == Weather::Loading ? std::wstring(L"Loading") : f.state == Weather::Unknown ? L"No such place found" : f.state == Weather::Failed ? L"Could not be loaded" + (f.error.empty() ? L"" : L" (" + f.error + L")") + L", trying again" : L"Type a place to see its weather",
      {Pad, y - 6, FlyoutWidth - Pad, y + 34}, Align::Center, .6f, false, -1);
    entry(m, L"", bottom - 68);
    if (!m.typing) c.text(f.place.empty() ? L"Your town" : L"Another place", {Pad + 12, bottom - 68, FlyoutWidth - 50, bottom - 32}, Align::Left, .45f, false, -1);
    c.text(L"Weather data by Open-Meteo.com", {Pad, bottom - 28, FlyoutWidth - Pad, bottom - 6}, Align::Center, .4f, false, -3);
  }
  void overview(Model const& m) {
    plate({0, 0, FlyoutWidth, 178});
    control({Pad - 4, 10, Pad + 32, 46}, Act::Mute);
    c.glyph(volume_icon(m), {Pad - 4, 10, Pad + 32, 46}, m.muted ? c.theme.text : c.theme.accent, m.muted ? .5f : 1, 17);
    slider({Pad + 46, 10, FlyoutWidth - Pad - 50, 46}, m.volume, Act::Volume, m.audio);
    c.text(m.audio ? percent(m.volume) : L"None", {FlyoutWidth - Pad - 42, 10, FlyoutWidth - Pad, 46}, Align::Right, .8f);
    tile(0, 56, network_icon(m), L"Network", m.network, m.net != Net::None, Act::Network, false);
    tile(1, 56, icon::Bluetooth, L"Bluetooth", L"Open settings", false, Act::Bluetooth, false);
    tile(0, 114, icon::Vol3, L"Sound output", output_name(m), false, Act::Sound, true);
    tile(1, 114, icon::Gear, L"Settings", L"Windows", false, Act::Settings, false);

    plate({0, 186, FlyoutWidth, 242});
    control({4, 190, FlyoutWidth - 4, 238}, Act::LightsPage);
    size_t lit = active(m);
    c.glyph(icon::Bulb, {Pad, 186, Pad + 32, 242}, lit ? c.theme.accent : c.theme.text, lit ? 1 : .6f, 18);
    c.text(L"Lighting", {Pad + 44, 195, 200, 215}, Align::Left, 1, true);
    auto now = scene_name(m);
    c.text(!m.lightsOnline ? L"Not connected" : std::to_wstring(lit) + L" of " + std::to_wstring(m.lights.size()) + L" on" + (now.empty() ? L"" : L" \u00B7 " + now),
           {Pad + 44, 214, 236, 232}, Align::Left, .6f, false, -2);
    float x = FlyoutWidth - Pad - 28;
    for (int i = 0, n = 0; i < int(m.lights.size()) && n < 6; i++)
      if (m.lights[i].on && m.lights[i].online) c.dot(x - n++ * 13.f, 214, 4.5f, shown(m.lights[i]));
    c.glyph(icon::Next, {FlyoutWidth - Pad - 18, 186, FlyoutWidth - Pad, 242}, c.theme.text, .5f, 10);

    plate({0, 250, FlyoutWidth, 376});
    control({4, 254, FlyoutWidth - 4, 372}, Act::Activity);
    ring(L"CPU", m.cpu, 0x2FB4C6, FlyoutWidth / 6 + 6);
    ring(L"Memory", m.memory, c.theme.inactive, FlyoutWidth / 2);
    ring(L"Disk", m.disk, 0xB9A3EB, FlyoutWidth * 5 / 6 - 6);

    float w = (FlyoutWidth - 32) / 5;
    x = 0;
    for (auto& b : Session) {
      bool ask = m.confirm == b.a;
      plate({x, 384, x + w, 428});
      if (ask) c.fill({x, 384, x + w, 428}, c.theme.radius, c.theme.accent);
      control({x, 384, x + w, 428}, b.a, 0, 0, c.theme.radius);
      c.glyph(b.g, {x, 384, x + w, 428}, ask ? c.theme.surface : c.theme.text, .95f, 17);
      if (ask) {
        float y = m.track.empty() ? 436.f : 502.f;
        plate({0, y, FlyoutWidth, y + 34});
        c.text(std::wstring(L"Press again to ") + b.name, {0, y, FlyoutWidth, y + 34}, Align::Center, .9f, true, -1);
      }
      x += w + 8;
    }
    if (m.track.empty()) return;
    plate({0, 436, FlyoutWidth, 494});
    c.text(m.track, {Pad, 445, FlyoutWidth - 126, 465}, Align::Left, 1, true, -1);
    c.text(m.artist, {Pad, 464, FlyoutWidth - 126, 482}, Align::Left, .6f, false, -2);
    x = FlyoutWidth - 118;
    for (auto [g, a] : {std::pair{icon::Previous, Act::MediaBack}, {m.playing ? icon::Pause : icon::Play, Act::MediaPlay}, {icon::Skip, Act::MediaSkip}}) {
      control({x, 447, x + 36, 483}, a);
      c.glyph(g, {x, 447, x + 36, 483}, c.theme.text, .95f, 15);
      x += 37;
    }
  }
  void ring(wchar_t const* name, float value, unsigned rgb, float x) {
    c.ring(x, 303, 34, value, rgb, 9);
    c.text(name, {x - 40, 293, x + 40, 313}, Align::Center, .85f, false, -3);
    c.text(percent(value), {x - 40, 347, x + 40, 367}, Align::Center, 1, true, -1);
  }
  static size_t active(Model const& m) { return std::count_if(m.lights.begin(), m.lights.end(), [](auto& l) { return l.on && l.online; }); }
  static std::wstring scene_name(Model const& m) {
    for (auto& s : m.scenes) if (s.id == m.scene) return m.dirty ? s.name + L" (changed)" : s.name;
    return L"";
  }
  void bar_mark(Model const& m, float top, float bottom, int shown_rows, int all) { // Where the list is, when it does not fit.
    if (all <= shown_rows) return;
    float h = (bottom - top) * shown_rows / all, y = top + (bottom - top) * m.scroll / all;
    c.layer({FlyoutWidth - 8, y, FlyoutWidth - 5, y + h}, 1.5f, .3f);
  }
  void removed_lights(Model const& m) {
    header(L"Removed lights");
    for (int i = m.scroll; i < (std::min)(int(m.removed.size()), m.scroll + SceneRows); i++) {
      float y = 52 + (i - m.scroll) * 44.f;
      c.text(m.removed[i].name, {Pad, y, FlyoutWidth - Pad - 100, y + 38}, Align::Left, 1, true);
      chip({FlyoutWidth - Pad - 90, y + 3, FlyoutWidth - Pad, y + 35}, L"Restore", false, Act::LightRestore, i);
    }
    bar_mark(m, 52, 52 + SceneRows * 44.f, SceneRows, int(m.removed.size()));
  }
  void lights(Model const& m) {
    header(L"Lighting");
    if (m.lightsOnline && !m.removed.empty()) {
      float top = m.lights.empty() ? 212.f : 56 + light_rows(m) * 120.f + 148;
      chip({Pad, top, FlyoutWidth - Pad, top + 32}, L"Removed lights", false, Act::RemovedPage, 0);
    }
    if (!m.lightsOnline || m.lights.empty()) {
      c.glyph(icon::Bulb, {Pad, 70, FlyoutWidth - Pad, 100}, c.theme.text, .4f, 24);
      c.text(m.lightsOnline ? L"No lights found yet" : L"Luma Agent is not connected", {Pad, 108, FlyoutWidth - Pad, 130}, Align::Center, 1, true);
      c.text(m.lightsOnline ? L"Turn on LAN Control for each light in Govee Home." : L"Start Luma Agent to connect your lights.",
             {Pad, 132, FlyoutWidth - Pad, 152}, Align::Center, .6f, false, -1);
      if (m.lightsOnline) more(icon::Gear, L"Settings", L"", 156, Act::SetupOpen);
      return;
    }
    size_t lit = active(m);
    c.text(std::to_wstring(lit) + L" active", {150, 12, FlyoutWidth - Pad - 38, 44}, Align::Right, .6f, false, -1);
    control({FlyoutWidth - Pad - 30, 12, FlyoutWidth - Pad + 4, 44}, Act::LightsAll);
    c.glyph(icon::Power, {FlyoutWidth - Pad - 30, 12, FlyoutWidth - Pad + 4, 44}, lit ? c.theme.accent : c.theme.text, lit ? 1 : .6f, 16);
    float w = (Wide - 8) / 2;
    for (int i = m.scroll * 2; i < (std::min)(int(m.lights.size()), (m.scroll + LightRows) * 2); i++) {
      auto& l = m.lights[i];
      bool on = l.on && l.online;
      unsigned rgb = shown(l);
      float x = Pad + i % 2 * (w + 8), y = 56 + (i / 2 - m.scroll) * 120.f;
      control({x, y, x + w, y + 112}, Act::LightOpen, i, .07f);
      if (on) c.fill({x + 12, y + 12, x + 46, y + 46}, inner(), rgb); else c.layer({x + 12, y + 12, x + 46, y + 46}, inner(), .1f);
      bool pale = ((rgb >> 16 & 255) * 299 + (rgb >> 8 & 255) * 587 + (rgb & 255) * 114) > 140000;
      c.glyph(light_icon(l), {x + 12, y + 12, x + 46, y + 46}, !on ? c.theme.text : pale ? 0x16171B : 0xFFFFFF, on ? 1 : .5f, 17);
      control({x + w - 42, y + 8, x + w - 8, y + 42}, Act::LightToggle, i);
      c.glyph(icon::Power, {x + w - 42, y + 8, x + w - 8, y + 42}, on ? c.theme.accent : c.theme.text, on ? 1 : .45f, 14);
      c.text(l.name, {x + 12, y + 52, x + w - 26, y + 72}, Align::Left, l.online ? 1 : .6f, true);
      c.glyph(icon::Next, {x + w - 26, y + 52, x + w - 10, y + 72}, c.theme.text, .5f, 9);
      c.text(mode(l), {x + 12, y + 71, x + w - 12, y + 89}, Align::Left, .6f, false, -1);
      c.layer({x + 12, y + 97, x + w - 12, y + 100}, 1.5f, .16f);
      if (on) c.fill({x + 12, y + 97, x + 12 + (w - 24) * l.brightness / 100, y + 100}, 1.5f, rgb);
    }
    float y = 56 + light_rows(m) * 120.f;
    bar_mark(m, 56, y - 8, LightRows, int(m.lights.size() + 1) / 2);
    c.layer({Pad, y, FlyoutWidth - Pad, y + 1}, 0, .12f);
    auto now = scene_name(m);
    more(icon::Layers, L"Room scenes", now.empty() ? L"None" : now, y, Act::ScenesPage);
    std::wstring runs;
    for (auto& l : m.lights) if (l.on && l.online && !l.effect_name.empty()) runs = l.effect_name;
    more(L"\1\xF6D7", L"Effects", runs.empty() ? L"None" : runs, y + 44, Act::EffectsAll); // sparkles
    more(icon::Gear, L"Settings", L"", y + 88, Act::SetupOpen);
  }
  void more(wchar_t const* g, wchar_t const* name, std::wstring const& note, float y, Act a) { // A row that leads to another page.
    control({Pad - 6, y + 7, FlyoutWidth - Pad + 6, y + 51}, a);
    c.glyph(g, {Pad, y + 7, Pad + 26, y + 51}, c.theme.text, .9f, 16);
    c.text(name, {Pad + 36, y + 7, 180, y + 51}, Align::Left, 1, true);
    c.text(note, {150, y + 7, FlyoutWidth - Pad - 18, y + 51}, Align::Right, .6f, false, -1);
    c.glyph(icon::Next, {FlyoutWidth - Pad - 14, y + 7, FlyoutWidth - Pad, y + 51}, c.theme.text, .5f, 9);
  }
  // HTML effects: a click shows one on the lights, the star keeps it on top, the sliders open its settings.
  void effects(Model const& m) {
    header(L"Effects");
    bool one = m.fx_light >= 0 && m.fx_light < int(m.lights.size());
    c.text(one ? L"For " + m.lights[m.fx_light].name : L"For every light that is on", {Pad, 48, FlyoutWidth - Pad, 70}, Align::Left, .6f, false, -1);
    float y = 82;
    if (m.effects.empty()) {
      c.text(L"No effects yet. Add an HTML effect,", {Pad, y, FlyoutWidth - Pad, y + 22}, Align::Center, .6f, false, -1);
      c.text(L"for example one made for SignalRGB.", {Pad, y + 20, FlyoutWidth - Pad, y + 42}, Align::Center, .6f, false, -1);
      y += 60;
    }
    for (int i = m.scroll; i < (std::min)(int(m.effects.size()), m.scroll + FxRows); i++, y += 48) {
      auto& e = m.effects[i];
      auto runs = [&](Light const& l) { return l.on && l.effect == L"html:" + e.id; };
      bool now = one ? runs(m.lights[m.fx_light]) : std::any_of(m.lights.begin(), m.lights.end(), runs);
      control({Pad - 4, y, FlyoutWidth - Pad - 72, y + 44}, Act::EffectPick, i, now ? .1f : 0);
      c.glyph(now ? icon::Check : icon::Play, {Pad + 4, y, Pad + 28, y + 44}, now ? c.theme.accent : c.theme.text, now ? 1 : .6f, 13);
      auto note = e.missing ? std::wstring(L"Needs something Luma lacks") : m.gaming && m.game == e.id ? std::wstring(L"Shown while a game runs") : e.by.empty() ? L"" : L"By " + e.by;
      c.text(e.title, {Pad + 38, note.empty() ? y : y + 4, FlyoutWidth - Pad - 78, note.empty() ? y + 44 : y + 25}, Align::Left, 1, now, note.empty() ? 0.f : -.5f);
      if (!note.empty()) c.text(note, {Pad + 38, y + 23, FlyoutWidth - Pad - 78, y + 41}, Align::Left, .55f, false, -2);
      control({FlyoutWidth - Pad - 68, y + 5, FlyoutWidth - Pad - 34, y + 39}, Act::EffectStar, i);
      c.glyph(e.favorite ? L"\1\xF6A6" : L"\1\xEB2E", {FlyoutWidth - Pad - 68, y + 5, FlyoutWidth - Pad - 34, y + 39}, c.theme.text, e.favorite ? 1 : .5f, 15);
      control({FlyoutWidth - Pad - 30, y + 5, FlyoutWidth - Pad + 4, y + 39}, Act::EffectOpen, i);
      c.glyph(L"\1\xEA03", {FlyoutWidth - Pad - 30, y + 5, FlyoutWidth - Pad + 4, y + 39}, c.theme.text, .7f, 15);
    }
    track(FlyoutWidth - 5, 82, y - 4, FxRows, int(m.effects.size()), m.scroll);
    control({Pad - 4, y + 8, FlyoutWidth - Pad + 4, y + 52}, Act::EffectAdd, 0, .07f);
    c.glyph(icon::Add, {Pad + 4, y + 8, Pad + 28, y + 52}, c.theme.accent, 1, 14);
    c.text(L"Add an HTML effect", {Pad + 40, y + 8, FlyoutWidth - Pad, y + 52}, Align::Left, 1, true, -1);
  }
 public:
  static float fraction(FxSetting const& s) { return s.type == L"color" ? s.hue : s.max > s.min ? float((s.number - s.min) / (s.max - s.min)) : 0; }
  static double step(FxSetting const& s) { return s.step > 0 ? s.step : s.max - s.min >= 5 ? 1 : .1; } // An effect names no step: short ranges get tenths.
 private:
  void settings(Model const& m) {
    header(m.fx.title);
    float y = 56;
    if (!m.fx.light.empty()) {
      std::wstring name; for (auto& l : m.lights) if (l.id == m.fx.light) name = l.name;
      c.text(m.fx.own ? L"Only for " + name : L"Shared. A change here is only for " + name, {Pad, 48, FlyoutWidth - Pad, 70}, Align::Left, .6f, false, -1);
      y += 24;
    }
    if (!m.fx.missing.empty() || !m.fx.error.empty()) {
      c.text(m.fx.error.empty() ? L"Asks for things Luma does not have:" : L"This effect reported an error:", {Pad, y - 4, FlyoutWidth - Pad, y + 14}, Align::Left, .6f, false, -2);
      c.text(m.fx.error.empty() ? m.fx.missing : m.fx.error, {Pad, y + 13, FlyoutWidth - Pad, y + 32}, Align::Left, .9f, false, -2);
      y += 40;
    }
    y = options(m, y);
    if (m.fx.light.empty()) {
      row(L"Show it while a game runs", L"Afterwards the lights go back", y + 6, m.gaming && m.game == m.fx.id, Act::EffectGame);
      y += 50;
    }
    chip({Pad, y + 8, FlyoutWidth - Pad, y + 42}, m.fx.light.empty() ? L"Back to the effect's own settings" : L"Use the shared settings again", false, Act::EffectDefaults, 0);
  }
  // Everything about Luma that can be set, in one place. Shell::luma_setting opens the rows.
  static constexpr struct { wchar_t const *glyph, *name; } LumaRows[] = {{icon::Bulb, L"Lighting"}, {icon::Monitor, L"Displays"}, {L"\xE8EA", L"Tablet and phone"}, {L"\xE7FC", L"Games and rules"}, {L"\xE968", L"Analytics server"},
    {L"\1\xEA76", L"Weather"}, {L"\xE895", L"Look for updates"}, {icon::Gear, L"Windows settings"}};
  void luma_settings(Model const& m) {
    title(L"Luma settings");
    bool gif = std::any_of(m.lights.begin(), m.lights.end(), [](auto& l) { return l.screen; });
    std::wstring const hints[] = {gif ? L"Keyboard GIF, screen colors" : L"How lights follow the screen", L"Profiles for desk and TV, sound output", L"Pair a device with Luma", L"What happens by itself", L"Keeps the activity for good",
      m.weather.place.empty() ? L"Choose your town" : m.weather.place, m.version, L"Everything that is not Luma's"};
    static_assert(std::size(hints) == std::size(LumaRows));
    float y = 52;
    for (int i = 0; i < int(std::size(LumaRows)); i++, y += 50) {
      control({Pad - 6, y + 2, FlyoutWidth - Pad + 6, y + 48}, Act::LumaSetting, i);
      c.glyph(LumaRows[i].glyph, {Pad, y + 2, Pad + 28, y + 48}, c.theme.text, .9f, 16);
      c.text(LumaRows[i].name, {Pad + 40, y + 5, FlyoutWidth - Pad - 18, y + 26}, Align::Left, 1, true, -1);
      c.text(hints[i], {Pad + 40, y + 24, FlyoutWidth - Pad - 18, y + 43}, Align::Left, .55f, false, -2);
      c.glyph(icon::Next, {FlyoutWidth - Pad - 14, y + 2, FlyoutWidth - Pad, y + 48}, c.theme.text, .5f, 9);
    }
  }
  // The settings of the lights, displays and paired devices. Luma Agent sends them page by page, in the same form as those of an effect.
  void setup(Model const& m) {
    header(m.fx.title.empty() ? L"Settings" : m.fx.title);
    float y = 52;
    if (!m.fx.note.empty()) {
      size_t cut = m.fx.note.size(); // Two lines at most, parted between words.
      while (cut && c.measure(m.fx.note.substr(0, cut), false, -1) > Wide) { cut = m.fx.note.rfind(L' ', cut - 1); if (cut == std::wstring::npos) cut = 0; }
      if (!cut) cut = m.fx.note.size();
      bool two = cut < m.fx.note.size();
      c.text(m.fx.note.substr(0, cut), {Pad, y, FlyoutWidth - Pad, y + (two ? 19 : 38)}, Align::Left, .75f, false, -1);
      if (two) c.text(m.fx.note.substr(cut + 1), {Pad, y + 19, FlyoutWidth - Pad, y + 38}, Align::Left, .75f, false, -1);
      y += 44;
    }
    if (m.fx.settings.empty()) c.text(L"One moment", {Pad, y, FlyoutWidth - Pad, y + 46}, Align::Center, .6f, false, -1);
    else options(m, y);
  }
  // The rows of settings that fit, from m.scroll on. Returns where they end.
  float options(Model const& m, float y) {
    float top = y, left = Pad + 8, right = FlyoutWidth - Pad - 8;
    std::vector<unsigned> wheel;
    for (int i = 0; i <= 12; i++) wheel.push_back(hsv(i / 12.f, 1, 1));
    for (int i = m.scroll; i < (std::min)(int(m.fx.settings.size()), m.scroll + SettingRows); i++, y += 50) {
      auto& s = m.fx.settings[i];
      if (s.type == L"boolean") {
        c.text(s.label, {Pad, y, FlyoutWidth - 70, y + 46}, Align::Left, .85f, false, -1);
        toggle(FlyoutWidth - Pad, y + 23, s.number != 0, Act::EffectSet, i);
      } else if (s.type == L"combobox") {
        c.text(s.label, {Pad, y, 190, y + 46}, Align::Left, .85f, false, -1);
        chip({190, y + 8, FlyoutWidth - Pad, y + 38}, s.text, false, Act::EffectSet, i);
      } else if (s.type == L"number" || s.type == L"hue") {
        wchar_t n[32]; swprintf_s(n, step(s) >= 1 ? L"%.0f" : step(s) < .1 ? L"%.2f" : L"%.1f", s.number);
        label(s.label, n, y);
        slider({left, y + 18, right, y + 44}, fraction(s), Act::EffectSlide, true);
        v.hits.back().arg = i;
      } else if (s.type == L"color") {
        label(s.label, L"", y);
        c.dot(FlyoutWidth - Pad - 7, y + 10, 6, s.color);
        picker({left, y + 18, right, y + 44}, s.hue, Act::EffectSlide, wheel, s.color, true);
        v.hits.back().arg = i;
      } else if (s.type == L"page") {
        control({Pad - 6, y + 2, FlyoutWidth - Pad + 6, y + 48}, Act::SetupPage, i);
        c.text(s.label, {Pad, y + 5, FlyoutWidth - Pad - 18, y + 26}, Align::Left, 1, true, -1);
        c.text(s.hint, {Pad, y + 24, FlyoutWidth - Pad - 18, y + 43}, Align::Left, .55f, false, -2);
        c.glyph(icon::Next, {FlyoutWidth - Pad - 14, y + 2, FlyoutWidth - Pad, y + 48}, c.theme.text, .5f, 9);
      } else if (s.type == L"button" || s.type == L"file" || s.type == L"firewall") {
        chip({Pad, y + 7, FlyoutWidth - Pad, y + 41}, s.label, false, Act::SetupDo, i);
      } else if (s.type == L"entry") {
        entry(m, L"", y + 6);
        if (!m.typing) c.text(s.label, {Pad + 12, y + 6, FlyoutWidth - 50, y + 42}, Align::Left, .6f, false, -1);
      } else if (s.type == L"screens") {
        c.layer({Pad, y, FlyoutWidth - Pad, y + ScreensHeight - 12}, inner(), .05f);
        auto f = fit(s.screens, y);
        for (int n = 0; n < int(s.screens.size()); n++) {
          auto& o = s.screens[n];
          bool held = o.dx || o.dy;
          float x = f.x + (o.x + o.dx) * f.scale, t = f.y + (o.y + o.dy) * f.scale;
          Rect r{x + 1, t + 1, x + o.w * f.scale - 1, t + o.h * f.scale - 1};
          c.fill(r, 5, mix(c.theme.surface, c.theme.text, held ? .3f : .18f));
          if (!s.key.empty()) control(r, Act::ScreenMove, i * 16 + n, 0, 5);
          c.outline(r, 5, o.main || held ? c.theme.accent : c.theme.text, o.main || held ? 1 : .3f);
          float middle = (r.top + r.bottom) / 2;
          bool two = o.main && r.bottom - r.top > 36;
          c.text(o.name, {r.left + 3, middle - (two ? 16 : 9), r.right - 3, middle + (two ? 2 : 9)}, Align::Center, .9f, false, -3);
          if (two) c.text(L"Main", {r.left + 3, middle, r.right - 3, middle + 16}, Align::Center, .55f, false, -3);
        }
        y += ScreensHeight - 50;
      } else if (s.type == L"headline") {
        c.text(s.hint, {Pad, y, FlyoutWidth - Pad, y + 19}, Align::Left, .6f, false, -1);
        c.text(s.label, {Pad, y + 18, FlyoutWidth - Pad, y + 44}, Align::Left, 1, true, 1);
      } else {
        c.text(s.label, {Pad, y, 170, y + 46}, Align::Left, .85f, false, -1);
        c.text(s.text, {170, y, FlyoutWidth - Pad, y + 46}, Align::Right, .6f, false, -1);
      }
    }
    track(FlyoutWidth - 5, top, y - 4, SettingRows, int(m.fx.settings.size()), m.scroll);
    return y;
  }
  void label(std::wstring const& name, std::wstring const& value, float y) {
    c.text(name, {Pad, y, FlyoutWidth - Pad, y + 20}, Align::Left, .6f, false, -1);
    if (!value.empty()) c.text(value, {Pad, y, FlyoutWidth - Pad, y + 20}, Align::Right, .9f, false, -1);
  }
  void entry(Model const& m, std::wstring const& value, float y) {
    control({Pad, y, FlyoutWidth - Pad, y + 36}, Act::Field, 0, .08f);
    std::wstring s = m.typing ? m.field : value;
    c.text(s, {Pad + 12, y, FlyoutWidth - Pad - 34, y + 36});
    if (m.typing) {
      float x = Pad + 13 + (std::min)(c.measure(s), Wide - 48);
      c.fill({x, y + 9, x + 1.5f, y + 27}, 0, c.theme.accent);
      c.outline({Pad, y, FlyoutWidth - Pad, y + 36}, inner(), c.theme.accent, .9f);
    }
    c.glyph(m.typing ? icon::Check : icon::Edit, {FlyoutWidth - Pad - 32, y, FlyoutWidth - Pad - 4, y + 36}, c.theme.text, .6f, 13);
  }
  void chip(Rect r, std::wstring const& name, bool now, Act a, int arg) {
    control(r, a, arg, now ? 0 : .07f);
    if (now) c.fill(r, inner(), c.theme.accent);
    c.draw(name, r, Align::Center, now ? c.theme.surface : c.theme.text, now ? 1.f : .85f, c.theme.size - 1, now, false);
  }
  void device(Model const& m) {
    if (!has_device(m)) return lights(m);
    auto& l = m.set()[m.device];
    header(l.name);
    toggle(FlyoutWidth - Pad, 28, l.on, Act::LightToggle, m.device);
    float left = Pad + 8, right = FlyoutWidth - Pad - 8;
    label(L"Brightness", std::to_wstring(l.brightness) + L"%", 52);
    slider({left, 70, right, 98}, l.brightness / 100.f, Act::LightBrightness, true);
    float w = (Wide - 18) / 4;
    int html = int(std::size(LightModes)) - 1; // the last one opens the list of HTML effects
    for (int i = 0; i < (m.in_scene ? html : html + 1); i++) {
      float x = Pad + i % 4 * (w + 6), y = 104 + i / 4 * 34.f;
      bool now = i == html ? !l.effect_name.empty() : l.follow ? i == 1 : i != 1 && l.effect == LightModes[i].id;
      chip({x, y, x + w, y + 28}, LightModes[i].name, now, i == html ? Act::EffectsOne : Act::LightMode, i);
    }
    if (l.follow) dream(l);
    else if (!l.effect_name.empty()) scripted(m, l);
    else if (!l.effect.empty()) effect(l);
    else color(m, l);
    if (m.in_scene) return;
    chip({Pad, 496, FlyoutWidth - Pad, 530}, m.confirm == Act::LightRemove ?
         L"Press again to remove from Luma and scenes" : L"Remove from Luma", false, Act::LightRemove, 0);
    if (l.screen) chip({Pad, 538, FlyoutWidth - Pad, 572}, L"GIF on the keyboard's screen", false, Act::SetupOpen, 1);
    float y = 382;
    label(L"Name and icon", L"", y);
    if (l.usb && l.own) {
      control({FlyoutWidth - Pad - 130, y - 2, FlyoutWidth - Pad + 4, y + 21}, Act::LightRelease);
      c.text(L"Its own lighting", {FlyoutWidth - Pad - 126, y, FlyoutWidth - Pad, y + 20}, Align::Right, .9f, false, -1);
    }
    entry(m, l.name, y + 22);
    float cell = Wide / std::size(LightIcons);
    for (int i = 0; i < int(std::size(LightIcons)); i++) {
      bool now = l.icon == LightIcons[i].id;
      Rect r{Pad + i * cell + 2, y + 66, Pad + (i + 1) * cell - 2, y + 106};
      control(r, Act::LightIcon, i, now ? .14f : 0);
      c.glyph(LightIcons[i].glyph, r, now ? c.theme.accent : c.theme.text, now ? 1 : .6f, 17);
    }
  }
  void color(Model const& m, Light const& l) {
    float left = Pad + 8, right = FlyoutWidth - Pad - 8;
    label(L"Color", mode(l), 178);
    std::vector<unsigned> wheel;
    for (int i = 0; i <= 12; i++) wheel.push_back(hsv(i / 12.f, 1, 1));
    picker({left, 200, right, 228}, m.hue, Act::LightHue, wheel, hsv(m.hue, 1, 1), !l.kelvin);
    picker({left, 230, right, 258}, m.sat, Act::LightSat, {0xFFFFFF, hsv(m.hue, 1, 1)}, hsv(m.hue, m.sat, 1), !l.kelvin);
    label(L"White", l.kelvin ? std::to_wstring(l.kelvin) + L" K" : L"", 264);
    picker({left, 286, right, 314}, float(l.kelvin - KelvinLow) / (KelvinHigh - KelvinLow), Act::LightKelvin,
           {white(KelvinLow), 0xFFFFFF, white(KelvinHigh)}, white(l.kelvin ? l.kelvin : KelvinLow), l.kelvin != 0);
    float step = (Wide - 30) / (std::size(Swatches) - 1);
    for (int i = 0; i < int(std::size(Swatches)); i++) dab(Pad + 15 + i * step, 348, Swatches[i], !l.kelvin && l.color == Swatches[i], Act::LightColor, i);
  }
  void dab(float x, float y, unsigned rgb, bool now, Act a, int i) {
    v.hits.push_back({{x - 16, y - 16, x + 16, y + 16}, a, i});
    c.dot(x, y, 11 + 2 * glow(), rgb);
    if (now || v.focus == int(v.hits.size()) - 1) c.outline({x - 16, y - 16, x + 16, y + 16}, 16, c.theme.text, .9f, 2);
  }
  void scripted(Model const& m, Light const& l) {
    label(L"Effect", L"", 180);
    c.text(l.effect_name, {Pad, 204, FlyoutWidth - Pad, 230}, Align::Left, 1, true, 1);
    if (m.in_scene) return;
    float w = (Wide - 8) / 2;
    chip({Pad, 246, Pad + w, 278}, L"Its settings", false, Act::EffectOpen, -1);
    chip({Pad + w + 8, 246, FlyoutWidth - Pad, 278}, L"Another effect", false, Act::EffectsOne, 0);
    chip({Pad, 288, FlyoutWidth - Pad, 320}, L"Match its colors to the other lights", false, Act::MatchOpen, 0);
  }
  // Lights show one and the same value differently. Here all of them show one colour while this one is adjusted.
  void match(Model const& m) {
    if (!has_device(m)) return lights(m);
    auto& l = m.set()[m.device];
    header(L"Match " + l.name);
    c.text(L"All lights with an effect show this color:", {Pad, 50, FlyoutWidth - Pad, 72}, Align::Left, .6f, false, -1);
    float step = (Wide - 30) / 5;
    for (int i = 0; i < int(std::size(MatchColors)); i++) {
      wchar_t hex[8]; swprintf_s(hex, L"#%06X", MatchColors[i]);
      dab(Pad + 15 + i * step, 98, MatchColors[i], m.match == hex, Act::MatchShow, i);
    }
    wchar_t const* names[] = {L"Red", L"Green", L"Blue", L"Color strength"};
    for (int i = 0; i < 4; i++) {
      float y = 128 + i * 50.f;
      label(names[i], std::to_wstring(int(l.match[i] * (i == 3 ? 200 : 100) + .5f)) + L"%", y);
      slider({Pad + 8, y + 18, FlyoutWidth - Pad - 8, y + 44}, l.match[i], Act::MatchSlide, true);
      v.hits.back().arg = i;
    }
    c.text(L"Going back shows the effect again.", {Pad, 328, FlyoutWidth - Pad, 348}, Align::Left, .55f, false, -2);
    chip({Pad, 358, FlyoutWidth - Pad, 392}, L"Start over", false, Act::MatchReset, 0);
  }
  void dream(Light const& l) {
    if (l.usb) {
      c.text(L"Follows the part of the screen it sits below.", {Pad, 196, FlyoutWidth - Pad, 216}, Align::Center, .7f, false, -1);
      row(L"Mounted the other way round", L"Swaps left and right", 236, l.flip, Act::LightFlip);
      return;
    }
    label(L"Part of the screen", L"", 180);
    float w = (Wide - 16) / 5;
    for (int i = 0; i < 5; i++) chip({Pad + i * (w + 4), 204, Pad + i * (w + 4) + w, 232}, Areas[i].name, l.area == Areas[i].id, Act::LightArea, i);
    row(L"Colors along the light", L"Off: one color for the whole light", 246, l.split, Act::LightSplit);
    if (l.split) row(L"Mounted the other way round", L"Swaps the ends", 296, l.flip, Act::LightFlip);
  }
  void row(wchar_t const* name, wchar_t const* note, float y, bool on, Act a) {
    c.text(name, {Pad, y + 2, FlyoutWidth - 70, y + 22}, Align::Left, 1, true, -1);
    c.text(note, {Pad, y + 21, FlyoutWidth - 70, y + 39}, Align::Left, .55f, false, -2);
    toggle(FlyoutWidth - Pad, y + 20, on, a, 0);
  }
  void effect(Light const& l) {
    label(L"Colors", l.palette.empty() ? L"Automatic" : std::to_wstring(l.palette.size()) + L" chosen", 180);
    float step = (Wide - 30) / 6;
    for (int i = 0; i < int(std::size(Paints)); i++)
      dab(Pad + 15 + i % 7 * step, 222 + i / 7 * 38.f, Paints[i], std::find(l.palette.begin(), l.palette.end(), Paints[i]) != l.palette.end(), Act::LightPalette, i);
    label(L"Speed", std::to_wstring(l.speed), 290);
    slider({Pad + 8, 310, FlyoutWidth - Pad - 8, 338}, l.speed / 100.f, Act::LightSpeed, true);
  }
  void scenes(Model const& m) {
    header(L"Room scenes");
    float y = 56;
    if (m.scenes.empty()) {
      c.text(L"Set your lights how you like them,", {Pad, y, FlyoutWidth - Pad, y + 22}, Align::Center, .6f, false, -1);
      c.text(L"then save the whole room as one scene.", {Pad, y + 20, FlyoutWidth - Pad, y + 42}, Align::Center, .6f, false, -1);
      y += 56;
    }
    for (int i = m.scroll; i < (std::min)(int(m.scenes.size()), m.scroll + SceneRows); i++, y += 44) {
      bool now = m.scenes[i].id == m.scene;
      control({Pad - 4, y, FlyoutWidth - Pad - 38, y + 40}, Act::SceneApply, i, now ? .1f : 0);
      c.glyph(now ? icon::Check : icon::Layers, {Pad + 4, y, Pad + 28, y + 40}, now ? c.theme.accent : c.theme.text, now ? 1 : .6f, 14);
      c.text(m.scenes[i].name, {Pad + 40, y, FlyoutWidth - Pad - (now && m.dirty ? 104 : 46), y + 40}, Align::Left, 1, now);
      if (now && m.dirty) c.text(L"Changed", {Pad, y, FlyoutWidth - Pad - 48, y + 40}, Align::Right, .6f, false, -2);
      control({FlyoutWidth - Pad - 34, y, FlyoutWidth - Pad + 4, y + 40}, Act::SceneOpen, i);
      c.glyph(icon::Edit, {FlyoutWidth - Pad - 34, y, FlyoutWidth - Pad + 4, y + 40}, c.theme.text, .7f, 13);
    }
    bar_mark(m, 56, y - 4, SceneRows, int(m.scenes.size()));
    control({Pad - 4, y + 8, FlyoutWidth - Pad + 4, y + 52}, Act::SceneNew, 0, .07f);
    c.glyph(icon::Add, {Pad + 4, y + 8, Pad + 28, y + 52}, c.theme.accent, 1, 14);
    c.text(L"Save the room as a new scene", {Pad + 40, y + 8, FlyoutWidth - Pad, y + 52}, Align::Left, 1, true, -1);
  }
  void scene_edit(Model const& m) {
    std::wstring name;
    for (auto& s : m.scenes) if (s.id == m.editing) name = s.name;
    header(L"Edit scene");
    label(L"Name", L"", 54);
    entry(m, name, 78);
    float y = 126;
    for (int i = m.scroll; i < (std::min)(int(m.open.size()), m.scroll + EditRows); i++, y += 46) {
      auto& l = m.open[i];
      control({Pad - 4, y, FlyoutWidth - Pad - 48, y + 42}, Act::SceneLightOpen, i, l.in ? .05f : 0);
      if (l.in && l.on) c.fill({Pad + 4, y + 9, Pad + 28, y + 33}, inner(), shown(l)); else c.layer({Pad + 4, y + 9, Pad + 28, y + 33}, inner(), .1f);
      c.text(l.name, {Pad + 38, y + 3, 230, y + 23}, Align::Left, l.in ? 1 : .5f, true, -1);
      l.online ? c.text(!l.in ? L"Not in this scene" : mode(l), {Pad + 38, y + 21, 230, y + 39}, Align::Left, .55f, false, -2) : c.text(L"Not reachable", {Pad + 38, y + 21, 230, y + 39}, Align::Left, .55f, false, -2);
      if (l.in) c.text(std::to_wstring(l.brightness) + L"%", {200, y, FlyoutWidth - Pad - 56, y + 42}, Align::Right, l.on ? .6f : 0, false, -2);
      toggle(FlyoutWidth - Pad, y + 21, l.in, Act::SceneLight, i);
    }
    track(FlyoutWidth - 5, 126, y - 4, EditRows, int(m.open.size()), m.scroll);
    y += 6;
    struct Row { wchar_t const *g, *name, *note; Act a; };
    for (auto& r : {Row{icon::Bulb, L"Show it in the room", L"On", Act::SceneShow}, {icon::Save, L"Replace with the room as it is now", L"Saved", Act::SceneUpdate}, {icon::Delete, L"Delete scene", L"Press again", Act::SceneDelete}}) {
      bool ask = m.confirm == r.a || (r.a == Act::SceneShow && m.scene == m.editing && !m.dirty);
      control({Pad - 4, y, FlyoutWidth - Pad + 4, y + 42}, r.a, 0, ask ? .14f : .05f);
      c.glyph(r.g, {Pad + 4, y, Pad + 28, y + 42}, ask ? c.theme.accent : c.theme.text, .9f, 14);
      c.text(r.name, {Pad + 40, y, FlyoutWidth - Pad, y + 42}, Align::Left, 1, false, -1);
      if (ask) c.text(r.note, {Pad, y, FlyoutWidth - Pad - 6, y + 42}, Align::Right, .7f, false, -1);
      y += 46;
    }
  }
};
}
