// Data behind the notification, calendar, downloads and plugin panels, and the Windows key.
#pragma once
#include "apps.hpp"
#include "system.hpp"
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <atomic>
#include <chrono>
#include <regex>
#include <sstream>
#include <thread>
namespace luma {
constexpr UINT WM_NOTES = WM_APP + 6, WM_DOWNLOADS = WM_APP + 7;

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

// The newest files in Downloads. Event driven: Windows says when the folder changes.
class DownloadFolder {
  HANDLE change = INVALID_HANDLE_VALUE, wait = nullptr;
  HWND owner;
 public:
  std::wstring path = known(FOLDERID_Downloads);
  explicit DownloadFolder(HWND w) : owner(w) {
    change = FindFirstChangeNotificationW(path.c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE);
    if (change != INVALID_HANDLE_VALUE) RegisterWaitForSingleObject(&wait, change, [](void* p, BOOLEAN) {
      auto s = static_cast<DownloadFolder*>(p);
      PostMessageW(s->owner, WM_DOWNLOADS, 0, 0);
      Sleep(300); // A running download changes the folder all the time.
      FindNextChangeNotification(s->change);
    }, this, INFINITE, WT_EXECUTELONGFUNCTION);
  }
  ~DownloadFolder() {
    if (wait) UnregisterWaitEx(wait, INVALID_HANDLE_VALUE);
    if (change != INVALID_HANDLE_VALUE) FindCloseChangeNotification(change);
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
  void read(Model& m) const {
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
    m.downloads.clear();
    bool before = m.downloading;
    m.downloading = false;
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
      m.downloading |= d.busy;
      m.downloads.push_back(std::move(d));
    }
    if (before && !m.downloading) m.downloaded = true;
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
  std::vector<Plugin> load(std::vector<std::wstring> const& folders) {
    using namespace winrt::Windows::Data::Json;
    std::map<std::wstring, Plugin> found; // By file name, so a person's own file replaces a supplied one.
    std::error_code ec;
    for (auto& folder : folders) for (auto& f : std::filesystem::directory_iterator(folder, ec)) {
      if (lower(f.path().extension()) != L".json") continue;
      auto key = lower(f.path().filename());
      found.erase(key);
      try {
        auto o = JsonObject::Parse(winrt::to_hstring(slurp(f.path())));
        Plugin p;
        p.name = o.GetNamedString(L"name");
        p.source = o.GetNamedString(L"source", L"");
        auto app = expand(std::wstring(o.GetNamedString(L"app", L"")));
        if (p.source == L"steam") app = steam(L"SteamExe");
        else if (!p.source.empty()) continue;
        bool path = app.find(L':') == 1;
        if (o.GetNamedBoolean(L"only_if_installed", true) && (path ? !std::filesystem::exists(app, ec) : app.empty() && o.HasKey(L"app"))) continue;
        if (p.source == L"steam" && app.empty()) continue;
        p.symbol = glyph(std::wstring(o.GetNamedString(L"glyph", L"")));
        if (p.symbol.empty() && !app.empty()) p.icon = Apps::image(wic.get(), path ? app : L"shell:AppsFolder\\" + app);
        if (o.HasKey(L"items")) for (auto v : o.GetNamedArray(L"items")) {
          auto i = v.GetObject();
          p.items.push_back({std::wstring(i.GetNamedString(L"title")), std::wstring(i.GetNamedString(L"note", L"")), expand(std::wstring(i.GetNamedString(L"open"))),
            expand(std::wstring(i.GetNamedString(L"args", L""))), nullptr, nullptr, glyph(std::wstring(i.GetNamedString(L"glyph", L"")))});
        }
        found[key] = std::move(p);
      } catch (...) {} // A file with a mistake is left out; the others still load.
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
  }
};

// The Windows key on its own opens Luma's Start; Win+S, Win+N and Win+A open Luma's search,
// notifications and panel. A documented low-level keyboard hook on its own thread: it compares key
// codes and keeps nothing. Windows does not pass it keys typed into programs run as administrator,
// so there the key still opens Windows' own Start; Shell::on_window answers that with Luma's.
class WinKey {
  static constexpr ULONG_PTR Ours = 0x4C756D61;
  static inline bool down = false, used = false;
  static inline HHOOK hook = nullptr;
  std::thread thread;
  DWORD id = 0;
  static bool send(std::initializer_list<std::pair<WORD, DWORD>> keys) {
    std::vector<INPUT> in;
    for (auto [vk, flags] : keys) { INPUT i{INPUT_KEYBOARD}; i.ki.wVk = vk; i.ki.dwFlags = flags; i.ki.dwExtraInfo = Ours; in.push_back(i); }
    return SendInput(UINT(in.size()), in.data(), sizeof(INPUT)) == in.size();
  }
  static LRESULT CALLBACK proc(int code, WPARAM wp, LPARAM lp) {
    auto& k = *reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
    if (code != HC_ACTION || k.dwExtraInfo == Ours) return CallNextHookEx(hook, code, wp, lp);
    bool up = k.flags & LLKHF_UP;
    static DWORD held = 0;
    // The release can be missed, for example when Win+L locks the screen.
    if (!up && down && k.vkCode != VK_LWIN && k.vkCode != VK_RWIN && GetAsyncKeyState(VK_LWIN) >= 0 && GetAsyncKeyState(VK_RWIN) >= 0) down = false;
    if (k.vkCode == VK_LWIN || k.vkCode == VK_RWIN) {
      if (!up) { if (!down) used = false; down = true; }
      else {
        // An unused key pressed before the release keeps Windows' own Start closed. It is also a
        // registered shortcut, which gives Luma the right to come to the front.
        bool alone = std::exchange(down, false) && !used;
        if (alone && send({{Start, 0}, {Start, KEYEVENTF_KEYUP}, {WORD(k.vkCode), KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY}})) return 1;
      }
    } else if (up && held == k.vkCode) { held = 0; return 1; }
    else if (!up && down) {
      used = true;
      auto mod = [](int v) { return GetAsyncKeyState(v) < 0; };
      WORD to = k.vkCode == 'S' || k.vkCode == 'Q' ? Find : k.vkCode == 'N' ? Bell : k.vkCode == 'A' ? Panel : 0;
      if (to && !mod(VK_SHIFT) && !mod(VK_CONTROL) && !mod(VK_MENU)) {
        if (held == k.vkCode) return 1; // Key repeat.
        if (send({{to, 0}, {to, KEYEVENTF_KEYUP}})) { held = k.vkCode; return 1; }
      }
    }
    return CallNextHookEx(hook, code, wp, lp);
  }
 public:
  // Key codes no keyboard has, registered together with the Windows key.
  static constexpr WORD Start = 0x97, Find = 0x98, Bell = 0x99, Panel = 0x9A;
  explicit WinKey(HWND hub) {
    for (int k : {Start, Find, Bell, Panel}) if (!RegisterHotKey(hub, k, MOD_WIN | MOD_NOREPEAT, k)) return;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread = std::thread([this, ready] {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); // Every key press waits for this.
      id = GetCurrentThreadId();
      MSG m;
      PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);
      hook = SetWindowsHookExW(WH_KEYBOARD_LL, proc, GetModuleHandleW(nullptr), 0);
      SetEvent(ready);
      // Windows silently drops a hook that once answered too late, for example under full load. So it is renewed.
      SetTimer(nullptr, 0, 10000, nullptr);
      while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_TIMER && !down) if (auto next = SetWindowsHookExW(WH_KEYBOARD_LL, proc, GetModuleHandleW(nullptr), 0)) UnhookWindowsHookEx(std::exchange(hook, next));
        DispatchMessageW(&m);
      }
      if (hook) UnhookWindowsHookEx(hook);
    });
    WaitForSingleObject(ready, 3000);
    CloseHandle(ready);
  }
  bool on() const { return hook != nullptr; }
  // Closes Windows' Start and presses Luma's shortcut, which also gives Luma the right to come to the front.
  static void open_start() { send({{WORD(VK_ESCAPE), 0}, {WORD(VK_ESCAPE), KEYEVENTF_KEYUP}, {WORD(VK_LWIN), KEYEVENTF_EXTENDEDKEY}, {Start, 0}, {Start, KEYEVENTF_KEYUP}, {WORD(VK_LWIN), KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY}}); }
  ~WinKey() { if (thread.joinable()) { PostThreadMessageW(id, WM_QUIT, 0, 0); thread.join(); } }
};
}
