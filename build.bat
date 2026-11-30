@echo off
setlocal

if not exist dist mkdir dist

echo [1/3] Compiling resources...
windres src\resource.rc -O coff -o dist\resource.res
if errorlevel 1 goto :fail

echo [2/3] Building DarkFrameHook.dll (x64)...
g++ -std=c++20 -O2 -s -Wall -Wextra -shared -municode ^
    src\DarkFrameHook.cpp ^
    -o dist\DarkFrameHook.dll ^
    -static -static-libgcc -static-libstdc++ ^
    -ldwmapi -lcomctl32 -luxtheme -lgdi32 -luser32
if errorlevel 1 goto :fail

echo [3/3] Building DarkFrame.exe (x64)...
g++ -std=c++20 -O2 -s -Wall -Wextra -mwindows -municode ^
    src\DarkFrame.cpp dist\resource.res ^
    -o dist\DarkFrame.exe ^
    -static -static-libgcc -static-libstdc++ ^
    -ldwmapi -lcomctl32 -luxtheme -lgdi32 -luser32 -ladvapi32 -lshell32
if errorlevel 1 goto :fail

del dist\resource.res >nul 2>&1

echo.
echo Build succeeded:
echo   dist\DarkFrame.exe
echo   dist\DarkFrameHook.dll
exit /b 0

:fail
echo.
echo Build FAILED.
exit /b 1
