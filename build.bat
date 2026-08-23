@echo off
setlocal EnableDelayedExpansion
REM eggy-shot build script for Windows / MinGW-w64.

set "GCC="
where gcc >nul 2>nul && set "GCC=gcc"
if not defined GCC (
    set "LAP=%LOCALAPPDATA%"
    if not defined LAP set "LAP=%USERPROFILE%\AppData\Local"
    for /d %%d in ("%LAP%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.MSVCRT*") do (
        if exist "%%d\mingw64\bin\gcc.exe" set "GCC=%%d\mingw64\bin\gcc.exe"
    )
)
if not defined GCC (
    echo [ERROR] 未找到 gcc，请先安装 MinGW-w64:
    echo   winget install BrechtSanders.WinLibs.POSIX.MSVCRT -e --accept-source-agreements --accept-package-agreements
    exit /b 1
)

if not exist build mkdir build
"%GCC%" -O2 -std=c11 -Wall -Wextra -o build\eggy-shot.exe src\eggy_shot.c src\stb_image_write.c -lgdi32 -ldwmapi -lshell32
if errorlevel 1 (
    echo [ERROR] 编译失败
    exit /b 1
)
echo [OK] build\eggy-shot.exe
