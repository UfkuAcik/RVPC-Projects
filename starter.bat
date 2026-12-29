@echo off
setlocal EnableDelayedExpansion
chcp 65001 >nul 2>&1

set "ROOT=%~dp0"
set "VENV=%ROOT%.venv"
set "VENV_PY=%VENV%\Scripts\python.exe"
set "REQ_MEDIA=%ROOT%projects\04-media-player\pc_player\requirements.txt"
set "CH32V_DIR=%USERPROFILE%\.platformio\platforms\ch32v"
set "PIO_PENV=%USERPROFILE%\.platformio\penv\Scripts\pio.exe"

:: Fast path 1: dedicated .venv already has all required PC packages
if exist "%VENV_PY%" (
    "%VENV_PY%" -c "import PySide6, numpy, PIL, av, cv2" >nul 2>&1
    if !errorlevel! equ 0 (
        "%VENV_PY%" -c "import platformio" >nul 2>&1
        if !errorlevel! equ 0 (
            set "RUN_PY=%VENV_PY%"
            goto run
        )
        if exist "%PIO_PENV%" (
            set "RUN_PY=%VENV_PY%"
            goto run
        )
    )
)

:: Locate Python 3.9+ (PATH first, then Windows py launcher)
set "SYS_PY="
where python >nul 2>&1
if !errorlevel! equ 0 (
    python -c "import sys; raise SystemExit(0 if sys.version_info >= (3,9) else 1)" >nul 2>&1
    if !errorlevel! equ 0 set "SYS_PY=python"
)
if not defined SYS_PY (
    where py >nul 2>&1
    if !errorlevel! equ 0 (
        py -3 -c "import sys; raise SystemExit(0 if sys.version_info >= (3,9) else 1)" >nul 2>&1
        if !errorlevel! equ 0 set "SYS_PY=py -3"
    )
)
if not defined SYS_PY (
    echo [ERROR] Python 3.9 veya uzeri bulunamadi.
    echo Lutfen https://www.python.org/downloads/ adresinden Python kurun
    echo ^(Kurulumda "Add python.exe to PATH" kutusunu isaretleyin.^).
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
        goto run
    )
    if exist "%PIO_PENV%" (
        set "RUN_PY=%SYS_PY%"
        goto run
    )
    where pio >nul 2>&1
    if !errorlevel! equ 0 (
        set "RUN_PY=%SYS_PY%"
        goto run
    )
)

:: First-time automatic PC package setup into isolated .venv
echo ============================================================================
echo   RVPC-Projects Starter - Ilk Kurulum
echo   Gerekli PC paketleri kuruluyor (PlatformIO, PySide6, numpy, PyAV, OpenCV)...
echo   (Bu islem sadece ilk calistirmada yapilir, yaklasik 1-2 dakika surer.)
echo ============================================================================
echo.

if not exist "%VENV_PY%" (
    echo [1/3] Sanal ortam olusturuluyor ^(.venv^)...
    %SYS_PY% -m venv "%VENV%"
    if !errorlevel! neq 0 (
        echo [ERROR] Sanal ortam olusturulamadi: "%VENV%"
        pause
        exit /b 1
    )
) else (
    echo [1/3] Mevcut .venv kullaniliyor.
)

echo [2/3] PlatformIO ve Medya Oynatici PC paketleri kuruluyor...
"%VENV_PY%" -m pip install --upgrade pip --quiet
"%VENV_PY%" -m pip install platformio -r "%REQ_MEDIA%"
if !errorlevel! neq 0 (
    echo.
    echo [ERROR] Python paketleri kurulamadi.
    echo Internet baglantinizi veya firewall/proxy ayarlarinizi kontrol edin.
    echo.
    pause
    exit /b 1
)

if not exist "%CH32V_DIR%" (
    echo [3/3] CH32V003 PlatformIO platformu kuruluyor...
    where git >nul 2>&1
    if !errorlevel! equ 0 (
        "%VENV%\Scripts\pio.exe" pkg install -g -p "https://github.com/Community-PIO-CH32V/platform-ch32v.git"
    ) else (
        "%VENV%\Scripts\pio.exe" pkg install -g -p "https://github.com/Community-PIO-CH32V/platform-ch32v/archive/refs/heads/main.zip"
    )
    if !errorlevel! neq 0 (
        echo [WARN] CH32V platformu simdi kurulamadi; ilk derlemede indirilecek.
    )
) else (
    echo [3/3] CH32V003 PlatformIO platformu zaten kurulu.
)

set "RUN_PY=%VENV_PY%"
echo.
echo Kurulum tamamlandi!

:run
"%RUN_PY%" "%ROOT%tools\starter.py" %*
set "EXIT_CODE=!errorlevel!"
if !EXIT_CODE! neq 0 (
    echo.
    echo [INFO] Starter cikis kodu: !EXIT_CODE!
)
exit /b !EXIT_CODE!
