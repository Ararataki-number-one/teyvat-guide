@echo off
setlocal DisableDelayedExpansion
chcp 65001 >nul
pushd "%~dp0" || goto :failed
if not exist "%~dp0TeyvatGuide.exe" goto :missing
if not exist "%~dp0demo\series.json" goto :missing
start "" "%~dp0TeyvatGuide.exe" --demo
if errorlevel 1 goto :missing
popd
exit /b 0
:missing
popd
:failed
echo Extract the complete Win64 ZIP, including TeyvatGuide.exe and demo.
if exist "%~dp0learner\startup_help.txt" type "%~dp0learner\startup_help.txt"
pause
exit /b 1
