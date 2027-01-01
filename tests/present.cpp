// Stands for a game in tests/core.ps1: a window in front that shows about sixty pictures a second.
#include <windows.h>
#include <d3d11.h>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "user32.lib")
#include <cstdlib>
int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR args, int) {
  WNDCLASSW c{};
  c.lpfnWndProc = [](HWND w, UINT m, WPARAM a, LPARAM b) -> LRESULT {
    if (m == WM_DESTROY) PostQuitMessage(0);
    if (m == WM_SYSCOMMAND && (a & 0xFFF0) == SC_KEYMENU) return 0; // Alt would open a menu, and an open menu keeps the front.
    return DefWindowProcW(w, m, a, b);
  };
  c.hInstance = inst; c.lpszClassName = L"LumaTestGame";
  RegisterClassW(&c);
  HWND w = CreateWindowExW(0, c.lpszClassName, L"Test game", WS_POPUP | WS_VISIBLE, *args ? atoi(args) : 40, 200, 480, 300, nullptr, nullptr, inst, nullptr);
  auto front = [w] { // Windows gives the front only to a program that had input, or that shares it with the one in front.
    DWORD other = GetWindowThreadProcessId(GetForegroundWindow(), nullptr), self = GetCurrentThreadId();
    bool shared = other && other != self && AttachThreadInput(self, other, TRUE);
    keybd_event(VK_MENU, 0, 0, 0); keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
    BringWindowToTop(w);
    SetForegroundWindow(w);
    if (shared) AttachThreadInput(self, other, FALSE);
  };
  front();
  int tries = 0;
  ULONGLONG next = GetTickCount64() + 500;
  DXGI_SWAP_CHAIN_DESC d{};
  d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BufferCount = 2;
  d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.OutputWindow = w; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  IDXGISwapChain* chain = nullptr; ID3D11Device* device = nullptr; ID3D11DeviceContext* context = nullptr;
  if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &chain, &device, nullptr, &context)) &&
      FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &chain, &device, nullptr, &context))) return 1;
  for (MSG m;;) {
    if (tries < 5 && GetTickCount64() > next) { next += 500; ++tries; if (GetForegroundWindow() != w) front(); }
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) return 0; DispatchMessageW(&m); }
    ID3D11Texture2D* back = nullptr; ID3D11RenderTargetView* view = nullptr;
    if (SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) && SUCCEEDED(device->CreateRenderTargetView(back, nullptr, &view))) {
      float color[]{.1f, .3f, (GetTickCount64() / 8 % 256) / 255.f, 1};
      context->ClearRenderTargetView(view, color);
      view->Release();
    }
    if (back) back->Release();
    if (FAILED(chain->Present(0, 0))) return 2;
    Sleep(16);
  }
}
