@echo off
rem Sestavi a spusti KalashOS ve WSL
wsl -u root --cd "%~dp0." -- make run
if errorlevel 1 pause
