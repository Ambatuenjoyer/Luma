$ErrorActionPreference='Stop'
$vm=Get-VM -Name 'LUMA-XAML-LAB'
if ($vm.State -ne 'Running' -or @(Get-VMNetworkAdapter -VM $vm).Count -ne 0){throw 'Expected the isolated guest to be running.'}
$cred=Import-Clixml -LiteralPath (Join-Path $PSScriptRoot '..\local\lab-credential.xml')
Invoke-Command -VMId $vm.Id -Credential $cred -ScriptBlock {
 $ErrorActionPreference='Stop'
 $os=Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
 $setup=Get-ItemProperty 'HKLM:\SYSTEM\Setup'
 $shell=Get-Process explorer -ErrorAction SilentlyContinue
 $version=(Get-Item "$env:SystemRoot\explorer.exe").VersionInfo.FileVersion
 $names=@('Panther\unattend.xml','Panther\Unattend\Unattend.xml','System32\Sysprep\unattend.xml')
 $stored=foreach($name in $names){
  $file=Join-Path $env:SystemRoot $name
  if(Test-Path -LiteralPath $file){
   [xml]$answer=Get-Content -LiteralPath $file -Raw
   if($answer.SelectNodes("//*[local-name()='Password']/*[local-name()='Value']").Count){$name}
  }
 }
 [pscustomobject]@{
  Name=$env:COMPUTERNAME
  Build="$($os.CurrentBuild).$($os.UBR)"
  Shell=$version
  SetupActive=[bool]($setup.OOBEInProgress -or $setup.SystemSetupInProgress)
  DesktopRunning=[bool]$shell
  CachedPasswordFields=@($stored).Count
  Compatible=($env:COMPUTERNAME -eq 'LUMA-XAML-LAB' -and $os.CurrentBuild -eq '26300' -and $os.UBR -eq 9278 -and $version -like '10.0.26100.9278 *')
 }
}
