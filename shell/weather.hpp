// The weather for one place, from Open-Meteo (no account, no key). Nothing is sent before the person has typed a place;
// then its name goes out once, and its rounded position every half hour.
#pragma once
#include "system.hpp"
#include <winhttp.h>
namespace luma {
constexpr UINT WM_WEATHER = WM_APP + 10;
struct Place { std::wstring name; double lat = 0, lon = 0; bool known = false; };

class Forecast {
  using Json = winrt::Windows::Data::Json::JsonObject;
  using Uri = winrt::Windows::Foundation::Uri;
  // WinHTTP, because Windows.Web.Http turned the forecast server's valid certificate down (0x80072F8F).
  // Certificates are checked here as well.
  static Json get(wchar_t const* host, std::wstring const& path) {
    struct Close { void operator()(void* h) const { WinHttpCloseHandle(h); } };
    using Handle = std::unique_ptr<void, Close>;
    Handle session(WinHttpOpen(L"Luma", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    winrt::check_bool(bool(session));
    WinHttpSetTimeouts(session.get(), 10000, 10000, 10000, 15000);
    Handle server(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0));
    winrt::check_bool(bool(server));
    Handle ask(WinHttpOpenRequest(server.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    winrt::check_bool(bool(ask));
    winrt::check_bool(WinHttpSendRequest(ask.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0));
    winrt::check_bool(WinHttpReceiveResponse(ask.get(), nullptr));
    DWORD status = 0, size = sizeof status;
    winrt::check_bool(WinHttpQueryHeaders(ask.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX));
    if (status != 200) throw winrt::hresult_error(MAKE_HRESULT(SEVERITY_ERROR, FACILITY_HTTP, status));
    std::string body;
    char part[4096];
    for (DWORD n = 0;; body.append(part, n)) {
      winrt::check_bool(WinHttpReadData(ask.get(), part, sizeof part, &n));
      if (!n) break;
      if (body.size() > 1 << 20) throw winrt::hresult_error(E_BOUNDS);
    }
    return Json::Parse(winrt::to_hstring(body));
  }
  static std::wstring rounded(double v) { wchar_t s[32]; swprintf_s(s, L"%.2f", v); return s; }
 public:
  struct State { int request = 0; Place place; Weather weather; };
  static void ask(HWND w, Place place, int request) {
    std::thread([w, place, request]() mutable {
      auto s = std::make_unique<State>();
      s->request = request; s->weather.state = Weather::Failed;
      try {
        if (!place.known) {
          s->weather.state = Weather::Unknown;
          for (auto name = place.name; !name.empty();) { // "Vienna Austria" finds nothing, "Vienna" does: words are left out from the end.
            auto all = get(L"geocoding-api.open-meteo.com", L"/v1/search?count=1&name=" + std::wstring(Uri::EscapeComponent(name)));
            if (!all.HasKey(L"results") || !all.GetNamedArray(L"results").Size()) {
              auto cut = name.find_last_of(L" ,");
              name.resize(cut == std::wstring::npos ? 0 : cut);
              while (!name.empty() && (name.back() == L' ' || name.back() == L',')) name.pop_back();
              continue;
            }
            auto o = all.GetNamedArray(L"results").GetObjectAt(0);
            place = {std::wstring(o.GetNamedString(L"name")), o.GetNamedNumber(L"latitude"), o.GetNamedNumber(L"longitude"), true};
            break;
          }
        }
        if (place.known) {
          DWORD us = 0;
          GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IMEASURE | LOCALE_RETURN_NUMBER, reinterpret_cast<wchar_t*>(&us), sizeof us / sizeof(wchar_t));
          auto o = get(L"api.open-meteo.com", L"/v1/forecast?latitude=" + rounded(place.lat) + L"&longitude=" + rounded(place.lon) +
            L"&current=temperature_2m,weather_code,is_day&hourly=temperature_2m,weather_code,is_day,precipitation_probability&forecast_hours=9&timezone=auto" + (us == 1 ? L"&temperature_unit=fahrenheit" : L""));
          auto now = o.GetNamedObject(L"current"), hourly = o.GetNamedObject(L"hourly");
          auto& r = s->weather;
          r.now = {-1, int(std::lround(now.GetNamedNumber(L"temperature_2m"))), int(now.GetNamedNumber(L"weather_code")), 0, now.GetNamedNumber(L"is_day") != 0};
          auto time = hourly.GetNamedArray(L"time"), rain = hourly.GetNamedArray(L"precipitation_probability");
          for (uint32_t i = 1; i < time.Size(); i++) { // The first one is the hour that has begun.
            Weather::Hour h;
            h.hour = std::stoi(std::wstring(time.GetStringAt(i)).substr(11, 2));
            h.temp = int(std::lround(hourly.GetNamedArray(L"temperature_2m").GetNumberAt(i)));
            h.code = int(hourly.GetNamedArray(L"weather_code").GetNumberAt(i));
            h.day = hourly.GetNamedArray(L"is_day").GetNumberAt(i) != 0;
            if (rain.GetAt(i).ValueType() == winrt::Windows::Data::Json::JsonValueType::Number) h.rain = int(rain.GetNumberAt(i));
            r.hours.push_back(h);
          }
          r.state = Weather::Ready;
        }
      } catch (winrt::hresult_error const& e) { // Offline, or an answer of another shape.
        wchar_t code[16];
        swprintf_s(code, L"0x%08X", unsigned(e.code()));
        s->weather.state = Weather::Failed; s->weather.error = code;
      } catch (...) { s->weather.state = Weather::Failed; }
      s->place = place; s->weather.place = place.name;
      if (PostMessageW(w, WM_WEATHER, 0, LPARAM(s.get()))) s.release();
    }).detach();
  }
};
}
