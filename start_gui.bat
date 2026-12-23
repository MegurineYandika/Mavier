@echo off
setlocal
cd /d "%~dp0"
if not exist "py-engine\.venv\Scripts\python.exe" (
    echo [ERROR] Python 3.10 virtual environment not found at py-engine\.venv
    pause
    exit /b 1
)
start "" /b "py-engine\.venv\Scripts\pythonw.exe" "gui-desktop\app.py"
endlocal
