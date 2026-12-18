@echo off
setlocal DisableDelayedExpansion
chcp 65001 >nul
pushd "%~dp0" || goto :badfolder
set "PYLAUNCHER_ALLOW_INSTALL="
set "PYLAUNCHER_ALWAYS_INSTALL="
set "PYTHONHOME="
set "PYTHONPATH="
set "PYTHONUTF8=1"
set "PYTHONNOUSERSITE=1"
if not exist "%~dp0launcher.py" goto :incomplete
if not exist "%~dp0runtime-python\python.exe" goto :system
if not exist "%~dp0runtime-python\pythonw.exe" goto :console
"%~dp0runtime-python\python.exe" -B -X utf8 -c "import tkinter" >nul 2>nul
if errorlevel 1 goto :system
start "" "%~dp0runtime-python\pythonw.exe" -B -X utf8 "%~dp0launcher.py"
if errorlevel 1 goto :failed
goto :ok
:console
"%~dp0runtime-python\python.exe" -B -X utf8 "%~dp0launcher.py"
if errorlevel 1 goto :failed
goto :ok
:system
set "PYTHONNOUSERSITE="
py.exe -3.11 -B -X utf8 -c "import tkinter" >nul 2>nul
if errorlevel 1 goto :tryPython
py.exe -3.11 -B -X utf8 "%~dp0launcher.py"
if errorlevel 1 goto :failed
goto :ok
:tryPython
python.exe -B -X utf8 -c "import sys, tkinter; sys.exit(sys.version_info[:2] < (3,11))" >nul 2>nul
if errorlevel 1 goto :missing
python.exe -B -X utf8 "%~dp0launcher.py"
if errorlevel 1 goto :failed
:ok
popd
exit /b 0
:missing
echo Python 3.11 with tkinter not found.
goto :failed
:incomplete
echo launcher.py is missing.
:failed
popd
:badfolder
echo Extract the whole Win64 ZIP to a local folder first.
if exist "%~dp0learner\startup_help.txt" type "%~dp0learner\startup_help.txt"
pause
exit /b 1
