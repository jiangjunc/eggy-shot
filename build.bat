@echo off
setlocal EnableDelayedExpansion
REM eggy-shot build script for Windows / MinGW-w64.
REM
REM   build.bat              快速构建（-O2，迭代用）
REM   build.bat --release    发布构建（-Os + LTO + strip，最小体积）
REM   build.bat --clean      清理构建产物
REM   build.bat --test       构建后跑内建自检

set "MODE=fast"
set "RUN_TEST=0"

:parse
if "%~1"=="" goto after_parse
if /i "%~1"=="--release" (set "MODE=release" & shift & goto parse)
if /i "%~1"=="--size"    (set "MODE=release" & shift & goto parse)
if /i "%~1"=="--min"     (set "MODE=release" & shift & goto parse)
if /i "%~1"=="--fast"    (set "MODE=fast"    & shift & goto parse)
if /i "%~1"=="--test"    (set "RUN_TEST=1"   & shift & goto parse)
if /i "%~1"=="--split"   (set "SPLIT=1"      & shift & goto parse)
if /i "%~1"=="--clean"   goto do_clean
echo [ERROR] 未知参数: %~1
exit /b 1
:after_parse

cd /d "%~dp0"

set "GCC="
REM 显式指定工具链：set EGGY_GCC=F:\msys64\ucrt64\bin\gcc.exe
if defined EGGY_GCC if exist "%EGGY_GCC%" set "GCC=%EGGY_GCC%"
if not defined GCC if exist "mingw64\bin\gcc.exe" set "GCC=mingw64\bin\gcc.exe"
if not defined GCC if exist "%~dp0..\mingw64\bin\gcc.exe" set "GCC=%~dp0..\mingw64\bin\gcc.exe"
if not defined GCC (where gcc >nul 2>nul && set "GCC=gcc")
if not defined GCC (
    set "LAP=%LOCALAPPDATA%"
    if not defined LAP set "LAP=%USERPROFILE%\AppData\Local"
    for /d %%d in ("%LAP%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.MSVCRT*") do (
        if exist "%%d\mingw64\bin\gcc.exe" set "GCC=%%d\mingw64\bin\gcc.exe"
    )
)
if not defined GCC if exist "C:\msys64\ucrt64\bin\gcc.exe" set "GCC=C:\msys64\ucrt64\bin\gcc.exe"
if not defined GCC if exist "C:\msys64\mingw64\bin\gcc.exe" set "GCC=C:\msys64\mingw64\bin\gcc.exe"
if not defined GCC (
    echo [ERROR] 未找到 gcc，请先安装 MinGW-w64:
    echo   winget install BrechtSanders.WinLibs.POSIX.MSVCRT -e --accept-source-agreements --accept-package-agreements
    exit /b 1
)

if not exist build mkdir build

set "LIBS=-lgdi32 -ldwmapi -lshell32 -luser32"
set "SOURCES=src\es_build.c"
if /i "%SPLIT%"=="1" set "SOURCES=src\es_main.c src\es_util.c src\es_window.c src\es_capture.c src\es_image.c src\es_record.c src\stb_image_write.c"

for /f "usebackq delims=" %%T in (`powershell -NoProfile -Command "[DateTime]::Now.Ticks"`) do set "T0=%%T"

if /i "%MODE%"=="release" (
    echo [INFO] 发布构建: -Os + LTO + gc-sections + strip
    "%GCC%" -Os -std=c11 -pipe -Wall -Wextra -flto -ffunction-sections -fdata-sections -fmerge-all-constants -fno-ident -fno-asynchronous-unwind-tables -fno-unwind-tables -Wl,--gc-sections,--no-insert-timestamp -Wl,--build-id=none -s -o build\eggy-shot.exe %SOURCES% %LIBS%
) else (
    echo [INFO] 快速构建: -O2
    "%GCC%" -O2 -std=c11 -pipe -Wall -Wextra -Wl,--no-insert-timestamp -s -o build\eggy-shot.exe %SOURCES% %LIBS%
)
if errorlevel 1 (
    echo [ERROR] 编译失败
    exit /b 1
)

for /f "usebackq delims=" %%T in (`powershell -NoProfile -Command "[DateTime]::Now.Ticks"`) do set "T1=%%T"
powershell -NoProfile -Command "Write-Host ('[INFO] 编译+链接耗时: {0} ms' -f (([long]'%T1%'-[long]'%T0%')/10000))"

for %%F in (build\eggy-shot.exe) do set "SIZE=%%~zF"
echo [OK] build\eggy-shot.exe  %SIZE% 字节  gcc=%GCC%

if "%RUN_TEST%"=="1" (
    build\eggy-shot.exe --self-test
    if errorlevel 1 exit /b 1
)
exit /b 0

:do_clean
cd /d "%~dp0"
if exist build rmdir /s /q build
echo [OK] 已清理 build\
exit /b 0
