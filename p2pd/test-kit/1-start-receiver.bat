@echo off
rem GB P2P test - run this on the SECOND PC (the receiver).
rem Starts the GB transfer engine in its own window. Leave that window open.
cd /d "%~dp0"
if not exist data mkdir data
if not exist received mkdir received
p2pd.exe firewall check >nul
if not %errorlevel%==0 (
  echo Windows Firewall rules are missing: run 0-allow-firewall.bat first.
  pause
  exit /b 1
)
rem Kit folder holds the node state; if C: is full, copy this folder to another drive first.
rem -v writes detailed network logs (endpoints, direct/relay) to p2pd.log for debugging.
start "GB p2pd (leave open)" /min cmd /c "p2pd.exe serve -v -tailscale -hostname gb-pc2 -data "%~dp0data" -download-dir "%~dp0received" > "%~dp0p2pd.log" 2>&1"
echo Starting the engine (log: %~dp0p2pd.log) ...
echo.
set /a TRIES=0
:wait
timeout /t 3 /nobreak >nul
set /a TRIES+=1
p2pd.exe status -data "%~dp0data" 2>nul | findstr /b /c:"internet:" > "%TEMP%\gb-net.txt"
type "%TEMP%\gb-net.txt"
findstr /c:"connected" "%TEMP%\gb-net.txt" >nul && goto ready
findstr /c:"sign-in needed" "%TEMP%\gb-net.txt" >nul && (
  echo.
  echo  Open the https://login.tailscale.com/... link above in a browser and approve it
  echo  with the SAME Tailscale account as the other PC. If this is a friend's PC,
  echo  send the link on Telegram to the account owner: they open it and click Connect.
  echo.
)
if %TRIES% lss 200 goto wait
echo Gave up waiting. Look at p2pd.log.
pause
exit /b 1
:ready
echo.
echo Ready. Now run 2-receive-file.bat
echo.
pause
