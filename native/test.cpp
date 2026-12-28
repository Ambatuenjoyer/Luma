#include <windows.h>
#undef GetCurrentTime
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <cstdio>
#include "../local/theme.hpp"
#include "visual.hpp"
#include "lab.hpp"
using namespace luma_shell;
int main(){
 try{
 if(!allowed(L"LUMA-XAML-LAB",L"26300",10253,false,false) ||
 allowed(L"LUMA-XAML-LAB",L"26300",10252,false,false) ||
 allowed(L"LUMA-XAML-LAB",L"26300",10253,true,false) ||
 allowed(L"LUMA-XAML-LAB",L"26300",10253,false,true) ||
 allowed(L"MAIN",L"26300",10253,false,false))return 8;
 puts(lab_only()?"Guest gate open":"Guest gate closed");
 winrt::init_apartment(winrt::apartment_type::single_threaded);
 auto manager=x::Hosting::WindowsXamlManager::InitializeForCurrentThread();
 {
 if(classify(L"RunningIndicator",L"Taskbar.TaskListLabeledButtonPanel",L"")!=Role::Indicator ||
 classify(L"BackgroundFill",L"Windows.UI.Xaml.Controls.Grid",L"Taskbar.TaskbarBackground")!=Role::Surface ||
 classify(L"BackgroundFill",L"Windows.UI.Xaml.Controls.Grid",L"Other")!=Role::Ignore)return 1;
 Rect r;media::SolidColorBrush old(tint(0x102030));r.Fill(old);r.RadiusX(1);
 if(!style(1,r,Role::Indicator,true)||r.Fill()==old||style(1,r,Role::Indicator,true))return 2;
 remove(1);if(r.Fill()!=old||r.RadiusX()!=1||r.ReadLocalValue(Rect::RadiusYProperty())!=Property::UnsetValue())return 3;
 if(!style(2,r,Role::Surface,false)||r.Fill().as<media::SolidColorBrush>().Color().A!=255)return 4;
 media::SolidColorBrush replacement(tint(0x888888));r.Fill(replacement);reset();
 if(r.Fill()!=replacement)return 5;
 for(unsigned i=0;i<1000;i++){if(!style(3,r,Role::Surface,true))return 6;remove(3);}
 if(r.Fill()!=replacement||Edit::errors||!edits.empty())return 7;
 puts("PASS native XAML selection, deduplication, rollback, external update, 1000 cycles");
 }
 manager.Close();
 return 0;
 }catch(winrt::hresult_error const& e){wprintf(L"XAML failure %08x %s\n",(unsigned)e.code().value,e.message().c_str());return 10;}
}


