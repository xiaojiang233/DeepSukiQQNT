@echo off
chcp 65001 >nul
cd /d "%~dp0"
if not exist "%~dp0python\python.exe" (
  echo Bundled Python runtime is missing. Extract the complete ZIP again.
  pause
  exit /b 1
)
"%~dp0python\python.exe" "%~dp0run_trial.py"
pause
