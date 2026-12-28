// Glass with corners of our own. Windows rounds a window only by its fixed 8 pixels, so here the blurred picture of what
// lies behind is a layer of its own under the drawing, cut to the shape. Documented: Windows.UI.Composition's host
// backdrop, Windows 11. Where it is missing, make() returns nothing and material() in main.cpp takes over.
#pragma once
#include <dwmapi.h>
#include <DispatcherQueue.h>
#include <windows.ui.composition.interop.h>
#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <memory>
#pragma comment(lib, "CoreMessaging.lib")

namespace luma {
class Glass {
  struct Engine {
    winrt::Windows::System::DispatcherQueueController queue{nullptr};
    winrt::Windows::UI::Composition::Compositor compositor{nullptr};
    Engine() {
      DispatcherQueueOptions o{sizeof o, DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE};
      winrt::check_hresult(CreateDispatcherQueueController(o, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(queue))));
      compositor = winrt::Windows::UI::Composition::Compositor();
    }
  };
  static Engine* engine() {
    static Engine* e = [] { try { return new Engine; } catch (winrt::hresult_error const&) { return (Engine*)nullptr; } }(); // Lives as long as the process.
    return e;
  }
  winrt::Windows::UI::Composition::Desktop::DesktopWindowTarget target{nullptr};
  winrt::Windows::UI::Composition::SpriteVisual back{nullptr};
  winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry shape{nullptr};
 public:
  static constexpr float Radius = 24;
  static bool possible() { return engine() != nullptr; }
  static std::unique_ptr<Glass> make(HWND w) {
    if (!possible()) return nullptr;
    try {
      BOOL on = TRUE;
      winrt::check_hresult(DwmSetWindowAttribute(w, 17 /*USE_HOSTBACKDROPBRUSH*/, &on, sizeof on));
      int square = 1;
      DwmSetWindowAttribute(w, 33 /*WINDOW_CORNER_PREFERENCE*/, &square, sizeof square);
      auto& c = engine()->compositor;
      auto g = std::make_unique<Glass>();
      winrt::check_hresult(c.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(w, FALSE,
        reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(winrt::put_abi(g->target))));
      g->shape = c.CreateRoundedRectangleGeometry();
      g->back = c.CreateSpriteVisual();
      g->back.Brush(c.CreateHostBackdropBrush());
      g->back.Clip(c.CreateGeometricClip(g->shape));
      g->target.Root(g->back);
      return g;
    } catch (winrt::hresult_error const&) { return nullptr; }
  }
  void size(UINT w, UINT h, UINT dpi) {
    float r = Radius * dpi / 96.f;
    back.Size({float(w), float(h)});
    shape.Size({float(w), float(h)});
    shape.CornerRadius({r, r});
  }
};
}
