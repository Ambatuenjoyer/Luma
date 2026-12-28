// Luma native taskbar extension. GPL-3.0-only.
// Invoked exclusively on the XAML owner's thread. No timers or input hooks.
#include <map>
#include <vector>
#include <string>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.ViewManagement.h>
namespace luma_shell {
namespace x=winrt::Windows::UI::Xaml;
namespace media=x::Media;
namespace cfg=luma_config;
using Object=winrt::Windows::Foundation::IInspectable;
using Rect=x::Shapes::Rectangle;
using Property=x::DependencyProperty;
using Color=winrt::Windows::UI::Color;
enum class Role{Ignore,Surface,Indicator};
inline Role classify(std::wstring_view name,std::wstring_view parent,std::wstring_view grand){
 if(name==L"BackgroundFill" && parent==L"Windows.UI.Xaml.Controls.Grid" &&
    grand==L"Taskbar.TaskbarBackground")return Role::Surface;
 if(name==L"RunningIndicator" && parent==L"Taskbar.TaskListLabeledButtonPanel")return Role::Indicator;
 return Role::Ignore;
}
inline Color tint(unsigned rgb,unsigned a=255){
 return {static_cast<unsigned char>(a),static_cast<unsigned char>(rgb>>16),
 static_cast<unsigned char>(rgb>>8),static_cast<unsigned char>(rgb)};
}
struct Change{
 Property key;
 Object before,ours;
 bool cleared;
};
struct Edit{
 winrt::weak_ref<Rect> target;
 std::vector<Change> changes;
 explicit Edit(Rect const& r):target(winrt::make_weak(r)){changes.reserve(4);}
 void put(Rect const& r,Property const& key,Object const& value){
 auto original=r.ReadLocalValue(key);
 bool unset=original==Property::UnsetValue();
 // Never replace a binding, expression, or non-brush local fill.
 if(!unset && original && key==x::Shapes::Shape::FillProperty() && !original.try_as<media::Brush>())return;
 if(!unset && original && key!=x::Shapes::Shape::FillProperty() && !original.try_as<winrt::Windows::Foundation::IPropertyValue>())return;
 changes.push_back({key,original,value,unset});
 r.SetValue(key,value);
 }
 void restore() noexcept{
 try{
 auto r=target.get();if(!r)return;
 for(auto i=changes.rbegin();i!=changes.rend();++i){
 try{
 auto now=r.ReadLocalValue(i->key);
 if(now!=i->ours){
 if(i->key==x::Shapes::Shape::FillProperty() || !now || now==Property::UnsetValue())continue;
 if(winrt::unbox_value<double>(now)!=winrt::unbox_value<double>(i->ours))continue;
 }
 if(i->cleared)r.ClearValue(i->key);else r.SetValue(i->key,i->before);
 }catch(...){++errors;}
 }
 }catch(...){++errors;}
 }
 static inline thread_local unsigned errors=0;
};
inline thread_local std::map<unsigned long long,Edit> edits;
inline thread_local bool busy=false;
struct ScopedBusy{ScopedBusy(){busy=true;}~ScopedBusy(){busy=false;}};
inline void remove(unsigned long long id) noexcept {
 auto item=edits.extract(id);if(item)item.mapped().restore();
}
inline void reset() noexcept {
 ScopedBusy guard;
 while(!edits.empty())remove(edits.begin()->first);
}
inline bool style(unsigned long long id,Rect const& r,Role role,bool transparent) noexcept{
 if(busy||role==Role::Ignore||edits.count(id))return false;
 ScopedBusy guard;
 try{
 auto& e=edits.try_emplace(id,r).first->second;
 if(role==Role::Surface){
 media::SolidColorBrush b(tint(cfg::surface,transparent?cfg::alpha:255));
 e.put(r,x::Shapes::Shape::FillProperty(),b);
 }else{
 // Retain native width, opacity, state transitions and click geometry.
 // The short inactive mark and wider active mark share the two-tone signature.
 media::LinearGradientBrush brush;
 brush.StartPoint({0,0});brush.EndPoint({1,0});
 for(auto p:{std::pair{0.0,cfg::inactive},std::pair{0.4,cfg::accent},std::pair{1.0,cfg::accent}}){
 media::GradientStop stop;stop.Offset(p.first);stop.Color(tint(p.second));brush.GradientStops().Append(stop);
 }
 e.put(r,x::Shapes::Shape::FillProperty(),brush);
 if(!e.changes.empty()){
 auto radius=winrt::box_value(double(cfg::radius>4?4:cfg::radius));
 e.put(r,Rect::RadiusXProperty(),radius);e.put(r,Rect::RadiusYProperty(),radius);
 }
 }
 if(e.changes.empty()){edits.erase(id);return false;}
 return true;
 }catch(...){++Edit::errors;remove(id);return false;}
}
inline void added(unsigned long long id,x::FrameworkElement const& element)noexcept{
 try{
 if(busy||!element)return;
 auto r=element.try_as<Rect>();if(!r)return;
 auto name=r.Name();if(name!=L"RunningIndicator"&&name!=L"BackgroundFill")return;
 auto parent=media::VisualTreeHelper::GetParent(r);if(!parent)return;
 auto grand=media::VisualTreeHelper::GetParent(parent);
 auto role=classify(name,winrt::get_class_name(parent),grand?winrt::get_class_name(grand):winrt::hstring{});
 if(role==Role::Ignore||winrt::Windows::UI::ViewManagement::AccessibilitySettings().HighContrast())return;
 // Respect Windows transparency preference. Unsupported reads fall back to opaque.
 DWORD on=0,bytes=sizeof(on);
 auto ok=RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"EnableTransparency",RRF_RT_REG_DWORD,nullptr,&on,&bytes);
 style(id,r,role,ok==ERROR_SUCCESS && on==1);
 }catch(...){++Edit::errors;}
}
}
