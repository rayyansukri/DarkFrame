@echo off
setlocal
cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
if not exist "%VSWHERE%" goto :novs
set "VSDIR="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto :novs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :novs

if not exist dist mkdir dist
if not exist dist\obj mkdir dist\obj

rem /Brepro makes the build reproducible: the same source and compiler give the same files.
set "CFLAGS=/nologo /std:c++20 /permissive- /EHsc /O2 /MT /W4 /guard:cf /Brepro /DUNICODE /D_UNICODE"
set "LFLAGS=/nologo /Brepro /guard:cf /CETCOMPAT /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /OPT:REF /OPT:ICF /MANIFEST:NO"
set "LIBS=dwmapi.lib comctl32.lib uxtheme.lib gdi32.lib user32.lib"

echo [1/3] Compiling resources...
rc /nologo /fo dist\obj\app.res src\resource.rc
if errorlevel 1 goto :fail
rc /nologo /fo dist\obj\hook.res src\hook.rc
if errorlevel 1 goto :fail

echo [2/3] Building DarkFrameHook.dll (x64)...
cl %CFLAGS% /LD src\DarkFrameHook.cpp dist\obj\hook.res /Fodist\obj\ /Fedist\DarkFrameHook.dll ^
    /link %LFLAGS% /IMPLIB:dist\obj\DarkFrameHook.lib %LIBS%
if errorlevel 1 goto :fail

echo [3/3] Building DarkFrame.exe (x64)...
cl %CFLAGS% src\DarkFrame.cpp dist\obj\app.res /Fodist\obj\ /Fedist\DarkFrame.exe ^
    /link %LFLAGS% /SUBSYSTEM:WINDOWS %LIBS% advapi32.lib shell32.lib
if errorlevel 1 goto :fail

rmdir /s /q dist\obj

echo.
echo Build succeeded:
echo   dist\DarkFrame.exe
echo   dist\DarkFrameHook.dll
exit /b 0

:novs
echo.
echo Visual Studio or its Build Tools with "Desktop development with C++" is required.
exit /b 1

:fail
echo.
echo Build FAILED.
exit /b 1
