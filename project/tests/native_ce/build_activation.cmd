@echo off
setlocal
if exist CMakeCache.txt exit /b 2
set "PATH=%ProgramFiles%\CMake\bin;%SystemRoot%\System32;%SystemRoot%"
cmake -E echo "Private activation child only"
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" || exit /b 2
set "PATH=%ProgramFiles%\Git\cmd;%ProgramFiles%\LLVM\bin;%ProgramFiles%\WinGet\Links;%PATH%"
cmake -G Ninja -S "%~dp0." -B . -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
 -DCMAKE_BUILD_TYPE=Release "-DR1_CE_ROOT=%~1" "-DR1_CE_TOOLS=%~2" -DR1_NATIVE_CE_GAME=ON ^
 -DR1_CE_IMMEDIATE=ON -DR1_CE_D24_ROUND=ON -DR1_CE_CONSTANT_BARRIER=OFF ^
 -DR1_CE_CONTROL_IMAGES=OFF -DR1_CE_PASS_TRACE=OFF -DR1_CE_RESPONSE=OFF -DR1_CE_FRONTEND=OFF ^
 -DR1_CE_USER_PLAY=OFF -DR1_CE_COOP=ON "-DCMAKE_PROJECT_R1NativeCE_INCLUDE:FILEPATH=%~dp0activation.cmake" || exit /b 2
cmake --build . --target r1_native_ce_game -j 5
exit /b %errorlevel%
