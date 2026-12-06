@echo off
rem Build the Windows app with MSVC (Visual Studio Build Tools) + Ninja.
rem Usage: build_msvc.cmd [source dir] [build dir]
rem NOTE: keep this file ASCII-only.
setlocal

set "SRC=%~1"
set "BLD=%~2"
if "%SRC%"=="" set "SRC=%~dp0.."
if "%BLD%"=="" set "BLD=%TEMP%\camera_mask_win_build"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo vswhere not found: "%VSWHERE%"
  exit /b 1
)

set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if "%VSPATH%"=="" (
  echo MSVC toolset not found
  exit /b 1
)

call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1

python -m cmake -S "%SRC%" -B "%BLD%" -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
python -m cmake --build "%BLD%" || exit /b 1

echo Build finished: %BLD%
