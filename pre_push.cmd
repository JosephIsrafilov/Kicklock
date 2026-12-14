@echo off
setlocal
cd /d "%~dp0" || exit /b 1
set "VSROOT="
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT (
    echo Visual Studio C++ x64 tools not found. 1>&2
    exit /b 1
)
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || exit /b 1
if not exist build-local mkdir build-local
rustc --edition=2021 scripts\pre_push.rs -o build-local\pre_push.exe || exit /b 1
build-local\pre_push.exe
exit /b %errorlevel%
