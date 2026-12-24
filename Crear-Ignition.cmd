@echo off
cd /d "%~dp0"
powershell.exe -NoProfile -File "%~dp0physics\verify.ps1" -CD
if errorlevel 1 (
    echo No se pudo crear Ignition.gba. Comprueba los BIN, el CUE y la instalacion.
    pause
    exit /b 1
)
pause
