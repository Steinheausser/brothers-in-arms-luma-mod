@echo off
title Install Brothers in Arms - Modern Controls + Tutorial Fixes
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-ModernControls.ps1" %*
echo.
pause
