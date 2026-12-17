@echo off
chcp 65001 >nul
title Transbik
cd /d "%~dp0"
rem Свой Python в папке программы; при первом запуске он распаковывается из python.zip
if not exist "python\python.exe" if exist "python.zip" (
  echo Первый запуск: распаковываю Python, это займёт около минуты...
  tar -xf "python.zip" -C "%~dp0." && del "python.zip"
)
set "PY=%~dp0python\python.exe"
if not exist "%PY%" (
  echo Не найден Python для Transbik.
  echo В папке программы должна быть папка python или файл python.zip.
  pause
  exit /b 1
)
"%PY%" "%~dp0app\transbik.py"
if errorlevel 1 pause
