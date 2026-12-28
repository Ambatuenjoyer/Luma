// Luma in-process module. Loaded by the documented XAML diagnostics API
// (InitializeXamlDiagnosticsEx, xamlom.h). No Windhawk, no function hooks,
// no symbol lookups, no timers. GPL-3.0-only, like native/visual.hpp.
#include <windows.h>
#undef GetCurrentTime
#include <unknwn.h>
#include <ocidl.h>
#include <xamlom.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Core.h>
#include "config.hpp"
#include "../native/visual.hpp"
#include "../native/lab.hpp"

// {6D0B6E0C-3C1B-4B0E-9A53-7C1F4E2A8D11} must match src/runtime.rs
constexpr GUID TapClsid{0x6d0b6e0c,0x3c1b,0x4b0e,{0x9a,0x53,0x7c,0x1f,0x4e,0x2a,0x8d,0x11}};
enum State:LONG{Loading=1,Attached,Refused,Detached,Failed};
// Layout shared with src/runtime.rs.
struct Status{LONG state,styled,errors,threads;};

Status* status=nullptr;
std::atomic<bool> stopping{false},active{false};
struct Ui{DWORD thread;winrt::Windows::UI::Core::CoreDispatcher dispatcher;};
std::mutex uiLock;
std::vector<Ui> uis;

std::wstring object_name(const wchar_t* kind){
 return std::wstring(L"Local\\Luma.")+kind+L"."+std::to_wstring(GetCurrentProcessId());
}
void report(State s){if(status)InterlockedExchange(&status->state,s);}

// Second gate. The loader checks first; this one holds even if it is bypassed.
bool permitted(){
 wchar_t path[MAX_PATH]{};
 DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
 if(!n||n==MAX_PATH)return false;
 std::wstring_view name(path);
 name.remove_prefix(name.rfind(L'\\')+1);
 if(!_wcsicmp(name.data(),L"luma-xaml-target.exe"))return true;
 return !_wcsicmp(name.data(),L"explorer.exe") && !GetModuleHandleW(L"windhawk.dll") && luma_shell::lab_only();
}

struct Watcher:winrt::implements<Watcher,IVisualTreeServiceCallback2,winrt::non_agile>{
 winrt::com_ptr<IXamlDiagnostics> diagnostics;
 explicit Watcher(winrt::com_ptr<IXamlDiagnostics> d):diagnostics(std::move(d)){}
 HRESULT __stdcall OnVisualTreeChange(ParentChildRelation,VisualElement element,VisualMutationType type)noexcept override{
  if(stopping)return S_OK;
  try{
   auto& edits=luma_shell::edits;
   auto before=edits.size();
   if(type==Remove)luma_shell::remove(element.Handle);
   else if(element.Type && !wcscmp(element.Type,L"Windows.UI.Xaml.Shapes.Rectangle")){
    winrt::Windows::Foundation::IInspectable object;
    winrt::check_hresult(diagnostics->GetIInspectableFromHandle(element.Handle,reinterpret_cast<::IInspectable**>(winrt::put_abi(object))));
    if(auto fe=object.try_as<luma_shell::x::FrameworkElement>()){
     luma_shell::added(element.Handle,fe);
     if(edits.size()>before)remember(fe.Dispatcher());
    }
   }
   if(status)InterlockedExchangeAdd(&status->styled,LONG(edits.size())-LONG(before));
  }catch(...){if(status)InterlockedIncrement(&status->errors);}
  return S_OK;
 }
 HRESULT __stdcall OnElementStateChanged(InstanceHandle,VisualElementState,LPCWSTR)noexcept override{return S_OK;}
 static void remember(winrt::Windows::UI::Core::CoreDispatcher const& d){
  std::lock_guard guard(uiLock);
  for(auto& u:uis)if(u.thread==GetCurrentThreadId())return;
  uis.push_back({GetCurrentThreadId(),d});
  if(status)InterlockedExchange(&status->threads,LONG(uis.size()));
 }
};

// Owns the session: subscribe, sleep until told to stop, restore on each UI thread.
void session(winrt::com_ptr<IXamlDiagnostics> diagnostics,HANDLE stop)noexcept{
 try{
  winrt::init_apartment();
  auto service=diagnostics.as<IVisualTreeService3>();
  auto watcher=winrt::make_self<Watcher>(diagnostics);
  winrt::check_hresult(service->AdviseVisualTreeChange(watcher.get()));
  report(Attached);
  WaitForSingleObject(stop,INFINITE);
  stopping=true;
  service->UnadviseVisualTreeChange(watcher.get());
  std::vector<Ui> pending;
  {std::lock_guard guard(uiLock);pending.swap(uis);}
  bool clean=true;
  for(auto& u:pending){
   try{
    auto op=u.dispatcher.RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Normal,[]{
     auto count=LONG(luma_shell::edits.size());
     luma_shell::reset();
     if(status){
      InterlockedExchangeAdd(&status->styled,-count);
      InterlockedExchangeAdd(&status->errors,LONG(luma_shell::Edit::errors));
     }
     luma_shell::Edit::errors=0;
    });
    if(op.wait_for(std::chrono::seconds(5))!=winrt::Windows::Foundation::AsyncStatus::Completed)clean=false;
   }catch(...){clean=false;}
  }
  active=false;
  report(clean?Detached:Failed);
 }catch(...){active=false;report(Failed);}
 CloseHandle(stop);
}

struct Tap:winrt::implements<Tap,IObjectWithSite,winrt::non_agile>{
 winrt::com_ptr<::IUnknown> site;
 HRESULT __stdcall SetSite(::IUnknown* p)noexcept override{
  try{
   site.copy_from(p);
   if(!p)return S_OK;
   if(!status){
    auto map=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Status),object_name(L"Status").c_str());
    if(map)status=static_cast<Status*>(MapViewOfFile(map,FILE_MAP_WRITE,0,0,sizeof(Status)));
    if(!status)return E_FAIL;
   }
   if(active.exchange(true))return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
   report(Loading);
   auto fail=[](State s,HRESULT hr){active=false;report(s);return hr;};
   if(!permitted())return fail(Refused,E_ACCESSDENIED);
   auto diagnostics=site.as<IXamlDiagnostics>();
   BSTR data=nullptr;
   if(FAILED(diagnostics->GetInitializationData(&data)))return fail(Failed,E_FAIL);
   bool ok=data && luma_config::parse({data,SysStringLen(data)});
   SysFreeString(data);
   if(!ok)return fail(Failed,E_INVALIDARG);
   auto stop=CreateEventW(nullptr,TRUE,FALSE,object_name(L"Stop").c_str());
   if(!stop)return fail(Failed,E_FAIL);
   ResetEvent(stop);
   InterlockedExchange(&status->styled,0);InterlockedExchange(&status->errors,0);InterlockedExchange(&status->threads,0);
   stopping=false;
   // Subscribing from this XAML thread would block it, so a worker does it.
   std::thread(session,diagnostics,stop).detach();
   return S_OK;
  }catch(...){active=false;report(Failed);return E_FAIL;}
 }
 HRESULT __stdcall GetSite(REFIID id,void** out)noexcept override{
  if(!site){*out=nullptr;return E_FAIL;}
  return site->QueryInterface(id,out);
 }
};
struct Factory:winrt::implements<Factory,IClassFactory>{
 HRESULT __stdcall CreateInstance(::IUnknown* outer,REFIID id,void** out)noexcept override{
  *out=nullptr;
  if(outer)return CLASS_E_NOAGGREGATION;
  try{return winrt::make<Tap>().as(id,out);}catch(...){return winrt::to_hresult();}
 }
 HRESULT __stdcall LockServer(BOOL)noexcept override{return S_OK;}
};
STDAPI DllGetClassObject(REFCLSID clsid,REFIID id,void** out){
 *out=nullptr;
 if(clsid!=TapClsid)return CLASS_E_CLASSNOTAVAILABLE;
 try{return winrt::make<Factory>().as(id,out);}catch(...){return winrt::to_hresult();}
}
// Stays mapped until the process exits: a queued callback must never land in freed code.
STDAPI DllCanUnloadNow(){return S_FALSE;}
