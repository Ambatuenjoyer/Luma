// The Windows key. Shared by the shell and by luma-keys.
#pragma once
#include <windows.h>
#include <initializer_list>
#include <thread>
#include <utility>
#include <vector>
namespace luma {
// The Windows key on its own opens Luma's Start; Win+S, Win+N and Win+A open Luma's search,
// notifications and panel. A documented low-level keyboard hook on its own thread: it compares key
// codes and keeps nothing. Windows does not pass it keys typed into programs run as administrator:
// there luma-keys, which is optional, does the same with the same code. Without that the key still
// opens Windows' own Start; Shell::on_window answers that with Luma's.
class WinKey {
  static constexpr ULONG_PTR Ours = 0x4C756D61;
  static inline bool down = false, used = false;
  static inline HHOOK hook = nullptr;
  static inline bool (*wanted)() = nullptr; // asked when the Windows key goes down; none: always
  std::thread thread;
  DWORD id = 0;
  static bool send(std::initializer_list<std::pair<WORD, DWORD>> keys) {
    std::vector<INPUT> in;
    for (auto [vk, flags] : keys) { INPUT i{INPUT_KEYBOARD}; i.ki.wVk = vk; i.ki.dwFlags = flags; i.ki.dwExtraInfo = Ours; in.push_back(i); }
    return SendInput(UINT(in.size()), in.data(), sizeof(INPUT)) == in.size();
  }
  static LRESULT CALLBACK proc(int code, WPARAM wp, LPARAM lp) {
    auto& k = *reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
    if (code != HC_ACTION || k.dwExtraInfo == Ours) return CallNextHookEx(hook, code, wp, lp);
    bool up = k.flags & LLKHF_UP;
    static DWORD held = 0;
    // The release can be missed, for example when Win+L locks the screen.
    if (!up && down && k.vkCode != VK_LWIN && k.vkCode != VK_RWIN && GetAsyncKeyState(VK_LWIN) >= 0 && GetAsyncKeyState(VK_RWIN) >= 0) down = false;
    if (k.vkCode == VK_LWIN || k.vkCode == VK_RWIN) {
      if (!up) { if (!down && (!wanted || wanted())) { used = false; down = true; } }
      else if (down) {
        // An unused key pressed before the release keeps Windows' own Start closed. It is also a
        // registered shortcut, which gives Luma the right to come to the front.
        bool alone = std::exchange(down, false) && !used;
        if (alone && send({{Start, 0}, {Start, KEYEVENTF_KEYUP}, {WORD(k.vkCode), KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY}})) return 1;
      }
    } else if (up && held == k.vkCode) { held = 0; return 1; }
    else if (!up && k.vkCode == VK_ESCAPE && !down && GetAsyncKeyState(VK_CONTROL) < 0 && GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_MENU) >= 0) { // Ctrl+Esc, the other way to Start
      if (held == VK_ESCAPE) return 1;
      if ((!wanted || wanted()) && send({{WORD(VK_LCONTROL), KEYEVENTF_KEYUP}, {WORD(VK_RCONTROL), KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY}, {WORD(VK_LWIN), KEYEVENTF_EXTENDEDKEY}, {Start, 0}, {Start, KEYEVENTF_KEYUP}, {WORD(VK_LWIN), KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY}})) { held = VK_ESCAPE; return 1; }
    }
    else if (!up && down) {
      used = true;
      auto mod = [](int v) { return GetAsyncKeyState(v) < 0; };
      WORD to = k.vkCode == 'S' || k.vkCode == 'Q' ? Find : k.vkCode == 'N' ? Bell : k.vkCode == 'A' ? Panel : 0;
      if (to && !mod(VK_SHIFT) && !mod(VK_CONTROL) && !mod(VK_MENU)) {
        if (held == k.vkCode) return 1; // Key repeat.
        if (send({{to, 0}, {to, KEYEVENTF_KEYUP}})) { held = k.vkCode; return 1; }
      }
    }
    return CallNextHookEx(hook, code, wp, lp);
  }
 public:
  // Key codes no keyboard has, registered together with the Windows key.
  static constexpr WORD Start = 0x97, Find = 0x98, Bell = 0x99, Panel = 0x9A;
  // hub: gets the shortcuts. Without one this only presses them, for Luma in another process.
  explicit WinKey(HWND hub, bool (*when)() = nullptr) {
    wanted = when;
    if (hub) for (int k : {Start, Find, Bell, Panel}) if (!RegisterHotKey(hub, k, MOD_WIN | MOD_NOREPEAT, k)) return;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread = std::thread([this, ready] {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); // Every key press waits for this.
      id = GetCurrentThreadId();
      MSG m;
      PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);
      hook = SetWindowsHookExW(WH_KEYBOARD_LL, proc, GetModuleHandleW(nullptr), 0);
      SetEvent(ready);
      // Windows silently drops a hook that once answered too late, for example under full load. So it is renewed.
      SetTimer(nullptr, 0, 10000, nullptr);
      while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_TIMER && !down) if (auto next = SetWindowsHookExW(WH_KEYBOARD_LL, proc, GetModuleHandleW(nullptr), 0)) UnhookWindowsHookEx(std::exchange(hook, next));
        DispatchMessageW(&m);
      }
      if (hook) UnhookWindowsHookEx(hook);
    });
    WaitForSingleObject(ready, 3000);
    CloseHandle(ready);
  }
  bool on() const { return hook != nullptr; }
  // Closes Windows' Start and presses Luma's shortcut, which also gives Luma the right to come to the front.
  static void open_start() { send({{WORD(VK_ESCAPE), 0}, {WORD(VK_ESCAPE), KEYEVENTF_KEYUP}, {WORD(VK_LWIN), KEYEVENTF_EXTENDEDKEY}, {Start, 0}, {Start, KEYEVENTF_KEYUP}, {WORD(VK_LWIN), KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY}}); }
  ~WinKey() { if (thread.joinable()) { PostThreadMessageW(id, WM_QUIT, 0, 0); thread.join(); } }
};
}
