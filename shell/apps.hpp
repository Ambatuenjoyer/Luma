// Data and actions behind the dock: pinned shortcuts plus running windows.
#pragma once
#include "view.hpp"
#include "app_icons.hpp"
#include <appmodel.h>
#include <dwmapi.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <filesystem>
namespace luma {
inline std::wstring lower(std::wstring s) { CharLowerBuffW(s.data(), DWORD(s.size())); return s; }

class Apps {
  com_ptr<IWICImagingFactory> wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  static constexpr wchar_t ExplorerId[] = L"microsoft.windows.explorer";

  static std::wstring app_id(IPropertyStore* store) {
    PROPVARIANT v{};
    std::wstring s;
    if (store && SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &v)) && v.vt == VT_LPWSTR && v.pwszVal) s = lower(v.pwszVal);
    PropVariantClear(&v);
    return s;
  }
  // Drop the pixels a second time only if the shell item changed: icons are cached per app.
  void describe(App& a, std::wstring const& parse) {
    com_ptr<IShellItemImageFactory> item;
    if (FAILED(SHCreateItemFromParsingName(parse.c_str(), nullptr, IID_PPV_ARGS(item.put())))) return;
    if (!simple_icons().fonts) a.icon = image(wic.get(), item.get()); // Slow, and not needed when every app has a line icon.
    if (a.name.empty()) {
      PWSTR n = nullptr;
      if (SUCCEEDED(item.as<IShellItem>()->GetDisplayName(SIGDN_NORMALDISPLAY, &n))) a.name = n;
      CoTaskMemFree(n);
    }
    a.launch = parse;
    a.glyph = sign(a);
  }
  static void identify(HWND w, std::wstring& id, std::wstring& path) {
    com_ptr<IPropertyStore> store;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(w, IID_PPV_ARGS(store.put())))) id = app_id(store.get());
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return;
    wchar_t s[1024];
    DWORD n = 1024;
    if (QueryFullProcessImageNameW(p, 0, s, &n)) path = lower(s);
    UINT32 m = 1024;
    if (id.empty() && !GetApplicationUserModelId(p, &m, s)) id = lower(s);
    CloseHandle(p);
    if (id.empty() && path.ends_with(L"\\explorer.exe")) id = ExplorerId;
  }

  static com_ptr<IWICBitmap> image(IWICImagingFactory* wic, IShellItemImageFactory* item) {
    HBITMAP bmp = nullptr;
    com_ptr<IWICBitmap> out;
    if (FAILED(item->GetImage({64, 64}, SIIGBF_ICONONLY, &bmp))) return out;
    if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(bmp, nullptr, WICBitmapUsePremultipliedAlpha, out.put()))) mono(out.get());
    DeleteObject(bmp);
    return out;
  }
  // Turns any app icon into one flat light shape, like the line icons beside it: the colour along the
  // icon's edge is taken as its background and dropped, what stands out from it stays.
  static void mono(IWICBitmap* b) {
    UINT w = 0, h = 0, n = 0, stride = 0;
    BYTE* p = nullptr;
    b->GetSize(&w, &h);
    WICRect all{0, 0, INT(w), INT(h)};
    com_ptr<IWICBitmapLock> lock;
    if (FAILED(b->Lock(&all, WICBitmapLockRead | WICBitmapLockWrite, lock.put()))) return;
    lock->GetStride(&stride);
    lock->GetDataPointer(&n, &p);
    if (stride < w * 4) return;
    auto at = [&](UINT x, UINT y) { return p + y * stride + x * 4; };
    auto part = [](BYTE* q, int c) { return (std::min)(1.f, q[c] / float(q[3])); }; // Undoes the premultiplied alpha.
    struct Tone { float sum[3]{}; int n = 0; };
    std::map<int, Tone> edge;
    UINT l = w, r = 0, t = h, d = 0, solid = 0;
    for (UINT y = 0; y < h; y++) {
      int from = -1, to = -1;
      for (UINT x = 0; x < w; x++) if (at(x, y)[3] > 200) { if (from < 0) from = int(x); to = int(x); solid++; }
      if (from < 0) continue;
      l = (std::min)(l, UINT(from)); r = (std::max)(r, UINT(to)); t = (std::min)(t, y); d = y;
      for (int x : {from + 3, to - 3}) if (x >= from && x <= to) {
        auto q = at(UINT(x), y);
        if (q[3] < 200) continue;
        auto& e = edge[int(part(q, 0) * 5) * 36 + int(part(q, 1) * 5) * 6 + int(part(q, 2) * 5)];
        for (int c = 0; c < 3; c++) e.sum[c] += part(q, c);
        e.n++;
      }
    }
    if (!solid || edge.empty()) return;
    auto& ground = std::max_element(edge.begin(), edge.end(), [](auto& a, auto& b) { return a.second.n < b.second.n; })->second;
    bool tile = solid > .6f * (r - l + 1) * (d - t + 1); // A filled square or circle with a sign on it.
    std::vector<float> keep(w * h);
    float kept = 0;
    for (UINT y = 0; y < h; y++) for (UINT x = 0; x < w; x++) {
      auto q = at(x, y);
      if (q[3] < 8) continue;
      float gap = 0;
      for (int c = 0; c < 3; c++) gap = (std::max)(gap, std::abs(part(q, c) - ground.sum[c] / ground.n));
      float k = std::clamp((gap - .2f) / .16f, 0.f, 1.f);
      keep[y * w + x] = k;
      if (q[3] > 200) kept += k;
    }
    kept /= solid;
    bool sign = tile && kept > .13f && kept < .72f;
    for (UINT y = 0; y < h; y++) for (UINT x = 0; x < w; x++) {
      auto q = at(x, y);
      float k = keep[y * w + x], a = q[3] / 255.f * (sign ? q[3] > 200 ? k : 0 : kept > .1f && kept < .9f ? .45f + .55f * k : 1); // Else the outline, in two tones.
      q[0] = BYTE(0xE3 * a); q[1] = BYTE(0xDE * a); q[2] = BYTE(0xDC * a); q[3] = BYTE(255 * a);
    }
  }
 public:
  static bool on_taskbar(HWND w) {
    LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (!IsWindowVisible(w) || (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) || !GetWindowTextLengthW(w)) return false;
    if (GetWindow(w, GW_OWNER) && !(ex & WS_EX_APPWINDOW)) return false;
    DWORD cloaked = 0; // Also hides windows that live on another virtual desktop.
    DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    return !cloaked;
  }
  static bool same(App const& a, std::wstring const& id, std::wstring const& path) {
    if (!a.id.empty() && !id.empty()) return a.id == id; // Web apps share their browser's exe but not its ID.
    return !a.path.empty() && a.path == path;
  }
  static com_ptr<IWICBitmap> image(IWICImagingFactory* wic, std::wstring const& parse) {
    com_ptr<IShellItemImageFactory> item;
    if (FAILED(SHCreateItemFromParsingName(parse.c_str(), nullptr, IID_PPV_ARGS(item.put())))) return nullptr;
    return image(wic, item.get());
  }
  // An ordinary picture file in its own colours.
  static com_ptr<IWICBitmap> picture(IWICImagingFactory* wic, std::wstring const& path) {
    com_ptr<IWICBitmapDecoder> d;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, d.put()))) return nullptr;
    return picture(wic, d.get());
  }
  static com_ptr<IWICBitmap> picture(IWICImagingFactory* wic, IWICBitmapDecoder* d) {
    com_ptr<IWICBitmapFrameDecode> f;
    com_ptr<IWICFormatConverter> c;
    com_ptr<IWICBitmap> out;
    if (FAILED(d->GetFrame(0, f.put())) ||
        FAILED(wic->CreateFormatConverter(c.put())) || FAILED(c->Initialize(f.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return nullptr;
    wic->CreateBitmapFromSource(c.get(), WICBitmapCacheOnLoad, out.put());
    return out;
  }
  // Windows' own apps have a matching icon in Segoe Fluent Icons.
  static wchar_t const* symbol(std::wstring const& about) {
    constexpr struct { wchar_t const *part, *glyph; } known[] = {
      {L"microsoft.windows.explorer", L"\xE8B7"}, {L"windowsterminal", L"\xE756"}, {L"powershell", L"\xE756"}, {L"\\cmd.exe", L"\xE756"}, {L"immersivecontrolpanel", L"\xE713"},
      {L"windowsnotepad", L"\xE70B"}, {L"\\notepad.exe", L"\xE70B"}, {L"windowscalculator", L"\xE8EF"}, {L"windows.photos", L"\xE91B"}, {L"windowsstore", L"\xE719"},
      {L"taskmgr", L"\xE9D9"}, {L"microsoft.paint", L"\xE790"}, {L"outlook", L"\xE715"}, {L"windowscamera", L"\xE722"}, {L"windowsalarms", L"\xE823"}};
    auto s = lower(about);
    if (simple_icons().fonts) {
      // Of a path only the file name counts: a folder called ChatGPT says nothing about the file in it.
      bool game = s.find(L"steamapps\\") != std::wstring::npos && s.find(L".exe") != std::wstring::npos;
      if (auto cut = s.rfind(L'\\'); cut != std::wstring::npos) s = (game ? L"steamapps " : L"") + s.substr(cut);
      for (auto& k : AppIcons) if (s.find(k.part) != std::wstring::npos) return k.glyph;
      return nullptr;
    }
    for (auto& k : known) if (s.find(k.part) != std::wstring::npos) return k.glyph;
    return nullptr;
  }
  static wchar_t const* sign(App const& a) {
    if (auto g = symbol(a.path + L" " + a.id)) return g;
    if (!simple_icons().fonts) return nullptr; // The app's own icon, in one colour.
    auto n = lower(a.name);
    return !n.empty() && n[0] >= L'a' && n[0] <= L'z' ? LetterIcons[n[0] - L'a'] : AnyApp;
  }
  // The first time, Luma starts with the pins of the Windows taskbar. Classic ones only: Windows keeps Store app pins in an undocumented registry blob.
  void windows_pins(std::vector<App>& apps) {
    PWSTR base = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) return;
    std::filesystem::path dir = std::wstring(base) + L"\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar";
    CoTaskMemFree(base);
    std::error_code ec;
    for (auto& f : std::filesystem::directory_iterator(dir, ec)) {
      if (lower(f.path().extension()) != L".lnk") continue;
      App a;
      a.pinned = true;
      a.name = f.path().stem();
      auto link = winrt::try_create_instance<IShellLinkW>(CLSID_ShellLink);
      if (!link || FAILED(link.as<IPersistFile>()->Load(f.path().c_str(), STGM_READ))) continue;
      wchar_t target[MAX_PATH]{};
      link->GetPath(target, MAX_PATH, nullptr, 0);
      a.path = lower(target);
      a.id = app_id(link.as<IPropertyStore>().get());
      if (a.id.empty() && (a.path.empty() ? lower(a.name).find(L"explorer") != std::wstring::npos : a.path.ends_with(L"\\explorer.exe"))) a.id = ExplorerId;
      describe(a, f.path());
      apps.push_back(std::move(a));
    }
  }
  // Luma's own pins, one line each: name, program, app ID, what to start.
  void pinned(std::vector<App>& apps, std::string const& saved = "") {
    if (saved.empty()) return windows_pins(apps);
    std::wstring all(winrt::to_hstring(saved));
    for (size_t from = 0, to; (to = all.find(L'\n', from)) != std::wstring::npos; from = to + 1) {
      std::vector<std::wstring> f(1);
      for (size_t i = from; i < to; i++) if (all[i] == L'\t') f.emplace_back(); else f.back() += all[i];
      if (f.size() != 4 || f[3].empty()) continue;
      App a;
      a.pinned = true; a.name = f[0]; a.path = f[1]; a.id = f[2]; a.launch = f[3];
      a.glyph = sign(a);
      if (!a.glyph) a.icon = image(wic.get(), a.launch);
      apps.push_back(std::move(a));
    }
  }
  static std::string pins(std::vector<App> const& apps) {
    std::wstring out = L"\n"; // Never empty, so an empty taskbar stays empty.
    for (auto& a : apps) if (a.pinned && !a.launch.empty()) out += a.name + L"\t" + a.path + L"\t" + a.id + L"\t" + a.launch + L"\n";
    return winrt::to_string(out);
  }
  // An app from Start as a pin. Classic programs are known by their file, others by their ID.
  App from_start(std::wstring const& name, std::wstring const& target) {
    App a;
    a.pinned = true; a.name = name; a.launch = target;
    a.id = lower(target.substr(target.find(L'\\') + 1));
    com_ptr<IShellItem2> item;
    PWSTR file = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(item.put()))) && SUCCEEDED(item->GetString(PKEY_Link_TargetParsingPath, &file)) && file) a.path = lower(file);
    CoTaskMemFree(file);
    if (!a.path.empty() && (a.id.find(L'\\') != std::wstring::npos || a.id.starts_with(L"microsoft.autogenerated"))) a.id.clear();
    a.glyph = sign(a);
    if (!a.glyph) a.icon = image(wic.get(), target);
    return a;
  }
  void refresh(std::vector<App>& apps) {
    for (auto& a : apps) { a.windows.clear(); a.active = false; }
    std::vector<HWND> all;
    EnumWindows([](HWND w, LPARAM p) -> BOOL { if (on_taskbar(w)) reinterpret_cast<std::vector<HWND>*>(p)->push_back(w); return TRUE; }, LPARAM(&all));
    HWND front = GetForegroundWindow();
    for (HWND w : all) {
      std::wstring id, path;
      identify(w, id, path);
      auto i = std::find_if(apps.begin(), apps.end(), [&](App& a) { return same(a, id, path); });
      if (i == apps.end()) {
        App a;
        a.id = id; a.path = path;
        if (!id.empty()) describe(a, L"shell:AppsFolder\\" + id);
        if (a.launch.empty() && !path.empty()) { a.name.clear(); describe(a, path); }
        if (a.name.empty()) a.name = std::filesystem::path(path).stem();
        a.glyph = sign(a);
        apps.push_back(std::move(a));
        i = apps.end() - 1;
      }
      i->windows.push_back(w);
      i->active |= w == front;
    }
    std::erase_if(apps, [](App& a) { return !a.pinned && a.windows.empty(); });
  }
  static void launch(App const& a) {
    if (!a.launch.empty()) ShellExecuteW(nullptr, L"open", a.launch.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }
  static void show(HWND w) {
    if (IsIconic(w)) ShowWindowAsync(w, SW_RESTORE);
    SetForegroundWindow(w);
  }
  // Same rules as the Windows taskbar: start, focus, minimize, or step through windows.
  static void click(App const& a) {
    if (a.windows.empty()) return launch(a);
    HWND front = GetForegroundWindow();
    auto i = std::find(a.windows.begin(), a.windows.end(), front);
    if (i == a.windows.end()) return show(a.windows.front()); // EnumWindows is in Z order: the most recent one.
    if (a.windows.size() == 1) { ShowWindowAsync(front, SW_MINIMIZE); return; }
    show(a.windows.back());
  }
  // Entry numbers above 9 are windows. `track` shows the menu in Luma's look.
  enum Pick { Launch = 1, Close, Pin, Left, Right, First = 100 };
  template <class F> static int menu(App const& a, bool first, bool last, F&& track) {
    HMENU m = CreatePopupMenu();
    UINT n = 0;
    for (HWND w : a.windows) {
      wchar_t s[80]{};
      InternalGetWindowText(w, s, 80);
      std::wstring t;
      for (wchar_t c : std::wstring(s)) { t += c; if (c == L'&') t += c; }
      AppendMenuW(m, MF_STRING, First + n++, t.c_str());
    }
    if (n) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, Launch, n ? L"New window" : L"Open");
    AppendMenuW(m, MF_STRING, Pin, a.pinned ? L"Remove from taskbar" : L"Keep in taskbar");
    AppendMenuW(m, MF_STRING | (first ? MF_GRAYED : 0), Left, L"Move left");
    AppendMenuW(m, MF_STRING | (last ? MF_GRAYED : 0), Right, L"Move right");
    if (n) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); AppendMenuW(m, MF_STRING, Close, n == 1 ? L"Close window" : L"Close all windows"); }
    App copy = a; // The live list can change while the menu is open.
    int pick = track(m);
    DestroyMenu(m);
    if (pick == Launch) launch(copy);
    if (pick == Close) for (HWND w : copy.windows) PostMessageW(w, WM_SYSCOMMAND, SC_CLOSE, 0);
    if (pick >= First && size_t(pick - First) < copy.windows.size()) show(copy.windows[pick - First]);
    return pick;
  }
};

// Hides Explorer's taskbar while Luma runs. Explorer itself keeps running, so
// Start, notifications, shortcuts and the tray host still work.
// The original state is saved first and stays saved across sign-outs, so the taskbar does not come back in between.
// A second process (--guard) starts Luma again if it crashes or stops responding, and brings the taskbar back only
// when that does not help. A normal exit brings it back too; --restore-taskbar does it by hand.
class NativeTaskbar {
  static constexpr wchar_t Key[] = L"Software\\Luma", Value[] = L"TaskbarState";
  static inline HWINEVENTHOOK hook = nullptr;
  static bool is_taskbar(HWND w) {
    wchar_t c[64]{};
    GetClassNameW(w, c, 64);
    return !wcscmp(c, L"Shell_TrayWnd") || !wcscmp(c, L"Shell_SecondaryTrayWnd");
  }
  static bool ours(HWND w) { DWORD pid = 0; GetWindowThreadProcessId(w, &pid); return pid == GetCurrentProcessId(); } // See tray.hpp.
  static void each(int show) {
    for (auto c : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
      for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, c, nullptr)) != nullptr;) if (!ours(w)) ShowWindow(w, show);
  }
  static bool saved(DWORD& state) {
    DWORD n = sizeof state;
    return !RegGetValueW(HKEY_CURRENT_USER, Key, Value, RRF_RT_REG_DWORD, nullptr, &state, &n);
  }
  static void set(DWORD state) {
    APPBARDATA a{sizeof a};
    a.hWnd = native();
    a.lParam = LPARAM(state);
    SHAppBarMessage(ABM_SETSTATE, &a);
  }
 public:
  static HWND native() { // Explorer's taskbar. Not there yet when Luma is up before Explorer at sign-in.
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"Shell_TrayWnd", nullptr)) != nullptr;) if (!ours(w)) return w;
    return nullptr;
  }
  static void hide() {
    HWND tray = native();
    if (!tray) return;
    DWORD state;
    if (!saved(state)) {
      APPBARDATA a{sizeof a};
      state = DWORD(SHAppBarMessage(ABM_GETSTATE, &a));
      if (RegSetKeyValueW(HKEY_CURRENT_USER, Key, Value, REG_DWORD, &state, sizeof state)) return; // No record, no change.
    }
    each(SW_HIDE); // First, so that it shows as briefly as possible at sign-in.
    set(state | ABS_AUTOHIDE); // Auto-hide releases the taskbar's screen space.
    each(SW_HIDE);
    if (hook) UnhookWinEvent(hook);
    DWORD pid = 0;
    GetWindowThreadProcessId(tray, &pid);
    hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, [](HWINEVENTHOOK, DWORD, HWND w, LONG object, LONG, DWORD, DWORD) {
      if (object == OBJID_WINDOW && is_taskbar(w)) ShowWindow(w, SW_HIDE);
    }, pid, 0, WINEVENT_OUTOFCONTEXT);
  }
  // For a taskbar that Explorer brought back without the hook seeing it. Never waits for Explorer.
  static void keep_hidden() {
    for (auto c : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
      for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, c, nullptr)) != nullptr;) if (!ours(w) && IsWindowVisible(w)) ShowWindowAsync(w, SW_HIDE);
  }
  static void restore() {
    if (hook) UnhookWinEvent(std::exchange(hook, nullptr));
    DWORD state;
    if (!saved(state)) return;
    each(SW_SHOWNA);
    set(state);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, Key, Value);
  }
  static bool start(std::wstring const& arguments) { // Luma itself.
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    auto cmd = L"\"" + std::wstring(exe) + L"\" " + arguments;
    STARTUPINFOW s{sizeof s};
    PROCESS_INFORMATION p{};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &s, &p)) return false;
    CloseHandle(p.hThread); CloseHandle(p.hProcess);
    return true;
  }
  // `again`: how often Luma was started again in a row. `arguments`: what it runs with.
  static void spawn_guard(int again, std::wstring const& arguments) {
    start(L"--guard " + std::to_wstring(GetCurrentProcessId()) + L" --again " + std::to_wstring(again) + L" " + arguments);
  }
  static constexpr DWORD Updating = 7; // Luma's exit code when the updater closed it: the taskbar stays hidden and the updater starts Luma again.
  static int guard(DWORD pid, wchar_t const* hub, int again, std::wstring const& arguments) {
    auto began = GetTickCount64();
    DWORD code = 0;
    if (HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
      for (int silent = 0; WaitForSingleObject(p, 5000) == WAIT_TIMEOUT;) {
        HWND w = FindWindowW(hub, nullptr);
        DWORD_PTR r;
        silent = w && !SendMessageTimeoutW(w, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 3000, &r) ? silent + 1 : 0;
        if (silent >= 3) TerminateProcess(p, 9);
      }
      GetExitCodeProcess(p, &code);
      CloseHandle(p);
    }
    if (code == Updating) return 0;
    DWORD state;
    if (!saved(state)) return 0; // A normal exit, which already brought the taskbar back.
    if (GetSystemMetrics(SM_SHUTTINGDOWN)) return 0; // Signing out: it stays hidden for the next time.
    again = GetTickCount64() - began < 60000 ? again + 1 : 1;
    if (again > 3 || !start(arguments + L" --again " + std::to_wstring(again))) restore();
    return 0;
  }
};
}
