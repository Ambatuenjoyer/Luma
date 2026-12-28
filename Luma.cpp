#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <string>
#include <vector>
#include <algorithm>
using namespace Gdiplus;
using std::wstring;
constexpr UINT shellEvent=WM_APP+10;
UINT restartMsg;
HWND panel;
bool registered=false, fullscreen=false, placing=false;
int hover=-1;
float scale=1;
struct Item { RECT rect; int action; const wchar_t* tip; };
std::vector<Item> items;
enum { Start=1, Search, Tasks, Folder, Clock, Quick, Settings, More, Quit };
int px(int n){return int(n*scale+.5f);}
APPBARDATA data(){
 APPBARDATA a{}; a.cbSize=sizeof a; a.hWnd=panel; a.uCallbackMessage=shellEvent; a.uEdge=ABE_TOP; return a;
}
void position(){
 if(placing || !registered)return;
 placing=true;
 auto a=data();
 scale=GetDpiForWindow(panel)/96.f;
 a.rc={0,0,GetSystemMetrics(SM_CXSCREEN),px(44)};
 SHAppBarMessage(ABM_QUERYPOS,&a);
 a.rc.bottom=a.rc.top+px(44);
 SHAppBarMessage(ABM_SETPOS,&a);
 auto r=a.rc;
 SetWindowPos(panel,fullscreen?HWND_BOTTOM:HWND_TOPMOST,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOACTIVATE);
 placing=false;
}
void pill(Graphics& g,RectF r,DWORD color){
 GraphicsPath p; float d=r.Height;
 p.AddArc(r.X,r.Y,d,d,90,180);
 p.AddArc(r.GetRight()-d,r.Y,d,d,270,180);
 p.CloseFigure(); SolidBrush b{Color(color)}; g.FillPath(&b,&p);
}
void draw(HDC dc,int w,int h){
 Graphics g(dc); g.Clear(Color(0xff11141c)); g.SetSmoothingMode(SmoothingModeAntiAlias);
 g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
 g.ScaleTransform(scale,scale);
 float W=w/scale,H=h/scale;
 constexpr DWORD white=0xffedf0fa, mute=0xffb5bdd1, mint=0xff88ead0, base=0xff222734;
 auto label=[&](wstring s,RectF r,float size,DWORD c,bool icon=false,bool left=false){
  Font font(icon?L"Segoe Fluent Icons":L"Segoe UI Semibold",size,FontStyleRegular,UnitPixel);
  StringFormat fmt; fmt.SetAlignment(left?StringAlignmentNear:StringAlignmentCenter); fmt.SetLineAlignment(StringAlignmentCenter);
  fmt.SetFormatFlags(StringFormatFlagsNoWrap); fmt.SetTrimming(StringTrimmingEllipsisCharacter);
  SolidBrush brush{Color(c)}; g.DrawString(s.c_str(),-1,&font,r,&fmt,&brush);
 };
 items.clear();
 auto button=[&](float x,float width,int action,const wchar_t* tip,DWORD bg=0u){
  RectF r(x,(H-32)/2,width,32);
  items.push_back({{LONG(x*scale),0,LONG((x+width)*scale),h},action,tip});
  if(hover==action) bg=action==Start?0xffaff7e5:0xff394254;
  if(bg)pill(g,r,bg);
  return r;
 };
 auto icon=[&](float x,int action,const wchar_t* tip,const wchar_t* glyph){
  label(glyph,button(x,36,action,tip),16,white,true);
 };
 bool wide=W>=800;
 auto home=button(10,wide?90.f:40.f,Start,L"Start",mint);
 label(L"\xE80F",{14,home.Y,32,32},16,0xff102c29,true);
 if(wide)label(L"Start",{43,home.Y,48,32},14,0xff102c29);
 float x=home.GetRight()+6;
 icon(x,Search,L"Search",L"\xE721");
 icon(x+38,Tasks,L"Task View",L"\xE7C4");
 if(wide)icon(x+76,Folder,L"File Explorer",L"\xE8B7");
 if(W>940){
  wchar_t title[512]{}; GetWindowText(GetForegroundWindow(),title,512);
  label(title,{x+130,0,W/2-x-260,H},13,mute,false,true);
 }
 wchar_t date[80]{},time[80]{};
 GetDateFormatEx(nullptr,0,nullptr,L"ddd, MMM d",date,80,nullptr);
 GetTimeFormatEx(nullptr,TIME_NOSECONDS,nullptr,nullptr,time,80);
 float cw=wide?220.f:100.f;
 label(wide?wstring(date)+L"    ·    "+time:wstring(time),button((W-cw)/2,cw,Clock,L"Calendar and notifications",base),14,white);
 icon(W-46,More,L"Panel menu",L"\xE712");
 icon(W-84,Settings,L"Windows Settings",L"\xE713");
 SYSTEM_POWER_STATUS power{};
 bool battery=wide && GetSystemPowerStatus(&power) && power.BatteryLifePercent<=100 && !(power.BatteryFlag&128);
 float q=W-(battery?216:164);
 auto quick=button(q,W-90-q,Quick,L"Quick Settings",base);
 label(L"\xE701",{q+6,quick.Y,30,32},15,mint,true);
 label(L"\xE767",{q+36,quick.Y,30,32},15,white,true);
 if(battery)label(std::to_wstring(power.BatteryLifePercent)+L"%",{q+66,quick.Y,54,32},13,white);
}
void act(int id){
 if(id==Quit){DestroyWindow(panel);return;}
 if(id==More){
  HMENU m=CreatePopupMenu();
  AppendMenu(m,MF_STRING,Settings,L"Windows Settings");
  AppendMenu(m,MF_STRING,Quit,L"Exit Luma");
  POINT p; GetCursorPos(&p); SetForegroundWindow(panel);
  int choice=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTALIGN,p.x,p.y,0,panel,nullptr);
  DestroyMenu(m); if(choice)act(choice); return;
 }
 if(id==Settings){ShellExecute(nullptr,L"open",L"ms-settings:",nullptr,nullptr,SW_SHOW);return;}
 WORD key=id==Search?'S':id==Tasks?VK_TAB:id==Folder?'E':id==Clock?'N':id==Quick?'A':0;
 INPUT keys[4]{}; UINT n=0;
 auto add=[&](WORD vk,DWORD flags){auto& k=keys[n++];k.type=INPUT_KEYBOARD;k.ki.wVk=vk;k.ki.dwFlags=flags;};
 add(VK_LWIN,KEYEVENTF_EXTENDEDKEY);
 if(key){add(key,0);add(key,KEYEVENTF_KEYUP);}
 add(VK_LWIN,KEYEVENTF_EXTENDEDKEY|KEYEVENTF_KEYUP);
 SendInput(n,keys,sizeof(INPUT));
}
LRESULT CALLBACK proc(HWND wnd,UINT msg,WPARAM wp,LPARAM lp){
 if(msg==restartMsg && restartMsg){auto a=data();registered=SHAppBarMessage(ABM_NEW,&a)!=0;position();return 0;}
 switch(msg){
 case shellEvent:
  if(wp==ABN_POSCHANGED)position();
  if(wp==ABN_FULLSCREENAPP){fullscreen=lp!=0;SetWindowPos(wnd,fullscreen?HWND_BOTTOM:HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);}
  return 0;
 case WM_DISPLAYCHANGE: case WM_DPICHANGED: position();return 0;
 case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
 case WM_MOUSEMOVE:case WM_LBUTTONUP:case WM_MOUSELEAVE:{
  int id=-1;POINT pt{short(LOWORD(lp)),short(HIWORD(lp))};
  if(msg!=WM_MOUSELEAVE)for(auto& i:items)if(PtInRect(&i.rect,pt))id=i.action;
  if(msg==WM_LBUTTONUP){if(id>0)act(id);return 0;}
  if(msg==WM_MOUSEMOVE){TRACKMOUSEEVENT t{sizeof t,TME_LEAVE,wnd,0};TrackMouseEvent(&t);}
  if(hover!=id){hover=id;InvalidateRect(wnd,nullptr,FALSE);}
  SetCursor(LoadCursor(nullptr,id>0?IDC_HAND:IDC_ARROW));return 0;
 }
 case WM_RBUTTONUP:act(More);return 0;
 case WM_TIMER:{
  if(wp==2){KillTimer(wnd,2);DestroyWindow(wnd);return 0;}
  static wstring last;
  wchar_t title[512]{}; GetWindowText(GetForegroundWindow(),title,512);
  SYSTEMTIME t;GetLocalTime(&t);
  SYSTEM_POWER_STATUS power{};GetSystemPowerStatus(&power);
  wstring state=std::to_wstring(t.wHour*60+t.wMinute)+L"/"+std::to_wstring(power.BatteryLifePercent)+L"/"+title;
  if(state!=last){last=state;InvalidateRect(wnd,nullptr,FALSE);}
  return 0;
 }
 case WM_PAINT:{
  PAINTSTRUCT ps;HDC dc=BeginPaint(wnd,&ps);RECT r;GetClientRect(wnd,&r);
  HDC mem=CreateCompatibleDC(dc);HBITMAP bmp=CreateCompatibleBitmap(dc,r.right,r.bottom);
  auto old=SelectObject(mem,bmp);draw(mem,r.right,r.bottom);BitBlt(dc,0,0,r.right,r.bottom,mem,0,0,SRCCOPY);
  SelectObject(mem,old);DeleteObject(bmp);DeleteDC(mem);EndPaint(wnd,&ps);return 0;
 }
 case WM_DESTROY:{auto a=data();if(registered)SHAppBarMessage(ABM_REMOVE,&a);PostQuitMessage(0);return 0;}
 }
 return DefWindowProc(wnd,msg,wp,lp);
}
int WINAPI wWinMain(HINSTANCE inst,HINSTANCE,LPWSTR args,int){
 SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
 GdiplusStartupInput input;ULONG_PTR token;
 if(GdiplusStartup(&token,&input,nullptr)!=Ok)return 1;
 if(!wcscmp(args,L"--preview")){
  Bitmap b(1280,44); Graphics g(&b);auto dc=g.GetHDC();draw(dc,1280,44);g.ReleaseHDC(dc);
  CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
  return b.Save(L"preview.png",&png)==Ok?0:1;
 }
 const wchar_t* name=L"LumaDesktopPanel";
 if(FindWindow(name,nullptr))return 0;
 restartMsg=RegisterWindowMessage(L"TaskbarCreated");
 WNDCLASS wc{};wc.lpfnWndProc=proc;wc.hInstance=inst;wc.lpszClassName=name;
 RegisterClass(&wc);
 panel=CreateWindowEx(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,name,L"Luma",WS_POPUP,0,0,1,1,nullptr,nullptr,inst,nullptr);
 if(!panel)return 2;
 auto a=data();registered=SHAppBarMessage(ABM_NEW,&a)!=0;
 if(!registered)return 3;
 position();ShowWindow(panel,SW_SHOWNOACTIVATE);SetTimer(panel,1,1000,nullptr);
 if(!wcscmp(args,L"--test"))SetTimer(panel,2,3000,nullptr);
 MSG m;while(GetMessage(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessage(&m);}
 GdiplusShutdown(token);return 0;
}

