// The weather for one place, from Open-Meteo (no account, no key). Nothing is sent before the person has typed a place;
// then its name goes out once, and its rounded position every half hour.
#pragma once
#include "system.hpp"
#include <winrt/Windows.Web.Http.h>
namespace luma {
constexpr UINT WM_WEATHER = WM_APP + 10;
struct Place { std::wstring name; double lat = 0, lon = 0; bool known = false; };

class Forecast {
  using Json = winrt::Windows::Data::Json::JsonObject;
  using Uri = winrt::Windows::Foundation::Uri;
  static Json get(std::wstring const& url) {
    auto ask = winrt::Windows::Web::Http::HttpClient().GetStringAsync(Uri(url));
    if (ask.wait_for(std::chrono::seconds(15)) != winrt::Windows::Foundation::AsyncStatus::Completed) { ask.Cancel(); throw winrt::hresult_error(E_FAIL); }
    return Json::Parse(ask.GetResults());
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
          auto all = get(L"https://geocoding-api.open-meteo.com/v1/search?count=1&name=" + std::wstring(Uri::EscapeComponent(place.name)));
          if (!all.HasKey(L"results") || !all.GetNamedArray(L"results").Size()) s->weather.state = Weather::Unknown;
          else {
            auto o = all.GetNamedArray(L"results").GetObjectAt(0);
            place = {std::wstring(o.GetNamedString(L"name")), o.GetNamedNumber(L"latitude"), o.GetNamedNumber(L"longitude"), true};
          }
        }
        if (place.known) {
          DWORD us = 0;
          GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IMEASURE | LOCALE_RETURN_NUMBER, reinterpret_cast<wchar_t*>(&us), sizeof us / sizeof(wchar_t));
          auto o = get(L"https://api.open-meteo.com/v1/forecast?latitude=" + rounded(place.lat) + L"&longitude=" + rounded(place.lon) +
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
      } catch (...) { s->weather.state = Weather::Failed; } // Offline, or an answer of another shape.
      s->place = place; s->weather.place = place.name;
      if (PostMessageW(w, WM_WEATHER, 0, LPARAM(s.get()))) s.release();
    }).detach();
  }
};
}
