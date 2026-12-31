# Prints the name of the version that this commit is, for example 1.1.3, or 1.1-nightly.92 for the nightly branch.
#   version.ps1 [-Nightly 92]
# VERSION holds the first two numbers and is changed by hand: the second for something new, the first for a new Luma.
# The third counts the changes merged since then, so every release gets its own without anyone thinking of it.
# Updates never compare these names, only the build number in version.json.
param([int]$Nightly)
$ErrorActionPreference='Stop'
Push-Location (Split-Path $PSScriptRoot)
try{
 $base=(Get-Content VERSION -TotalCount 1).Trim()
 if($base -notmatch '^\d+\.\d+$'){throw "VERSION holds '$base', not two numbers such as 1.1."}
 if($Nightly){return "$base-nightly.$Nightly"}
 $since=git log -1 --first-parent --format=%H -- VERSION
 if(!$since){throw 'The history of VERSION is missing. Check out all commits.'}
 "$base.$(git rev-list --count --first-parent "$since..HEAD")"
}finally{Pop-Location}
