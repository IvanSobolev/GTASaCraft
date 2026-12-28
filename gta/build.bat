@echo off
rem Builds GtaCraft.asi into gta\build\. The first run also builds plugin-sdk's Plugin.lib (a few minutes).
rem Needs Visual Studio 2026 with "Desktop development with C++" (it brings CMake and Ninja).
setlocal
set "GTA_DIR=%~dp0"
set "PLUGIN_SDK_DIR=%GTA_DIR%plugin-sdk"

if not exist "%PLUGIN_SDK_DIR%\plugin_sa\game_sa" (
    echo gta\plugin-sdk is empty. Run: git submodule update --init gta/plugin-sdk
    exit /b 1
)

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo Visual Studio was not found.
    exit /b 1
)
set "VS_DIR="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -version 18 -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_DIR=%%I"
if not defined VS_DIR (
    echo Visual Studio 2026 with the C++ tools was not found.
    exit /b 1
)
rem GTA San Andreas is a 32-bit game, so this has to be the x86 environment.
call "%VS_DIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1

if not exist "%PLUGIN_SDK_DIR%\output\lib\Plugin.lib" (
    echo Building plugin-sdk...
    "%PLUGIN_SDK_DIR%\tools\premake\premake5.exe" vs2026 --file="%PLUGIN_SDK_DIR%\tools\premake\premake5.lua" || exit /b 1
    msbuild "%PLUGIN_SDK_DIR%\plugin_sa\Plugin_SA.vcxproj" /m /nologo /v:minimal /p:Configuration=Release /p:Platform=Win32 || exit /b 1
)

cmake -S "%GTA_DIR%." -B "%GTA_DIR%build" -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%GTA_DIR%build" || exit /b 1
echo Done: %GTA_DIR%build\GtaCraft.asi
