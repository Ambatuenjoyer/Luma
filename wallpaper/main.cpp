// luma-wallpaper: pictures with depth behind the desktop icons, one per monitor.
//   luma-wallpaper.exe --windows         give depth to whatever picture is set in Windows' settings
//   luma-wallpaper.exe FOLDER            show the wallpaper in FOLDER
//   luma-wallpaper.exe --exit            stop
//   luma-wallpaper.exe --bake FOLDER     ray trace Luma's own landscape into FOLDER
//   luma-wallpaper.exe --preview FOLDER OUT   write sample frames, no windows
// Options: --log FILE, --time night|dawn|day|dusk (instead of the clock)
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dwmapi.h>
#include <dxgi1_4.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <share.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "picture_ps.h"
#include "layers_ps.h"
#include "scene_ps.h"
#include "picture_vs.h"
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

static FILE* g_log;
static void say(const char* f, auto... a) { if (g_log) { fprintf(g_log, "%llu ", GetTickCount64()); fprintf(g_log, f, a...); fputc('\n', g_log); fflush(g_log); } }
static void ok(HRESULT r, const char* what) { if (FAILED(r)) { char b[160]; snprintf(b, sizeof b, "%s failed (0x%08lx)", what, (unsigned long)r); throw std::runtime_error(b); } }

constexpr float Amount = 48; // pixels between the nearest and the farthest point at the screen edge
constexpr float Room = 48;   // spare picture on every side, for the movement
constexpr float Focus = .3f; // the depth that stays still
constexpr const wchar_t* Phases[] = {L"night", L"dawn", L"day", L"dusk"};

struct Gpu {
  ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; ComPtr<IWICImagingFactory> wic;
  ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps, stack, real; ComPtr<ID3D11Buffer> cb; ComPtr<ID3D11SamplerState> smp;
  Gpu() {
    D3D_FEATURE_LEVEL want = D3D_FEATURE_LEVEL_11_0; HRESULT r = E_FAIL;
    for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) { r = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &want, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx); if (SUCCEEDED(r)) break; }
    ok(r, "graphics device");
    ok(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)), "image reader");
    ok(dev->CreateVertexShader(picture_vs, sizeof picture_vs, nullptr, &vs), "vertex shader");
    ok(dev->CreatePixelShader(picture_ps, sizeof picture_ps, nullptr, &ps), "picture shader");
    ok(dev->CreatePixelShader(layers_ps, sizeof layers_ps, nullptr, &stack), "layer shader");
    ok(dev->CreatePixelShader(scene_ps, sizeof scene_ps, nullptr, &real), "scene shader");
    D3D11_BUFFER_DESC b{128, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; ok(dev->CreateBuffer(&b, nullptr, &cb), "constants");
    D3D11_SAMPLER_DESC s{}; s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT; s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; s.MaxLOD = D3D11_FLOAT32_MAX; ok(dev->CreateSamplerState(&s, &smp), "sampler");
  }
  ComPtr<ID3D11ShaderResourceView> load(fs::path const& file, int keep = 4, SIZE* size = nullptr, SIZE fill = {}, bool cut = false) { // fill: scale and crop to this size, like Windows' "Fill"
    // keep: channels wanted, 1, 2 or 4
    ComPtr<IWICBitmapDecoder> dec; ComPtr<IWICBitmapFrameDecode> frame; ComPtr<IWICFormatConverter> conv; UINT w, h;
    ok(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec), "opening a picture");
    ok(dec->GetFrame(0, &frame), "picture"); ok(frame->GetSize(&w, &h), "picture size"); ok(wic->CreateFormatConverter(&conv), "converter");
    ComPtr<IWICBitmapSource> from = frame; ComPtr<IWICBitmapClipper> clip; ComPtr<IWICBitmapScaler> scale;
    if (fill.cx) {
      double k = std::min((double)w / fill.cx, (double)h / fill.cy); WICRect c{0, 0, std::max(1, (int)std::lround(fill.cx * k)), std::max(1, (int)std::lround(fill.cy * k))}; c.Width = std::min(c.Width, (int)w); c.Height = std::min(c.Height, (int)h); c.X = ((int)w - c.Width) / 2; c.Y = ((int)h - c.Height) / 2;
      ok(wic->CreateBitmapClipper(&clip), "cropping"); ok(clip->Initialize(frame.Get(), &c), "cropping"); ok(wic->CreateBitmapScaler(&scale), "scaling"); ok(scale->Initialize(clip.Get(), fill.cx, fill.cy, WICBitmapInterpolationModeFant), "scaling"); from = scale; w = fill.cx; h = fill.cy;
    }
    ok(conv->Initialize(from.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom), "picture format");
    if (w > 16384 || h > 16384) throw std::runtime_error("picture is larger than 16384 pixels");
    std::vector<BYTE> px((size_t)w * h * 4); ok(conv->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data()), "reading a picture");
    if (cut) {
      auto green = [&](size_t i) { return px[i * 4 + 1] - std::max(px[i * 4], px[i * 4 + 2]); }; bool key = px[3] == 255 && px[((size_t)w - 1) * 4 + 3] == 255 && green(0) > 60 && green(w - 1) > 60; // no transparency, but plain green behind the subject
      for (size_t i = 0; i < (size_t)w * h; i++) { BYTE* q = &px[i * 4]; float a = q[3] / 255.f; if (key) { a = 1 - std::clamp((green(i) - 12) / 70.f, 0.f, 1.f); q[1] = std::min(q[1], std::max(q[0], q[2])); } for (int c = 0; c < 3; c++) q[c] = (BYTE)std::lround(q[c] * a); q[3] = (BYTE)std::lround(a * 255); }
    }
    if (keep < 4) for (size_t i = 0; i < (size_t)w * h; i++) for (int c = 0; c < keep; c++) px[i * keep + c] = px[i * 4 + 2 - c]; // a mask needs only its own channels
    D3D11_TEXTURE2D_DESC d{w, h, 1, 1, keep == 1 ? DXGI_FORMAT_R8_UNORM : keep == 2 ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0}; D3D11_SUBRESOURCE_DATA data{px.data(), w * keep, 0};
    ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11ShaderResourceView> v; ok(dev->CreateTexture2D(&d, &data, &t), "texture"); ok(dev->CreateShaderResourceView(t.Get(), nullptr, &v), "texture view");
    if (size) *size = {(LONG)w, (LONG)h};
    return v;
  }
  std::vector<BYTE> shrunk(fs::path const& file, UINT w, UINT h) { // a picture's brightness, shrunk
    ComPtr<IWICBitmapDecoder> dec; ComPtr<IWICBitmapFrameDecode> frame; ComPtr<IWICBitmapScaler> scale; ComPtr<IWICFormatConverter> conv; std::vector<BYTE> px((size_t)w * h);
    ok(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec), "opening a picture"); ok(dec->GetFrame(0, &frame), "picture"); ok(wic->CreateBitmapScaler(&scale), "scaling"); ok(scale->Initialize(frame.Get(), w, h, WICBitmapInterpolationModeFant), "scaling");
    ok(wic->CreateFormatConverter(&conv), "converter"); ok(conv->Initialize(scale.Get(), GUID_WICPixelFormat8bppGray, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom), "picture format"); ok(conv->CopyPixels(nullptr, w, (UINT)px.size(), px.data()), "reading a picture"); return px;
  }
  // bytes: 3 per pixel, blue first.
  void save(fs::path const& file, UINT w, UINT h, std::vector<BYTE>& px) {
    ComPtr<IWICStream> out; ComPtr<IWICBitmapEncoder> enc; ComPtr<IWICBitmapFrameEncode> frame; ComPtr<IPropertyBag2> bag; bool jpg = file.extension() == L".jpg";
    ok(wic->CreateStream(&out), "file"); ok(out->InitializeFromFilename(file.c_str(), GENERIC_WRITE), "creating a file");
    ok(wic->CreateEncoder(jpg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr, &enc), "encoder"); ok(enc->Initialize(out.Get(), WICBitmapEncoderNoCache), "encoder"); ok(enc->CreateNewFrame(&frame, &bag), "encoder");
    if (jpg) { PROPBAG2 p{}; p.pstrName = const_cast<wchar_t*>(L"ImageQuality"); VARIANT v; VariantInit(&v); v.vt = VT_R4; v.fltVal = .95f; bag->Write(1, &p, &v); PROPBAG2 q{}; q.pstrName = const_cast<wchar_t*>(L"JpegYCrCbSubsampling"); VARIANT u; VariantInit(&u); u.vt = VT_UI1; u.bVal = WICJpegYCrCbSubsampling444; bag->Write(1, &q, &u); }
    WICPixelFormatGUID f = GUID_WICPixelFormat24bppBGR; ok(frame->Initialize(bag.Get()), "encoder"); ok(frame->SetSize(w, h), "encoder"); ok(frame->SetPixelFormat(&f), "encoder");
    ok(frame->WritePixels(h, w * 3, (UINT)px.size(), px.data()), "writing"); ok(frame->Commit(), "writing"); ok(enc->Commit(), "writing");
  }
  std::vector<BYTE> read(ID3D11Texture2D* t) {
    D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); UINT unit = d.Format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16 : 4; d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> s; ok(dev->CreateTexture2D(&d, nullptr, &s), "copy"); ctx->CopyResource(s.Get(), t); D3D11_MAPPED_SUBRESOURCE m; ok(ctx->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m), "copy");
    std::vector<BYTE> out((size_t)d.Width * d.Height * unit); for (UINT y = 0; y < d.Height; y++) memcpy(&out[(size_t)y * d.Width * unit], (BYTE*)m.pData + (size_t)y * m.RowPitch, (size_t)d.Width * unit);
    ctx->Unmap(s.Get(), 0); return out;
  }
};

// ---- the wallpaper folder -------------------------------------------------------------------
// FOLDER/<any name>/color.jpg (or color-night, -dawn, -day, -dusk .jpg), depth.png, optional front.png
// (red: nearest shapes, green: those behind) and optional sky-night.jpg and so on: the top of the picture without the land.
// Each subfolder is one shape, for example wide and tall; a monitor takes the closest shape.
// A subfolder called span is one picture across all monitors; it is used when its shape matches the desktop.
// FOLDER/scene.txt: near.night=#RRGGBB and middle.night=#RRGGBB colour the shapes in front.png.
struct Tint { float r = 0, g = 0, b = 0; };
struct Shape { fs::path dir; SIZE size{}; fs::path photo; fs::path layer[3]; };
// Pictures\Luma wallpaper with sky, mountains and trees (.png or .jpg) comes before the picture set in Windows.
static bool layered(Shape& s, fs::path const& from = {}) {
  PWSTR p = nullptr; if (from.empty()) { if (FAILED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &p))) return false; s.dir = fs::path(p) / L"Luma wallpaper"; CoTaskMemFree(p); } else s.dir = from;
  std::error_code e; const wchar_t* n[] = {L"sky", L"mountains", L"trees"};
  for (int i = 0; i < 3; i++) for (auto x : {L".png", L".jpg", L".jpeg", L".webp"}) if (auto f = s.dir / (std::wstring(n[i]) + x); s.layer[i].empty() && fs::exists(f, e)) s.layer[i] = f;
  return !s.layer[0].empty() && !s.layer[1].empty() && !s.layer[2].empty();
}
// photo: a picture of the person's own; dir then holds only its depth
// What is set in Windows' settings, through the documented IDesktopWallpaper.
struct Chosen { bool span = false; Shape layers; std::vector<std::pair<RECT, std::wstring>> screens; std::wstring sign; };
static Chosen chosen() {
  Chosen c; ComPtr<IDesktopWallpaper> d; if (FAILED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return c;
  DESKTOP_WALLPAPER_POSITION p = DWPOS_FILL; d->GetPosition(&p); c.span = p == DWPOS_SPAN; UINT n = 0; d->GetMonitorDevicePathCount(&n);
  for (UINT i = 0; i < n; i++) {
    LPWSTR id = nullptr, file = nullptr; RECT r{}; if (FAILED(d->GetMonitorDevicePathAt(i, &id))) continue;
    if (d->GetMonitorRECT(id, &r) == S_OK && r.right > r.left) { if (FAILED(d->GetWallpaper(id, &file))) file = nullptr; std::wstring f = file && p != DWPOS_TILE ? file : L""; std::error_code e; if (!f.empty() && !fs::exists(f, e)) f.clear(); auto when = f.empty() ? 0 : fs::last_write_time(f, e).time_since_epoch().count(); c.screens.push_back({r, f}); c.sign += f + L"|" + std::to_wstring(when) + L"|" + std::to_wstring(p) + L"\n"; }
    CoTaskMemFree(id); if (file) CoTaskMemFree(file);
  }
  if (layered(c.layers)) { std::error_code e; c.sign += L"layers"; for (auto& f : c.layers.layer) c.sign += f.wstring() + std::to_wstring(fs::last_write_time(f, e).time_since_epoch().count()); } else c.layers = {};
  return c;
}
// Where the depth of a picture is kept, for this size of screen.
static Shape own(std::wstring const& photo, int w, int h) {
  std::error_code e; std::wstring key = photo; for (auto& c : key) c = towlower(c); key += L"|" + std::to_wstring(fs::file_size(photo, e)) + L"|" + std::to_wstring(w) + L"x" + std::to_wstring(h);
  unsigned long long k = 1469598103934665603ull; for (wchar_t c : key) { k ^= c; k *= 1099511628211ull; } wchar_t name[20]; swprintf_s(name, L"%016llx", k);
  wchar_t base[MAX_PATH]{}; GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
  return {fs::path(base) / L"Luma" / L"wallpaper" / name, {(LONG)(w + 2 * Room), (LONG)(h + 2 * Room)}, photo};
}
struct Album {
  std::vector<Shape> shapes; std::map<std::wstring, Tint> tints; bool windows = false; Chosen now;
  Album() : windows(true), now(chosen()) {}
  Album(Gpu& g, fs::path const& dir) {
    for (auto& e : fs::directory_iterator(dir)) if (e.is_directory() && fs::exists(e.path() / L"depth.png")) {
      ComPtr<IWICBitmapDecoder> dec; ComPtr<IWICBitmapFrameDecode> f; UINT w, h;
      ok(g.wic->CreateDecoderFromFilename((e.path() / L"depth.png").c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec), "depth.png"); ok(dec->GetFrame(0, &f), "depth.png"); f->GetSize(&w, &h); shapes.push_back({e.path(), {(LONG)w, (LONG)h}});
    }
    if (shapes.empty()) throw std::runtime_error("no wallpaper in this folder");
    std::wifstream in(dir / L"scene.txt"); std::wstring l;
    while (std::getline(in, l)) { auto eq = l.find(L"=#"); if (eq == l.npos || l.size() < eq + 8) continue; unsigned v = wcstoul(l.substr(eq + 2, 6).c_str(), nullptr, 16); tints[l.substr(0, eq)] = {(v >> 16) / 255.f, (v >> 8 & 255) / 255.f, (v & 255) / 255.f}; }
  }
  Shape const* span(int w, int h) { for (auto& s : shapes) if (s.dir.filename() == L"span" && std::abs(std::log((s.size.cx - 2 * Room) / (s.size.cy - 2 * Room) * h / w)) < .02f) return &s; return nullptr; }
  Shape const& fit(int w, int h) { std::vector<Shape>& v = shapes; if (v.size() > 1) std::erase_if(v, [](auto& s) { return s.dir.filename() == L"span"; }); return *std::min_element(v.begin(), v.end(), [&](auto& a, auto& b) { auto k = [&](Shape const& s) { return std::abs(std::log((float)s.size.cx / s.size.cy * h / w)); }; return k(a) < k(b); }); }
};

// Which two pictures to show, and how far between them. Night until 6:00, dawn 7:00-8:30, day 10:00-16:00, dusk 17:30-19:00, night from 20:30.
struct When { int a = 0, b = 0; float t = 0; bool operator==(When const&) const = default; };
static int g_fixed = -1;
static When at(float hour) {
  if (g_fixed >= 0) return {g_fixed, g_fixed, 0};
  static const struct { float h; int p; } k[] = {{0, 0}, {6, 0}, {7, 1}, {8.5f, 1}, {10, 2}, {16, 2}, {17.5f, 3}, {19, 3}, {20.5f, 0}, {24, 0}};
  for (int i = 0; i < 9; i++) if (hour < k[i + 1].h) { if (k[i].p == k[i + 1].p) return {k[i].p, k[i].p, 0}; float t = (hour - k[i].h) / (k[i + 1].h - k[i].h); return {k[i].p, k[i + 1].p, std::round(t * t * (3 - 2 * t) * 256) / 256}; }
  return {};
}
static When now() { SYSTEMTIME t; GetLocalTime(&t); return at(t.wHour + t.wMinute / 60.f); }

struct Picture { // one shape, loaded for one monitor
  Shape shape; std::map<int, ComPtr<ID3D11ShaderResourceView>> color, sky; float skyPart = 0; ComPtr<ID3D11ShaderResourceView> depth, front, layer[3], under[2], underDepth[2]; SIZE layerSize[3]{}; bool phased = false;
  void open(Gpu& g, Shape const& s) {
    shape = s;
    if (!s.layer[0].empty()) { // every layer as wide as the desktop with room to move; the sky also as high
      for (int i = 0; i < 3; i++) {
        ComPtr<IWICBitmapDecoder> dec; ComPtr<IWICBitmapFrameDecode> fr; UINT w = 1, h = 1; ok(g.wic->CreateDecoderFromFilename(s.layer[i].c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec), "opening a layer"); ok(dec->GetFrame(0, &fr), "layer"); fr->GetSize(&w, &h);
        SIZE z = i ? SIZE{s.size.cx, std::max(1L, std::lround((float)s.size.cx * h / w))} : s.size; if (z.cy > 16384) throw std::runtime_error("a layer is too tall"); layer[i] = g.load(s.layer[i], 4, &layerSize[i], z, i > 0);
        say("  layer %ls: %u x %u, shown at %ld x %ld", s.layer[i].filename().c_str(), w, h, z.cx, z.cy);
      }
      return;
    }
    if (!s.photo.empty() && fs::exists(s.dir / L"color-0.png")) { // a rendered scene with real distances and what lies behind things
      color[0] = g.load(s.dir / L"color-0.png"); depth = g.load(s.dir / L"depth.png", 1);
      for (int i = 0; i < 2; i++) { auto n = std::to_wstring(i + 1) + L".png"; under[i] = g.load(s.dir / (L"color-" + n)); underDepth[i] = g.load(s.dir / (L"depth-" + n), 1); }
      return;
    }
    if (!s.photo.empty()) {
      color[0] = g.load(s.photo, 4, nullptr, s.size); if (fs::exists(s.dir / L"depth.png")) { depth = g.load(s.dir / L"depth.png", 1); return; }
      say("no depth yet, expected in %ls", s.dir.c_str()); std::vector<BYTE> px(256); for (int i = 0; i < 256; i++) { float t = std::clamp((i / 255.f - .25f) / .75f, 0.f, 1.f); px[i] = (BYTE)(20 + 235 * t * t * (3 - 2 * t)); } // the lower, the nearer: true of most views, and it bends nothing
      D3D11_TEXTURE2D_DESC d{1, 256, 1, 1, DXGI_FORMAT_R8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0}; D3D11_SUBRESOURCE_DATA data{px.data(), 1, 0}; ComPtr<ID3D11Texture2D> t; ok(g.dev->CreateTexture2D(&d, &data, &t), "texture"); ok(g.dev->CreateShaderResourceView(t.Get(), nullptr, &depth), "texture view"); return;
    }
    depth = g.load(s.dir / L"depth.png", 1); phased = !fs::exists(s.dir / L"color.jpg"); if (fs::exists(s.dir / L"front.png")) front = g.load(s.dir / L"front.png", 2); }
  void want(Gpu& g, When& w) {
    if (!phased) w = {};
    for (int p : {w.a, w.b}) if (!color[p]) { color[p] = g.load(shape.dir / (phased ? std::wstring(L"color-") + Phases[p] + L".jpg" : L"color.jpg")); auto file = shape.dir / (std::wstring(L"sky-") + Phases[p] + L".jpg"); if (phased && fs::exists(file)) { SIZE z; sky[p] = g.load(file, 4, &z); skyPart = (float)z.cy / shape.size.cy; } }
    std::erase_if(sky, [&](auto& e) { return e.first != w.a && e.first != w.b; });
    std::erase_if(color, [&](auto& e) { return e.first != w.a && e.first != w.b; });
  }
  void draw(Gpu& g, Album& f, ID3D11RenderTargetView* to, int w, int h, float x, float y, When when, RECT part = {}, SIZE whole = {}) {
    if (layer[0]) {
      struct { float at[3][4]; float pad[20]; } c{}; const float deep[] = {0, .35f, 1};
      for (int i = 0; i < 3; i++) { // the near layers stand on the bottom edge of every monitor
        float lw = (float)layerSize[i].cx, lh = (float)layerSize[i].cy, m = Amount * (deep[i] - Focus), left = Room + part.left + x * m, top = (i ? lh - Room - h : Room + part.top) + y * m * .6f;
        c.at[i][0] = left / lw; c.at[i][1] = top / lh; c.at[i][2] = 1 / lw; c.at[i][3] = 1 / lh;
      }
      auto& q = g.ctx; q->UpdateSubresource(g.cb.Get(), 0, nullptr, &c, 0, 0); D3D11_VIEWPORT v{0, 0, (float)w, (float)h, 0, 1}; q->RSSetViewports(1, &v); q->OMSetRenderTargets(1, &to, nullptr); q->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); q->VSSetShader(g.vs.Get(), nullptr, 0); q->PSSetShader(g.stack.Get(), nullptr, 0);
      q->PSSetConstantBuffers(1, 1, g.cb.GetAddressOf()); q->PSSetSamplers(0, 1, g.smp.GetAddressOf()); ID3D11ShaderResourceView* t[] = {layer[0].Get(), layer[1].Get(), layer[2].Get()}; q->PSSetShaderResources(0, 3, t); q->Draw(3, 0); return;
    }
    want(g, when);
    struct { float scale[2], corner[2], shift[2], focus, blend, nearer[4], middle[4], has, sky, pad[2]; } c{};
    float iw = (float)shape.size.cx, ih = (float)shape.size.cy, edge = Room; if (!whole.cx) { whole = {w, h}; part = {0, 0, w, h}; }
    float k = std::min((iw - 2 * edge) / whole.cx, (ih - 2 * edge) / whole.cy); // picture pixels per screen pixel, cropped to fill
    c.scale[0] = k / iw; c.scale[1] = k / ih; c.corner[0] = .5f + (part.left - whole.cx / 2.f) * k / iw; c.corner[1] = .5f + (part.top - whole.cy / 2.f) * k / ih;
    float move = std::min(1.f, k); c.shift[0] = x * Amount * move / iw; c.shift[1] = y * Amount * move / ih; c.focus = under[0] ? 0.f : Focus; /* in a real scene the sky stands still */ c.blend = when.t; c.has = front ? 1.f : 0.f; c.sky = sky.count(when.a) && sky.count(when.b) ? skyPart : 0;
    auto tint = [&](const wchar_t* n, float* o) { auto a = f.tints[std::wstring(n) + L"." + Phases[when.a]], b = f.tints[std::wstring(n) + L"." + Phases[when.b]]; o[0] = std::lerp(a.r, b.r, when.t); o[1] = std::lerp(a.g, b.g, when.t); o[2] = std::lerp(a.b, b.b, when.t); };
    tint(L"near", c.nearer); tint(L"middle", c.middle);
    auto& q = g.ctx; q->UpdateSubresource(g.cb.Get(), 0, nullptr, &c, 0, 0); D3D11_VIEWPORT v{0, 0, (float)w, (float)h, 0, 1}; q->RSSetViewports(1, &v);
    q->OMSetRenderTargets(1, &to, nullptr); q->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); q->VSSetShader(g.vs.Get(), nullptr, 0); q->PSSetShader(under[0] ? g.real.Get() : g.ps.Get(), nullptr, 0);
    q->PSSetConstantBuffers(0, 1, g.cb.GetAddressOf()); q->PSSetSamplers(0, 1, g.smp.GetAddressOf()); ID3D11ShaderResourceView* t[] = {color[when.a].Get(), color[when.b].Get(), depth.Get(), front.Get(), c.sky > 0 ? sky[when.a].Get() : nullptr, c.sky > 0 ? sky[when.b].Get() : nullptr}; if (under[0]) { ID3D11ShaderResourceView* u[] = {color[0].Get(), under[0].Get(), under[1].Get(), depth.Get(), underDepth[0].Get(), underDepth[1].Get()}; std::copy(u, u + 6, t); } q->PSSetShaderResources(0, 6, t); q->Draw(3, 0);
  }
};

// ---- making Luma's own landscape ------------------------------------------------------------
static void bake(Gpu& g, fs::path const& dir, fs::path const& source, float k, int samples, int only, const wchar_t* shape, bool layers) { // layers: redo only the parts besides the pictures
  ComPtr<ID3DBlob> code, err; HRESULT r = D3DCompileFromFile(source.c_str(), nullptr, nullptr, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err);
  if (FAILED(r)) throw std::runtime_error(err ? (char*)err->GetBufferPointer() : "scene.hlsl not found");
  ComPtr<ID3D11PixelShader> ps; ok(g.dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &ps), "scene shader");
  D3D11_BLEND_DESC bd{}; auto& rt = bd.RenderTarget[0]; rt = {TRUE, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL}; ComPtr<ID3D11BlendState> add; ok(g.dev->CreateBlendState(&bd, &add), "blend");
  D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.ScissorEnable = TRUE; ComPtr<ID3D11RasterizerState> clip; ok(g.dev->CreateRasterizerState(&rd, &clip), "raster");
  D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0}; ComPtr<ID3D11Query> done; ok(g.dev->CreateQuery(&qd, &done), "query");
  struct Kind { const wchar_t* name; UINT w, h; float across, horizon, turn; } kinds[] = {{L"span", 6656, 2656, 2.626f, .658f, -.284f}, {L"wide", 5216, 1536, 2.02f, .40f, 0}, {L"tall", 1536, 2656, .606f, .36f, 0}}; // screen size plus room to move
  for (auto& n : kinds) if (!*shape || !wcscmp(shape, n.name)) for (int pass = 0; pass < 8; pass++) {
    int p = pass % 4; bool air = pass > 3; if (only >= 0 && p != only) continue; if (layers && !air && p != std::max(only, 0)) continue;
    UINT w = (UINT)(n.w * k), h = (UINT)(n.h * k), full = h; if (air) h = (UINT)(h * (1.02f - n.horizon)); fs::create_directories(dir / n.name);
    D3D11_TEXTURE2D_DESC d{w, h, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0}; ComPtr<ID3D11Texture2D> t[2]; ComPtr<ID3D11RenderTargetView> v[2]; float zero[4]{};
    for (int i = 0; i < 2; i++) { ok(g.dev->CreateTexture2D(&d, nullptr, &t[i]), "canvas"); ok(g.dev->CreateRenderTargetView(t[i].Get(), nullptr, &v[i]), "canvas"); g.ctx->ClearRenderTargetView(v[i].Get(), zero); }
    ID3D11RenderTargetView* both[] = {v[0].Get(), v[1].Get()}; float part[4]; std::fill(part, part + 4, 1.f / samples);
    for (int s = 0; s < samples; s++) for (UINT y = 0; y < h; y += 192) for (UINT x = 0; x < w; x += 192) { // small tiles keep the desktop responsive
      struct { float size[2], jitter[2], view[2], horizon, phase, seed, turn, span, pad; } c{{(float)w, (float)full}, {std::fmod(s * .7549f + .5f, 1.f) - .5f, std::fmod(s * .5698f + .5f, 1.f) - .5f}, {n.across, n.across * full / w}, n.horizon, (float)p, 3.7f + p * 5.1f, n.turn, n.name[0] == L's' ? 1.f : 0.f, air ? 1.f : 0.f};
      auto& q = g.ctx; q->UpdateSubresource(g.cb.Get(), 0, nullptr, std::vector<BYTE>([&] { std::vector<BYTE> b(128); memcpy(b.data(), &c, sizeof c); return b; }()).data(), 0, 0);
      D3D11_VIEWPORT vp{0, 0, (float)w, (float)h, 0, 1}; q->RSSetViewports(1, &vp); D3D11_RECT sc{(LONG)x, (LONG)y, (LONG)std::min(x + 192, w), (LONG)std::min(y + 192, h)}; q->RSSetScissorRects(1, &sc); q->RSSetState(clip.Get());
      q->OMSetBlendState(add.Get(), part, ~0u); q->OMSetRenderTargets(2, both, nullptr); q->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); q->VSSetShader(g.vs.Get(), nullptr, 0); q->PSSetShader(ps.Get(), nullptr, 0); q->PSSetConstantBuffers(0, 1, g.cb.GetAddressOf()); q->Draw(3, 0);
      q->End(done.Get()); q->Flush(); while (q->GetData(done.Get(), nullptr, 0, 0) == S_FALSE) Sleep(0);
    }
    ok(g.dev->GetDeviceRemovedReason(), "drawing the scene");
    auto put = [&](ID3D11Texture2D* from, fs::path const& file, auto pick) { auto raw = g.read(from); auto f = (float*)raw.data(); std::vector<BYTE> px((size_t)w * h * 3); unsigned r2 = 1; for (size_t i = 0; i < (size_t)w * h; i++) { r2 = r2 * 1664525 + 1013904223; float o[3]; float noise = pick(f + i * 4, o) ? (r2 >> 8) / 16777216.f : .5f; for (int j = 0; j < 3; j++) px[i * 3 + j] = (BYTE)std::clamp(o[j] * 255 + noise, 0.f, 255.f); } g.save(file, w, h, px); };
    put(t[0].Get(), dir / n.name / (std::wstring(air ? L"sky-" : L"color-") + Phases[p] + L".jpg"), [](float* a, float* o) { o[0] = a[2]; o[1] = a[1]; o[2] = a[0]; return true; });
    if (!air && p == std::max(only, 0)) {
      put(t[1].Get(), dir / n.name / L"depth.png", [](float* a, float* o) { o[0] = o[1] = o[2] = a[0]; return false; });
      put(t[1].Get(), dir / n.name / L"front.png", [](float* a, float* o) { o[0] = 0; o[1] = a[2]; o[2] = a[1]; return false; });
    }
    say("baked %ls %ls %ls %ux%u", n.name, air ? L"sky" : L"scene", Phases[p], w, h);
  }
  std::ofstream(dir / L"scene.txt") << "near.night=#030509\nmiddle.night=#080d17\nnear.dawn=#0a090c\nmiddle.dawn=#1d191f\nnear.day=#080d0c\nmiddle.day=#17211f\nnear.dusk=#07060b\nmiddle.dusk=#17111d\n";
}

// ---- live windows ---------------------------------------------------------------------------
constexpr const wchar_t* Class = L"LumaWallpaper"; constexpr const wchar_t* Control = L"LumaWallpaperControl";
constexpr UINT Quit = WM_APP + 1; static UINT g_taskbar; static bool g_rebuild = true; static bool g_look = false;
static LRESULT CALLBACK surface(HWND h, UINT m, WPARAM w, LPARAM l) { if (m == WM_NCHITTEST) return HTTRANSPARENT; if (m == WM_ERASEBKGND) return 1; if (m == WM_PAINT) { ValidateRect(h, nullptr); return 0; } return DefWindowProcW(h, m, w, l); }
static LRESULT CALLBACK control(HWND h, UINT m, WPARAM w, LPARAM l) { if (m == Quit || m == WM_CLOSE || (m == WM_ENDSESSION && w)) { PostQuitMessage(0); return 0; } if (m == WM_DISPLAYCHANGE || m == g_taskbar) g_rebuild = true; if (m == WM_SETTINGCHANGE) g_look = true; return DefWindowProcW(h, m, w, l); }

// The undocumented part, kept in one place: which Explorer window lies under the icons.
struct Desk { HWND parent = nullptr, icons = nullptr, picture = nullptr; };
static Desk desk() {
  Desk d; HWND progman = FindWindowW(L"Progman", nullptr); if (!progman) return d; DWORD_PTR r;
  SendMessageTimeoutW(progman, 0x052C, 0xD, 0, SMTO_ABORTIFHUNG, 1000, &r); SendMessageTimeoutW(progman, 0x052C, 0xD, 1, SMTO_ABORTIFHUNG, 1000, &r); // asks Explorer to put icons and picture on separate windows
  if (HWND icons = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr); icons && (GetWindowLongPtrW(progman, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP)) return {progman, icons, FindWindowExW(progman, nullptr, L"WorkerW", nullptr)}; // Windows 11 24H2 and later
  EnumWindows([](HWND h, LPARAM p) { if (FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr)) if (HWND w = FindWindowExW(nullptr, h, L"WorkerW", nullptr)) { ((Desk*)p)->parent = w; return FALSE; } return TRUE; }, (LPARAM)&d); // before
  return d;
}
struct Screen {
  // A monitor that shows only the far part of a picture across all monitors gets a lower part of it, so that something
  // near stands along its bottom edge. Without that nothing passes in front of anything. The seam between monitors is the price.
  void lower(Gpu& g) {
    int high = part.bottom - part.top, room = whole.cy - part.bottom; if (pic->under[0]) return; auto file = pic->shape.dir / L"depth.png"; if (room <= 0 || !fs::exists(file)) return;
    constexpr int N = 256; auto d = g.shrunk(file, N, N); int x0 = std::clamp((int)(part.left * N / whole.cx), 0, N - 1), x1 = std::clamp((int)(part.right * N / whole.cx), x0 + 1, N), move = 0;
    auto near_at = [&](int y) { int row = std::clamp(y * N / (int)whole.cy, 0, N - 1); float sum = 0; for (int x = x0; x < x1; x++) sum += d[row * N + x]; return sum / (x1 - x0) / 255; };
    while (move < room && near_at(part.bottom + move - high * 17 / 100) < .6f) move += 8;
    if (move >= room && near_at(whole.cy - high * 17 / 100) < .6f) return; // nothing near anywhere: leave it as it is
    move = std::min(move, room); OffsetRect(&part, 0, move); say("  %d wide: shows the picture %d pixels lower", (int)(part.right - part.left), move);
  }
  RECT r{}; HWND wnd = nullptr; std::shared_ptr<Picture> pic; ComPtr<IDXGISwapChain1> chain; ComPtr<ID3D11RenderTargetView> view; float x = 0, y = 0, shownX = 9, shownY = 9; When shown{-1}; bool covered = false; unsigned frames = 0; wchar_t by[32]{}; RECT part{}; SIZE whole{}; std::wstring photo;
  void open(Gpu& g, Album& f, Desk const& d, RECT const& desktop, std::vector<std::shared_ptr<Picture>>& loaded) {
    int w = r.right - r.left, h = r.bottom - r.top; POINT o{r.left, r.top}; ScreenToClient(d.parent, &o);
    wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE, Class, L"", WS_CHILD, o.x, o.y, w, h, d.parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!wnd) ok(HRESULT_FROM_WIN32(GetLastError()), "wallpaper window");
    SetLayeredWindowAttributes(wnd, 0, 255, LWA_ALPHA);
    SetWindowPos(wnd, d.icons ? d.icons : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); if (d.picture) SetWindowPos(d.picture, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    ComPtr<IDXGIDevice> dx; ComPtr<IDXGIAdapter> ad; ComPtr<IDXGIFactory2> fac; g.dev.As(&dx); dx->GetAdapter(&ad); ok(ad->GetParent(IID_PPV_ARGS(&fac)), "display");
    DXGI_SWAP_CHAIN_DESC1 s{}; s.Width = w; s.Height = h; s.Format = DXGI_FORMAT_B8G8R8A8_UNORM; s.SampleDesc.Count = 1; s.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; s.BufferCount = 2; s.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; s.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    ok(fac->CreateSwapChainForHwnd(g.dev.Get(), wnd, &s, nullptr, nullptr, &chain), "display surface"); fac->MakeWindowAssociation(wnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    ComPtr<ID3D11Texture2D> t; ok(chain->GetBuffer(0, IID_PPV_ARGS(&t)), "display surface"); ok(g.dev->CreateRenderTargetView(t.Get(), nullptr, &view), "display surface");
    SIZE all{desktop.right - desktop.left, desktop.bottom - desktop.top}; Shape mine; Shape const* one = nullptr;
    if (f.windows && !f.now.layers.layer[0].empty()) { mine = f.now.layers; mine.size = {(LONG)(all.cx + 2 * Room), (LONG)(all.cy + 2 * Room)}; one = &mine; }
    else if (f.windows) { mine = f.now.span ? own(photo, all.cx, all.cy) : own(photo, w, h); if (f.now.span) one = &mine; } else one = f.span(all.cx, all.cy);
    if (one) { whole = all; part = r; OffsetRect(&part, -desktop.left, -desktop.top); }
    Shape const& s2 = one ? *one : f.windows ? mine : f.fit(w, h); for (auto& l : loaded) if (l->shape.dir == s2.dir && l->shape.photo == s2.photo) pic = l; // monitors showing the same picture share it
    if (!pic) { pic = std::make_shared<Picture>(); pic->open(g, s2); loaded.push_back(pic); }
    if (f.windows && whole.cx && f.now.layers.layer[0].empty()) lower(g);
    draw(g, f, now()); ShowWindow(wnd, SW_SHOWNA); say("screen %dx%d uses %ls", w, h, pic->shape.dir.filename().c_str());
  }
  void draw(Gpu& g, Album& f, When t) { pic->draw(g, f, view.Get(), r.right - r.left, r.bottom - r.top, x, y, t, part, whole); HRESULT p = chain->Present(0, 0); if (FAILED(p)) ok(p, "showing a frame"); shownX = x; shownY = y; shown = t; frames++; }
};
static void cover(std::vector<Screen>& all) { // a maximized or fullscreen window hides the wallpaper completely
  for (auto& s : all) s.covered = false;
  EnumWindows([](HWND h, LPARAM p) {
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE; int cloak = 0; DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloak, sizeof cloak); if (cloak) return TRUE;
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE); if (ex & (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP) && !IsZoomed(h)) return TRUE; wchar_t c[32]{}; GetClassNameW(h, c, 32); if (!wcscmp(c, L"Progman") || !wcscmp(c, L"WorkerW")) return TRUE;
    RECT r; if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) return TRUE;
    for (auto& s : *(std::vector<Screen>*)p) { MONITORINFO mi{sizeof mi}; GetMonitorInfoW(MonitorFromRect(&s.r, MONITOR_DEFAULTTONEAREST), &mi); RECT& k = mi.rcWork; if (r.left <= k.left + 1 && r.top <= k.top + 1 && r.right >= k.right - 1 && r.bottom >= k.bottom - 1) { s.covered = true; wcscpy_s(s.by, c); } }
    return TRUE; }, (LPARAM)&all);
}
static int run(Gpu& g, Album& f) {
  HINSTANCE in = GetModuleHandleW(nullptr); WNDCLASSW a{}; a.lpfnWndProc = surface; a.hInstance = in; a.lpszClassName = Class; RegisterClassW(&a); a.lpfnWndProc = control; a.lpszClassName = Control; RegisterClassW(&a);
  g_taskbar = RegisterWindowMessageW(L"TaskbarCreated"); HWND ctl = CreateWindowExW(WS_EX_TOOLWINDOW, Control, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, in, nullptr); if (!ctl) return 5;
  HANDLE clock = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  std::vector<Screen> all; RECT desktop{}; Desk d; POINT last{-99999, 0}; ULONGLONG checked = 0, before = 0; bool moving = false;
  for (;;) {
    MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) { unsigned n = 0; for (auto& s : all) { n += s.frames; if (IsWindow(s.wnd)) DestroyWindow(s.wnd); } if (d.parent) RedrawWindow(d.parent, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN); say("stopped after %u frames", n); return 0; } DispatchMessageW(&m); }
    if (!g_rebuild && !all.empty() && !IsWindow(all[0].wnd)) g_rebuild = true; // Explorer went away and took the windows with it
    if (g_rebuild) {
      for (auto& s : all) if (IsWindow(s.wnd)) DestroyWindow(s.wnd);
      all.clear(); d = desk(); if (f.windows) f.now = chosen();
      if (d.parent) { EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT r, LPARAM p) { ((std::vector<Screen>*)p)->emplace_back().r = *r; return TRUE; }, (LPARAM)&all); RECT u{}; for (auto& s : all) UnionRect(&u, &u, &s.r); if (f.windows) { for (auto& s : all) for (auto& [r, file] : f.now.screens) if (EqualRect(&r, &s.r)) s.photo = file; if (f.now.layers.layer[0].empty()) std::erase_if(all, [](auto& s) { return s.photo.empty(); }); } /* no picture set: the plain colour stays */ std::vector<std::shared_ptr<Picture>> loaded; for (auto& s : all) s.open(g, f, d, u, loaded); desktop = u; g_rebuild = false; say("attached, %s desktop", d.icons ? "new" : "old"); }
      else { MsgWaitForMultipleObjects(0, nullptr, FALSE, 1000, QS_ALLINPUT); continue; }
    }
    if (f.windows) { static ULONGLONG looked; ULONGLONG t = GetTickCount64(); if (g_look ? t - looked > 700 : t - looked > 5000) { g_look = false; looked = t; if (chosen().sign != f.now.sign) { say("another picture was set"); g_rebuild = true; continue; } } }
    POINT p; if (!GetCursorPos(&p)) p = last; ULONGLONG t = GetTickCount64(); bool moved = p.x != last.x || p.y != last.y; last = p;
    float dt = moving ? std::min(.25f, (t - before) / 1000.f) : .008f; before = t; When w = now();
    if (static ULONGLONG told; g_log && t - told > 2000) { told = t; unsigned n = 0; for (auto& s : all) { n += s.frames; say("  %d wide: %u frames, %s %ls, window %s", s.r.right - s.r.left, s.frames, s.covered ? "hidden by" : "free", s.covered ? s.by : L"", IsWindowVisible(s.wnd) ? "visible" : "GONE"); } }
    if (t - checked > 400 && (moved || moving || t - checked > 5000)) { cover(all); checked = t; }
    moving = false;
    for (auto& s : all) {
      RECT b = s.whole.cx ? desktop : s.r; float tx = 0, ty = 0; // one spanning picture moves as one
      if (PtInRect(&b, p)) { tx = std::clamp((p.x - b.left) * 2.f / (b.right - b.left) - 1, -1.f, 1.f); ty = std::clamp((p.y - b.top) * 2.f / (b.bottom - b.top) - 1, -1.f, 1.f); }
      if (s.covered) continue;
      float k = 1 - std::exp(-dt * 5); s.x += (tx - s.x) * k; s.y += (ty - s.y) * k; float step = .15f / Amount; // stop once less than a sixth of a pixel is left
      if (std::abs(tx - s.x) > step || std::abs(ty - s.y) > step) moving = true;
      if (std::abs(s.x - s.shownX) > step / 4 || std::abs(s.y - s.shownY) > step / 4 || !(w == s.shown)) if (moving || !(w == s.shown)) s.draw(g, f, w);
    }
    if (moving) { LARGE_INTEGER due; due.QuadPart = -83333; SetWaitableTimerEx(clock, &due, 0, nullptr, nullptr, nullptr, 0); MsgWaitForMultipleObjects(1, &clock, FALSE, 50, QS_ALLINPUT); } // up to 120 frames a second
    else MsgWaitForMultipleObjects(0, nullptr, FALSE, std::all_of(all.begin(), all.end(), [](auto& s) { return s.covered; }) ? 500 : 80, QS_ALLINPUT);
  }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
  int n; LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n); std::vector<std::wstring> rest; std::wstring mode, shape; float k = 1; int samples = 12, only = -1; bool layers = false;
  for (int i = 1; i < n; i++) { std::wstring s = v[i]; if (s == L"--log" && i + 1 < n) g_log = _wfsopen(v[++i], L"w", _SH_DENYNO); else if (s == L"--time" && i + 1 < n) { for (int p = 0; p < 4; p++) if (!wcscmp(v[i + 1], Phases[p])) g_fixed = only = p; i++; } else if (s == L"--scale" && i + 1 < n) k = std::clamp((float)_wtof(v[++i]), .1f, 1.f); else if (s == L"--layers") layers = true; else if (s == L"--shape" && i + 1 < n) shape = v[++i]; else if (s == L"--samples" && i + 1 < n) samples = std::clamp(_wtoi(v[++i]), 1, 64); else if (s.starts_with(L"--")) mode = s; else rest.push_back(s); }
  if (mode == L"--exit") { HWND h = FindWindowW(Control, nullptr); if (h) PostMessageW(h, Quit, 0, 0); return h ? 0 : 1; }
  if (rest.empty() && mode != L"--windows") return 2;
  ok(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED), "COM");
  try {
    Gpu g;
    if (mode == L"--bake") { bake(g, rest[0], rest.size() > 1 ? fs::path(rest[1]) : fs::path(L"wallpaper\\scene.hlsl"), k, samples, only, shape.c_str(), layers); return 0; }
    Shape stack; bool own_layers = mode == L"--preview" && layered(stack, rest[0]), scene = mode == L"--preview" && fs::exists(fs::path(rest[0]) / L"color-0.png");
    Album f = mode == L"--windows" || own_layers || scene ? Album() : Album(g, rest[0]);
    if (mode == L"--preview") {
      if (rest.size() < 2) return 2; fs::create_directories(rest[1]); struct { const wchar_t* n; UINT w, h; } s[] = {{L"span", 6560, 2560}, {L"wide", 5120, 1440}, {L"tall", 1440, 2560}};
      D3D11_QUERY_DESC q1{D3D11_QUERY_TIMESTAMP, 0}, q2{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; ComPtr<ID3D11Query> a, b, dj; g.dev->CreateQuery(&q1, &a); g.dev->CreateQuery(&q1, &b); g.dev->CreateQuery(&q2, &dj);
      for (auto& e : s) {
        if (own_layers) { f.shapes = {stack}; f.shapes[0].size = {(LONG)(e.w + 2 * Room), (LONG)(e.h + 2 * Room)}; }
        if (scene) { f.shapes = {{fs::path(rest[0]), {(LONG)(e.w + 2 * Room), (LONG)(e.h + 2 * Room)}, L"scene"}}; if (e.n[0] != L's') break; }
        auto one = own_layers || scene ? &f.shapes[0] : f.span(e.w, e.h); if (e.n[0] == L's' && !one) continue; if (f.shapes.size() == 1 && e.n[0] != L's' && f.shapes[0].dir.filename() == L"span") continue;
        Picture pic; pic.open(g, one ? *one : f.fit(e.w, e.h)); D3D11_TEXTURE2D_DESC d{e.w, e.h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0}; ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11RenderTargetView> to; ok(g.dev->CreateTexture2D(&d, nullptr, &t), "canvas"); ok(g.dev->CreateRenderTargetView(t.Get(), nullptr, &to), "canvas");
        auto shot = [&](std::wstring name, float x, float y, When w) { pic.draw(g, f, to.Get(), e.w, e.h, x, y, w); auto raw = g.read(t.Get()); std::vector<BYTE> px((size_t)e.w * e.h * 3); for (size_t i = 0; i < (size_t)e.w * e.h; i++) memcpy(&px[i * 3], &raw[i * 4], 3); g.save(fs::path(rest[1]) / (std::wstring(e.n) + L"-" + name + L".jpg"), e.w, e.h, px); };
        for (int p = 0; p < 4; p++) if (only < 0 || only == p) shot(Phases[p], 0, 0, {p, p, 0});
        int p = std::max(only, 0); shot(L"left", -1, -1, {p, p, 0}); shot(L"right", 1, 1, {p, p, 0}); if (scene) { shot(L"a", -.5f, .5f, {p, p, 0}); shot(L"b", .5f, -.5f, {p, p, 0}); }
        g.ctx->Begin(dj.Get()); g.ctx->End(a.Get()); for (int i = 0; i < 100; i++) pic.draw(g, f, to.Get(), e.w, e.h, std::sin(i * .1f), 0, {p, p, 0}); g.ctx->End(b.Get()); g.ctx->End(dj.Get()); UINT64 x = 0, y = 0; D3D11_QUERY_DATA_TIMESTAMP_DISJOINT z{};
        while (g.ctx->GetData(dj.Get(), &z, sizeof z, 0) == S_FALSE) Sleep(1); while (g.ctx->GetData(a.Get(), &x, 8, 0) == S_FALSE); while (g.ctx->GetData(b.Get(), &y, 8, 0) == S_FALSE); say("%ls: %.3f ms of graphics time per frame", e.n, (y - x) * 1000.0 / z.Frequency / 100);
      }
      return 0;
    }
    CreateMutexW(nullptr, TRUE, L"Local\\LumaWallpaper"); if (GetLastError() == ERROR_ALREADY_EXISTS) return 3;
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    return run(g, f);
  } catch (std::exception const& e) { say("FAILED: %s", e.what()); return 4; }
}
