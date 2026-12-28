// luma-keys: keeps Windows' own Start closed while a program run as administrator is in front.
// Windows hides the keys typed there from ordinary programs, so this one runs as administrator itself, started by a
// scheduled task (install\keys.ps1). It does as little as possible: it reads no files or settings, takes no commands, opens
// no windows and starts nothing. It acts only while Luma is running and only on the Windows key, Luma's shortcuts with it
// and Ctrl+Esc; every other key passes through untouched and nothing is kept. In front of ordinary programs it stays out
// of the way of Luma itself.
#include "../shell/winkey.hpp"

static bool luma_runs() { static HWND hub; if (!IsWindow(hub)) hub = FindWindowW(L"LumaHub", nullptr); return hub != nullptr; }
static bool above() { // is what stands in front out of an ordinary program's reach?
  DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid); if (!pid) return false;
  HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), t = nullptr; if (!p) return false;
  DWORD level = 0, n = 0; alignas(TOKEN_MANDATORY_LABEL) BYTE b[128];
  if (OpenProcessToken(p, TOKEN_QUERY, &t)) {
    if (GetTokenInformation(t, TokenIntegrityLevel, b, sizeof b, &n)) { PSID s = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(b)->Label.Sid; level = *GetSidSubAuthority(s, *GetSidSubAuthorityCount(s) - 1u); }
    CloseHandle(t);
  }
  CloseHandle(p); return level > SECURITY_MANDATORY_MEDIUM_RID;
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
  CreateMutexW(nullptr, TRUE, L"Local\\LumaKeys"); if (GetLastError() == ERROR_ALREADY_EXISTS) return 3;
  luma::WinKey keys(nullptr, [] { return luma_runs() && above(); }); if (!keys.on()) return 4;
  MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
  return 0;
}
