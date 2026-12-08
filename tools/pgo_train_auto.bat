@echo off
rem PGO step 2 of 4, unattended: the QA soak harness (tools\qa\qa_soak.py) boots the instrumented
rem build into gameplay with scripted pad input, plays for N minutes (default 15) and stops the game.
rem Nothing to do while it runs. Counters are written every 30 s (PORT_PGO_DUMP_S), so the hard
rem stop at the end loses at most the last 30 s. Coverage: boot, menus, the first level load and
rem the soak's walk/turn/shoot loop; for other levels, add manual sessions with tools\pgo_train.bat
rem (everything in pgo\raw is merged).
rem Needs: build_cpu.bat pgo-gen first; Python 3 with numpy, pillow, psutil.
rem Usage: tools\pgo_train_auto.bat [minutes]
rem Then: powershell -ExecutionPolicy Bypass -File scripts\pgo_merge_and_build.ps1
setlocal
cd /d "%~dp0.."
if not exist build_pgo_gen\ResistanceFoMGame.exe (echo build_pgo_gen\ResistanceFoMGame.exe not found - run build_cpu.bat pgo-gen first. & pause & exit /b 1)
if not exist build_pgo_gen\ResistanceFoM.exe (echo build_pgo_gen\ResistanceFoM.exe not found - run build_cpu.bat pgo-gen first. & pause & exit /b 1)
if not exist pgo\raw mkdir pgo\raw
set "MIN=%~1"
if "%MIN%"=="" set "MIN=15"
echo Recording a PGO profile unattended for %MIN% min -^> pgo\raw\
python tools\qa\qa_soak.py --minutes %MIN% --tag pgo --exe build_pgo_gen\ResistanceFoM.exe --env RFOM_BUILD_DIR=build_pgo_gen --env "LLVM_PROFILE_FILE=%CD%\pgo\raw\r1-%%p.profraw" --env PORT_PGO_DUMP_S=30
echo.
dir /b pgo\raw\*.profraw 2>nul || echo No .profraw written - check tools\qa\runs\soak_*_pgo\ logs for the "[pgo]" line.
echo Next: powershell -ExecutionPolicy Bypass -File scripts\pgo_merge_and_build.ps1
