// Where the Model's data comes from. Documented, event-driven APIs unless marked.
#pragma once
#include "view.hpp"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <atomic>
#include <bluetoothapis.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
namespace luma {
constexpr UINT WM_AUDIO = WM_APP + 1, WM_NETWORK = WM_APP + 2, WM_DESKTOPS = WM_APP + 3, WM_LIGHTS = WM_APP + 4, WM_MEDIA = WM_APP + 5, WM_RADIO = WM_APP + 11;

// UNDOCUMENTED, replaceable: Windows has no public API to choose the output device. This is the interface its own settings use.
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) OutputPolicy : IUnknown {
  virtual HRESULT __stdcall u0() = 0; virtual HRESULT __stdcall u1() = 0; virtual HRESULT __stdcall u2() = 0; virtual HRESULT __stdcall u3() = 0; virtual HRESULT __stdcall u4() = 0;
  virtual HRESULT __stdcall u5() = 0; virtual HRESULT __stdcall u6() = 0; virtual HRESULT __stdcall u7() = 0; virtual HRESULT __stdcall u8() = 0; virtual HRESULT __stdcall u9() = 0;
  virtual HRESULT __stdcall SetDefaultEndpoint(LPCWSTR id, ERole role) = 0;
};

class Audio {
  std::vector<Output> outputs;
  HWND owner;
  com_ptr<IMMDeviceEnumerator> devices;
  com_ptr<IAudioEndpointVolume> endpoint;
  struct Events : winrt::implements<Events, IAudioEndpointVolumeCallback, IMMNotificationClient> {
    HWND wnd;
    explicit Events(HWND w) : wnd(w) {}
    HRESULT __stdcall OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) noexcept override { PostMessageW(wnd, WM_AUDIO, 0, 0); return S_OK; }
    HRESULT __stdcall OnDefaultDeviceChanged(EDataFlow f, ERole r, LPCWSTR) noexcept override {
      if (f == eRender && r == eConsole) PostMessageW(wnd, WM_AUDIO, 1, 0);
      return S_OK;
    }
    HRESULT __stdcall OnDeviceStateChanged(LPCWSTR, DWORD) noexcept override { PostMessageW(wnd, WM_AUDIO, 1, 0); return S_OK; } // Something was plugged in or out.
    HRESULT __stdcall OnDeviceAdded(LPCWSTR) noexcept override { return S_OK; }
    HRESULT __stdcall OnDeviceRemoved(LPCWSTR) noexcept override { return S_OK; }
    HRESULT __stdcall OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) noexcept override { return S_OK; }
  };
  com_ptr<Events> events;
  bool looking = false, again = false, muted = false;
  float volume = 0;
 public:
  struct State { com_ptr<IAudioEndpointVolume> endpoint; std::vector<Output> outputs; float volume = 0; bool muted = false; };
  explicit Audio(HWND w) : owner(w), events(winrt::make_self<Events>(w)) {
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(devices.put()))))
      devices->RegisterEndpointNotificationCallback(events.get());
    take(look(devices, events)); // Only at the start; later changes go through open().
  }
  ~Audio() {
    if (endpoint) endpoint->UnregisterControlChangeNotify(events.get());
    if (devices) devices->UnregisterEndpointNotificationCallback(events.get());
  }
  // Devices that come and go can keep Windows' sound service busy for seconds, so it is asked on a thread of its own.
  // Replies with WM_AUDIO 2 and an owned State, for take().
  void open() {
    if (looking) { again = true; return; }
    looking = true;
    std::thread([w = owner, devices = devices, events = events] {
      auto s = new State(look(devices, events));
      if (!PostMessageW(w, WM_AUDIO, 2, LPARAM(s))) delete s;
    }).detach();
  }
  void take(State s) {
    if (auto old = std::exchange(endpoint, std::move(s.endpoint))) std::thread([old, events = events] { old->UnregisterControlChangeNotify(events.get()); }).detach();
    outputs = std::move(s.outputs); volume = s.volume; muted = s.muted;
    looking = false;
    if (std::exchange(again, false)) open(); // Something changed meanwhile.
  }
  static State look(com_ptr<IMMDeviceEnumerator> const& devices, com_ptr<Events> const& events) {
    State s;
    com_ptr<IMMDevice> current;
    if (devices && SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, current.put())) &&
        FAILED(current->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, s.endpoint.put_void()))) s.endpoint = nullptr;
    BOOL mute = FALSE;
    if (s.endpoint) s.endpoint->RegisterControlChangeNotify(events.get()); // First, so no change is missed.
    if (s.endpoint && (FAILED(s.endpoint->GetMasterVolumeLevelScalar(&s.volume)) || FAILED(s.endpoint->GetMute(&mute)))) { s.endpoint->UnregisterControlChangeNotify(events.get()); s.endpoint = nullptr; }
    s.muted = mute;
    auto id = [](IMMDevice* d) { LPWSTR s = nullptr; std::wstring out; if (d && SUCCEEDED(d->GetId(&s))) { out = s; CoTaskMemFree(s); } return out; };
    com_ptr<IMMDeviceCollection> all;
    UINT n = 0;
    if (!devices || FAILED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, all.put())) || FAILED(all->GetCount(&n))) return s;
    static constexpr PROPERTYKEY Name{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14}; // PKEY_Device_FriendlyName
    for (UINT i = 0; i < n; i++) {
      com_ptr<IMMDevice> d;
      com_ptr<IPropertyStore> store;
      if (FAILED(all->Item(i, d.put())) || FAILED(d->OpenPropertyStore(STGM_READ, store.put()))) continue;
      PROPVARIANT v;
      PropVariantInit(&v);
      if (SUCCEEDED(store->GetValue(Name, &v)) && v.vt == VT_LPWSTR) s.outputs.push_back({id(d.get()), v.pwszVal, id(d.get()) == id(current.get())});
      PropVariantClear(&v);
    }
    return s;
  }
  // For everything, as in Windows' own settings: media, system sounds and calls.
  static bool choose(std::wstring const& id) {
    static constexpr GUID Client{0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
    com_ptr<OutputPolicy> p;
    if (FAILED(CoCreateInstance(Client, nullptr, CLSCTX_ALL, __uuidof(OutputPolicy), p.put_void()))) return false;
    bool ok = true;
    for (auto role : {eConsole, eMultimedia, eCommunications}) ok &= SUCCEEDED(p->SetDefaultEndpoint(id.c_str(), role));
    return ok;
  }
  void level() { BOOL mute = FALSE; if (endpoint && SUCCEEDED(endpoint->GetMasterVolumeLevelScalar(&volume)) && SUCCEEDED(endpoint->GetMute(&mute))) muted = mute; }
  void read(Model& m) const {
    m.audio = endpoint != nullptr; m.volume = volume; m.muted = muted;
    m.outputs = outputs;
  }
  void set(float v) {
    if (!endpoint) return;
    endpoint->SetMasterVolumeLevelScalar(std::clamp(v, 0.f, 1.f), nullptr);
    endpoint->SetMute(FALSE, nullptr);
  }
  void mute(bool on) { if (endpoint) endpoint->SetMute(on, nullptr); }
};

class Network {
  using Info = winrt::Windows::Networking::Connectivity::NetworkInformation;
  winrt::event_token token;
 public:
  explicit Network(HWND w) { try { token = Info::NetworkStatusChanged([w](auto&&) { PostMessageW(w, WM_NETWORK, 0, 0); }); } catch (...) {} } // The service may still be starting at sign-in.
  ~Network() { if (token) Info::NetworkStatusChanged(token); }
  struct State { Net net = Net::None; std::wstring name = L"Offline"; };
  static State look() {
    State s;
    try {
      if (auto p = Info::GetInternetConnectionProfile()) {
        s.net = p.IsWlanConnectionProfile() ? Net::Wifi : Net::Wired;
        s.name = p.ProfileName();
      }
    } catch (...) {}
    return s;
  }
  // Just after sleep the answer can take seconds. Replies with WM_NETWORK 1 and an owned State, for take().
  void ask(HWND w) {
    if (looking) { again = true; return; }
    looking = true;
    std::thread([w] {
      auto s = new State(look());
      if (!PostMessageW(w, WM_NETWORK, 1, LPARAM(s))) delete s;
    }).detach();
  }
  void take(HWND w, State s, Model& m) {
    m.net = s.net; m.network = std::move(s.name);
    looking = false;
    if (std::exchange(again, false)) ask(w);
  }
 private:
  bool looking = false, again = false;
};

// Graphics card and network, from Windows' performance counters. On a thread of its own, as reading them can take a while.
class Counters {
  struct Data { std::mutex lock; std::condition_variable wake; bool ask = false, quit = false; std::atomic<float> gpu = -1, down = 0, up = 0, disk = 0; };
  std::shared_ptr<Data> d = std::make_shared<Data>();
  static float add(PDH_HCOUNTER c, bool sum) { // All instances together, or the busiest one. -1: no such counter.
    DWORD bytes = 0, n = 0;
    if (!c || PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &n, nullptr) != LONG(PDH_MORE_DATA)) return -1;
    std::vector<BYTE> room(bytes);
    auto all = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(room.data());
    if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &n, all)) return -1;
    double out = 0;
    for (DWORD i = 0; i < n; i++) if (auto& v = all[i].FmtValue; v.CStatus == PDH_CSTATUS_VALID_DATA || v.CStatus == PDH_CSTATUS_NEW_DATA) out = sum ? out + v.doubleValue : (std::max)(out, v.doubleValue);
    return float(out);
  }
  static void work(std::shared_ptr<Data> d) {
    PDH_HQUERY q = nullptr;
    PDH_HCOUNTER gpu = nullptr, down = nullptr, up = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &q)) return;
    if (PdhAddEnglishCounterW(q, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &gpu)) gpu = nullptr;
    if (PdhAddEnglishCounterW(q, L"\\Network Interface(*)\\Bytes Received/sec", 0, &down)) down = nullptr;
    if (PdhAddEnglishCounterW(q, L"\\Network Interface(*)\\Bytes Sent/sec", 0, &up)) up = nullptr;
    for (;;) {
      { std::unique_lock l(d->lock); d->wake.wait(l, [&] { return d->ask || d->quit; }); if (d->quit) break; d->ask = false; }
      ULARGE_INTEGER free{}, size{};
      if (GetDiskFreeSpaceExW(nullptr, nullptr, &size, &free) && size.QuadPart) d->disk = 1 - float(double(free.QuadPart) / double(size.QuadPart));
      if (PdhCollectQueryData(q)) continue;
      float g = add(gpu, true); // One entry for each program.
      d->gpu = g < 0 ? -1 : (std::min)(g / 100, 1.f);
      d->down = (std::max)(0.f, add(down, false)); d->up = (std::max)(0.f, add(up, false)); // Virtual adapters repeat the real one's traffic.
    }
    PdhCloseQuery(q);
  }
 public:
  Counters() { std::thread([d = d] { work(d); }).detach(); }
  ~Counters() { { std::scoped_lock l(d->lock); d->quit = true; } d->wake.notify_all(); }
  // Takes the last values and asks for the next, so nothing runs while nobody looks.
  void read(Model& m) { m.gpu = d->gpu; m.down = d->down; m.up = d->up; m.disk = d->disk; { std::scoped_lock l(d->lock); d->ask = true; } d->wake.notify_all(); }
};

class Load {
  ULONGLONG idle = 0, total = 0;
  Counters counters;
 public:
  void read(Model& m) {
    auto n = [](FILETIME f) { return ULONGLONG(f.dwHighDateTime) << 32 | f.dwLowDateTime; };
    FILETIME i, k, u;
    if (GetSystemTimes(&i, &k, &u)) {
      ULONGLONG t = n(k) + n(u); // Kernel time already includes idle time.
      if (total && t > total) m.cpu = std::clamp(1 - float(n(i) - idle) / float(t - total), 0.f, 1.f);
      idle = n(i); total = t;
    }
    MEMORYSTATUSEX s{sizeof s};
    if (GlobalMemoryStatusEx(&s)) m.memory = s.dwMemoryLoad / 100.f;
    SYSTEM_POWER_STATUS p{};
    m.battery = GetSystemPowerStatus(&p) && !(p.BatteryFlag & 128) && p.BatteryLifePercent <= 100 ? p.BatteryLifePercent : -1;
    counters.read(m);
    float now[] = {m.cpu, (std::max)(m.gpu, 0.f), m.memory, m.down + m.up};
    for (int j = 0; j < 4; j++) { auto& past = m.past[j]; past.push_back(now[j]); if (past.size() > Model::Past) past.erase(past.begin()); }
  }
};

inline void key_chord(std::initializer_list<WORD> keys) {
  std::vector<INPUT> in;
  auto add = [&](WORD vk, DWORD up) {
    INPUT i{INPUT_KEYBOARD};
    i.ki.wVk = vk;
    i.ki.dwFlags = up | (vk == VK_LWIN || vk == VK_LEFT || vk == VK_RIGHT ? KEYEVENTF_EXTENDEDKEY : 0);
    in.push_back(i);
  };
  for (auto k : keys) add(k, 0);
  for (auto i = keys.end(); i != keys.begin();) add(*--i, KEYEVENTF_KEYUP);
  SendInput(UINT(in.size()), in.data(), sizeof(INPUT));
}

// UNDOCUMENTED, replaceable: Windows has no public API to list or switch virtual
// desktops. This reads Explorer's registry state and switches with its own
// Ctrl+Win+Arrow shortcut. If the layout changes, the bar shows one desktop.
class Desktops {
  HKEY key = nullptr;
  HANDLE changed = nullptr, wait = nullptr;
  HWND owner;
  void arm() { if (key) RegNotifyChangeKeyValue(key, FALSE, REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC, changed, TRUE); }
 public:
  explicit Desktops(HWND w) : owner(w) {
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops", 0, KEY_READ, &key)) { key = nullptr; return; }
    changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    arm();
    RegisterWaitForSingleObject(&wait, changed, [](void* p, BOOLEAN) {
      auto self = static_cast<Desktops*>(p);
      self->arm();
      PostMessageW(self->owner, WM_DESKTOPS, 0, 0);
    }, this, INFINITE, WT_EXECUTEDEFAULT);
  }
  ~Desktops() {
    if (wait) UnregisterWaitEx(wait, INVALID_HANDLE_VALUE);
    if (key) RegCloseKey(key);
    if (changed) CloseHandle(changed);
  }
  void read(Model& m) {
    m.desktops = 1; m.current = 0;
    if (!key) return;
    GUID now{}, ids[64]{};
    DWORD a = sizeof now, b = sizeof ids;
    if (RegGetValueW(key, nullptr, L"VirtualDesktopIDs", RRF_RT_REG_BINARY, nullptr, ids, &b) || b < sizeof(GUID)) return;
    m.desktops = int(b / sizeof(GUID));
    if (RegGetValueW(key, nullptr, L"CurrentVirtualDesktop", RRF_RT_REG_BINARY, nullptr, &now, &a)) return;
    for (int i = 0; i < m.desktops; i++) if (ids[i] == now) m.current = i;
  }
  static void go(Model const& m, int target) {
    for (int i = m.current; i != target; i += target > i ? 1 : -1)
      key_chord({VK_CONTROL, VK_LWIN, WORD(target > i ? VK_RIGHT : VK_LEFT)});
  }
};

// What is playing, from the same documented source as Windows' own media controls. Works with any
// player or browser that reports to it. One worker thread does all the talking and waiting: a player
// that does not answer can hold that thread up, but never Luma's windows.
class Media {
 public:
  struct State { std::wstring track, artist; bool playing = false; com_ptr<IWICBitmap> cover; double at = 0, length = 0; }; // Seconds. length 0: the player does not tell.
  explicit Media(HWND w) : d(std::make_shared<Data>()) { d->wnd = w; std::thread([d = d] { work(d); }).detach(); }
  ~Media() { { std::scoped_lock l(d->lock); d->wnd = nullptr; } d->wake.notify_all(); }
  void toggle() { send(0); }
  void back() { send(-1); }
  void skip() { send(1); }
 private:
  using Manager = winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
  using Session = winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
  struct Data { std::mutex lock; std::condition_variable wake; HWND wnd = nullptr; bool changed = true, fresh = true; std::vector<int> presses; }; // fresh: the cover has to be read again
  std::shared_ptr<Data> d;
  void send(int press) { { std::scoped_lock l(d->lock); if (d->presses.size() < 8) d->presses.push_back(press); } d->wake.notify_all(); }
  static com_ptr<IWICBitmap> picture(winrt::Windows::Storage::Streams::IRandomAccessStreamReference const& from) {
    using winrt::Windows::Foundation::AsyncStatus;
    if (!from) return nullptr;
    auto open = from.OpenReadAsync();
    if (open.wait_for(std::chrono::seconds(3)) != AsyncStatus::Completed) return nullptr;
    auto stream = open.GetResults();
    auto size = uint32_t((std::min)(stream.Size(), uint64_t(16) << 20));
    winrt::Windows::Storage::Streams::DataReader reader(stream);
    auto load = reader.LoadAsync(size);
    if (!size || load.wait_for(std::chrono::seconds(3)) != AsyncStatus::Completed) return nullptr;
    std::vector<uint8_t> bytes(load.GetResults());
    reader.ReadBytes(bytes);
    auto wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    com_ptr<IWICStream> in;
    com_ptr<IWICBitmapDecoder> file;
    com_ptr<IWICBitmapFrameDecode> frame;
    com_ptr<IWICBitmapClipper> square;
    com_ptr<IWICBitmapScaler> scaled;
    com_ptr<IWICFormatConverter> flat;
    com_ptr<IWICBitmap> out;
    UINT w = 0, h = 0;
    check_hresult(wic->CreateStream(in.put()));
    check_hresult(in->InitializeFromMemory(bytes.data(), DWORD(bytes.size())));
    check_hresult(wic->CreateDecoderFromStream(in.get(), nullptr, WICDecodeMetadataCacheOnDemand, file.put()));
    check_hresult(file->GetFrame(0, frame.put()));
    check_hresult(frame->GetSize(&w, &h));
    int side = int((std::min)(w, h));
    WICRect middle{int(w - side) / 2, int(h - side) / 2, side, side};
    check_hresult(wic->CreateBitmapClipper(square.put()));
    check_hresult(square->Initialize(frame.get(), &middle));
    check_hresult(wic->CreateBitmapScaler(scaled.put()));
    check_hresult(scaled->Initialize(square.get(), 96, 96, WICBitmapInterpolationModeFant));
    check_hresult(wic->CreateFormatConverter(flat.put()));
    check_hresult(flat->Initialize(scaled.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
    check_hresult(wic->CreateBitmapFromSource(flat.get(), WICBitmapCacheOnLoad, out.put())); // Decodes here, while the bytes are still there.
    return out;
  }
  static void work(std::shared_ptr<Data> d) {
    auto renewed = [weak = std::weak_ptr(d)](auto&&, auto&&) { if (auto d = weak.lock()) { { std::scoped_lock l(d->lock); d->changed = d->fresh = true; } d->wake.notify_all(); } };
    com_ptr<IWICBitmap> cover;
    auto changed = [weak = std::weak_ptr(d)](auto&&, auto&&) { if (auto d = weak.lock()) { { std::scoped_lock l(d->lock); d->changed = true; } d->wake.notify_all(); } };
    Manager manager{nullptr};
    Session session{nullptr};
    winrt::event_token props, play, line;
    for (;;) {
      std::vector<int> presses;
      bool fresh;
      HWND w;
      {
        std::unique_lock l(d->lock);
        d->wake.wait(l, [&] { return !d->wnd || d->changed || !d->presses.empty(); });
        if (!d->wnd) return;
        w = d->wnd; d->changed = false; fresh = std::exchange(d->fresh, false); presses.swap(d->presses);
      }
      try {
        if (!manager) { manager = Manager::RequestAsync().get(); manager.CurrentSessionChanged(changed); }
        for (int p : presses) if (session) { if (!p) session.TryTogglePlayPauseAsync(); else if (p < 0) session.TrySkipPreviousAsync(); else session.TrySkipNextAsync(); }
        auto now = manager.GetCurrentSession();
        if (now != session) {
          try { if (session) { session.MediaPropertiesChanged(props); session.PlaybackInfoChanged(play); session.TimelinePropertiesChanged(line); } } catch (...) {}
          session = now;
          if (now) { props = now.MediaPropertiesChanged(renewed); play = now.PlaybackInfoChanged(changed); line = now.TimelinePropertiesChanged(changed); }
          fresh = true;
        }
        auto s = std::make_unique<State>();
        if (now) {
          auto ask = now.TryGetMediaPropertiesAsync();
          if (ask.wait_for(std::chrono::seconds(3)) != winrt::Windows::Foundation::AsyncStatus::Completed) continue;
          auto p = ask.GetResults();
          if (!p) continue;
          s->track = p.Title(); s->artist = p.Artist();
          auto info = now.GetPlaybackInfo(); // Null, like the times below, when the player is just closing.
          s->playing = info && info.PlaybackStatus() == winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
          if (fresh) { cover = nullptr; try { cover = picture(p.Thumbnail()); } catch (...) {} } // Not every player has one.
          s->cover = cover;
          if (auto t = now.GetTimelineProperties()) {
          auto seconds = [](auto v) { return std::chrono::duration<double>(v).count(); };
          s->length = (std::max)(0., seconds(t.EndTime() - t.StartTime()));
          s->at = seconds(t.Position() - t.StartTime());
          if (s->playing) s->at += std::clamp(seconds(winrt::clock::now() - t.LastUpdatedTime()), 0., s->length); // The position is as old as its time stamp.
          s->at = std::clamp(s->at, 0., s->length);
          }
        }
        if (PostMessageW(w, WM_MEDIA, 0, LPARAM(s.get()))) s.release();
      } catch (...) { session = nullptr; } // A player that just closed, or a Windows edition without media features.
      Sleep(60); // Players report one change in several pieces.
    }
  }
};
inline int bluetooth_on() {
  BLUETOOTH_FIND_RADIO_PARAMS p{sizeof p};
  HANDLE radio = nullptr;
  auto find = BluetoothFindFirstRadio(&p, &radio);
  if (!find) return -1;
  CloseHandle(radio);
  BluetoothFindRadioClose(find);
  return 1;
}
// Replies with WM_RADIO and the answer.
inline void ask_bluetooth(HWND w) { std::thread([w] { PostMessageW(w, WM_RADIO, WPARAM(bluetooth_on()), 0); }).detach(); }

// Lighting stays in Light Control, the only program that talks to the lights. Luma sends it one JSON
// request at a time over a local pipe and gets the whole state back. See lightcontrol/LightHub.cs.
class Lights {
 public:
  struct Reply { bool online = false, refused = false, dirty = false; std::vector<Light> lights, open; std::vector<Scene> scenes, removed; std::wstring scene; int about = 0; std::wstring match; bool gaming = false; std::wstring game; std::vector<Fx> effects; FxPage fx; }; // about: 0 the lights, 1 the effects, 2 one effect
  static inline std::wstring pipe = L"\\\\.\\pipe\\LightControl.v1";
  using Json = winrt::Windows::Data::Json::JsonValue;
  static void send(HWND w, std::wstring request) {
    std::thread([w, request] {
      auto r = new Reply(call(request));
      if (!PostMessageW(w, WM_LIGHTS, 0, LPARAM(r))) delete r;
    }).detach();
  }
  static std::wstring make(wchar_t const* op, std::wstring const& id = L"", wchar_t const* field = nullptr, winrt::Windows::Data::Json::IJsonValue const& value = nullptr) {
    winrt::Windows::Data::Json::JsonObject o;
    o.Insert(L"op", Json::CreateStringValue(op));
    if (!id.empty()) o.Insert(L"id", Json::CreateStringValue(id));
    if (field) o.Insert(field, value);
    return std::wstring(o.Stringify());
  }
  static std::wstring make_in(std::wstring const& scene, std::wstring const& light, wchar_t const* field, winrt::Windows::Data::Json::IJsonValue const& value) {
    auto o = winrt::Windows::Data::Json::JsonObject::Parse(make(L"scene.light", scene, field, value));
    o.Insert(L"light", text(light));
    return std::wstring(o.Stringify());
  }
  static winrt::Windows::Data::Json::IJsonValue colors(std::vector<unsigned> const& all) {
    winrt::Windows::Data::Json::JsonArray a;
    for (auto c : all) a.Append(rgb(c));
    return a;
  }
  static Json text(std::wstring const& s) { return Json::CreateStringValue(s); }
  static Json number(double n) { return Json::CreateNumberValue(n); }
  static std::wstring set_fx(std::wstring const& id, std::wstring const& key, winrt::Windows::Data::Json::IJsonValue const& value, std::wstring const& light, wchar_t const* op = L"effect.set") {
    winrt::Windows::Data::Json::JsonObject o, all;
    o.Insert(key, value);
    all.Insert(L"op", text(op)); all.Insert(L"id", text(id)); all.Insert(L"values", o);
    if (!light.empty()) all.Insert(L"light", text(light)); // only for this one
    return std::wstring(all.Stringify());
  }
  // Presses a button on one of the settings pages. path: the file that was picked for it.
  static std::wstring press(std::wstring const& page, std::wstring const& key, std::wstring const& path = L"") {
    auto o = winrt::Windows::Data::Json::JsonObject::Parse(make(L"setup.do", page, L"key", text(key)));
    if (!path.empty()) o.Insert(L"path", text(path));
    return std::wstring(o.Stringify());
  }
  static winrt::Windows::Data::Json::JsonArray numbers(float const* v, int n) {
    winrt::Windows::Data::Json::JsonArray a;
    for (int i = 0; i < n; i++) a.Append(Json::CreateNumberValue(std::round(v[i] * 100) / 100));
    return a;
  }
  static Json flag(bool b) { return Json::CreateBooleanValue(b); }
  static Json rgb(unsigned c) { wchar_t hex[8]; swprintf_s(hex, L"#%06X", c & 0xffffff); return text(hex); }
 private:
  static unsigned hex(winrt::hstring const& s) { return unsigned(std::stoul(std::wstring(s).substr(1), nullptr, 16)) & 0xffffff; }
  static void look(Light& l, winrt::Windows::Data::Json::JsonObject const& o) {
    l.on = o.GetNamedBoolean(L"on"); l.color = hex(o.GetNamedString(L"color"));
    l.brightness = std::clamp(int(o.GetNamedNumber(L"brightness")), 0, 100);
    l.kelvin = int(o.GetNamedNumber(L"kelvin", 0));
    if (l.kelvin) l.kelvin = std::clamp(l.kelvin, KelvinLow, KelvinHigh);
    l.follow = o.GetNamedBoolean(L"ambient", false); l.effect = o.GetNamedString(L"effect", L""); l.effect_name = o.GetNamedString(L"effectName", L"");
    l.speed = std::clamp(int(o.GetNamedNumber(L"speed", 40)), 1, 100);
    l.palette.clear();
    for (auto v : o.GetNamedArray(L"palette", {})) l.palette.push_back(hex(v.GetString()));
  }
  static Reply call(std::wstring const& request) {
    using namespace winrt::Windows::Data::Json;
    Reply r;
    auto in = winrt::to_string(request);
    std::string out(65536, 0);
    DWORD n = 0;
    if (!CallNamedPipeW(pipe.c_str(), in.data(), DWORD(in.size()), out.data(), DWORD(out.size()), &n, 1000)) return r;
    out.resize(n);
    try {
      auto all = JsonObject::Parse(winrt::to_hstring(out));
      if (all.HasKey(L"error") && !all.HasKey(L"settings")) { r.online = r.refused = true; return r; }
      if (all.HasKey(L"effects")) {
        for (auto v : all.GetNamedArray(L"effects")) {
          auto o = v.GetObject();
          r.effects.push_back({std::wstring(o.GetNamedString(L"id")), std::wstring(o.GetNamedString(L"title")), std::wstring(o.GetNamedString(L"by", L"")), o.GetNamedBoolean(L"favorite", false), int(o.GetNamedNumber(L"missing", 0))});
        }
        r.online = true; r.about = 1;
        return r;
      }
      if (all.HasKey(L"settings")) {
        r.fx.id = all.GetNamedString(L"id"); r.fx.title = all.GetNamedString(L"title"); r.fx.light = all.GetNamedString(L"light", L""); r.fx.own = all.GetNamedBoolean(L"own", false); r.fx.error = all.GetNamedString(L"error", L""); r.fx.note = all.GetNamedString(L"note", L""); r.fx.picked = all.GetNamedBoolean(L"picked", false);
        for (auto v : all.GetNamedArray(L"missing")) r.fx.missing += (r.fx.missing.empty() ? L"" : L", ") + std::wstring(v.GetString());
        for (auto v : all.GetNamedArray(L"settings")) {
          auto o = v.GetObject(); auto now = o.GetNamedValue(L"value", JsonValue::CreateNullValue());
          FxSetting s;
          s.key = o.GetNamedString(L"key"); s.label = o.GetNamedString(L"label"); s.type = o.GetNamedString(L"type");
          s.min = o.GetNamedNumber(L"min", 0); s.max = o.GetNamedNumber(L"max", 100); s.step = o.GetNamedNumber(L"step", 0); s.hint = o.GetNamedString(L"hint", L"");
          for (auto c : o.GetNamedArray(L"values", {})) s.values.push_back(std::wstring(c.GetString()));
          if (s.type == L"screens") for (auto& line : s.values) { // id|x|y|width|height|main|name
            Screen one; wchar_t id[65]{}; int main = 0, at = 0;
            if (s.screens.size() < 16 && swscanf_s(line.c_str(), L"%64[^|]|%d|%d|%d|%d|%d|%n", id, unsigned(std::size(id)), &one.x, &one.y, &one.w, &one.h, &main, &at) == 6 && at && one.w > 0 && one.h > 0) {
              one.id = id; one.main = main != 0; one.name = line.substr(at); s.screens.push_back(one);
            }
          }
          if (now.ValueType() == JsonValueType::Number) s.number = now.GetNumber();
          else if (now.ValueType() == JsonValueType::Boolean) s.number = now.GetBoolean();
          else if (now.ValueType() == JsonValueType::String) s.text = now.GetString();
          if (s.type == L"color") { s.color = hex(winrt::hstring(s.text)); float v_ = 0; to_hsv(s.color, s.hue, s.sat, v_); s.val = v_; }
          r.fx.settings.push_back(s);
        }
        r.online = true; r.about = 2;
        return r;
      }
      for (auto v : all.GetNamedArray(L"devices")) {
        auto o = v.GetObject();
        Light l;
        l.id = o.GetNamedString(L"id"); l.name = o.GetNamedString(L"name");
        l.online = o.GetNamedBoolean(L"online", true); l.icon = o.GetNamedString(L"icon", L"bulb");
        l.area = o.GetNamedString(L"area", L"all"); l.split = o.GetNamedBoolean(L"split", false); l.flip = o.GetNamedBoolean(L"flip", false);
        l.usb = o.GetNamedBoolean(L"usb", false); l.own = o.GetNamedBoolean(L"own", false); l.screen = o.GetNamedBoolean(L"screen", false); l.busy = o.GetNamedString(L"busy", L"");
        if (auto g = o.GetNamedArray(L"gain", {}); g.Size() == 3) for (int i = 0; i < 3; i++) l.match[i] = float(g.GetNumberAt(i));
        l.match[3] = float(o.GetNamedNumber(L"vivid", 100) / 200);
        look(l, o.GetNamedObject(L"look"));
        r.lights.push_back(l);
      }
      if (all.HasKey(L"removed")) for (auto v : all.GetNamedArray(L"removed"))
        r.removed.push_back({std::wstring(v.GetObject().GetNamedString(L"id")), std::wstring(v.GetObject().GetNamedString(L"name"))});
      for (auto v : all.GetNamedArray(L"scenes")) r.scenes.push_back({std::wstring(v.GetObject().GetNamedString(L"id")), std::wstring(v.GetObject().GetNamedString(L"name"))});
      auto open = all.GetNamedObject(L"open", JsonObject());
      for (auto l : r.lights) {
        l.in = open.HasKey(l.id);
        if (l.in) look(l, open.GetNamedObject(l.id));
        r.open.push_back(l);
      }
      r.scene = all.GetNamedString(L"scene", L""); r.dirty = all.GetNamedBoolean(L"dirty", false); r.match = all.GetNamedString(L"match", L"");
      if (all.HasKey(L"game")) { auto g = all.GetNamedObject(L"game"); r.gaming = g.GetNamedBoolean(L"on", false); r.game = g.GetNamedString(L"effect", L""); }
      r.online = true;
    } catch (...) { r = {}; }
    return r;
  }
};

}
