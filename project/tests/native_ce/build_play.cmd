@echo off
setlocal
if exist CMakeCache.txt exit /b 2
set "PATH=%ProgramFiles%\Git\cmd;%ProgramFiles%\CMake\bin;%ProgramFiles%\LLVM\bin;%ProgramFiles%\WinGet\Links;%SystemRoot%\System32;%SystemRoot%"
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" || exit /b 2
cmake -G Ninja -S "%~dp0." -B . -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
 -DCMAKE_BUILD_TYPE=Release "-DR1_CE_ROOT=%~1" "-DR1_CE_TOOLS=%~2" -DR1_NATIVE_CE_GAME=ON || exit /b 2
cmake --build . --target r1_ce_play -j 5
exit /b %errorlevel%
