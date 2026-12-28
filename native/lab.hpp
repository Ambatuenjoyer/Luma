// GPL-3.0-only. Explicit lab allowlist, never a deployment mechanism.
namespace luma_shell {
inline bool allowed(std::wstring_view name,std::wstring_view build,DWORD revision,bool conflict,bool safe){
 return name==L"LUMA-XAML-LAB" && build==L"26300" && (revision==9278||revision==10253) && !conflict && !safe;
}
inline bool lab_only() noexcept {
 wchar_t pc[MAX_COMPUTERNAME_LENGTH+1]{},build[32]{};
 DWORD chars=ARRAYSIZE(pc),sz=sizeof(build),revision=0;
 constexpr auto nt=L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
 if(!GetComputerNameW(pc,&chars)||RegGetValueW(HKEY_LOCAL_MACHINE,nt,L"CurrentBuild",RRF_RT_REG_SZ,nullptr,build,&sz)!=ERROR_SUCCESS)return false;
 sz=sizeof(revision);
 if(RegGetValueW(HKEY_LOCAL_MACHINE,nt,L"UBR",RRF_RT_REG_DWORD,nullptr,&revision,&sz)!=ERROR_SUCCESS)return false;
 bool conflict=GetModuleHandleW(L"StartAllBackX64.dll")||GetModuleHandleW(L"StartAllBackLoaderX64.dll")||GetModuleHandleW(L"ep_taskbar.5.dll");
 DWORD flags=0;
 HIGHCONTRASTW hc{sizeof(HIGHCONTRASTW),0,nullptr};
 if(!SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0))return false;
 flags=hc.dwFlags;
 return allowed(pc,build,revision,conflict,GetSystemMetrics(SM_CLEANBOOT)!=0||(flags&HCF_HIGHCONTRASTON)!=0);
}
}
