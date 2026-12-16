<#
.SYNOPSIS
  Benchmarks a level without the title screen and menus: starts the level program directly.

.DESCRIPTION
  Developer tool. The front end (ResistanceFoM.exe) hands over to the level program (ResistanceFoMGame.exe)
  through exitspawn and writes that hand-off to logs\exitspawn_data.bin. This script starts the level program
  with the same hand-off, so it loads the level your save continues (the last level you entered from the menu),
  with the game's own benchmark mode on (RFOM_BENCH=1): it presses Start on the level card, waits -Settle seconds
  after the first frame, measures -Seconds, writes logs\bench\ (and a bench_history.csv row) and quits.
  Prints the result row. Play into the level once from the menu first (or pass -Data with a saved hand-off).

.EXAMPLE
  tools\bench_level.ps1 -Seconds 30
  tools\bench_level.ps1 -Env @{PS3_SPU_ACCURATE_XFLOAT='0'}     # an A/B run with a switch changed
  tools\bench_level.ps1 -Level 40 -Checkpoint 2 -Play          # play level40 from checkpoint 2 (no benchmark)

  -Level <n> starts level folder <n> (gamefiles\...\levels\level<n>: 20 21 22 30 ... 121) instead of the save's
  level: it writes a copy of the hand-off (logs\exitspawn_level.bin) with the continue flag cleared and the level set.
  -Checkpoint <n> (0-based) passes the game's own -checkpoint argument. -Play skips the benchmark and the quit.
  With -Level the game's -nomovies argument skips the level's movies; -Movies keeps them.
#>
param([int]$Seconds = 30, [int]$Settle = 8, [string]$Data = '', [hashtable]$Env = @{}, [int]$TimeoutSec = 300,
      [int]$Level = 0, [int]$Checkpoint = -1, [switch]$Play, [switch]$Movies, [string[]]$Wrap = @())
$ErrorActionPreference = 'Stop'
$dir = Split-Path -Parent $PSScriptRoot
Set-Location $dir
$exe = Join-Path $dir 'build_game\ResistanceFoMGame.exe'
if (-not (Test-Path $exe)) { throw "no level program at $exe (build first)" }
$hand = Join-Path $dir 'logs\exitspawn_data.bin'
if ($Data) { Copy-Item $Data $hand -Force }
if (-not (Test-Path $hand)) { throw 'no logs\exitspawn_data.bin yet: start the game and enter a level from the menu once' }
if (Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Name -like 'ResistanceFoM*' }) { throw 'the game is already running' }

# run.bat's environment: its fixed settings, the launcher's settings.bat, user.bat; CHILD_<NAME> becomes <NAME> as in exitspawn
$envs = [ordered]@{ SCREEN_AS_TEX = '0'; CHILD_RSX_ACCUM_FRAME = '1'; CHILD_RFOM_FPS = '60'; CHILD_SPURS_PM_YIELD = '0'
                    CHILD_FREEZE_RELAUNCH = '900'; CHILD_SPU_JOB_INTERP = '0'; CHILD_RSX_MIDFLUSH = '1' }
$before = @{}; Get-ChildItem Env: | ForEach-Object { $before[$_.Name] = $_.Value }
foreach ($b in 'settings.bat', 'user.bat') {
    if (Test-Path $b) {
        cmd /c "call `".\$b`" >nul 2>&1 & set" | ForEach-Object {
            if ($_ -match '^([^=]+)=(.*)$' -and $before[$Matches[1]] -ne $Matches[2]) { $envs[$Matches[1]] = $Matches[2] }
        }
    }
}
if (-not $envs.Contains('PS3_VFS_ROOT')) { $envs['PS3_VFS_ROOT'] = if ($envs['PORT_GAMEFILES']) { $envs['PORT_GAMEFILES'] } else { Join-Path $dir 'gamefiles' } }
if (Test-Path portable.txt) { $envs['RFOM_SAVE_DIR'] = 'portable' }
foreach ($k in $Env.Keys) { $envs[$k] = [string]$Env[$k] }
foreach ($k in @($envs.Keys)) { if ($k -like 'CHILD_*') { $envs[$k.Substring(6)] = $envs[$k] } }
# -Env always wins over the CHILD_ defaults above (CHILD_RFOM_FPS=60 overrode -Env @{RFOM_FPS='144'})
foreach ($k in $Env.Keys) { $envs[$k] = [string]$Env[$k]; if ($envs.Contains("CHILD_$k")) { $envs["CHILD_$k"] = [string]$Env[$k] } }
$envs['PS3_BOOT_PATH'] = '/dev_bdvd/PS3_GAME/USRDIR/game.self'
# game.elf's main (func_00012fa4) restores its start globals from the hand-off at 0x10: continue flag (1 byte),
# level (4 bytes, big-endian), ... With the flag clear and a level set, func_0003fe68 loads that level directly.
if ($Level -gt 0) {
    $blob = [IO.File]::ReadAllBytes($hand)
    $blob[0x10] = 0; $blob[0x11] = ($Level -shr 24) -band 255; $blob[0x12] = ($Level -shr 16) -band 255
    $blob[0x13] = ($Level -shr 8) -band 255; $blob[0x14] = $Level -band 255
    $hand = Join-Path $dir 'logs\exitspawn_level.bin'; [IO.File]::WriteAllBytes($hand, $blob)
}
if ($Checkpoint -ge 0) { $envs['PS3_ARGV'] = "-checkpoint;$Checkpoint" }
# the game's own -nomovies: a direct level start skips the chapter newsreel (-Movies keeps it)
if ($Level -gt 0 -and -not $Movies) { $envs['PS3_ARGV'] = (@('-nomovies') + @($envs['PS3_ARGV'] | Where-Object { $_ })) -join ';' }
$envs['PS3_EXITSPAWN_DATA'] = $hand
if ($Play) { foreach ($k in 'RFOM_BENCH', 'RFOM_BENCH_SECONDS', 'RFOM_BENCH_SETTLE', 'RFOM_BENCH_QUIT') { $envs[$k] = '' } }
else { $envs['RFOM_BENCH'] = '1'; $envs['RFOM_BENCH_SECONDS'] = "$Seconds"; $envs['RFOM_BENCH_SETTLE'] = "$Settle"; $envs['RFOM_BENCH_QUIT'] = '1' }
foreach ($k in $envs.Keys) { [Environment]::SetEnvironmentVariable($k, $(if ($envs[$k] -eq '') { $null } else { $envs[$k] }), 'Process') }

$csv = Join-Path $dir 'logs\bench\bench_history.csv'
$rows = if (Test-Path $csv) { @(Get-Content $csv).Count } else { 0 }
$t0 = Get-Date
# RSX_START_BACKGROUND in -Env: no console window (unattended runs while the PC is in use)
$ws = if ($Env.ContainsKey('RSX_START_BACKGROUND')) { 'Hidden' } else { 'Normal' }
$p = if ($Wrap) {
         # -Wrap: start the level program through another tool (e.g. rdc capture --trigger --keep-alive --)
         Start-Process $Wrap[0] -ArgumentList (@($Wrap | Select-Object -Skip 1) + @("`"$exe`"", "`"$(Join-Path $dir 'game\game.elf')`"")) -WorkingDirectory $dir -PassThru -WindowStyle $ws `
           -RedirectStandardError (Join-Path $dir 'logs\run.log') -RedirectStandardOutput (Join-Path $dir 'logs\run_out.log')
     } else {
         Start-Process $exe -ArgumentList "`"$(Join-Path $dir 'game\game.elf')`"" -WorkingDirectory $dir -PassThru -WindowStyle $ws `
           -RedirectStandardError (Join-Path $dir 'logs\run.log') -RedirectStandardOutput (Join-Path $dir 'logs\run_out.log')
     }
if ($Play) { Write-Host "started PID $($p.Id) (log: logs\run.log)"; exit 0 }
if (-not $p.WaitForExit($TimeoutSec * 1000)) { Stop-Process -Id $p.Id; Write-Warning "no result after $TimeoutSec s (see logs\run.log)"; exit 1 }
if ((Test-Path $csv) -and @(Get-Content $csv).Count -gt $rows) {
    Write-Host ((Get-Content $csv | Select-Object -Last 1) + ('   ({0:N0} s)' -f ((Get-Date) - $t0).TotalSeconds)); exit 0
}
Write-Warning 'no benchmark result (see logs\run.log)'; exit 2
