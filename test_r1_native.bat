@echo off
rem wip/r1-native test run: the wip/r1-native build with the game files of the
rem main install. Play 3-5 minutes (a busy fight + a level load), then close the
rem game. The log is copied to D:\Games\wt\r1-native\logs\native_test.log.
rem   RSX_SRV_CACHE=2   texture-view cache ON, every cache hit checked against a fresh view
rem   RSX_RECPROF=1     [recprof] FIFO-thread draw recording split by step, every 5 s
rem   RSX_DRAWPROF=1    [drawprof] per-draw cost (for comparison with recprof)
rem   SPU_JOB_TIMING=1  [spu-jobs] per SPU job image: runs/s, ms/run, CPU share, every 5 s
setlocal
if not exist "D:\Games\wt\r1-native\build\ResistanceFoM.exe" (echo wip/r1-native is not built & pause & exit /b 1)
set "RFOM_BUILD_DIR=D:\Games\wt\r1-native\build"
set "RSX_SRV_CACHE=2"
set "RSX_RECPROF=1"
set "RSX_DRAWPROF=1"
set "SPU_JOB_TIMING=1"
set "PORT_NOPAUSE=1"
call "D:\Games\ResistancePort\run.bat"
if not exist "D:\Games\wt\r1-native\logs" mkdir "D:\Games\wt\r1-native\logs"
copy /y "D:\Games\ResistancePort\logs\run.log" "D:\Games\wt\r1-native\logs\native_test.log" >nul
echo.
echo Log: D:\Games\wt\r1-native\logs\native_test.log
findstr /c:"srvcache validate" /c:"srvcache MISMATCH" "D:\Games\wt\r1-native\logs\native_test.log"
pause
