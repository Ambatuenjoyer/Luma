// Runtime theme values. Same names as the generated local/theme.hpp, so
// native/visual.hpp compiles unchanged against either one.
#pragma once
#include <string>
#include <string_view>
namespace luma_config {
inline unsigned surface=0,accent=0,inactive=0,alpha=255,radius=0,border=0;
// Strict "v1;surface=RRGGBB;accent=...;inactive=...;alpha=N;radius=N;border=N".
// Every key is required exactly once. Values are only published when all parse.
inline bool parse(std::wstring_view s){
 struct Key{std::wstring_view name;unsigned base,max;unsigned* out;unsigned value=0;bool seen=false;};
 Key keys[]={{L"surface",16,0xffffff,&surface},{L"accent",16,0xffffff,&accent},{L"inactive",16,0xffffff,&inactive},
  {L"alpha",10,255,&alpha},{L"radius",10,40,&radius},{L"border",10,8,&border}};
 if(s.substr(0,3)!=L"v1;")return false;
 s.remove_prefix(3);
 while(!s.empty()){
  auto end=s.find(L';');
  auto part=s.substr(0,end);
  s.remove_prefix(end==s.npos?s.size():end+1);
  auto eq=part.find(L'=');
  if(eq==part.npos)return false;
  Key* key=nullptr;
  for(auto& k:keys)if(k.name==part.substr(0,eq))key=&k;
  auto text=part.substr(eq+1);
  if(!key||key->seen||text.empty()||text.size()>6)return false;
  for(wchar_t c:text){
   unsigned d=c>=L'0'&&c<=L'9'?c-L'0':c>=L'A'&&c<=L'F'?c-L'A'+10:99;
   if(d>=key->base)return false;
   key->value=key->value*key->base+d;
  }
  if(key->value>key->max)return false;
  key->seen=true;
 }
 for(auto& k:keys)if(!k.seen)return false;
 for(auto& k:keys)*k.out=k.value;
 return true;
}
}
