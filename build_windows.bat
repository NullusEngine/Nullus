@echo off
setlocal
cd /d "%~dp0" || exit /b 1

set "NLS_CONFIG=Debug"
if /i "%~1"=="Release" set "NLS_CONFIG=Release"
if not "%~1"=="" if /i not "%~1"=="%NLS_CONFIG%" goto usage

set "NLS_ARCH=x64"
set "NLS_PRESET=windows-ninja"
set "NLS_BUILD_DIR=Build-ninja"
set "VC_COMPONENT=Microsoft.VisualStudio.Component.VC.Tools.x86.x64"
if /i "%~2"=="ARM64" (
    set "NLS_ARCH=arm64"
    set "NLS_PRESET=windows-ninja-arm64"
    set "NLS_BUILD_DIR=Build-ninja-arm64"
    set "VC_COMPONENT=Microsoft.VisualStudio.Component.VC.Tools.ARM64"
)
if not "%~2"=="" if /i not "%~2"=="%NLS_ARCH%" goto usage
if not "%~3"=="" goto usage

if /i "%VSCMD_ARG_TGT_ARCH%"=="%NLS_ARCH%" goto check_tools
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto missing_tools
set "VS_ROOT="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires %VC_COMPONENT% -property installationPath`) do set "VS_ROOT=%%I"
if not defined VS_ROOT goto missing_tools
call "%VS_ROOT%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=%NLS_ARCH%
if errorlevel 1 exit /b %errorlevel%

:check_tools
for %%T in (cl.exe cmake.exe ninja.exe) do (
    where /q %%T
    if errorlevel 1 goto missing_tools
)

echo [Build] Ninja Multi-Config %NLS_ARCH% %NLS_CONFIG% in %NLS_BUILD_DIR%
if not exist "%NLS_BUILD_DIR%\CMakeCache.txt" goto configure
findstr /x /c:"CMAKE_GENERATOR:INTERNAL=Ninja Multi-Config" "%NLS_BUILD_DIR%\CMakeCache.txt" >nul
if errorlevel 1 (
    echo [Build] %NLS_BUILD_DIR% uses a different CMake generator. 1>&2
    exit /b 2
)
if "%NLS_FORCE_CMAKE_CONFIGURE%"=="1" goto configure
if exist "%NLS_BUILD_DIR%\build-%NLS_CONFIG%.ninja" goto build

:configure
cmake --preset %NLS_PRESET%
if errorlevel 1 exit /b %errorlevel%

:build
set "JOBS="
set "TARGETS="
if defined NLS_BUILD_JOBS set "JOBS=--parallel %NLS_BUILD_JOBS%"
if defined NLS_BUILD_TARGETS set "TARGETS=--target %NLS_BUILD_TARGETS%"
cmake --build --preset %NLS_PRESET% --config %NLS_CONFIG% %JOBS% %TARGETS%
exit /b %errorlevel%

:missing_tools
echo [Build] Install MSVC for %NLS_ARCH%, CMake and Ninja or use the matching VS developer prompt. 1>&2
exit /b 2

:usage
echo Usage: build_windows.bat [Debug^|Release] [x64^|ARM64] 1>&2
exit /b 1
