@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\sensors-elevate.ps1" uninstall
if errorlevel 1 pause
