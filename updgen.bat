@echo off
rem Vyrobi podepsany balicek update\kalashos.upd pro prikaz UPDATE. Disku kalashos.img se nedotkne.
wsl -u root --cd "%~dp0." -- make update
if errorlevel 1 (
    echo.
    echo Balicek se nepodarilo vyrobit.
) else (
    echo.
    echo Hotovo: %~dp0update\kalashos.upd
    echo Nahrajte ho na adresu, kterou maji pocitace v SETTINGS.
)
pause
