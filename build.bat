@echo off
chcp 65001 >nul
setlocal enabledelayedexpansion

echo ============================================
echo   CapsCursor Build Script
echo ============================================
echo.

REM Get the script directory
set "PROJECT_DIR=%~dp0"

REM Step 1: Build Vue3 frontend
echo [1/3] Building Vue3 frontend...
cd /d "%PROJECT_DIR%setting"
call npm run build
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: Vue3 build failed!
    pause
    exit /b 1
)
cd /d "%PROJECT_DIR%"

REM Step 2: Configure and build C++ project
echo.
echo [2/3] Building C++ project...

REM Clean stale build directory to avoid path mismatch errors
if exist "%PROJECT_DIR%build" rmdir /s /q "%PROJECT_DIR%build"

cmake -B build -G "MinGW Makefiles"
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: CMake configuration failed!
    pause
    exit /b 1
)

cmake --build build --config Release
if %ERRORLEVEL% NEQ 0 (
    echo ERROR: C++ build failed!
    pause
    exit /b 1
)

REM Step 3: Prepare Output folder
echo.
echo [3/3] Preparing Output folder...
if exist "%PROJECT_DIR%Output" rmdir /s /q "%PROJECT_DIR%Output"
mkdir "%PROJECT_DIR%Output"

copy "%PROJECT_DIR%build\CapsCursor.exe" "%PROJECT_DIR%Output\" >nul
copy "%PROJECT_DIR%build\setting\CapSetting.exe" "%PROJECT_DIR%Output\" >nul

echo.
echo ============================================
echo   Build complete!
echo   Output: %PROJECT_DIR%Output\
echo ============================================
echo.
echo   Files:
echo     CapsCursor.exe         - main program (tray + keyboard hook)
echo     CapSetting.exe         - settings window (embedded UI + WebView2)
echo.
echo   To run: double-click CapsCursor.exe
echo.
pause
