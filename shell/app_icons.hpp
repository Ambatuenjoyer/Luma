// Which simple icon stands for which app. Code points of Tabler Icons 3.62.0 (MIT, assets/TABLER-LICENSE.txt).
// The leading \1 tells Canvas to use that font instead of Segoe Fluent Icons. The first match wins.
#pragma once
namespace luma {
constexpr struct { wchar_t const *part, *glyph; } AppIcons[] = {
  {L"securityhealth", L"\1\xEB24"}, // shield
  {L"onedrive", L"\1\xF5D7"}, // brand-onedrive
  {L"steelseries", L"\1\xEB90"}, // headset
  {L"afterburner", L"\1\xEAB1"}, // gauge
  {L"rtss", L"\1\xEA89"}, // device-desktop
  {L"govee", L"\1\xEFAB"}, // lamp
  {L"galaxyclient", L"\1\xFCB6"}, // galaxy
  {L"nextcloud", L"\1\xF4D8"}, // brand-nextcloud
  {L"tailscale", L"\1\xEABA"}, // grid-dots
  {L"rtkaud", L"\1\xEB51"}, // volume
  {L"nahimic", L"\1\xEB51"}, // volume
  {L"rungameid", L"\1\xF1D2"}, // device-gamepad-2
  {L"steamapps", L"\1\xF1D2"}, // device-gamepad-2
  {L"epic games", L"\1\xF1D2"}, // device-gamepad-2
  {L"microsoft.windows.explorer", L"\1\xEAAD"}, // folder
  {L"\\explorer.exe", L"\1\xEAAD"}, // folder
  {L"steam", L"\1\xED6F"}, // brand-steam
  {L"discord", L"\1\xECE3"}, // brand-discord
  {L"spotify", L"\1\xED03"}, // brand-spotify
  {L"chatgpt", L"\1\xF78E"}, // brand-openai
  {L"openai", L"\1\xF78E"}, // brand-openai
  {L"claude", L"\1\U00010569"}, // brand-claude
  {L"librewolf", L"\1\xECFD"}, // brand-firefox
  {L"firefox", L"\1\xECFD"}, // brand-firefox
  {L"chrome", L"\1\xEC18"}, // brand-chrome
  {L"msedge", L"\1\xECFC"}, // brand-edge
  {L"\\opera", L"\1\xEC21"}, // brand-opera
  {L"vivaldi", L"\1\xF210"}, // brand-vivaldi
  {L"pycharm", L"\1\xED01"}, // brand-python
  {L"devenv", L"\1\xEF76"}, // brand-visual-studio
  {L"\\code.exe", L"\1\xF3A0"}, // brand-vscode
  {L"github", L"\1\xEC1C"}, // brand-github
  {L"docker", L"\1\xEDCA"}, // brand-docker
  {L"windowsterminal", L"\1\xEBEF"}, // terminal-2
  {L"powershell", L"\1\xEBEF"}, // terminal-2
  {L"\\cmd.exe", L"\1\xEBEF"}, // terminal-2
  {L"whatsapp", L"\1\xEC74"}, // brand-whatsapp
  {L"telegram", L"\1\xEC26"}, // brand-telegram
  {L"slack", L"\1\xEC72"}, // brand-slack
  {L"teams", L"\1\xFADF"}, // brand-teams
  {L"\\zoom", L"\1\xF215"}, // brand-zoom
  {L"notion", L"\1\xEF7B"}, // brand-notion
  {L"figma", L"\1\xEC93"}, // brand-figma
  {L"blender", L"\1\xF326"}, // brand-blender
  {L"unity", L"\1\xF49D"}, // brand-unity
  {L"photoshop", L"\1\xFF27"}, // brand-adobe-photoshop
  {L"illustrator", L"\1\xFF29"}, // brand-adobe-illustrator
  {L"premiere", L"\1\xFF26"}, // brand-adobe-premiere
  {L"afterfx", L"\1\xFF2A"}, // brand-adobe-after-effects
  {L"winword", L"\1\xFB0A"}, // file-type-doc
  {L"excel", L"\1\xFB1B"}, // file-type-xls
  {L"powerpnt", L"\1\xFB13"}, // file-type-ppt
  {L"light control", L"\1\xEA51"}, // bulb
  {L"signalrgb", L"\1\xEB61"}, // color-swatch
  {L"omni-led", L"\1\xEBD6"}, // keyboard
  {L"immersivecontrolpanel", L"\1\xEB20"}, // settings
  {L"systemsettings", L"\1\xEB20"}, // settings
  {L"windowsnotepad", L"\1\xEB6E"}, // notes
  {L"\\notepad.exe", L"\1\xEB6E"}, // notes
  {L"calculator", L"\1\xEB80"}, // calculator
  {L"windows.photos", L"\1\xEB0A"}, // photo
  {L"windowsstore", L"\1\xF5F8"}, // shopping-bag
  {L"gamingapp", L"\1\xF298"}, // brand-xbox
  {L"taskmgr", L"\1\xED23"}, // activity
  {L"microsoft.paint", L"\1\xEB01"}, // palette
  {L"outlook", L"\1\xEAE5"}, // mail
  {L"windowscamera", L"\1\xEA54"}, // camera
  {L"windowsalarms", L"\1\xEA70"}, // clock
  {L"\\obs64", L"\1\xED22"}, // video
  {L"\\vlc", L"\1\xEAFA"}, // movie
};
// For apps without an icon of their own: their first letter in the same line style.
constexpr wchar_t const* LetterIcons[] = {L"\1\xF5AE", L"\1\xF5AF", L"\1\xF5B0", L"\1\xF5B1", L"\1\xF5B2", L"\1\xF5B3", L"\1\xF5B4", L"\1\xF5B5", L"\1\xF5B6", L"\1\xF5B7", L"\1\xF5B8", L"\1\xF5B9", L"\1\xF5BA", L"\1\xF5BB", L"\1\xF5BC", L"\1\xF5BD", L"\1\xF5BE", L"\1\xF5BF", L"\1\xF5C0", L"\1\xF5C1", L"\1\xF5C2", L"\1\xF5C3", L"\1\xF5C4", L"\1\xF5C5", L"\1\xF5C6", L"\1\xF5C7"};
constexpr wchar_t const* AnyApp = L"\1\xEFE6";
}
