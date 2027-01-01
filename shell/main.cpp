// Luma shell: top bar and quick settings. Own windows, no code in Explorer.
//   luma-shell              run
//   luma-shell --dock       hide the Windows taskbar and use Luma's own dock instead
//   luma-shell --again N    set by the guard: started again after a crash, for the Nth time in a row
//   luma-shell --restore-taskbar  bring the Windows taskbar back by hand
//   luma-shell --exit [--updating]  close a running instance and release its screen space; the updater keeps the Windows taskbar hidden
//   luma-shell --open [lights|light-settings|search|start|notifications|calendar|downloads|plugin]  open a panel in the running instance
//   luma-shell --restart-explorer  what the running instance does by itself after a switch to other monitors
//   luma-shell --told [updated|current|failed]  used by the updater: show how it went
//   luma-shell --keep-windows-key  leave the Windows key to Windows
//   luma-shell --lights NAME  use another local pipe for lighting, for tests
//   luma-shell --preview D  render PNGs to folder D without opening a window
//   luma-shell --log F    append window and input events to file F, for diagnosis
//   luma-shell --smoke [S]  open real windows off-screen for 6 s or more, reserve nothing
#include "system.hpp"
#include "apps.hpp"
#include "weather.hpp"
#include "search.hpp"
#include "ask.hpp"
#include "panels.hpp"
#include "activity.hpp"
#include "tray.hpp"
#include "glass.hpp"
#include "../menu/skin.hpp"
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <windowsx.h>
#include <powrprof.h>
#include <psapi.h>
#include <atomic>
#include <cstdio>
#include <functional>
#include <share.h>
#include <thread>
#include <memory>
#undef GetObject
using namespace luma;
constexpr wchar_t BarClass[] = L"LumaTopBar", FlyoutClass[] = L"LumaFlyout", HubClass[] = L"LumaHub", DockClass[] = L"LumaDock", SearchClass[] = L"LumaSearch", PopupClass[] = L"LumaPopup", EdgeClass[] = L"LumaEdge";
constexpr UINT WM_APPBAR = WM_APP + 20, WM_OPEN = WM_APP + 21, WM_GLIDE = WM_APP + 60, TimerTick = 1, TimerRebuild = 2, TimerApps = 3, TimerLive = 4, TimerPopup = 5, TimerFiles = 6, TimerDock = 7, TimerIcons = 10, TimerTray = 11, TimerStart = 12, TimerFresh = 13, TimerExplorer = 14, TimerCover = 15, TimerSetup = 16, TimerVolume = 17, TimerAsk = 18;
constexpr UINT AfterSwitch = 10000; // Explorer starts again this long after the last change of the monitors.

// Off unless --log is given. Never records window titles.
FILE* trace_file = nullptr;
template <class... A> void trace(char const* f, A... a) {
  if (!trace_file) return;
  fprintf(trace_file, "%llu ", GetTickCount64());
  fprintf(trace_file, f, a...);
  fputc('\n', trace_file);
  fflush(trace_file);
}

struct Graphics {
  com_ptr<ID3D11Device> d3d;
  com_ptr<ID2D1Factory1> d2d;
  com_ptr<ID2D1Device> device;
  com_ptr<IDWriteFactory> write;
  com_ptr<IDCompositionDevice> comp;
  bool software() const { // Microsoft Basic Render Driver: no GPU, as in the lab guest.
    com_ptr<IDXGIAdapter> a;
    DXGI_ADAPTER_DESC d{};
    return SUCCEEDED(d3d.as<IDXGIDevice>()->GetAdapter(a.put())) && SUCCEEDED(a->GetDesc(&d)) && d.VendorId == 0x1414 && d.DeviceId == 0x8c;
  }
  Graphics() {
    for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
      if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED,
          nullptr, 0, D3D11_SDK_VERSION, d3d.put(), nullptr, nullptr))) break;
    winrt::check_pointer(d3d.get());
    auto dxgi = d3d.as<IDXGIDevice>();
    check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.put()));
    check_hresult(d2d->CreateDevice(dxgi.get(), device.put()));
    check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<::IUnknown**>(write.put())));
    check_hresult(DCompositionCreateDevice(dxgi.get(), IID_PPV_ARGS(comp.put())));
  }
};

double now_ms();
// Where the time of the last message went, for slow.txt.
struct Slow {
  static inline char const* part = "";
  static inline double worst = 0, late = 0; // late: how long a window went without a new picture.
  static void reset() { part = ""; worst = late = 0; }
  template <class F> static auto time(char const* name, F&& f) {
    struct End { char const* name; double began = now_ms(); ~End() { if (double t = now_ms() - began; t > worst) { worst = t; part = name; } } } end{name};
    return f();
  }
};

// One window's GPU surface. Draws only when something changed, and only when the screen has taken the picture before:
// showing one more would wait for the screen, and with it everything else Luma does.
class Surface {
  Graphics& g;
  com_ptr<IDXGISwapChain1> chain;
  com_ptr<ID2D1DeviceContext> ctx;
  com_ptr<IDCompositionTarget> target;
  com_ptr<IDCompositionVisual> visual;
  UINT w = 0, h = 0;
  HWND wnd;
  HANDLE room = nullptr; // Signalled while the chain takes another picture without waiting.
  int misses = 0;
  double since = 0;
  // Waits for a frame at most, which paces what moves. After a miss it does not wait again but has the window draw a little later.
  bool ready() {
    if (!room || WaitForSingleObject(room, misses ? 0 : 30) == WAIT_OBJECT_0) {
      if (misses) Slow::late = (std::max)(Slow::late, now_ms() - since);
      misses = 0;
      return true;
    }
    if (!misses++) since = now_ms();
    SetTimer(wnd, 0x4C75, (std::min)(250, 10 << (std::min)(misses, 5)), [](HWND w, UINT, UINT_PTR id, DWORD) { KillTimer(w, id); InvalidateRect(w, nullptr, FALSE); });
    return false;
  }
 public:
  Surface(Surface const&) = delete;
  ~Surface() { if (room) CloseHandle(room); }
  std::unique_ptr<Canvas> canvas;
  std::unique_ptr<Glass> glass; // Only panels that open.
  Surface(Graphics& graphics, HWND window, Theme const& t) : g(graphics), wnd(window) {
    check_hresult(g.device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, ctx.put()));
    check_hresult(g.comp->CreateTargetForHwnd(wnd, TRUE, target.put()));
    check_hresult(g.comp->CreateVisual(visual.put()));
    check_hresult(target->SetRoot(visual.get()));
    canvas = std::make_unique<Canvas>(ctx.as<ID2D1RenderTarget>(), g.write, t);
  }
  // False: the screen is not ready, the window gets another WM_PAINT soon.
  template <class F> bool draw(UINT width, UINT height, UINT dpi, F&& paint) {
    if (!width || !height) return true;
    if (!ready()) return false;
    bool fresh = !chain;
    if (glass) glass->size(width, height, dpi);
    if (!chain || w != width || h != height) {
      ctx->SetTarget(nullptr);
      if (chain) check_hresult(Slow::time("resize", [&] { return chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT); }));
      else {
        com_ptr<IDXGIAdapter> adapter;
        com_ptr<IDXGIFactory2> factory;
        check_hresult(g.d3d.as<IDXGIDevice>()->GetAdapter(adapter.put()));
        check_hresult(adapter->GetParent(IID_PPV_ARGS(factory.put())));
        DXGI_SWAP_CHAIN_DESC1 d{width, height, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
          DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT};
        check_hresult(factory->CreateSwapChainForComposition(g.d3d.get(), &d, nullptr, chain.put()));
        auto paced = chain.as<IDXGISwapChain2>();
        check_hresult(paced->SetMaximumFrameLatency(1)); // Counted per window. Without this all windows share one queue.
        room = paced->GetFrameLatencyWaitableObject();
        if (room) WaitForSingleObject(room, 0); // This first picture takes the free place.
        check_hresult(visual->SetContent(chain.get()));
      }
      w = width; h = height;
    }
    com_ptr<IDXGISurface> back;
    check_hresult(chain->GetBuffer(0, IID_PPV_ARGS(back.put())));
    com_ptr<ID2D1Bitmap1> bitmap;
    auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
      {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, float(dpi), float(dpi));
    check_hresult(ctx->CreateBitmapFromDxgiSurface(back.get(), &props, bitmap.put()));
    ctx->SetTarget(bitmap.get());
    ctx->SetDpi(float(dpi), float(dpi));
    ctx->BeginDraw();
    paint(*canvas);
    HRESULT hr = Slow::time("draw", [&] { return ctx->EndDraw(); });
    ctx->SetTarget(nullptr);
    check_hresult(hr);
    check_hresult(Slow::time("present", [&] { return chain->Present(1, 0); }));
    if (fresh) check_hresult(Slow::time("commit", [&] { return g.comp->Commit(); })); // Later pictures need none.
    return true;
  }
  // Ease-out slide, run by the compositor: no redraws and no timer here.
  void slide(float x, float y, int ms) {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    if (!on || ms <= 0) return;
    auto curve = [&](float from) {
      com_ptr<IDCompositionAnimation> a;
      check_hresult(g.comp->CreateAnimation(a.put()));
      float d = ms / 1000.f;
      a->AddCubic(0, from, -3 * from / d, 3 * from / (d * d), -from / (d * d * d));
      a->End(d, 0);
      return a;
    };
    if (x) visual->SetOffsetX(curve(x).get()); else visual->SetOffsetX(0.f);
    if (y) visual->SetOffsetY(curve(y).get()); else visual->SetOffsetY(0.f);
    com_ptr<IDCompositionEffectGroup> group;
    com_ptr<IDCompositionAnimation> in;
    if (SUCCEEDED(g.comp->CreateEffectGroup(group.put())) && SUCCEEDED(g.comp->CreateAnimation(in.put()))) {
      float d = ms / 1000.f;
      in->AddCubic(0, 0, 2 / d, -1 / (d * d), 0);
      in->End(d, 1);
      group->SetOpacity(in.get());
      visual->SetEffect(group.get());
    }
    g.comp->Commit();
  }
};

bool transparency() {
  DWORD on = 0, n = sizeof on;
  HIGHCONTRASTW hc{sizeof hc};
  SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0);
  return !(hc.dwFlags & HCF_HIGHCONTRASTON) && !RegGetValueW(HKEY_CURRENT_USER,
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &on, &n) && on;
}
// Windows draws its documented acrylic only behind the active window, and the bar and dock never are.
// This older call blurs behind any window but is not documented, so it stays in this one place:
// where it is missing, material() below falls back to the documented one.
bool blur(HWND w, Theme const& t) {
  struct Policy { int state, flags; unsigned color; int animation; } p{4 /*acrylic*/, 0, 0x20000000u | (t.surface & 255) << 16 | (t.surface & 0xFF00) | (t.surface >> 16 & 255), 0};
  struct Data { int attribute; void* data; SIZE_T size; } d{19 /*accent policy*/, &p, sizeof p};
  static auto set = (BOOL(WINAPI*)(HWND, Data*))GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
  return set && set(w, &d);
}
// Glass behind our own translucent pixels.
void material(HWND w, Theme const& t, bool round) {
  MARGINS all{-1, -1, -1, -1};
  DwmExtendFrameIntoClientArea(w, &all);
  int backdrop = blur(w, t) ? 1 /*none, the blur is there already*/ : 3 /*DWMSBT_TRANSIENTWINDOW*/, corner = round ? 2 : 1;
  BOOL dark = t.dark();
  DwmSetWindowAttribute(w, 20 /*USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof dark);
  DwmSetWindowAttribute(w, 38 /*SYSTEMBACKDROP_TYPE*/, &backdrop, sizeof backdrop);
  DwmSetWindowAttribute(w, 33 /*WINDOW_CORNER_PREFERENCE*/, &corner, sizeof corner);
}

double now_ms() { // GetTickCount64 moves in 16 ms jumps, which shows on a fast monitor.
  static LARGE_INTEGER const f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return q; }();
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return t.QuadPart * 1000. / f.QuadPart;
}
bool animations() { BOOL on = TRUE; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0); return on; }
// Moves whole windows, because the glass belongs to the window: moving only the content leaves it standing.
// A helper thread waits for each screen refresh while something moves; the moving happens on the UI thread.
class Glides {
  struct One { HWND w; POINT rest; double from, to, start, ms; bool hide, fade = false; std::shared_ptr<void> keep; }; // keep: drawing of a closed panel, until it is gone.
  std::vector<One> all;
  std::thread beat;
  std::atomic<bool> run = false, pending = false;
  static double at(One const& o, double now) {
    double t = std::clamp((now - o.start) / o.ms, 0., 1.), u = 1 - t;
    return o.from + (o.to - o.from) * (o.hide ? t * t : 1 - u * u * u);
  }
  static void show(One const& o, double now) {
    if (!o.fade) return;
    double t = std::clamp((now - o.start) / (o.ms * (o.hide ? 1 : .8)), 0., 1.);
    SetLayeredWindowAttributes(o.w, 0, BYTE(255 * (o.hide ? 1 - t : t)), LWA_ALPHA);
  }
  static void end(One& o) { if (o.keep) { o.keep.reset(); DestroyWindow(o.w); } else ShowWindow(o.w, SW_HIDE); }
  static void put(One const& o, double y) { SetWindowPos(o.w, nullptr, o.rest.x, o.rest.y + int(std::lround(y)), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE); }
  auto find(HWND w) { return std::find_if(all.begin(), all.end(), [&](One& o) { return o.w == w; }); }
 public:
  HWND hub = nullptr;
  ~Glides() { run = false; if (beat.joinable()) beat.join(); }
  // From `from` pixels below its place to `to`. Call before showing the window.
  // `fade` needs a layered window. With `keep` the window is closed at the end, not only hidden.
  void start(HWND w, double from, double to, int ms, bool hide = false, bool fade = false, std::shared_ptr<void> keep = nullptr) {
    double now = now_ms();
    RECT r;
    GetWindowRect(w, &r);
    POINT rest{r.left, r.top};
    if (auto i = find(w); i != all.end()) { from = at(*i, now); rest = i->rest; all.erase(i); }
    One o{w, rest, from, to, now, double((std::max)(ms, 1)), hide, fade, std::move(keep)};
    if (ms <= 0 || !animations()) { if (fade) SetLayeredWindowAttributes(w, 0, 255, LWA_ALPHA); if (hide) end(o); put(o, 0); return; }
    show(o, now);
    all.push_back(o);
    put(o, from);
    if (run) return;
    if (beat.joinable()) beat.join();
    run = true; pending = false;
    beat = std::thread([this] { while (run) { if (FAILED(DwmFlush())) Sleep(8); if (run && !pending.exchange(true)) PostMessageW(hub, WM_GLIDE, 0, 0); } });
  }
  double last = 0, worst = 0;
  int frames = 0;
  void frame() {
    pending = false;
    double now = now_ms();
    if (frames++) worst = (std::max)(worst, now - last);
    last = now;
    for (auto& o : std::vector<One>(all)) {
      bool done = now - o.start >= o.ms;
      if (IsWindow(o.w)) show(o, now);
      if (done && o.hide) end(o);
      if (IsWindow(o.w)) put(o, done ? 0 : at(o, now));
      if (done || !IsWindow(o.w)) if (auto i = find(o.w); i != all.end()) all.erase(i);
    }
    if (all.empty()) { run = false; trace("glide: %d frames, longest gap %.1f ms", frames, worst); frames = 0; worst = 0; }
  }
  // Panels still fading out go at once, so a new one never lies on top of them.
  void clear() { for (auto& o : std::vector<One>(all)) if (o.keep) { std::erase_if(all, [&](One& x) { return x.w == o.w; }); end(o); } }
  // The window's place changed. True while it is moving: then the glide takes it there.
  bool rest(HWND w, int x, int y) { auto i = find(w); if (i == all.end()) return false; i->rest = {x, y}; return true; }
};

class Shell;
struct Bar;
// One floating dock on the primary monitor. Takes no space: it leaves while a window is open there and
// comes back when the pointer touches the bottom edge of the screen.
struct Dock {
  Shell& shell;
  HWND wnd = nullptr, tip = nullptr, edge = nullptr;
  bool registered = false, covered = false, placing = false, away = false, menu = false;
  RECT zone{}; // From the dock down to the edge: the pointer in here keeps it.
  float room = 0;
  std::unique_ptr<Surface> surface;
  View view;
  explicit Dock(Shell& s) : shell(s) {}
  ~Dock();
  void create();
  void reserve();
  int press = -1, from = 0; // App under the pressed button, and where the press began.
  bool moving = false;
  bool under() const;
  void cover(bool on);
  void place();
  void paint();
  void label();
  void show();
  void hide();
  bool crowded() const;
  void settle();
  static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK edge_proc(HWND, UINT, WPARAM, LPARAM);
};
// Search apps, settings and files. Opened from the bar or with Alt+Space.
struct Search {
  Shell& shell;
  HWND wnd = nullptr;
  std::unique_ptr<Surface> surface;
  View view;
  Query query;
  Finder finder;
  bool asked = false; // For a fresh list, since it opened.
  int request = 0;
  explicit Search(Shell& s) : shell(s) {}
  ~Search() { close(); }
  void toggle(bool start = false, Bar* side = nullptr, bool ai = false); // side: Start opens under this monitor's bar instead of above the dock.
  void close();
  void home();
  void session(Act);
  void menu(Found const&, POINT);
  void save_pins();
  ULONGLONG closed = 0;
  bool was_start = false, was_ai = false, docked = false; // docked: Start stands above the dock.
  void changed();
  void size();
  void paint();
  void open(int i, bool folder);
  int serial = 0; // Of the newest question to Core. Answers to older ones are dropped.
  void ask(); // Turns what is typed into a command.
  void go();  // Enter or the button, whatever it stands for now.
  void answered(AskFeed::Reply const&);
  static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};
struct Bar {
  Shell& shell;
  HMONITOR monitor;
  bool primary, reserved = false, covered = false, placing = false;
  HWND wnd = nullptr;
  std::unique_ptr<Surface> surface;
  View view;
  Bar(Shell& s, HMONITOR m, bool p) : shell(s), monitor(m), primary(p) {}
  ~Bar();
  void create();
  int tries = 0;
  bool lost();
  void reserve();
  bool under() const;
  void raise();
  void cover(bool on);
  void place();
  void paint();
  static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};

class Shell {
 public:
  HINSTANCE inst;
  bool smoke, takeover, updating = false;
  Theme theme;
  Model model;
  Graphics graphics;
  HWND hub = nullptr, flyout = nullptr;
  HWND explorer = nullptr; // Its taskbar, as last seen. Empty at sign-in until Explorer is up.
  int looked = 0;
  bool keys_held = false;
  bool switching = false; // Monitors are changing: bars and dock stay as they are until build().
  std::wstring setup = monitors(); // The monitors in use when Explorer last started or was looked at.
  bool stale = false; // They changed since, and Explorer has not been started again yet.
  std::wstring screens; // The monitors as last seen, see layout().
  UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
  std::vector<std::unique_ptr<Bar>> bars;
  std::unique_ptr<Surface> panel;
  View view;
  POINT anchor{};
  int drag = -1;
  com_ptr<IWICImagingFactory> wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  std::vector<std::wstring> requests; // Waiting for Light Control: one request at a time, in order.
  Glides glides;
  std::unique_ptr<Tray> tray;
  ULONGLONG announced = 0, tray_time = 0, replaced = 0, waiting = 0;
  int tray_last = -1; // The icon clicked before.
  std::wstring carried; // Key of the icon under the pressed button.
  POINT carried_from{};
  bool carrying = false;
  Skin* skin = nullptr;
  std::wstring live;                  // Newest value of a light slider that is being dragged.
  bool asking = false, naming_new = false;
  int ticks = 0, quiet = 0;
  Place place;
  int forecast = 0; // Number of the last request, so an older answer is dropped.
  double song_at = 0, song_since = 0; // Where the song was, and when (ms).
  ULONGLONG closed = 0;
  std::unique_ptr<luma::Audio> audio;
  std::unique_ptr<luma::Network> network;
  std::unique_ptr<luma::Desktops> desktops;
  Load load;
  Apps apps;
  std::unique_ptr<Dock> dock;
  std::unique_ptr<Search> search;
  std::unique_ptr<luma::Media> media;
  std::unique_ptr<DownloadFolder> downloads;
  std::unique_ptr<Agenda> agenda;
  std::unique_ptr<WinKey> winkey;
  Plugins plugins;
  std::map<std::wstring, com_ptr<IWICBitmap>> note_icons, tray_icons;
  long long seen = 0; // Newest notification the person has looked at.
  std::wstring folder;
  bool wide = false; // The pop-up is a reminder, not the volume.
  HWND popup = nullptr;
  std::unique_ptr<Surface> popup_surface;
  UINT shellHook = RegisterWindowMessageW(L"SHELLHOOK");
  HWINEVENTHOOK foreground = nullptr, naming = nullptr;
  static inline Shell* self = nullptr;

  Shell(HINSTANCE i, Theme t, bool s, bool hide, bool win, int again) : inst(i), smoke(s), takeover(hide && !s), theme(std::move(t)) {
    self = this;
    if (!transparency()) theme.opacity = 1;
    theme.drawn_glass = graphics.software();
    theme.own_corners = transparency() && !theme.drawn_glass && Glass::possible();
    auto reg = [&](wchar_t const* name, WNDPROC p) {
      WNDCLASSW c{};
      c.lpfnWndProc = p; c.hInstance = inst; c.lpszClassName = name; c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      RegisterClassW(&c);
    };
    reg(BarClass, Bar::proc); reg(FlyoutClass, flyout_proc); reg(HubClass, hub_proc); reg(DockClass, Dock::proc); reg(SearchClass, Search::proc); reg(PopupClass, DefWindowProcW); reg(EdgeClass, Dock::edge_proc);
    // Hidden top-level window: message-only windows miss display and shell broadcasts.
    hub = CreateWindowExW(WS_EX_TOOLWINDOW, HubClass, L"Luma", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    winrt::check_pointer(hub);
    glides.hub = hub;
    audio = std::make_unique<Audio>(hub);
    network = std::make_unique<luma::Network>(hub);
    desktops = std::make_unique<Desktops>(hub);
    audio->read(model); { auto n = luma::Network::look(); model.net = n.net; model.network = n.name; } desktops->read(model); load.read(model); clock();
    foreground = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, on_window, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    track(GetForegroundWindow());
    if (!smoke) folder = own_folder();
    apps.pinned(model.apps, smoke ? "" : slurp(folder + L"\\dock.txt"));
    apps.refresh(model.apps);
    RegisterShellHookWindow(hub);
    explorer = NativeTaskbar::native();
    if (takeover) { NativeTaskbar::hide(); NativeTaskbar::spawn_guard(again, win ? L"--dock" : L"--dock --keep-windows-key"); }
    if (!smoke) { // A test run reads and writes none of the person's own things.
      agenda = std::make_unique<Agenda>(folder + L"\\calendar.json");
      agenda->load(model);
      read_place();
      downloads = std::make_unique<DownloadFolder>(hub);
      seen = std::time(nullptr);
      Notes::request();
    }
    names();
    load_plugins();
    if (model.shelf.empty()) { model.shelf.push_back(L"tray"); for (int i = 0; i < int(model.plugins.size()); i++) model.shelf.push_back(Painter::key(model, Act::Plugin, i)); }
    build();
    if (!explorer && !smoke) { // Signing in: the bar is on screen before anything else is loaded.
      for (auto& b : bars) b->paint();
      SetTimer(hub, TimerExplorer, 15, nullptr);
    }
    search = std::make_unique<Search>(*this);
    model.version = Finder::version();
    if (!smoke) search->finder.refresh();
    media = std::make_unique<luma::Media>(hub);
    ask_bluetooth(hub);
    ask_games(L"list");
    SetTimer(hub, TimerTick, 2000, nullptr);
    if (!smoke) {
      // While Luma holds the volume keys Windows does not show its own volume pop-up. Released when Luma exits.
      trace("alt+space %d", RegisterHotKey(hub, 1, MOD_ALT | MOD_NOREPEAT, VK_SPACE));
      if (takeover && win) { winkey = std::make_unique<WinKey>(hub); trace("windows key %d", winkey->on()); }
      volume_keys();
    }
    if (takeover) {
      auto read = [&](wchar_t const* name, std::vector<std::wstring>& to) {
        std::wistringstream lines(std::wstring(winrt::to_hstring(slurp(folder + name))));
        for (std::wstring l; std::getline(lines, l);) if (!l.empty()) to.push_back(l);
      };
      read(L"\\tray.txt", model.tray_order);
      std::vector<std::wstring> saved, once; // Replaces the first-run order; each icon counts once.
      read(L"\\shelf.txt", saved);
      for (auto& k : saved) if (std::find(once.begin(), once.end(), k) == once.end()) once.push_back(k);
      if (!once.empty()) model.shelf = once;
      if (explorer) open_tray();
    }
    ask(Lights::make(L"list"));
  }
  ~Shell() {
    winkey.reset();
    tray.reset(); // Before the Windows taskbar comes back.
    downloads.reset();
    search.reset();
    media.reset();
    hide_popup();
    if (flyout) DestroyWindow(flyout);
    bars.clear();
    dock.reset();
    if (takeover && !updating) NativeTaskbar::restore();
    if (foreground) UnhookWinEvent(foreground);
    if (naming) UnhookWinEvent(naming);
    if (hub) DestroyWindow(hub);
    self = nullptr;
  }

  // Only with a sound device. At sign-in that may turn up a little later than Luma.
  void volume_keys() {
    if (smoke || keys_held || !model.audio) return;
    keys_held = true;
    for (int k : {VK_VOLUME_UP, VK_VOLUME_DOWN, VK_VOLUME_MUTE}) RegisterHotKey(hub, k, 0, k);
  }
  // Never before Explorer's own taskbar is there: Explorer may take a window of that class for a running shell.
  void open_tray() {
    announced = GetTickCount64();
    tray = std::make_unique<Tray>(hub);
  }
  // Luma was up before Explorer, whose taskbar is here now. The bar stays where it is and gets its space.
  void arrived() {
    KillTimer(hub, TimerExplorer);
    explorer = NativeTaskbar::native();
    trace("explorer is up, taskbar %d", explorer != nullptr);
    if (takeover) NativeTaskbar::hide();
    for (auto& b : bars) { b->reserve(); b->place(); }
    if (dock) { dock->reserve(); dock->place(); }
    if (takeover && !tray) open_tray();
    SetTimer(hub, TimerApps, 120, nullptr);
  }

  // Which monitors are in use, whatever their size. Empty while there is none, for example asleep.
  static std::wstring monitors() {
    std::vector<std::wstring> all;
    DISPLAY_DEVICEW card{sizeof card};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &card, 0); i++) {
      if (!(card.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
      DISPLAY_DEVICEW m{sizeof m};
      for (DWORD j = 0; EnumDisplayDevicesW(card.DeviceName, j, &m, EDD_GET_DEVICE_INTERFACE_NAME); j++) if (m.StateFlags & DISPLAY_DEVICE_ACTIVE) all.push_back(m.DeviceID);
    }
    std::sort(all.begin(), all.end());
    std::wstring s;
    for (auto& m : all) s += m + L"\n";
    return s;
  }
  // After a switch to other monitors Explorer starts again: it often keeps the old scale and places.
  // Not for another size of the same ones, as games ask for.
  void settled() {
    KillTimer(hub, TimerSetup);
    auto now = monitors();
    if (now.empty()) return; // The next change starts the wait again.
    if (std::exchange(setup, now) != now) stale = true;
    if (!stale) return;
    bool busy = FindWindowW(L"OperationStatusWindow", nullptr) != nullptr; // Explorer is copying, which a restart would break off.
    for (auto& b : bars) busy |= b->covered; // A game or Big Picture could lose the focus.
    trace("other monitors, busy %d", busy);
    if (busy) { SetTimer(hub, TimerSetup, AfterSwitch, nullptr); return; }
    stale = false;
    restart_explorer();
  }
  // Ends it the way Task Manager does; Windows starts it again by itself. Asking it to close (Restart Manager) can take
  // most of a minute without a desktop when it does not answer.
  static void restart_explorer() {
    static std::atomic<bool> running = false;
    HWND tray = NativeTaskbar::native();
    DWORD pid = 0;
    if (tray) GetWindowThreadProcessId(tray, &pid);
    if (!pid || running.exchange(true)) return;
    std::thread([pid, tray] {
      bool ended = false;
      if (auto process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid)) {
        ended = TerminateProcess(process, 1) && WaitForSingleObject(process, 5000) == WAIT_OBJECT_0;
        CloseHandle(process);
      }
      auto up = [&] { for (int i = 0; i < 50; i++) { HWND now = NativeTaskbar::native(); if (now && now != tray) return true; Sleep(200); } return false; };
      bool there = ended && up();
      if (ended && !there && !NativeTaskbar::native()) { ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL); there = up(); }
      trace("explorer restarts, ended %d there %d", ended, there);
      running = false;
    }).detach();
  }
  // Every monitor with its place, size and scale.
  static std::wstring layout() {
    std::wstring s;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT r, LPARAM p) -> BOOL {
      UINT x = 96, y = 96;
      GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &x, &y);
      for (long v : {r->left, r->top, r->right, r->bottom, long(y)}) *reinterpret_cast<std::wstring*>(p) += std::to_wstring(v) + L" ";
      return TRUE;
    }, LPARAM(&s));
    return s;
  }
  void build() {
    switching = false;
    bars.clear();
    dock.reset();
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
      auto& s = *reinterpret_cast<Shell*>(p);
      MONITORINFO i{sizeof i};
      if (GetMonitorInfoW(m, &i)) s.bars.push_back(std::make_unique<Bar>(s, m, (i.dwFlags & MONITORINFOF_PRIMARY) != 0));
      return TRUE;
    }, LPARAM(this));
    for (auto& b : bars) { b->covered = full(b->monitor); b->create(); } // The screens may change while something is fullscreen.
    if (takeover || smoke) { dock = std::make_unique<Dock>(*this); dock->covered = full(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY)); dock->create(); }
  }
  void redraw() {
    for (auto& b : bars) if (!b->covered) InvalidateRect(b->wnd, nullptr, FALSE);
    if (flyout) InvalidateRect(flyout, nullptr, FALSE);
  }
  void save_dock() { if (!smoke) store(folder + L"\\dock.txt", Apps::pins(model.apps)); }
  void move_app(int from, int to) {
    int n = int(model.apps.size());
    if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
    App a = std::move(model.apps[from]);
    model.apps.erase(model.apps.begin() + from);
    model.apps.insert(model.apps.begin() + to, std::move(a));
  }
  // A menu in Luma's look. The owner's window procedure passes its messages to `skin`.
  int popup_menu(HMENU m, HWND owner, POINT at, UINT flags, std::function<wchar_t(UINT, std::wstring const&)> glyph) {
    Skin look(int(GetDpiForWindow(owner)));
    look.glyph = std::move(glyph);
    skin = &look;
    int pick = int(TrackPopupMenu(m, flags | TPM_RETURNCMD, at.x, at.y, 0, owner, nullptr));
    skin = nullptr;
    return pick;
  }
  // Start over a fullscreen program brings the bar and the taskbar along.
  bool peeking = false;
  void peek(bool on);
  bool full(HMONITOR);
  void cover();
  void steady();
  // The person's order first, new icons behind.
  void read_tray() {
    if (!tray) return;
    auto all = tray->list();
    for (auto& t : all) {
      auto exe = t.key.substr(0, t.key.find(L'|'));
      if (!simple_icons().fonts || exe == L"explorer.exe") continue; // Windows' own are plain already and show a state.
      t.glyph = Apps::symbol(L"\\" + exe);
      auto path = t.glyph ? L"" : tray->program(t.key);
      if (path.empty()) continue;
      auto i = tray_icons.find(path); // Simplified, and read once per program.
      if (i == tray_icons.end()) i = tray_icons.emplace(path, Apps::bare(path) ? nullptr : Apps::image(wic.get(), path)).first;
      if (i->second) t.image = i->second;
    }
    bool resize = all.size() != model.tray.size();
    if (resize) for (auto& t : all) trace("tray %ls", t.key.c_str());
    model.tray = std::move(all);
    for (auto& b : bars) InvalidateRect(b->wnd, nullptr, FALSE);
    if (!flyout || model.page != Page::Tray) return;
    if (resize) size_flyout();
    InvalidateRect(flyout, nullptr, FALSE);
  }
  void save_tray() {
    auto write = [&](wchar_t const* name, std::vector<std::wstring> const& all) {
      std::wstring out;
      for (auto& k : all) out += k + L"\n";
      if (!smoke) store(folder + name, winrt::to_string(out));
    };
    write(L"\\tray.txt", model.tray_order); write(L"\\shelf.txt", model.shelf);
  }
  // While an icon is dragged it already lies where it would be dropped: on the bar or in the tray panel.
  void press_slot(HWND w, Hit const& h, LPARAM lp) {
    carried = Painter::key(model, h.act, h.arg);
    if (carried.empty()) return;
    carrying = false;
    carried_from = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ClientToScreen(w, &carried_from);
    SetCapture(w);
  }
  bool carry(HWND w, LPARAM lp) {
    if (carried.empty()) return false;
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ClientToScreen(w, &p);
    if (!carrying && std::abs(p.x - carried_from.x) + std::abs(p.y - carried_from.y) < 8) return true;
    carrying = true;
    auto& shelf = model.shelf;
    auto before = shelf;
    auto order = model.tray_order;
    RECT r{};
    for (auto& b : bars) if (GetWindowRect(b->wnd, &r) && PtInRect(&r, p)) {
      float x = (p.x - r.left) * 96.f / GetDpiForWindow(b->wnd);
      std::wstring next; // The icon to the right of the pointer.
      for (auto& h : b->view.hits) if (h.act == Act::Tray || h.act == Act::Plugin || h.act == Act::TrayItem)
        if (auto k = Painter::key(model, h.act, h.arg); k != carried && (h.rect.left + h.rect.right) / 2 > x) { next = k; break; }
      std::erase(shelf, carried);
      shelf.insert(next.empty() ? shelf.end() : std::find(shelf.begin(), shelf.end(), next), carried);
    }
    if (flyout && model.page == Page::Tray && carried != L"tray" && GetWindowRect(flyout, &r) && PtInRect(&r, p)) {
      std::erase(shelf, carried);
      std::vector<std::wstring> all;
      for (auto s : Painter::drawer(model)) all.push_back(Painter::key(model, s.act, s.arg));
      ScreenToClient(flyout, &p);
      int i = find(view, flyout, MAKELPARAM(p.x, p.y));
      auto over = i < 0 ? L"" : Painter::key(model, view.hits[i].act, view.hits[i].arg);
      auto from = std::find(all.begin(), all.end(), carried) - all.begin(), to = std::find(all.begin(), all.end(), over) - all.begin();
      if (from < int(all.size()) && to < int(all.size()) && from != to) { all.erase(all.begin() + from); all.insert(all.begin() + to, carried); }
      for (auto& k : model.tray_order) if (std::find(all.begin(), all.end(), k) == all.end() && all.size() < 200) all.push_back(k); // Closed programs keep their place.
      model.tray_order = all;
    }
    if (before != shelf || order != model.tray_order) { if (flyout && model.page == Page::Tray) size_flyout(); redraw(); }
    return true;
  }
  // True when something was dragged, so the release is not a click.
  bool release() {
    if (carried.empty()) return false;
    carried.clear();
    bool moved = std::exchange(carrying, false);
    ReleaseCapture();
    if (moved) save_tray();
    return moved;
  }
  void refresh_apps() {
    apps.refresh(model.apps);
    for (auto& b : bars) if (b->primary && !b->covered) InvalidateRect(b->wnd, nullptr, FALSE); // A wide bar lists them.
    if (dock) { dock->place(); dock->settle(); }
  }
  // The place is kept as three lines: its name, latitude and longitude.
  void read_place() {
    std::wistringstream f(std::wstring(winrt::to_hstring(slurp(folder + L"\\weather.txt"))));
    Place p;
    if (std::getline(f, p.name) && !p.name.empty() && f >> p.lat >> p.lon) { p.known = true; ask_weather(p); }
  }
  void ask_weather(Place p) {
    if (smoke) return;
    place = std::move(p);
    if (model.weather.state != Weather::Ready || !place.known) { model.weather = {}; model.weather.state = Weather::Loading; model.weather.place = place.name; }
    Forecast::ask(hub, place, ++forecast);
  }
  bool graphs() const { // Is a bar in sight that shows graphs?
    RECT r{};
    return std::any_of(bars.begin(), bars.end(), [&](auto& b) { return b->primary && !b->covered && GetClientRect(b->wnd, &r) && r.right * 96.f / GetDpiForWindow(b->wnd) >= WideBar; });
  }
  bool clock() {
    wchar_t t[80]{}, d[80]{};
    GetTimeFormatEx(nullptr, TIME_NOSECONDS, nullptr, nullptr, t, 80);
    GetDateFormatEx(nullptr, 0, nullptr, L"ddd d MMM", d, 80, nullptr);
    SYSTEMTIME now;
    GetLocalTime(&now);
    model.minute = now.wHour * 60 + now.wMinute;
    bool changed = model.time != t || model.date != d;
    if (model.date != d) day();
    model.time = t; model.date = d;
    return changed;
  }
  static int number(SYSTEMTIME const& t) { return t.wYear * 10000 + t.wMonth * 100 + t.wDay; }
  static std::wstring date(int day, wchar_t const* format) {
    SYSTEMTIME t{WORD(day / 10000), WORD(day / 100 % 100), 0, WORD(day % 100)};
    wchar_t s[80]{};
    GetDateFormatEx(nullptr, 0, &t, format, s, 80, nullptr);
    return s;
  }
  void names() {
    DWORD first = 0;
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, reinterpret_cast<wchar_t*>(&first), sizeof first / sizeof(wchar_t));
    model.first = first % 7;
    for (int i = 0; i < 7; i++) {
      wchar_t s[16]{};
      GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SSHORTESTDAYNAME1 + i, s, 16);
      model.weekday[i] = s;
    }
  }
  void day() { // A new day began, or Luma just started.
    SYSTEMTIME t;
    GetLocalTime(&t);
    bool on_today = model.day == model.today;
    model.today = number(t);
    model.long_date = date(model.today, L"dddd, d MMMM");
    if (on_today) pick_day(model.today);
  }
  void pick_day(int d) {
    model.day = d; model.year = d / 10000; model.month = d / 100 % 100;
    model.day_name = d == model.today ? L"Today" : date(d, L"dddd, d MMMM");
    model.month_name = date(d / 100 * 100 + 1, L"MMMM yyyy");
  }
  void remind() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    int now = t.wHour * 60 + t.wMinute, today = number(t);
    for (auto& e : model.events) if (!e.told && e.minute >= 0 && e.day == today && e.minute <= now) {
      e.told = true;
      agenda->save(model);
      if (now - e.minute < 30) { wchar_t s[8]; swprintf_s(s, L"%02d:%02d", e.minute / 60, e.minute % 60); notice(e.text, s); }
    }
  }
  void track(HWND w) {
    if (naming) UnhookWinEvent(naming);
    naming = nullptr;
    wchar_t s[256]{}, cls[64]{};
    if (w) {
      GetClassNameW(w, cls, 64);
      DWORD pid = 0, tid = GetWindowThreadProcessId(w, &pid);
      // Title changes are only watched on the active window's thread, not system-wide.
      // The same for its size: Steam Big Picture is in front first and fills the screen later.
      static_assert(EVENT_OBJECT_LOCATIONCHANGE + 1 == EVENT_OBJECT_NAMECHANGE);
      naming = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_NAMECHANGE, nullptr, on_window, pid, tid, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
      if (wcscmp(cls, L"Progman") && wcscmp(cls, L"WorkerW") && wcscmp(cls, L"Shell_TrayWnd")) InternalGetWindowText(w, s, 256);
    }
    // Start, Search and the notification panel are shell surfaces, not apps.
    model.title = wcscmp(cls, L"Windows.UI.Core.CoreWindow") && wcscmp(cls, L"XamlExplorerHostIslandWindow") && wcscmp(cls, L"ControlCenterWindow") ? s : L"";
  }
  static bool windows_start(HWND w) {
    DWORD pid = 0;
    wchar_t s[1024]{};
    DWORD n = 1024;
    GetWindowThreadProcessId(w, &pid);
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) { if (!QueryFullProcessImageNameW(p, 0, s, &n)) s[0] = 0; CloseHandle(p); }
    if (auto l = lower(s); l.ends_with(L"\\startmenuexperiencehost.exe") || l.ends_with(L"\\searchhost.exe")) return true; // The second one since 26300.
    GetClassNameW(w, s, 64);
    return !wcscmp(s, L"DV2ControlHost");
  }
  static void CALLBACK on_window(HWINEVENTHOOK, DWORD event, HWND w, LONG object, LONG, DWORD, DWORD) {
    if (!self || object != OBJID_WINDOW || w != GetForegroundWindow()) return;
    if (event == EVENT_OBJECT_LOCATIONCHANGE) { SetTimer(self->hub, TimerCover, 100, nullptr); return; }
    if (event == EVENT_SYSTEM_FOREGROUND) {
      if (trace_file) { wchar_t c[64]{}; GetClassNameW(w, c, 64); trace("foreground %ls start %d", c, windows_start(w)); }
      // Windows' own Start still opens where Luma does not get the key, as in front of programs run as
      // administrator, and by Ctrl+Esc. Luma's shortcut then puts its Start in that place.
      if (self->winkey && !self->search->wnd && windows_start(w) && GetTickCount64() - self->replaced > 1500 && GetTickCount64() - self->search->closed > 500) SetTimer(self->hub, TimerStart, 60, nullptr);
      self->track(w); if (!self->smoke) self->close_flyout("foreground"); SetTimer(self->hub, TimerApps, 120, nullptr);
    } else {
      wchar_t s[256]{};
      InternalGetWindowText(w, s, 256);
      if (self->model.title == s) return;
      self->model.title = s;
    }
    self->redraw();
  }

  int games_ticks = 0;
  std::string games_text;
  Plugin known_games; // What the menu showed before the plugins were loaded again.
  std::wstring nexus; // Where Nexus is. It may be installed or removed while Luma runs.
  void load_plugins() {
    if (auto g = games()) known_games = *g;
    nexus = Games::program();
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    auto home = std::filesystem::path(exe).parent_path();
    std::vector<std::wstring> from{home / L"plugins", home.parent_path().parent_path() / L"plugins"};
    if (!smoke) from.push_back(folder + L"\\plugins");
    model.plugins = plugins.load(from, !smoke && slurp(folder + L"\\games.txt").starts_with("steam"));
    for (auto& p : model.plugins) if (auto g = p.symbol.empty() && simple_icons().fonts ? Apps::symbol(p.name, p.name) : nullptr) p.symbol = g;
    auto g = games();
    if (!g) return;
    // The games shown last stay until Nexus answers, also over a restart of Luma.
    if (known_games.items.empty() && !smoke) try {
      if (auto text = slurp(folder + L"\\games.json"); !text.empty()) {
        Games::Reply r;
        Games::read(r, text);
        known_games.items = std::move(r.items);
        known_games.note = L"Nexus is closed";
      }
    } catch (...) {}
    g->items = known_games.items; g->note = known_games.note; g->now = known_games.now;
    g->online = known_games.online; g->busy = known_games.busy; g->missed = known_games.missed;
  }
  // Nexus came or went: loads again and returns where the plugin is now. The games and Steam share one place.
  int fresh_plugins(int plugin = 0) {
    if (nexus == Games::program()) return plugin;
    auto key = Painter::key(model, Act::Plugin, plugin);
    load_plugins();
    ask_games(L"list");
    redraw();
    for (int i = 0; i < int(model.plugins.size()); i++) if (Painter::key(model, Act::Plugin, i) == key) return i;
    return 0;
  }
  Plugin* games() { for (auto& p : model.plugins) if (p.source == L"nexus") return &p; return nullptr; }
  bool games_asked = false; // One question at a time. Nexus could turn a third one away, which looks as if it were closed.
  void ask_games(std::wstring const& op, std::wstring const& key = L"") {
    bool looking = op == L"list" || op == L"now";
    if (!games() || (looking && games_asked)) return;
    games_asked |= looking;
    Games::send(hub, op, key);
  }
  // With Nexus closed, Nexus is started first.
  void start_game(PluginItem const& t) {
    auto g = games();
    if (!g) return;
    if (g->online) ask_games(L"launch", t.args); else wake_nexus(t.args);
  }
  void wake_nexus(std::wstring const& key) {
    auto g = games();
    if (!g) return;
    Games::wake(hub, g->app, key);
    notice(L"Starting Nexus", L"Your game opens after it");
  }
  // Between the games from Nexus and Steam's own menu. The choice is one word in games.txt.
  void switch_games(Bar* bar) {
    if (!smoke) store(folder + L"\\games.txt", games() ? "steam" : "nexus");
    close_flyout();
    closed = 0; // Not a second press on the button.
    load_plugins();
    for (int i = 0; i < int(model.plugins.size()); i++) if (auto& s = model.plugins[i].source; s == L"nexus" || s == L"steam") {
      ask_games(L"list");
      for (auto& b : bars) if (bar ? b.get() == bar : b->primary) { b->paint(); toggle_flyout(*b, Page::Plugin, i); break; }
      break;
    }
  }

  std::wstring game; // The one picked in the Activity panel; empty: the latest.
  std::vector<long long> known_unusual;
  bool heard = false; // What was unusual before Luma started is not announced again.
  void ask_activity() {
    if (smoke) return;
    if (model.activity.tab == 5) ActivityFeed::ask_week(hub, model.activity.ago, model.activity.sort); else if (model.activity.tab == 4) ActivityFeed::ask_past(hub, model.activity.span); else ActivityFeed::ask(hub, false, model.activity.days, game);
  }
  void take_activity(ActivityFeed::Reply& r) {
    auto& a = model.activity;
    bool open = flyout && model.page == Page::Activity;
    if (r.week) {
      if (r.data.ago != a.ago || r.data.sort != a.sort) return;
      a.week = std::move(r.data.week);
      if (open && a.tab == 5) { model.scroll = (std::min)(model.scroll, Painter::max_scroll(model)); InvalidateRect(flyout, nullptr, FALSE); }
      return;
    }
    if (r.span) {
      if (r.span != a.span) return; // Another span was chosen meanwhile.
      a.past = std::move(r.data.past);
      if (open && a.tab == 4) { model.scroll = (std::min)(model.scroll, Painter::max_scroll(model)); InvalidateRect(flyout, nullptr, FALSE); }
      return;
    }
    if (!r.brief) {
      r.data.tab = a.tab; r.data.days = a.days; r.data.span = a.span; r.data.past = std::move(a.past); r.data.ago = a.ago; r.data.sort = a.sort; r.data.week = std::move(a.week); r.data.granted = a.granted; r.data.across = a.across; r.data.online = r.online; r.data.asked = true;
      a = std::move(r.data);
      if (open) { model.scroll = (std::min)(model.scroll, Painter::max_scroll(model)); InvalidateRect(flyout, nullptr, FALSE); }
    }
    if (!r.online) return;
    auto& all = r.brief ? r.data.unusual : a.unusual;
    for (auto& u : all) if (u.open && std::find(known_unusual.begin(), known_unusual.end(), u.id) == known_unusual.end()) {
      known_unusual.push_back(u.id);
      if (heard && !open) { model.alarm = true; notice(u.title, u.text.substr(0, u.text.find(L", "))); }
    }
    heard = true;
    if (model.alarm && std::none_of(all.begin(), all.end(), [](auto& u) { return u.open; })) model.alarm = false;
    redraw();
  }
  // Opens under the button that was pressed. A second press closes it; another button switches over.
  void toggle_flyout(Bar& b, Page page = Page::Overview, int plugin = 0, Act from = Act::None) {
    if (page == Page::Plugin && !flyout) plugin = fresh_plugins(plugin);
    bool same = model.root == (page == Page::Lights ? Page::Overview : page) && (page != Page::Plugin || model.plugin == plugin);
    if (flyout) { close_flyout(); if (same) return; }
    else if (same && GetTickCount64() - closed < 200) return; // This click is what just dismissed it.
    search->close();
    auto button = page == Page::Notes ? Act::Notifications : page == Page::Calendar ? Act::Clock : page == Page::Downloads ? Act::Downloads : page == Page::Plugin ? Act::Plugin : page == Page::Tray ? Act::Tray : page == Page::Activity ? Act::Activity : page == Page::Settings ? Act::LumaSettings : Act::Quick;
    if (from != Act::None) button = from;
    float k = GetDpiForWindow(b.wnd) / 96.f;
    RECT r;
    GetWindowRect(b.wnd, &r);
    anchor = {r.right, r.bottom};
    if (page == Page::Plugin) { auto k = Painter::key(model, Act::Plugin, plugin); if (std::find(model.shelf.begin(), model.shelf.end(), k) == model.shelf.end()) button = Act::Tray; }
    for (auto& h : b.view.hits) if (h.act == button && (button != Act::Plugin || h.arg == plugin)) {
      LONG half = LONG(((page == Page::Activity ? Painter::ActivityWidth : FlyoutWidth) / 2 + Painter::Glass) * k), gap = LONG(8 * k);
      anchor.x = std::clamp(r.left + LONG((h.rect.left + h.rect.right) / 2 * k) + half, r.left + 2 * half + gap, (std::max)(r.left + 2 * half + gap, r.right - gap));
    }
    model.root = page == Page::Lights ? Page::Overview : page;
    if (page == Page::Activity) { model.alarm = false; ask_activity(); }
    model.plugin = plugin; model.in_scene = false;
    if (page == Page::Notes) { model.unseen = 0; if (!model.notes.empty()) seen = (std::max)(seen, model.notes[0].at); if (!smoke) Notes::read(hub); }
    if (page == Page::Calendar) pick_day(model.today);
    if (page == Page::Tray) read_tray();
    if (page == Page::Downloads) { model.downloaded = false; if (downloads) downloads->ask(); }
    if (page == Page::Plugin && Painter::has_plugin(model) && model.plugins[plugin].source == L"steam") plugins.steam(model.plugins[plugin]);
    if (page == Page::Plugin) ask_games(L"list");
    model.page = page; model.confirm = Act::None; model.scroll = 0; model.typing = naming_new = false;
    view = {};
    glides.clear();
    flyout = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED, FlyoutClass, L"Luma quick settings",
      WS_POPUP, anchor.x, anchor.y, 1, 1, nullptr, nullptr, inst, nullptr);
    if (!flyout) return;
    panel = std::make_unique<Surface>(graphics, flyout, theme);
    sheet(flyout, *panel);
    size_flyout();
    paint_flyout();
    glides.start(flyout, -26, 0, theme.motion + 60, false, true);
    ShowWindow(flyout, smoke ? SW_SHOWNOACTIVATE : SW_SHOW);
    BOOL front = smoke || SetForegroundWindow(flyout);
    trace("flyout opened, foreground %d", front);
    redraw();
    ask(Lights::make(L"list"));
  }
  std::wstring change_fx(std::wstring const& key, winrt::Windows::Data::Json::IJsonValue const& value) {
    return Lights::set_fx(model.fx.id, key, value, model.fx.light, model.page == Page::Setup ? L"setup.set" : L"effect.set");
  }
  std::wstring fx_ask(wchar_t const* op) { return model.fx.light.empty() ? Lights::make(op, model.fx.id) : Lights::make(op, model.fx.id, L"light", Lights::text(model.fx.light)); }
  std::vector<std::wstring> setup_path; // The settings pages that were opened on the way to this one, which is the last.
  // The settings pages of the Agent: "main" leads to those of the lights, "displays" and "devices" to theirs.
  void open_setup(std::wstring const& id, bool forward = true) {
    if (!flyout) return;
    if (model.page != Page::Setup) { model.setup_from = model.page == Page::Device || model.page == Page::Settings ? model.page : Page::Lights; setup_path.clear(); }
    if (forward) { if (id == L"main") setup_path.clear(); setup_path.push_back(id); }
    model.fx = {}; model.fx.id = id;
    go(Page::Setup, forward);
    ask(Lights::make(L"setup", id));
  }
  void luma_setting(int row) { // The rows of Painter::LumaRows.
    switch (row) {
      case 0: open_setup(L"main"); break;
      case 1: open_setup(L"displays"); break;
      case 2: open_setup(L"devices"); break;
      case 3: open_setup(L"rules"); break;
      case 4: open_setup(L"server"); break;
      case 5: go(Page::Weather, true); if (model.weather.place.empty()) { type(); redraw(); } break;
      case 6: close_flyout(); update(); break;
      case 7: close_flyout(); luma::start(L"ms-settings:"); break;
    }
  }
  // For a file that belongs to a settings page or an effect. The panel closes meanwhile, so the answer comes as a notice.
  static void pick_file(HWND w, wchar_t const* title, wchar_t const* kinds, std::function<std::wstring(std::wstring const&)> request) {
    std::thread([=] {
      wchar_t file[MAX_PATH]{};
      OPENFILENAMEW o{sizeof o};
      o.lpstrFilter = kinds; o.lpstrFile = file; o.nMaxFile = MAX_PATH; o.lpstrTitle = title; o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
      if (GetOpenFileNameW(&o)) Lights::send(w, request(file));
    }).detach();
  }
  // The lights' answers need a rule in Windows Firewall, for the program that asks them. Windows asks for the rights.
  static void allow_firewall(HWND w) {
    std::thread([w] {
      wchar_t exe[MAX_PATH]{};
      GetModuleFileNameW(nullptr, exe, MAX_PATH);
      auto agent = (std::filesystem::path(exe).parent_path().parent_path() / L"agent" / L"luma-agent.exe").wstring();
      SHELLEXECUTEINFOW e{sizeof e};
      e.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS; e.lpVerb = L"runas"; e.lpFile = agent.c_str(); e.lpParameters = L"--firewall";
      DWORD code = 1;
      if (ShellExecuteExW(&e) && e.hProcess) { WaitForSingleObject(e.hProcess, 60000); GetExitCodeProcess(e.hProcess, &code); CloseHandle(e.hProcess); }
      PostMessageW(w, WM_OPEN, code ? 25 : 24, 0);
    }).detach();
  }
  void end_match() { if (model.page == Page::Match) { model.match.clear(); ask(Lights::make(L"match")); } }
  void close_flyout(char const* why = "action") {
    if (!flyout) return;
    end_match();
    commit();
    trace("flyout closed by %s", why);
    auto w = std::exchange(flyout, nullptr);
    closed = GetTickCount64();
    drag = -1;
    leave(w, std::move(panel), -18);
  }
  // A panel that closes: it no longer reacts, fades and moves back to where it came from.
  void leave(HWND w, std::shared_ptr<Surface> surface, double to) {
    SetWindowLongPtrW(w, GWL_EXSTYLE, GetWindowLongPtrW(w, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
    glides.start(w, 0, to, smoke ? 0 : theme.motion * 3 / 4, true, true, std::move(surface));
  }
  void size_flyout() {
    float s = GetDpiForWindow(flyout) / 96.f;
    int w = int((Painter::flyout_width(model) + 2 * Painter::Glass) * s), h = int((Painter::flyout_height(model) + 2 * Painter::Glass) * s);
    SetWindowPos(flyout, HWND_TOPMOST, anchor.x - w, anchor.y + int(8 * s), w, h, SWP_NOACTIVATE);
  }
  void paint_flyout() {
    RECT r;
    GetClientRect(flyout, &r);
    animate(view, flyout);
    panel->draw(r.right, r.bottom, GetDpiForWindow(flyout), [&](Canvas& c) { Painter(c, view).flyout(model); });
  }
  void go(Page p, bool forward) {
    if (!flyout) return;
    commit();
    if (p != Page::Device) model.in_scene = false;
    end_match();
    if (p == Page::Effects) model.fx_back = false;
    model.page = p; model.confirm = Act::None; model.scroll = 0; naming_new = false;
    view.hover = view.focus = view.last = -1;
    size_flyout(); paint_flyout();
    panel->slide(forward ? 40.f : -40.f, 0, theme.motion + 60);
  }
  // The glass behind every panel that opens. New panels use this and Painter::on_glass.
  void sheet(HWND w, Surface& s) {
    if (theme.own_corners) s.glass = Glass::make(w);
    else if (transparency() && !theme.drawn_glass) material(w, theme, true);
  }
  void hide_popup() {
    if (!popup) return;
    KillTimer(hub, TimerPopup);
    leave(std::exchange(popup, nullptr), std::move(popup_surface), wide ? -10 : 10);
    wide = false;
  }
  void show_volume() {
    if (flyout || std::any_of(bars.begin(), bars.end(), [](auto& b) { return b->primary && b->covered; })) return;
    MONITORINFO i{sizeof i};
    HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(mon, &i);
    UINT x = 96, y = 96;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &x, &y);
    float k = y / 96.f;
    int w = int(Painter::PopupWidth * k), h = int(Painter::PopupHeight * k);
    if (wide) hide_popup();
    bool fresh = !popup;
    if (fresh) {
      popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT | WS_EX_LAYERED, PopupClass, L"Luma volume", WS_POPUP,
        (i.rcMonitor.left + i.rcMonitor.right - w) / 2, smoke ? -29500 : i.rcMonitor.bottom - h - int(104 * k), w, h, nullptr, nullptr, inst, nullptr);
      if (!popup) return;
      popup_surface = std::make_unique<Surface>(graphics, popup, theme);
    }
    View none;
    if (!popup_surface->draw(w, h, y, [&](Canvas& c) { Painter(c, none).popup(volume_icon(model), model.volume, model.muted); })) SetTimer(hub, TimerVolume, 30, nullptr);
    if (fresh) { glides.start(popup, 14, 0, theme.motion + 50, false, true); ShowWindow(popup, SW_SHOWNOACTIVATE); }
    SetTimer(hub, TimerPopup, 1500, nullptr);
  }
  // A reminder, under the bar on the right.
  void notice(std::wstring const& title, std::wstring const& text) {
    hide_popup();
    MONITORINFO i{sizeof i};
    HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfoW(mon, &i);
    UINT x = 96, y = 96;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &x, &y);
    float k = y / 96.f;
    int w = int(Painter::NoticeWidth * k), h = int(Painter::NoticeHeight * k);
    popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT | WS_EX_LAYERED, PopupClass, L"Luma reminder", WS_POPUP,
      (i.rcMonitor.left + i.rcMonitor.right - w) / 2, smoke ? -29500 : i.rcMonitor.top + int((BarHeight + 12) * k), w, h, nullptr, nullptr, inst, nullptr);
    if (!popup) return;
    wide = true;
    popup_surface = std::make_unique<Surface>(graphics, popup, theme);
    View none;
    popup_surface->draw(w, h, y, [&](Canvas& c) { Painter(c, none).notice(title, text); });
    glides.start(popup, -14, 0, theme.motion + 50, false, true);
    ShowWindow(popup, SW_SHOWNOACTIVATE);
    if (!smoke) MessageBeep(MB_ICONINFORMATION);
    SetTimer(hub, TimerPopup, 10000, nullptr);
  }
  // Asked for by hand. The updater is a task of its own (install/update.ps1), because it replaces this program.
  void update() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::error_code e;
    if (!std::filesystem::exists(std::filesystem::path(exe).parent_path().parent_path() / L"update.ps1", e)) { notice(L"Updates are off", L"This copy does not update itself"); return; }
    std::filesystem::create_directories(folder + L"\\update", e);
    HANDLE f = CreateFileW((folder + L"\\update\\now").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); // Read by the updater: do not wait for a quiet moment.
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    luma::start(L"schtasks.exe", L"/run /tn \"Luma update\"", SW_HIDE);
    notice(L"Looking for updates", L"Luma restarts if there is one");
  }
  void ask(std::wstring request) {
    if (asking) { if (requests.size() < 32) requests.push_back(std::move(request)); return; }
    asking = true;
    Lights::send(hub, std::move(request));
  }
  // The same change, in the room or in the scene that is being edited.
  std::wstring change(int i, wchar_t const* field, winrt::Windows::Data::Json::IJsonValue const& value) {
    auto& id = model.set()[i].id;
    return model.in_scene ? Lights::make_in(model.editing, id, field, value) : Lights::make(L"set", id, field, value);
  }
  void light(int i, wchar_t const* field, winrt::Windows::Data::Json::IJsonValue const& value) { ask(change(i, field, value)); }
  void open_device(int i, bool scene = false) {
    model.device = i; model.in_scene = scene;
    sync_color();
    go(Page::Device, true);
  }
  void sync_color() {
    if (!Painter::has_device(model)) return;
    auto c = model.set()[model.device].color;
    if (hsv(model.hue, model.sat, 1) == c) return;
    float v = 0;
    to_hsv(c, model.hue, model.sat, v);
  }
  // Ends typing and stores the name if it changed.
  void commit(bool keep = true, bool enter = false) {
    if (!std::exchange(model.typing, false) || !keep) return;
    auto s = model.field;
    while (!s.empty() && s.back() == L' ') s.pop_back();
    if (s.empty()) return;
    if (model.page == Page::Weather) {
      ask_weather({s}); // Also when the panel is closed by a click beside it.
      if (flyout) size_flyout();
      redraw();
    } else if (model.page == Page::Calendar) {
      if (!enter || model.events.size() >= 500) return; // Half-typed entries are dropped.
      model.events.push_back(Agenda::parse(model.day, s));
      if (agenda) agenda->save(model);
      if (flyout) size_flyout();
      redraw();
    } else if (model.page == Page::Setup) {
      auto row = std::find_if(model.fx.settings.begin(), model.fx.settings.end(), [](auto& r) { return r.type == L"entry"; });
      if (enter && row != model.fx.settings.end()) ask(Lights::press(model.fx.id, row->key, s)); // Half-typed names are dropped.
    } else if (model.page == Page::Device && Painter::has_device(model)) {
      auto& l = model.lights[model.device];
      if (l.name != s) { l.name = s; light(model.device, L"name", Lights::text(s)); }
    } else if (model.page == Page::SceneEdit) for (auto& c : model.scenes) if (c.id == model.editing && c.name != s) {
      c.name = s;
      ask(Lights::make(L"scene.rename", c.id, L"name", Lights::text(s)));
    }
  }
  void type() {
    model.field.clear();
    if (model.page == Page::Device && Painter::has_device(model)) model.field = model.lights[model.device].name;
    for (auto& c : model.scenes) if (model.page == Page::SceneEdit && c.id == model.editing) model.field = c.name;
    model.typing = true;
  }

  void edit_scene(std::wstring const& id) {
    model.editing = id;
    model.open = model.lights;
    ask(Lights::make(L"scene.open", id));
    go(Page::SceneEdit, true);
  }
  void press_tray(int i, bool right) {
    auto now = GetTickCount64();
    bool twice = !right && tray_last == i && now - tray_time < GetDoubleClickTime();
    tray_last = twice || right ? -1 : i; tray_time = now;
    Tray::press(model.tray[i], right, twice);
  }
  void act(Hit h, Bar* bar = nullptr) {
    trace("act %d arg %d", int(h.act), h.arg);
    auto open = [&](wchar_t const* uri) { close_flyout(); luma::start(uri, L"", SW_SHOW); };
    auto confirmed = [&] {
      if (model.confirm == h.act) return true;
      model.confirm = h.act;
      size_flyout(); redraw();
      return false;
    };
    bool here = Painter::has_device(model);
    if (h.act != Act::Field) commit();
    auto& set = model.set();
    bool light_ok = h.arg >= 0 && h.arg < int(set.size());
    auto ok = [&](auto& list) { return h.arg >= 0 && h.arg < int(list.size()); };
    auto run = [&](std::wstring const& what, std::wstring const& args = L"") { close_flyout(); luma::start(what, args); };
    auto drop = [&](Page p, int plugin = 0) { for (auto& b : bars) if (bar ? b.get() == bar : b->primary) { toggle_flyout(*b, p, plugin); break; } };
    switch (h.act) {
      case Act::App: if (h.arg < int(model.apps.size())) Apps::click(model.apps[h.arg]); break;
      case Act::Launcher: search->toggle(true, bar && !bar->primary ? bar : nullptr); break;
      case Act::Desktop: Desktops::go(model, h.arg); break;
      case Act::Clock: drop(Page::Calendar); break;
      case Act::NextEvent: {
        if (!bar || !ok(model.events)) break;
        int d = model.events[h.arg].day;
        toggle_flyout(*bar, Page::Calendar, 0, Act::NextEvent);
        if (flyout) { pick_day(d); size_flyout(); redraw(); }
        break;
      }
      case Act::Notifications: drop(Page::Notes); break;
      case Act::Downloads: drop(Page::Downloads); break;
      case Act::Tray: drop(Page::Tray); break;
      case Act::TrayItem: if (ok(model.tray)) press_tray(h.arg, false); break;
      case Act::Plugin: if (ok(model.plugins)) drop(Page::Plugin, h.arg); break;
      case Act::PluginItem: if (Painter::has_plugin(model) && ok(model.plugins[model.plugin].items)) {
        auto t = model.plugins[model.plugin].items[h.arg];
        if (Painter::is_games(model)) { AllowSetForegroundWindow(ASFW_ANY); close_flyout(); start_game(t); } // Lets the game come to the front.
        else if (model.plugins[model.plugin].source == L"steam" && t.open.empty()) switch_games(bar);
        else run(t.open, t.args);
      } break;
      case Act::GamesOpen: AllowSetForegroundWindow(ASFW_ANY); close_flyout(); ask_games(L"open"); break;
      case Act::GamesSwitch: switch_games(bar); break;
      case Act::NoteOpen: if (ok(model.notes)) { auto n = model.notes[h.arg]; Notes::drop(n.id); run(L"shell:AppsFolder\\" + n.aumid); } break;
      case Act::NoteDrop: if (ok(model.notes)) { Notes::drop(model.notes[h.arg].id); model.notes.erase(model.notes.begin() + h.arg); model.scroll = (std::min)(model.scroll, Painter::max_scroll(model)); size_flyout(); redraw(); } break;
      case Act::NoteClear: Notes::clear(); model.notes.clear(); model.scroll = 0; size_flyout(); redraw(); break;
      case Act::NoteSettings: open(L"ms-settings:notifications"); break;
      case Act::NoteAllow: open(L"ms-settings:privacy-notifications"); break;
      case Act::DownloadOpen: if (ok(model.downloads) && !model.downloads[h.arg].busy) { auto f = model.downloads[h.arg].path; run(f); } break;
      case Act::DownloadShow: if (ok(model.downloads)) { auto f = model.downloads[h.arg].path; run(L"explorer.exe", L"/select,\"" + f + L"\""); } break;
      case Act::DownloadFolder: if (downloads) run(downloads->path); break;
      case Act::Month: {
        int m = model.year * 12 + model.month - 1 + h.arg, d = m / 12 * 10000 + (m % 12 + 1) * 100 + 1;
        pick_day(d / 100 == model.today / 100 ? model.today : d);
        size_flyout(); redraw();
        break;
      }
      case Act::Today: pick_day(model.today); size_flyout(); redraw(); break;
      case Act::Day: pick_day(h.arg); size_flyout(); redraw(); break;
      case Act::EventDrop: if (ok(model.events)) { model.events.erase(model.events.begin() + h.arg); if (agenda) agenda->save(model); size_flyout(); redraw(); } break;
      case Act::Quick: if (bar) toggle_flyout(*bar); break;
      case Act::Activity: drop(Page::Activity); break;
      case Act::ActivityTab: model.activity.tab = h.arg; model.scroll = 0; view.hover = view.last = -1; ask_activity(); redraw(); break;
      case Act::ActivitySort: model.activity.sort = (model.activity.sort + 1) % 5; model.scroll = 0; ask_activity(); redraw(); break;
      case Act::ActivitySpan: if (model.activity.tab == 5) { model.activity.ago = h.arg; model.activity.week = {}; } else if (model.activity.tab == 4) { model.activity.span = h.arg; model.activity.past = {}; } else model.activity.days = h.arg; model.scroll = 0; ask_activity(); redraw(); break;
      case Act::ActivityGame: if (ok(model.activity.games)) { game = model.activity.games[h.arg].app; ask_activity(); } break;
      case Act::ActivityCourse: model.activity.across = h.arg; redraw(); break;
      case Act::ActivityMark: break;
      case Act::ActivityAllow: close_flyout(); std::thread([w = hub] { PostMessageW(w, WM_ACTIVITY, allow_frame_rates() ? 1 : 2, 0); }).detach(); break;
      case Act::DesktopAdd: if (model.desktops < 10) key_chord({VK_CONTROL, VK_LWIN, 'D'}); break;
      case Act::Clipboard: key_chord({VK_LWIN, 'V'}); break;
      case Act::Snip: close_flyout(); key_chord({VK_LWIN, VK_SHIFT, 'S'}); break;
      case Act::MediaPlay: media->toggle(); break;
      case Act::MediaBack: media->back(); break;
      case Act::MediaSkip: media->skip(); break;
      case Act::Search: search->toggle(); break;
      case Act::LumaAI: search->toggle(false, nullptr, true); break;
      case Act::Mute: audio->mute(!model.muted); break;
      case Act::Network: open(L"ms-settings:network-status"); break;
      case Act::Bluetooth: open(L"ms-settings:bluetooth"); break;
      case Act::Sound: go(Page::Outputs, true); break;
      case Act::OutputPick:
        if (h.arg < 0) open(L"ms-settings:sound");
        else if (ok(model.outputs) && !model.outputs[h.arg].on && !Audio::choose(model.outputs[h.arg].id)) open(L"ms-settings:sound"); // A Windows update may have changed the interface.
        break; // Windows reports the change, which moves the mark.
      case Act::WeatherOpen:
        if (bar) toggle_flyout(*bar, Page::Weather, 0, Act::WeatherOpen);
        if (flyout && model.weather.place.empty()) { type(); redraw(); }
        break;
      case Act::Settings: open(L"ms-settings:"); break;
      case Act::LumaSettings: drop(Page::Settings); break;
      case Act::LumaSetting: luma_setting(h.arg); break;
      case Act::Back:
        if (model.page == Page::Setup) {
          if (!setup_path.empty()) setup_path.pop_back();
          if (!setup_path.empty()) open_setup(std::wstring(setup_path.back()), false);
          else go(model.setup_from == Page::Device && !here ? Page::Lights : model.setup_from, false);
          break;
        }
        go(model.page == Page::Match ? Page::Device : model.page == Page::Device && model.in_scene ? Page::SceneEdit : model.page == Page::Effect ? (model.fx_back ? Page::Device : Page::Effects) : model.page == Page::Effects ? (model.fx_light >= 0 ? Page::Device : Page::Lights) : model.page == Page::Device || model.page == Page::Scenes || model.page == Page::Removed ? Page::Lights : model.page == Page::SceneEdit ? Page::Scenes : model.root == Page::Settings ? Page::Settings : Page::Overview, false); break;
      case Act::LightsPage: go(Page::Lights, true); ask(Lights::make(L"list")); break;
      case Act::LightOpen: if (light_ok) open_device(h.arg); break;
      case Act::LightToggle: if (light_ok) { auto& l = set[h.arg]; l.on = !l.on; if (!l.on) l.follow = false; light(h.arg, L"on", Lights::flag(l.on)); redraw(); } break;
      case Act::LightsAll: {
        bool on = std::none_of(model.lights.begin(), model.lights.end(), [](auto& l) { return l.on && l.online; });
        for (auto& l : model.lights) if (l.online) { l.on = on; if (!on) l.follow = false; }
        ask(Lights::make(L"all", L"", L"on", Lights::flag(on))); redraw();
        break;
      }
      case Act::LightColor: if (here) {
        auto& l = set[model.device];
        l.color = Swatches[h.arg]; l.kelvin = 0; l.on = true; l.follow = false; l.effect.clear();
        sync_color(); light(model.device, L"color", Lights::rgb(l.color)); redraw();
      } break;
      case Act::LightMode: if (here) {
        auto& l = set[model.device];
        l.on = true; l.follow = h.arg == 1; l.effect = h.arg > 1 ? LightModes[h.arg].id : L"";
        if (l.follow) light(model.device, L"ambient", Lights::flag(true)); else light(model.device, L"effect", Lights::text(l.effect));
        redraw();
      } break;
      case Act::SetupOpen: open_setup(h.arg ? L"keyboard" : L"main"); break;
      case Act::SetupPage: if (ok(model.fx.settings)) open_setup(std::wstring(model.fx.settings[h.arg].key)); break;
      case Act::SetupDo: if (ok(model.fx.settings)) {
        auto s = model.fx.settings[h.arg];
        if (s.type == L"firewall") { close_flyout(); allow_firewall(hub); }
        else if (s.type == L"file" && s.key == L"program") pick_file(hub, L"A program your devices may open", L"Programs\0*.exe\0", [id = model.fx.id, key = s.key](auto& file) { return Lights::press(id, key, file); });
        else if (s.type == L"file" && s.key == L"apk") pick_file(hub, L"An app for your tablet", L"Android apps\0*.apk\0", [id = model.fx.id, key = s.key](auto& file) { return Lights::press(id, key, file); });
        else if (s.type == L"file") pick_file(hub, L"GIF for the keyboard's screen (128 x 40 fits exactly)", L"GIF\0*.gif\0", [id = model.fx.id, key = s.key](auto& file) { return Lights::press(id, key, file); });
        else { AllowSetForegroundWindow(ASFW_ANY); ask(Lights::press(model.fx.id, s.key)); } // It may open a window of its own.
      } break;
      case Act::EffectsAll: model.fx_light = -1; go(Page::Effects, true); ask(Lights::make(L"effects")); break;
      case Act::EffectsOne: if (here) { model.fx_light = model.device; go(Page::Effects, true); ask(Lights::make(L"effects")); } break;
      case Act::EffectPick: if (h.arg < int(model.effects.size())) {
        auto& e = model.effects[h.arg];
        auto show = [&](Light& l) { l.on = true; l.own = true; l.follow = false; l.effect = L"html:" + e.id; l.effect_name = e.title; };
        if (model.fx_light >= 0) { if (model.fx_light < int(model.lights.size())) { show(model.lights[model.fx_light]); ask(Lights::make(L"set", model.lights[model.fx_light].id, L"effect", Lights::text(L"html:" + e.id))); } }
        else { for (auto& l : model.lights) if (l.online && (l.on || (l.usb && !l.own))) show(l); ask(Lights::make(L"effect.all", e.id)); }
        redraw();
      } break;
      case Act::EffectStar: if (h.arg < int(model.effects.size())) {
        auto& e = model.effects[h.arg]; e.favorite = !e.favorite;
        ask(Lights::make(L"effect.favorite", e.id, L"on", Lights::flag(e.favorite))); redraw();
      } break;
      case Act::EffectOpen: {
        std::wstring id;
        if (h.arg >= 0 && h.arg < int(model.effects.size())) id = model.effects[h.arg].id;
        else if (h.arg < 0 && here && set[model.device].effect.starts_with(L"html:")) id = set[model.device].effect.substr(5);
        if (id.empty()) break;
        bool back = h.arg < 0;
        model.fx = {}; model.fx.id = id;
        if (back) model.fx.light = set[model.device].id;
        else if (model.fx_light >= 0 && model.fx_light < int(model.lights.size())) model.fx.light = model.lights[model.fx_light].id;
        go(Page::Effect, true); model.fx_back = back;
        ask(fx_ask(L"effect.info"));
      } break;
      case Act::EffectSet: if (h.arg < int(model.fx.settings.size())) {
        auto& s = model.fx.settings[h.arg];
        if (s.type == L"boolean") { s.number = !s.number; ask(change_fx(s.key, Lights::flag(s.number != 0))); }
        else if (!s.values.empty()) {
          auto i = std::find(s.values.begin(), s.values.end(), s.text);
          s.text = i == s.values.end() || i + 1 == s.values.end() ? s.values[0] : *(i + 1);
          ask(change_fx(s.key, Lights::text(s.text)));
        }
        redraw();
      } break;
      case Act::MatchOpen: if (here) { go(Page::Match, true); model.match = L"#FFFFFF"; ask(Lights::make(L"match", L"", L"color", Lights::text(model.match))); redraw(); } break;
      case Act::MatchShow: model.match = std::wstring(Lights::rgb(MatchColors[h.arg]).GetString()); ask(Lights::make(L"match", L"", L"color", Lights::text(model.match))); redraw(); break;
      case Act::MatchReset: if (here) {
        auto& l = set[model.device]; float none[] = {1, 1, 1, .5f}; std::copy(none, none + 4, l.match);
        ask(Lights::make(L"set", l.id, L"gain", Lights::numbers(l.match, 3))); ask(Lights::make(L"set", l.id, L"vivid", Lights::number(100))); redraw();
      } break;
      case Act::EffectGame:
        model.gaming = !(model.gaming && model.game == model.fx.id); model.game = model.fx.id;
        ask(Lights::make(L"game", model.fx.id, L"on", Lights::flag(model.gaming))); redraw();
        break;
      case Act::EffectDefaults: ask(fx_ask(L"effect.defaults")); break;
      case Act::EffectAdd: pick_file(hub, L"Add an HTML effect", L"HTML effects\0*.html;*.htm\0", [](auto& file) { return Lights::make(L"effect.import", L"", L"path", Lights::text(file)); }); break;
      case Act::LightRemove:
        if (here && !model.in_scene && confirmed()) {
          ask(Lights::make(L"remove", set[model.device].id));
          go(Page::Lights, false);
        }
        break;
      case Act::RemovedPage: go(Page::Removed, false); break;
      case Act::LightRestore:
        if (ok(model.removed)) {
          ask(Lights::make(L"restore", model.removed[h.arg].id));
          go(Page::Lights, false);
        }
        break;
      case Act::LightRelease: if (here) { auto& l = set[model.device]; l.own = l.on = l.follow = false; l.effect.clear(); l.effect_name.clear(); ask(Lights::make(L"release", l.id)); redraw(); } break;
      case Act::LightPalette: if (here) {
        auto& p = set[model.device].palette;
        if (auto i = std::find(p.begin(), p.end(), Paints[h.arg]); i != p.end()) p.erase(i); else if (p.size() < 8) p.push_back(Paints[h.arg]);
        light(model.device, L"palette", Lights::colors(p)); redraw();
      } break;
      // How a light is mounted belongs to the light, not to a scene.
      case Act::LightArea: if (here) { set[model.device].area = Areas[h.arg].id; ask(Lights::make(L"set", set[model.device].id, L"area", Lights::text(Areas[h.arg].id))); redraw(); } break;
      case Act::LightSplit: if (here) { auto& l = set[model.device]; l.split = !l.split; ask(Lights::make(L"set", l.id, L"split", Lights::flag(l.split))); redraw(); } break;
      case Act::LightFlip: if (here) { auto& l = set[model.device]; l.flip = !l.flip; ask(Lights::make(L"set", l.id, L"flip", Lights::flag(l.flip))); redraw(); } break;
      case Act::SceneLight: if (ok(model.open)) { auto& l = model.open[h.arg]; l.in = !l.in; ask(Lights::make_in(model.editing, l.id, L"in", Lights::flag(l.in))); redraw(); } break;
      case Act::SceneLightOpen: if (ok(model.open)) { if (!model.open[h.arg].in) { model.open[h.arg].in = true; ask(Lights::make_in(model.editing, model.open[h.arg].id, L"in", Lights::flag(true))); } open_device(h.arg, true); } break;
      case Act::SceneShow: model.scene = model.editing; model.dirty = false; ask(Lights::make(L"scene.apply", model.editing)); redraw(); break;
      case Act::LightIcon: if (here) { model.lights[model.device].icon = LightIcons[h.arg].id; light(model.device, L"icon", Lights::text(LightIcons[h.arg].id)); redraw(); } break;
      case Act::Field: if (model.typing) commit(true, true); else type(); redraw(); break;
      case Act::ScenesPage: go(Page::Scenes, true); break;
      case Act::SceneApply: if (h.arg < int(model.scenes.size())) { model.scene = model.scenes[h.arg].id; model.dirty = false; ask(Lights::make(L"scene.apply", model.scene)); redraw(); } break;
      case Act::SceneOpen: if (h.arg < int(model.scenes.size())) edit_scene(model.scenes[h.arg].id); break;
      case Act::SceneNew: naming_new = true; ask(Lights::make(L"scene.save")); break; // The reply opens it for naming.
      case Act::SceneUpdate: ask(Lights::make(L"scene.update", model.editing)); model.confirm = h.act; redraw(); break;
      case Act::SceneDelete: if (confirmed()) { ask(Lights::make(L"scene.delete", model.editing)); std::erase_if(model.scenes, [&](auto& c) { return c.id == model.editing; }); go(Page::Scenes, false); } break;
      case Act::Lock: close_flyout(); LockWorkStation(); break;
      case Act::Sleep: close_flyout(); SetSuspendState(FALSE, FALSE, FALSE); break;
      case Act::SignOut: if (confirmed()) ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_FLAG_PLANNED); break;
      case Act::Restart: if (confirmed()) shutdown(EWX_REBOOT); break;
      case Act::Shutdown: if (confirmed()) shutdown(EWX_POWEROFF); break;
      default: break;
    }
  }
  static void shutdown(UINT how) {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return;
    TOKEN_PRIVILEGES p{1, {{{}, SE_PRIVILEGE_ENABLED}}};
    LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &p.Privileges[0].Luid);
    AdjustTokenPrivileges(token, FALSE, &p, 0, nullptr, nullptr);
    CloseHandle(token);
    ExitWindowsEx(how, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED); // Not forced: apps can still ask to save.
  }
  void slide_to(Hit const& h, float x, bool done) {
    float v = std::clamp((x - h.rect.left) / (h.rect.right - h.rect.left), 0.f, 1.f);
    if (h.act == Act::Volume) { model.volume = v; model.muted = false; audio->set(v); }
    if (h.act == Act::MatchSlide) {
      if (!Painter::has_device(model)) return;
      auto& l = model.set()[model.device];
      l.match[h.arg] = v;
      auto r = h.arg == 3 ? Lights::make(L"set", l.id, L"vivid", Lights::number(int(v * 200 + .5f))) : Lights::make(L"set", l.id, L"gain", Lights::numbers(l.match, 3));
      if (done) { live.clear(); KillTimer(hub, TimerLive); ask(r); }
      else { if (live.empty()) SetTimer(hub, TimerLive, 100, nullptr); live = r; }
      redraw();
      return;
    }
    if (h.act == Act::EffectSlide) {
      if (h.arg >= int(model.fx.settings.size())) return;
      auto& s = model.fx.settings[h.arg];
      Lights::Json value = nullptr;
      if (s.type == L"color") { s.hue = v; if (s.sat < .15f) s.sat = 1; if (s.val < .15f) s.val = 1; s.color = hsv(s.hue, s.sat, s.val); value = Lights::rgb(s.color); }
      else { double step = Painter::step(s); s.number = std::clamp(std::round((s.min + v * (s.max - s.min)) / step) * step, s.min, s.max); value = Lights::number(s.number); }
      auto r = change_fx(s.key, value);
      if (done) { live.clear(); KillTimer(hub, TimerLive); ask(r); }
      else { if (live.empty()) SetTimer(hub, TimerLive, 100, nullptr); live = r; }
      redraw();
      return;
    }
    if (h.act != Act::Volume && Painter::has_device(model)) {
      auto& l = model.set()[model.device];
      wchar_t const* field = L"color";
      Lights::Json value = nullptr;
      l.on = true;
      if (h.act == Act::LightBrightness) { l.brightness = (std::max)(1, int(v * 100 + .5f)); field = L"brightness"; value = Lights::number(l.brightness); }
      else if (h.act == Act::LightSpeed) { l.speed = (std::max)(1, int(v * 100 + .5f)); field = L"speed"; value = Lights::number(l.speed); }
      else if (h.act == Act::LightKelvin) { l.kelvin = KelvinLow + int(v * (KelvinHigh - KelvinLow) / 100 + .5f) * 100; l.follow = false; l.effect.clear(); field = L"kelvin"; value = Lights::number(l.kelvin); }
      else { (h.act == Act::LightHue ? model.hue : model.sat) = v; l.color = hsv(model.hue, model.sat, 1); l.kelvin = 0; l.follow = false; l.effect.clear(); value = Lights::rgb(l.color); }
      // The light follows the drag, but gets about ten commands a second, not one per pixel.
      auto r = change(model.device, field, value);
      if (done) { live.clear(); KillTimer(hub, TimerLive); ask(r); }
      else { if (live.empty()) SetTimer(hub, TimerLive, 100, nullptr); live = r; }
    }
    redraw();
  }
  // Drags a screen of an arrangement. Where it was dropped goes to Agent, which keeps it until it is saved.
  POINT held{}; // where the button went down
  void move_screen(Hit const& h, HWND w, LPARAM lp, bool done) {
    int row = h.arg / 16, n = h.arg % 16;
    if (row >= int(model.fx.settings.size()) || n >= int(model.fx.settings[row].screens.size())) return;
    auto& s = model.fx.settings[row];
    auto& one = s.screens[n];
    float scale = Painter::fit(s.screens, 0).scale * GetDpiForWindow(w) / 96.f;
    one.dx = int((GET_X_LPARAM(lp) - held.x) / scale); one.dy = int((GET_Y_LPARAM(lp) - held.y) / scale);
    if (done) {
      bool moved = one.dx || one.dy;
      one.x += std::exchange(one.dx, 0); one.y += std::exchange(one.dy, 0);
      if (moved) {
        settle(s.screens, n);
        std::wstring all;
        for (auto& o : s.screens) all += (all.empty() ? L"" : L";") + o.id + L"," + std::to_wstring(o.x) + L"," + std::to_wstring(o.y);
        ask(Lights::press(model.fx.id, s.key, all));
      }
    }
    redraw();
  }
  void drop_screens() { for (auto& s : model.fx.settings) for (auto& o : s.screens) o.dx = o.dy = 0; }
  // Call before drawing. Asks for the next frame only while something is still moving.
  void animate(View& v, HWND w) {
    if (v.step(now_ms(), float(model.current), theme.motion > 0 && animations())) InvalidateRect(w, nullptr, FALSE);
  }
  static bool slider(Hit const& h) { return h.act == Act::Volume || h.act == Act::EffectSlide || h.act == Act::MatchSlide || h.act == Act::LightBrightness || h.act == Act::LightSpeed || h.act == Act::LightHue || h.act == Act::LightSat || h.act == Act::LightKelvin; }
  float value(Hit const& h) const {
    auto a = h.act;
    if (a == Act::Volume) return model.volume;
    if (a == Act::EffectSlide) return h.arg < int(model.fx.settings.size()) ? Painter::fraction(model.fx.settings[h.arg]) : 0;
    if (!Painter::has_device(model)) return 0;
    if (a == Act::MatchSlide) return model.set()[model.device].match[h.arg];
    auto& l = model.set()[model.device];
    return a == Act::LightBrightness ? l.brightness / 100.f : a == Act::LightSpeed ? l.speed / 100.f : a == Act::LightHue ? model.hue : a == Act::LightSat ? model.sat : float(l.kelvin - KelvinLow) / (KelvinHigh - KelvinLow);
  }
  static int find(View const& v, HWND w, LPARAM lp, float* px = nullptr) {
    float s = GetDpiForWindow(w) / 96.f, x = GET_X_LPARAM(lp) / s, y = GET_Y_LPARAM(lp) / s;
    if (px) *px = x;
    for (int i = int(v.hits.size()); i--;) { // Later controls sit on top.
      auto& r = v.hits[i].rect;
      if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return i;
    }
    return -1;
  }
  static void hover(View& v, HWND w, int now, bool leaving = false) {
    // Re-arming from WM_MOUSELEAVE itself makes Windows post it again, forever.
    TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
    if (!leaving) TrackMouseEvent(&t);
    if (v.hover != now) { v.point(now); InvalidateRect(w, nullptr, FALSE); }
  }

  static LRESULT CALLBACK flyout_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    auto& s = *self;
    if (!self || w != s.flyout) return DefWindowProcW(w, m, wp, lp);
    float x = 0;
    switch (m) {
      case WM_PAINT: ValidateRect(w, nullptr); s.paint_flyout(); return 0;
      case WM_ERASEBKGND: return 1;
      case WM_NCACTIVATE: return DefWindowProcW(w, m, TRUE, -1);
      case WM_ACTIVATE: trace("flyout activate %d", LOWORD(wp)); if (LOWORD(wp) == WA_INACTIVE && !s.smoke) s.close_flyout("deactivation"); return 0;
      case WM_MOUSELEAVE: hover(s.view, w, -1, true); return 0;
      case WM_MOUSEMOVE: {
        int i = find(s.view, w, lp, &x);
        if (s.carry(w, lp)) return 0;
        if (s.drag >= 0 && s.drag < int(s.view.hits.size())) { auto h = s.view.hits[s.drag]; if (h.act == Act::ScreenMove) s.move_screen(h, w, lp, false); else s.slide_to(h, x, false); }
        else hover(s.view, w, i);
        return 0;
      }
      case WM_LBUTTONDOWN: {
        int i = find(s.view, w, lp, &x);
        trace("flyout down hit %d", i);
        s.view.focus = -1;
        if (i >= 0 && s.model.page == Page::Tray) s.press_slot(w, s.view.hits[i], lp);
        if (i >= 0 && s.view.hits[i].act == Act::ScreenMove) { s.drag = i; s.held = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; SetCapture(w); }
        if (i >= 0 && slider(s.view.hits[i])) { s.drag = i; SetCapture(w); s.slide_to(s.view.hits[i], x, false); }
        return 0;
      }
      case WM_RBUTTONUP: if (int i = find(s.view, w, lp); i >= 0) if (int t = Painter::tray_of(s.model, s.view.hits[i]); t >= 0) s.press_tray(t, true); return 0;
      case WM_LBUTTONUP: {
        int i = find(s.view, w, lp, &x);
        if (s.release()) return 0;
        if (s.drag >= 0) {
          int d = std::exchange(s.drag, -1);
          auto h = d < int(s.view.hits.size()) ? s.view.hits[d] : Hit{};
          if (h.act == Act::ScreenMove) s.move_screen(h, w, lp, true); // Before the capture goes, which ends a drag.
          ReleaseCapture();
          if (d < int(s.view.hits.size()) && h.act != Act::ScreenMove) s.slide_to(s.view.hits[d], x, true);
        } else if (i >= 0) s.act(s.view.hits[i]);
        return 0;
      }
      case WM_CAPTURECHANGED: s.drag = -1; s.drop_screens(); s.release(); return 0;
      case WM_MOUSEWHEEL: {
        if (s.drag >= 0) return 0;
        int to = std::clamp(s.model.scroll - GET_WHEEL_DELTA_WPARAM(wp) / 120, 0, Painter::max_scroll(s.model));
        if (to != s.model.scroll) { s.model.scroll = to; s.view.hover = s.view.focus = s.view.last = -1; s.redraw(); }
        return 0;
      }
      case WM_CHAR:
        if (!s.model.typing) return 0;
        if (wp == VK_BACK) { if (!s.model.field.empty()) s.model.field.pop_back(); }
        else if (wp >= 32 && s.model.field.size() < (s.model.page == Page::Calendar ? 80u : s.model.page == Page::Setup ? 64u : 32u)) s.model.field += wchar_t(wp);
        s.redraw();
        return 0;
      case WM_KEYDOWN: {
        int n = int(s.view.hits.size()), &f = s.view.focus;
        if (s.model.typing) {
          if (wp == VK_ESCAPE || wp == VK_RETURN || wp == VK_TAB) { s.commit(wp != VK_ESCAPE, wp == VK_RETURN); s.redraw(); }
          return 0;
        }
        if (wp == VK_ESCAPE) { if (s.model.page == s.model.root) s.close_flyout(); else s.act({{}, Act::Back}); return 0; }
        if (!n) return 0;
        if (wp == VK_TAB || wp == VK_DOWN || wp == VK_UP) {
          bool back = wp == VK_UP || (wp == VK_TAB && GetKeyState(VK_SHIFT) < 0);
          for (int i = 0; i < n; i++) { // Places in a chart only answer to the mouse.
            f = f < 0 ? (back ? n - 1 : 0) : (f + (back ? n - 1 : 1)) % n;
            if (s.view.hits[f].act != Act::ActivityMark) break;
          }
        } else if (f >= 0 && f < n && (wp == VK_RETURN || wp == VK_SPACE)) { s.act(s.view.hits[f]); return 0; }
        else if (f >= 0 && f < n && slider(s.view.hits[f]) && (wp == VK_LEFT || wp == VK_RIGHT)) {
          auto h = s.view.hits[f];
          float now = std::clamp(s.value(h) + (wp == VK_LEFT ? -.05f : .05f), 0.f, 1.f);
          s.slide_to(h, h.rect.left + now * (h.rect.right - h.rect.left), true);
        }
        InvalidateRect(w, nullptr, FALSE);
        return 0;
      }
    }
    return DefWindowProcW(w, m, wp, lp);
  }
  static LRESULT CALLBACK hub_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (!self) return DefWindowProcW(w, m, wp, lp);
    auto& s = *self;
    if (LRESULT r = 0; s.skin && s.skin->message(w, m, wp, lp, &r)) return r;
    if (m == s.shellHook) {
      auto code = wp & 0x7fff;
      if (code == HSHELL_WINDOWCREATED || code == HSHELL_WINDOWDESTROYED || code == HSHELL_WINDOWACTIVATED || code == HSHELL_WINDOWREPLACED || code == HSHELL_GETMINRECT)
        SetTimer(w, TimerApps, 120, nullptr);
      return 0;
    }
    if (m == s.taskbarCreated) {
      HWND now = NativeTaskbar::native();
      if (!s.explorer) { if (now) s.arrived(); return 0; }
      if (now == s.explorer && GetTickCount64() - s.announced < 4000) return 0; // Our own request to the tray programs.
      if (now) { s.explorer = now; if (s.takeover) NativeTaskbar::hide(); }
      SetTimer(w, TimerTray, 3000, nullptr); SetTimer(w, TimerRebuild, 500, nullptr); return 0; } // Explorer restarted: reservations are gone.
    switch (m) {
      case WM_AUDIO: {
        auto before = std::pair{percent(s.model.volume), s.model.muted};
        bool had = s.model.audio;
        if (wp == 1) { s.audio->open(); return 0; }
        if (wp == 2) { std::unique_ptr<luma::Audio::State> n(reinterpret_cast<luma::Audio::State*>(lp)); s.audio->take(std::move(*n)); }
        if (!wp) s.audio->level();
        s.audio->read(s.model);
        s.volume_keys();
        if (wp && s.flyout && s.model.page == Page::Outputs) s.size_flyout();
        if (!wp && had && before != std::pair{percent(s.model.volume), s.model.muted}) s.show_volume();
        s.redraw();
        return 0;
      }
      case WM_MEDIA: {
        std::unique_ptr<luma::Media::State> n(reinterpret_cast<luma::Media::State*>(lp));
        bool resize = n->track.empty() != s.model.track.empty();
        s.model.track = n->track; s.model.artist = n->artist; s.model.playing = n->playing;
        s.model.cover = n->cover; s.model.song_length = n->length; s.model.song_at = s.song_at = n->at; s.song_since = now_ms();
        if (resize && s.flyout) s.size_flyout();
        s.redraw();
        return 0;
      }
      case WM_WEATHER: {
        std::unique_ptr<Forecast::State> n(reinterpret_cast<Forecast::State*>(lp));
        if (n->request != s.forecast) return 0;
        bool ready = n->weather.state == Weather::Ready;
        trace("weather state %d error %ls", int(n->weather.state), n->weather.error.c_str());
        if (ready && !s.place.known) store(s.folder + L"\\weather.txt", winrt::to_string(n->place.name + L"\n" + std::to_wstring(n->place.lat) + L"\n" + std::to_wstring(n->place.lon) + L"\n"));
        s.place = n->place;
        if (ready || s.model.weather.state != Weather::Ready) s.model.weather = std::move(n->weather); // Offline for a while: the last forecast stays.
        if (s.flyout && s.model.page == Page::Weather) s.size_flyout();
        s.redraw();
        return 0;
      }
      case WM_NOTES: {
        std::unique_ptr<Notes::State> n(reinterpret_cast<Notes::State*>(lp));
        bool same = n->access == s.model.access && n->notes.size() == s.model.notes.size() && std::equal(n->notes.begin(), n->notes.end(), s.model.notes.begin(), [](auto& a, auto& b) { return a.id == b.id && a.at == b.at; });
        auto now = std::time(nullptr);
        bool open = s.flyout && s.model.page == Page::Notes;
        for (auto& o : n->notes) {
          o.when = ago(now - o.at);
          if (o.glyph = Apps::symbol(o.aumid + L" " + o.app, o.app); o.glyph) continue;
          auto i = s.note_icons.find(o.aumid);
          if (i == s.note_icons.end()) i = s.note_icons.emplace(o.aumid, Apps::image(s.wic.get(), L"shell:AppsFolder\\" + o.aumid)).first;
          o.icon = i->second;
          if (!o.icon) o.glyph = icon::Bell;
        }
        s.model.access = n->access; s.model.notes = std::move(n->notes);
        if (open && !s.model.notes.empty()) s.seen = (std::max)(s.seen, s.model.notes[0].at);
        s.model.unseen = int(std::count_if(s.model.notes.begin(), s.model.notes.end(), [&](auto& o) { return o.at > s.seen; }));
        s.model.scroll = (std::min)(s.model.scroll, open ? Painter::max_scroll(s.model) : s.model.scroll);
        if (same) { if (open) InvalidateRect(s.flyout, nullptr, FALSE); return 0; }
        trace("notifications access %d count %zu", s.model.access, s.model.notes.size());
        if (open) s.size_flyout();
        s.redraw();
        return 0;
      }
      case WM_DOWNLOADS: {
        std::unique_ptr<DownloadFolder::State> n(reinterpret_cast<DownloadFolder::State*>(lp));
        if (!s.downloads || !DownloadFolder::take(s.model, std::move(*n))) return 0;
        trace("downloads %d running %d", int(s.model.downloads.size()), s.model.downloading);
        if (s.flyout && s.model.page == Page::Downloads) { s.model.downloaded = false; s.model.scroll = (std::min)(s.model.scroll, Painter::max_scroll(s.model)); s.size_flyout(); }
        s.redraw();
        return 0;
      }
      case WM_NEXUS: {
        std::unique_ptr<std::wstring> now(reinterpret_cast<std::wstring*>(lp));
        if (*now != s.nexus && !s.flyout) s.fresh_plugins();
        return 0;
      }
      case WM_HOTKEY:
        if (wp == 1 || wp == WinKey::Find) s.search->toggle();
        else if (wp == WinKey::Start) { if (!s.search->wnd && windows_start(GetForegroundWindow())) { s.waiting = GetTickCount64(); SetTimer(w, TimerStart, 15, nullptr); } else s.search->toggle(true); }
        else if (wp == WinKey::Bell) s.act({{}, Act::Notifications});
        else if (wp == WinKey::Panel) { for (auto& b : s.bars) if (b->primary) { s.toggle_flyout(*b); break; } }
        else if (wp == VK_VOLUME_MUTE) s.audio->mute(!s.model.muted);
        else {
          s.model.volume = std::clamp(s.model.volume + (wp == VK_VOLUME_UP ? .02f : -.02f), 0.f, 1.f);
          s.audio->set(s.model.volume);
          s.show_volume(); // Also at the ends of the range, where nothing changes.
        }
        return 0;
      case WM_NETWORK: {
        if (!wp) { s.network->ask(w); return 0; }
        std::unique_ptr<luma::Network::State> n(reinterpret_cast<luma::Network::State*>(lp));
        s.network->take(w, std::move(*n), s.model);
        s.redraw();
        return 0;
      }
      case WM_RADIO: if (int b = int(wp); b != std::exchange(s.model.bluetooth, b)) s.redraw(); return 0;
      case WM_DESKTOPS: s.desktops->read(s.model); s.redraw(); SetTimer(w, TimerApps, 120, nullptr); return 0;
      case WM_LIGHTS: {
        std::unique_ptr<Lights::Reply> r(reinterpret_cast<Lights::Reply*>(lp));
        s.asking = false;
        if (!r->online) { s.requests.clear(); s.naming_new = false; }
        if (r->about) {
          auto& d = s.model;
          if (r->fx.picked) s.notice(r->fx.title, r->fx.note);
          if (r->about == 1) { d.effects = std::move(r->effects); std::stable_partition(d.effects.begin(), d.effects.end(), [](auto& e) { return e.favorite; }); }
          else if (s.drag < 0 && s.requests.empty() && (d.page == Page::Effect || d.page == Page::Setup) && d.fx.id == r->fx.id && d.fx.light == r->fx.light) d.fx = std::move(r->fx);
          else if (d.page == Page::Effects && s.requests.empty() && std::none_of(d.effects.begin(), d.effects.end(), [&](auto& e) { return e.id == r->fx.id; })) s.requests.push_back(Lights::make(L"effects")); // just added
          d.scroll = (std::min)(d.scroll, Painter::max_scroll(d));
          if (!s.requests.empty()) { auto next = s.requests.front(); s.requests.erase(s.requests.begin()); s.ask(next); }
          if (s.flyout) s.size_flyout();
          s.redraw();
          return 0;
        }
        // An answer is stale while newer requests or a drag are on their way.
        if (!s.requests.empty()) { auto next = s.requests.front(); s.requests.erase(s.requests.begin()); s.ask(next); return 0; }
        if (r->refused) { s.naming_new = false; s.ask(Lights::make(L"list")); return 0; }
        if (s.drag >= 0) return 0;
        bool named = s.naming_new && r->online;
        s.naming_new = false;
        auto& d = s.model;
        d.removed = std::move(r->removed);
        if (d.page == Page::Removed && d.removed.empty()) d.page = Page::Lights;
        if (d.page == Page::Setup && !r->online) {
          bool other = d.fx.id.starts_with(L"devices") || d.fx.id.starts_with(L"displays") || d.fx.id.starts_with(L"server") || d.fx.id.starts_with(L"rules");
          d.page = other ? Page::Settings : Page::Lights; // The page of the lights says what is missing.
          if (other) s.notice(L"Settings unavailable", L"Start Luma Agent and try again");
        }
        d.lightsOnline = r->online; d.lights = std::move(r->lights); if (d.page == Page::SceneEdit || d.in_scene) d.open = std::move(r->open); d.scenes = std::move(r->scenes); d.scene = r->scene; d.dirty = r->dirty; d.gaming = r->gaming; d.game = r->game;
        d.scroll = (std::min)(d.scroll, Painter::max_scroll(d));
        d.match = r->match;
        if ((d.page == Page::Device || d.page == Page::Match) && !Painter::has_device(d)) { d.page = Page::Lights; d.in_scene = false; }
        if (d.page == Page::SceneEdit && std::none_of(d.scenes.begin(), d.scenes.end(), [&](auto& c) { return c.id == d.editing; })) d.page = Page::Scenes;
        s.sync_color();
        if (s.flyout && named) { s.edit_scene(d.scene); s.type(); }
        if (s.flyout) s.size_flyout();
        s.redraw();
        return 0;
      }
      case WM_GAMES: {
        std::unique_ptr<Games::Reply> r(reinterpret_cast<Games::Reply*>(lp));
        trace("games %ls online %d refused %d total %d error %lu", r->op.c_str(), r->online, r->refused, r->total, r->error);
        if (r->op == L"list" || r->op == L"now") s.games_asked = false;
        auto g = s.games();
        if (!g) return 0;
        if (r->op == L"open") { if (!r->online) luma::start(g->app); return 0; }
        if (r->op == L"launch" && r->error == ERROR_FILE_NOT_FOUND && !r->key.empty()) { s.wake_nexus(r->key); return 0; } // It was just closed.
        if (r->op == L"launch") { if (!r->online || r->refused) s.notice(L"The game did not start", r->online ? L"Open Nexus and try again" : L"Nexus is not running"); return 0; }
        if (r->refused) { g->missed = 0; return 0; } // Busy, or still starting: what is shown stays.
        if (!r->online) {
          // One missed answer says little. Only after the third in a row does Nexus count as closed, and the games stay.
          if (++g->missed < 3 && g->online) return 0;
          g->online = g->busy = false; g->now = {};
          g->note = g->items.empty() ? L"" : L"Nexus is closed";
        } else {
          g->missed = 0;
          bool fresh = r->now.name != g->now.name;
          if (r->op == L"now" && !g->online) s.ask_games(L"list"); // Nexus was just started.
          if (r->op == L"list") {
            if (!s.smoke && !r->items.empty() && r->text != s.games_text) store(s.folder + L"\\games.json", s.games_text = r->text);
            g->items = std::move(r->items); g->note = std::to_wstring(r->total) + (r->total == 1 ? L" game" : L" games");
          } else if (!fresh) r->now.cover = g->now.cover; // Only the list brings pictures.
          g->online = true; g->now = std::move(r->now); g->busy = !g->now.name.empty();
        }
        trace("games shown %d online %d", int(g->items.size()), g->online);
        if (s.flyout && Painter::is_games(s.model) && s.model.page == Page::Plugin) s.size_flyout();
        s.redraw();
        return 0;
      }
      case WM_TRAY: if (s.carried.empty()) s.read_tray(); return 0;
      case WM_GLIDE: s.glides.frame(); return 0;
      case WM_DISPLAYCHANGE: s.switching = true; SetTimer(w, TimerRebuild, 500, nullptr); if (s.takeover) SetTimer(w, TimerSetup, AfterSwitch, nullptr); return 0;
      case WM_TIMER:
        if (wp == TimerRebuild) {
          // A switch, for example from the desk to a TV, comes in steps and the scale last. Look again until nothing changes any more.
          if (auto now = Shell::layout(); s.switching && (now.empty() || now != s.screens)) { s.screens = now; return 0; }
          KillTimer(w, TimerRebuild);
          trace("screens %s", winrt::to_string(Shell::layout()).c_str());
          s.close_flyout();
          s.hide_popup();
          if (s.search->wnd) s.search->close();
          if (s.takeover) NativeTaskbar::hide();
          s.build();
          SetTimer(w, TimerApps, 120, nullptr); // Also looks whether a fullscreen program covers the new bars.
          return 0;
        }
        if (wp == TimerSetup) { s.settled(); return 0; }
        if (wp == TimerCover) { KillTimer(w, wp); s.cover(); return 0; }
        if (wp == TimerApps) { KillTimer(w, TimerApps); s.refresh_apps(); s.cover(); return 0; }
        if (wp == TimerExplorer) { // Only at sign-in, until Explorer shows its taskbar.
          HWND now = NativeTaskbar::native();
          if (now && IsWindowVisible(now)) s.arrived();
          else if (++s.looked == 2000) SetTimer(w, TimerExplorer, 1000, nullptr); // Half a minute: no hurry any more.
          return 0;
        }
        if (wp == TimerDock) { KillTimer(w, wp); if (s.dock) s.dock->settle(); return 0; }
        if (wp == TimerStart && s.waiting) { // Windows lets nothing in front of its Start until that has closed.
          if (windows_start(GetForegroundWindow()) && GetTickCount64() - s.waiting < 800) return 0;
          KillTimer(w, wp);
          s.waiting = 0;
          if (!s.search->wnd) s.search->toggle(true);
          return 0;
        }
        if (wp == TimerStart) { // Once the keys that opened it are up again, or they would mix with the shortcut.
          for (int k : {VK_LWIN, VK_RWIN, VK_CONTROL, VK_SHIFT, VK_MENU, VK_ESCAPE}) if (GetAsyncKeyState(k) < 0) return 0;
          KillTimer(w, wp);
          if (s.search->wnd || !windows_start(GetForegroundWindow())) return 0;
          s.replaced = GetTickCount64();
          trace("windows start");
          WinKey::open_start();
          return 0;
        }
        if (wp == TimerTray) { KillTimer(w, wp); if (s.tray) { s.announced = GetTickCount64(); s.tray->announce(); } return 0; }
        if (wp == TimerPopup) { s.hide_popup(); return 0; }
        if (wp == TimerVolume) { KillTimer(w, wp); if (s.popup && !s.wide) s.show_volume(); return 0; }
        if (wp == TimerLive) { KillTimer(w, TimerLive); if (!s.live.empty()) s.ask(std::exchange(s.live, L"")); return 0; }
        if (wp == TimerTick) {
          if (s.agenda) s.remind();
          s.steady();
          if (!s.model.audio && s.ticks < 30) s.audio->open(); // WM_AUDIO brings the answer.
          // While its menu is open: every ten seconds, and every two while Nexus is away or still looks for games.
          if (auto g = s.games(); g && s.flyout && s.model.page == Page::Plugin && Painter::is_games(s.model) && (g->items.empty() || !g->online || g->missed || ++s.games_ticks % 5 == 0)) s.ask_games(L"list");
          if (s.flyout && s.model.page == Page::Activity) s.ask_activity();
          else if (!s.smoke && ++s.quiet % 30 == 0) ActivityFeed::ask(w, true);
          bool visible = std::any_of(s.bars.begin(), s.bars.end(), [](auto& b) { return !b->covered; });
          if (!visible) return 0; // Nothing to update behind a fullscreen game.
          if (!s.smoke && (s.ticks % 5 == 0 || (s.flyout && s.model.page == Page::Notes))) Notes::read(w);
          if (s.dock && !s.dock->away) s.dock->settle();
          if (++s.ticks % 15 == 0) ask_bluetooth(w);
          if (s.ticks % 15 == 0 && !s.flyout) Games::find(w);
          if (s.ticks % 15 == 0) s.ask_games(L"now"); // For the dot on the bar.
          // Lights can be changed elsewhere: look often while the panel is open, rarely otherwise.
          if (!s.asking && (s.flyout || s.ticks % 15 == 0)) s.ask(s.flyout && s.model.page == Page::Setup ? Lights::make(L"setup", s.model.fx.id) : Lights::make(L"list"));
          auto cpu = percent(s.model.cpu), mem = percent(s.model.memory);
          int bat = s.model.battery;
          s.load.read(s.model);
          if (s.model.playing) s.model.song_at = (std::min)(s.model.song_length, s.song_at + (now_ms() - s.song_since) / 1000);
          bool failed = s.model.weather.state == Weather::Failed;
          if (!s.place.name.empty() && s.model.weather.state != Weather::Unknown && s.ticks % (failed ? 60 : 900) == 0) s.ask_weather(s.place); // Every half hour, after a failure every two minutes.
          if (s.clock() | (cpu != percent(s.model.cpu)) | (mem != percent(s.model.memory)) | (bat != s.model.battery) | s.graphs()) s.redraw();
        }
        return 0;
      case WM_ACTIVITY:
        if (wp) {
          s.model.activity.granted = wp == 1;
          s.notice(wp == 1 ? L"Frame rates allowed" : L"Nothing was changed", wp == 1 ? L"Sign out of Windows once" : L"Frame rates stay off");
        } else { std::unique_ptr<ActivityFeed::Reply> r(reinterpret_cast<ActivityFeed::Reply*>(lp)); if (r) s.take_activity(*r); }
        return 0;
      case WM_OPEN:
        if (wp == 20) { s.notice(L"Luma was updated", L"You have the newest version"); return 0; }
        if (wp == 21) { s.notice(L"Luma is up to date", L"You have the newest version"); return 0; }
        if (wp == 22) { s.notice(L"Luma was not updated", L"The version you have stays"); return 0; }
        if (wp == 23) { Shell::restart_explorer(); return 0; }
        if (wp == 24) { s.notice(L"Windows Firewall", L"The lights may answer now"); return 0; }
        if (wp == 25) { s.notice(L"Windows Firewall", L"Nothing was changed"); return 0; }
        if (wp == 26) { s.notice(L"Displays: that did not work", L"See Displays in Luma's settings"); return 0; }
        if (wp == 2 || wp == 3) { s.search->toggle(wp == 3); return 0; }
        for (auto& b : s.bars) if (b->primary) {
          if (wp == 10) { // The light settings. Asked for again they stay open.
            if (!s.flyout) s.toggle_flyout(*b, Page::Lights);
            s.open_setup(L"main");
            break;
          }
          s.toggle_flyout(*b, wp == 1 ? Page::Lights : wp == 4 ? Page::Notes : wp == 5 ? Page::Calendar : wp == 6 ? Page::Downloads : wp == 7 ? Page::Plugin : wp == 8 ? Page::Tray : wp == 9 ? Page::Activity : wp == 11 ? Page::Settings : Page::Overview);
          break;
        }
        return 0;
      case WM_CLOSE: s.updating = wp == NativeTaskbar::Updating; PostQuitMessage(int(wp)); return 0;
      case WM_ENDSESSION: if (wp) { s.tray.reset(); s.bars.clear(); s.dock.reset(); } return 0; // The Windows taskbar stays hidden for the next sign-in.
    }
    return DefWindowProcW(w, m, wp, lp);
  }
};

// Is this monitor taken by a fullscreen window? The window in front decides for its own monitor, the topmost app
// window for every other one. Windows tells an appbar too, but not reliably, and never what was there before the bar.
bool Shell::full(HMONITOR mon) {
  MONITORINFO i{sizeof i};
  if (smoke || !GetMonitorInfoW(mon, &i)) return false;
  struct Look { HMONITOR mon; RECT m; bool full; } look{mon, i.rcMonitor, false};
  static auto fills = [](HWND w, RECT const& m) {
    RECT r{};
    if (!GetWindowRect(w, &r)) return false;
    // A maximized window reaches over the edges with its frame while no space is reserved for the bar. That is not fullscreen.
    if (IsZoomed(w) && (GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION && r.left < m.left && r.top < m.top) return false;
    return r.left <= m.left + 2 && r.top <= m.top + 2 && r.right >= m.right - 2 && r.bottom >= m.bottom - 2; // Some leave a row free.
  };
  static auto ours = [](HWND w) { DWORD pid = 0; return !GetWindowThreadProcessId(w, &pid) || pid == GetCurrentProcessId(); };
  static auto desktop = [](wchar_t const* c) { return !wcscmp(c, L"Progman") || !wcscmp(c, L"WorkerW"); };
  HWND f = GetForegroundWindow();
  wchar_t c[64]{};
  RECT r{};
  DWORD cloaked = 0;
  if (f) { GetClassNameW(f, c, 64); GetWindowRect(f, &r); DwmGetWindowAttribute(f, DWMWA_CLOAKED, &cloaked, sizeof cloaked); }
  bool shell_part = desktop(c);
  for (auto part : {L"Windows.UI.Core.CoreWindow", L"XamlExplorerHostIslandWindow", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) shell_part |= !wcscmp(c, part);
  if (f && !shell_part && !cloaked && !ours(f) && IsWindowVisible(f) && !IsIconic(f) && r.right - r.left > 1 && r.bottom - r.top > 1 &&
      MonitorFromWindow(f, MONITOR_DEFAULTTONEAREST) == mon) return fills(f, i.rcMonitor);
  EnumWindows([](HWND w, LPARAM p) -> BOOL { // From the top down.
    auto& l = *reinterpret_cast<Look*>(p);
    wchar_t c[64]{};
    GetClassNameW(w, c, 64);
    if (desktop(c) && IsWindowVisible(w)) return FALSE; // "Show desktop" puts it above the windows.
    if (ours(w) || IsIconic(w) || !Apps::on_taskbar(w) || MonitorFromWindow(w, MONITOR_DEFAULTTONULL) != l.mon) return TRUE;
    l.full = fills(w, l.m);
    return FALSE;
  }, LPARAM(&look));
  return look.full;
}
void Shell::cover() {
  if (smoke) return;
  for (auto& b : bars) if (bool on = full(b->monitor); on != b->covered) b->cover(on);
  if (dock) if (bool on = full(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY)); on != dock->covered) dock->cover(on);
}
// Every two seconds: puts right what a switch of screens or a restart of Explorer left behind without telling.
void Shell::steady() {
  if (smoke || switching) return;
  if (explorer && takeover) NativeTaskbar::keep_hidden();
  for (auto& b : bars) if (b->reserved && b->lost()) { // A new Explorer forgets the space when it was asked too early.
    trace("bar lost its space");
    APPBARDATA a{sizeof a, b->wnd};
    SHAppBarMessage(ABM_REMOVE, &a);
    b->reserved = false;
  }
  for (auto& b : bars) if (!b->reserved && explorer) { b->reserve(); if (b->reserved) b->place(); }
  if (dock) dock->reserve();
  cover();
  auto sunk = [](HWND w) { return !(GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST); };
  for (auto& b : bars) if (!b->under() && sunk(b->wnd)) { trace("bar was sunk"); b->raise(); }
  if (dock && !dock->under() && sunk(dock->wnd)) { trace("dock was sunk"); dock->place(); }
}
void Shell::peek(bool on) {
  if (std::exchange(peeking, on) == on) return;
  for (auto& b : bars) if (b->covered) b->raise();
  if (dock && dock->covered) dock->place();
}
void Search::toggle(bool start, Bar* side, bool ai) {
  if (wnd) { bool same = query.start == start && query.ai == ai; close(); if (same) return; }
  else if ((start && was_start || ai && was_ai) && GetTickCount64() - closed < 200) return; // This click is what just dismissed it.
  double began = now_ms();
  shell.close_flyout("search");
  POINT p{};
  docked = start && shell.dock && !side;
  if (!shell.smoke && !docked) GetCursorPos(&p);
  MONITORINFO i{sizeof i};
  GetMonitorInfoW(side ? side->monitor : MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY), &i);
  shell.glides.clear();
  view = {}; query = {}; query.start = start; query.ai = ai; asked = false;
  wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED, SearchClass, start ? L"Luma start" : L"Luma search", WS_POPUP,
    i.rcMonitor.left, i.rcMonitor.top + (i.rcMonitor.bottom - i.rcMonitor.top) / 5 - (shell.smoke ? 30000 : 0), 1, 1, nullptr, nullptr, shell.inst, nullptr);
  if (!wnd) return;
  SetWindowLongPtrW(wnd, GWLP_USERDATA, LONG_PTR(this));
  int dpi = GetDpiForWindow(wnd), w = MulDiv(int(Painter::search_width(query) + 2 * Painter::Glass), dpi, 96), h = MulDiv(int(Painter::search_height(query) + 2 * Painter::Glass), dpi, 96);
  RECT r;
  GetWindowRect(wnd, &r);
  int left = (i.rcMonitor.left + i.rcMonitor.right - w) / 2;
  if (start && !shell.smoke) { // Above the dock, or under the bar's button where there is no dock.
    if (docked) r.top = i.rcMonitor.bottom - MulDiv(int(DockHeight + 2 * DockGap), dpi, 96) - h;
    else {
      r.top = i.rcMonitor.top + MulDiv(int(BarHeight + 8), dpi, 96);
      for (auto& b : shell.bars) if (side ? b.get() == side : b->primary) for (auto& hit : b->view.hits) if (hit.act == Act::Launcher) left = i.rcMonitor.left + MulDiv(int(hit.rect.left), dpi, 96);
    }
  }
  SetWindowPos(wnd, nullptr, left, r.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
  surface = std::make_unique<Surface>(shell.graphics, wnd, shell.theme);
  shell.sheet(wnd, *surface);
  if (start && !shell.smoke) { home(); auto left = StartRows; for (auto* l : {&query.pins, &query.all}) for (auto& f : *l) if (left-- > 0) finder.dress_ready(f); }
  paint();
  trace("start drawn after %.0f ms", now_ms() - began);
  shell.glides.start(wnd, docked ? 30 : -22, 0, shell.theme.motion + 60, false, true);
  ShowWindow(wnd, shell.smoke ? SW_SHOWNOACTIVATE : SW_SHOW);
  bool front = shell.smoke || SetForegroundWindow(wnd);
  trace("search opened, start %d foreground %d", start, front);
  if (start && !side) shell.peek(true); // From another monitor a fullscreen program stays in front.
  if (docked) shell.dock->show();
  if (!shell.smoke) SetTimer(wnd, TimerFresh, 600, nullptr);
  if (start) SetTimer(wnd, TimerIcons, shell.smoke ? 1 : shell.theme.motion + 100, nullptr); // Missing icons follow once it stands still.
  else finder.load(); // After the window is up, so opening feels instant. Typed keys wait in the queue meanwhile.
}
void Search::close() {
  if (!wnd) return;
  trace("search closed");
  finder.cancel();
  closed = GetTickCount64(); was_start = query.start; was_ai = query.ai;
  auto w = std::exchange(wnd, nullptr);
  shell.leave(w, std::move(surface), docked ? 22 : -16);
  if (was_start) shell.peek(false);
  if (shell.dock) SetTimer(shell.hub, TimerDock, 300, nullptr);
}
// Fills Start's home page: pinned, every app, recent files.
void Search::home() {
  finder.load();
  query.all = finder.every();
  if (!shell.smoke) query.recent = finder.latest_files;
  wchar_t name[256]{};
  DWORD n = 256;
  if (GetUserNameW(name, &n)) query.user = name;
  query.pins.clear();
  auto text = shell.folder.empty() ? std::string() : slurp(shell.folder + L"\\start.txt");
  std::istringstream lines(text);
  for (std::string l; std::getline(lines, l);) for (auto& a : query.all) if (a.target == std::wstring(winrt::to_hstring(l))) { query.pins.push_back(a); break; }
  if (text.empty()) query.pins = finder.usual();
  query.pick = -1;
}
void Search::save_pins() {
  std::string out = "\n"; // Never empty, so removing the last pin does not bring the usual ones back.
  for (auto& p : query.pins) out += winrt::to_string(p.target) + "\n";
  if (!shell.folder.empty()) store(shell.folder + L"\\start.txt", out);
}
void Search::session(Act a) {
  bool asks = a == Act::Restart || a == Act::Shutdown || a == Act::SignOut;
  if (asks && query.confirm != a) { query.confirm = a; InvalidateRect(wnd, nullptr, FALSE); return; }
  close();
  if (a == Act::Lock) LockWorkStation();
  if (a == Act::Sleep) SetSuspendState(FALSE, FALSE, FALSE);
  if (a == Act::SignOut) ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_FLAG_PLANNED);
  if (a == Act::Restart) Shell::shutdown(EWX_REBOOT);
  if (a == Act::Shutdown) Shell::shutdown(EWX_POWEROFF);
}
void Search::menu(Found const& f, POINT at) {
  Found it = f;
  if (it.target.rfind(L"shell:AppsFolder", 0)) return;
  auto pinned = [&] { return std::find_if(query.pins.begin(), query.pins.end(), [&](auto& p) { return p.target == it.target; }); };
  bool has = pinned() != query.pins.end();
  HMENU m = CreatePopupMenu();
  AppendMenuW(m, MF_STRING, 1, L"Open");
  AppendMenuW(m, MF_STRING, 2, L"Run as administrator");
  AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m, MF_STRING | (!has && query.pins.size() >= 16 ? MF_GRAYED : 0), 3, has ? L"Unpin from Start" : L"Pin to Start");
  App app = shell.apps.from_start(it.name, it.target);
  auto on_dock = [&] { return std::find_if(shell.model.apps.begin(), shell.model.apps.end(), [&](App& a) { return Apps::same(a, app.id, app.path) || a.launch == app.launch; }); };
  bool kept = on_dock() != shell.model.apps.end() && on_dock()->pinned;
  if (shell.dock) AppendMenuW(m, MF_STRING, 4, kept ? L"Remove from taskbar" : L"Add to taskbar");
  int pick = shell.popup_menu(m, wnd, at, 0, [&](UINT id, std::wstring const&) -> wchar_t { return id == 1 ? 0xE8A7 : id == 2 ? 0xE7EF : (id == 3 ? has : kept) ? 0xE77A : 0xE718; });
  DestroyMenu(m);
  if (!wnd) return;
  if (pick == 1 || pick == 2) { close(); luma::start(it.target, L"", SW_SHOWNORMAL, pick == 2 ? L"runas" : L"open"); }
  if (pick == 4) {
    auto a = on_dock();
    if (kept) a->pinned = false; else if (a != shell.model.apps.end()) a->pinned = true; else shell.model.apps.push_back(app);
    shell.save_dock(); shell.refresh_apps();
  }
  if (pick == 3) { if (has) query.pins.erase(pinned()); else query.pins.push_back(it); save_pins(); SetTimer(wnd, TimerIcons, 1, nullptr); InvalidateRect(wnd, nullptr, FALSE); }
}
void Search::ask() {
  if (!wnd) return;
  KillTimer(wnd, TimerFiles); KillTimer(wnd, TimerAsk);
  finder.cancel(); request = 0;
  query.found.clear(); query.pick = -1; query.scroll = 0;
  query.ask = {}; query.ask.state = Ask::Thinking; query.ask.message = L"Writing a command\x2026 The first one after a break has to load the model.";
  AskFeed::send(wnd, ++serial, AskFeed::Question, query.text);
  size();
}
void Search::go() {
  auto& a = query.ask;
  switch (a.state) {
    case Ask::Offer: a.state = Ask::Fetching; a.message = L"Starting the download\x2026"; AskFeed::send(wnd, ++serial, AskFeed::Install); break;
    case Ask::Review:
      if (GetTickCount64() - a.since < 500) return; // An Enter meant for something else.
      if (!a.site.empty()) AllowSetForegroundWindow(ASFW_ANY); // The browser comes to the front.
      a.state = Ask::Running; a.warning.clear(); a.message = L"Running\x2026"; AskFeed::send(wnd, ++serial, AskFeed::Run, a.whole, true); break;
    case Ask::Failed: ask(); return;
    case Ask::Done: if (a.files) open(query.pick, GetKeyState(VK_CONTROL) < 0); return;
    default: return;
  }
  size();
}
void Search::answered(AskFeed::Reply const& r) {
  using namespace winrt::Windows::Data::Json;
  auto& a = query.ask;
  auto d = r.data ? r.data : JsonObject();
  auto word = [&](wchar_t const* k) { auto v = d.TryLookup(k); return v && v.ValueType() == JsonValueType::String ? std::wstring(v.GetString()) : std::wstring(); };
  auto words = [&](wchar_t const* k) { std::wstring s; if (d.HasKey(k)) for (auto v : d.GetNamedArray(k)) s += (s.empty() ? L"" : L", ") + std::wstring(v.GetString()); return s; };
  auto fail = [&](std::wstring const& why) { a.state = Ask::Failed; a.message = why; };
  auto error = word(L"error");
  if (r.code < 200 || r.code > 299) {
    if (error == L"not_installed") AskFeed::send(wnd, serial, AskFeed::Status);
    else { fail(AskFeed::trouble(r.code, error, r.kind == AskFeed::Run && !a.safe)); size(); }
    return;
  }
  if (r.kind == AskFeed::Status || r.kind == AskFeed::Install) {
    double all = d.GetNamedNumber(L"size", 0), have = d.GetNamedNumber(L"have", 0);
    if (d.GetNamedBoolean(L"installed", false)) { ask(); return; }
    if (d.GetNamedBoolean(L"downloading", false)) {
      a.state = Ask::Fetching; a.note = L"Downloading the model";
      a.share = all > 0 ? float((std::min)(1., have / all)) : 0;
      a.message = (have >= all ? std::wstring(L"Checking the file") : bytes(have) + L" of " + bytes(all)) + L". It goes on when you close this.";
      SetTimer(wnd, TimerAsk, 1000, nullptr);
    } else {
      a.state = Ask::Offer;
      a.note = error.empty() ? L"Luma AI needs a language model on this PC" : error == L"wrong_file" ? L"The file did not arrive as expected" : L"The download stopped";
      a.message = L"One download of " + bytes(all) + L". It runs on this PC and asks before anything goes online.";
    }
    size();
    return;
  }
  if (r.kind == AskFeed::Question) {
    a.whole = word(L"command"); a.note = word(L"note");
    if (a.whole.empty()) { fail(error.empty() ? L"No command fits. Try other words." : AskFeed::trouble(r.code, error, false)); size(); return; }
    a.command = AskFeed::wrap(a.whole);
    a.safe = d.GetNamedBoolean(L"safe", false);
    if (a.safe) { a.state = Ask::Running; a.message = L"Running\x2026 This one only reads."; AskFeed::send(wnd, serial, AskFeed::Run, a.whole, false); }
    else {
      a.state = Ask::Review; a.since = GetTickCount64();
      if (!d.GetNamedBoolean(L"undo", false)) a.warning = L"Luma cannot undo this: " + words(L"unsure");
      a.site = word(L"opens");
      a.message = !a.site.empty() ? L"Opens " + a.site + L" in your browser. Your words go there." : a.warning.empty() ? L"Deleted files go to the Recycle Bin, overwritten ones are kept." : L"Read it before you run it.";
      if (a.command.size() >= 12) { a.command = AskFeed::wrap(a.whole, 86, 30); } // Never a yes to something that is cut off.
    }
    size();
    return;
  }
  a.state = Ask::Done; a.files = false; a.text.clear(); a.warning.clear();
  query.found.clear(); query.scroll = 0;
  query.found = AskFeed::files(d);
  a.files = !query.found.empty(); query.pick = a.files ? 0 : -1;
  a.text = AskFeed::wrap(word(L"text"), 86, a.files ? 4 : 400);
  if (a.text.size() == 1 && a.text[0].empty()) a.text.clear();
  int count = int(d.GetNamedNumber(L"count", 0)), deleted = int(d.GetNamedNumber(L"deleted", 0)), kept = int(d.GetNamedNumber(L"kept", 0));
  auto errors = d.GetNamedArray(L"errors");
  a.message = count ? std::to_wstring(count) + (count == 1 ? L" result" : L" results") + (count > 100 ? L", the first 100 shown" : L"") : a.text.empty() ? a.safe ? L"Nothing found." : errors.Size() ? L"Not everything worked." : L"Done." : L"";
  if (deleted) a.message += (a.message.empty() ? L"" : L" ") + std::to_wstring(deleted) + L" in the Recycle Bin.";
  if (kept) a.kept = word(L"keep");
  if (errors.Size() && (!a.safe || (!a.files && a.text.empty()))) a.warning = AskFeed::wrap(std::wstring(errors.GetStringAt(0)), 200, 1)[0];
  size();
}
void Search::changed() {
  if (query.ask.state) { query.ask = {}; serial++; KillTimer(wnd, TimerAsk); }
  query.pick = query.start && query.text.empty() ? -1 : 0; query.scroll = 0; query.confirm = Act::None;
  if (query.ai) { query.found.clear(); size(); return; }
  query.found = query.text.empty() ? std::vector<Found>{} : finder.quick(query.text);
  finder.cancel();
  SetTimer(wnd, TimerFiles, 120, nullptr);
  size();
}
void Search::size() {
  RECT r;
  GetWindowRect(wnd, &r);
  view.hover = view.last = -1;
  if (query.start) { InvalidateRect(wnd, nullptr, FALSE); return; }
  SetWindowPos(wnd, nullptr, 0, 0, r.right - r.left, MulDiv(int(Painter::search_height(query) + 2 * Painter::Glass), GetDpiForWindow(wnd), 96), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  InvalidateRect(wnd, nullptr, FALSE);
}
void Search::paint() {
  RECT r;
  GetClientRect(wnd, &r);
  shell.animate(view, wnd);
  surface->draw(r.right, r.bottom, GetDpiForWindow(wnd), [&](Canvas& c) { Painter(c, view).search(query); });
}
void Search::open(int i, bool folder) {
  auto& all = query.start ? query.list() : query.found;
  if (query.ai && !query.ask.state) { if (query.text.find_first_not_of(L' ') != std::wstring::npos) ask(); return; }
  if (i < 0 || i >= int(all.size())) return;
  auto f = all[i];
  if (f.target == AskLuma) {
    if (query.start) { auto text = query.text; close(); toggle(); query.text = text; }
    ask();
    return;
  }
  close();
  if (f.target == LumaSettings || f.target == PairedDevices || f.target == DisplayProfiles || f.target == ServerSettings || f.target == RuleSettings) {
    shell.act({{}, Act::LumaSettings});
    if (f.target != LumaSettings && shell.flyout && shell.model.page == Page::Settings) shell.open_setup(f.target == PairedDevices ? L"devices" : f.target == ServerSettings ? L"server" : f.target == RuleSettings ? L"rules" : L"displays");
    return;
  }
  if (f.target == ShowActivity) { shell.act({{}, Act::Activity}); return; }
  if (f.target == UpdateLuma) { shell.update(); return; }
  if (folder && f.file) luma::start(L"explorer.exe", L"/select,\"" + f.target + L"\"");
  else luma::start(f.target);
}
LRESULT CALLBACK Search::proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  auto s = reinterpret_cast<Search*>(GetWindowLongPtrW(w, GWLP_USERDATA));
  if (m == WM_FOUND) { // Owned here even when the window is on its way out.
    std::unique_ptr<std::vector<Found>> r(reinterpret_cast<std::vector<Found>*>(lp));
    if (s && s->wnd == w && int(wp) == s->request) {
      auto& all = s->query.found;
      std::erase_if(all, [](auto& f) { return f.file; });
      auto last = !all.empty() && all.size() > 1 && all.back().target == AskLuma ? all.end() - 1 : all.end(); // After two words, asking stays last.
      for (auto& f : *r) if (all.size() < 9) last = all.insert(last, f) + 1;
      s->query.pick = std::clamp(s->query.pick, 0, (std::max)(0, int(all.size()) - 1));
      s->size();
    }
    return 0;
  }
  if (m == WM_ASK) {
    std::unique_ptr<AskFeed::Reply> r(reinterpret_cast<AskFeed::Reply*>(lp));
    if (s && s->wnd == w && r->serial == s->serial && s->query.ask.state) {
      try { s->answered(*r); } catch (winrt::hresult_error const&) { s->query.ask.state = Ask::Failed; s->query.ask.message = L"Luma Core answered something unexpected."; s->size(); }
    }
    return 0;
  }
  if (!s || s->wnd != w) return DefWindowProcW(w, m, wp, lp);
  if (LRESULT r = 0; s->shell.skin && s->shell.skin->message(w, m, wp, lp, &r)) return r;
  auto& q = s->query;
  int n = int(q.start ? q.list().size() : q.found.size());
  switch (m) {
    case WM_PAINT: ValidateRect(w, nullptr); s->paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_NCACTIVATE: return DefWindowProcW(w, m, TRUE, -1);
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE && !s->shell.smoke) s->close(); return 0;
    case WM_MOUSELEAVE: Shell::hover(s->view, w, -1, true); return 0;
    case WM_MOUSEMOVE: Shell::hover(s->view, w, Shell::find(s->view, w, lp)); return 0;
    case WM_LBUTTONUP: { int i = Shell::find(s->view, w, lp);
      if (i < 0) return 0;
      auto h = s->view.hits[i];
      switch (h.act) {
        case Act::AskGo: s->go(); break;
        case Act::AskKept: { auto t = q.ask.kept; s->close(); luma::start(t); break; }
        case Act::StartTab: q.tab = h.arg; q.scroll = 0; q.pick = -1; SetTimer(w, TimerIcons, 1, nullptr); InvalidateRect(w, nullptr, FALSE); break;
        case Act::StartPin: if (h.arg < int(q.pins.size())) { auto t = q.pins[h.arg].target; s->close(); luma::start(t); } break;
        case Act::Folder: { auto t = h.arg == 3 ? std::wstring(L"ms-settings:") : known(h.arg == 0 ? FOLDERID_Documents : h.arg == 1 ? FOLDERID_Downloads : FOLDERID_Pictures); s->close(); luma::start(t); break; }
        case Act::Shutdown: case Act::Restart: case Act::Lock: case Act::Sleep: case Act::SignOut: s->session(h.act); break;
        default: s->open(h.arg, wp & MK_CONTROL);
      }
      return 0;
    }
    case WM_RBUTTONUP: {
      int i = Shell::find(s->view, w, lp);
      if (i < 0) return 0;
      auto h = s->view.hits[i];
      POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ClientToScreen(w, &p);
      if (h.act == Act::StartPin && h.arg < int(q.pins.size())) s->menu(q.pins[h.arg], p);
      else if ((h.act == Act::StartItem || h.act == Act::Result) && h.arg < n) s->menu(q.start ? q.list()[h.arg] : q.found[h.arg], p);
      return 0;
    }
    case WM_MOUSEWHEEL: if (q.start) {
      int to = std::clamp(q.scroll - GET_WHEEL_DELTA_WPARAM(wp) / 40, 0, (std::max)(0, n - StartRows));
      if (to != q.scroll) { q.scroll = to; s->view.hover = s->view.last = -1; SetTimer(w, TimerIcons, 1, nullptr); InvalidateRect(w, nullptr, FALSE); }
    } else if (q.ask.state == Ask::Done) {
      int most = q.ask.files ? int(q.found.size()) - Painter::AskRows : int(q.ask.text.size()) - Painter::AskLines;
      int to = std::clamp(q.scroll - GET_WHEEL_DELTA_WPARAM(wp) / 40, 0, (std::max)(0, most));
      if (to != q.scroll) { q.scroll = to; s->view.hover = s->view.last = -1; InvalidateRect(w, nullptr, FALSE); }
    }
    return 0;
    case WM_TIMER:
      if (wp == TimerFresh) { // Newly installed apps and recent files show up while it is open.
        if (!std::exchange(s->asked, true)) { s->finder.refresh(); return 0; }
        if (!s->finder.take()) return 0;
        KillTimer(w, wp);
        if (q.start && q.text.empty() && !q.scroll && q.confirm == Act::None) { s->home(); SetTimer(w, TimerIcons, 1, nullptr); }
        return 0;
      }
      if (wp == TimerIcons) {
        KillTimer(w, TimerIcons);
        if (q.all.empty()) s->home();
        // A few at a time, so typing and drawing stay smooth.
        int left = 4;
        auto dress = [&](Found& f) { if (left && !f.icon && !f.glyph && s->finder.dress(f)) { left--; if (!f.icon && !f.glyph) f.glyph = Apps::any(); } };
        for (auto& f : q.pins) dress(f);
        auto& all = q.list();
        for (int i = q.scroll; i < (std::min)(int(all.size()), q.scroll + StartRows); i++) dress(all[i]);
        if (!left) SetTimer(w, TimerIcons, 1, nullptr);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
      }
      if (wp == TimerAsk) { KillTimer(w, wp); AskFeed::send(w, s->serial, AskFeed::Status); return 0; }
      KillTimer(w, TimerFiles); s->request = s->finder.files(w, q.text); return 0;
    case WM_CHAR:
      if (wp == VK_BACK) { if (q.text.empty()) return 0; q.text.pop_back(); }
      else if (wp == 127) q.text.clear(); // Ctrl+Backspace
      else if (wp >= 32 && q.text.size() < 300) q.text += wchar_t(wp);
      else return 0;
      s->changed();
      return 0;
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE && q.ask.state && q.ask.state != Ask::Running) { s->changed(); return 0; } // Back to the list first.
      if (wp == VK_ESCAPE) { s->close(); return 0; }
      if (wp == VK_RETURN && q.ask.state) { if (!(lp & 1 << 30)) s->go(); return 0; } // Holding Enter must not say yes to what comes up.
      if (wp == VK_RETURN && q.ai) { if (!(lp & 1 << 30)) s->open(0, false); return 0; }
      if (wp == VK_RETURN) { s->open(q.pick, GetKeyState(VK_CONTROL) < 0); return 0; }
      if (wp == VK_F4 || (q.start && q.pick < 0 && (wp == VK_LEFT || wp == VK_RIGHT))) return 0;
      if (n && (wp == VK_DOWN || wp == VK_TAB)) q.pick = (q.pick + 1) % n;
      else if (n && wp == VK_UP) q.pick = q.pick < 0 ? n - 1 : (q.pick + n - 1) % n;
      else return 0;
      if (q.start) {
        int to = std::clamp(q.scroll, (std::max)(0, q.pick - StartRows + 1), q.pick);
        if (to != q.scroll) { q.scroll = to; SetTimer(w, TimerIcons, 1, nullptr); }
      } else if (q.ask.state) q.scroll = std::clamp(q.scroll, (std::max)(0, q.pick - Painter::AskRows + 1), q.pick);
      InvalidateRect(w, nullptr, FALSE);
      return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}

Bar::~Bar() {
  if (!wnd) return;
  if (reserved) { APPBARDATA a{sizeof a, wnd}; SHAppBarMessage(ABM_REMOVE, &a); }
  SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
  surface.reset();
  DestroyWindow(wnd);
}
void Bar::create() {
  MONITORINFO i{sizeof i};
  GetMonitorInfoW(monitor, &i);
  auto r = i.rcMonitor;
  if (shell.smoke) OffsetRect(&r, 0, -30000);
  wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, BarClass, L"Luma top bar",
    WS_POPUP, r.left, r.top, r.right - r.left, 1, nullptr, nullptr, shell.inst, nullptr);
  winrt::check_pointer(wnd);
  SetWindowLongPtrW(wnd, GWLP_USERDATA, LONG_PTR(this));
  if (transparency()) material(wnd, shell.theme, false);
  surface = std::make_unique<Surface>(shell.graphics, wnd, shell.theme);
  reserve();
  place();
  ShowWindow(wnd, SW_SHOWNOACTIVATE);
}
// Asks Explorer for the space at the top. Without Explorer the bar lies there unreserved.
void Bar::reserve() {
  if (!wnd || reserved || shell.smoke || !shell.explorer) return;
  APPBARDATA a{sizeof a, wnd, WM_APPBAR};
  reserved = SHAppBarMessage(ABM_NEW, &a) != 0;
}
// Programs may use the bar's place although it is reserved. Given up after a few tries, until the bars are built again.
bool Bar::lost() {
  MONITORINFO i{sizeof i};
  RECT r;
  if (tries >= 5 || !GetMonitorInfoW(monitor, &i) || !GetWindowRect(wnd, &r) || i.rcWork.top >= r.bottom) return false;
  return ++tries > 0;
}
bool Bar::under() const { return covered && !shell.peeking; } // Behind a fullscreen window.
void Bar::raise() {
  SetWindowPos(wnd, under() ? HWND_BOTTOM : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  if (!under()) InvalidateRect(wnd, nullptr, FALSE);
}
void Bar::cover(bool on) {
  trace("bar covered %d", on);
  covered = on;
  raise();
}
void Bar::place() {
  if (placing || !wnd || shell.switching) return; // Its monitor may be gone, and Explorer would keep space free in the wrong place.
  placing = true;
  UINT x = 96, y = 96;
  GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y);
  int h = MulDiv(int(BarHeight), int(y), 96);
  RECT r;
  if (reserved) {
    MONITORINFO i{sizeof i};
    GetMonitorInfoW(monitor, &i);
    APPBARDATA a{sizeof a, wnd, WM_APPBAR, ABE_TOP, i.rcMonitor};
    a.rc.bottom = a.rc.top + h;
    SHAppBarMessage(ABM_QUERYPOS, &a);
    a.rc.bottom = a.rc.top + h;
    SHAppBarMessage(ABM_SETPOS, &a);
    r = a.rc;
  } else { GetWindowRect(wnd, &r); r.bottom = r.top + h; }
  SetWindowPos(wnd, under() ? HWND_BOTTOM : HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
  InvalidateRect(wnd, nullptr, FALSE);
  placing = false;
}
void Bar::paint() {
  RECT r;
  GetClientRect(wnd, &r);
  UINT dpi = GetDpiForWindow(wnd);
  shell.animate(view, wnd);
  surface->draw(r.right, r.bottom, dpi, [&](Canvas& c) { Painter(c, view).bar(shell.model, r.right * 96.f / dpi, primary); });
}
LRESULT CALLBACK Bar::proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  auto b = reinterpret_cast<Bar*>(GetWindowLongPtrW(w, GWLP_USERDATA));
  if (!b) return DefWindowProcW(w, m, wp, lp);
  switch (m) {
    case WM_APPBAR:
      if (wp == ABN_POSCHANGED) b->place();
      if (wp == ABN_FULLSCREENAPP) SetTimer(b->shell.hub, TimerCover, 100, nullptr); // Only a hint: Shell::full looks itself.
      return 0;
    case WM_PAINT: ValidateRect(w, nullptr); b->paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_NCACTIVATE: return DefWindowProcW(w, m, TRUE, -1); // Keep acrylic active though the bar never takes focus.
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_DPICHANGED: b->place(); return 0;
    case WM_WINDOWPOSCHANGED: if (b->reserved) { APPBARDATA a{sizeof a, w}; SHAppBarMessage(ABM_WINDOWPOSCHANGED, &a); } break;
    case WM_MOUSELEAVE: Shell::hover(b->view, w, -1, true); return 0;
    case WM_MOUSEMOVE: if (!b->shell.carry(w, lp)) Shell::hover(b->view, w, Shell::find(b->view, w, lp)); return 0;
    case WM_LBUTTONDOWN: if (int i = Shell::find(b->view, w, lp); i >= 0) if (auto h = b->view.hits[i]; h.act == Act::Tray || h.act == Act::Plugin || h.act == Act::TrayItem) b->shell.press_slot(w, h, lp); return 0;
    case WM_CAPTURECHANGED: b->shell.release(); return 0;
    case WM_RBUTTONUP: if (int i = Shell::find(b->view, w, lp); i >= 0) if (int t = Painter::tray_of(b->shell.model, b->view.hits[i]); t >= 0) b->shell.press_tray(t, true); return 0;
    case WM_LBUTTONUP: { if (b->shell.release()) return 0; int i = Shell::find(b->view, w, lp); if (i >= 0) b->shell.act(b->view.hits[i], b); return 0; }
    case WM_MOUSEWHEEL: {
      POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(w, &p);
      int i = Shell::find(b->view, w, MAKELPARAM(p.x, p.y));
      if (i >= 0 && b->view.hits[i].act == Act::Quick) b->shell.audio->set(b->shell.model.volume + GET_WHEEL_DELTA_WPARAM(wp) / 120 * .02f);
      return 0;
    }
  }
  return DefWindowProcW(w, m, wp, lp);
}

Dock::~Dock() {
  if (tip) DestroyWindow(tip);
  if (edge) DestroyWindow(edge);
  if (!wnd) return;
  if (registered) { APPBARDATA a{sizeof a, wnd}; SHAppBarMessage(ABM_REMOVE, &a); }
  SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
  surface.reset();
  DestroyWindow(wnd);
}
void Dock::create() {
  wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, DockClass, L"Luma dock",
    WS_POPUP, 0, -30000, 1, 1, nullptr, nullptr, shell.inst, nullptr);
  winrt::check_pointer(wnd);
  SetWindowLongPtrW(wnd, GWLP_USERDATA, LONG_PTR(this));
  surface = std::make_unique<Surface>(shell.graphics, wnd, shell.theme);
  reserve();
  // Two almost invisible pixel rows at the bottom of the screen that notice the pointer. No polling.
  edge = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED, EdgeClass, L"Luma dock edge", WS_POPUP, 0, -30000, 1, 1, nullptr, nullptr, shell.inst, nullptr);
  SetLayeredWindowAttributes(edge, 0, 1, LWA_ALPHA);
  tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, wnd, nullptr, shell.inst, nullptr);
  TOOLINFOW t{sizeof t, TTF_SUBCLASS | TTF_IDISHWND, wnd, UINT_PTR(wnd)};
  t.lpszText = const_cast<wchar_t*>(L"");
  SendMessageW(tip, TTM_ADDTOOLW, 0, LPARAM(&t));
  place();
  ShowWindow(wnd, SW_SHOWNOACTIVATE);
  settle();
}
// Registered to hear about fullscreen programs. It never asks for space.
void Dock::reserve() {
  if (!wnd || registered || shell.smoke || !shell.explorer) return;
  APPBARDATA a{sizeof a, wnd, WM_APPBAR};
  registered = SHAppBarMessage(ABM_NEW, &a) != 0;
}
// Is a window open on the dock's monitor and workspace?
bool Dock::crowded() const {
  if (shell.smoke) return false;
  HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
  for (auto& a : shell.model.apps) for (HWND w : a.windows) if (!IsIconic(w) && MonitorFromWindow(w, MONITOR_DEFAULTTONULL) == mon) return true;
  return false;
}
void Dock::show() {
  trace("dock show, away %d covered %d peek %d", away, covered, shell.peeking);
  if (!wnd || under() || !std::exchange(away, false)) return; // Behind a fullscreen window it stays away.
  shell.glides.start(wnd, zone.bottom - zone.top, 0, shell.theme.motion + 90);
  SetWindowPos(wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); // Above other windows that stay on top.
  ShowWindow(wnd, SW_SHOWNOACTIVATE);
  InvalidateRect(wnd, nullptr, FALSE);
}
void Dock::hide() {
  trace("dock hide, away %d", away);
  if (!wnd || std::exchange(away, true)) return;
  SendMessageW(tip, TTM_POP, 0, 0);
  shell.glides.start(wnd, 0, zone.bottom - zone.top, shell.theme.motion + 50, true);
}
// Decides between the two. While the pointer rests on the dock this looks again a little later.
void Dock::settle() {
  if (!wnd || shell.smoke) return;
  if (!crowded()) return show();
  if (away) return;
  POINT p;
  bool near_it = GetCursorPos(&p) && PtInRect(&zone, p);
  if (near_it || menu || (shell.search && shell.search->wnd && shell.search->query.start)) { SetTimer(shell.hub, TimerDock, 400, nullptr); return; }
  hide();
}
LRESULT CALLBACK Dock::edge_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (Shell::self && Shell::self->dock && m == WM_MOUSEMOVE) {
    Shell::self->dock->show();
    SetTimer(Shell::self->hub, TimerDock, 700, nullptr);
    return 0;
  }
  if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
  return DefWindowProcW(w, m, wp, lp);
}
bool Dock::under() const { return covered && !shell.peeking; }
void Dock::cover(bool on) {
  trace("dock covered %d", on);
  covered = on;
  place();
  if (!on) settle();
}
void Dock::place() {
  if (placing || !wnd || shell.switching) return;
  placing = true;
  HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO i{sizeof i};
  GetMonitorInfoW(mon, &i);
  UINT x = 96, y = 96;
  GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &x, &y);
  float s = y / 96.f;
  RECT r = i.rcMonitor;
  room = (r.right - r.left) / s - 32;
  int w = int(Painter::dock_width(shell.model, room) * s), h = int(DockHeight * s);
  int top = shell.smoke ? -29000 : r.bottom - h - int(DockGap * s);
  zone = {(r.left + r.right - w) / 2 - int(24 * s), top - int(6 * s), (r.left + r.right + w) / 2 + int(24 * s), r.bottom};
  if (edge && !shell.smoke) {
    // Only as wide as the dock and a bit, so corners and side panels keep their own edge.
    int half = (std::max)(w, int(600 * s)) / 2, mid = (r.left + r.right) / 2;
    SetWindowPos(edge, HWND_TOPMOST, mid - half, r.bottom - 2, 2 * half, 2, SWP_NOACTIVATE | (under() ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));
  }
  int left = (r.left + r.right - w) / 2;
  SetWindowPos(wnd, under() ? HWND_BOTTOM : HWND_TOPMOST, left, top, w, h, SWP_NOACTIVATE | (shell.glides.rest(wnd, left, top) ? SWP_NOMOVE : 0));
  InvalidateRect(wnd, nullptr, FALSE);
  placing = false;
}
void Dock::paint() {
  RECT r;
  GetClientRect(wnd, &r);
  shell.animate(view, wnd);
  surface->draw(r.right, r.bottom, GetDpiForWindow(wnd), [&](Canvas& c) { Painter(c, view).dock(shell.model, room); });
}
void Dock::label() {
  std::wstring s;
  if (view.hover >= 0 && view.hover < int(view.hits.size())) {
    auto& h = view.hits[view.hover];
    s = h.act == Act::App && h.arg < int(shell.model.apps.size()) ? shell.model.apps[h.arg].name : L"Start";
  }
  TOOLINFOW t{sizeof t, TTF_SUBCLASS | TTF_IDISHWND, wnd, UINT_PTR(wnd)};
  t.lpszText = s.data();
  SendMessageW(tip, TTM_POP, 0, 0);
  SendMessageW(tip, TTM_UPDATETIPTEXTW, 0, LPARAM(&t));
}
LRESULT CALLBACK Dock::proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  auto d = reinterpret_cast<Dock*>(GetWindowLongPtrW(w, GWLP_USERDATA));
  if (!d) return DefWindowProcW(w, m, wp, lp);
  auto hit = [&]() -> Hit { int i = Shell::find(d->view, w, lp); return i < 0 ? Hit{} : d->view.hits[i]; };
  switch (m) {
    case WM_APPBAR:
      if (wp == ABN_POSCHANGED) d->place();
      if (wp == ABN_FULLSCREENAPP) SetTimer(d->shell.hub, TimerCover, 100, nullptr);
      return 0;
    case WM_PAINT: ValidateRect(w, nullptr); d->paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_NCACTIVATE: return DefWindowProcW(w, m, TRUE, -1);
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_DPICHANGED: d->place(); return 0;
    case WM_MOUSELEAVE: Shell::hover(d->view, w, -1, true); SetTimer(d->shell.hub, TimerDock, 400, nullptr); return 0;
    case WM_LBUTTONDOWN: if (auto h = hit(); h.act == Act::App) { d->press = h.arg; d->from = GET_X_LPARAM(lp); d->moving = false; SetCapture(w); } return 0;
    case WM_CAPTURECHANGED: d->press = -1; if (std::exchange(d->moving, false)) d->shell.save_dock(); return 0;
    case WM_MOUSEMOVE: {
      if (d->press >= 0) { // Dragging an icon to another place.
        if (!d->moving && std::abs(GET_X_LPARAM(lp) - d->from) < MulDiv(8, GetDpiForWindow(w), 96)) return 0;
        if (!d->moving) { d->moving = true; SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); }
        auto h = hit();
        if (h.act == Act::App && h.arg != d->press) { d->shell.move_app(d->press, h.arg); d->press = h.arg; InvalidateRect(w, nullptr, FALSE); }
        Shell::hover(d->view, w, Shell::find(d->view, w, lp));
        return 0;
      }
      int before = d->view.hover;
      Shell::hover(d->view, w, Shell::find(d->view, w, lp));
      if (before != d->view.hover) d->label();
      return 0;
    }
    case WM_LBUTTONUP: { bool moved = d->moving; ReleaseCapture(); if (!moved) d->shell.act(hit()); return 0; }
    case WM_MBUTTONUP: if (auto h = hit(); h.act == Act::App && h.arg < int(d->shell.model.apps.size())) Apps::launch(d->shell.model.apps[h.arg]); return 0;
    case WM_RBUTTONUP: if (auto h = hit(); h.act == Act::App && h.arg < int(d->shell.model.apps.size())) {
      float s = GetDpiForWindow(w) / 96.f;
      POINT p{LONG((h.rect.left + h.rect.right) / 2 * s), -4};
      ClientToScreen(w, &p);
      App a = d->shell.model.apps[h.arg];
      d->menu = true;
      auto& sh = d->shell;
      SetForegroundWindow(sh.hub);
      int pick = Apps::menu(a, h.arg == 0, h.arg + 1 == int(sh.model.apps.size()), [&](HMENU m) {
        return sh.popup_menu(m, sh.hub, p, TPM_CENTERALIGN | TPM_BOTTOMALIGN, [&](UINT id, std::wstring const&) -> wchar_t {
          return id == Apps::Launch ? 0xE8A7 : id == Apps::Pin ? (a.pinned ? 0xE77A : 0xE718) : id == Apps::Left ? 0xE72B : id == Apps::Right ? 0xE72A : id == Apps::Close ? 0xE8BB : 0xE737; });
      });
      // The list may have changed meanwhile, so the app is looked up again.
      auto i = std::find_if(sh.model.apps.begin(), sh.model.apps.end(), [&](App& b) { return b.launch == a.launch && b.id == a.id && b.path == a.path; });
      if (i != sh.model.apps.end() && (pick == Apps::Pin || pick == Apps::Left || pick == Apps::Right)) {
        int at = int(i - sh.model.apps.begin());
        if (pick == Apps::Pin) i->pinned = !i->pinned; else sh.move_app(at, pick == Apps::Left ? at - 1 : at + 1);
        sh.save_dock(); sh.refresh_apps();
      }
      d->menu = false;
      SetTimer(d->shell.hub, TimerDock, 400, nullptr);
    }
    return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}

// Renders through the same Painter as the live windows, with sample data only: nothing of the PC it runs on shows.
// `programs`, parted by |, are for tests/icons.ps1: they get a taskbar picture of their own.
void preview(std::wstring const& dir, Theme const& t, std::wstring const& programs) {
  com_ptr<ID2D1Factory1> d2d;
  com_ptr<IDWriteFactory> write;
  check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.put()));
  check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<::IUnknown**>(write.put())));
  auto wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  Model m;
  m.time = L"19:42"; m.date = L"Sun 27 Dec"; m.network = L"Ethernet"; m.net = Net::Wired;
  m.desktops = 4; m.current = 1; m.audio = true; m.bluetooth = 1; m.volume = .66f; m.cpu = .12f; m.memory = .47f; m.disk = .6f;
  auto line = [](std::wstring const& part) -> wchar_t const* { for (auto& i : AppIcons) if (part == i.part) return i.glyph; auto g = Apps::brand(part); return g ? g : AnyApp; };
  auto some = [&](std::initializer_list<std::pair<wchar_t const*, wchar_t const*>> list) {
    std::vector<Found> out;
    for (auto [name, part] : list) out.push_back({name, L"App", L"", line(part)});
    return out;
  };
  for (auto& f : some({{L"File Explorer", L"microsoft.windows.explorer"}, {L"Firefox", L"firefox"}, {L"Terminal", L"windowsterminal"}, {L"Spotify", L"spotify"}, {L"Steam", L"steam"}})) {
    App a; a.name = f.name; a.glyph = f.glyph; a.pinned = true; m.apps.push_back(a);
  }
  m.apps[1].active = true; m.apps[1].windows = {nullptr}; m.apps[2].windows = {nullptr, nullptr}; m.apps[3].windows = {nullptr};
  auto save = [&](wchar_t const* name, float w, float h, float scale, auto paint) {
    com_ptr<IWICBitmap> bmp;
    check_hresult(wic->CreateBitmap(UINT(w * scale), UINT(h * scale), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bmp.put()));
    com_ptr<ID2D1RenderTarget> rt;
    check_hresult(d2d->CreateWicBitmapRenderTarget(bmp.get(), D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
      {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96 * scale, 96 * scale), rt.put()));
    Theme solid = t;
    solid.opacity = 1; solid.drawn_glass = true;
    Canvas c(rt, write, solid);
    View v;
    rt->BeginDraw();
    paint(Painter(c, v));
    check_hresult(rt->EndDraw());
    com_ptr<IWICStream> file;
    com_ptr<IWICBitmapEncoder> enc;
    com_ptr<IWICBitmapFrameEncode> frame;
    check_hresult(wic->CreateStream(file.put()));
    check_hresult(file->InitializeFromFilename((dir + L"\\" + name + L".png").c_str(), GENERIC_WRITE));
    check_hresult(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.put()));
    check_hresult(enc->Initialize(file.get(), WICBitmapEncoderNoCache));
    check_hresult(enc->CreateNewFrame(frame.put(), nullptr));
    check_hresult(frame->Initialize(nullptr));
    check_hresult(frame->WriteSource(bmp.get(), nullptr));
    check_hresult(frame->Commit());
    check_hresult(enc->Commit());
  };
  wchar_t exe[MAX_PATH]{};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  Plugins plugins;
  m.plugins = plugins.load({std::filesystem::path(exe).parent_path().parent_path().parent_path() / L"plugins"});
  m.shelf = {L"tray"};
  for (int i = 0; i < int(m.plugins.size()); i++) m.shelf.push_back(Painter::key(m, Act::Plugin, i));
  save(L"bar-5120", 5120, BarHeight, 1, [&](Painter p) { p.bar(m, 5120, true); });
  save(L"bar-1920", 1920, BarHeight, 1, [&](Painter p) { p.bar(m, 1920, true); });
  m.desktops = 1; m.current = 0;
  save(L"bar-one-1024", 1024, BarHeight, 1, [&](Painter p) { p.bar(m, 1024, true); });
  m.desktops = 4; m.current = 1;
  save(L"bar-secondary-1440", 1440, BarHeight, 1, [&](Painter p) { p.bar(m, 1440, false); });
  save(L"dock", Painter::dock_width(m, 1800), DockHeight, 2, [&](Painter p) { p.dock(m, 1800); });
  if (!programs.empty()) {
    Apps apps;
    Model own;
    for (size_t from = 0, to; from < programs.size(); from = to + 1) {
      to = (std::min)(programs.find(L'|', from), programs.size());
      own.apps.push_back(apps.from_start(L"", programs.substr(from, to - from)));
    }
    save(L"dock-programs", Painter::dock_width(own, 1800), DockHeight, 2, [&](Painter p) { p.dock(own, 1800); });
  }
  Query q{L"pa", {}, some({{L"Paint", L"microsoft.paint"}, {L"Control Panel", L"systemsettings"}})};
  q.found.push_back({L"Packing list.txt", L"Documents", L"", icon::File, nullptr, true});
  save(L"search", Painter::SearchWidth + 2 * Painter::Glass, Painter::search_height(q) + 2 * Painter::Glass, 2, [&](Painter p) { p.search(q); });
  auto asked = [&](wchar_t const* name) { save(name, Painter::SearchWidth + 2 * Painter::Glass, Painter::search_height(q) + 2 * Painter::Glass, 2, [&](Painter p) { p.search(q); }); };
  q = {}; q.text = L"find PDFs from last month over 10 MB"; q.ask.state = Ask::Done; q.ask.files = true; q.ask.note = L"Finds large PDF files changed in the last month.";
  q.ask.command = AskFeed::wrap(L"Get-ChildItem -Path 'C:\\Users\\You' -Recurse -File -Filter *.pdf -ErrorAction SilentlyContinue | Where-Object { $_.Length -gt 10MB -and $_.LastWriteTime -ge (Get-Date).AddMonths(-1) }");
  q.found = {{L"invoice 2026.pdf", L"12 MB  \x00B7  C:\\Users\\You\\Downloads", L"", icon::File, nullptr, true}, {L"Plans.pdf", L"31 MB  \x00B7  C:\\Users\\You\\Documents", L"", icon::File, nullptr, true}};
  q.ask.message = L"2 results"; asked(L"ask-files");
  q = {}; q.text = L"delete everything in downloads older than a year"; q.ask.state = Ask::Review; q.ask.note = L"Deletes files in Downloads that are older than a year.";
  q.ask.command = AskFeed::wrap(L"Get-ChildItem -Path 'C:\\Users\\You\\Downloads' -File | Where-Object { $_.LastWriteTime -lt (Get-Date).AddYears(-1) } | Remove-Item");
  q.ask.message = L"Deleted files go to the Recycle Bin, overwritten ones are kept."; asked(L"ask-review");
  q.text = L"close notepad"; q.ask.note = L"Ends Notepad."; q.ask.command = {L"Stop-Process -Name notepad"}; q.ask.warning = L"Luma cannot undo this: Stop-Process"; q.ask.message = L"Read it before you run it."; asked(L"ask-warning");
  q.text = L"find me cat gifs"; q.ask.note = L"Opens a search for cat GIFs."; q.ask.command = {L"Start-Process 'https://www.google.com/search?q=cat+gifs&udm=2'"}; q.ask.warning.clear(); q.ask.message = L"Opens www.google.com in your browser. Your words go there."; asked(L"ask-web");
  q = {}; q.text = L"how much space is free"; q.ask.state = Ask::Offer; q.ask.note = L"Luma AI needs a language model on this PC"; q.ask.message = L"One download of 7.0 GB. It runs on this PC and asks before anything goes online."; asked(L"ask-offer");
  q = {}; q.ai = true; asked(L"ai-empty"); q.text = L"delete the screenshots on my desktop"; asked(L"ai-typed");
  save(L"popup", Painter::PopupWidth, Painter::PopupHeight, 2, [&](Painter p) { p.popup(icon::Vol2, .66f, false); });
  auto panel = [&](wchar_t const* name) { save(name, Painter::flyout_width(m) + 2 * Painter::Glass, Painter::flyout_height(m) + 2 * Painter::Glass, 2, [&](Painter p) { p.flyout(m); }); };
  m.page = Page::Lights; panel(L"flyout-lights-disconnected");
  m.page = Page::Overview; panel(L"flyout-overview");
  m.lightsOnline = true;
  m.lights = {{L"1", L"Ceiling", true, 0xD42A1B, 60}, {L"2", L"Wardrobe", true, 0x9E1616, 35}, {L"3", L"Desk", true, 0xffffff, 55, 2700}, {L"4", L"Behind the desk", true, 0x5565E8, 80},
    {L"5", L"Monitor strip", true, 0x25B7EF, 45}, {L"6", L"Shelf", false}};
  m.lights[1].icon = L"strip"; m.lights[2].icon = L"desk"; m.lights[3].icon = L"monitor"; m.lights[3].follow = true; m.lights[4].follow = m.lights[4].split = true; m.lights[4].area = L"top"; m.lights[2].effect = L"wave"; m.lights[2].kelvin = 0; m.lights[2].palette = {0x25B7EF, 0xAA89EF}; m.lights[4].icon = L"monitor"; m.lights[0].icon = L"ceiling";
  m.scenes = {{L"a", L"Evening"}, {L"b", L"Movie night"}, {L"c", L"Work"}}; m.scene = L"b"; m.dirty = true;
  save(L"bar-lights-1920", 1920, BarHeight, 1, [&](Painter p) { p.bar(m, 1920, true); });
  m.track = L"Sample song"; m.artist = L"Sample artist"; m.playing = true;
  save(L"bar-media-1920", 1920, BarHeight, 1, [&](Painter p) { p.bar(m, 1920, true); });
  m.today = 20261227; m.minute = 19 * 60 + 42;
  for (int i = 0; i < 7; i++) m.weekday[i] = std::wstring(L"MoTuWeThFrSaSu").substr(i * 2, 2);
  m.events = {{20261227, 19 * 60 + 30, L"Over already"}, {20261228, 9 * 60 + 5, L"Sample appointment"}, {20261228, -1, L"All day"}};
  m.gpu = .31f; m.down = 3.4e6f; m.song_at = 84; m.song_length = 230;
  for (int j = 0; j < 4; j++) for (int i = 0; i < int(Model::Past); i++) m.past[j].push_back((j == 3 ? 3e6f : 1.f) * (.35f + .25f * std::sin(i * (.4f + j * .2f))));
  m.outputs = {{L"a", L"Speakers (Sample audio)", true}, {L"b", L"Headphones (Sample headset)"}};
  m.weather.state = Weather::Ready; m.weather.place = L"Sample town"; m.weather.now = {-1, 12, 2};
  for (int i = 0; i < 8; i++) m.weather.hours.push_back({(20 + i) % 24, 11 - i / 2, i < 3 ? 3 : 61, i * 9, false});
  for (float w : {5120.f, 3440.f, 2293.f}) save((L"bar-wide-" + std::to_wstring(int(w))).c_str(), w, BarHeight, 1, [&](Painter p) { p.bar(m, w, true); });
  m.events.clear();
  save(L"bar-media-1024", 1024, BarHeight, 1, [&](Painter p) { p.bar(m, 1024, true); });
  panel(L"flyout-overview-lights");
  m.page = Page::Outputs; panel(L"flyout-outputs"); m.page = Page::Weather; panel(L"flyout-weather");
  m.page = Page::Lights; panel(L"flyout-lights-sample");
  m.version = L"Luma 1.2.3"; m.lights[2].screen = true; m.page = Page::Settings; panel(L"flyout-settings"); m.lights[2].screen = false;
  m.root = Page::Settings; m.page = Page::Weather; panel(L"flyout-settings-weather"); m.root = Page::Overview;
  m.page = Page::Device; m.device = 0; m.hue = .02f; m.sat = .88f; panel(L"flyout-device-sample");
  m.device = 4; panel(L"flyout-device-dream");
  m.device = 2; m.typing = true; m.field = L"Desk"; panel(L"flyout-device-effect");
  m.typing = false; m.page = Page::Scenes; panel(L"flyout-scenes");
  m.gaming = true; m.game = L"c";
  m.effects = {{L"a", L"Aurora", L"Sample", true}, {L"b", L"Deep sea", L"Sample"}, {L"c", L"Embers", L"Sample"}, {L"d", L"Sensor clock", L"", false, 1}};
  m.lights[3].effect = L"html:a"; m.lights[3].effect_name = L"Aurora"; m.lights[3].follow = false;
  m.page = Page::Effects; panel(L"flyout-effects");
  m.fx = {L"a", L"Aurora", L"", L"", {}};
  for (auto [name, now] : {std::pair{L"Brightness", 90.}, {L"Speed", 38.}}) { FxSetting s; s.label = name; s.type = L"number"; s.number = now; m.fx.settings.push_back(s); }
  for (auto [name, rgb] : {std::pair{L"First color", 0x2256DAu}, {L"Second color", 0xED4575u}}) { FxSetting s; s.label = name; s.type = L"color"; s.color = rgb; float l = 0; to_hsv(rgb, s.hue, s.sat, l); m.fx.settings.push_back(s); }
  { FxSetting s; s.label = L"Follow the sound"; s.type = L"boolean"; s.number = 1; m.fx.settings.push_back(s); s.label = L"Direction"; s.type = L"combobox"; s.text = L"To the left"; m.fx.settings.push_back(s); }
  m.page = Page::Effect; panel(L"flyout-effect");
  { auto effect = m.fx; auto add = [&](wchar_t const* type, wchar_t const* label, wchar_t const* hint = L"", double number = 0) { FxSetting s; s.type = type; s.label = label; s.number = number; (s.type == L"page" || s.type == L"headline" ? s.hint : s.text) = hint; m.fx.settings.push_back(s); };
    m.page = Page::Setup; m.fx = {L"main"}; panel(L"flyout-setup-waiting"); m.fx.title = L"Light settings";
    add(L"page", L"Keyboard screen", L"The GIF on the Apex Pro"); add(L"page", L"Screen colors", L"How the lights follow the screen"); add(L"page", L"More", L"Rarely needed"); panel(L"flyout-setup");
    m.fx = {L"keyboard", L"Keyboard screen"}; add(L"boolean", L"Play a GIF", L"", 1); add(L"file", L"Choose a GIF"); add(L"boolean", L"Fill the screen, cut off the edges"); add(L"text", L"Now", L"playing"); panel(L"flyout-setup-keyboard");
    m.fx = {L"color", L"Fine tuning"}; add(L"number", L"How far into the picture (%)", L"", 33); add(L"number", L"Black below", L"", 8); m.fx.settings.back().max = 64; panel(L"flyout-setup-color");
    m.fx = {L"devices", L"Tablet and phone"}; m.fx.note = L"Windows treats this network as public and blocks your devices. At home, set it to private there:"; add(L"boolean", L"Allow access from your network", L"", 1); add(L"text", L"Address", L"192.168.100.100:17644"); add(L"button", L"Open the network in Windows settings"); add(L"headline", L"7K3M-Q2ZD-81VX", L"Type this on your device within five minutes"); add(L"button", L"Withdraw the code"); add(L"page", L"Paired devices", L"1 device"); add(L"page", L"Programs they may open", L"2 programs"); add(L"page", L"Hotkeys", L"2 hotkeys"); panel(L"flyout-setup-devices");
    m.fx = {L"devices.hotkeys", L"Hotkeys"}; m.fx.note = L"Type the keys, then Enter. A button of your tablet can press them. The name comes after that."; add(L"entry", L"Keys, such as Ctrl+Shift+M"); add(L"page", L"Mute Discord", L"Ctrl+Shift+M"); add(L"page", L"Ctrl+Alt+F13", L"Without a name"); panel(L"flyout-setup-hotkeys");
    m.fx = {L"server", L"Analytics server"}; m.fx.note = L"Copy the line that begins with luma-server from the log of the server, then:"; add(L"button", L"Connect with the copied line"); panel(L"flyout-setup-server-new");
    m.fx = {L"server", L"Analytics server"}; add(L"text", L"Address", L"192.168.100.100:17645"); add(L"text", L"Server", L"connected"); add(L"text", L"Last sent", L"18:42"); add(L"text", L"Still to send", L"nothing"); add(L"button", L"Send now"); add(L"page", L"Copies of your setup", L"Dock, lights, display profiles and more"); add(L"page", L"Tablets it manages", L"Install apps and change settings there"); add(L"button", L"Disconnect"); panel(L"flyout-setup-server");
    m.fx = {L"server.tablet:1", L"Sample tablet"}; m.fx.note = L"Install Sample app: done."; add(L"text", L"Tablet", L"connected, 81%"); add(L"file", L"Install an app file"); add(L"page", L"Apps", L"34 apps"); add(L"page", L"Settings", L"Brightness, size and more"); add(L"boolean", L"Keep Luma up to date there", L"", 1); add(L"button", L"Restart it"); add(L"button", L"Stop managing it"); panel(L"flyout-setup-tablet");
    m.fx = {L"rules", L"Games and rules"}; add(L"boolean", L"Rules are on", L"", 1); add(L"page", L"Sample game", L"TV Gaming, Headset, volume 40"); add(L"page", L"At 22:30", L"Night"); add(L"page", L"Something unusual happens", L"Off. Warning"); add(L"button", L"Add settings for a game"); add(L"button", L"Add another rule"); panel(L"flyout-setup-rules");
    m.fx = {L"rules.one:game", L"Sample game"}; add(L"boolean", L"On", L"", 1); add(L"page", L"When", L"A game starts"); add(L"page", L"Game", L"Sample game"); add(L"combobox", L"Days", L"Every day"); add(L"combobox", L"Time", L"At any time"); add(L"page", L"Display profile", L"TV Gaming"); add(L"page", L"Sound output", L"Headset"); add(L"page", L"Light scene", L"Leave it"); panel(L"flyout-setup-rule");
    m.fx = {L"server.copies", L"Copies of your setup"}; m.fx.note = L"A new one is made by itself when something changed."; add(L"button", L"Make one now"); add(L"page", L"Today, 18:42", L"This PC"); add(L"page", L"30 December, 23:10", L"OLD-PC, before"); panel(L"flyout-setup-copies");
    m.fx = {L"server.copy:1", L"30 December, 23:10"}; m.fx.note = L"Luma closes for a few seconds. What is there now is saved as a copy first."; add(L"text", L"Pinned apps", L"9"); add(L"text", L"Lights", L"6"); add(L"text", L"Light scenes", L"4"); add(L"text", L"Display profiles", L"3"); add(L"button", L"Put this back"); add(L"button", L"Put it back with these programs"); add(L"text", L"render", L"C:\\Tools\\render.exe --all"); add(L"text", L"tools.json", L"Plugin"); panel(L"flyout-setup-copy");
    m.fx = {L"displays", L"Displays"}; m.fx.note = L"Desk is in use."; add(L"screens", L""); m.fx.settings[0].screens = {{L"1", L"Ultrawide", 0, 0, 5120, 1440, true}, {L"2", L"Portrait", -1440, -400, 1440, 2560}};
    add(L"page", L"Profiles", L"Desk in use"); add(L"page", L"Arrange the screens", L"Drag them to where they stand"); add(L"page", L"Monitors", L"2 of 3 on"); add(L"page", L"Sound output", L"Speakers"); add(L"page", L"Shortcuts", L"For 2 profiles and monitors off"); add(L"button", L"Turn the monitors off"); panel(L"flyout-setup-displays");
    m.fx = {L"displays.dark", L"Turn the monitors off"}; m.fx.note = L"The PC keeps running. A key or the mouse turns them back on."; add(L"text", L"Keys", L"Ctrl+Alt+End"); add(L"entry", L"Other keys, such as Ctrl+Alt+End"); add(L"button", L"No keys for it"); add(L"button", L"Turn them off now"); panel(L"flyout-setup-dark");
    m.fx = {L"displays.profiles", L"Profiles"}; add(L"page", L"Desk", L"In use, Speakers, Ctrl+Alt+1"); add(L"page", L"TV", L"Television, Ctrl+Alt+2"); add(L"page", L"Save current layout", L"As a new profile"); add(L"page", L"Previous layout", L"Undo the last change"); panel(L"flyout-setup-profiles");
    m.fx = {L"displays.save", L"Save current layout"}; m.fx.note = L"This saves which monitors are on, where they stand, and their resolution."; add(L"entry", L"Name of the profile"); panel(L"flyout-setup-save");
    m.fx = {L"displays.monitors", L"Monitors"}; add(L"page", L"Sample ultrawide", L"5120 \u00D7 1440, 240 Hz, HDR, main"); add(L"page", L"Sample drawing tablet", L"1920 \u00D7 1080, 60 Hz, SDR, with every profile"); add(L"page", L"Sample television", L"Off"); panel(L"flyout-setup-monitors");
    m.fx = {L"displays.arrange:Desk", L"Desk"}; m.fx.note = L"Drag the screens to where they stand on your desk."; add(L"screens", L""); add(L"button", L"Save in Desk"); add(L"button", L"Put them back");
    m.fx.settings[0].key = L"move"; m.fx.settings[0].screens = {{L"1", L"Ultrawide", 0, 0, 5120, 1440, true}, {L"2", L"Portrait", -1440, -400, 1440, 2560}, {L"3", L"Tablet", -3000, 700, 1920, 1080}}; settle(m.fx.settings[0].screens, 2); panel(L"flyout-setup-arrange");
    m.fx = effect; m.page = Page::Device; m.device = 2; m.lights[2].screen = m.lights[2].usb = true; panel(L"flyout-device-keyboard"); m.lights[2].screen = m.lights[2].usb = false; m.page = Page::Effect;
  }
  m.fx.light = m.lights[3].id = L"four"; m.fx.own = true; panel(L"flyout-effect-one"); m.fx.light.clear();
  m.page = Page::Device; m.device = 3; panel(L"flyout-device-html");
  m.page = Page::Match; m.match = L"#FFFFFF"; m.lights[3].match[1] = .82f; panel(L"flyout-match"); m.page = Page::Device;
  m.page = Page::SceneEdit; m.editing = L"b"; m.open = m.lights; m.open[1].in = false; panel(L"flyout-scene-edit");
  m.page = Page::Overview; m.confirm = Act::Restart; panel(L"flyout-power");
  m.year = 2026; m.month = 12; m.today = 20261227; m.day = 20261227; m.month_name = L"December 2026"; m.day_name = L"Today"; m.long_date = L"Sunday, 27 December";
  for (int i = 0; i < 7; i++) m.weekday[i] = std::wstring(L"MoTuWeThFrSaSu").substr(i * 2, 2);
  m.events = {{20261227, 19 * 60 + 30, L"Dinner"}, {20261227, -1, L"Sample entry"}, {20261231, -1, L"Party"}};
  m.page = Page::Calendar; panel(L"flyout-calendar");
  m.page = Page::Notes; panel(L"flyout-notes-empty");
  m.access = 1;
  m.notes = {{1, L"Mail", L"", L"Sample sender", L"A sample message to show the layout of this row", L"2 min", 0, nullptr, L"\xE715"}, {2, L"Calendar", L"", L"Meeting", L"Starts in 15 minutes", L"12 min", 0, nullptr, icon::Calendar}};
  panel(L"flyout-notes");
  m.downloads = {{L"setup-sample.exe", L"Downloading, 41 MB so far", L"", true}, {L"photo.png", L"2.1 MB \u00B7 3 h", L"", false, icon::Image}, {L"archive.zip", L"88 MB \u00B7 2 days", L"", false, icon::Zip}};
  m.downloading = true; m.page = Page::Downloads; panel(L"flyout-downloads");
  m.page = Page::Plugin; if (!m.plugins.empty()) { for (int i = 0; i < int(m.plugins.size()); i++) if (m.plugins[i].source.empty()) m.plugin = i; panel(L"flyout-plugin"); }
  { // Sample covers: two plain colours each.
    auto cover = [&](UINT w, UINT h, unsigned top, unsigned bottom) {
      std::vector<unsigned> px(w * h);
      for (UINT i = 0; i < w * h; i++) px[i] = 0xFF000000 | mix(top, bottom, float(i / w) / h);
      com_ptr<IWICBitmap> b;
      check_hresult(wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPBGRA, w * 4, w * h * 4, reinterpret_cast<BYTE*>(px.data()), b.put()));
      return b;
    };
    Plugin g;
    g.name = L"Games"; g.source = L"nexus"; g.symbol = Games::sign(); g.note = L"25 games"; g.online = g.other = g.busy = true;
    g.now = {L"Sample game", 84 * 60, true, cover(96, 136, 0xF2C94C, 0x8C3B2A)};
    struct Row { wchar_t const *name, *when; unsigned a, b; };
    for (auto& r : {Row{L"Sample game", L"2 h ago", 0xF2C94C, 0x8C3B2A}, {L"Second game", L"1 day ago", 0x1F6F78, 0x0B2E33}, {L"A game with a rather long name in the list", L"3 days ago", 0xB3261E, 0x3A0A08}, {L"Fourth game", L"5 days ago", 0x5B5F97, 0x23264D}})
      g.items.push_back({r.name, r.when, L"", L"", nullptr, cover(64, 64, r.a, r.b)});
    g.items.push_back({L"Without a picture", L"Not played", L"", L"", nullptr, nullptr, Games::sign()});
    m.plugins = {g}; m.plugin = 0; panel(L"flyout-games");
    m.shelf = {L"tray", L"plugin:Steam"}; save(L"bar-games-1920", 1920, BarHeight, 1, [&](Painter p) { p.bar(m, 1920, true); });
    m.plugins[0].now = {}; m.plugins[0].items.clear(); m.plugins[0].note.clear(); m.plugins[0].online = m.plugins[0].other = false; panel(L"flyout-games-closed");
  }
  Query st; st.start = true; st.user = L"You"; st.pick = -1;
  st.pins = some({{L"File Explorer", L"microsoft.windows.explorer"}, {L"Settings", L"immersivecontrolpanel"}, {L"Terminal", L"windowsterminal"}, {L"Firefox", L"firefox"}, {L"Notepad", L"windowsnotepad"}, {L"Calculator", L"calculator"},
    {L"Paint", L"microsoft.paint"}, {L"Photos", L"windows.photos"}, {L"Discord", L"discord"}, {L"Spotify", L"spotify"}, {L"Steam", L"steam"}, {L"Camera", L"windowscamera"}});
  st.all = some({{L"Calculator", L"calculator"}, {L"Camera", L"windowscamera"}, {L"Clock", L"windowsalarms"}, {L"Discord", L"discord"}, {L"File Explorer", L"microsoft.windows.explorer"}, {L"Firefox", L"firefox"}, {L"Microsoft Store", L"windowsstore"},
    {L"Notepad", L"windowsnotepad"}, {L"Paint", L"microsoft.paint"}, {L"Photos", L"windows.photos"}, {L"Settings", L"immersivecontrolpanel"}, {L"Spotify", L"spotify"}, {L"Steam", L"steam"}, {L"Task Manager", L"taskmgr"}, {L"Terminal", L"windowsterminal"}});
  save(L"start", Painter::StartWidth + 2 * Painter::Glass, Painter::StartHeight + 2 * Painter::Glass, 2, [&](Painter p) { p.search(st); });
  { for (auto part : {L"onedrive", L"securityhealth", L"steelseries", L"nextcloud", L"discord", L"spotify", L"light control", L"tailscale"}) { TrayIcon t; t.key = part; t.glyph = line(part); m.tray.push_back(t); }
    m.page = Page::Tray; save(L"tray", FlyoutWidth + 2 * Painter::Glass, Painter::flyout_height(m) + 2 * Painter::Glass, 2, [&](Painter p) { p.flyout(m); }); }
  { auto& a = m.activity; // Sample numbers, as everywhere here.
    m.page = Page::Activity; m.alarm = true; save(L"bar-activity-1920", 1920, BarHeight, 1, [&](Painter p) { p.bar(m, 1920, true); });
    a.asked = true; panel(L"activity-closed");
    a.online = true; a.fps = L"ready"; a.cpu = 34; a.gpu = 91; a.heat = 68; a.memory = 19.4e9; a.memory_all = 34.2e9; a.vram = 8.1e9; a.vram_all = 12.9e9;
    a.days = 1; panel(L"activity-new");
    a.days = 7;
    a.now = {{L"Sample game", Games::sign(), 0, 22, 88, 6.4e9, true}, {L"Firefox", line(L"firefox"), 0, 4, 2, 2.1e9}, {L"Discord", line(L"discord"), 0, 1, 1, 6.2e8}, {L"Spotify", line(L"spotify"), 0, 1, 0, 3.4e8}, {L"Steam", line(L"steam"), 0, 0, 0, 4.1e8},
      {L"Terminal", line(L"windowsterminal"), 0, 0, 0, 1.2e8}, {L"File Explorer", line(L"microsoft.windows.explorer"), 0, 0, 0, 2.4e8}, {L"Notepad", line(L"windowsnotepad"), 0, 0, -1, 6e7}, {L"Photos", line(L"windows.photos"), 0, 0, 0, 1.9e8}, {L"A program with a rather long name in the list", AnyApp, 0, 0, 0, 5e7}};
    a.apps = a.now;
    double hours[] = {14.2, 9.6, 5.1, 3.3, 1.2, .8, .4, .2, .1, .01};
    for (size_t i = 0; i < a.apps.size(); i++) { a.apps[i].seconds = hours[i] * 3600; a.apps[i].visible = i == 2 ? -1 : hours[i] * 3600 * (i == 1 ? 3.1 : 1.4); a.apps[i].front = false; }
    panel(L"activity-now");
    auto curve = [](int n, double fps) { std::vector<Rate> out; for (int i = 0; i < n; i++) { double f = fps + 9 * std::sin(i * .35) + 5 * std::sin(i * 1.7) - (i > n * .6 && i < n * .7 ? 38 : 0); out.push_back({f, f * .72 - 4, std::to_wstring(i / 2) + L" min in"}); } return out; };
    a.live.title = L"Sample game"; a.live.seconds = 4980; a.live.fps = 117; a.live.average = 121; a.live.low = 84; a.live.frames = curve(60, 120);
    a.unusual = {{1, L"Firefox", L"Uses 9.8 GB of memory, usually 2.3 GB", L"3 min ago", true}, {2, L"Sample game", L"Runs at 64 fps, usually 118", L"1 day ago", false}};
    panel(L"activity-playing");
    a.fps = L"denied"; panel(L"activity-denied"); a.fps = L"ready";
    wchar_t const* week[] = {L"Fri 25", L"Sat 26", L"Sun 27", L"Mon 28", L"Tue 29", L"Wed 30", L"Thu 31"};
    double all[] = {4.2, 8.6, 7.9, 2.1, 5.5, 3.2, 3.4}, play[] = {1.1, 5.2, 4.8, 0, 2.4, .6, 3.4};
    for (int i = 0; i < 7; i++) a.daily.push_back({week[i], all[i] * 3600, play[i] * 3600});
    a.tab = 1; panel(L"activity-apps");
    auto seven = a.daily;
    a.daily.clear(); a.days = 30; for (int i = 0; i < 30; i++) a.daily.push_back({std::to_wstring(i + 1), all[i % 7] * 3600, play[i % 7] * 3600}); panel(L"activity-month");
    a.daily = {seven[1]}; a.days = 1; a.visible_since = L"05:10"; panel(L"activity-today"); a.visible_since = L""; a.daily = seven; a.days = 7;
    a.gaming = {31, 86, 71, 17.2e9, 7.4e9}; a.other = {7, 6, 44, 9.8e9, 1.6e9}; a.peak = {83, 99, 78, 22.1e9, 9.6e9};
    for (int i = 0; i < 168; i++) { // A week in hours, with nights and a game in the evening.
      int h = i % 24; bool on = h >= 9 && i < 163, play = on && h >= 19 && h < 23 && i / 24 != 3;
      double w = std::sin(i * 1.3) * 4;
      Moment p{std::wstring(week[i / 24]) + L" " + std::to_wstring(h) + L":00", h ? L"" : week[i / 24], {}, {}, play ? .9 : 0.};
      if (on) p.mean = {play ? 30 + w : 8 + w, play ? 85 + w : 6 + w, play ? 70. : 44., play ? 17e9 : 9e9 + h * 1.5e8, play ? 7.4e9 : 1.6e9};
      a.trend.push_back(p);
    }
    a.tab = 3; panel(L"activity-performance");
    a.games = {{L"one", L"Sample game", L"Now", 51000, 118, 9}, {L"two", L"Second game", L"1 day ago", 18200, 74, 4}, {L"three", L"A game with a rather long name in the list", L"3 days ago", 7300, -1, 2}};
    a.game = L"one"; a.frames = curve(120, 118);
    a.plays = {{L"Now", 4980, 121, 84, 91, 68}, {L"1 day ago", 9100, 64, 31, 78, 84}, {L"2 days ago", 7400, 118, 82, 90, 69}, {L"4 days ago", 3100, 119, 80, 89, 70}, {L"5 days ago", 900, -1, -1, 88, 67}};
    a.tab = 2; panel(L"activity-games"); a.across = true; panel(L"activity-sessions"); a.across = false;
    a.plays = {{L"1 day ago", 900, -1, -1, 88, 67}}; a.frames.clear(); a.fps = L"denied"; panel(L"activity-games-denied");
    a.tab = 4; a.past.state = Past::NoServer; panel(L"activity-history-none"); a.past.state = Past::Away; panel(L"activity-history-away");
    a.past.state = Past::Ready; a.past.known = 19; a.past.seconds = 4.1e5; a.past.games = 2.2e5;
    for (int i = 0; i < 30; i++) a.past.bars.push_back({std::to_wstring(i % 30 + 1) + L" Dec", i < 11 ? -1 : all[i % 7] * 3600, i < 11 ? -1 : play[i % 7] * 3600});
    a.past.apps = {{L"Sample game", Games::sign(), 1.9e5}, {L"Firefox", line(L"firefox"), 9.6e4}, {L"Discord", line(L"discord"), 2.2e4}};
    panel(L"activity-history-first");
    a.span = 365; a.past.known = 900; a.past.seconds = 4.7e6; a.past.games = 2.4e6; a.past.before = 4.1e6; a.past.bars.clear();
    wchar_t const* months[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
    for (int i = 0; i < 12; i++) a.past.bars.push_back({months[i], (90 + all[i % 7] * 9) * 3600, (30 + play[i % 7] * 11) * 3600});
    a.past.apps = {{L"Sample game", Games::sign(), 1.9e6, 7.1e5}, {L"Firefox", line(L"firefox"), 9.6e5, 1.4e6}, {L"Second game", Games::sign(), 0, 3.2e5}, {L"Discord", line(L"discord"), 4.2e5, 2e5},
      {L"Terminal", line(L"windowsterminal"), 2.1e5, 9e4}, {L"A program with a rather long name in the list", AnyApp, 8e4, 0}, {L"Spotify", line(L"spotify"), 6e4, 3e4}, {L"Notepad", line(L"windowsnotepad"), 3e4, 1e4}, {L"Photos", line(L"windows.photos"), 2e4, 1e4}};
    a.past.findings = {{L"Graphics card", L"Reaches 77\u00B0C under load, was 67\u00B0C", L"19 Dec 2026", true}, {L"Discord", L"Uses 1.4 GB of memory in the background, was 610 MB", L"2 Nov 2026", true}, {L"Sample game", L"Runs at 71 fps, was 121", L"11 Aug 2026", false}};
    panel(L"activity-history");
    a.tab = 5; a.week.ready = true; a.week.seconds = 1.31e5; a.week.games = 6.2e4; a.week.before = 1.12e5;
    wchar_t const* weekdays[] = {L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat", L"Sun"};
    for (int i = 0; i < 7; i++) a.week.days.push_back({weekdays[i], all[i] * 3600, play[i] * 3600});
    a.week.lines = {L"!Sample game: 81 fps since graphics driver 566.36, was 118", L"!2 crashes", L"Sample game: 14 h 10 min, 84 fps, usually 118", L"Second game: 3 h 2 min, 74 fps", L"Firefox: 9 h 40 min", L"Discord: 4 h 12 min"};
    a.week.events = {{L"Sample game", L"2 h 5 min, 82 fps", L"Thu 31, 18:20", L"game"}, {L"Sample game", L"Crashed in nvwgf2umx.dll", L"Wed 30, 22:14", L"crash"}, {L"NVIDIA GeForce RTX 4070 Ti", L"Updated to 566.36, was 561.09", L"Tue 29, 19:02", L"driver"},
      {L"Second game", L"Updated", L"Tue 29, 08:40", L"game_update"}, {L"Drive D:", L"Only 8.2 GB of 931.5 GB free", L"Mon 28, 20:11", L"unusual"}, {L"The PC", L"Went off without shutting down", L"Sun 27, 01:12", L"power_loss"}};
    panel(L"activity-timeline");
  }
  save(L"notice", Painter::NoticeWidth, Painter::NoticeHeight, 2, [&](Painter p) { p.notice(L"Dinner", L"19:30"); });
}

LONG WINAPI crashed(EXCEPTION_POINTERS* e);
int run(HINSTANCE inst, std::vector<std::wstring> const& args) {
  auto has = [&](wchar_t const* f) { return std::find(args.begin(), args.end(), f) != args.end(); };
  auto after = [&](wchar_t const* f) -> std::wstring {
    auto i = std::find(args.begin(), args.end(), f);
    return i == args.end() || i + 1 == args.end() ? L"" : *(i + 1);
  };
  if (has(L"--exit")) {
    if (auto w = FindWindowW(HubClass, nullptr)) PostMessageW(w, WM_CLOSE, has(L"--updating") ? NativeTaskbar::Updating : 0, 0);
    return 0;
  }
  if (has(L"--told")) {
    auto how = after(L"--told");
    if (auto w = FindWindowW(HubClass, nullptr)) PostMessageW(w, WM_OPEN, how == L"updated" ? 20 : how == L"current" ? 21 : 22, 0);
    return 0;
  }
  if (has(L"--restart-explorer")) { auto w = FindWindowW(HubClass, nullptr); if (w) PostMessageW(w, WM_OPEN, 23, 0); return w ? 0 : 5; }
  int again = _wtoi(after(L"--again").c_str());
  if (has(L"--guard")) return NativeTaskbar::guard(DWORD(_wtoi(after(L"--guard").c_str())), HubClass, again, has(L"--keep-windows-key") ? L"--dock --keep-windows-key" : L"--dock");
  if (has(L"--restore-taskbar")) { NativeTaskbar::restore(); return 0; }
  if (has(L"--open")) {
    auto w = FindWindowW(HubClass, nullptr);
    if (!w) return 5;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    AllowSetForegroundWindow(pid);
    auto page = after(L"--open");
    PostMessageW(w, WM_OPEN, page == L"lights" ? 1 : page == L"light-settings" ? 10 : page == L"settings" ? 11 : page == L"search" ? 2 : page == L"start" ? 3 : page == L"notifications" ? 4 : page == L"calendar" ? 5 : page == L"downloads" ? 6 : page == L"plugin" ? 7 : page == L"tray" ? 8 : page == L"activity" ? 9 : 0, 0);
    return 0;
  }
  wchar_t exe[MAX_PATH]{};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring here = exe;
  here.resize(here.rfind(L'\\'));
  auto custom = after(L"--theme");
  auto theme = Theme::load(custom.empty() ? here + L"\\..\\state.json" : custom);
  if (has(L"--preview")) { preview(after(L"--preview"), theme, after(L"--programs")); return 0; }
  if (auto log = after(L"--log"); !log.empty()) { trace_file = _wfsopen(log.c_str(), L"a", _SH_DENYNO); SetUnhandledExceptionFilter(crashed); }
  if (auto p = after(L"--lights"); !p.empty()) Lights::pipe = L"\\\\.\\pipe\\" + p;
  bool smoke = has(L"--smoke");
  auto one = CreateMutexW(nullptr, TRUE, smoke ? L"Local\\Luma.Shell.Smoke" : L"Local\\Luma.Shell");
  if (!one || GetLastError() == ERROR_ALREADY_EXISTS) return 0;
  Shell shell(inst, theme, smoke, has(L"--dock"), !has(L"--keep-windows-key"), again);
  if (smoke) {
    shell.build(); // Rebuild path, as after a display change.
    for (auto& b : shell.bars) { b->paint(); if (b->primary) shell.toggle_flyout(*b); }
    if (!shell.flyout) return 4;
    shell.go(Page::Lights, true); shell.go(Page::Scenes, true); shell.go(Page::Overview, false);
    shell.show_volume();
    shell.notice(L"Test", L"12:00");
    for (auto& b : shell.bars) if (b->primary) for (auto p : {Page::Notes, Page::Calendar, Page::Downloads, Page::Plugin, Page::Tray, Page::Activity, Page::Settings, Page::Overview}) {
      shell.toggle_flyout(*b, p);
      if (!shell.flyout || shell.model.page != p) return 8;
      if (p == Page::Activity) for (int tab : {1, 2, 3, 4, 0}) { shell.act({{}, Act::ActivityTab, tab}); shell.paint_flyout(); }
      if (p == Page::Calendar) { for (auto a : {Act::Month, Act::Today}) shell.act({{}, a, 1}); shell.type(); shell.model.field = L"9:05 Test"; shell.commit(true, true); if (shell.model.events.empty() || shell.model.events[0].minute != 545) return 9; }
    }
    shell.search->toggle(true);
    SendMessageW(shell.search->wnd, WM_TIMER, TimerIcons, 0);
    if (shell.search->query.all.empty()) return 10;
    shell.search->paint();
    for (wchar_t c : std::wstring(L"set")) SendMessageW(shell.search->wnd, WM_CHAR, c, 0);
    if (shell.search->query.list().empty()) return 11;
    shell.search->toggle();
    if (!shell.search->wnd || shell.search->query.start) return 6;
    for (wchar_t c : std::wstring(L"set")) SendMessageW(shell.search->wnd, WM_CHAR, c, 0);
    if (shell.search->query.found.empty()) return 7;
    shell.act({{}, Act::LumaAI});
    if (!shell.search->wnd || !shell.search->query.ai) return 12;
    for (wchar_t c : std::wstring(L"set")) SendMessageW(shell.search->wnd, WM_CHAR, c, 0);
    shell.search->paint();
    if (shell.search->query.text != L"set" || !shell.search->query.found.empty()) return 13;
    SetTimer(shell.hub, 9, (std::max)(6, _wtoi(after(L"--smoke").c_str())) * 1000, [](HWND w, UINT, UINT_PTR, DWORD) { PostMessageW(w, WM_CLOSE, 0, 0); });
  }
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0) > 0) {
    double before = now_ms();
    Slow::reset();
    TranslateMessage(&m);
    DispatchMessageW(&m);
    // Anything that holds the bar up is written down, with the message's number and nothing else.
    // "late" is a screen that took no new picture for that long, while Luma went on.
    if (double took = now_ms() - before; (took > 400 || Slow::late > 400) && !smoke && !shell.folder.empty() && m.message != WM_RBUTTONUP) {
      FILE* f = nullptr;
      if (!_wfopen_s(&f, (shell.folder + L"\\slow.txt").c_str(), L"a") && f) {
        wchar_t c[64]{};
        GetClassNameW(m.hwnd, c, 64);
        SYSTEMTIME t;
        GetLocalTime(&t);
        fwprintf(f, L"%04d-%02d-%02d %02d:%02d:%02d %ls message %u/%llu took %.0f ms, %hs %.0f ms, late %.0f ms\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, c, m.message, ULONGLONG(m.wParam) & 0xFFFF, took,
          Slow::worst > 1 ? Slow::part : "drawing", Slow::worst, Slow::late);
        fclose(f);
      }
    }
  }
  if (smoke) {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    PROCESS_MEMORY_COUNTERS_EX p{sizeof p};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p), sizeof p);
    FILE* f = nullptr;
    if (!_wfopen_s(&f, (here + L"\\smoke.txt").c_str(), L"w") && f) {
      fprintf(f, "bars=%zu cpu_ms=%lu private_mb=%zu working_mb=%zu\n", shell.bars.size(),
        (k.dwLowDateTime + u.dwLowDateTime) / 10000, p.PrivateUsage >> 20, p.WorkingSetSize >> 20);
      fclose(f);
    }
  }
  return int(m.wParam);
}
// With --log, a crash leaves its position as offsets into this exe (look them up in luma-shell.map).
LONG WINAPI crashed(EXCEPTION_POINTERS* e) {
  auto base = ULONG64(GetModuleHandleW(nullptr));
  trace("crash %lx at %llx", e->ExceptionRecord->ExceptionCode, ULONG64(e->ExceptionRecord->ExceptionAddress) - base);
  CONTEXT c = *e->ContextRecord;
  for (int i = 0; i < 24 && c.Rip; i++) {
    ULONG64 image = 0, frame = 0;
    void* data = nullptr;
    if (auto f = RtlLookupFunctionEntry(c.Rip, &image, nullptr)) RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Rip, f, &c, &data, &frame, nullptr);
    else { c.Rip = *reinterpret_cast<ULONG64*>(c.Rsp); c.Rsp += 8; }
    if (image == base || c.Rip - base < 0x1000000) trace("  from %llx", c.Rip - base);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    // Keeps COM up for worker threads. Without it Windows builds and drops it for each one and leaves threads behind.
    CO_MTA_USAGE_COOKIE keep{};
    CoIncrementMTAUsage(&keep);
    int n = 0;
    auto v = CommandLineToArgvW(GetCommandLineW(), &n);
    std::vector<std::wstring> args(v + 1, v + n);
    LocalFree(v);
    return run(inst, args);
  } catch (winrt::hresult_error const& e) {
    OutputDebugStringW(e.message().c_str());
    return e.code();
  } catch (...) { return 1; }
}
