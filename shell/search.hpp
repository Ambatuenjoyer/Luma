// What the search window finds: installed apps, Windows settings pages and indexed files.
// Files come from the Windows Search index, read locally through its documented OLE DB provider.
#pragma once
#include "apps.hpp"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>
#pragma warning(push, 0)
#import "C:\Program Files\Common Files\System\ado\msado15.dll" no_namespace rename("EOF", "AdoEOF") rename("BOF", "AdoBOF")
#pragma warning(pop)
namespace luma {
constexpr UINT WM_FOUND = WM_APP + 30;
constexpr wchar_t DisplayProfiles[] = L"luma:displays";
constexpr wchar_t PairedDevices[] = L"luma:devices", ServerSettings[] = L"luma:server", RuleSettings[] = L"luma:rules";
constexpr wchar_t LumaSettings[] = L"luma:settings";
constexpr wchar_t ShowActivity[] = L"luma:activity";
constexpr wchar_t AskLuma[] = L"luma:ask"; // Not an address either.
constexpr wchar_t UpdateLuma[] = L"luma:update"; // Not an address: Search::open knows it.
class Finder {
  struct Item { std::wstring name, key, target; };
  struct Files { int id; std::vector<Found> found; };
  std::vector<Item> apps;
  std::shared_ptr<std::atomic<int>> latest = std::make_shared<std::atomic<int>>(0);
  com_ptr<IWICImagingFactory> wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  std::map<std::wstring, com_ptr<IWICBitmap>> icons;
  // Read ahead by a thread of low priority, so opening Start never waits for the disk or the shell.
  struct Ahead { std::mutex lock; bool ready = false; std::vector<Item> apps; std::vector<Found> recent; std::map<std::wstring, com_ptr<IWICBitmap>> icons; } ahead;
  std::atomic<bool> busy = false, quit = false;
  std::thread reader;

  static constexpr struct { wchar_t const *name, *words, *uri; } Pages[] = {
    {L"Luma settings", L"options preferences lighting lights govee ambient dreamview keyboard gif oled weather", LumaSettings},
    {L"Display", L"screen resolution scale hdr monitor", L"ms-settings:display"}, {L"Sound", L"audio volume microphone speaker", L"ms-settings:sound"},
    {L"Bluetooth and devices", L"bluetooth mouse keyboard printer", L"ms-settings:bluetooth"}, {L"Network and internet", L"wifi ethernet vpn", L"ms-settings:network-status"},
    {L"Personalization", L"theme colors background", L"ms-settings:personalization"}, {L"Wallpaper", L"background picture", L"ms-settings:personalization-background"},
    {L"Installed apps", L"uninstall programs remove", L"ms-settings:appsfeatures"}, {L"Default apps", L"browser file types", L"ms-settings:defaultapps"},
    {L"Startup apps", L"autostart boot", L"ms-settings:startupapps"}, {L"Notifications", L"focus do not disturb", L"ms-settings:notifications"},
    {L"Power and battery", L"sleep energy", L"ms-settings:powersleep"}, {L"Storage", L"disk space cleanup", L"ms-settings:storagesense"},
    {L"Date and time", L"clock time zone", L"ms-settings:dateandtime"}, {L"Language and region", L"keyboard layout", L"ms-settings:regionlanguage"},
    {L"Accounts", L"user sign in", L"ms-settings:yourinfo"}, {L"Windows Update", L"updates", L"ms-settings:windowsupdate"},
    {L"Privacy", L"camera location permissions", L"ms-settings:privacy"}, {L"Accessibility", L"contrast magnifier narrator", L"ms-settings:easeofaccess"},
    {L"Gaming", L"game mode bar", L"ms-settings:gaming-gamemode"}, {L"About this PC", L"system version specs", L"ms-settings:about"},
    {L"Display profiles", L"luma displays monarch monitor profiles tv gaming audio output", DisplayProfiles},
    {L"Tablet and phone", L"luma devices pair pairing code remote network stream deck approved apps", PairedDevices},
    {L"Games and rules", L"luma automation routines game profiles when time trigger", RuleSettings},
    {L"Analytics server", L"luma docker unraid backup history connect", ServerSettings},
    {L"Activity", L"luma usage statistics screen time fps frame rate games performance cpu gpu memory analytics", ShowActivity},
    {L"Update Luma", L"luma updates version", UpdateLuma}};

  // 0 = no match. A name that starts with the text beats a later word, which beats the middle of a word.
  static int score(std::wstring const& key, std::wstring const& q) {
    auto i = key.find(q);
    if (i == std::wstring::npos) return 0;
    if (!i) return key.size() == q.size() ? 4 : 3;
    for (; i != std::wstring::npos; i = key.find(q, i + 1)) if (!iswalnum(key[i - 1])) return 2;
    return 1;
  }
 public:
  // "Luma 1.1.3", from the file the installer leaves beside the program's folder. A copy built here has none.
  static std::wstring version() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::ifstream file(std::filesystem::path(path).parent_path().parent_path() / L"version.json");
    std::string text{std::istreambuf_iterator<char>(file), {}};
    auto at = text.find("\"version\"");
    if (at == std::string::npos || (at = text.find('"', text.find(':', at))) == std::string::npos) return L"Luma";
    auto end = text.find('"', ++at);
    return end == std::string::npos ? L"Luma" : L"Luma " + std::wstring(text.begin() + at, text.begin() + end);
  }
  // Reads the same list the Start menu shows. Takes a few milliseconds per hundred apps.
  static std::vector<Item> read() {
    std::vector<Item> apps;
    com_ptr<IShellItem> folder;
    com_ptr<IEnumShellItems> all;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(folder.put())))) return apps;
    if (FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(all.put())))) return apps;
    for (com_ptr<IShellItem> i; all->Next(1, i.put(), nullptr) == S_OK; i = nullptr) {
      PWSTR name = nullptr, id = nullptr;
      i->GetDisplayName(SIGDN_NORMALDISPLAY, &name);
      i->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id);
      if (name && id) apps.push_back({name, lower(name), std::wstring(L"shell:AppsFolder\\") + id});
      CoTaskMemFree(name); CoTaskMemFree(id);
    }
    return apps;
  }
  std::vector<Found> latest_files;
  ~Finder() { quit = true; if (reader.joinable()) reader.join(); }
  void refresh() {
    if (busy.exchange(true)) return;
    if (reader.joinable()) reader.join();
    std::set<std::wstring> have;
    for (auto& [k, v] : icons) have.insert(k);
    reader = std::thread([this, have = std::move(have)] {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
      if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        auto all = read();
        auto files = recent();
        { std::lock_guard g(ahead.lock); ahead.apps = all; ahead.recent = std::move(files); ahead.ready = true; }
        if (auto maker = winrt::try_create_instance<IWICImagingFactory>(CLSID_WICImagingFactory)) for (auto& a : all) {
          if (quit) break;
          if (have.count(a.target) || Apps::symbol(a.target + L" " + a.name, a.name)) continue;
          auto made = Apps::image(maker.get(), a.target);
          std::lock_guard g(ahead.lock);
          ahead.icons[a.target] = std::move(made);
        }
        CoUninitialize();
      }
      busy = false;
    });
  }
  // Takes over what was read ahead. True when there is a new list.
  bool take() {
    std::lock_guard g(ahead.lock);
    icons.merge(ahead.icons);
    if (!std::exchange(ahead.ready, false)) return false;
    apps = std::move(ahead.apps); latest_files = std::move(ahead.recent);
    return true;
  }
  void load() {
    take();
    if (apps.empty()) { apps = read(); latest_files = recent(); }
  }
  bool ready() const { return !apps.empty(); }
  // Icons are slow the first time, so they are fetched one by one for what is on screen.
  bool dress(Found& f) {
    if (f.icon || f.glyph) return false;
    f.glyph = Apps::symbol(f.target + L" " + f.name, f.name);
    if (f.glyph) return true;
    auto i = icons.find(f.target);
    if (i == icons.end()) { { std::lock_guard g(ahead.lock); icons.merge(ahead.icons); } i = icons.find(f.target); }
    if (i == icons.end()) i = icons.emplace(f.target, Apps::image(wic.get(), f.target)).first;
    f.icon = i->second;
    return true;
  }
  // Only what is there already, without waiting.
  void dress_ready(Found& f) { if (icons.count(f.target) || Apps::symbol(f.target + L" " + f.name, f.name)) dress(f); }
  std::vector<Found> every() const {
    std::vector<Found> out;
    for (auto& a : apps) out.push_back({a.name, L"App", a.target});
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN; });
    return out;
  }
  // Until something is pinned: Windows' everyday apps, as far as they are installed.
  std::vector<Found> usual() const {
    std::vector<Found> out;
    for (auto part : {L"microsoft.windows.explorer", L"immersivecontrolpanel", L"windowsterminal", L"msedge", L"chrome", L"firefox", L"windowsnotepad", L"windowscalculator", L"windows.photos", L"microsoft.paint", L"steam", L"discord", L"spotify", L"windowsstore", L"windowscamera", L"windowsalarms"})
{
        Item const* best = nullptr; // "Steam", not "Steam Support".
        for (auto& a : apps) if ((lower(a.target).find(part) != std::wstring::npos || a.key == part) && (!best || a.name.size() < best->name.size())) best = &a;
        if (best) out.push_back({best->name, L"App", best->target});
      }
    return out;
  }
  // The files Windows itself lists as recently opened. Empty if that is turned off in Settings.
  static std::vector<Found> recent() {
    namespace fs = std::filesystem;
    std::vector<std::pair<fs::file_time_type, fs::path>> all;
    std::error_code ec;
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Recent, 0, nullptr, &p))) return {};
    fs::path dir = p;
    CoTaskMemFree(p);
    for (auto& f : fs::directory_iterator(dir, ec)) if (lower(f.path().extension()) == L".lnk" && f.path().stem().has_extension()) all.push_back({f.last_write_time(ec), f.path()});
    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first > b.first; });
    if (all.size() > 30) all.resize(30);
    std::vector<Found> out;
    auto now = fs::file_time_type::clock::now();
    for (auto& [at, f] : all) {
      auto d = std::chrono::duration_cast<std::chrono::hours>(now - at).count();
      out.push_back({f.stem(), d < 24 ? L"Today" : d < 48 ? L"Yesterday" : std::to_wstring(d / 24) + L" days ago", f, icon::File});
    }
    return out;
  }
  std::vector<Found> quick(std::wstring const& text) {
    auto q = lower(text);
    std::vector<std::pair<int, Found>> hits;
    for (auto& a : apps) if (int s = score(a.key, q)) hits.push_back({s, {a.name, L"App", a.target}});
    std::stable_sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.first != b.first ? a.first > b.first : a.second.name.size() < b.second.name.size(); });
    if (hits.size() > 5) hits.resize(5);
    std::vector<Found> out;
    for (auto& [s, f] : hits) { dress(f); out.push_back(f); }
    int pages = 0;
    if (q.size() > 1) for (auto& p : Pages) if (pages < 3 && (score(lower(p.name), q) > 1 || score(p.words, q) > 1)) { bool own = p.uri == UpdateLuma || p.uri == ShowActivity || p.uri == LumaSettings || p.uri == DisplayProfiles || p.uri == PairedDevices || p.uri == ServerSettings || p.uri == RuleSettings; out.push_back({p.name, p.uri == UpdateLuma ? version() : own ? L"Luma" : L"Settings", p.uri, p.uri == UpdateLuma ? icon::Down : icon::Gear}); pages++; }
    // A request in words comes first, two words may just as well be a name.
    int words = 0;
    for (size_t i = 0; i < text.size(); i++) if (!iswspace(text[i]) && (!i || iswspace(text[i - 1]))) words++;
    if (words > 1) out.insert(words > 2 ? out.begin() : out.end(), {L"Ask Luma AI", L"Writes a command for it", AskLuma, icon::Sparkles});
    return out;
  }
  // Replies with WM_FOUND: wParam is the request number, lParam an owned vector.
  int files(HWND w, std::wstring const& text) {
    int id = ++*latest;
    std::wstring q;
    for (wchar_t c : text) q += iswalnum(c) || c == L'-' || c == L'_' || c == L'.' ? c : L' '; // Nothing that means something in the query language.
    if (q.find_first_not_of(L' ') == std::wstring::npos || text.size() < 2) return id;
    std::thread([w, q, id, latest = latest] {
      if (*latest != id) return;
      if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
      auto out = std::make_unique<std::vector<Found>>();
      try {
        _ConnectionPtr db(__uuidof(Connection));
        db->CommandTimeout = 5;
        db->Open(L"Provider=Search.CollatorDSO;Extended Properties=\"Application=Windows\"", L"", L"", adConnectUnspecified);
        auto sql = L"SELECT TOP 40 System.ItemNameDisplay, System.ItemPathDisplay FROM SystemIndex WHERE SCOPE='file:' AND CONTAINS(System.ItemNameDisplay, '\"" + q +
          L"*\"') AND System.FileExtension <> '.lnk' ORDER BY System.DateModified DESC";
        auto rs = db->Execute(sql.c_str(), nullptr, adCmdText);
        for (; !rs->AdoEOF && out->size() < 6; rs->MoveNext()) {
          _bstr_t name(rs->Fields->Item[0L]->Value), path(rs->Fields->Item[1L]->Value);
          if (!name.length() || !path.length()) continue; // Some indexed items have no path.
          std::wstring p(static_cast<wchar_t const*>(path));
          if (lower(p).find(L"\\appdata\\") != std::wstring::npos) continue; // Programs' own files, not the user's.
          auto cut = p.find_last_of(L'\\');
          out->push_back({std::wstring(static_cast<wchar_t const*>(name)), cut == std::wstring::npos ? L"File" : p.substr(0, cut), p, icon::File, nullptr, true});
        }
        db->Close();
      } catch (_com_error const&) {} // Search is off or still indexing: apps and settings still work.
      CoUninitialize();
      if (*latest == id && PostMessageW(w, WM_FOUND, WPARAM(id), LPARAM(out.get()))) out.release();
    }).detach();
    return id;
  }
  void cancel() { ++*latest; }
};
}
