@echo off
setlocal
set "imm=OFF"
if /i "%~3"=="immediate" set "imm=ON"
rem Compile only, under buildlock in a fresh private build directory.
set "PATH=%ProgramFiles%\Git\cmd;%ProgramFiles%\CMake\bin;%ProgramFiles%\LLVM\bin;%ProgramFiles%\WinGet\Links;%SystemRoot%\System32;%SystemRoot%"
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" || exit /b 2
cmake -G Ninja -S "%~dp0." -B . -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
 -DCMAKE_BUILD_TYPE=Release "-DR1_CE_ROOT=%~1" "-DR1_CE_TOOLS=%~2" -DR1_NATIVE_CE_GAME=ON ^
 -DR1_CE_USER_PLAY=OFF -DR1_CE_CONTROL_IMAGES=ON -DR1_CE_D24_ROUND=ON -DR1_CE_CONSTANT_BARRIER=OFF -DR1_CE_PASS_TRACE=ON -DR1_CE_IMMEDIATE=%imm% || exit /b 2
cmake --build . --target r1_native_ce_game -j 5
exit /b %errorlevel%
