@echo off
rem Visible console launcher for the vcmilord agent service.
rem
rem Why a .cmd instead of a hidden process: the service prints its startup state and
rem every LLM round-trip to stderr. When it runs hidden there is no way to tell at a
rem glance whether it is alive, stuck, or already crashed.
setlocal
cd /d "%~dp0"

echo ============================================
echo  vcmilord agent service
echo  endpoint : http://127.0.0.1:8787/mcp
echo  log file : %~dp0service.log
echo ============================================
echo.

rem Keep a copy of everything on disk so a closed window does not lose the trace.
node src\server.mjs 2>&1 | powershell -NoProfile -Command "$input | Tee-Object -FilePath '%~dp0service.log' -Append"

echo.
echo ============================================
echo  service exited - press any key to close
echo ============================================
pause >nul
