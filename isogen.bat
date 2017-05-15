@echo off
rem Vyrobi instalacni CD kalashos.iso (BIOS i UEFI). Disku kalashos.img se nedotkne.
wsl -u root --cd "%~dp0." -- make iso
if errorlevel 1 (
    echo.
    echo ISO se nepodarilo vyrobit.
) else (
    echo.
    echo Hotovo: %~dp0kalashos.iso
)
pause
