@rem Builds test_r1gc_split.exe (usage: test_r1gc_split.exe logs\gcc_cap.bin). Set CE and IMGDIR.
@echo off
set "PATH=C:\Windows\system32;C:\Windows;C:\Windows\System32\WindowsPowerShell\v1.0;C:\Program Files (x86)\Microsoft Visual Studio\Installer"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 8
set "PATH=C:\Program Files\LLVM\bin;%PATH%"
if "%OUT%"=="" set OUT=%~dp0out
if not exist "%OUT%" mkdir "%OUT%"
cd /d "%OUT%" || exit /b 7
rem CE = the ps3recomp-ce checkout, IMGDIR = the build's spu_selfloop\jobmod_6dc227fd2bd4_e3378
if "%CE%"=="" exit /b 6
set NC=%~dp0..
if "%IMGDIR%"=="" exit /b 5
set INC=/I"%IMGDIR%" /I%NC% /I%CE%\runtime\spu /I%CE%\runtime /I%CE%\include /I%CE%\runtime\platform
set FL=/nologo -fno-strict-aliasing -fwrapv /arch:AVX2 /clang:-ffp-contract=off /O2 /FI%NC%\r1_ce_spu_abi_admit.h /std:c17 /DSPU_LS_NO_DBG /DSPU_XF_NO_EXACT /DSPU_XF_RZ_TRUST /DPORT_REQUIRE_X86_64_V3=1 /D_CRT_SECURE_NO_WARNINGS -Wno-deprecated-declarations
clang-cl %FL% /DSPU_INLINE_CH /DSPU_USE_DISPATCH_MT %INC% /c "%IMGDIR%\spu_recomp.c" /Foimg.obj >build_img.txt 2>&1 || exit /b 10
clang-cl %FL% /DSPU_CALLS_OUT_OF_LINE %INC% /c %~dp0test_r1gc_split.c /Fotest.obj >build_test.txt 2>&1 || exit /b 11
clang-cl /nologo img.obj test.obj /Fetest_r1gc_split.exe >build_link.txt 2>&1 || exit /b 12
exit /b 0

