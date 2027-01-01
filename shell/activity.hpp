// The Activity panel: what programs use now, where the time went, and how games ran.
// Everything comes from Luma Core on this PC, which measures, keeps and compares it. See docs/CORE.md.
#pragma once
#include "panels.hpp"
#include <winhttp.h>
#include <sddl.h>
#include <winrt/Windows.Data.Json.h>
#include <array>
namespace luma {
constexpr UINT WM_ACTIVITY = WM_APP + 12;
constexpr unsigned SeriesOne = 0x338CED, SeriesTwo = 0xE76624, Warning = 0xFFB000;

inline std::wstring spell(double seconds) {
  long long m = (long long)(seconds / 60);
  if (m < 1) return L"< 1 min";
  if (m < 60) return std::to_wstring(m) + L" min";
  return std::to_wstring(m / 60) + L" h" + (m % 60 ? L" " + std::to_wstring(m % 60) + L" min" : L"");
}
inline std::wstring bytes(double v) {
  wchar_t s[32];
  if (v >= 1073741824.) swprintf_s(s, L"%.1f GB", v / 1073741824.); else swprintf_s(s, L"%.0f MB", v / 1048576.);
  return s;
}
// Below zero stands for "not known".
inline std::wstring figure(double v, wchar_t const* unit = L"") { return v < 0 ? L"\u2013" : std::to_wstring(std::lround(v)) + unit; }

// Asks Core over its local address, off the drawing thread. The key is the one only this Windows user can open.
class ActivityFeed {
 public:
  struct Reply { bool brief = false, online = false; int span = 0; bool week = false; Activity data; }; // span: only data.past, over so many days
  // brief: only what is unusual, which costs Core next to nothing.
  static void ask(HWND w, bool brief, int days = 7, std::wstring game = L"") {
    if (busy.exchange(true)) return;
    std::thread([=] {
      auto r = std::make_unique<Reply>();
      r->brief = brief;
      try {
        auto text = get(brief ? L"/v1/activity/unusual" : L"/v1/activity/report?days=" + std::to_wstring(days) + (game.empty() ? L"" : L"&game=" + escape(game)));
        if (!text.empty()) { read(*r, text); r->online = true; }
      } catch (...) { r->online = false; }
      busy = false;
      if (PostMessageW(w, WM_ACTIVITY, 0, LPARAM(r.get()))) r.release();
    }).detach();
  }
  // The months that Luma Server keeps, if one is connected. Core passes the question on, so it can take seconds.
  static void ask_past(HWND w, int span) {
    static std::atomic<int> asked = 0;
    if (asked.exchange(span) == span) return;
    std::thread([=] {
      auto r = std::make_unique<Reply>();
      r->span = span;
      auto& p = r->data.past;
      try {
        DWORD code = 0;
        auto text = get(L"/v1/activity/history?days=" + std::to_wstring(span), &code);
        p.state = code == 200 ? Past::Ready : code == 404 ? Past::NoServer : Past::Away;
        if (code == 200) read_past(p, text);
      } catch (...) { p = {}; p.state = Past::Away; }
      int mine = span;
      asked.compare_exchange_strong(mine, 0);
      if (PostMessageW(w, WM_ACTIVITY, 0, LPARAM(r.get()))) r.release();
    }).detach();
  }
  static constexpr wchar_t const* Sorts[] = {L"", L"&kind=games", L"&kind=updates", L"&kind=crashes", L"&kind=unusual"};
  static void ask_week(HWND w, int ago, int sort) {
    static std::atomic<int> asked = -1;
    int mine = ago * 10 + sort;
    if (asked.exchange(mine) == mine) return;
    std::thread([=] {
      auto r = std::make_unique<Reply>();
      r->week = true;
      r->data.ago = ago; r->data.sort = sort;
      auto& week = r->data.week;
      try {
        auto recap = get(L"/v1/activity/recap?week=" + std::to_wstring(ago)), events = get(std::wstring(L"/v1/activity/timeline?limit=120") + Sorts[sort]);
        if (!recap.empty() && !events.empty()) read_week(week, recap, events);
        week.failed = !week.ready;
      } catch (...) { week = {}; week.failed = true; }
      int own = mine;
      asked.compare_exchange_strong(own, -1);
      if (PostMessageW(w, WM_ACTIVITY, 0, LPARAM(r.get()))) r.release();
    }).detach();
  }
  static void read_week(Week& w, std::string const& recap, std::string const& events) {
    using namespace winrt::Windows::Data::Json;
    auto number = [](JsonObject const& o, wchar_t const* k) { auto v = o.TryLookup(k); return v && v.ValueType() == JsonValueType::Number ? v.GetNumber() : -1.; };
    auto word = [](JsonObject const& o, wchar_t const* k) { return std::wstring(o.GetNamedString(k, L"")); };
    auto whole = [](double v) { return std::to_wstring(std::lround(v)); };
    auto all = JsonObject::Parse(winrt::to_hstring(recap));
    w.seconds = number(all, L"seconds"); w.games = number(all, L"games_seconds");
    if (auto b = all.TryLookup(L"before"); b && b.ValueType() == JsonValueType::Object) w.before = number(b.GetObject(), L"seconds");
    for (auto v : all.GetNamedArray(L"daily")) { auto o = v.GetObject(); w.days.push_back({day(word(o, L"day"), L"ddd"), number(o, L"seconds"), number(o, L"games")}); }
    for (auto v : all.GetNamedArray(L"changed")) {
      auto o = v.GetObject();
      w.lines.push_back((o.GetNamedBoolean(L"slower", false) ? L"!" : L"") + word(o, L"title") + L": " + whole(number(o, L"fps")) + L" fps since " + word(o, L"since") + L", was " + whole(number(o, L"was")));
    }
    if (int n = int(number(all, L"power_losses")); n > 0) w.lines.push_back(n == 1 ? L"!The PC went off once without shutting down" : L"!The PC went off " + std::to_wstring(n) + L" times without shutting down");
    if (int n = int(number(all, L"crashes")); n > 0) w.lines.push_back(n == 1 ? L"!1 crash" : L"!" + std::to_wstring(n) + L" crashes");
    for (auto v : all.GetNamedArray(L"games")) {
      auto o = v.GetObject();
      double fps = number(o, L"fps"), usual = number(o, L"usual");
      w.lines.push_back(word(o, L"title") + L": " + spell(number(o, L"seconds")) + (fps >= 0 ? L", " + whole(fps) + L" fps" : L"") + (fps >= 0 && usual >= 0 && std::abs(fps - usual) >= 3 ? L", usually " + whole(usual) : L""));
    }
    for (auto v : all.GetNamedArray(L"apps")) { auto o = v.GetObject(); w.lines.push_back(word(o, L"title") + L": " + spell(number(o, L"seconds"))); }
    for (auto v : JsonArray::Parse(winrt::to_hstring(events))) {
      auto o = v.GetObject();
      auto t = clock(number(o, L"at"), 0);
      w.events.push_back({word(o, L"title"), word(o, L"text"), t.day + L", " + t.hour, word(o, L"kind")});
    }
    w.ready = true;
  }
  static void read_past(Past& p, std::string const& text) {
    using namespace winrt::Windows::Data::Json;
    auto number = [](JsonObject const& o, wchar_t const* k) { auto v = o.TryLookup(k); return v && v.ValueType() == JsonValueType::Number ? v.GetNumber() : -1.; };
    auto word = [](JsonObject const& o, wchar_t const* k) { auto v = o.TryLookup(k); return v && v.ValueType() == JsonValueType::String ? std::wstring(v.GetString()) : std::wstring(); };
    auto all = JsonObject::Parse(winrt::to_hstring(text));
    auto now = all.GetNamedObject(L"now");
    p.seconds = number(now, L"seconds"); p.games = number(now, L"games"); p.known = int((std::max)(0., number(all, L"known")));
    if (auto b = all.TryLookup(L"before"); b && b.ValueType() == JsonValueType::Object) p.before = number(b.GetObject(), L"seconds");
    auto unit = word(all, L"unit");
    for (auto v : all.GetNamedArray(L"bars")) {
      auto o = v.GetObject();
      bool known = o.GetNamedBoolean(L"known", false);
      p.bars.push_back({day(word(o, L"day"), unit == L"month" ? L"MMM" : L"d MMM"), known ? number(o, L"seconds") : -1, known ? number(o, L"games") : -1});
    }
    for (auto v : all.GetNamedArray(L"apps")) {
      auto o = v.GetObject();
      auto title = word(o, L"title");
      auto g = Apps::symbol(L"\\" + word(o, L"app") + L".exe", title);
      p.apps.push_back({title, g ? g : Apps::any(), (std::max)(0., number(o, L"seconds")), number(o, L"before")});
    }
    for (auto v : all.GetNamedArray(L"findings")) {
      auto o = v.GetObject();
      p.findings.push_back({word(o, L"title"), word(o, L"text"), day(word(o, L"since"), L"d MMM yyyy"), o.GetNamedBoolean(L"open", false)});
    }
  }
  static void read(Reply& r, std::string const& text) {
    using namespace winrt::Windows::Data::Json;
    auto number = [](JsonObject const& o, wchar_t const* k) { auto v = o.TryLookup(k); return v && v.ValueType() == JsonValueType::Number ? v.GetNumber() : -1.; };
    auto word = [](JsonObject const& o, wchar_t const* k) { auto v = o.TryLookup(k); return v && v.ValueType() == JsonValueType::String ? std::wstring(v.GetString()) : std::wstring(); };
    auto yes = [](JsonObject const& o, wchar_t const* k) { auto v = o.TryLookup(k); return v && v.ValueType() == JsonValueType::Boolean && v.GetBoolean(); };
    auto part = [](JsonObject const& o, wchar_t const* k) { auto v = o.TryLookup(k); return v && v.ValueType() == JsonValueType::Object ? v.GetObject() : JsonObject(); };
    auto each = [](JsonObject const& o, wchar_t const* k) { auto v = o.TryLookup(k); return v && v.ValueType() == JsonValueType::Array ? v.GetArray() : JsonArray(); };
    auto& a = r.data;
    long long now = std::time(nullptr);
    auto when = [&](double ms) { long long s = now - (long long)(ms / 1000); return ago((std::max)(0ll, s)) + (s < 60 ? L"" : L" ago"); };
    auto unusual = [&](JsonArray const& list) {
      for (auto v : list) { auto o = v.GetObject(); a.unusual.push_back({(long long)number(o, L"id"), word(o, L"title"), word(o, L"text"), when(number(o, L"until")), yes(o, L"open")}); }
    };
    auto glyph = [](std::wstring const& app, std::wstring const& title, bool game) {
      auto g = Apps::symbol(L"\\" + app + L".exe", title);
      return g ? g : game ? Games::sign() : Apps::any();
    };
    if (r.brief) return unusual(JsonArray::Parse(winrt::to_hstring(text)));
    auto all = JsonObject::Parse(winrt::to_hstring(text));
    unusual(each(all, L"unusual"));
    a.fps = word(all, L"fps");
    a.game = word(all, L"game");
    auto pc = part(all, L"hardware"), card = part(pc, L"gpu"), memory = part(pc, L"memory");
    a.cpu = number(part(pc, L"cpu"), L"percent");
    a.gpu = number(card, L"percent"); a.heat = number(card, L"temperature");
    a.memory = number(memory, L"used"); a.memory_all = number(memory, L"total");
    a.vram = number(card, L"memory_used"); a.vram_all = number(card, L"memory_total");
    auto live = part(all, L"play");
    auto game = word(live, L"app");
    for (auto v : each(part(all, L"now"), L"apps")) {
      auto o = v.GetObject();
      Used u{word(o, L"title"), nullptr, 0, number(o, L"cpu"), number(o, L"gpu"), number(o, L"memory")};
      auto app = word(o, L"app");
      u.front = yes(o, L"front");
      u.glyph = glyph(app, u.title, app == game);
      if (app == game) a.live.title = u.title;
      a.now.push_back(std::move(u));
    }
    if (!game.empty()) {
      if (a.live.title.empty()) a.live.title = word(live, L"name");
      a.live.seconds = double(now) - number(live, L"since") / 1000;
      a.live.fps = number(live, L"fps"); a.live.average = number(live, L"average"); a.live.low = number(live, L"low");
      for (auto v : each(live, L"recent")) { auto o = v.GetObject(); a.live.frames.push_back({number(o, L"fps"), number(o, L"low"), when(number(o, L"at"))}); }
    }
    for (auto v : each(all, L"daily")) {
      auto o = v.GetObject();
      a.daily.push_back({day(word(o, L"day")), (std::max)(0., number(o, L"seconds")), (std::max)(0., number(o, L"games"))});
    }
    for (auto v : each(all, L"apps")) {
      auto o = v.GetObject();
      Used u{word(o, L"title"), nullptr, number(o, L"seconds"), number(o, L"cpu"), number(o, L"gpu"), number(o, L"memory")};
      u.game = yes(o, L"game"); u.visible = number(o, L"visible");
      u.glyph = glyph(word(o, L"app"), u.title, u.game);
      a.apps.push_back(std::move(u));
    }
    if (double since = number(all, L"visible_since"); since > 0) { auto t = clock(since, 0); a.visible_since = a.days > 1 ? t.day + L", " + t.hour : t.hour; }
    for (auto v : each(all, L"games")) {
      auto o = v.GetObject();
      a.games.push_back({word(o, L"app"), word(o, L"title"), when(number(o, L"last")), number(o, L"seconds"), number(o, L"fps"), int(number(o, L"sessions"))});
    }
    for (auto v : each(all, L"plays")) {
      auto o = v.GetObject();
      a.plays.push_back({when(number(o, L"start")), number(o, L"seconds"), number(o, L"typical"), number(o, L"low"), number(o, L"gpu"), number(o, L"temperature")});
    }
    auto load = [&](JsonObject const& o, wchar_t const* end) {
      auto n = [&](wchar_t const* k) { return number(o, (std::wstring(k) + end).c_str()); };
      return Level{n(L"cpu"), n(L"gpu"), n(L"temperature"), n(L"memory"), n(L"vram")};
    };
    auto trend = part(all, L"trend"), gaming = part(trend, L"gaming"), other = part(trend, L"other");
    a.gaming = load(gaming, L""); a.other = load(other, L"");
    auto p1 = load(gaming, L"_high"), p2 = load(other, L"_high");
    a.peak = {(std::max)(p1.cpu, p2.cpu), (std::max)(p1.gpu, p2.gpu), (std::max)(p1.heat, p2.heat), (std::max)(p1.memory, p2.memory), (std::max)(p1.vram, p2.vram)};
    double step = number(trend, L"step");
    auto points = each(trend, L"points");
    for (uint32_t i = 0, days = 0; i < points.Size(); i++) {
      auto o = points.GetObjectAt(i);
      auto [name, hour, first] = clock(number(o, L"at"), step);
      Moment m{name + L" " + hour, L"", load(o, L""), load(o, L"_high"), (std::max)(0., number(o, L"games"))};
      // Under a day stand its hours, under more days their names, and never more than fit.
      if (step < 3600000) { if (i % 24 == 0) m.mark = hour; }
      else if (first && days++ % (points.Size() * step > 8 * 86400000. ? 5 : 1) == 0) m.mark = name;
      a.trend.push_back(std::move(m));
    }
    for (auto v : each(all, L"frames")) { auto o = v.GetObject(); a.frames.push_back({number(o, L"fps"), number(o, L"low"), L""}); }
    if (!a.frames.empty()) {
      auto first = each(all, L"frames").GetObjectAt(0);
      for (uint32_t i = 0; i < a.frames.size(); i++)
        a.frames[i].when = spell((number(each(all, L"frames").GetObjectAt(i), L"at") - number(first, L"at")) / 1000) + L" in";
    }
  }
 private:
  static inline std::atomic<bool> busy = false;
  // "2026-12-31" as the person's Windows writes a short day.
  static std::wstring day(std::wstring const& s, wchar_t const* form = L"ddd d") {
    SYSTEMTIME t{};
    if (swscanf_s(s.c_str(), L"%hu-%hu-%hu", &t.wYear, &t.wMonth, &t.wDay) != 3) return s;
    wchar_t out[32]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &t, form, out, 32, nullptr);
    return out;
  }
  // A moment in this PC's own time: the day, the hour, and whether the day starts within this step.
  struct Local { std::wstring day, hour; bool first; };
  static Local clock(double ms, double step) {
    ULARGE_INTEGER n;
    n.QuadPart = ULONGLONG(ms) * 10000 + 116444736000000000ull;
    FILETIME f{n.LowPart, n.HighPart};
    SYSTEMTIME utc{}, t{};
    FileTimeToSystemTime(&f, &utc);
    SystemTimeToTzSpecificLocalTime(nullptr, &utc, &t);
    wchar_t day[32]{}, hour[32]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &t, L"ddd d", day, 32, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &t, nullptr, hour, 32);
    return {day, hour, t.wHour * 3600000. + t.wMinute * 60000. < step};
  }
  static std::wstring escape(std::wstring const& s) {
    std::wstring out;
    wchar_t hex[4];
    for (unsigned char c : winrt::to_string(s)) { swprintf_s(hex, L"%%%02X", c); out += hex; }
    return out;
  }
 public:
  static std::wstring token() {
    auto file = slurp(own_folder() + L"\\core\\owner.dpapi");
    DATA_BLOB in{DWORD(file.size()), reinterpret_cast<BYTE*>(file.data())}, out{};
    if (file.empty() || !CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return L"";
    std::wstring s(out.pbData, out.pbData + out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return s;
  }
 private:
  static std::string get(std::wstring const& path, DWORD* status = nullptr) {
    struct Handle { HINTERNET h; ~Handle() { if (h) WinHttpCloseHandle(h); } };
    auto key = token();
    if (key.empty()) return "";
    Handle session{WinHttpOpen(L"Luma", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
    if (!session.h) return "";
    WinHttpSetTimeouts(session.h, 2000, 2000, 5000, 8000);
    Handle link{WinHttpConnect(session.h, L"127.0.0.1", 17643, 0)};
    Handle request{link.h ? WinHttpOpenRequest(link.h, L"GET", path.c_str(), nullptr, nullptr, nullptr, 0) : nullptr};
    auto header = L"Authorization: Bearer " + key;
    DWORD code = 0, n = sizeof code;
    if (!request.h || !WinHttpSendRequest(request.h, header.c_str(), DWORD(-1), nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr) ||
        !WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &n, nullptr)) return "";
    if (status) *status = code;
    if (code != 200) return "";
    std::string out;
    char part[8192];
    while (WinHttpReadData(request.h, part, sizeof part, &n) && n && out.size() < (4u << 20)) out.append(part, n);
    return out;
  }
};

// Puts this account into the one Windows group that may read frame times, after Windows has asked for approval.
// Nothing else is granted. It counts from the next sign-in on.
inline bool allow_frame_rates() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
  BYTE user[256];
  DWORD n = 0;
  PWSTR sid = nullptr;
  bool known = GetTokenInformation(token, TokenUser, user, sizeof user, &n) && ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user)->User.Sid, &sid);
  CloseHandle(token);
  if (!known) return false;
  auto args = std::wstring(L"-NoProfile -NonInteractive -WindowStyle Hidden -Command \"try{Add-LocalGroupMember -SID S-1-5-32-559 -Member ") + sid +
    L" -ErrorAction Stop}catch{if($_.FullyQualifiedErrorId -notlike 'MemberExists*'){exit 1}}\"";
  LocalFree(sid);
  auto program = known_powershell();
  SHELLEXECUTEINFOW e{sizeof e};
  e.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
  e.lpVerb = L"runas"; e.lpFile = program.c_str(); e.lpParameters = args.c_str(); e.nShow = SW_HIDE;
  if (!ShellExecuteExW(&e) || !e.hProcess) return false;
  DWORD code = 1;
  WaitForSingleObject(e.hProcess, 60000);
  GetExitCodeProcess(e.hProcess, &code);
  CloseHandle(e.hProcess);
  return code == 0;
}

// ---- Drawing

inline int Painter::activity_rows(Activity const& a) { return a.tab == 0 ? (a.live.title.empty() ? 13 : 8) : a.tab == 1 ? 8 : a.tab == 2 ? 9 : a.tab == 4 ? 8 : a.tab == 5 ? 5 : 1; }
inline int Painter::activity_length(Activity const& a) { return int(a.tab == 0 ? a.now.size() : a.tab == 1 ? a.apps.size() : a.tab == 2 ? a.games.size() : a.tab == 4 ? a.past.apps.size() : a.tab == 5 ? a.week.events.size() : 0); }

// Lines over time on one scale. Returns the place that is pointed at, or -1. Below zero: nothing measured, a gap.
inline int Painter::plot(std::vector<Curve> const& all, Rect r, float top, float step, float label, wchar_t const* unit) {
  size_t n = all[0].values.size();
  auto y = [&](double v) { return r.bottom - (r.bottom - r.top) * float((std::min)(v, double(top))) / top; };
  for (float g = 0; g <= top + .1f; g += step) {
    c.layer({r.left, y(g) - .5f, r.right, y(g) + .5f}, 0, g ? .08f : .2f);
    if (label > 0) c.text(std::to_wstring(int(g)) + unit, {r.left - label, y(g) - 9, r.left - 8, y(g) + 9}, Align::Right, .5f, false, -3);
  }
  float w = (r.right - r.left) / (std::max)(size_t(1), n - 1);
  for (auto& curve : all) {
    std::vector<D2D1_POINT_2F> line;
    for (size_t i = 0; i <= n; i++) {
      double v = i < n ? curve.values[i] : -1;
      if (v >= 0) { line.push_back({r.left + i * w, y(v)}); continue; }
      if (line.size() > 1) c.line(line, curve.rgb, 2); else if (line.size() == 1) c.dot(line[0].x, line[0].y, 2, curve.rgb);
      line.clear();
    }
  }
  int at = -1;
  for (size_t i = 0; i < n; i++) {
    float x = r.left + i * w;
    v.hits.push_back({{x - w / 2, r.top - 6, x + w / 2, r.bottom + 6}, Act::ActivityMark, int(i)});
    if (!hot() || std::none_of(all.begin(), all.end(), [&](auto& l) { return l.values[i] >= 0; })) continue;
    c.layer({x - .5f, r.top, x + .5f, r.bottom}, 0, .4f);
    for (auto& l : all) if (l.values[i] >= 0) { c.dot(x, y(l.values[i]), 6, c.theme.surface); c.dot(x, y(l.values[i]), 4, l.rgb); }
    at = int(i);
  }
  return at;
}
// Frame rates, with the worst moments as a second line. Gives the numbers of the moment that is pointed at.
inline std::wstring Painter::rates(std::vector<Rate> const& all, Rect r, float label) {
  float top = 0;
  Curve low{SeriesTwo, {}}, fps{SeriesOne, {}};
  for (auto& p : all) { top = (std::max)(top, float(p.fps)); low.values.push_back(p.low); fps.values.push_back(p.fps); }
  if (top <= 0) return L"";
  float step = top <= 40 ? 10.f : top <= 80 ? 20.f : top <= 160 ? 40.f : top <= 320 ? 80.f : std::ceil(top / 400) * 100;
  int i = plot({low, fps}, r, std::ceil(top / step) * step, step, label, L"");
  return i < 0 ? L"" : all[i].when + L" \u00B7 " + figure(all[i].fps) + L" fps \u00B7 1% low " + figure(all[i].low);
}
inline void Painter::key_line(float x, float y, unsigned rgb, std::wstring const& name) {
  c.fill({x, y - 1.5f, x + 12, y + 1.5f}, 1.5f, rgb);
  c.text(name, {x + 18, y - 10, x + 140, y + 10}, Align::Left, .65f, false, -2);
}
inline void Painter::activity(Model const& m) {
  auto& a = m.activity;
  constexpr float W = ActivityWidth, H = ActivityHeight;
  plate({0, 0, W, 48});
  c.text(L"Activity", {18, 0, 100, 48}, Align::Left, 1, true, 1);
  struct Tab { int id; wchar_t const* name; float width; };
  float left = 104;
  for (auto [id, name, width] : {Tab{0, L"Now", 54}, {3, L"Performance", 102}, {1, L"Apps", 56}, {2, L"Games", 62}, {4, L"History", 66}, {5, L"Timeline", 74}}) {
    Rect r{left, 8, left + width, 40};
    control(r, Act::ActivityTab, id, id == a.tab ? .14f : 0);
    c.text(name, r, Align::Center, id == a.tab ? 1 : .6f, id == a.tab, -1);
    left += width + 2;
  }
  if (a.tab == 5) {
    float x = W - 8;
    for (auto [ago, name] : {std::pair{0, L"This week"}, {1, L"Last week"}}) {
      Rect r{x - 84, 8, x, 40};
      control(r, Act::ActivitySpan, ago, ago == a.ago ? .14f : 0);
      c.text(name, r, Align::Center, ago == a.ago ? 1 : .6f, ago == a.ago, -1);
      x -= 86;
    }
  } else if (a.tab) {
    float x = W - 8;
    int now = a.tab == 4 ? a.span : a.days;
    using Spans = std::array<std::pair<int, wchar_t const*>, 3>;
    for (auto [days, name] : a.tab == 4 ? Spans{{{365, L"Year"}, {90, L"90 days"}, {30, L"30 days"}}} : Spans{{{30, L"30 days"}, {7, L"7 days"}, {1, L"Today"}}}) {
      Rect r{x - 62, 8, x, 40};
      control(r, Act::ActivitySpan, days, days == now ? .14f : 0);
      c.text(name, r, Align::Center, days == now ? 1 : .6f, days == now, -1);
      x -= 64;
    }
  }
  if (!a.online) {
    plate({0, 56, W, H});
    c.text(a.asked ? L"Luma Core is not running" : L"Loading", {0, 270, W, 294}, Align::Center, .9f, true);
    if (a.asked) c.text(L"It measures and keeps the activity, and starts with Windows.", {0, 296, W, 316}, Align::Center, .6f, false, -1);
    return;
  }
  if (a.tab == 0) activity_now(a); else if (a.tab == 1) activity_apps(a); else if (a.tab == 2) activity_games(a); else if (a.tab == 4) activity_history(a); else if (a.tab == 5) activity_week(a); else activity_performance(a);
}
inline void Painter::used_rows(std::vector<Used> const& all, int from, int rows, Rect r, bool time, std::wstring const& note) {
  float x = r.right - 18, step = 32, y = r.top + 34;
  struct Column { wchar_t const* name; float width; };
  for (auto [name, width] : {Column{L"Memory", 76}, {L"Graphics", 72}, {L"Processor", 76}}) { c.text(name, {x - width, r.top + 6, x, r.top + 32}, Align::Right, .5f, false, -2); x -= width; }
  if (time) { c.text(L"On screen", {x - 92, r.top + 6, x, r.top + 32}, Align::Right, .5f, false, -2); x -= 92; }
  float edge = x;
  c.text(!time ? L"Running now" : L"Active time" + (note.empty() ? L"" : L" \u00B7 on screen counted since " + note), {r.left + 18, r.top + 6, edge - 100, r.top + 32}, Align::Left, .5f, false, -2);
  if (all.empty()) c.text(L"Nothing measured yet", {r.left, r.top + 60, r.right, r.top + 90}, Align::Center, .5f, false, -1);
  double longest = 1;
  for (auto& u : all) longest = (std::max)(longest, u.seconds);
  for (int i = from; i < (std::min)(int(all.size()), from + rows); i++, y += step) {
    auto& u = all[i];
    if (u.front) c.layer({r.left + 6, y, r.right - 10, y + step - 2}, inner(), .07f);
    mark(nullptr, u.glyph, u.title, {r.left + 12, y, r.left + 40, y + step - 2}, 15);
    float names = time ? r.left + 220 : edge - 6;
    c.text(u.title, {r.left + 48, y, names, y + step - 2}, Align::Left, 1, u.front, -1);
    if (time) {
      float room = edge - 24 - names - 82, long_ = (std::max)(3.f, room * float(u.seconds / longest)), mid = y + step / 2 - 1;
      c.bar({names + 8, mid - 5, names + 8 + long_, mid + 5}, 4, SeriesOne);
      c.text(spell(u.seconds), {names + 16 + long_, y, names + 110 + long_, y + step - 2}, Align::Left, .8f, false, -2);
    }
    x = r.right - 18;
    c.text(u.memory < 0 ? L"\u2013" : bytes(u.memory), {x - 76, y, x, y + step - 2}, Align::Right, .8f, false, -1); x -= 76;
    c.text(figure(u.gpu, L"%"), {x - 72, y, x, y + step - 2}, Align::Right, u.gpu >= 1 ? 1 : .5f, false, -1); x -= 72;
    c.text(figure(u.cpu, L"%"), {x - 76, y, x, y + step - 2}, Align::Right, u.cpu >= 1 ? 1 : .5f, false, -1); x -= 76;
    if (time) c.text(u.visible < 0 ? L"\u2013" : spell(u.visible), {x - 92, y, x, y + step - 2}, Align::Right, .8f, false, -1);
  }
  track(r.right - 6, r.top + 36, r.bottom - 8, rows, int(all.size()), from);
}
inline void Painter::activity_now(Activity const& a) {
  constexpr float W = ActivityWidth, H = ActivityHeight, L = 248, R = 256;
  plate({0, 56, L, 260});
  float y = 64;
  auto load = [&](wchar_t const* name, std::wstring const& text, double share, bool full = false) { // full: running out of it is a problem
    c.text(name, {18, y, 130, y + 24}, Align::Left, .6f, false, -1);
    c.text(text, {100, y, L - 18, y + 24}, Align::Right, 1, true, -1);
    c.layer({18, y + 28, L - 18, y + 32}, 2, .16f);
    if (share > 0) c.fill({18, y + 28, 18 + (std::max)(4.f, (L - 36) * float((std::min)(share, 1.))), y + 32}, 2, full && share > .9 ? 0xFF6B5E : c.theme.inactive);
    y += 48;
  };
  auto of = [](double used, double all) { return used < 0 || all <= 0 ? std::wstring(L"\u2013") : bytes(used).substr(0, bytes(used).size() - 3) + L" of " + bytes(all); };
  load(L"Processor", figure(a.cpu, L"%"), a.cpu / 100);
  load(L"Graphics", figure(a.gpu, L"%") + (a.heat > 0 ? L" \u00B7 " + figure(a.heat, L"\u00B0C") : L""), a.gpu / 100);
  load(L"Memory", of(a.memory, a.memory_all), a.memory_all > 0 ? a.memory / a.memory_all : 0, true);
  load(L"Graphics memory", of(a.vram, a.vram_all), a.vram_all > 0 ? a.vram / a.vram_all : 0, true);

  plate({0, 268, L, H});
  c.text(L"Unusual", {18, 274, 130, 304}, Align::Left, 1, true, -1);
  if (a.unusual.empty()) {
    c.glyph(icon::Check, {0, 350, L, 380}, c.theme.text, .4f, 20);
    c.text(L"Nothing stands out", {0, 384, L, 406}, Align::Center, .9f, true, -1);
    c.text(L"Each app is compared with its", {0, 406, L, 424}, Align::Center, .5f, false, -2);
    c.text(L"own past, after a few days.", {0, 422, L, 440}, Align::Center, .5f, false, -2);
  }
  y = 306;
  for (size_t i = 0; i < a.unusual.size() && i < 4; i++, y += 62) {
    auto& u = a.unusual[i];
    c.dot(22, y + 11, 4, u.open ? Warning : c.theme.text, u.open ? 1 : .35f);
    c.text(u.title, {34, y, L - 84, y + 22}, Align::Left, u.open ? 1 : .8f, true, -1);
    c.text(u.open ? L"Now" : u.when, {L - 90, y, L - 14, y + 22}, Align::Right, .5f, false, -2);
    auto cut = u.text.find(L", "); // The number on one line, what is usual under it.
    c.text(u.text.substr(0, cut), {34, y + 20, L - 10, y + 38}, Align::Left, .8f, false, -2);
    if (cut != u.text.npos) c.text(L"U" + u.text.substr((std::min)(u.text.size(), cut + 3)), {34, y + 36, L - 10, y + 54}, Align::Left, .55f, false, -2);
  }

  float top = 56;
  if (!a.live.title.empty()) {
    auto& g = a.live;
    plate({R, 56, W, 216});
    c.text(g.title, {R + 18, 64, W - 120, 90}, Align::Left, 1, true, 1);
    c.text(spell(g.seconds), {W - 130, 64, W - 18, 90}, Align::Right, .6f, false, -1);
    if (a.fps != L"ready") frame_note(a, {R, 100, W, 206});
    else {
      c.text(figure(g.fps), {R + 18, 96, R + 130, 146}, Align::Left, 1, true, 23);
      c.text(g.fps < 0 ? L"In the background" : L"fps now", {R + 18, 140, R + 140, 160}, Align::Left, .6f, false, -2);
      c.text(L"Average " + figure(g.average), {R + 18, 162, R + 140, 182}, Align::Left, .85f, false, -1);
      c.text(L"1% low " + figure(g.low), {R + 18, 182, R + 140, 202}, Align::Left, .85f, false, -1);
      auto note = rates(g.frames, {R + 176, 118, W - 18, 200}, 34);
      if (!note.empty()) c.text(note, {R + 140, 94, W - 18, 112}, Align::Right, .9f, false, -2);
      else { key_line(W - 176, 103, SeriesOne, L"Frame rate"); key_line(W - 78, 103, SeriesTwo, L"1% low"); }
    }
    top = 224;
  }
  plate({R, top, W, H});
  used_rows(a.now, scrolled, activity_rows(a), {R, top, W, H}, false);
}
// How hard the PC worked over the days, and when a game ran.
inline void Painter::activity_performance(Activity const& a) {
  constexpr float W = ActivityWidth, H = ActivityHeight, Low = 326, Half = 364;
  auto& all = a.trend;
  auto line = [&](unsigned rgb, auto pick) { Curve l{rgb, {}}; for (auto& m : all) l.values.push_back(pick(m)); return l; };
  auto share = [](double v, double whole) { return v < 0 || whole <= 0 ? -1 : v / whole * 100; };
  bool any = std::any_of(all.begin(), all.end(), [](auto& m) { return m.mean.cpu >= 0; });
  plate({0, 56, W, Low - 8});
  plate({0, Low, Half, H});
  plate({Half + 8, Low, W, H});
  c.text(L"Load", {18, 62, 200, 88}, Align::Left, 1, true, -1);
  Rect r{62, 100, W - 18, 262};
  if (!any) c.text(L"Nothing measured in this time yet", {0, 160, W, 190}, Align::Center, .5f, false, -1);
  else {
    // When a game ran: a band under the lines.
    float w = (r.right - r.left) / (std::max)(size_t(1), all.size() - 1);
    for (size_t i = 0; i < all.size(); i++) {
      float x = r.left + i * w;
      if (all[i].games > 0) c.fill({(std::max)(r.left, x - w / 2), 270, (std::min)(r.right, x + w / 2), 276}, 0, c.theme.text, .2f + .5f * float(all[i].games));
      if (!all[i].mark.empty()) c.text(all[i].mark, {(std::min)(x - 40, W - 90), 282, (std::min)(x + 40, W - 10), 302}, Align::Center, .5f, false, -3);
    }
    int i = plot({line(SeriesTwo, [](Moment const& m) { return m.mean.gpu; }), line(SeriesOne, [](Moment const& m) { return m.mean.cpu; })}, r, 100, 25, 44, L"%");
    if (i >= 0) {
      auto& m = all[i];
      c.text(m.when + L" \u00B7 processor " + figure(m.mean.cpu, L"%") + L" \u00B7 graphics " + figure(m.mean.gpu, L"%") + (m.mean.heat >= 0 ? L", " + figure(m.mean.heat, L"\u00B0C") : L"") + (m.games > 0 ? L" \u00B7 in a game" : L""),
        {90, 64, W - 18, 86}, Align::Right, .9f, false, -2);
    } else {
      key_line(W - 312, 75, SeriesOne, L"Processor"); key_line(W - 218, 75, SeriesTwo, L"Graphics");
      c.layer({W - 126, 72, W - 114, 78}, 0, .6f); c.text(L"Game running", {W - 108, 65, W, 85}, Align::Left, .65f, false, -2);
    }
  }
  c.text(L"Memory", {18, Low + 6, 200, Low + 32}, Align::Left, 1, true, -1);
  if (any) {
    int i = plot({line(SeriesTwo, [&](Moment const& m) { return share(m.mean.vram, a.vram_all); }), line(SeriesOne, [&](Moment const& m) { return share(m.mean.memory, a.memory_all); })},
      {62, Low + 72, Half - 18, H - 22}, 100, 50, 44, L"%");
    if (i >= 0) {
      auto& m = all[i];
      c.text(m.when, {90, Low + 8, Half - 18, Low + 30}, Align::Right, .6f, false, -2);
      c.text((m.mean.memory < 0 ? L"\u2013" : bytes(m.mean.memory)) + (m.mean.vram < 0 ? L"" : L" \u00B7 graphics " + bytes(m.mean.vram)), {18, Low + 34, Half - 18, Low + 56}, Align::Right, .9f, false, -2);
    } else { key_line(Half - 196, Low + 45, SeriesOne, L"PC"); key_line(Half - 130, Low + 45, SeriesTwo, L"Graphics card"); }
  }
  // Averages: the same numbers in games and outside of them.
  float y = Low + 6;
  auto row = [&](std::wstring const& name, std::wstring const& x1, std::wstring const& x2, std::wstring const& x3, bool head) {
    c.text(name, {Half + 26, y, Half + 160, y + 28}, Align::Left, head ? 1 : .65f, head, head ? -1.f : -1.5f);
    float x = W - 18;
    for (auto* s : {&x3, &x2, &x1}) { c.text(*s, {x - 84, y, x, y + 28}, Align::Right, head ? .5f : .95f, false, head ? -2.f : -1.f); x -= 80; }
    y += head ? 34 : 37;
  };
  auto size = [](double v) { return v < 0 ? std::wstring(L"\u2013") : bytes(v); };
  row(L"Average", L"In games", L"Otherwise", L"Highest", true);
  row(L"Processor", figure(a.gaming.cpu, L"%"), figure(a.other.cpu, L"%"), figure(a.peak.cpu, L"%"), false);
  row(L"Graphics", figure(a.gaming.gpu, L"%"), figure(a.other.gpu, L"%"), figure(a.peak.gpu, L"%"), false);
  row(L"Graphics heat", figure(a.gaming.heat, L"\u00B0C"), figure(a.other.heat, L"\u00B0C"), figure(a.peak.heat, L"\u00B0C"), false);
  row(L"Memory", size(a.gaming.memory), size(a.other.memory), size(a.peak.memory), false);
  row(L"Graphics mem.", size(a.gaming.vram), size(a.other.vram), size(a.peak.vram), false);
}
// Bars of time, with games as their lower part. Every so many get their name. Below zero: not recorded.
inline void Painter::workdays(std::vector<Workday> const& all, Rect r, int every) {
  size_t n = all.size();
  double most = 0;
  for (auto& d : all) most = (std::max)(most, d.seconds);
  double hours = most / 3600, step = hours <= 1 ? .5 : hours <= 2 ? 1 : hours <= 4 ? 2 : hours <= 9 ? 3 : hours <= 24 ? 6 : hours <= 60 ? 15 : hours <= 120 ? 30 : std::ceil(hours / 200) * 50, top = (std::max)(step, std::ceil(hours / step) * step);
  for (double g = 0; g <= top + .01; g += step) {
    float y = r.bottom - (r.bottom - r.top) * float(g / top);
    c.layer({r.left, y - .5f, r.right, y + .5f}, 0, g ? .08f : .2f);
    c.text(g < 1 && g > 0 ? L"30 min" : std::to_wstring(int(g)) + L" h", {r.left - 60, y - 9, r.left - 8, y + 9}, Align::Right, .5f, false, -3);
  }
  float cell = (r.right - r.left) / n, wide = (std::min)(24.f, cell - 4);
  for (size_t i = 0; i < n; i++) {
    auto& d = all[i];
    float x = r.left + (i + .5f) * cell, high = (r.bottom - r.top) * float((std::max)(0., d.seconds) / 3600 / top), play = (r.bottom - r.top) * float((std::max)(0., d.games) / 3600 / top);
    v.hits.push_back({{x - cell / 2, r.top, x + cell / 2, r.bottom + 22}, Act::ActivityMark, int(i)});
    bool here = hot();
    if (here) {
      c.layer({x - cell / 2 + 1, r.top - 2, x + cell / 2 - 1, r.bottom}, 4, .06f);
      c.text(d.name + L" \u00B7 " + (d.seconds < 0 ? L"not recorded" : spell(d.seconds) + L", games " + spell(d.games)), {r.left, r.top - 22, r.right, r.top - 2}, Align::Right, .9f, false, -2);
    }
    float gap = play > 2 && high - play > 3 ? 2.f : 0;
    if (high - play > 1) c.bar({x - wide / 2, r.bottom - high, x + wide / 2, r.bottom - play - gap}, 4, c.theme.text, here ? .55f : .4f, true);
    if (play > 1) c.bar({x - wide / 2, r.bottom - play, x + wide / 2, r.bottom}, high - play > 1 ? 0.f : 4.f, SeriesOne, 1, true);
    if (int(n - 1 - i) % every == 0) c.text(d.name, {x - 36, r.bottom + 3, x + 36, r.bottom + 21}, Align::Center, i + 1 == n ? .9f : .5f, i + 1 == n, -3);
  }
}
// What Luma Server keeps: longer spans than this PC does, against the span before, and what has changed for good.
inline void Painter::activity_week(Activity const& a) {
  constexpr float W = ActivityWidth, H = ActivityHeight, L = 366, R = 374;
  auto& w = a.week;
  if (!w.ready) {
    plate({0, 56, W, H});
    return c.text(w.failed ? L"Luma Core has no answer" : L"Loading", {0, 280, W, 304}, Align::Center, .9f, true);
  }
  plate({0, 56, W, 250});
  c.text(L"Time at the PC", {18, 62, 180, 88}, Align::Left, .6f, false, -1);
  c.text(spell(w.seconds), {18, 84, 200, 114}, Align::Left, 1, true, 7);
  if (w.before > 0) { long d = std::lround((w.seconds / w.before - 1) * 100); c.text((d > 0 ? L"+" : d < 0 ? L"\u2212" : L"") + std::to_wstring(std::labs(d)) + L"% on the week before", {18, 112, 216, 132}, Align::Left, .6f, false, -2); }
  c.dot(24, 172, 4, SeriesOne); c.text(L"Games " + spell(w.games), {36, 162, 200, 182}, Align::Left, .8f, false, -1);
  c.dot(24, 194, 4, c.theme.text, .4f); c.text(L"Other apps " + spell(w.seconds - w.games), {36, 184, 206, 204}, Align::Left, .8f, false, -1);
  workdays(w.days, {270, 80, W - 18, 222}, 1);

  plate({0, 258, L, H});
  c.text(a.ago ? L"Last week" : L"This week", {18, 264, L - 18, 292}, Align::Left, 1, true, -1);
  if (w.lines.empty()) c.text(L"Nothing recorded", {0, 390, L, 412}, Align::Center, .5f, false, -1);
  float y = 298;
  for (size_t i = 0; i < w.lines.size() && i < 9; i++, y += 28) {
    bool bad = w.lines[i][0] == L'!';
    c.dot(22, y + 12, 4, bad ? Warning : c.theme.text, bad ? 1 : .35f);
    c.text(bad ? w.lines[i].substr(1) : w.lines[i], {34, y, L - 10, y + 24}, Align::Left, bad ? 1 : .8f, false, -1);
  }

  plate({R, 258, W, H});
  c.text(L"What happened", {R + 18, 264, W - 120, 292}, Align::Left, 1, true, -1);
  constexpr wchar_t const* Names[] = {L"Everything", L"Games", L"Updates", L"Crashes", L"Unusual"};
  Rect pick{W - 112, 264, W - 12, 292};
  control(pick, Act::ActivitySort, 0, .08f);
  c.text(Names[a.sort], pick, Align::Center, .8f, false, -1);
  if (w.events.empty()) c.text(L"Nothing so far", {R, 390, W, 412}, Align::Center, .5f, false, -1);
  int rows = activity_rows(a);
  y = 298;
  for (int i = scrolled; i < (std::min)(int(w.events.size()), scrolled + rows); i++, y += 50) {
    auto& e = w.events[i];
    bool bad = e.kind == L"crash" || e.kind == L"hang" || e.kind == L"power_loss" || e.kind == L"unusual";
    c.dot(R + 22, y + 11, 4, bad ? Warning : e.kind == L"game" ? SeriesOne : c.theme.text, bad || e.kind == L"game" ? 1 : .5f);
    c.text(e.title, {R + 34, y, W - 128, y + 22}, Align::Left, 1, true, -1);
    c.text(e.when, {W - 128, y, W - 14, y + 22}, Align::Right, .5f, false, -2);
    c.text(e.text, {R + 34, y + 20, W - 12, y + 40}, Align::Left, .7f, false, -2);
  }
  track(W - 6, 298, H - 8, rows, int(w.events.size()), scrolled);
}
inline void Painter::activity_history(Activity const& a) {
  constexpr float W = ActivityWidth, H = ActivityHeight, L = 366, R = 374;
  auto& p = a.past;
  if (p.state != Past::Ready) {
    plate({0, 56, W, H});
    if (p.state == Past::Loading) return c.text(L"Loading", {0, 280, W, 304}, Align::Center, .9f, true);
    bool none = p.state == Past::NoServer;
    c.text(none ? L"No server connected" : L"The server does not answer", {0, 260, W, 284}, Align::Center, .9f, true);
    c.text(none ? L"Luma Server keeps the activity for good and finds slow changes in it." : L"This PC keeps on recording, and sends it when the server is back.", {0, 286, W, 306}, Align::Center, .6f, false, -1);
    if (none) c.text(L"Connect one in Luma settings, Analytics server.", {0, 304, W, 324}, Align::Center, .6f, false, -1);
    return;
  }
  plate({0, 56, W, 250});
  c.text(L"Time at the PC", {18, 62, 180, 88}, Align::Left, .6f, false, -1);
  c.text(spell(p.seconds), {18, 84, 200, 114}, Align::Left, 1, true, 7);
  std::wstring span = a.span == 365 ? L"the year before" : L"the " + std::to_wstring(a.span) + L" days before";
  if (p.before > 0) { long d = std::lround((p.seconds / p.before - 1) * 100); c.text((d > 0 ? L"+" : d < 0 ? L"\u2212" : L"") + std::to_wstring(std::labs(d)) + L"% on " + span, {18, 112, 216, 132}, Align::Left, .6f, false, -2); }
  else c.text(L"Recorded for " + std::to_wstring(p.known) + (p.known == 1 ? L" day" : L" days"), {18, 112, 216, 132}, Align::Left, .6f, false, -2);
  c.dot(24, 172, 4, SeriesOne); c.text(L"Games " + spell(p.games), {36, 162, 200, 182}, Align::Left, .8f, false, -1);
  c.dot(24, 194, 4, c.theme.text, .4f); c.text(L"Other apps " + spell(p.seconds - p.games), {36, 184, 206, 204}, Align::Left, .8f, false, -1);
  if (!p.bars.empty()) workdays(p.bars, {270, 80, W - 18, 222}, p.bars.size() > 20 ? 5 : p.bars.size() > 12 ? 2 : 1);

  plate({0, 258, L, H});
  c.text(L"Changed for good", {18, 264, L - 18, 292}, Align::Left, 1, true, -1);
  if (p.findings.empty()) {
    c.glyph(icon::Check, {0, 356, L, 386}, c.theme.text, .4f, 20);
    c.text(L"Nothing so far", {0, 390, L, 412}, Align::Center, .9f, true, -1);
    c.text(p.known < 42 ? L"The last two weeks are compared with the months" : L"The last two weeks are like the months before.", {0, 412, L, 430}, Align::Center, .5f, false, -2);
    if (p.known < 42) c.text(L"before them. That takes about six weeks of data.", {0, 428, L, 446}, Align::Center, .5f, false, -2);
  }
  float y = 298;
  for (size_t i = 0; i < p.findings.size() && i < 5; i++, y += 50) {
    auto& f = p.findings[i];
    c.dot(22, y + 11, 4, f.open ? Warning : c.theme.text, f.open ? 1 : .35f);
    c.text(f.title, {34, y, L - 148, y + 22}, Align::Left, f.open ? 1 : .8f, true, -1);
    c.text(f.open ? L"Since " + f.since : L"Over", {L - 150, y, L - 14, y + 22}, Align::Right, .5f, false, -2);
    c.text(f.text, {34, y + 20, L - 10, y + 40}, Align::Left, f.open ? .8f : .55f, false, -2);
  }

  plate({R, 258, W, H});
  bool compared = p.before >= 0;
  c.text(compared ? L"Changed most" : L"Used most", {R + 18, 264, W - 180, 292}, Align::Left, 1, true, -1);
  if (compared) c.text(L"against before", {W - 118, 264, W - 18, 292}, Align::Right, .5f, false, -2);
  if (p.apps.empty()) c.text(L"Nothing recorded in this time", {R, 390, W, 412}, Align::Center, .5f, false, -1);
  int rows = activity_rows(a);
  y = 296;
  for (int i = scrolled; i < (std::min)(int(p.apps.size()), scrolled + rows); i++, y += 32) {
    auto& s = p.apps[i];
    float end = compared ? W - 104 : W - 18;
    mark(nullptr, s.glyph, s.title, {R + 12, y, R + 40, y + 30}, 15);
    c.text(s.title, {R + 48, y, end - 86, y + 30}, Align::Left, 1, false, -1);
    c.text(s.seconds > 0 ? spell(s.seconds) : L"0 min", {end - 90, y, end, y + 30}, Align::Right, .6f, false, -1);
    if (compared) { double d = s.seconds - (std::max)(0., s.before); c.text(std::abs(d) < 60 ? L"same" : (d > 0 ? L"+" : L"\u2212") + spell(std::abs(d)), {end, y, W - 18, y + 30}, Align::Right, .95f, false, -1); }
  }
  track(W - 6, 296, H - 8, rows, int(p.apps.size()), scrolled);
}
inline void Painter::activity_apps(Activity const& a) {
  constexpr float W = ActivityWidth, H = ActivityHeight;
  plate({0, 56, W, 250});
  double total = 0, games = 0;
  for (auto& d : a.daily) { total += d.seconds; games += d.games; }
  size_t n = a.daily.size();
  c.text(L"Time at the PC", {18, 62, 180, 88}, Align::Left, .6f, false, -1);
  c.text(spell(total), {18, 84, 200, 114}, Align::Left, 1, true, 7);
  if (n > 1) c.text(spell(total / n) + L" a day", {18, 112, 200, 132}, Align::Left, .6f, false, -1);
  c.dot(24, 172, 4, SeriesOne); c.text(L"Games " + spell(games), {36, 162, 200, 182}, Align::Left, .8f, false, -1);
  c.dot(24, 194, 4, c.theme.text, .4f); c.text(L"Other apps " + spell(total - games), {36, 184, 200, 204}, Align::Left, .8f, false, -1);
  if (n == 1) { // One day has no course over days: one bar, cut into its parts.
    float x = 220, w = W - 238, split = total > 0 ? w * float(games / total) : 0;
    if (split > 3) c.fill({x, 136, x + split - 1, 164}, 4, SeriesOne);
    if (split < w - 3) c.layer({x + split + (split > 3 ? 1 : 0), 136, x + w, 164}, 4, total > 0 ? .4f : .12f);
  } else if (n) workdays(a.daily, {256, 80, W - 18, 222}, n <= 7 ? 1 : 5);
  plate({0, 258, W, H});
  used_rows(a.apps, scrolled, activity_rows(a), {0, 258, W, H}, true, a.visible_since);
}
inline void Painter::frame_note(Activity const& a, Rect r) {
  float y = (r.top + r.bottom) / 2;
  bool ask = a.fps == L"denied" && !a.granted;
  c.text(a.granted ? L"Sign out of Windows once, then frame rates show up" : ask ? L"Windows does not let Luma read frame rates yet" : L"Frame rates are not available",
    {r.left, y - 34, r.right, y - 14}, Align::Center, .9f, true, -1);
  c.text(a.granted ? L"The new right counts from your next sign-in." : ask ? L"Your account needs to join the group Performance Log Users." : L"The reader for them did not start. The rest is recorded.",
    {r.left, y - 14, r.right, y + 4}, Align::Center, .6f, false, -2);
  if (!ask) return;
  Rect b{(r.left + r.right) / 2 - 70, y + 10, (r.left + r.right) / 2 + 70, y + 40};
  control(b, Act::ActivityAllow, 0, .12f);
  c.text(L"Allow", b, Align::Center, 1, true, -1);
}
inline void Painter::activity_games(Activity const& a) {
  constexpr float W = ActivityWidth, H = ActivityHeight, L = 272, R = 280;
  plate({0, 56, L, H});
  if (a.games.empty()) c.text(L"No games in this time", {0, 280, L, 310}, Align::Center, .5f, false, -1);
  for (int i = scrolled; i < (std::min)(int(a.games.size()), scrolled + activity_rows(a)); i++) {
    auto& g = a.games[i];
    float y = 64 + (i - scrolled) * 54.f;
    control({6, y, L - 8, y + 50}, Act::ActivityGame, i, g.app == a.game ? .12f : 0);
    bool rate = g.fps >= 0;
    c.text(g.title, {18, y + 5, L - (rate ? 78.f : 18.f), y + 27}, Align::Left, 1, g.app == a.game, -1);
    c.text(spell(g.seconds) + L" \u00B7 " + g.when, {18, y + 25, L - (rate ? 78.f : 18.f), y + 45}, Align::Left, .55f, false, -2);
    if (rate) c.text(figure(g.fps) + L" fps", {L - 82, y, L - 18, y + 50}, Align::Right, .9f, false, -1);
  }
  track(L - 6, 64, H - 8, activity_rows(a), int(a.games.size()), scrolled);

  plate({R, 56, W, 330});
  plate({R, 338, W, H});
  std::wstring name;
  for (auto& g : a.games) if (g.app == a.game) name = g.title;
  if (a.plays.empty()) return c.text(L"Play something and it shows up here", {R, 180, W, 206}, Align::Center, .5f, false, -1);
  c.text(name, {R + 18, 62, W - 18, 90}, Align::Left, 1, true, 1);
  auto shown = std::find_if(a.plays.begin(), a.plays.end(), [](auto& p) { return p.fps >= 0; });
  if (shown == a.plays.end()) {
    if (a.fps == L"ready") c.text(L"No frame rates recorded for this game yet", {R, 180, W, 206}, Align::Center, .5f, false, -1);
    else frame_note(a, {R, 100, W, 320});
  } else {
    float x = R + 18;
    for (auto [label, value] : {std::pair{L"Frame rate", figure(shown->fps, L" fps")}, {L"1% low", figure(shown->low, L" fps")}, {L"Graphics", figure(shown->gpu, L"%")}, {L"Graphics heat", figure(shown->heat, L"\u00B0C")}}) {
      c.text(label, {x, 94, x + 110, 112}, Align::Left, .55f, false, -2);
      c.text(value, {x, 110, x + 110, 136}, Align::Left, 1, true, 3);
      x += 112;
    }
    std::vector<Rate> sessions; // Oldest first, as time runs.
    for (auto p = a.plays.rbegin(); p != a.plays.rend(); ++p) if (p->fps >= 0) sessions.push_back({p->fps, p->low, p->when});
    bool across = a.across && sessions.size() > 1;
    if (sessions.size() > 1) for (int i = 0; i < 2; i++) {
      Rect chip{R + 14 + i * 100.f, 140, R + 110 + i * 100.f, 166};
      control(chip, Act::ActivityCourse, i, across == bool(i) ? .14f : .04f);
      c.text(i ? L"All sessions" : L"Last session", chip, Align::Center, across == bool(i) ? 1 : .6f, false, -2);
    } else c.text(shown->when == L"Now" ? L"This session" : L"Session " + shown->when, {R + 18, 144, W - 200, 164}, Align::Left, .6f, false, -2);
    auto note = rates(across ? sessions : a.frames, {R + 52, 180, W - 18, 312}, 34);
    if (!note.empty()) c.text(note, {R + 214, 143, W - 18, 165}, Align::Right, .9f, false, -2);
    else { key_line(W - 176, 154, SeriesOne, L"Frame rate"); key_line(W - 78, 154, SeriesTwo, L"1% low"); }
  }
  float y = 344;
  auto row = [&](std::wstring const& a0, std::wstring const& b, std::wstring const& d, std::wstring const& e, std::wstring const& f, float alpha) {
    c.text(a0, {R + 18, y, R + 130, y + 26}, Align::Left, alpha, false, -1);
    float x = W - 18;
    for (auto* s : {&f, &e, &d, &b}) { c.text(*s, {x - 82, y, x, y + 26}, Align::Right, alpha, false, -1); x -= 82; }
    y += 28;
  };
  row(L"Session", L"Length", L"Frame rate", L"1% low", L"Heat", .5f);
  for (size_t i = 0; i < a.plays.size() && i < 6; i++) { auto& p = a.plays[i]; row(p.when, spell(p.seconds), figure(p.fps), figure(p.low), figure(p.heat, L"\u00B0C"), .9f); }
}
}
