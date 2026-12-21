@echo off
chcp 65001 >nul
setlocal
set "ROOT=%~dp0"
set "VCROOT=%ROOT%vcmi-1.7.5"
set "BIN=%VCROOT%\build\bin"
set "AGENT=%ROOT%agent"
set "USERDATA=%ROOT%userdata"
set "MSYS=%ROOT%tools\msys64\ucrt64\bin"

if not exist "%BIN%\VCMI_client.exe" (
    echo VCMI_client.exe not found: "%BIN%\VCMI_client.exe"
    pause
    exit /b 1
)

rem A rebuild can wipe build\bin\config, Mods and dirs.json. Without
rem filesystem.json the client crashes during initialization, so re-seed them.
if not exist "%BIN%\config\filesystem.json" (
    if not exist "%BIN%\config" mkdir "%BIN%\config"
    xcopy /E /I /Y /Q "%VCROOT%\config" "%BIN%\config" >nul
)
if not exist "%BIN%\Mods\vcmi\mod.json" (
    if not exist "%BIN%\Mods" mkdir "%BIN%\Mods"
    xcopy /E /I /Y /Q "%VCROOT%\Mods\vcmi" "%BIN%\Mods\vcmi" >nul
)
if not exist "%USERDATA%\Mods\vcmi\mod.json" (
    if not exist "%USERDATA%\Mods" mkdir "%USERDATA%\Mods"
    xcopy /E /I /Y /Q "%VCROOT%\Mods\vcmi" "%USERDATA%\Mods\vcmi" >nul
)
if not exist "%BIN%\config\dirs.json" (
    > "%BIN%\config\dirs.json" echo {
    >> "%BIN%\config\dirs.json" echo     "userConfigPath":  "%USERDATA:\=/%/config",
    >> "%BIN%\config\dirs.json" echo     "userDataPath":  "%USERDATA:\=/%",
    >> "%BIN%\config\dirs.json" echo     "userCachePath":  "%USERDATA:\=/%/cache"
    >> "%BIN%\config\dirs.json" echo }
)

rem Optional Heroes III data directory. Point either to the game root
rem (containing Data\Maps\Mp3) or directly to the Data folder.
set "H3PATH="
if exist "%ROOT%heroes3_path.txt" (
    for /f "usebackq eol=# tokens=* delims=" %%A in ("%ROOT%heroes3_path.txt") do (
        if not defined H3PATH set "H3PATH=%%A"
    )
)
if defined H3PATH (
    set "VCMI_HEROES3_PATH=%H3PATH%"
    echo Using Heroes III data: %H3PATH%
) else (
    echo WARNING: heroes3_path.txt has no path; VCMI will only use userdata\Data.
)

rem The game reads config from build\bin\config, which is a copy of the source config.
rem Sync widget layouts so edited UI JSON is actually loaded.
copy /Y "%VCROOT%\config\widgets\*.json" "%BIN%\config\widgets\" >nul 2>&1

rem The AI lord talks to the local agent service on 127.0.0.1:8787. Without it the
rem client logs "cannot reach agent service" and skips the turn (no silent downgrade).
rem Start the agent only if nothing is listening yet, so relaunching never stacks copies.
netstat -ano | findstr /c:":8787 " >nul 2>&1
if errorlevel 1 (
    echo Starting vcmilord agent service on 127.0.0.1:8787 ...
    start "vcmilord agent" /min cmd /c "cd /d ""%AGENT%"" && node src\run_agent_logged.mjs"
    timeout /t 3 /nobreak >nul
)

set "PATH=%MSYS%;%BIN%;%PATH%"
cd /d "%BIN%"
start "" "%BIN%\VCMI_client.exe" --nointro --disable-video
endlocal
