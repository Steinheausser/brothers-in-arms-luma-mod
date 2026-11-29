@echo off
title Uninstall Brothers in Arms - Modern Controls (Restore Backup)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-ModernControls.ps1" -Uninstall %*
echo.
pause
