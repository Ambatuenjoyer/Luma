// Data behind the notification, calendar, downloads and plugin panels.
#pragma once
#include "apps.hpp"
#include "system.hpp"
#include "winkey.hpp"
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <atomic>
#include <chrono>
#include <regex>
#include <wincrypt.h>
#include <shlwapi.h>
#include <sstream>
#include <thread>
namespace luma {
constexpr UINT WM_NOTES = WM_APP + 6, WM_DOWNLOADS = WM_APP + 7, WM_GAMES = WM_APP + 9, WM_NEXUS = WM_APP + 13;

inline std::wstring known(REFKNOWNFOLDERID id) {
  PWSTR p = nullptr;
  std::wstring s;
  if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) s = p;
  CoTaskMemFree(p);
  return s;
}
inline std::string slurp(std::wstring const& path) {
  std::ifstream f(path.c_str(), std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}
// Written next to the old file first, so a crash cannot leave half a file.
inline void store(std::wstring const& path, std::string const& text) {
  { std::ofstream f((path + L".tmp").c_str(), std::ios::binary); f << text; if (!f) return; }
  MoveFileExW((path + L".tmp").c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
inline std::wstring known_powershell() { return known(FOLDERID_System) + L"\\WindowsPowerShell\\v1.0\\powershell.exe"; }
// Luma's own files: pinned apps, calendar entries, plugins.
inline std::wstring own_folder() {
  auto dir = known(FOLDERID_LocalAppData) + L"\\Luma";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}
inline std::wstring ago(long long seconds) {
  if (seconds < 60) return L"Now";
  if (seconds < 3600) return std::to_wstring(seconds / 60) + L" min";
  if (seconds < 86400) return std::to_wstring(seconds / 3600) + L" h";
  return std::to_wstring(seconds / 86400) + (seconds < 172800 ? L" day" : L" days");
}

// The notifications Windows is keeping, from its documented listener. Windows asks the person once;
// they can take it back in Settings > Privacy > Notifications. Contents stay in memory and are never logged.
class Notes {
  using Listener = winrt::Windows::UI::Notifications::Management::UserNotificationListener;
  using Access = winrt::Windows::UI::Notifications::Management::UserNotificationListenerAccessStatus;
 public:
  struct State { int access = 0; std::vector<Note> notes; };
  static inline std::atomic<bool> busy = false;
  static void request() { try { Listener::Current().RequestAccessAsync(); } catch (...) {} }
  // Change events only reach packaged apps, so this is asked every few seconds.
  static void read(HWND w) {
    if (busy.exchange(true)) return;
    std::thread([w] {
      auto s = std::make_unique<State>();
      try {
        auto listener = Listener::Current();
        auto a = listener.GetAccessStatus();
        s->access = a == Access::Allowed ? 1 : a == Access::Denied ? 2 : 0;
        if (s->access == 1) for (auto n : listener.GetNotificationsAsync(winrt::Windows::UI::Notifications::NotificationKinds::Toast).get()) {
          Note o;
          o.id = n.Id();
          o.at = winrt::clock::to_time_t(n.CreationTime());
          try { o.app = n.AppInfo().DisplayInfo().DisplayName(); o.aumid = n.AppInfo().AppUserModelId(); } catch (...) {}
          try {
            auto b = n.Notification().Visual().GetBinding(L"ToastGeneric");
            if (b) for (auto t : b.GetTextElements()) {
              std::wstring line(t.Text());
              std::replace(line.begin(), line.end(), L'\n', L' ');
              if (o.title.empty()) o.title = line; else o.text += (o.text.empty() ? L"" : L"  ") + line;
            }
          } catch (...) {}
          if (o.app.empty()) o.app = L"Windows";
          s->notes.push_back(std::move(o));
        }
        std::stable_sort(s->notes.begin(), s->notes.end(), [](auto& a, auto& b) { return a.at > b.at; });
      } catch (...) { s->access = 2; }
      busy = false;
      if (PostMessageW(w, WM_NOTES, 0, LPARAM(s.get()))) s.release();
    }).detach();
  }
  static void drop(unsigned id) { try { Listener::Current().RemoveNotification(id); } catch (...) {} }
  static void clear() { try { Listener::Current().ClearNotifications(); } catch (...) {} }
};

// The newest files in Downloads. Event driven: Windows says when the folder changes, which a running download does all the
// time. The folder is read on a thread of its own, however many files are in it, and never twice at once.
class DownloadFolder {
  struct Data {
    HWND owner = nullptr;
    std::wstring path;
    HANDLE asked = CreateEventW(nullptr, FALSE, TRUE, nullptr); // Set once at the start.
    std::atomic<bool> quit = false;
    ~Data() { CloseHandle(asked); }
  };
  std::shared_ptr<Data> d = std::make_shared<Data>();
  static void work(std::shared_ptr<Data> d) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HANDLE on[] = {d->asked, FindFirstChangeNotificationW(d->path.c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE)};
    bool watch = on[1] != INVALID_HANDLE_VALUE;
    while (WaitForMultipleObjects(watch ? 2 : 1, on, FALSE, INFINITE) != WAIT_FAILED && !d->quit) {
      if (watch && WaitForSingleObject(on[1], 0) == WAIT_OBJECT_0) FindNextChangeNotification(on[1]); // Before reading, so nothing is missed.
      try {
        auto s = std::make_unique<State>(look(d->path));
        if (PostMessageW(d->owner, WM_DOWNLOADS, 0, LPARAM(s.get()))) s.release();
      } catch (...) {} // The folder changed under the reader: the next change brings another try.
      if (WaitForSingleObject(d->asked, 500) == WAIT_OBJECT_0) SetEvent(d->asked); // Twice a second is enough, unless the panel asks.
    }
    if (watch) FindCloseChangeNotification(on[1]);
  }
 public:
  struct State { std::vector<Download> all; bool busy = false; };
  std::wstring path = known(FOLDERID_Downloads);
  explicit DownloadFolder(HWND w) { d->owner = w; d->path = path; std::thread([d = d] { work(d); }).detach(); }
  ~DownloadFolder() { d->quit = true; SetEvent(d->asked); }
  // Replies with WM_DOWNLOADS and an owned State, for take().
  void ask() { SetEvent(d->asked); }
  // True when something on screen changes.
  static bool take(Model& m, State s) {
    bool same = m.downloading == s.busy && std::equal(s.all.begin(), s.all.end(), m.downloads.begin(), m.downloads.end(), [](auto& a, auto& b) { return a.path == b.path && a.note == b.note && a.busy == b.busy; });
    if (m.downloading && !s.busy) m.downloaded = true;
    m.downloading = s.busy; m.downloads = std::move(s.all);
    return !same;
  }
  static wchar_t const* glyph(std::wstring const& ext) {
    auto is = [&](std::initializer_list<wchar_t const*> l) { return std::any_of(l.begin(), l.end(), [&](auto e) { return ext == e; }); };
    if (is({L".zip", L".7z", L".rar", L".gz", L".tar"})) return icon::Zip;
    if (is({L".exe", L".msi", L".msix", L".appx"})) return icon::Box;
    if (is({L".png", L".jpg", L".jpeg", L".gif", L".webp", L".svg", L".bmp"})) return icon::Image;
    if (is({L".mp4", L".mkv", L".mov", L".webm", L".avi"})) return icon::Movie;
    if (is({L".mp3", L".flac", L".wav", L".ogg", L".m4a"})) return icon::Music;
    return icon::File;
  }
  static State look(std::wstring const& path) {
    State out;
    namespace fs = std::filesystem;
    struct Item { fs::directory_entry e; fs::file_time_type at; };
    std::vector<Item> all;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(path, ec)) {
      DWORD a = GetFileAttributesW(e.path().c_str());
      if (a == INVALID_FILE_ATTRIBUTES || a & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
      all.push_back({e, e.last_write_time(ec)});
    }
    size_t n = (std::min)(all.size(), size_t(30));
    std::partial_sort(all.begin(), all.begin() + n, all.end(), [](auto& a, auto& b) { return a.at > b.at; });
    all.resize(n);
    auto now = fs::file_time_type::clock::now();
    for (auto& i : all) {
      Download d;
      auto ext = lower(i.e.path().extension());
      d.path = i.e.path();
      auto age = std::chrono::duration_cast<std::chrono::seconds>(now - i.at).count();
      d.busy = (ext == L".crdownload" || ext == L".part" || ext == L".partial" || ext == L".opdownload" || ext == L".download") && age < 600;
      d.name = d.busy ? i.e.path().stem() : i.e.path().filename();
      bool folder = i.e.is_directory(ec);
      d.glyph = folder ? icon::Folder : glyph(ext);
      wchar_t size[32] = L"Folder";
      if (!folder) StrFormatByteSizeW(LONGLONG(i.e.file_size(ec)), size, 32);
      d.note = d.busy ? std::wstring(L"Downloading, ") + size + L" so far" : std::wstring(size) + L" \u00B7 " + ago(age);
      out.busy |= d.busy;
      out.all.push_back(std::move(d));
    }
    return out;
  }
};

// Entries typed into the calendar. Kept in one small file; nothing is sent anywhere.
class Agenda {
  std::wstring file;
 public:
  explicit Agenda(std::wstring f) : file(std::move(f)) {}
  // "19:30 Dinner" has a time, "Dinner" lasts all day.
  static Event parse(int day, std::wstring const& s) {
    std::wsmatch m;
    if (std::regex_match(s, m, std::wregex(L"\\s*([01]?\\d|2[0-3])[:.]([0-5]\\d)\\s+(\\S.*)"))) return {day, std::stoi(m[1]) * 60 + std::stoi(m[2]), m[3]};
    return {day, -1, s};
  }
  void load(Model& m) const {
    using namespace winrt::Windows::Data::Json;
    m.events.clear();
    JsonArray all{nullptr};
    if (!JsonArray::TryParse(winrt::to_hstring(slurp(file)), all)) return;
    try {
      for (auto v : all) {
        auto o = v.GetObject();
        m.events.push_back({int(o.GetNamedNumber(L"day")), int(o.GetNamedNumber(L"minute")), std::wstring(o.GetNamedString(L"text")), o.GetNamedBoolean(L"told", false)});
      }
    } catch (...) {}
  }
  void save(Model const& m) const {
    using namespace winrt::Windows::Data::Json;
    if (file.empty()) return;
    JsonArray all;
    for (auto& e : m.events) {
      JsonObject o;
      o.Insert(L"day", JsonValue::CreateNumberValue(e.day)); o.Insert(L"minute", JsonValue::CreateNumberValue(e.minute));
      o.Insert(L"text", JsonValue::CreateStringValue(e.text)); o.Insert(L"told", JsonValue::CreateBooleanValue(e.told));
      all.Append(o);
    }
    store(file, winrt::to_string(all.Stringify()));
  }
};

// Games come from Nexus, the launcher, over a local pipe: one JSON request, one JSON reply. Nexus answers only an installed
// Luma, and starts only games it found itself, by the key it gave out.
class Games {
 public:
  struct Reply { std::wstring op; bool online = false, refused = false; int total = 0; std::vector<PluginItem> items; Playing now; std::string text; std::wstring key; DWORD error = 0; }; // text: the list as it came; key: the game to start; error: why there is no answer
  static inline std::wstring pipe = L"\\\\.\\pipe\\Nexus.v1";
  // Nexus notes where it is each time it starts. Empty if it was never started or is gone.
  static std::wstring program() {
    wchar_t s[MAX_PATH]{};
    DWORD n = sizeof s;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Nexus", L"Path", RRF_RT_REG_SZ, nullptr, s, &n)) return L"";
    std::error_code ec;
    return s[0] && s[1] == L':' && std::filesystem::exists(s, ec) ? s : L"";
  }
  // Replies with WM_NEXUS and an owned path: a busy disk can take its time to say whether the file is there.
  static void find(HWND w) { std::thread([w] { auto s = new std::wstring(program()); if (!PostMessageW(w, WM_NEXUS, 0, LPARAM(s))) delete s; }).detach(); }
  static wchar_t const* sign() { return simple_icons().fonts ? L"\1\xF1D2" : icon::Game; } // device-gamepad-2
  static void send(HWND w, std::wstring op, std::wstring key = L"") {
    std::thread([w, op, key] { auto r = call(op, key); r.key = key; answer(w, std::move(r)); }).detach();
  }
  // Starts Nexus, waits until it knows its games and then starts the chosen one.
  static void wake(HWND w, std::wstring app, std::wstring key) {
    std::thread([w, app, key] {
      Reply r{L"launch"};
      if (INT_PTR(ShellExecuteW(nullptr, L"open", app.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32)
        for (auto end = GetTickCount64() + 60000; GetTickCount64() < end; Sleep(1000)) {
          bool unknown = false; // Nexus is up but still looks for its games.
          r = call(L"launch", key, &unknown);
          if (r.online && !unknown) break;
        }
      answer(w, std::move(r));
    }).detach();
  }
  // Reads a list. Throws if it is not one.
  static void read(Reply& r, std::string const& text) {
    using namespace winrt::Windows::Data::Json;
    auto all = JsonObject::Parse(winrt::to_hstring(text));
    auto wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    auto now = std::time(nullptr);
    // Whatever is missing in one game must not cost the whole list.
    auto word = [](JsonObject const& o, wchar_t const* key) { auto v = o.TryLookup(key); return v && v.ValueType() == JsonValueType::String ? v.GetString() : winrt::hstring(); };
    for (auto v : all.GetNamedArray(L"games", {})) {
      auto o = v.GetObject();
      auto t = o.TryLookup(L"last");
      auto last = t && t.ValueType() == JsonValueType::Number ? (long long)(t.GetNumber()) : 0;
      PluginItem i{std::wstring(word(o, L"name")), last > 0 ? ago(now - last) + (now - last < 60 ? L"" : L" ago") : L"Not played", L"", std::wstring(word(o, L"key"))};
      if (i.title.empty() || i.args.empty()) continue;
      i.icon = picture(wic.get(), word(o, L"icon"));
      if (!i.icon) i.symbol = sign();
      r.items.push_back(std::move(i));
    }
    r.total = int(all.GetNamedNumber(L"total", 0));
    if (all.HasKey(L"playing") && all.GetNamedValue(L"playing").ValueType() == JsonValueType::Object) {
      auto o = all.GetNamedObject(L"playing");
      r.now = {std::wstring(word(o, L"name")), int(o.GetNamedNumber(L"seconds", 0)), o.GetNamedBoolean(L"recording", false)};
      r.now.cover = picture(wic.get(), word(o, L"cover"));
    }
  }
 private:
  static void answer(HWND w, Reply&& reply) {
    auto r = new Reply(std::move(reply));
    if (!PostMessageW(w, WM_GAMES, 0, LPARAM(r))) delete r;
  }
  static com_ptr<IWICBitmap> picture(IWICImagingFactory* wic, winrt::hstring const& base64) {
    DWORD n = 0;
    if (base64.empty() || !CryptStringToBinaryW(base64.c_str(), base64.size(), CRYPT_STRING_BASE64, nullptr, &n, nullptr, nullptr)) return nullptr;
    std::vector<BYTE> bytes(n);
    if (!CryptStringToBinaryW(base64.c_str(), base64.size(), CRYPT_STRING_BASE64, bytes.data(), &n, nullptr, nullptr)) return nullptr;
    com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(bytes.data(), n));
    com_ptr<IWICBitmapDecoder> d;
    if (!stream || FAILED(wic->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnLoad, d.put()))) return nullptr;
    return Apps::picture(wic, d.get());
  }
  // Between two answers, and while it starts, Nexus is out of reach for a moment. A request it did not get is sent again.
  static DWORD ask(std::string& in, std::string& out) {
    for (int i = 0;; i++) {
      DWORD n = 0;
      out.assign(1 << 18, 0);
      if (CallNamedPipeW(pipe.c_str(), in.data(), DWORD(in.size()), out.data(), DWORD(out.size()), &n, 1000)) { out.resize(n); return 0; }
      auto e = GetLastError();
      if (i == 2 || (e != ERROR_FILE_NOT_FOUND && e != ERROR_PIPE_BUSY && e != ERROR_SEM_TIMEOUT)) return e ? e : ERROR_GEN_FAILURE;
      Sleep(200);
    }
  }
  static Reply call(std::wstring const& op, std::wstring const& key, bool* unknown = nullptr) {
    using namespace winrt::Windows::Data::Json;
    Reply r{op};
    try {
      JsonObject o;
      o.Insert(L"op", JsonValue::CreateStringValue(op));
      if (!key.empty()) o.Insert(L"key", JsonValue::CreateStringValue(key));
      auto in = winrt::to_string(o.Stringify());
      std::string out;
      if ((r.error = ask(in, out))) return r;
      auto all = JsonObject::Parse(winrt::to_hstring(out));
      r.online = true;
      if (all.HasKey(L"error")) { r.refused = true; if (unknown) *unknown = all.GetNamedString(L"error", L"") == L"Nexus does not have this game."; return r; }
      read(r, out);
      if (op == L"list") r.text = std::move(out);
    } catch (...) { r = {op}; }
    return r;
  }
};

// Icons in the bar with their own dropdown, one small JSON file each. See plugins/README.md.
class Plugins {
  com_ptr<IWICImagingFactory> wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  static std::wstring expand(std::wstring const& s) {
    wchar_t out[2048]{};
    return ExpandEnvironmentStringsW(s.c_str(), out, 2048) ? out : s;
  }
  static std::wstring glyph(std::wstring const& hex) {
    wchar_t* end = nullptr;
    auto c = std::wcstoul(hex.c_str(), &end, 16);
    return hex.empty() || *end || c < 0xE000 || c > 0xF8FF ? L"" : std::wstring(1, wchar_t(c));
  }
  static std::wstring steam(wchar_t const* value) {
    wchar_t s[MAX_PATH]{};
    DWORD n = sizeof s;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", value, RRF_RT_REG_SZ, nullptr, s, &n)) return L"";
    std::replace(s, s + MAX_PATH, L'/', L'\\');
    return s;
  }
 public:
  // own_steam: Steam's own menu instead of the games from Nexus, where both programs are there.
  std::vector<Plugin> load(std::vector<std::wstring> const& folders, bool own_steam = false) {
    using namespace winrt::Windows::Data::Json;
    std::map<std::wstring, Plugin> found; // By file name, so a person's own file replaces a supplied one.
    std::error_code ec;
    for (auto& folder : folders) for (auto& f : std::filesystem::directory_iterator(folder, ec)) {
      if (lower(f.path().extension()) != L".json") continue;
      auto key = lower(f.path().filename());
      found.erase(key);
      try {
        auto o = JsonObject::Parse(winrt::to_hstring(slurp(f.path())));
        // %PLUGINS% is the folder the file lies in, for a plugin that brings files of its own.
        auto fill = [&](winrt::hstring const& text) {
          std::wstring s(text);
          if (auto at = s.find(L"%PLUGINS%"); at != s.npos) s.replace(at, 9, folder);
          return expand(s);
        };
        Plugin p;
        p.name = o.GetNamedString(L"name");
        p.source = o.GetNamedString(L"source", L"");
        auto app = fill(o.GetNamedString(L"app", L""));
        if (p.source == L"steam") app = steam(L"SteamExe");
        else if (p.source == L"nexus") app = p.app = Games::program();
        else if (!p.source.empty()) continue;
        bool path = app.find(L':') == 1;
        if (o.GetNamedBoolean(L"only_if_installed", true) && (path ? !std::filesystem::exists(app, ec) : app.empty() && o.HasKey(L"app"))) continue;
        if (!p.source.empty() && app.empty()) continue;
        p.symbol = glyph(std::wstring(o.GetNamedString(L"glyph", L"")));
        if (p.source == L"nexus" && p.symbol.empty()) p.symbol = Games::sign();
        if (p.symbol.empty() && !app.empty()) p.icon = Apps::image(wic.get(), path ? app : L"shell:AppsFolder\\" + app);
        if (o.HasKey(L"items")) for (auto v : o.GetNamedArray(L"items")) {
          auto i = v.GetObject();
          p.items.push_back({std::wstring(i.GetNamedString(L"title")), std::wstring(i.GetNamedString(L"note", L"")), fill(i.GetNamedString(L"open")),
            fill(i.GetNamedString(L"args", L"")), nullptr, nullptr, glyph(std::wstring(i.GetNamedString(L"glyph", L"")))});
        }
        found[key] = std::move(p);
      } catch (...) {} // A file with a mistake is left out; the others still load.
    }
    auto from = [&](wchar_t const* source) { return std::find_if(found.begin(), found.end(), [&](auto& f) { return f.second.source == source; }); };
    if (auto s = from(L"steam"), n = from(L"nexus"); s != found.end() && n != found.end()) {
      s->second.other = n->second.other = true;
      found.erase(own_steam ? n : s);
    }
    std::vector<Plugin> out;
    for (auto& [k, p] : found) if (out.size() < 8) out.push_back(std::move(p));
    return out;
  }
  static bool steam_playing() {
    DWORD id = 0, n = sizeof id;
    return !RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"RunningAppID", RRF_RT_REG_DWORD, nullptr, &id, &n) && id;
  }
  // Recently played games from Steam's own library files, plus its documented steam:// links.
  void steam(Plugin& p) {
    auto root = steam(L"SteamPath");
    auto find = [](std::string const& s, char const* key) {
      std::smatch m;
      return std::regex_search(s, m, std::regex("\"" + std::string(key) + "\"\\s+\"([^\"]*)\"")) ? m[1].str() : std::string();
    };
    struct Game { long long played; std::string id; std::wstring name; };
    std::vector<Game> games;
    auto libraries = slurp(root + L"\\steamapps\\libraryfolders.vdf");
    std::regex path("\"path\"\\s+\"([^\"]*)\"");
    std::error_code ec;
    for (std::sregex_iterator i(libraries.begin(), libraries.end(), path), end; i != end; ++i) {
      auto dir = std::regex_replace((*i)[1].str(), std::regex("\\\\\\\\"), "\\");
      for (auto& f : std::filesystem::directory_iterator(std::wstring(winrt::to_hstring(dir)) + L"\\steamapps", ec)) {
        auto name = f.path().filename().wstring();
        if (!name.starts_with(L"appmanifest_")) continue;
        auto text = slurp(f.path());
        Game g{std::atoll(find(text, "LastPlayed").c_str()), find(text, "appid"), std::wstring(winrt::to_hstring(find(text, "name")))};
        if (g.id.empty() || g.id == "228980" || g.id.find_first_not_of("0123456789") != std::string::npos || g.name.starts_with(L"Proton") || g.name.starts_with(L"Steam Linux")) continue;
        games.push_back(std::move(g));
      }
    }
    std::sort(games.begin(), games.end(), [](auto& a, auto& b) { return a.played > b.played; });
    auto now = std::time(nullptr);
    p.items.clear();
    p.busy = steam_playing();
    p.note = p.busy ? L"Playing now" : std::to_wstring(games.size()) + (games.size() == 1 ? L" game" : L" games");
    if (games.size() > 5) games.resize(5);
    for (auto& g : games) {
      PluginItem i{g.name, g.played ? ago(now - g.played) + (now - g.played < 60 ? L"" : L" ago") : L"Not played", L"steam://rungameid/" + std::wstring(winrt::to_hstring(g.id))};
      // Steam keeps the small game icon under a hash as its name.
      for (auto& f : std::filesystem::directory_iterator(root + L"\\appcache\\librarycache\\" + std::wstring(winrt::to_hstring(g.id)), ec))
        if (f.path().extension() == L".jpg" && f.path().stem().wstring().size() == 40) i.icon = Apps::picture(wic.get(), f.path());
      if (!i.icon) i.symbol = icon::Game;
      p.items.push_back(std::move(i));
    }
    struct Link { wchar_t const *title, *open, *glyph; };
    for (auto& l : {Link{L"Library", L"steam://open/games", L"\xE8F1"}, {L"Store", L"steam://store", L"\xE719"}, {L"Friends", L"steam://open/friends", L"\xE716"}, {L"Downloads", L"steam://open/downloads", icon::Down}})
      p.items.push_back({l.title, L"", l.open, L"", nullptr, nullptr, l.glyph});
    if (p.other) p.items.push_back({L"Games from Nexus", L"", L"", L"", nullptr, nullptr, icon::Game});
  }
};
}
