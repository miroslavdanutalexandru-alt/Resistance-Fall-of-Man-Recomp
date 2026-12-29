@echo off
setlocal
rem Run under buildlock in a private output folder: verify.cmd CE_ROOT CE_TOOLS
set "PATH=%ProgramFiles%\Git\cmd;%ProgramFiles%\CMake\bin;%ProgramFiles%\LLVM\bin;%ProgramFiles%\WinGet\Links;%SystemRoot%\System32;%SystemRoot%"
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 2
set "game=OFF"
if /i "%~3"=="game" set "game=ON"
cmake -G Ninja -S "%~dp0." -B . -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DR1_NATIVE_CE_GAME=%game% ^
 -DCMAKE_BUILD_TYPE=Release "-DR1_CE_ROOT=%~1" "-DR1_CE_TOOLS=%~2" || exit /b 2
cmake --build . --target r1_native_ce_link -j 5 || exit /b 2
ctest --output-on-failure -V || exit /b 1
if "%game%"=="ON" cmake --build . --target r1_native_ce_game -j 5
exit /b %errorlevel%
