// Shared design system: theme tokens and drawing primitives.
// Every Luma surface draws through Canvas, so they cannot drift apart visually.
#pragma once
#include <dwrite_3.h>
#include <filesystem>
#include <windows.h>
#include <commdlg.h>
#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
namespace luma {
using winrt::com_ptr;
using winrt::check_hresult;
using Rect = D2D1_RECT_F;

struct Theme {
  std::wstring font = L"Segoe UI Variable";
  unsigned surface = 0x211F33, text = 0xE5F0FA, accent = 0xF2BDB8, inactive = 0xA0C7CC;
  float opacity = .89f, radius = 12, size = 13;
  int motion = 150;
  bool own_corners = false; // Panels lie on glass cut to Luma's own shape, see glass.hpp.
  bool drawn_glass = false; // No graphics card: Windows neither blurs nor rounds, so Luma draws a plain rounded sheet.

  bool dark() const {
    return ((surface >> 16 & 255) * 299 + (surface >> 8 & 255) * 587 + (surface & 255) * 114) < 128000;
  }
  // The installer writes state.json from a theme. Any problem here keeps the defaults.
  static Theme load(std::wstring const& path) {
    using namespace winrt::Windows::Data::Json;
    Theme t;
    std::ifstream f(path, std::ios::binary);
    if (!f) return t;
    std::string bytes{std::istreambuf_iterator<char>(f), {}};
    try {
      auto o = JsonObject::Parse(winrt::to_hstring(bytes));
      if (o.HasKey(L"active")) {
        if (o.GetNamedValue(L"active").ValueType() != JsonValueType::Object) return t;
        o = o.GetNamedObject(L"active");
      }
      auto rgb = [&](wchar_t const* k) { return unsigned(std::stoul(std::wstring(o.GetNamedString(k)).substr(1), nullptr, 16)); };
      Theme n;
      n.surface = rgb(L"surface"); n.text = rgb(L"text");
      n.accent = rgb(L"accent"); n.inactive = rgb(L"inactive");
      n.opacity = float(o.GetNamedNumber(L"opacity") / 100);
      n.radius = float(o.GetNamedNumber(L"radius"));
      n.size = float(o.GetNamedNumber(L"font_size"));
      n.motion = int(o.GetNamedNumber(L"animation_ms"));
      n.font = o.GetNamedString(L"font");
      return n;
    } catch (...) { return t; }
  }
};

// The app icon fonts beside the program: Tabler's line icons and the logos of Simple Icons. Without the file `fonts` is empty.
struct SimpleIcons { com_ptr<IDWriteFontCollection1> fonts; std::wstring name; };
inline SimpleIcons const& simple_icons(bool logos = false) {
  static auto const load = [](wchar_t const* ttf) {
    SimpleIcons s;
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    auto file = std::filesystem::path(exe).parent_path() / ttf;
    com_ptr<IDWriteFactory3> write;
    com_ptr<IDWriteFontFaceReference> face;
    com_ptr<IDWriteFontSetBuilder> builder;
    com_ptr<IDWriteFontSet> set;
    com_ptr<IDWriteFontFamily> family;
    com_ptr<IDWriteLocalizedStrings> names;
    wchar_t name[128]{};
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory3), reinterpret_cast<::IUnknown**>(write.put()))) &&
        SUCCEEDED(write->CreateFontFaceReference(file.c_str(), nullptr, 0, DWRITE_FONT_SIMULATIONS_NONE, face.put())) &&
        SUCCEEDED(write->CreateFontSetBuilder(builder.put())) && SUCCEEDED(builder->AddFontFaceReference(face.get())) &&
        SUCCEEDED(builder->CreateFontSet(set.put())) && SUCCEEDED(write->CreateFontCollectionFromFontSet(set.get(), s.fonts.put())) &&
        s.fonts->GetFontFamilyCount() && SUCCEEDED(s.fonts.as<IDWriteFontCollection>()->GetFontFamily(0, family.put())) &&
        SUCCEEDED(family->GetFamilyNames(names.put())) && SUCCEEDED(names->GetString(0, name, 128))) s.name = name;
    else s.fonts = nullptr;
    return s;
  };
  static SimpleIcons const line = load(L"tabler-icons-300.ttf"), logo = load(L"simple-icons.ttf");
  return logos ? logo : line;
}
// Segoe Fluent Icons code points.
namespace icon {
constexpr wchar_t Apps[] = L"\xE80A", Bell[] = L"\xEA8F", Wifi[] = L"\xE701", Wired[] = L"\xE839",
  Offline[] = L"\xEB55", Bluetooth[] = L"\xE702", Light[] = L"\xE706", Power[] = L"\xE7E8",
  Gear[] = L"\xE713", Back[] = L"\xE72B", Next[] = L"\xE76C", Lock[] = L"\xE72E", Sleep[] = L"\xE708",
  Restart[] = L"\xE777", SignOut[] = L"\xF3B1", Mute[] = L"\xE74F", Vol1[] = L"\xE993",
  Vol2[] = L"\xE994", Vol3[] = L"\xE995", Battery[] = L"\xE83F", Bulb[] = L"\xEA80", Desk[] = L"\xE793",
  Bars[] = L"\xE9E9", Strip[] = L"\xE781", Monitor[] = L"\xE7F4", Layers[] = L"\xE81E", Edit[] = L"\xE70F",
  Delete[] = L"\xE74D", Add[] = L"\xE710", Save[] = L"\xE74E", Check[] = L"\xE73E", Search[] = L"\xE721", File[] = L"\xE8A5", Clipboard[] = L"\xE77F", Snip[] = L"\xF407",
  Down[] = L"\xE896", Folder[] = L"\xE8B7", Close[] = L"\xE711", Up[] = L"\xE70E", Chevron[] = L"\xE70D", Game[] = L"\xE7FC", Calendar[] = L"\xE787",
  Clock[] = L"\xE823", Image[] = L"\xEB9F", Movie[] = L"\xE8B2", Music[] = L"\xE8D6", Zip[] = L"\xF012", Box[] = L"\xE7B8", Flip[] = L"\xE8AB", User[] = L"\xE77B",
  Play[] = L"\xF5B0", Pause[] = L"\xF8AE", Previous[] = L"\xF8AC", Skip[] = L"\xF8AD",
  Sparkles[] = L"\1\xF6D7"; // Tabler, as on the tablet
}

inline unsigned mix(unsigned a, unsigned b, float t) {
  auto ch = [&](int s) { return unsigned(std::lround((a >> s & 255) * (1 - t) + (b >> s & 255) * t)) << s; };
  return ch(16) | ch(8) | ch(0);
}
// Hue, saturation and value are all 0..1.
inline unsigned hsv(float h, float s, float v) {
  auto ch = [&](float n) { float k = std::fmod(n + h * 6, 6.f); return unsigned(std::lround(255 * (v - v * s * (std::max)(0.f, (std::min)({k, 4 - k, 1.f}))))); };
  return ch(5) << 16 | ch(3) << 8 | ch(1);
}
inline void to_hsv(unsigned c, float& h, float& s, float& v) {
  float r = (c >> 16 & 255) / 255.f, g = (c >> 8 & 255) / 255.f, b = (c & 255) / 255.f;
  float hi = (std::max)({r, g, b}), d = hi - (std::min)({r, g, b});
  v = hi; s = hi > 0 ? d / hi : 0;
  if (d <= 0) return; // Grey has no hue: the caller keeps the old one.
  h = hi == r ? std::fmod((g - b) / d + 6, 6.f) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
  h /= 6;
}

enum class Align { Left, Center, Right };

class Canvas {
  com_ptr<ID2D1RenderTarget> rt;
  com_ptr<IDWriteFactory> write;
  com_ptr<ID2D1SolidColorBrush> brush;
  std::map<int, com_ptr<IDWriteTextFormat>> formats;
  std::map<IWICBitmap*, std::pair<com_ptr<IWICBitmap>, com_ptr<ID2D1Bitmap>>> images; // Holds the source so a key is never reused.

  IDWriteTextFormat* format(float size, bool bold, bool glyph, int simple = 0) {
    auto& f = formats[int(size * 10) * 16 + simple * 4 + bold * 2 + glyph];
    if (!f) {
      check_hresult(write->CreateTextFormat(simple == 3 ? L"Consolas" : simple ? simple_icons(simple == 2).name.c_str() : glyph ? L"Segoe Fluent Icons" : theme.font.c_str(), simple && simple < 3 ? simple_icons(simple == 2).fonts.get() : nullptr,
        bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, size, L"", f.put()));
      f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
      com_ptr<IDWriteInlineObject> dots;
      check_hresult(write->CreateEllipsisTrimmingSign(f.get(), dots.put()));
      DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
      f->SetTrimming(&trim, dots.get());
    }
    return f.get();
  }
  ID2D1SolidColorBrush* paint(unsigned rgb, float a) {
    brush->SetColor(D2D1::ColorF(rgb, a));
    return brush.get();
  }

 public:
  Theme theme;
  Canvas(com_ptr<ID2D1RenderTarget> target, com_ptr<IDWriteFactory> dw, Theme t)
      : rt(std::move(target)), write(std::move(dw)), theme(std::move(t)) {
    check_hresult(rt->CreateSolidColorBrush(D2D1::ColorF(0), brush.put()));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  }
  void clear(float alpha) { clear(alpha, theme.surface); }
  void clear(float alpha, unsigned rgb) {
    rt->Clear(D2D1::ColorF(rgb, alpha));
  }
  // Neutral layers are the text colour at low alpha, so they suit light and dark themes.
  void layer(Rect r, float radius, float alpha) { fill(r, radius, theme.text, alpha); }
  void fill(Rect r, float radius, unsigned rgb, float alpha = 1) {
    radius = (std::min)(radius, (r.bottom - r.top) / 2);
    rt->FillRoundedRectangle({r, radius, radius}, paint(rgb, alpha));
  }
  void gradient(Rect r, float radius, std::vector<unsigned> const& colors, float alpha = 1) {
    std::vector<D2D1_GRADIENT_STOP> stops;
    for (size_t i = 0; i < colors.size(); i++) stops.push_back({float(i) / (colors.size() - 1), D2D1::ColorF(colors[i], alpha)});
    com_ptr<ID2D1GradientStopCollection> all;
    com_ptr<ID2D1LinearGradientBrush> b;
    check_hresult(rt->CreateGradientStopCollection(stops.data(), UINT32(stops.size()), all.put()));
    check_hresult(rt->CreateLinearGradientBrush({{r.left, 0}, {r.right, 0}}, all.get(), b.put()));
    rt->FillRoundedRectangle({r, radius, radius}, b.get());
  }
  void outline(Rect r, float radius, unsigned rgb, float alpha = 1, float width = 1) {
    float h = width / 2;
    rt->DrawRoundedRectangle({{r.left + h, r.top + h, r.right - h, r.bottom - h}, radius, radius}, paint(rgb, alpha), width);
  }
  void dot(float x, float y, float r, unsigned rgb, float alpha = 1) {
    rt->FillEllipse({{x, y}, r, r}, paint(rgb, alpha));
  }
  void line(std::vector<D2D1_POINT_2F> const& points, unsigned rgb, float width) {
    com_ptr<ID2D1Factory> f;
    rt->GetFactory(f.put());
    com_ptr<ID2D1StrokeStyle> round;
    check_hresult(f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, round.put()));
    for (size_t i = 1; i < points.size(); i++) rt->DrawLine(points[i - 1], points[i], paint(rgb, 1), width, round.get());
  }
  // A bar of a chart: rounded at the end that shows the value, square where it starts. up: it grows upwards, else to the right.
  void bar(Rect r, float radius, unsigned rgb, float alpha = 1, bool up = false) {
    radius = (std::max)(0.f, (std::min)({radius, (r.right - r.left) / 2, (r.bottom - r.top) / 2}));
    com_ptr<ID2D1Factory> f;
    rt->GetFactory(f.put());
    com_ptr<ID2D1PathGeometry> path;
    com_ptr<ID2D1GeometrySink> sink;
    check_hresult(f->CreatePathGeometry(path.put()));
    check_hresult(path->Open(sink.put()));
    constexpr float Bend = .4477f; // Where a quarter circle's handles sit, seen from its corner.
    auto round = [&](float x0, float y0, float cx, float cy, float x, float y) {
      sink->AddBezier({{cx + (x0 - cx) * Bend, cy + (y0 - cy) * Bend}, {cx + (x - cx) * Bend, cy + (y - cy) * Bend}, {x, y}});
    };
    if (up) {
      sink->BeginFigure({r.left, r.bottom}, D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine({r.left, r.top + radius}); round(r.left, r.top + radius, r.left, r.top, r.left + radius, r.top);
      sink->AddLine({r.right - radius, r.top}); round(r.right - radius, r.top, r.right, r.top, r.right, r.top + radius);
      sink->AddLine({r.right, r.bottom});
    } else {
      sink->BeginFigure({r.left, r.top}, D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine({r.right - radius, r.top}); round(r.right - radius, r.top, r.right, r.top, r.right, r.top + radius);
      sink->AddLine({r.right, r.bottom - radius}); round(r.right, r.bottom - radius, r.right, r.bottom, r.right - radius, r.bottom);
      sink->AddLine({r.left, r.bottom});
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    check_hresult(sink->Close());
    rt->FillGeometry(path.get(), paint(rgb, alpha));
  }
  void origin(float x, float y) { rt->SetTransform(D2D1::Matrix3x2F::Translation(x, y)); }
  void clear_transparent() { rt->Clear(D2D1::ColorF(0, 0.f)); }
  void ring(float x, float y, float r, float value, unsigned rgb, float width) {
    rt->DrawEllipse({{x, y}, r, r}, paint(theme.text, .2f), width);
    value = (std::min)(value, .999f);
    if (value < .005f) return;
    com_ptr<ID2D1Factory> f;
    rt->GetFactory(f.put());
    com_ptr<ID2D1PathGeometry> path;
    com_ptr<ID2D1GeometrySink> sink;
    com_ptr<ID2D1StrokeStyle> round;
    check_hresult(f->CreatePathGeometry(path.put()));
    check_hresult(path->Open(sink.put()));
    float a = value * 6.2831853f;
    sink->BeginFigure({x, y - r}, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc({{x + r * std::sin(a), y - r * std::cos(a)}, {r, r}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, value > .5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    check_hresult(sink->Close());
    check_hresult(f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, round.put()));
    rt->DrawGeometry(path.get(), paint(rgb, 1), width, round.get());
  }
  void image(com_ptr<IWICBitmap> const& src, Rect r, float radius = 0, float alpha = 1) {
    if (images.size() > 64) images.clear();
    auto& i = images[src.get()];
    if (!i.second) { i.first = src; if (FAILED(rt->CreateBitmapFromWicBitmap(src.get(), nullptr, i.second.put()))) return; }
    if (!radius) return rt->DrawBitmap(i.second.get(), r, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    auto size = i.second->GetSize();
    com_ptr<ID2D1BitmapBrush> b;
    if (FAILED(rt->CreateBitmapBrush(i.second.get(), b.put()))) return;
    b->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    b->SetTransform(D2D1::Matrix3x2F::Scale((r.right - r.left) / size.width, (r.bottom - r.top) / size.height) * D2D1::Matrix3x2F::Translation(r.left, r.top));
    rt->FillRoundedRectangle({r, radius, radius}, b.get());
  }
  void picture(com_ptr<IWICBitmap> const& src, Rect r, float radius) { // Like image, with round corners.
    com_ptr<ID2D1Layer> layer;
    com_ptr<ID2D1Factory> f;
    com_ptr<ID2D1RoundedRectangleGeometry> shape;
    rt->GetFactory(f.put());
    if (FAILED(f->CreateRoundedRectangleGeometry(D2D1_ROUNDED_RECT{r, radius, radius}, shape.put())) || FAILED(rt->CreateLayer(nullptr, layer.put()))) return image(src, r);
    rt->PushLayer(D2D1::LayerParameters(r, shape.get()), layer.get());
    image(src, r);
    rt->PopLayer();
  }
  void text(std::wstring const& s, Rect r, Align a = Align::Left, float alpha = 1, bool bold = false, float delta = 0) {
    draw(s, r, a, theme.text, alpha, theme.size + delta, bold, false);
  }
  // For commands and what they write: every letter is equally wide, 6.6 at this size.
  void code(std::wstring const& s, Rect r, float alpha = 1) {
    auto f = format(12, false, false, 3);
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    rt->DrawText(s.c_str(), UINT32(s.size()), f, r, paint(theme.text, alpha), D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }
  void glyph(wchar_t const* g, Rect r, unsigned rgb, float alpha = 1, float size = 14) {
    draw(g, r, Align::Center, rgb, alpha, size, false, true);
  }
  void draw(std::wstring const& s, Rect r, Align a, unsigned rgb, float alpha, float size, bool bold, bool glyph) {
    int simple = glyph && s[0] <= 2 ? s[0] : 0; // Marked in app_icons.hpp and brand_icons.hpp.
    auto f = format(size, bold, glyph, simple);
    f->SetTextAlignment(a == Align::Left ? DWRITE_TEXT_ALIGNMENT_LEADING
      : a == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER);
    rt->DrawText(s.c_str() + (simple > 0), UINT32(s.size() - (simple > 0)), f, r, paint(rgb, alpha), D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }
  float measure(std::wstring const& s, bool bold = false, float delta = 0) {
    com_ptr<IDWriteTextLayout> l;
    check_hresult(write->CreateTextLayout(s.c_str(), UINT32(s.size()), format(theme.size + delta, bold, false), 4000, 100, l.put()));
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
  }
};
}
