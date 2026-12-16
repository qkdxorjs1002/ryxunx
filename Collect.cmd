@echo off
setlocal
where.exe python.exe >nul 2>nul
if errorlevel 1 (
    py.exe -3 "%~dp0tools\collect.py" %*
) else (
    python.exe "%~dp0tools\collect.py" %*
)
set "status=%errorlevel%"
if "%~1"=="" pause
exit /b %status%
