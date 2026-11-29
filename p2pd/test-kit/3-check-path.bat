@echo off
rem GB P2P test - shows how this PC reaches the other one. Run any time while
rem 1-start-receiver.bat's engine is running.
cd /d "%~dp0"
p2pd.exe ping gb-pc1 -c 10 -data "%~dp0data"
echo.
p2pd.exe status -data "%~dp0data" | findstr /b /c:"internet:" /c:"this PC:" /c:"endpoints:" /c:"peer " /c:"warning:"
echo.
echo DIRECT = good (full upload speed).  RELAY = slow; send p2pd.log and this
echo screen to the developer.
pause
