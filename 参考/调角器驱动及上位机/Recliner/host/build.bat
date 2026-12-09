@echo off
chcp 65001 >nul
REM ============================================================
REM  调角器串口助手 —— 打包脚本（生成单个可直接运行的 .exe）
REM  依赖：PySide6-Essentials、pyserial、pyinstaller
REM  用法：双击运行 或 在 PowerShell 中执行 .\build.bat
REM ============================================================

set PY=C:\Users\Lenovo\AppData\Local\Python\bin\python.exe
set DIST=..\dist

echo [1/3] 清理旧构建...
if exist build rmdir /s /q build
if exist %DIST% rmdir /s /q %DIST%

echo [2/3] 正在打包（约 1-3 分钟）...
"%PY%" -m PyInstaller ^
  --noconfirm --clean --onefile --windowed ^
  --name 调角器串口助手 ^
  --icon app.ico ^
  --hidden-import serial.tools.list_ports ^
  --hidden-import PySide6.QtSvg ^
  --exclude-module PySide6.QtQml ^
  --exclude-module PySide6.QtQuick ^
  --exclude-module PySide6.QtMultimedia ^
  --exclude-module PySide6.QtCharts ^
  --exclude-module PySide6.QtDataVisualization ^
  --exclude-module PySide6.QtBluetooth ^
  --exclude-module PySide6.QtNfc ^
  --exclude-module PySide6.QtPositioning ^
  --exclude-module PySide6.QtSensors ^
  --exclude-module PySide6.QtSerialPort ^
  --exclude-module PySide6.QtSql ^
  --exclude-module PySide6.QtTest ^
  --exclude-module PySide6.QtWebSockets ^
  --exclude-module PySide6.QtDesigner ^
  --exclude-module PySide6.QtHelp ^
  --exclude-module tensorflow ^
  --distpath %DIST% ^
  main.py

echo [3/3] 完成：%DIST%\调角器串口助手.exe
pause
