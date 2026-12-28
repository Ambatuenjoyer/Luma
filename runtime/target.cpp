// Stand-in for Explorer's taskbar in tests: a XAML island whose elements carry
// the same names and parent class names. It is not Explorer and proves nothing
// about Explorer's layout, clipping or performance.
#include <windows.h>
#undef GetCurrentTime
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
using namespace winrt::Windows::UI::Xaml;
using Rect=Shapes::Rectangle;
struct Named:Controls::GridT<Named>{
 winrt::hstring type;
 explicit Named(winrt::hstring t):type(std::move(t)){}
 winrt::hstring GetRuntimeClassName()const{return type;}
};
Rect rectangle(const wchar_t* name){
 Rect r;r.Name(name);r.Width(40);r.Height(8);
 r.Fill(Media::SolidColorBrush({255,0x10,0x20,0x30}));
 return r;
}
std::string fill(Rect const& r){
 if(!r)return "none";
 if(auto s=r.Fill().try_as<Media::SolidColorBrush>()){
  auto c=s.Color();char b[16];sprintf_s(b,"%02X%02X%02X%02X",c.A,c.R,c.G,c.B);return b;
 }
 return r.Fill().try_as<Media::LinearGradientBrush>()?"gradient":"other";
}
int main(){
 try{
  winrt::init_apartment(winrt::apartment_type::single_threaded);
  auto manager=Hosting::WindowsXamlManager::InitializeForCurrentThread();
  Hosting::DesktopWindowXamlSource source;
  // Off-screen and never activated, so tests do not disturb the desktop.
  HWND wnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Luma XAML target",WS_POPUP,-30000,-30000,400,80,nullptr,nullptr,nullptr,nullptr);
  HWND island=nullptr;
  auto native=source.as<IDesktopWindowXamlSourceNative>();
  winrt::check_hresult(native->AttachToWindow(wnd));
  winrt::check_hresult(native->get_WindowHandle(&island));
  SetWindowPos(island,nullptr,0,0,400,80,SWP_SHOWWINDOW|SWP_NOACTIVATE);
  Controls::StackPanel root;
  Controls::Grid background=winrt::make<Named>(L"Taskbar.TaskbarBackground"),inner,decoyParent;
  Controls::Grid panel=winrt::make<Named>(L"Taskbar.TaskListLabeledButtonPanel");
  auto surface=rectangle(L"BackgroundFill"),indicator=rectangle(L"RunningIndicator"),decoy=rectangle(L"BackgroundFill");
  Rect late{nullptr};
  inner.Children().Append(surface);background.Children().Append(inner);
  panel.Children().Append(indicator);decoyParent.Children().Append(decoy);
  root.Children().Append(background);root.Children().Append(panel);root.Children().Append(decoyParent);
  source.Content(root);
  ShowWindow(wnd,SW_SHOWNOACTIVATE);
  DWORD ui=GetCurrentThreadId();
  std::thread([ui]{
   for(std::string line;std::getline(std::cin,line);)
    PostThreadMessageW(ui,WM_APP,line=="add"?1:line=="drop"?2:0,0);
   PostThreadMessageW(ui,WM_QUIT,0,0); // Never outlive the test runner.
  }).detach();
  puts("ready");fflush(stdout);
  MSG m;
  while(GetMessageW(&m,nullptr,0,0)>0){
   if(!m.hwnd&&m.message==WM_APP){
    if(m.wParam==1){late=rectangle(L"RunningIndicator");panel.Children().Append(late);}
    if(m.wParam==2&&late){panel.Children().RemoveAtEnd();late=nullptr;}
    if(m.wParam==0){
     printf("surface=%s indicator=%s decoy=%s late=%s radius=%g\n",fill(surface).c_str(),fill(indicator).c_str(),fill(decoy).c_str(),fill(late).c_str(),indicator.RadiusX());
     fflush(stdout);
    }
    continue;
   }
   TranslateMessage(&m);DispatchMessageW(&m);
  }
  source.Close();
  return 0;
 }catch(winrt::hresult_error const& e){printf("XAML failure %08x %ls\n",unsigned(e.code().value),e.message().c_str());return 10;}
}
