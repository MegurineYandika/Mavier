@echo off
setlocal
cd /d "%~dp0"
if not exist "py-engine\.venv\Scripts\python.exe" (
    echo [ERROR] Python 3.10 virtual environment not found at py-engine\.venv
    pause
    exit /b 1
)

echo [Mavier WebUI] Starting FastAPI backend on http://127.0.0.1:8765 ...
start "Mavier FastAPI Backend" cmd /k "cd /d "%~dp0webui\server" && "%~dp0py-engine\.venv\Scripts\python.exe" -m uvicorn server:app --host 127.0.0.1 --port 8765"

echo [Mavier WebUI] Starting Vite frontend on http://localhost:5173 ...
start "Mavier Vite Frontend" cmd /k "cd /d "%~dp0webui\client" && npm run dev -- --port 5173"

timeout /t 3 /nobreak >nul
start "" "http://localhost:5173"
endlocal
