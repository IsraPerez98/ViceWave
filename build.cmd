@echo off
setlocal
cd /d "%~dp0"

if not defined VCToolsInstallDir (
    for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call "%%I\VC\Auxiliary\Build\vcvars64.bat" >nul
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
    echo Run build.cmd from an x64 Native Tools Command Prompt for Visual Studio.
    exit /b 1
)
set "WINMD=%WindowsSdkDir%UnionMetadata\%WindowsSDKVersion%Windows.winmd"
if not exist "%WINMD%" (
    echo Windows.winmd is missing. Install the Windows SDK matching this build environment.
    exit /b 1
)
set "DOTNETFX=%SystemRoot%\Microsoft.NET\Framework64\v4.0.30319"
set "SOURCES=%CD%\src"
if not exist build\mods mkdir build\mods
pushd build
call :compile
set "BUILD_RESULT=%ERRORLEVEL%"
popd
exit /b %BUILD_RESULT%

:compile
lib /nologo /machine:x64 "/def:%SOURCES%\vicehook-sdk\ViceHook.def" /out:ViceHook.lib || exit /b 1
cl /nologo /W4 /EHsc /std:c++17 /O2 /MT /LD /utf-8 /DWINRT_LEAN_AND_MEAN "/I%SOURCES%\vicehook-sdk" "/I%SOURCES%\player-card" "%SOURCES%\radio-trial\RadioTrial.cpp" "%SOURCES%\player-card\card.cpp" "%SOURCES%\player-card\media.cpp" ViceHook.lib /link /OUT:mods\zSpotifyRadioTrial.dll user32.lib windowsapp.lib ole32.lib windowscodecs.lib || exit /b 1
cl /nologo /W4 /EHsc /std:c++17 /O2 /MT /LD /utf-8 /DWINRT_LEAN_AND_MEAN /DLARP_VISE /DVICEHOOK_BUILDING "/I%SOURCES%\vicehook-sdk" "/I%SOURCES%\player-card" "%SOURCES%\radio-trial\RadioTrial.cpp" "%SOURCES%\player-card\card.cpp" "%SOURCES%\player-card\media.cpp" "%SOURCES%\vise\ViseHost.cpp" /link /OUT:mods\LarpRadioVise.asi user32.lib windowsapp.lib ole32.lib windowscodecs.lib gdiplus.lib gdi32.lib || exit /b 1
cl /nologo /W4 /EHsc /std:c++17 /O2 /MT "%SOURCES%\spatial-radio\SpatialAudio.cpp" /link /OUT:mods\SpotifySpatialAudio.exe /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup xaudio2.lib mmdevapi.lib ole32.lib runtimeobject.lib mfplat.lib mfreadwrite.lib mfuuid.lib gdi32.lib propsys.lib shell32.lib windowscodecs.lib uuid.lib gdi32.lib || exit /b 1
"%DOTNETFX%\csc.exe" /nologo /warnaserror /target:winexe /optimize+ /platform:x64 /out:mods\SpotifyRadioMetadata.exe "/r:%WINMD%" "/r:%DOTNETFX%\System.Runtime.dll" "/r:%DOTNETFX%\System.Runtime.WindowsRuntime.dll" "/r:%DOTNETFX%\System.Runtime.InteropServices.WindowsRuntime.dll" "%SOURCES%\radio-trial\RadioDesktop.cs" || exit /b 1
copy /y "..\config\SpotifyRadio.ini" "mods\SpotifyRadio.ini" >nul || exit /b 1
start "" /wait "mods\SpotifyRadioMetadata.exe" --self-test
exit /b %ERRORLEVEL%
