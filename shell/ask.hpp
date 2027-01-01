// "Ask Luma AI": sends a request in words to Core, where a local model turns it into a PowerShell command. See docs/CORE.md.
// Core decides what may run without a yes, and refuses the rest. This only shows it and passes the yes on.
#pragma once
#include "activity.hpp"
#include "search.hpp"
namespace luma {
constexpr UINT WM_ASK = WM_APP + 31;
class AskFeed {
 public:
  enum Kind { Status, Install, Question, Run };
  struct Reply { int serial = 0; Kind kind = Status; DWORD code = 0; winrt::Windows::Data::Json::JsonObject data{nullptr}; }; // code 0: Core did not answer
  static void send(HWND w, int serial, Kind kind, std::wstring const& text = L"", bool confirmed = false) {
    std::thread([=] {
      auto r = std::make_unique<Reply>();
      r->serial = serial; r->kind = kind;
      try {
        using namespace winrt::Windows::Data::Json;
        JsonObject body;
        if (kind == Question) body.Insert(L"text", JsonValue::CreateStringValue(text));
        if (kind == Run) { body.Insert(L"command", JsonValue::CreateStringValue(text)); body.Insert(L"confirmed", JsonValue::CreateBooleanValue(confirmed)); }
        auto out = talk(kind == Status ? L"GET" : L"POST", kind == Question ? L"/v1/assistant/ask" : kind == Run ? L"/v1/assistant/run" : L"/v1/assistant",
          kind == Question || kind == Run ? winrt::to_string(body.Stringify()) : std::string(), &r->code);
        r->data = JsonObject::Parse(winrt::to_hstring(out));
      } catch (...) { r->code = 0; }
      if (PostMessageW(w, WM_ASK, 0, LPARAM(r.get()))) r.release();
    }).detach();
  }
  // Breaks at spaces where there are some.
  static std::vector<std::wstring> wrap(std::wstring const& s, size_t width = 86, size_t most = 12) {
    std::vector<std::wstring> out;
    std::wistringstream lines(s);
    for (std::wstring l; std::getline(lines, l) && out.size() < most;) {
      if (!l.empty() && l.back() == L'\r') l.pop_back();
      while (l.size() > width && out.size() < most) {
        auto cut = l.rfind(L' ', width);
        if (cut == std::wstring::npos || cut < width / 2) cut = width; else cut++;
        out.push_back(l.substr(0, cut)); l.erase(0, cut);
      }
      if (out.size() < most) out.push_back(l); else out.back() += L" \x2026";
    }
    return out;
  }
  static std::vector<Found> files(winrt::Windows::Data::Json::JsonObject const& d) {
    std::vector<Found> out;
    for (auto v : d.GetNamedArray(L"files")) {
      auto o = v.GetObject();
      std::wstring path(o.GetNamedString(L"path"));
      double size = o.GetNamedNumber(L"size", -1);
      out.push_back({std::wstring(o.GetNamedString(L"name")), (size >= 0 ? bytes(size) + L"  \x00B7  " : std::wstring()) + path.substr(0, path.find_last_of(L'\\')), path, size < 0 ? icon::Folder : icon::File, nullptr, true});
    }
    return out;
  }
  static std::wstring trouble(DWORD code, std::wstring const& e, bool change) {
    if (!code) return L"Luma Core does not answer.";
    if (e == L"game_running") return L"Off while a game runs, so that it takes no graphics memory from it.";
    if (e == L"busy") return L"Another request is still running.";
    if (e == L"took_too_long") return L"Stopped after a minute. Try naming a folder.";
    if (e == L"stopped_halfway") return L"Stopped after ten minutes. Part of it may be done.";
    if (e == L"no_working_command") return L"The model found no command that works. Try other words.";
    if (e == L"model_failed") return L"The model could not be started or did not answer.";
    return change ? L"That did not work. Part of it may be done." : L"That did not work.";
  }
 private:
  static std::string talk(wchar_t const* verb, wchar_t const* path, std::string body, DWORD* code) {
    struct Handle { HINTERNET h; ~Handle() { if (h) WinHttpCloseHandle(h); } };
    auto key = ActivityFeed::token();
    Handle session{key.empty() ? nullptr : WinHttpOpen(L"Luma", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
    if (!session.h) return "";
    WinHttpSetTimeouts(session.h, 2000, 2000, 5000, 660000); // A change may take ten minutes.
    Handle link{WinHttpConnect(session.h, L"127.0.0.1", 17643, 0)};
    Handle request{link.h ? WinHttpOpenRequest(link.h, verb, path, nullptr, nullptr, nullptr, 0) : nullptr};
    auto header = L"Content-Type: application/json\r\nAuthorization: Bearer " + key;
    DWORD n = sizeof *code;
    if (!request.h || !WinHttpSendRequest(request.h, header.c_str(), DWORD(-1), body.empty() ? nullptr : body.data(), DWORD(body.size()), DWORD(body.size()), 0) || !WinHttpReceiveResponse(request.h, nullptr) ||
        !WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, code, &n, nullptr)) return "";
    std::string out;
    char part[8192];
    while (WinHttpReadData(request.h, part, sizeof part, &n) && n && out.size() < (1u << 20)) out.append(part, n);
    return out;
  }
};
}
