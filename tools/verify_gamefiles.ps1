<#
Checks the game files (PS3_DISC.SFB and PS3_GAME\) against tools\gamefiles_sha256.txt: the SHA-256 and size of every
file of a known-good dump of the disc this port was made from. Read-only: nothing is changed, written or uploaded.

A file that differs is reported with what to do (copy it again from the disc / dump). A dump of another region or
version differs in many files: that is reported once, as such, and it is not an error of the copy.

Usage:
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify_gamefiles.ps1 [-GameFiles <folder>] [-Quick]
  -GameFiles  the folder that holds PS3_GAME (default: gamefiles\ next to this port, else the Launcher's game files folder)
  -Quick      sizes only (seconds instead of minutes)
Exit code: 0 all match, 1 files differ or are missing, 2 the folder or the list was not found.
#>
param(
    [string]$GameFiles = '',
    [string]$Manifest = '',
    [switch]$Quick
)
$ErrorActionPreference = 'Stop'
$Repo = Split-Path -Parent $PSScriptRoot
if (-not $Manifest) { $Manifest = Join-Path $PSScriptRoot 'gamefiles_sha256.txt' }
if (-not $GameFiles) {
    $GameFiles = Join-Path $Repo 'gamefiles'
    $ini = Join-Path $Repo 'settings.ini'
    if (Test-Path -LiteralPath $ini) {
        foreach ($l in [IO.File]::ReadAllLines($ini)) {
            if ($l -match '^\s*gamefiles\s*=\s*(.+?)\s*$' -and $matches[1]) { $GameFiles = $matches[1]; break }
        }
    }
}
if (-not (Test-Path -LiteralPath $Manifest)) { Write-Host "Known-good list not found: $Manifest"; exit 2 }
if (-not (Test-Path -LiteralPath (Join-Path $GameFiles 'PS3_GAME'))) { Write-Host "No PS3_GAME folder in $GameFiles (run Setup, or set Saves & tools > Game files folder)."; exit 2 }

$want = @()
foreach ($l in [IO.File]::ReadAllLines($Manifest)) {
    if ($l -match '^([0-9A-Fa-f]{64})\s+(\d+)\s+(.+?)\s*$') { $want += [pscustomobject]@{ Sha = $matches[1].ToUpperInvariant(); Size = [int64]$matches[2]; Path = $matches[3] } }
}
$total = ($want | Measure-Object Size -Sum).Sum
Write-Host ("Checking {0} files ({1:N1} GB) in {2}{3}" -f $want.Count, ($total / 1GB), $GameFiles, $(if ($Quick) { ' (sizes only)' } else { '' }))

$missing = @(); $size = @(); $hash = @(); $done = 0
$sha = [Security.Cryptography.SHA256]::Create()
foreach ($w in $want) {
    $f = Join-Path $GameFiles ($w.Path -replace '/', '\')
    if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { $missing += $w.Path; continue }
    $len = (Get-Item -LiteralPath $f).Length
    if ($len -ne $w.Size) { $size += $w.Path; continue }
    if (-not $Quick) {
        $s = [IO.File]::OpenRead($f)
        try { $h = ([BitConverter]::ToString($sha.ComputeHash($s))).Replace('-', '') } finally { $s.Dispose() }
        if ($h -ne $w.Sha) { $hash += $w.Path }
        $done += $len
        Write-Progress -Activity 'Checking game files' -Status $w.Path -PercentComplete ([int](100.0 * $done / [Math]::Max([double]1, [double]$total)))
    }
}
Write-Progress -Activity 'Checking game files' -Completed

$bad = $missing.Count + $size.Count + $hash.Count
if ($bad -eq 0) { Write-Host "All $($want.Count) files match the known-good dump."; exit 0 }
if ($bad -gt [Math]::Max(10, $want.Count / 4)) {
    Write-Host "$bad of $($want.Count) files differ or are missing: this looks like another region / version of the game, or an incomplete copy."
    Write-Host "The port is made for the disc in README (Requirements). Other versions may not start or may misbehave."
}
foreach ($p in $missing | Select-Object -First 40) { Write-Host "  missing     $p" }
foreach ($p in $size | Select-Object -First 40) { Write-Host "  wrong size  $p" }
foreach ($p in $hash | Select-Object -First 40) { Write-Host "  damaged     $p" }
if ($bad -gt 120) { Write-Host "  ... ($bad in total)" }
Write-Host "Copy the files listed above again from your disc / dump, then run Setup again."
exit 1
