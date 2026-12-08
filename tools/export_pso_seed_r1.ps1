<#
Exports the shader pipelines this PC's game has built (its pipeline manifests) as a shared-shader-list file that
testers can send in: shadercache\my_pso_seed_r1.txt, in the format of shaderseed\pso_seed_r1.txt ("RFPSO-LIST 3 56").
The Launcher's Saves & tools > "Export discovered shader pipelines" button runs it. Nothing is uploaded.

No game data and no shader code: only pipeline records (two shader cache keys and the pipeline state, 56 bytes each)
from shadercache\pso_manifest_fe3.bin / pso_manifest_game3.bin and shadercache\pso_recorded_r1.txt are written.
Records already in the shipped list (shaderseed\pso_seed_r1.txt) are left out, so the file holds only what is new.
The developer merges received files with: python tools\shader_seed.py merge <files>.

Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools\export_pso_seed_r1.ps1 [-Out <file>] [-All]
  -All  also keep the records the shipped list already has
Exit code 0 written, 1 nothing to export, 2 error.
#>
param([string]$Out = '', [switch]$All)
$ErrorActionPreference = 'Stop'
$Repo = Split-Path -Parent $PSScriptRoot
$Cache = Join-Path $Repo 'shadercache'
if (-not $Out) { $Out = Join-Path $Cache 'my_pso_seed_r1.txt' }
$Header = 'RFPSO-LIST 3 56'
$RecLen = 56
$lineRe = '^(fe|game) ([A-Za-z0-9_.-]{1,39}) ([0-9A-Fa-f]{2}) ([0-9A-Fa-f]{112})$'

function Test-Keys([string]$hex) {   # both shader cache keys (first two little-endian u64) non-zero
    return ($hex.Substring(0, 16) -ne ('0' * 16)) -and ($hex.Substring(16, 16) -ne ('0' * 16))
}
function Read-List([string]$path) {
    $out = @()
    if (-not (Test-Path -LiteralPath $path)) { return $out }
    foreach ($l in [IO.File]::ReadAllLines($path)) {
        $t = $l.Trim()
        if (-not $t -or $t.StartsWith('#') -or $t -eq $Header) { continue }
        if ($t -match $lineRe -and (Test-Keys $matches[4])) {
            $out += , @($matches[1], $matches[2], $matches[3].ToUpperInvariant(), $matches[4].ToUpperInvariant())
        }
    }
    return $out
}
function Read-Manifest([string]$path) {
    $out = @()
    if (-not (Test-Path -LiteralPath $path)) { return $out }
    $d = [IO.File]::ReadAllBytes($path)
    if ($d.Length -lt 8 -or [Text.Encoding]::ASCII.GetString($d, 0, 5) -ne 'RFPSO' -or $d[5] -ne 3 -or $d[6] -ne $RecLen) {
        Write-Host "$path is not a version 3 pipeline manifest: skipped"; return $out
    }
    $prog = if ([IO.Path]::GetFileName($path).ToLowerInvariant().Contains('game')) { 'game' } else { 'fe' }
    $caps = '{0:X2}' -f $d[7]
    for ($i = 8; $i + $RecLen -le $d.Length; $i += $RecLen) {
        $hex = [BitConverter]::ToString($d, $i, $RecLen).Replace('-', '')
        if (Test-Keys $hex) { $out += , @($prog, '-', $caps, $hex) }
    }
    return $out
}

try {
    $shipped = @{}
    if (-not $All) { foreach ($e in Read-List (Join-Path $Repo 'shaderseed\pso_seed_r1.txt')) { $shipped["$($e[0]) $($e[2]) $($e[3])"] = 1 } }
    $have = [ordered]@{}; $already = 0
    $inputs = @(Read-List (Join-Path $Cache 'pso_recorded_r1.txt')) + @(Read-Manifest (Join-Path $Cache 'pso_manifest_fe3.bin')) +
              @(Read-Manifest (Join-Path $Cache 'pso_manifest_game3.bin'))
    foreach ($e in $inputs) {
        $k = "$($e[0]) $($e[2]) $($e[3])"
        if ($shipped.ContainsKey($k)) { $already++; continue }
        if (-not $have.Contains($k)) { $have[$k] = $e }
    }
    if (-not $have.Count) {
        Write-Host "Nothing new to export: $($inputs.Count) pipelines found in $Cache, $already already in the shipped list."
        exit 1
    }
    $sb = New-Object Text.StringBuilder
    [void]$sb.Append("$Header`n# Exported with Launcher > Saves & tools > Export discovered shader pipelines (tools\export_pso_seed_r1.ps1).`n")
    [void]$sb.Append("# Identifiers only: program, level, device caps, renderer pipeline record. No shader code or game data.`n")
    foreach ($e in $have.Values) { [void]$sb.Append("$($e[0]) $($e[1]) $($e[2]) $($e[3])`n") }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Out) | Out-Null
    [IO.File]::WriteAllText($Out, $sb.ToString(), [Text.Encoding]::ASCII)
    Write-Host "$Out`: $($have.Count) pipelines ($already already in the shipped list were left out). Send this file in; nothing was uploaded."
    exit 0
} catch {
    Write-Host "Export failed: $($_.Exception.Message)"
    exit 2
}
