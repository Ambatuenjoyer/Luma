// The programs' tray icons, for Luma's tray panel.
//
// UNDOCUMENTED, replaceable: programs hand their icons to the window FindWindow returns for the class
// "Shell_TrayWnd". Luma puts a hidden window of that class in front of Explorer's, notes the icons and
// passes every message on, so Explorer keeps its own complete list and carries on when Luma leaves.
// Runs on its own thread: programs wait for the answer, and must never wait for Luma's drawing.
#pragma once
#include "apps.hpp"
#include <mutex>
#include <thread>
namespace luma {
constexpr UINT WM_TRAY = WM_APP + 8;

class Tray {
  struct Data32 { // NOTIFYICONDATAW as sent between processes: handles are 32 bits wide.
    DWORD size, owner, id, flags, message, icon;
    wchar_t tip[128];
    DWORD state, mask;
    wchar_t info[256];
    DWORD version;
    wchar_t title[64];
    DWORD info_flags;
    GUID guid;
    DWORD balloon;
  };
  struct Message { DWORD signature, what; Data32 data; };
  std::mutex lock;
  std::vector<TrayIcon> icons;
  std::map<std::wstring, std::wstring> files; // Each icon's program.
  std::thread thread;
  HWND hub, wnd = nullptr;
  HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  static inline Tray* self = nullptr;

  static HWND native() { // Explorer's own.
    DWORD pid = 0;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"Shell_TrayWnd", nullptr)) != nullptr;)
      if (GetWindowThreadProcessId(w, &pid) && pid != GetCurrentProcessId()) return w;
    return nullptr;
  }
  static LRESULT forward(UINT m, WPARAM wp, LPARAM lp) {
    DWORD_PTR r = 0;
    HWND to = native();
    return to && SendMessageTimeoutW(to, m, wp, lp, SMTO_ABORTIFHUNG, 3000, &r) ? LRESULT(r) : 0;
  }
  // The icon as a picture without colour, a little lighter so dark ones show on the panel.
  static com_ptr<IWICBitmap> picture(HICON icon) {
    com_ptr<IWICBitmap> raw, out;
    com_ptr<IWICFormatConverter> flat;
    auto wic = winrt::try_create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    HICON mine = CopyIcon(icon);
    if (!mine) return nullptr;
    if (wic && SUCCEEDED(wic->CreateBitmapFromHICON(mine, raw.put())) && SUCCEEDED(wic->CreateFormatConverter(flat.put())) &&
        SUCCEEDED(flat->Initialize(raw.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(wic->CreateBitmapFromSource(flat.get(), WICBitmapCacheOnLoad, out.put()))) {
      com_ptr<IWICBitmapLock> l;
      UINT n = 0;
      BYTE* p = nullptr;
      if (SUCCEEDED(out->Lock(nullptr, WICBitmapLockRead | WICBitmapLockWrite, l.put())) && SUCCEEDED(l->GetDataPointer(&n, &p)))
        for (UINT i = 0; i + 3 < n; i += 4) {
          int grey = (p[i] * 29 + p[i + 1] * 150 + p[i + 2] * 77) >> 8;
          p[i] = p[i + 1] = p[i + 2] = BYTE((std::min)(int(p[i + 3]), grey * 7 / 10 + p[i + 3] * 3 / 10));
        }
    }
    DestroyIcon(mine);
    return out;
  }
  static std::wstring key(HWND owner, Data32 const& d, std::wstring& file) { // The same after a restart of the program.
    DWORD pid = 0;
    wchar_t path[1024]{};
    DWORD n = 1024;
    GetWindowThreadProcessId(owner, &pid);
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) { if (!QueryFullProcessImageNameW(p, 0, path, &n)) path[0] = 0; CloseHandle(p); }
    std::wstring name = file = lower(path);
    if (auto cut = name.rfind(L'\\'); cut != std::wstring::npos) name = name.substr(cut + 1);
    wchar_t g[40]{};
    if (d.flags & NIF_GUID) StringFromGUID2(d.guid, g, 40);
    return name + L"|" + (g[0] ? std::wstring(g) : std::to_wstring(d.id));
  }
  void note(COPYDATASTRUCT const& c) {
    if (c.cbData < offsetof(Message, data) + offsetof(Data32, tip)) return;
    Message m{};
    memcpy(&m, c.lpData, (std::min)(size_t(c.cbData), sizeof m));
    auto& d = m.data;
    d.tip[127] = 0;
    HWND owner = HWND(LONG_PTR(LONG(d.owner)));
    com_ptr<IWICBitmap> image;
    if (d.flags & NIF_ICON && d.icon && m.what <= NIM_MODIFY) image = picture(HICON(LONG_PTR(LONG(d.icon))));
    {
      std::scoped_lock l(lock);
      auto i = std::find_if(icons.begin(), icons.end(), [&](TrayIcon& t) { return d.flags & NIF_GUID && t.has_guid ? t.guid == d.guid : t.owner == owner && t.id == d.id; });
      if (m.what == NIM_DELETE) { if (i == icons.end()) return; icons.erase(i); }
      else if (m.what == NIM_SETVERSION) { if (i != icons.end()) i->version = d.version; return; }
      else if (m.what == NIM_ADD || m.what == NIM_MODIFY) {
        if (i == icons.end()) {
          if (!(d.flags & NIF_ICON)) return;
          TrayIcon t;
          std::wstring file;
          t.key = key(owner, d, file);
          files[t.key] = file; t.id = d.id;
          if (d.flags & NIF_GUID) { t.has_guid = true; t.guid = d.guid; }
          icons.push_back(t);
          i = icons.end() - 1;
        }
        i->owner = owner;
        if (d.flags & NIF_MESSAGE) i->message = d.message;
        if (d.flags & NIF_ICON) i->image = image;
        if (d.flags & NIF_TIP) i->tip = d.tip;
        if (d.flags & NIF_STATE && d.mask & NIS_HIDDEN) i->hidden = d.state & NIS_HIDDEN;
      } else return;
    }
    PostMessageW(hub, WM_TRAY, 0, 0);
  }
  static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (!self) return DefWindowProcW(w, m, wp, lp);
    if (m == WM_COPYDATA) {
      auto c = reinterpret_cast<COPYDATASTRUCT*>(lp);
      LRESULT r = forward(m, wp, lp);
      if (c && c->dwData == 1 && c->lpData) { try { self->note(*c); } catch (...) {} if (!native()) r = TRUE; }
      return r;
    }
    if (m == WM_TIMER) {
      if (FindWindowW(L"Shell_TrayWnd", nullptr) != w) SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
      size_t gone;
      { std::scoped_lock l(self->lock); gone = std::erase_if(self->icons, [](TrayIcon& t) { return !IsWindow(t.owner); }); }
      if (gone) PostMessageW(self->hub, WM_TRAY, 0, 0);
      return 0;
    }
    if (m >= WM_USER) return forward(m, wp, lp);
    return DefWindowProcW(w, m, wp, lp);
  }
  void run() {
    WNDCLASSW c{};
    c.lpfnWndProc = proc; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = L"Shell_TrayWnd";
    RegisterClassW(&c);
    wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, c.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, c.hInstance, nullptr);
    if (wnd) {
      for (UINT m : {UINT(WM_COPYDATA)}) ChangeWindowMessageFilterEx(wnd, m, MSGFLT_ALLOW, nullptr);
      SetWindowPos(wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      SetTimer(wnd, 1, 1000, nullptr);
    }
    SetEvent(ready);
    MSG m;
    while (wnd && GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
  }
 public:
  explicit Tray(HWND h) : hub(h) {
    self = this;
    thread = std::thread([this] { run(); });
    WaitForSingleObject(ready, 3000);
    announce();
  }
  ~Tray() {
    if (wnd) PostMessageW(wnd, WM_CLOSE, 0, 0), PostThreadMessageW(GetThreadId(thread.native_handle()), WM_QUIT, 0, 0);
    if (thread.joinable()) thread.join();
    self = nullptr;
    CloseHandle(ready);
  }
  // The documented request to all programs to hand in their icons again.
  void announce() { if (wnd) SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0); }
  std::wstring program(std::wstring const& key) { std::scoped_lock l(lock); auto i = files.find(key); return i == files.end() ? L"" : i->second; }
  std::vector<TrayIcon> list() { std::scoped_lock l(lock); auto all = icons; std::erase_if(all, [](TrayIcon& t) { return t.hidden || !t.image; }); return all; }

  // Tells the program about a click the way the Windows taskbar does.
  static void press(TrayIcon const& t, bool right, bool twice) {
    DWORD pid = 0;
    POINT p{};
    GetCursorPos(&p);
    GetWindowThreadProcessId(t.owner, &pid);
    AllowSetForegroundWindow(pid);
    auto tell = [&](UINT what) {
      if (t.version >= 4) SendNotifyMessageW(t.owner, t.message, MAKEWPARAM(p.x, p.y), MAKELPARAM(what, t.id));
      else SendNotifyMessageW(t.owner, t.message, t.id, what);
    };
    if (right) { tell(WM_RBUTTONDOWN); tell(WM_RBUTTONUP); if (t.version >= 3) tell(WM_CONTEXTMENU); return; }
    tell(twice ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN); tell(WM_LBUTTONUP);
    if (t.version >= 3 && !twice) tell(NIN_SELECT);
  }
};
}
