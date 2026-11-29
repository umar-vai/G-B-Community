@echo off
rem GB P2P test - run on the SECOND PC after 1-start-receiver.bat says "Ready".
cd /d "%~dp0"
echo Checking the path to gb-pc1 first (DIRECT is fast, RELAY is slow):
p2pd.exe ping gb-pc1 -c 10 -data "%~dp0data"
echo.
echo Paste the gb://transfer/... link you got from the first PC, then press Enter:
set /p INVITE=^>
echo.
echo Which folder should the file be saved in?
echo   Example:  I:\GB-received      (needs enough free space for the whole file)
echo   Press Enter to use: %~dp0received
set "SAVEDIR="
set /p SAVEDIR=Folder^>
if "%SAVEDIR%"=="" set "SAVEDIR=%~dp0received"
if not exist "%SAVEDIR%" mkdir "%SAVEDIR%"
echo.
for %%D in ("%SAVEDIR%") do set "DRV=%%~dD"
powershell -NoProfile -Command "$d = Get-PSDrive -Name '%DRV:~0,1%'; 'Free space on %DRV%: {0:N1} GB' -f ($d.Free / 1GB)"
echo.
p2pd.exe get -data "%~dp0data" -dir "%SAVEDIR%" "%INVITE%"
echo.
echo Network path used:
p2pd.exe status -data "%~dp0data" | findstr /b /c:"peer " /c:"this PC:" /c:"warning:"
echo.
echo SHA-256 of the received file (compare with the first PC's value):
for %%F in ("%SAVEDIR%\gb-test-5GB*.bin") do certutil -hashfile "%%F" SHA256 | findstr /v "hash CertUtil"
echo.
pause
