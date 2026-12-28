param([int]$Samples=30)
$ErrorActionPreference='Stop'
$start=Get-Date
$before=@{}
Get-Process | ForEach-Object {$before[$_.Id]=$_.CPU}
$total=(Get-CimInstance Win32_OperatingSystem).TotalVisibleMemorySize/1024
$rows=for($i=0;$i -lt $Samples;$i++){
 Start-Sleep -Seconds 1
 $cpu=Get-CimInstance Win32_PerfFormattedData_PerfOS_Processor -Filter "Name='_Total'"
 $disk=Get-CimInstance Win32_PerfFormattedData_PerfDisk_PhysicalDisk -Filter "Name='_Total'"
 $mem=Get-CimInstance Win32_PerfFormattedData_PerfOS_Memory
 $gpu=nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits
 [pscustomobject]@{Time=(Get-Date).ToString('o');Cpu=[int]$cpu.PercentProcessorTime;Gpu=[int]$gpu;UsedMiB=[int]($total-$mem.AvailableMBytes);DiskKiBs=[int]($disk.DiskBytesPersec/1024);DpcPercent=$cpu.PercentDPCTime;DwmMiB=[int](((Get-Process dwm).WorkingSet64|Measure-Object -Sum).Sum/1MB)}
}
$elapsed=((Get-Date)-$start).TotalSeconds
$dir="local/sample-$(Get-Date -Format yyyyMMdd-HHmmss)"
New-Item -ItemType Directory $dir | Out-Null
Get-Process | Where-Object {$before.ContainsKey($_.Id) -and $null -ne $_.CPU} | Select-Object Name,@{n='CpuPct';e={[math]::Round(100*($_.CPU-$before[$_.Id])/$elapsed/[Environment]::ProcessorCount,3)}},@{n='WorkingMiB';e={[int]($_.WorkingSet64/1MB)}} | Sort-Object CpuPct -Descending | Export-Csv "$dir/process.csv" -NoTypeInformation
$rows | Export-Csv "$dir/metrics.csv" -NoTypeInformation
"$dir $elapsed seconds"
$rows | Measure-Object Cpu,Gpu,UsedMiB,DiskKiBs,DpcPercent,DwmMiB -Average -Maximum | Format-Table Property,Average,Maximum
Import-Csv "$dir/process.csv" | Select-Object -First 10 | Format-Table
