// luma-menu: Luma's right-click menu for the desktop and for files in Explorer.
//   luma-menu.exe [--log FILE]    run        luma-menu.exe --exit    stop
//   luma-menu.exe --render FILE   draw a sample menu to a picture, no windows
// The entries are the real ones: they come from Windows and installed programs through the documented
// shell interfaces. Shift + right-click opens Microsoft's own menu. If anything is unclear about what was
// clicked, the click is handed back to Windows. Runs apart from the bar, because it loads other programs' menu extensions.
#include "skin.hpp"
#include <exdisp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlguid.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdio>
#include <share.h>
#include <thread>
using Microsoft::WRL::ComPtr;

static FILE* g_log; static void say(const char* f, auto... a) { if (g_log) { fprintf(g_log, "%llu ", GetTickCount64()); fprintf(g_log, f, a...); fputc('\n', g_log); fflush(g_log); } }
constexpr const wchar_t* Class = L"LumaMenu"; constexpr UINT Open = WM_APP + 1, Quit = WM_APP + 2; constexpr UINT_PTR Late = 1; constexpr ULONG_PTR Ours = 0x4C756D61; constexpr WORD Key = 0x9B;
static HWND g_wnd; static DWORD g_hooks; static Skin* g_skin; static ComPtr<IContextMenu> g_menu; static POINT g_at; static HWND g_view; static bool g_busy, g_again; static std::atomic<int> g_clicks; static int g_done;

// ---- which clicks to take ----
static HWND files(POINT p) { // the file area of the desktop or an Explorer window, or nothing
  HWND h = WindowFromPoint(p); wchar_t c[64]{}; GetClassNameW(h, c, 64);
  if (!wcscmp(c, L"Progman") || !wcscmp(c, L"WorkerW")) return FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr); // desktop with its icons hidden
  if (!wcscmp(c, L"SHELLDLL_DefView")) { GetClassNameW(GetAncestor(h, GA_ROOT), c, 64); return !wcscmp(c, L"Progman") || !wcscmp(c, L"WorkerW") ? h : nullptr; }
  if (wcscmp(c, L"SysListView32") && wcscmp(c, L"DirectUIHWND")) return nullptr;
  HWND v = GetParent(h); GetClassNameW(v, c, 64); if (wcscmp(c, L"SHELLDLL_DefView")) return nullptr;
  GetClassNameW(GetAncestor(v, GA_ROOT), c, 64); return !wcscmp(c, L"Progman") || !wcscmp(c, L"WorkerW") || !wcscmp(c, L"CabinetWClass") ? v : nullptr;
}
static void inject(DWORD flags) { INPUT i{}; i.type = INPUT_MOUSE; i.mi.dwFlags = flags; i.mi.dwExtraInfo = Ours; SendInput(1, &i, sizeof i); }
// A quick click on a fast mouse slips a little. Only a long or slow pull is a drag.
static bool dragged(POINT now, POINT from, DWORD ms) { int d = std::max(std::abs(now.x - from.x), std::abs(now.y - from.y)); return d > 80 || (d > 10 && ms > 350); }
static LRESULT CALLBACK mouse(int code, WPARAM w, LPARAM l) {
  static bool held; static DWORD since; static POINT from; static HWND view; auto m = (MSLLHOOKSTRUCT*)l;
  if (code == HC_ACTION && m->dwExtraInfo != Ours) {
    if (w == WM_RBUTTONDOWN) { held = false; if (!(GetAsyncKeyState(VK_SHIFT) & 0x8000) && (view = files(m->pt))) { held = true; from = m->pt; since = m->time; return 1; } }
    else if (w == WM_MOUSEMOVE && held && dragged(m->pt, from, m->time - since)) { held = false; inject(MOUSEEVENTF_RIGHTDOWN); } // dragging with the right button stays Windows' own
    else if (w == WM_RBUTTONUP && held) { held = false; g_at = from; g_view = view; INPUT k[2]{}; for (int i = 0; i < 2; i++) { k[i].type = INPUT_KEYBOARD; k[i].ki.wVk = Key; k[i].ki.dwFlags = i ? KEYEVENTF_KEYUP : 0; } g_clicks++; SendInput(2, k, sizeof *k); PostMessageW(g_wnd, Open, 0, 0); return 1; } // our hotkey: brings the right to take the focus
  }
  return CallNextHookEx(nullptr, code, w, l);
}
static void note(const char* why) { // kept, so a menu that was not Luma's can be explained later
  wchar_t f[MAX_PATH]; if (!GetEnvironmentVariableW(L"LOCALAPPDATA", f, MAX_PATH - 20)) return; wcscat_s(f, L"\\Luma\\menu.txt"); WIN32_FILE_ATTRIBUTE_DATA a{}; bool big = GetFileAttributesExW(f, GetFileExInfoStandard, &a) && a.nFileSizeLow > 20000;
  if (FILE* o = _wfsopen(f, big ? L"w" : L"a", _SH_DENYNO)) { SYSTEMTIME t; GetLocalTime(&t); fprintf(o, "%04d-%02d-%02d %02d:%02d:%02d  %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, why); fclose(o); }
}
static void native(const char* why) { say("handed back to Windows: %s", why); note(why); inject(MOUSEEVENTF_RIGHTDOWN); inject(MOUSEEVENTF_RIGHTUP); }

// ---- what was clicked ----
struct Place { ComPtr<IShellBrowser> browser; ComPtr<IShellView> view; ComPtr<IFolderView2> folder; bool desktop = false; };
static bool locate(HWND view, Place& p) {
  ComPtr<IShellWindows> all; if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)))) return false;
  auto take = [&](IDispatch* d) { ComPtr<IServiceProvider> s; ComPtr<IShellBrowser> b; ComPtr<IShellView> v; HWND h; if (!d || FAILED(d->QueryInterface(IID_PPV_ARGS(&s))) || FAILED(s->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&b))) || FAILED(b->QueryActiveShellView(&v)) || FAILED(v->GetWindow(&h)) || h != view) return false; p.browser = b; p.view = v; return SUCCEEDED(v.As(&p.folder)); };
  wchar_t c[32]{}; GetClassNameW(GetAncestor(view, GA_ROOT), c, 32); p.desktop = wcscmp(c, L"CabinetWClass") != 0;
  if (p.desktop) { VARIANT a{}, e{}; a.vt = VT_I4; a.lVal = CSIDL_DESKTOP; long h; ComPtr<IDispatch> d; return all->FindWindowSW(&a, &e, SWC_DESKTOP, &h, SWFO_NEEDDISPATCH, &d) == S_OK && take(d.Get()); }
  long n = 0; all->get_Count(&n); for (long i = 0; i < n; i++) { VARIANT k{}; k.vt = VT_I4; k.lVal = i; ComPtr<IDispatch> d; if (all->Item(k, &d) == S_OK && take(d.Get())) return true; }
  return false;
}
enum class Hit { Item, Empty, Other, Text, Unknown }; // Unknown: Explorer did not answer
static Hit hit(POINT at) { // selects the item under the pointer, unless it already belongs to the selection
  ComPtr<IUIAutomation> ui; ComPtr<IUIAutomationElement> e; ComPtr<IUIAutomationTreeWalker> walk; if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ui))) || FAILED(ui->ElementFromPoint(at, &e)) || !e) return Hit::Unknown; ui->get_RawViewWalker(&walk);
  for (int i = 0; e && i < 12; i++) {
    CONTROLTYPEID t = 0; e->get_CurrentControlType(&t);
    if (t == UIA_ListItemControlTypeId || t == UIA_DataItemControlTypeId) { ComPtr<IUIAutomationSelectionItemPattern> s; if (FAILED(e->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&s))) || !s) return Hit::Other; BOOL on = FALSE; s->get_CurrentIsSelected(&on); if (!on && FAILED(s->Select())) return Hit::Other; return Hit::Item; }
    if (t == UIA_ListControlTypeId || t == UIA_PaneControlTypeId || t == UIA_WindowControlTypeId) return Hit::Empty;
    if (t == UIA_HeaderControlTypeId || t == UIA_HeaderItemControlTypeId || t == UIA_ScrollBarControlTypeId || t == UIA_ButtonControlTypeId) return Hit::Other;
    if (t == UIA_EditControlTypeId) { BOOL focus = FALSE; e->get_CurrentHasKeyboardFocus(&focus); if (focus) return Hit::Text; } // renaming: the text menu
    ComPtr<IUIAutomationElement> up; walk->GetParentElement(e.Get(), &up); e = up;
  }
  return Hit::Other;
}

// ---- line icons for entries Windows names itself ----
static std::map<UINT, wchar_t> g_own;
static wchar_t sign(UINT id, std::wstring const&) {
  if (auto i = g_own.find(id); i != g_own.end()) return i->second; if (!g_menu || id < 1 || id > 0x7000) return 0;
  wchar_t v[128]{}; if (FAILED(g_menu->GetCommandString(id - 1, GCS_VERBW, nullptr, (LPSTR)v, 127))) return 0;
  static const struct { const wchar_t* verb; wchar_t c; } k[] = {{L"open", 0xE8E5}, {L"opennewwindow", 0xE8A7}, {L"opennewtab", 0xE8A7}, {L"edit", 0xE70F}, {L"print", 0xE749}, {L"runas", 0xE7EF}, {L"cut", 0xE8C6}, {L"copy", 0xE8C8}, {L"paste", 0xE77F}, {L"delete", 0xE74D}, {L"rename", 0xE8AC}, {L"link", 0xE71B}, {L"properties", 0xE946}, {L"copyaspath", 0xE8C8}, {L"pintohome", 0xE718}, {L"pintostartscreen", 0xE718}, {L"PinToStartScreen", 0xE718}, {L"Windows.ModernShare", 0xE72D}, {L"display", 0xE7F4}, {L"Personalize", 0xE771}, {L"openas", 0xE7AC}, {L"find", 0xE721}, {L"cmd", 0xE756}, {L"Powershell", 0xE756}, {L"setdesktopwallpaper", 0xE91B}, {L"undo", 0xE7A7}};
  for (auto& e : k) if (!_wcsicmp(e.verb, v)) return e.c; return 0;
}
enum { Big = 0x8000, Medium, Small, Arrange, Refresh, Paste, ByName, BySize, ByType, ByDate, Display, Personal, Terminal, ViewMenu, SortMenu, MakeFolder };

// The shell's NewFolder extension can silently do nothing outside Explorer.
// Create atomically, then let the original shell view handle inline rename.
static DWORD make_folder(const std::wstring& parent, std::wstring& created) {
  if (parent.empty()) return ERROR_PATH_NOT_FOUND;
  const auto base = parent + (parent.back() == L'\\' ? L"" : L"\\") + L"New folder";
  for (unsigned i = 1; i <= 10000; ++i) {
    auto candidate = i == 1 ? base : base + L" (" + std::to_wstring(i) + L")";
    if (CreateDirectoryW(candidate.c_str(), nullptr)) {
      created = candidate;
      return ERROR_SUCCESS;
    }
    DWORD error = GetLastError();
    if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) return error;
  }
  return ERROR_ALREADY_EXISTS;
}

static void new_folder(Place& p, HWND root, const std::wstring& path) {
  SetForegroundWindow(root);
  std::wstring created;
  if (DWORD error = make_folder(path, created)) {
    wchar_t message[512]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, error, 0, message, 512, nullptr);
    MessageBoxW(root, *message ? message : L"Unable to create the folder.", L"New folder", MB_ICONERROR);
    return;
  }
  SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW | SHCNF_FLUSH, created.c_str(), nullptr);
  PIDLIST_ABSOLUTE id = nullptr;
  if (SUCCEEDED(SHParseDisplayName(created.c_str(), nullptr, &id, 0, nullptr))) {
    for (int i = 0; i < 10; ++i) {
      if (p.view->SelectItem(ILFindLastID(id), SVSI_EDIT | SVSI_SELECT | SVSI_FOCUSED |
                              SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE) == S_OK) break;
      Sleep(30);
    }
    CoTaskMemFree(id);
  }
}
static void add(HMENU m, UINT id, const wchar_t* t, wchar_t c = 0, UINT flags = 0) { AppendMenuW(m, MF_STRING | flags, id, t); if (c) g_own[id] = c; }
static void drop(HMENU m, UINT id, const wchar_t* t, wchar_t c, HMENU sub) { MENUITEMINFOW q{sizeof q}; q.fMask = MIIM_ID | MIIM_STRING | MIIM_SUBMENU; q.wID = id; q.hSubMenu = sub; q.dwTypeData = const_cast<wchar_t*>(t); InsertMenuItemW(m, GetMenuItemCount(m), TRUE, &q); g_own[id] = c; }

static const PROPERTYKEY Sorts[] = {{{0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 10}, {{0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 12}, {{0x28636AA6, 0x953D, 0x11D2, {0xB5, 0xD6, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0xD0}}, 11}, {{0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 14}}; // name, size, type, date modified

static void show() {
  const POINT at = g_at; const HWND view = g_view; // a further click changes them
  Place p; for (int i = 0; IsWindow(view) && !locate(view, p) && i < 5; i++) Sleep(60); // Explorer is busy at times
  if (!p.folder) return native("no folder view");
  say("view found"); Hit on = hit(at); for (int i = 0; on == Hit::Unknown && i < 4; i++) { Sleep(60); on = hit(at); } say("hit %d", (int)on);
  if (p.desktop && (on == Hit::Other || on == Hit::Unknown)) { note("desktop: unclear spot, taken as empty"); on = Hit::Empty; } // the desktop has no other parts
  if (on == Hit::Text) return native("text is being edited"); if (on == Hit::Unknown) return native("Explorer did not answer"); if (on == Hit::Other) return native("not a file or empty space"); if (on == Hit::Empty) p.view->SelectItem(nullptr, SVSI_DESELECTOTHERS);
  ComPtr<IShellItem> here; if (FAILED(p.folder->GetFolder(IID_PPV_ARGS(&here)))) return native("no folder"); PWSTR name = nullptr; std::wstring path; if (SUCCEEDED(here->GetDisplayName(SIGDN_FILESYSPATH, &name))) { path = name; CoTaskMemFree(name); }
  if (p.desktop && on == Hit::Empty && SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &name))) {
    path = name; CoTaskMemFree(name);
  }
  ComPtr<IShellItemArray> chosen; DWORD count = 0; g_menu.Reset(); g_own.clear();
  if (on == Hit::Item) { for (int i = 0; i < 20 && !count; i++) { chosen.Reset(); if (SUCCEEDED(p.folder->GetSelection(FALSE, &chosen)) && chosen) chosen->GetCount(&count); if (!count) Sleep(10); } if (!count || FAILED(chosen->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&g_menu)))) return native("no menu for this item"); }
  else { ComPtr<IShellFolder> f; if (SUCCEEDED(here->BindToHandler(nullptr, BHID_SFObject, IID_PPV_ARGS(&f)))) f->CreateViewObject(g_wnd, IID_PPV_ARGS(&g_menu)); }
  say("%lu selected, entries %s", count, g_menu ? "ready" : "missing"); HMENU m = CreatePopupMenu(); UINT mode = 0; int size = 0;
  if (on == Hit::Empty) {
    HMENU v = CreatePopupMenu(), s = CreatePopupMenu(); FOLDERVIEWMODE fm = FVM_AUTO; p.folder->GetViewModeAndIconSize(&fm, &size); mode = fm; SORTCOLUMN by{}; p.folder->GetSortColumns(&by, 1); DWORD flags = 0; p.folder->GetCurrentFolderFlags(&flags);
    bool ic = mode == FVM_ICON; add(v, Big, L"Large icons", 0, ic && size >= 90 ? MF_CHECKED : 0); add(v, Medium, L"Medium icons", 0, ic && size >= 40 && size < 90 ? MF_CHECKED : 0); add(v, Small, p.desktop ? L"Small icons" : L"Details", 0, (p.desktop ? size < 40 : mode == FVM_DETAILS) ? MF_CHECKED : 0);
    if (p.desktop) { AppendMenuW(v, MF_SEPARATOR, 0, nullptr); add(v, Arrange, L"Arrange icons automatically", 0, flags & FWF_AUTOARRANGE ? MF_CHECKED : 0); }
    const wchar_t* n[] = {L"Name", L"Size", L"Type", L"Date modified"}; for (int i = 0; i < 4; i++) add(s, ByName + i, n[i], 0, IsEqualPropertyKey(by.propkey, Sorts[i]) ? MF_CHECKED : 0);
    drop(m, ViewMenu, L"View", 0xE8A9, v); drop(m, SortMenu, L"Sort by", 0xE8CB, s); add(m, Refresh, L"Refresh", 0xE72C); AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    add(m, Paste, L"Paste\tCtrl+V", 0xE77F, !path.empty() && (IsClipboardFormatAvailable(CF_HDROP) || IsClipboardFormatAvailable(RegisterClipboardFormatW(CFSTR_SHELLIDLIST))) ? 0 : MF_GRAYED); AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
  }
  if (on == Hit::Empty && !path.empty()) add(m, MakeFolder, L"New folder\tCtrl+Shift+N", 0xE8F4);
  if (g_menu) g_menu->QueryContextMenu(m, GetMenuItemCount(m), 1, 0x7000, CMF_NORMAL | (on == Hit::Item ? CMF_CANRENAME | CMF_ITEMMENU | (p.desktop ? 0 : CMF_EXPLORE) : CMF_NODEFAULT));
  say("entries read"); auto has = [&](const wchar_t* verb) { wchar_t v[128]; for (int i = GetMenuItemCount(m); g_menu && i-- > 0;) { UINT id = GetMenuItemID(m, i); v[0] = 0; if (id >= 1 && id <= 0x7000 && SUCCEEDED(g_menu->GetCommandString(id - 1, GCS_VERBW, nullptr, (LPSTR)v, 127)) && !_wcsicmp(v, verb)) return true; } return false; };
  if (on == Hit::Empty) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); if (!path.empty()) add(m, Terminal, L"Open Terminal here", 0xE756); if (p.desktop && !has(L"display")) add(m, Display, L"Display settings", 0xE7F4); if (p.desktop && !has(L"Personalize")) add(m, Personal, L"Personalize", 0xE771); }
  UINT dx = 96, dy; if (HMODULE sh = LoadLibraryW(L"shcore.dll")) if (auto f = (HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*))GetProcAddress(sh, "GetDpiForMonitor")) f(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), 0, &dx, &dy);
  UINT pick; { Skin skin(dx); skin.glyph = sign; skin.foreign = [](UINT msg, WPARAM w, LPARAM l, LRESULT* out) { ComPtr<IContextMenu3> c3; ComPtr<IContextMenu2> c2; if (!g_menu) return false; if (SUCCEEDED(g_menu.As(&c3))) return SUCCEEDED(c3->HandleMenuMsg2(msg, w, l, out)); return SUCCEEDED(g_menu.As(&c2)) && SUCCEEDED(c2->HandleMenuMsg(msg, w, l)); };
    skin.dress(m); g_skin = &skin; SetForegroundWindow(g_wnd); say("menu open, %d entries, %s", GetMenuItemCount(m), on == Hit::Item ? "files" : "empty space"); pick = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, g_wnd, nullptr); PostMessageW(g_wnd, WM_NULL, 0, 0); g_skin = nullptr; skin.undress(m); }
  say("menu closed, chose %u", pick); HWND root = GetAncestor(view, GA_ROOT);
  if (pick >= 1 && pick <= 0x7000) {
    wchar_t v[128]{}; g_menu->GetCommandString(pick - 1, GCS_VERBW, nullptr, (LPSTR)v, 127); ComPtr<IShellItem> one; if (count == 1) chosen->GetItemAt(0, &one); SFGAOF a = 0; if (one) one->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &a);
    PIDLIST_ABSOLUTE id = nullptr; if (one) SHGetIDListFromObject(one.Get(), &id);
    if (on == Hit::Empty && !path.empty() && !_wcsicmp(v, L"NewFolder")) new_folder(p, root, path);
    else if (!_wcsicmp(v, L"rename") && id) { SetForegroundWindow(root); p.view->SelectItem(ILFindLastID(id), SVSI_EDIT | SVSI_SELECT | SVSI_FOCUSED | SVSI_DESELECTOTHERS); }
    else if (!_wcsicmp(v, L"open") && !p.desktop && id && (a & (SFGAO_FOLDER | SFGAO_STREAM)) == SFGAO_FOLDER) p.browser->BrowseObject(id, SBSP_SAMEBROWSER | SBSP_ABSOLUTE);
    else { char dir[MAX_PATH]{}; WideCharToMultiByte(CP_ACP, 0, path.c_str(), -1, dir, MAX_PATH - 1, nullptr, nullptr); CMINVOKECOMMANDINFOEX c{sizeof c}; c.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE | CMIC_MASK_ASYNCOK; c.hwnd = g_wnd; c.lpVerb = (LPCSTR)(UINT_PTR)(pick - 1); c.lpVerbW = (LPCWSTR)(UINT_PTR)(pick - 1); if (!path.empty()) { c.lpDirectory = dir; c.lpDirectoryW = path.c_str(); } c.nShow = SW_SHOWNORMAL; c.ptInvoke = at; HRESULT r = g_menu->InvokeCommand((CMINVOKECOMMANDINFO*)&c); say("command result 0x%08lx", (unsigned long)r); }
    if (id) CoTaskMemFree(id);
  } else switch (pick) {
    case MakeFolder: new_folder(p, root, path); break;
    case Big: p.folder->SetViewModeAndIconSize(FVM_ICON, 96); break; case Medium: p.folder->SetViewModeAndIconSize(FVM_ICON, 48); break; case Small: p.desktop ? p.folder->SetViewModeAndIconSize(FVM_ICON, 32) : p.folder->SetCurrentViewMode(FVM_DETAILS); break;
    case Arrange: { DWORD f = 0; p.folder->GetCurrentFolderFlags(&f); p.folder->SetCurrentFolderFlags(FWF_AUTOARRANGE, f & FWF_AUTOARRANGE ? 0 : FWF_AUTOARRANGE); break; }
    case Refresh: p.view->Refresh(); break;
    case ByName: case BySize: case ByType: case ByDate: { SORTCOLUMN now{}, s{Sorts[pick - ByName], pick == ByDate || pick == BySize ? SORT_DESCENDING : SORT_ASCENDING}; p.folder->GetSortColumns(&now, 1); if (IsEqualPropertyKey(now.propkey, s.propkey)) s.direction = now.direction == SORT_ASCENDING ? SORT_DESCENDING : SORT_ASCENDING; p.folder->SetSortColumns(&s, 1); break; }
    case Paste: { ComPtr<IShellItem> f; ComPtr<IContextMenu> c; if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&f))) && SUCCEEDED(f->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&c)))) { HMENU t = CreatePopupMenu(); c->QueryContextMenu(t, 0, 1, 0x7000, CMF_NORMAL); CMINVOKECOMMANDINFO i{sizeof i, 0, g_wnd, "paste", nullptr, nullptr, SW_SHOWNORMAL, 0, nullptr}; say("paste 0x%08lx", (unsigned long)c->InvokeCommand(&i)); DestroyMenu(t); } break; }
    case Display: ShellExecuteW(nullptr, nullptr, L"ms-settings:display", nullptr, nullptr, SW_SHOWNORMAL); break; case Personal: ShellExecuteW(nullptr, nullptr, L"ms-settings:personalization", nullptr, nullptr, SW_SHOWNORMAL); break;
    case Terminal: if ((INT_PTR)ShellExecuteW(nullptr, nullptr, L"wt.exe", L"-d .", path.c_str(), SW_SHOWNORMAL) <= 32) ShellExecuteW(nullptr, nullptr, L"powershell.exe", nullptr, path.c_str(), SW_SHOWNORMAL); break;
    default: SetForegroundWindow(root);
  }
  DestroyMenu(m); // g_menu stays alive: some commands finish later
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  LRESULT out = 0; if (g_skin && g_skin->message(h, m, w, l, &out)) return out;
  if (m == WM_HOTKEY) { // a click while a menu is open closes that one and opens the next
    g_done = g_clicks; if (g_busy) { g_again = true; if (g_skin) EndMenu(); return 0; }
    g_busy = true; do { g_again = false; show(); } while (g_again); g_busy = false; return 0;
  }
  if (m == Open) { SetTimer(h, Late, 150, nullptr); return 0; } // some windows in front keep the hotkey away
  if (m == WM_TIMER && w == Late) { KillTimer(h, Late); if (g_done != g_clicks) SendMessageW(h, WM_HOTKEY, 0, 0); return 0; }
  if (m == Quit || m == WM_CLOSE) { PostQuitMessage(0); return 0; }
  return DefWindowProcW(h, m, w, l);
}
static int render(const wchar_t* file) { // a sample, drawn with the same code
  Skin s(144); std::vector<Skin::Row> r; auto row = [&](const wchar_t* t, wchar_t g, const wchar_t* k = L"", bool sub = false) { Skin::Row x; x.text = t; x.glyph = g; x.keys = k; x.sub = sub; x.line = !*t; r.push_back(x); };
  row(L"View", 0xE8A9, L"", true); row(L"Sort by", 0xE8CB, L"", true); row(L"Refresh", 0xE72C); row(L"", 0); row(L"Paste", 0xE77F, L"Ctrl+V"); row(L"New", 0xE710, L"", true); row(L"", 0); row(L"Open Terminal here", 0xE756); row(L"Display settings", 0xE7F4); row(L"Personalize", 0xE771);
  int w = 0, h = s.px(8); for (auto& x : r) { SIZE z = s.measure(x, 0); w = std::max<int>(w, z.cx); h += z.cy; } w += s.px(16); Gdiplus::Bitmap b(w, h, PixelFormat32bppRGB); { Gdiplus::Graphics g(&b); g.Clear(Gdiplus::Color(13, 13, 15)); HDC dc = g.GetHDC(); int y = s.px(4); for (size_t i = 0; i < r.size(); i++) { SIZE z = s.measure(r[i], 0); DRAWITEMSTRUCT d{ODT_MENU, 0, 0, ODA_DRAWENTIRE, UINT(i == 5 ? ODS_SELECTED : i == 4 ? ODS_GRAYED : 0) | ODS_NOACCEL, nullptr, dc, {0, y, w, y + z.cy}, 0}; s.draw(d, r[i]); SelectClipRgn(dc, nullptr); y += z.cy; } g.ReleaseHDC(dc); }
  CLSID png; CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png); return b.Save(file, &png) == Gdiplus::Ok ? 0 : 1;
}
int WINAPI wWinMain(HINSTANCE in, HINSTANCE, LPWSTR, int) {
  int n; LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n); for (int i = 1; i < n; i++) { std::wstring s = v[i]; if (s == L"--exit") { HWND h = FindWindowW(Class, nullptr); if (h) PostMessageW(h, Quit, 0, 0); return h ? 0 : 1; } if (s == L"--render" && i + 1 < n) return render(v[i + 1]); if (s == L"--log" && i + 1 < n) g_log = _wfsopen(v[++i], L"w", _SH_DENYNO); }
  CreateMutexW(nullptr, TRUE, L"Local\\LumaMenu"); if (GetLastError() == ERROR_ALREADY_EXISTS) return 3; if (FAILED(OleInitialize(nullptr))) return 4;
  WNDCLASSW c{}; c.lpfnWndProc = proc; c.hInstance = in; c.lpszClassName = Class; RegisterClassW(&c); g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, Class, L"Luma menu", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, in, nullptr); if (!RegisterHotKey(g_wnd, 1, 0, Key)) return 5;
  std::thread t([in] { g_hooks = GetCurrentThreadId(); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); HHOOK h = SetWindowsHookExW(WH_MOUSE_LL, mouse, in, 0); say("mouse %s", h ? "ready" : "FAILED"); MSG m; SetTimer(nullptr, 0, 10000, nullptr);
    // Windows quietly drops a hook that answered late once too often, for example under full load. So it is renewed.
    while (GetMessageW(&m, nullptr, 0, 0) > 0) if (m.message == WM_TIMER && !(GetAsyncKeyState(VK_RBUTTON) & 0x8000)) { HHOOK next = SetWindowsHookExW(WH_MOUSE_LL, mouse, in, 0); if (next) { UnhookWindowsHookEx(h); h = next; } }
    UnhookWindowsHookEx(h); });
  MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
  PostThreadMessageW(g_hooks, WM_QUIT, 0, 0); t.join(); g_menu.Reset(); say("stopped"); return 0;
}
