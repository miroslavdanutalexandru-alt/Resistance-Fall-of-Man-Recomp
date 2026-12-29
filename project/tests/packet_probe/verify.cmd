@echo off
setlocal
set "PATH=%ProgramFiles%\Git\cmd;%ProgramFiles%\CMake\bin;%ProgramFiles%\LLVM\bin;%ProgramFiles%\WinGet\Links;%SystemRoot%\System32;%SystemRoot%"
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" || exit /b 2
set "gpu=OFF"
set "trace=OFF"
set "imm=OFF"
if /i "%~5"=="immediate" set "imm=ON"
if /i "%~3"=="gpu" set "gpu=ON"
if /i "%~4"=="trace" set "trace=ON"
cmake -G Ninja -S "%~dp0." -B . -DR1_D24_GPU_ONLY=%gpu% -DR1_CE_PASS_TRACE=%trace% -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
 -DCMAKE_BUILD_TYPE=Release -DR1_CE_IMMEDIATE=%imm% "-DR1_CE_ROOT=%~1" "-DR1_CE_TOOLS=%~2" || exit /b 2
if "%gpu%"=="ON" (
    cmake --build . --target depth_gpu -j 5 || exit /b 2
    exit /b 0
)
cmake --build . --target packet_probe -j 5 || exit /b 2
.\packet_probe.exe
exit /b %errorlevel%
