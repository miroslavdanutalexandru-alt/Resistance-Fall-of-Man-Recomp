@echo off
setlocal
rem Through buildlock in a private directory: CE source, CE build, optional native_ce_get.cmake.
set "ce=%~1"
set "build=%~2"
set "glslang=%build%\_deps\chimera_glslang-build\glslang"
set "revision="
for /f %%i in ('git -C "%ce%" rev-parse HEAD') do set "revision=%%i"
echo CE source %revision%
if not "%revision%"=="e8d2bd077277ad38ea731c3dd93b124a33917b78" exit /b 2
git -C "%ce%" diff --quiet HEAD -- libs/video/cellGcmSys.c libs/video/rsx_commands.c || exit /b 2
set "walker=%ce%\libs\video\cellGcmSys.c"
if "%~3"=="" goto compile
>generate_get.cmake echo include([[%~f3]])
>>generate_get.cmake echo file(READ [[%walker%]] original)
>>generate_get.cmake echo chimera_native_ce_get(original patched)
>>generate_get.cmake echo file(WRITE cellGcmSys_get.c "${patched}")
cmake -P generate_get.cmake || exit /b 2
set "walker=%CD%\cellGcmSys_get.c"
:compile
set "PATH=%ProgramFiles%\LLVM\bin;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%SystemRoot%\System32;%SystemRoot%"
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 2
clang-cl /nologo /MD /O2 /DNDEBUG /std:c17 -msse4.1 -fno-strict-aliasing /clang:-ffp-contract=off ^
 /clang:-fprofile-instr-generate /clang:-fcoverage-mapping /I"%ce%\libs\video" /I"%ce%\include" ^
 /I"%ce%\runtime\spu" /I"%ce%\libs\system" /c "%walker%" /Foce_get.obj || exit /b 2
clang-cl /nologo /MD /O2 -msse4.1 -fuse-ld=lld /clang:-fprofile-instr-generate ce_get.obj /Fetest_r1_ce_native_get.exe ^
 /I"%ce%\libs\video" /I"%ce%\include" /I"%ce%\runtime\memory" /I"%ce%\runtime\ppu" ^
 "%~dp0test_r1_ce_native_get.c" "%ce%\runtime\host\host_stubs.c" "%build%\CMakeFiles\ce_native_fifo.dir\chimera_ce.c.obj" ^
 "%build%\runtime\ps3recomp_runtime.lib" "%glslang%\glslang.lib" "%glslang%\glslang-default-resource-limits.lib" ^
 dbghelp.lib user32.lib gdi32.lib winmm.lib ws2_32.lib ole32.lib bcrypt.lib mfplat.lib mfreadwrite.lib mfuuid.lib ^
 d3dcompiler.lib winspool.lib shell32.lib oleaut32.lib uuid.lib comdlg32.lib advapi32.lib || exit /b 2
set "result=0"
for %%v in (GCM_SUBCH7 GCM_OBJDBG GCM_SUBCH_GATE GCM_WORD_STATS GCM_VAL_WATCH GCM_METHOD_HIST RSX_LIVE_FEED_DBG GCM_SUBCH_HIST) do set "%%v="
call :measure run || exit /b 2
set "GCM_SUBCH7=1"
call :measure word || exit /b 2
exit /b %result%

:measure
echo Dispatch: %1
set "LLVM_PROFILE_FILE=%1.profraw"
.\test_r1_ce_native_get.exe || set "result=1"
llvm-profdata merge -sparse %1.profraw -o %1.profdata || exit /b 2
llvm-cov show .\test_r1_ce_native_get.exe -instr-profile=%1.profdata "%walker%" >%1.coverage || exit /b 2
findstr /c:"gcm_3d_method(&s_state" %1.coverage
