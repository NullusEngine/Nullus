@echo off
setlocal

rem The first argument is an SDK executable or command. Remaining arguments
rem are forwarded after Path/PATH normalization and isolated CLI state setup.
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0RunRepositoryDotnet.ps1" %*
exit /b %ERRORLEVEL%
