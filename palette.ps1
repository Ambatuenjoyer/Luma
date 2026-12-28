$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$path=(Get-ItemProperty 'HKCU:\Control Panel\Desktop').WallPaper
$img=[Drawing.Image]::FromFile($path)
try{
 $small=[Drawing.Bitmap]::new($img,64,36)
 try {
  $rgb=foreach($y in 0..35){foreach($x in 0..63){
    $c=$small.GetPixel($x,$y); $c.R;$c.G;$c.B
  }}
  [IO.File]::WriteAllBytes((Join-Path $PSScriptRoot 'local/wallpaper.rgb'),[byte[]]$rgb)
 }finally{$small.Dispose()}
}finally{$img.Dispose()}
