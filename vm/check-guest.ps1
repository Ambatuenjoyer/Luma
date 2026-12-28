param([switch]$Checkpoint)
$ErrorActionPreference='Stop'
Import-Module Hyper-V
$guest=Get-VM -Name 'LUMA-XAML-LAB'
$disk=@(Get-VMHardDiskDrive -VM $guest)
if($guest.Generation -ne 2 -or $guest.ProcessorCount -ne 4 -or $guest.MemoryStartup -ne 6GB -or
   $disk.Count -ne 1 -or $disk[0].Path -ne 'D:\Luma-XAML-Lab\Luma.vhdx' -or
   @(Get-VMNetworkAdapter -VM $guest).Count -ne 0 -or
   (Get-VMFirmware -VM $guest).SecureBoot -ne 'On' -or !(Get-VMSecurity -VM $guest).TpmEnabled){
 throw 'Unexpected guest configuration. Stopping.'
}
$guest | Select-Object Name,State,Generation,ProcessorCount,MemoryStartup
if($Checkpoint){
 if($guest.State -ne 'Off'){throw 'Shut down the clean guest before taking the checkpoint.'}
 if(@(Get-VMSnapshot -VM $guest).Count){throw 'Existing checkpoints detected. Inspect them before continuing.'}
 if((Get-PSDrive D).Free -lt 25GB){throw 'Insufficient free space on D.'}
 Checkpoint-VM -VM $guest -SnapshotName 'Clean Windows before Luma' -Passthru | Select-Object Name,CreationTime,VMId
}
