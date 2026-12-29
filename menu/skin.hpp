// Luma's look for ordinary Windows menus owned by this program. Windows still runs the menu:
// keyboard, submenus, placement and screen reader events stay as they are; only the drawing changes.
#pragma once
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <objidl.h>
#include <algorithm>
#include <functional>
#include <list>
#include <map>
#include <string>
#include <vector>
namespace Gdiplus { using std::max; using std::min; }
#include <gdiplus.h>

class Skin {
public:
  static constexpr COLORREF Back = RGB(13, 13, 15), Hover = RGB(43, 43, 48), Text = RGB(236, 237, 240), Dim = RGB(112, 113, 120), Line = RGB(42, 42, 47);
  struct Row { std::wstring text, keys; HBITMAP icon = nullptr; wchar_t glyph = 0; bool line = false, sub = false, foreign = false, callback = false, danger = false; ULONG_PTR data = 0; UINT id = 0, type = 0; HBITMAP bitmap = nullptr; };
  std::function<wchar_t(UINT id, std::wstring const& text)> glyph;           // picks a line icon for an entry
  std::function<bool(UINT, WPARAM, LPARAM, LRESULT*)> foreign;               // lets a shell extension fill or draw its own part

  explicit Skin(int dpi) : dpi_(dpi) {
    Gdiplus::GdiplusStartupInput in; Gdiplus::GdiplusStartup(&gdi_, &in, nullptr);
    auto font = [&](const wchar_t* n, int px, int w) { return CreateFontW(-MulDiv(px, dpi_, 96), 0, 0, 0, w, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, n); };
    text_ = font(L"Segoe UI Variable Text", 14, 400); icons_ = font(L"Segoe Fluent Icons", 16, 400); small_ = font(L"Segoe Fluent Icons", 10, 400); back_ = CreateSolidBrush(Back);
    self() = this; hook_ = SetWindowsHookExW(WH_CALLWNDPROC, spy, nullptr, GetCurrentThreadId());
  }
  ~Skin() { UnhookWindowsHookEx(hook_); self() = nullptr; for (HGDIOBJ o : {(HGDIOBJ)text_, (HGDIOBJ)icons_, (HGDIOBJ)small_, (HGDIOBJ)back_}) DeleteObject(o); Gdiplus::GdiplusShutdown(gdi_); }
  Skin(Skin const&) = delete;
  int px(int v) const { return MulDiv(v, dpi_, 96); }

  // Takes over every entry of a menu. Call again for a submenu once it has been filled.
  void dress(HMENU m) {
    tidy(m); MENUINFO mi{sizeof mi}; mi.fMask = MIM_BACKGROUND | MIM_STYLE; mi.hbrBack = back_; mi.dwStyle = 0; SetMenuInfo(m, &mi);
    for (int i = 0, n = GetMenuItemCount(m); i < n; i++) {
      wchar_t t[512]{}; MENUITEMINFOW q{sizeof q}; q.fMask = MIIM_FTYPE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING | MIIM_BITMAP | MIIM_DATA; q.dwTypeData = t; q.cch = 511; if (!GetMenuItemInfoW(m, i, TRUE, &q)) continue;
      if (q.fType & MFT_OWNERDRAW && std::any_of(rows_.begin(), rows_.end(), [&](Row& r) { return (ULONG_PTR)&r == q.dwItemData; })) continue;
      Row& r = rows_.emplace_back(); r.text = t; r.line = q.fType & MFT_SEPARATOR; r.sub = q.hSubMenu; r.id = q.wID; r.data = q.dwItemData; r.type = q.fType; r.bitmap = q.hbmpItem; r.foreign = (q.fType & MFT_OWNERDRAW) && r.text.empty() && !r.line;
      if (auto tab = r.text.find(L'\t'); tab != r.text.npos) { r.keys = r.text.substr(tab + 1); r.text.resize(tab); }
      r.callback = q.hbmpItem == HBMMENU_CALLBACK; if (q.hbmpItem && !r.callback && (UINT_PTR)q.hbmpItem > 16) r.icon = q.hbmpItem;
      if (glyph && !r.line) r.glyph = glyph(r.id, r.text);
      q.fMask = MIIM_FTYPE | MIIM_DATA | MIIM_BITMAP; q.fType = (q.fType & (MFT_SEPARATOR | MFT_RADIOCHECK)) | MFT_OWNERDRAW; q.dwItemData = (ULONG_PTR)&r; q.hbmpItem = nullptr; SetMenuItemInfoW(m, i, TRUE, &q);
    }
  }
  // Gives the entries back as their makers left them. Windows' New menu finds the file to make in the data of the entry,
  // so this comes before an extension fills its menu again and before a command runs.
  void undress(HMENU m, bool deep = true) {
    for (int i = 0, n = GetMenuItemCount(m); i < n; i++) {
      MENUITEMINFOW q{sizeof q}; q.fMask = MIIM_FTYPE | MIIM_SUBMENU | MIIM_DATA; if (!GetMenuItemInfoW(m, i, TRUE, &q)) continue; if (deep && q.hSubMenu) undress(q.hSubMenu);
      auto r = std::find_if(rows_.begin(), rows_.end(), [&](Row& x) { return (ULONG_PTR)&x == q.dwItemData; }); if (!(q.fType & MFT_OWNERDRAW) || r == rows_.end()) continue;
      q.fMask = MIIM_FTYPE | MIIM_DATA | MIIM_BITMAP; q.fType = r->type; q.dwItemData = r->data; q.hbmpItem = r->bitmap; SetMenuItemInfoW(m, i, TRUE, &q);
    }
  }
  // For the window that owns the menu. True when the message was handled.
  bool message(HWND, UINT msg, WPARAM w, LPARAM l, LRESULT* out) {
    if (msg == WM_INITMENUPOPUP && !HIWORD(l)) { if (foreign) { undress((HMENU)w, false); foreign(msg, w, l, out); } dress((HMENU)w); *out = 0; return true; }
    if (msg == WM_MEASUREITEM) { auto m = (MEASUREITEMSTRUCT*)l; if (m->CtlType != ODT_MENU) return false; Row& r = *(Row*)m->itemData; SIZE s = measure(r, m->itemID); m->itemWidth = s.cx; m->itemHeight = s.cy; *out = TRUE; return true; }
    if (msg == WM_DRAWITEM) { auto d = (DRAWITEMSTRUCT*)l; if (d->CtlType != ODT_MENU) return false; draw(*d, *(Row*)d->itemData); *out = TRUE; return true; }
    if (msg == WM_MENUCHAR) { *out = find((HMENU)l, (wchar_t)LOWORD(w)); return true; }
    return false;
  }
  void draw(DRAWITEMSTRUCT& d, Row& r) {
    HDC dc = d.hDC; RECT q = d.rcItem; FillRect(dc, &q, back_);
    bool off = d.itemState & (ODS_GRAYED | ODS_DISABLED), on = d.itemState & ODS_SELECTED;
    if (r.line) { RECT l{q.left + px(12), (q.top + q.bottom) / 2, q.right - px(12), (q.top + q.bottom) / 2 + 1}; fill(dc, l, 0, Line); return; }
    if (on && !off) { RECT p{q.left + px(4), q.top + px(1), q.right - px(4), q.bottom - px(1)}; fill(dc, p, px(4), Hover); }
    COLORREF ink = off ? Dim : Text; SetBkMode(dc, TRANSPARENT);
    auto sign = [&](HFONT f, wchar_t c, RECT at, COLORREF k) { auto o = SelectObject(dc, f); SetTextColor(dc, k); DrawTextW(dc, &c, 1, &at, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX); SelectObject(dc, o); };
    RECT box{q.left + px(12), q.top, q.left + px(32), q.bottom};
    if (d.itemState & ODS_CHECKED) sign(icons_, 0xE73E, box, ink);
    else if (r.glyph) sign(icons_, r.glyph, box, ink);
    else if (r.icon) icon(dc, r.icon, box, off);
    else if (r.callback) callback(dc, d, r, box, off);
    if (r.foreign) { if (foreign) { DRAWITEMSTRUCT o = d; o.itemData = r.data; LRESULT x; foreign(WM_DRAWITEM, 0, (LPARAM)&o, &x); } }
    else {
      auto o = SelectObject(dc, text_); SetTextColor(dc, ink); RECT t{q.left + px(44), q.top, q.right - px(30), q.bottom}; bool cues = !(d.itemState & ODS_NOACCEL);
      DrawTextW(dc, r.text.c_str(), -1, &t, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | (cues ? 0 : DT_HIDEPREFIX));
      if (!r.keys.empty()) { SetTextColor(dc, Dim); t.right = q.right - px(16); DrawTextW(dc, r.keys.c_str(), -1, &t, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX); }
      SelectObject(dc, o);
    }
    if (r.sub) { sign(small_, 0xE76C, {q.right - px(30), q.top, q.right - px(10), q.bottom}, off ? Dim : RGB(160, 161, 168)); ExcludeClipRect(dc, q.left, q.top, q.right, q.bottom); } // keeps Windows from adding its own arrow
  }
  SIZE measure(Row& r, UINT id) {
    if (r.line) return {px(40), px(9)};
    if (r.foreign && foreign) { MEASUREITEMSTRUCT m{ODT_MENU, 0, id, 0, 0, r.data}; LRESULT x; if (foreign(WM_MEASUREITEM, 0, (LPARAM)&m, &x)) return {(LONG)m.itemWidth, (LONG)std::max<UINT>(m.itemHeight, px(30))}; }
    HDC dc = GetDC(nullptr); auto o = SelectObject(dc, text_); RECT t{}; DrawTextW(dc, r.text.c_str(), -1, &t, DT_CALCRECT | DT_SINGLELINE); int w = t.right;
    if (!r.keys.empty()) { DrawTextW(dc, r.keys.c_str(), -1, &t, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX); w += t.right + px(28); }
    SelectObject(dc, o); ReleaseDC(nullptr, dc); return {std::clamp(w + px(44 + 22), px(190), px(460)), px(31)};
  }

private:
  int dpi_; ULONG_PTR gdi_ = 0; HFONT text_, icons_, small_; HBRUSH back_; HHOOK hook_; std::list<Row> rows_;
  static Skin*& self() { static thread_local Skin* s; return s; }
  static void fill(HDC dc, RECT const& r, int radius, COLORREF c) {
    Gdiplus::Graphics g(dc); g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias); g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf); Gdiplus::SolidBrush b(Gdiplus::Color(GetRValue(c), GetGValue(c), GetBValue(c)));
    int w = r.right - r.left, h = r.bottom - r.top, d = std::min({radius * 2, w, h}); if (d < 2) { g.FillRectangle(&b, (INT)r.left, (INT)r.top, w, h); return; }
    Gdiplus::GraphicsPath p; p.AddArc((INT)r.left, (INT)r.top, d, d, 180, 90); p.AddArc((INT)r.right - d, (INT)r.top, d, d, 270, 90); p.AddArc((INT)r.right - d, (INT)r.bottom - d, d, d, 0, 90); p.AddArc((INT)r.left, (INT)r.bottom - d, d, d, 90, 90); p.CloseFigure(); g.FillPath(&b, &p);
  }
  void tidy(HMENU m) { // no doubled, leading or trailing lines
    bool line = true; for (int i = 0; i < GetMenuItemCount(m); i++) { bool l = GetMenuState(m, i, MF_BYPOSITION) & MF_SEPARATOR && !GetSubMenu(m, i); if (l && line) { RemoveMenu(m, i--, MF_BYPOSITION); continue; } line = l; }
    if (int n = GetMenuItemCount(m); n > 0 && line) RemoveMenu(m, n - 1, MF_BYPOSITION);
  }
  LRESULT find(HMENU m, wchar_t c) {
    std::vector<int> hit; int now = -1; auto up = [](wchar_t k) { return (wchar_t)(UINT_PTR)CharUpperW((LPWSTR)(UINT_PTR)k); };
    for (int i = 0, n = GetMenuItemCount(m); i < n; i++) { MENUITEMINFOW q{sizeof q}; q.fMask = MIIM_DATA | MIIM_STATE | MIIM_FTYPE; GetMenuItemInfoW(m, i, TRUE, &q); if (q.fState & MFS_HILITE) now = i; if (!(q.fType & MFT_OWNERDRAW) || !q.dwItemData) continue; auto& t = ((Row*)q.dwItemData)->text; auto a = t.find(L'&'); wchar_t k = a != t.npos && a + 1 < t.size() ? t[a + 1] : t.empty() ? 0 : t[0]; if (k && up(k) == up(c)) hit.push_back(i); }
    if (hit.empty()) return MAKELRESULT(0, MNC_IGNORE); if (hit.size() == 1) return MAKELRESULT(hit[0], MNC_EXECUTE);
    for (int h : hit) if (h > now) return MAKELRESULT(h, MNC_SELECT); return MAKELRESULT(hit[0], MNC_SELECT);
  }
  void icon(HDC dc, HBITMAP from, RECT const& box, bool off) { // programs' own icons in one tone
    BITMAP b; if (!GetObjectW(from, sizeof b, &b) || b.bmWidth <= 0 || b.bmWidth > 256) return; int w = b.bmWidth, h = std::abs(b.bmHeight); BITMAPINFO i{}; i.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0}; void* bits; HBITMAP to = CreateDIBSection(dc, &i, DIB_RGB_COLORS, &bits, nullptr, 0); if (!to) return;
    std::vector<BYTE> p((size_t)w * h * 4); GetDIBits(dc, from, 0, h, p.data(), &i, DIB_RGB_COLORS); bool alpha = false; for (size_t k = 3; k < p.size(); k += 4) alpha |= p[k] != 0;
    for (size_t k = 0; k < p.size(); k += 4) { int a = alpha ? p[k + 3] : 255; int l = (p[k] * 29 + p[k + 1] * 150 + p[k + 2] * 77) >> 8; int v = std::min(a, a * 105 / 255 + l * 150 / 255); if (off) { v = v * 45 / 100; a = a * 45 / 100; } p[k] = p[k + 1] = p[k + 2] = (BYTE)v; p[k + 3] = (BYTE)a; }
    memcpy(bits, p.data(), p.size()); HDC m = CreateCompatibleDC(dc); auto o = SelectObject(m, to); int s = px(16); SetStretchBltMode(dc, HALFTONE); BLENDFUNCTION f{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA}; AlphaBlend(dc, (box.left + box.right - s) / 2, (box.top + box.bottom - s) / 2, s, s, m, 0, 0, w, h, f); SelectObject(m, o); DeleteDC(m); DeleteObject(to);
  }
  void callback(HDC dc, DRAWITEMSTRUCT& d, Row& r, RECT const& box, bool off) { // the extension paints its icon; it is caught in a bitmap first
    if (!foreign) return; int s = px(20); BITMAPINFO i{}; i.bmiHeader = {sizeof(BITMAPINFOHEADER), s, -s, 1, 32, BI_RGB, 0, 0, 0, 0, 0}; void* bits; HBITMAP b = CreateDIBSection(dc, &i, DIB_RGB_COLORS, &bits, nullptr, 0); HDC m = CreateCompatibleDC(dc); auto o = SelectObject(m, b); RECT all{0, 0, s, s}; FillRect(m, &all, back_);
    MEASUREITEMSTRUCT q{ODT_MENU, 0, d.itemID, 0, 0, r.data}; LRESULT x; foreign(WM_MEASUREITEM, 0, (LPARAM)&q, &x); DRAWITEMSTRUCT c{ODT_MENU, 0, d.itemID, ODA_DRAWENTIRE, 0, d.hwndItem, m, all, r.data}; foreign(WM_DRAWITEM, 0, (LPARAM)&c, &x); GdiFlush();
    auto p = (BYTE*)bits; for (int k = 0; k < s * s * 4; k += 4) { int l = (p[k] * 29 + p[k + 1] * 150 + p[k + 2] * 77) >> 8; bool bg = p[k] == 15 && p[k + 1] == 13 && p[k + 2] == 13; if (!bg) p[k] = p[k + 1] = p[k + 2] = (BYTE)(off ? 40 + l / 4 : 90 + l * 150 / 255); }
    TransparentBlt(dc, (box.left + box.right - s) / 2, (box.top + box.bottom - s) / 2, s, s, m, 0, 0, s, s, Back); SelectObject(m, o); DeleteDC(m); DeleteObject(b);
  }
  static LRESULT CALLBACK spy(int code, WPARAM w, LPARAM l) {
    auto m = (CWPSTRUCT*)l; if (code == HC_ACTION && self() && (m->message == WM_NCCREATE || m->message == WM_WINDOWPOSCHANGING || m->message == WM_SHOWWINDOW)) { wchar_t c[16]{}; GetClassNameW(m->hwnd, c, 16); if (!wcscmp(c, L"#32768")) SetWindowSubclass(m->hwnd, frame, 1, 0); }
    return CallNextHookEx(nullptr, code, w, l);
  }
  static void edge(HWND h, HDC dc) { RECT r, c; GetWindowRect(h, &r); GetClientRect(h, &c); MapWindowPoints(h, nullptr, (POINT*)&c, 2); OffsetRect(&c, -r.left, -r.top); OffsetRect(&r, -r.left, -r.top); int s = SaveDC(dc); ExcludeClipRect(dc, c.left, c.top, c.right, c.bottom); HBRUSH b = CreateSolidBrush(Back); FillRect(dc, &r, b); DeleteObject(b); RestoreDC(dc, s); }
  static LRESULT CALLBACK frame(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) { // the outer edge, which menus do not let owners draw
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, frame, id);
    if (!self()) return DefSubclassProc(h, m, w, l);
    if (m == WM_NCPAINT) { HDC dc = GetWindowDC(h); edge(h, dc); ReleaseDC(h, dc); return 0; }
    LRESULT r = DefSubclassProc(h, m, w, l);
    if (m == WM_PRINT && w) edge(h, (HDC)w);
    if (m == WM_WINDOWPOSCHANGED || m == WM_SHOWWINDOW) { int round = DWMWCP_ROUND; COLORREF line = RGB(52, 52, 58); BOOL dark = TRUE; DwmSetWindowAttribute(h, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof round); DwmSetWindowAttribute(h, DWMWA_BORDER_COLOR, &line, sizeof line); DwmSetWindowAttribute(h, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark); }
    return r;
  }
};
