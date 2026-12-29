@echo off
setlocal
if exist CMakeCache.txt exit /b 2
set "front=OFF"
if "%~3"=="front" set "front=ON"
if not "%~3"=="front" if not "%~3"=="level" exit /b 2
set "PATH=%ProgramFiles%\Git\cmd;%ProgramFiles%\CMake\bin;%ProgramFiles%\LLVM\bin;%ProgramFiles%\WinGet\Links;%SystemRoot%\System32;%SystemRoot%"
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" || exit /b 2
cmake -G Ninja -S "%~dp0." -B . -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
 -DCMAKE_BUILD_TYPE=Release "-DR1_CE_ROOT=%~1" "-DR1_CE_TOOLS=%~2" -DR1_NATIVE_CE_GAME=ON ^
 -DR1_CE_IMMEDIATE=ON -DR1_CE_D24_ROUND=ON -DR1_CE_CONSTANT_BARRIER=OFF ^
 -DR1_CE_CONTROL_IMAGES=OFF -DR1_CE_PASS_TRACE=OFF -DR1_CE_RESPONSE=OFF -DR1_CE_FRONTEND=%front% ^
 -DR1_CE_USER_PLAY=OFF -DR1_CE_COOP=ON "-DCMAKE_PROJECT_R1NativeCE_INCLUDE:FILEPATH=%~dp0progress.cmake" || exit /b 2
cmake --build . --target r1_native_ce_game -j 4
exit /b %errorlevel%
