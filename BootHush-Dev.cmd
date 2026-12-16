@echo off
setlocal
where.exe pwsh.exe >nul 2>&1
if errorlevel 1 (
  powershell.exe -NoProfile -File "%~dp0BootHush-Dev.ps1" %*
) else (
  pwsh.exe -NoProfile -File "%~dp0BootHush-Dev.ps1" %*
)
set "rc=%errorlevel%"
if not "%rc%"=="0" if "%~1"=="" pause
exit /b %rc%
