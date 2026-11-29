<#
Builds GB-Setup-<version>.exe with Inno Setup 6 (ISCC.exe).
  1. fetch-engine.ps1 puts yt-dlp, deno and ffmpeg in .cache\engine-dist
     (skipped when they are already there; pass -RefreshEngine to update).
  2. ISCC compiles gb-setup.iss with the version from gb_version.h.
Output: .cache\installer\GB-Setup-<version>.exe

  powershell -ExecutionPolicy Bypass -File installer\build-installer.ps1
#>
param(
  [string]$BuildDir = (Join-Path $PSScriptRoot '..\dist'),
  [string]$EngineDir = (Join-Path $PSScriptRoot '..\.cache\engine-dist'),
  [string]$OutDir = (Join-Path $PSScriptRoot '..\.cache\installer'),
  [string]$VersionHeader = (Join-Path $PSScriptRoot '..\desktop\Telegram\SourceFiles\gb\gb_version.h'),
  [switch]$RefreshEngine,
  [string]$Compiler
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$header = Get-Content -LiteralPath $VersionHeader -Raw
if ($header -notmatch 'kVersionString = "([^"]+)"') { throw 'kVersionString not found' }
$version = $Matches[1]
if (-not (Test-Path -LiteralPath (Join-Path $BuildDir 'Telegram.exe'))) {
  throw "Build Telegram.exe in $BuildDir first."
}
# ISCC resolves relative paths against the script's folder, so pass full ones.
$BuildDir = (Resolve-Path -LiteralPath $BuildDir).Path
New-Item -ItemType Directory -Force -Path $EngineDir, $OutDir | Out-Null
$EngineDir = (Resolve-Path -LiteralPath $EngineDir).Path
$OutDir = (Resolve-Path -LiteralPath $OutDir).Path
$need = 'yt-dlp.exe', 'deno.exe', 'ffmpeg.exe', 'ffprobe.exe'
if ($RefreshEngine -or ($need | Where-Object { -not (Test-Path (Join-Path $EngineDir $_)) })) {
  & (Join-Path $here 'fetch-engine.ps1') -Out $EngineDir
}
$iscc = @(
  $Compiler,
  "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
  "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
  "$env:ProgramFiles\Inno Setup 6\ISCC.exe"
) | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
if (-not $iscc) { throw 'Inno Setup 6 is not installed (winget install JRSoftware.InnoSetup).' }
& $iscc "/DBuildDir=$BuildDir" "/DEngineDir=$EngineDir" "/DOutDir=$OutDir" "/DAppVersion=$version" (Join-Path $here 'gb-setup.iss')
if ($LASTEXITCODE -ne 0) { throw "ISCC failed ($LASTEXITCODE)" }
Get-ChildItem $OutDir -Filter "GB-Setup-$version.exe"
