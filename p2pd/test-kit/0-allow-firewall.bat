@echo off
rem GB P2P test - run once on EACH PC that runs p2pd.exe from this folder.
rem Adds Windows Firewall rules for this p2pd.exe: TCP 38492 (same Wi-Fi)
rem and UDP 41642 (direct internet path). Windows asks for admin rights (UAC).
cd /d "%~dp0"
echo Checking Windows Firewall for %~dp0p2pd.exe ...
p2pd.exe firewall check >nul
if %errorlevel%==0 (
  echo Already allowed. Nothing to do.
  goto done
)
echo Not allowed yet. Click "Yes" in the Windows admin prompt that opens now.
p2pd.exe firewall add
if errorlevel 1 (
  echo.
  echo FAILED. Right-click this file and choose "Run as administrator", or ask for help.
  goto done
)
:done
echo.
pause
