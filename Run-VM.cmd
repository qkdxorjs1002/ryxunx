@echo off
setlocal
where.exe python.exe >nul 2>nul
if errorlevel 1 (
    py.exe -3 "%~dp0tools\run_wsl.py" %*
) else (
    python.exe "%~dp0tools\run_wsl.py" %*
)
set "status=%errorlevel%"
if "%~1"=="" pause
exit /b %status%
