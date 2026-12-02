@echo off
rem R1 ultrawide HUD test (branch wip/r1-uwhud). Runs this folder's build\ResistanceFoM.exe with your normal settings,
rem game files and saves from D:\Games\ResistancePort, but forces a 21:9 picture in a 1680x720 window (fits a 16:9 monitor).
rem   test_uwhud.bat          new: HUD in a centred 16:9 area, full-screen layers still reach the edges
rem   test_uwhud.bat old      old: HUD stretched with the picture (RSX_HUD_FIX=0)
rem   test_uwhud.bat squeeze  every HUD draw squeezed to the centre, full-screen layers too (RFOM_HUD_EDGES=0)
rem Check: health / ammo HUD, subtitles and the pause menu look normal (not wide) and sit in the middle;
rem the red damage tint, fades to black and the sniper scope's black surround still reach the left and right window edges.
setlocal
set "MAIN=D:\Games\ResistancePort"
cd /d "%~dp0"
if not exist build\ResistanceFoM.exe (echo build\ResistanceFoM.exe missing - build this worktree first. & pause & exit /b 1)
if not exist logs mkdir logs
set "SCREEN_AS_TEX=0"
set "CHILD_RSX_ACCUM_FRAME=1"
set "CHILD_RFOM_FPS=60"
set "CHILD_SPURS_PM_YIELD=0"
set "CHILD_FREEZE_RELAUNCH=900"
set "CHILD_SPU_JOB_INTERP=0"
set "CHILD_RSX_MIDFLUSH=1"
if exist "%MAIN%\settings.bat" call "%MAIN%\settings.bat"
if not defined PS3_VFS_ROOT if defined PORT_GAMEFILES set "PS3_VFS_ROOT=%PORT_GAMEFILES%"
if not defined PS3_VFS_ROOT set "PS3_VFS_ROOT=%MAIN%\gamefiles"
if exist "%MAIN%\portable.txt" set "RFOM_SAVE_DIR=%MAIN%\gamedata"
rem ---- test overrides (after settings.bat) ----
set "RFOM_ASPECT=21:9"
set "RSX_DISPLAY=windowed"
set "RSX_WINDOW=1680x720"
set "RSX_WINDOW_REMEMBER=0"
set "RSX_HUD_FIX=1"
set "RFOM_HUD_EDGES=1"
if /i "%~1"=="old" set "RSX_HUD_FIX=0"
if /i "%~1"=="squeeze" set "RFOM_HUD_EDGES=0"
if not exist shadercache if exist "%MAIN%\shadercache" robocopy "%MAIN%\shadercache" shadercache /E /R:0 /W:0 /NJH /NJS /NFL /NDL /NP >nul
echo RSX_HUD_FIX=%RSX_HUD_FIX% RFOM_HUD_EDGES=%RFOM_HUD_EDGES%, 21:9 in a 1680x720 window. Log: %~dp0logs\run.log
"%~dp0build\ResistanceFoM.exe" "%MAIN%\game\EBOOT.elf" > logs\run.log 2>&1
endlocal
