# Checks or runs one PowerShell command that the local model wrote. Core starts it and passes JSON on stdin.
#   assistant.ps1 check   {"command":"..."}   -> {"valid","error","safe","asks":[],"undo","unsure":[],"opens"}
#   assistant.ps1 run     {"command":"...","keep":"folder"}   -> {"files":[],"more":0,"text","errors":[],"deleted":0,"kept":0}
# safe: only reads, so it may run without being asked about. That is a list of what is known to read, not of what is known to harm.
# opens: the site, if all it does is to open a page in the browser. That changes nothing, but the words go there, so it is asked about too.
# undo: every change goes through the versions below, which use the Recycle Bin and keep a copy of what is overwritten.
param([Parameter(Mandatory)][ValidateSet('check','run')][string]$Mode)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$utf8 = New-Object Text.UTF8Encoding $false
$reader = New-Object IO.StreamReader([Console]::OpenStandardInput(), $utf8)
$ask = $reader.ReadToEnd() | ConvertFrom-Json
function Reply($o) {
    $bytes = $utf8.GetBytes((ConvertTo-Json $o -Depth 4 -Compress))
    $out = [Console]::OpenStandardOutput()
    $out.Write($bytes, 0, $bytes.Length); $out.Flush()
}

$reads = 'Get-ChildItem','Get-Item','Get-ItemProperty','Get-ItemPropertyValue','Get-Content','Select-String','Where-Object','Sort-Object','Select-Object',
    'Measure-Object','Group-Object','ForEach-Object','Get-Date','New-TimeSpan','Get-Process','Get-Service','Get-Volume','Get-Disk','Get-PSDrive','Test-Path',
    'Resolve-Path','Split-Path','Join-Path','Format-Table','Format-List','Format-Wide','Out-String','Get-FileHash','Get-Location','Get-CimInstance','Get-NetAdapter',
    'Get-NetIPAddress','Compare-Object','Get-Unique','ConvertTo-Json','ConvertTo-Csv','Get-Acl','Get-HotFix','Get-Culture','Get-TimeZone','Get-Random','Write-Output'
# These run through the versions below, or overwrite and delete nothing by themselves.
$covered = 'Remove-Item','Set-Content','Add-Content','Clear-Content','Out-File','Export-Csv','Copy-Item','Move-Item','New-Item','Rename-Item','Set-Location','Out-Null'
# Reach other computers, wait for ever, or write into variables.
$parameters = 'ComputerName','CimSession','Credential','Wait','AsJob','ThrottleLimit','OutVariable','ErrorVariable','WarningVariable','InformationVariable','PipelineVariable','OutBuffer'
$methods = 'AddDays','AddHours','AddMinutes','AddSeconds','AddMonths','AddYears','ToString','ToLower','ToUpper','ToShortDateString','Contains','StartsWith','EndsWith',
    'Trim','TrimStart','TrimEnd','Split','Substring','IndexOf','Round','Floor','Ceiling','Abs','Min','Max','GetFolderPath','IsNullOrEmpty','IsNullOrWhiteSpace'
$types = 'datetime','math','int','int32','int64','long','double','decimal','string','timespan','bool','char','version','environment','pscustomobject','ordered',
    'system.datetime','system.math','system.environment','system.string','system.timespan'
$nodes = 'ScriptBlockAst','NamedBlockAst','StatementBlockAst','PipelineAst','CommandAst','CommandParameterAst','CommandExpressionAst','ParenExpressionAst',
    'SubExpressionAst','ArrayExpressionAst','ArrayLiteralAst','ScriptBlockExpressionAst','VariableExpressionAst','StringConstantExpressionAst',
    'ExpandableStringExpressionAst','ConstantExpressionAst','BinaryExpressionAst','UnaryExpressionAst','MemberExpressionAst','InvokeMemberExpressionAst',
    'HashtableAst','TypeExpressionAst','ConvertExpressionAst','TypeConstraintAst','IndexExpressionAst','IfStatementAst'

function Resolve-Name([string]$name) {
    $c = Get-Command -Name $name -ErrorAction Ignore | Select-Object -First 1
    if ($c -and $c.CommandType -eq 'Alias') { $c = Get-Command -Name $c.Definition -ErrorAction Ignore | Select-Object -First 1 } # ResolvedCommand is empty until its module is loaded.
    $c
}

function Get-Site($tree) {
    $all = @($tree.FindAll({ $args[0] -is [Management.Automation.Language.CommandAst] }, $true))
    $parts = $tree.EndBlock.Statements
    if ($all.Count -ne 1 -or $parts.Count -ne 1 -or $parts[0].Extent.Text -ne $all[0].Extent.Text -or $all[0].Redirections.Count -or $all[0].GetCommandName() -notin 'Start-Process','start','saps') { return '' }
    $rest = @($all[0].CommandElements | Select-Object -Skip 1)
    if ($rest.Count -eq 2 -and $rest[0].Extent.Text -eq '-FilePath') { $rest = @($rest[1]) }
    if ($rest.Count -eq 1 -and $rest[0] -is [Management.Automation.Language.StringConstantExpressionAst] -and $rest[0].Value -match '^https://([a-z0-9-]+(\.[a-z0-9-]+)+)([/?#]|$)') { return $Matches[1].ToLower() }
    ''
}
function Test-Command([string]$text) {
    $tokens = $null; $errors = $null
    $tree = [Management.Automation.Language.Parser]::ParseInput($text, [ref]$tokens, [ref]$errors)
    if ($errors) { return [ordered]@{ valid = $false; error = $errors[0].Message } }
    if (!$tree.EndBlock -or !$tree.EndBlock.Statements.Count) { return [ordered]@{ valid = $false; error = 'There is no command.' } }
    $asks = New-Object Collections.Generic.List[string]    # Why it has to be asked about.
    $unsure = New-Object Collections.Generic.List[string]  # What could not be undone.
    foreach ($n in $tree.FindAll({ $true }, $true)) {
        $kind = $n.GetType().Name
        if ($kind -eq 'FileRedirectionAst') { $asks.Add('>'); $unsure.Add('>'); continue }
        if ($kind -eq 'MergingRedirectionAst') { continue }
        if ($kind -notin $nodes) {
            $asks.Add($kind -replace '(Statement|Expression)?Ast$')
            # Loops and variables change nothing by themselves. What is in them is looked at on its own.
            if ($kind -notmatch '^(Assignment|ForEach|For|While|DoWhile|Try|CatchClause|Break|Continue|Attribute|Param|NamedAttribute|Return|Throw)') { $unsure.Add($kind -replace 'Ast$') }
            continue
        }
        if ($n -is [Management.Automation.Language.CommandAst]) {
            $name = $n.GetCommandName()
            if (!$name -or $n.InvocationOperator -ne 'Unknown') { $asks.Add('&'); $unsure.Add($n.CommandElements[0].Extent.Text); continue }
            $c = Resolve-Name $name
            if (!$c) { return [ordered]@{ valid = $false; error = "There is no command named $name." } }
            $real = $c.Name
            $known = $c.CommandType -in 'Cmdlet','Function' -and ($c.Source -match '^(Microsoft\.PowerShell\.|CimCmdlets$|Storage$|NetAdapter$|NetTCPIP$)') -and $name -notmatch '\\'
            if (!$known -or $real -notin $reads) {
                $asks.Add($real)
                if (!$known -or $real -notin $covered) { $unsure.Add($real) }
            }
            $given = @{}
            foreach ($e in $n.CommandElements) {
                if ($e -isnot [Management.Automation.Language.CommandParameterAst]) { continue }
                $typed = $e.ParameterName
                # Windows accepts any unmistakable beginning of a name, and short names.
                $full = @($c.Parameters.Values | Where-Object { $_.Name -eq $typed -or $_.Aliases -contains $typed })
                if (!$full) { $full = @($c.Parameters.Values | Where-Object { $_.Name -like "$typed*" }) }
                if (!$full -and $known) { return [ordered]@{ valid = $false; error = "$real has no parameter -$typed." } }
                if ($full.Count -eq 1) {
                    if ($given[$full[0].Name]) { return [ordered]@{ valid = $false; error = "$real has -$($full[0].Name) twice." } }
                    $given[$full[0].Name] = $true
                }
                if (@($full | Where-Object { $_.Name -in $parameters })) { $asks.Add("-$typed") }
            }
            # "ForEach-Object Delete" would call a method of that name.
            if ($real -eq 'ForEach-Object') {
                foreach ($e in @($n.CommandElements | Select-Object -Skip 1)) {
                    $fine = $e -is [Management.Automation.Language.ScriptBlockExpressionAst] -or
                        ($e -is [Management.Automation.Language.CommandParameterAst] -and !$e.Argument -and $e.ParameterName -in 'Process','Begin','End')
                    if (!$fine) { $asks.Add('ForEach-Object'); $unsure.Add($e.Extent.Text) }
                }
            }
        }
        if ($n -is [Management.Automation.Language.InvokeMemberExpressionAst]) {
            $member = $n.Member
            if ($member -isnot [Management.Automation.Language.StringConstantExpressionAst] -or $member.Value -notin $methods) { $asks.Add($member.Extent.Text + '()'); $unsure.Add($member.Extent.Text + '()') }
        }
        elseif ($kind -in 'TypeExpressionAst','TypeConstraintAst') {
            if ($n.TypeName.FullName -notin $types) { $asks.Add("[$($n.TypeName.FullName)]"); $unsure.Add("[$($n.TypeName.FullName)]") }
        }
        elseif ($kind -eq 'UnaryExpressionAst' -and "$($n.TokenKind)" -match 'PlusPlus|MinusMinus') { $asks.Add('++') }
        elseif ($kind -in 'StringConstantExpressionAst','ExpandableStringExpressionAst' -and $n.Value -match '^(\w+::)?(\\\\|//)(?!\?)') { $asks.Add($n.Value) } # Another computer.
        if ($kind -in 'StringConstantExpressionAst','ExpandableStringExpressionAst' -and $n.Value -match '^(Microsoft\.\w+(\.\w+)*\\)?(HK\w+|Registry|Env|Function|Alias|Variable|Cert|WSMan):') { $unsure.Add($n.Value) } # Not files.
    }
    $site = Get-Site $tree
    if ($site) { $unsure.Clear() }
    [ordered]@{ valid = $true; error = ''; opens = $site; safe = !$asks.Count; asks = @($asks | Select-Object -Unique); undo = !$unsure.Count; unsure = @($unsure | Select-Object -Unique) }
}

if ($Mode -eq 'check') { Reply (Test-Command $ask.command); exit }

# ---- Running ----
$global:LumaKeep = $ask.keep
$global:LumaKept = @{}
$global:LumaSeen = @{}
$global:LumaDeleted = 0
if (!('Luma.Bin' -as [type]) -and $env:OS -eq 'Windows_NT' -and !(Test-Command $ask.command).safe) {
    Add-Type -Namespace Luma -Name Bin -MemberDefinition @'
[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
struct Operation { public IntPtr window; public uint what; public string from; public string to; public ushort flags; public int aborted; public IntPtr names; public string title; }
[DllImport("shell32.dll", CharSet = CharSet.Unicode)] static extern int SHFileOperation(ref Operation o);
// To the Recycle Bin, silently. Where something does not fit into it, Windows asks before deleting it for good.
public static void Move(string path) {
    var o = new Operation { what = 3, from = path + "\0", flags = 0x0040 | 0x0010 | 0x0004 | 0x4000 | 0x0400 };
    int code = SHFileOperation(ref o);
    if (code != 0) throw new System.IO.IOException("Windows could not move it to the Recycle Bin (" + code + "): " + path);
    if (o.aborted != 0) throw new System.IO.IOException("Not deleted: " + path);
}
'@
}
# A copy of a file that is about to be overwritten.
function global:Save-LumaCopy([string]$path) {
    # Looked at once, before the command opens it. What it made itself needs no copy.
    if (!$path -or $global:LumaSeen.ContainsKey($path)) { return }
    $global:LumaSeen[$path] = $true
    if (!(Microsoft.PowerShell.Management\Test-Path -LiteralPath $path -PathType Leaf)) { return }
    $file = Microsoft.PowerShell.Management\Get-Item -LiteralPath $path -Force
    if ($file -isnot [IO.FileInfo]) { return }
    if ($file.Length -gt 2GB) { throw "Not overwritten, because it is too large to keep a copy of: $path" }
    [void][IO.Directory]::CreateDirectory($global:LumaKeep)
    $name = '{0:000} {1}' -f ($global:LumaKept.Count + 1), $file.Name
    [IO.File]::Copy($file.FullName, (Join-Path $global:LumaKeep $name))
    [IO.File]::AppendAllText((Join-Path $global:LumaKeep 'where.txt'), "$name`t$($file.FullName)`r`n")
    $global:LumaKept[$path] = $name
}
function global:Save-LumaTarget($bound, [string]$real) {
    $full = { param($p) $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($p) }
    if ($real -in 'Copy-Item','Move-Item') {
        $to = $bound['Destination']
        if (!$to) { return }
        $to = & $full $to
        $from = if ($bound['LiteralPath']) { Microsoft.PowerShell.Management\Get-Item -LiteralPath $bound['LiteralPath'] -Force -ErrorAction Ignore } elseif ($bound['Path']) { Microsoft.PowerShell.Management\Get-Item -Path $bound['Path'] -Force -ErrorAction Ignore }
        foreach ($f in $from) {
            $goal = if (Microsoft.PowerShell.Management\Test-Path -LiteralPath $to -PathType Container) { Join-Path $to $f.Name } else { $to }
            if ($f -is [IO.FileInfo]) { Save-LumaCopy $goal }
            elseif ($f -is [IO.DirectoryInfo] -and $bound['Recurse']) {
                foreach ($inner in Microsoft.PowerShell.Management\Get-ChildItem -LiteralPath $f.FullName -Recurse -File -Force) { Save-LumaCopy ($goal + $inner.FullName.Substring($f.FullName.Length)) }
            }
        }
        return
    }
    if ($real -eq 'New-Item') {
        if (!$bound['Force']) { return }
        foreach ($p in $bound['Path']) { Save-LumaCopy (& $full $(if ($bound['Name']) { Join-Path $p $bound['Name'] } else { $p })) }
        return
    }
    foreach ($p in $bound['FilePath']) { Save-LumaCopy (& $full $p) }
    foreach ($p in $bound['LiteralPath']) { Save-LumaCopy (& $full $p) }
    foreach ($p in $bound['Path']) {
        $there = @(Microsoft.PowerShell.Management\Resolve-Path -Path $p -ErrorAction Ignore)
        if ($there) { foreach ($t in $there) { Save-LumaCopy $t.ProviderPath } } elseif ($p -notmatch '[*?\[]') { Save-LumaCopy (& $full $p) }
    }
}
# The same commands with the same parameters, which keep a copy first.
foreach ($real in 'Set-Content','Add-Content','Clear-Content','Out-File','Export-Csv','Copy-Item','Move-Item','New-Item') {
    $meta = New-Object Management.Automation.CommandMetadata (Get-Command $real -CommandType Cmdlet,Function | Select-Object -First 1)
    $code = [Management.Automation.ProxyCommand]::Create($meta)
    $save = "Save-LumaTarget `$PSBoundParameters '$real'"
    $code = [regex]::Replace($code, '(?m)^(begin|process)\r?\n\{', "`$1`n{`n    $save")
    Set-Item "function:global:$real" ([scriptblock]::Create($code))
}
function global:Remove-Item {
    [CmdletBinding(DefaultParameterSetName = 'Path', SupportsShouldProcess)]
    param(
        [Parameter(ParameterSetName = 'Path', Mandatory, Position = 0, ValueFromPipeline, ValueFromPipelineByPropertyName)][string[]]$Path,
        [Parameter(ParameterSetName = 'LiteralPath', Mandatory, ValueFromPipelineByPropertyName)][Alias('PSPath')][string[]]$LiteralPath,
        [string]$Filter, [string[]]$Include, [string[]]$Exclude, [switch]$Recurse, [switch]$Force)
    process {
        $more = @{ Force = $true }
        foreach ($k in 'Filter','Include','Exclude') { if ($PSBoundParameters[$k]) { $more[$k] = $PSBoundParameters[$k] } }
        if ($LiteralPath) { $more.LiteralPath = $LiteralPath } else { $more.Path = $Path }
        foreach ($item in @(Microsoft.PowerShell.Management\Get-Item @more)) {
            if ($item -isnot [IO.FileSystemInfo]) { throw "Luma only deletes files and folders, not $($item.PSPath)" }
            if (!(Microsoft.PowerShell.Management\Test-Path -LiteralPath $item.FullName)) { continue } # Went with its folder.
            $root = [IO.Path]::GetPathRoot($item.FullName)
            if ($item.FullName.TrimEnd('\') -eq $root.TrimEnd('\')) { throw "Luma does not delete a whole drive: $root" }
            if ($root -notmatch '^[A-Za-z]:' -or (New-Object IO.DriveInfo $root).DriveType -ne 'Fixed') { throw "Not deleted, because that drive has no Recycle Bin: $($item.FullName)" }
            if (!$Force -and ($item.Attributes -band [IO.FileAttributes]::ReadOnly) -and $item -is [IO.FileInfo]) { Write-Error "Read-only, so not deleted: $($item.FullName)"; continue }
            if ($item -is [IO.DirectoryInfo] -and !$Recurse -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -and $item.GetFileSystemInfos().Count) { Write-Error "The folder is not empty: $($item.FullName)"; continue }
            if ($PSCmdlet.ShouldProcess($item.FullName)) { [Luma.Bin]::Move($item.FullName); $global:LumaDeleted++ }
        }
    }
}

$home2 = [Environment]::GetFolderPath('UserProfile')
if ($home2) { Set-Location -LiteralPath $home2 }
$files = New-Object Collections.Generic.List[object]
$other = New-Object Collections.Generic.List[object]
$failed = New-Object Collections.Generic.List[string]
$global:count = 0
$ErrorActionPreference = 'Continue'
try {
    & ([scriptblock]::Create($ask.command)) 2>&1 | ForEach-Object {
        if ($_ -is [Management.Automation.ErrorRecord]) { if ($failed.Count -lt 5) { $failed.Add($_.Exception.Message) } }
        elseif ($_ -is [IO.FileSystemInfo]) {
            $global:count++
            if ($files.Count -lt 100) {
                $note = if ($_ -is [IO.FileInfo]) { $_.Length } else { -1 }
                $files.Add([ordered]@{ name = $_.Name; path = $_.FullName; size = $note; at = $_.LastWriteTime.ToString('yyyy-MM-dd HH:mm') })
            }
        }
        elseif ($other.Count -lt 2000) { $other.Add($_) }
    }
} catch { $failed.Add($_.Exception.Message) }
$text = if ($other.Count) { ($other | Out-String -Width 84).Trim("`r", "`n") } else { '' }
if ($text.Length -gt 12000) { $text = $text.Substring(0, 12000) + "`n..." }
Reply ([ordered]@{ files = $files.ToArray(); count = $global:count; text = $text; errors = $failed.ToArray(); deleted = $global:LumaDeleted; kept = $global:LumaKept.Count })
