@echo off
chcp 65001 >nul
cd /d "%~dp0"

set "PY=C:\Users\Lenovo\.workbuddy\binaries\python\versions\3.14.3\python.exe"
if not exist "%PY%" set "PY=python"

echo 正在打包，请稍候...
"%PY%" -m PyInstaller --noconfirm --clean --onefile --windowed ^
    --name "调角器串口助手" ^
    --exclude-module numpy --exclude-module PIL --exclude-module matplotlib ^
    app.py

if errorlevel 1 (
    echo 打包失败
    pause
    exit /b 1
)

echo.
echo 打包完成: %~dp0dist\调角器串口助手.exe
pause
