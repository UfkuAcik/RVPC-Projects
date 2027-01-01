@echo off
setlocal EnableDelayedExpansion

set "ROOT=%~dp0"
set "GUI=%ROOT%tools\launcher_gui.py"
set "CLI=%ROOT%tools\launcher.py"
set "VENV=%ROOT%.venv"
set "VENV_PY=%VENV%\Scripts\python.exe"
set "VENV_PYW=%VENV%\Scripts\pythonw.exe"
set "REQ_MEDIA=%ROOT%projects\04-media-player\pc_player\requirements.txt"
set "CH32V_DIR=%USERPROFILE%\.platformio\platforms\ch32v"
set "PIO_PENV=%USERPROFILE%\.platformio\penv\Scripts\pio.exe"

:: CLI passthrough mode (--list or --cli)
set "CLI_MODE=0"
if /I "%~1"=="--list" set "CLI_MODE=1"
if /I "%~1"=="--cli" set "CLI_MODE=1"

:: Fast path 1: dedicated .venv already has all required PC packages
if exist "%VENV_PY%" (
    "%VENV_PY%" -c "import PySide6, numpy, PIL, av, cv2" >nul 2>&1
    if !errorlevel! equ 0 (
        "%VENV_PY%" -c "import platformio" >nul 2>&1
        if !errorlevel! equ 0 (
            set "RUN_PY=%VENV_PY%"
            set "RUN_PYW=%VENV_PYW%"
            goto launch
        )
        if exist "%PIO_PENV%" (
            set "RUN_PY=%VENV_PY%"
            set "RUN_PYW=%VENV_PYW%"
            goto launch
        )
    )
)

:: Locate Python 3.9+ (PATH first, then Windows py launcher)
set "SYS_PY="
set "SYS_PYW="
where python >nul 2>&1
if !errorlevel! equ 0 (
    python -c "import sys; raise SystemExit(0 if sys.version_info >= (3,9) else 1)" >nul 2>&1
    if !errorlevel! equ 0 (
        set "SYS_PY=python"
        where pythonw >nul 2>&1
        if !errorlevel! equ 0 set "SYS_PYW=pythonw"
    )
)
if not defined SYS_PY (
    where py >nul 2>&1
    if !errorlevel! equ 0 (
        py -3 -c "import sys; raise SystemExit(0 if sys.version_info >= (3,9) else 1)" >nul 2>&1
        if !errorlevel! equ 0 (
            set "SYS_PY=py -3"
            where pyw >nul 2>&1
            if !errorlevel! equ 0 set "SYS_PYW=pyw -3"
        )
    )
)
if not defined SYS_PY (
    echo [ERROR] Python 3.9 or newer was not found.
    echo Please install Python from https://www.python.org/downloads/
    echo ^(Check "Add python.exe to PATH" during installation.^).
    echo.
    pause
    exit /b 1
)

:: Fast path 2: system Python already has all media + PlatformIO packages
%SYS_PY% -c "import PySide6, numpy, PIL, av, cv2" >nul 2>&1
if !errorlevel! equ 0 (
    %SYS_PY% -c "import platformio" >nul 2>&1
    if !errorlevel! equ 0 (
        set "RUN_PY=%SYS_PY%"
        set "RUN_PYW=%SYS_PYW%"
        goto launch
    )
    if exist "%PIO_PENV%" (
        set "RUN_PY=%SYS_PY%"
        set "RUN_PYW=%SYS_PYW%"
        goto launch
    )
    where pio >nul 2>&1
    if !errorlevel! equ 0 (
        set "RUN_PY=%SYS_PY%"
        set "RUN_PYW=%SYS_PYW%"
        goto launch
    )
)

:: First-time automatic PC package setup into isolated .venv
chcp 65001 >nul 2>&1
echo ============================================================================
echo   RVPC-Projects Launcher - First-Time Setup
echo   Installing required PC packages (PlatformIO, PySide6, numpy, PyAV, OpenCV)...
echo   (This only runs on first launch and takes approximately 1-2 minutes.)
echo ============================================================================
echo.

if not exist "%VENV_PY%" (
    echo [1/3] Creating virtual environment ^(.venv^)...
    %SYS_PY% -m venv "%VENV%"
    if !errorlevel! neq 0 (
        echo [ERROR] Failed to create virtual environment: "%VENV%"
        pause
        exit /b 1
    )
) else (
    echo [1/3] Using existing .venv environment.
)

echo [2/3] Installing PlatformIO and Media Player PC packages...
"%VENV_PY%" -m pip install --upgrade pip --quiet
"%VENV_PY%" -m pip install platformio -r "%REQ_MEDIA%"
if !errorlevel! neq 0 (
    echo.
    echo [ERROR] Failed to install Python packages.
    echo Please check your internet connection or firewall/proxy settings.
    echo.
    pause
    exit /b 1
)

if not exist "%CH32V_DIR%" (
    echo [3/3] Installing CH32V003 PlatformIO platform...
    where git >nul 2>&1
    if !errorlevel! equ 0 (
        "%VENV%\Scripts\pio.exe" pkg install -g -p "https://github.com/Community-PIO-CH32V/platform-ch32v.git"
    ) else (
        "%VENV%\Scripts\pio.exe" pkg install -g -p "https://github.com/Community-PIO-CH32V/platform-ch32v/archive/refs/heads/main.zip"
    )
    if !errorlevel! neq 0 (
        echo [WARN] Could not install CH32V platform now; it will be downloaded on first build.
    )
) else (
    echo [3/3] CH32V003 PlatformIO platform is already installed.
)

set "RUN_PY=%VENV_PY%"
set "RUN_PYW=%VENV_PYW%"
echo.
echo Setup complete! Launching GUI...

:launch
if "%CLI_MODE%"=="1" (
    chcp 65001 >nul 2>&1
    "%RUN_PY%" "%CLI%" %*
    exit /b !errorlevel!
)

:: Launch GUI silently via pythonw.exe and exit immediately so terminal window closes
if defined RUN_PYW (
    if exist "%RUN_PYW%" (
        start "" "%RUN_PYW%" "%GUI%" %*
    ) else (
        start "" %RUN_PYW% "%GUI%" %*
    )
) else (
    start "" /b %RUN_PY% "%GUI%" %*
)
exit /b 0
