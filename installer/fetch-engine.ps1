<#
Downloads the downloader's helper programs for the installer into
.cache\engine-dist (official sources, SHA-256 checked):
  yt-dlp.exe              github.com/yt-dlp/yt-dlp (SHA2-256SUMS)
  deno.exe                github.com/denoland/deno (.sha256sum) - yt-dlp needs it for YouTube
  ffmpeg.exe, ffprobe.exe gyan.dev release essentials (.sha256)
The app keeps them current by itself afterwards (gb_dl_engine.cpp), so
update zips do not carry them.

  powershell -ExecutionPolicy Bypass -File installer\fetch-engine.ps1
#>
param([string]$Out = (Join-Path $PSScriptRoot '..\.cache\engine-dist'))
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$work = Join-Path $Out '.work'
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work | Out-Null

function Get-Expected([string]$sumsUrl, [string]$name) {
  $text = (Invoke-WebRequest -UseBasicParsing -Uri $sumsUrl).Content
  if ($text -is [byte[]]) { $text = [Text.Encoding]::UTF8.GetString($text) }
  foreach ($line in ($text -split "`n")) {
    if ($name -and -not $line.Trim().EndsWith($name)) { continue }
    if ($line -match '\b([0-9a-fA-F]{64})\b') { return $Matches[1].ToLowerInvariant() }
  }
  throw "No checksum in $sumsUrl"
}

function Get-Checked([string]$url, [string]$sumsUrl, [string]$name, [string]$file) {
  $expected = Get-Expected $sumsUrl $name
  Write-Host "Downloading $url"
  Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $file
  $actual = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
  if ($actual -ne $expected) { throw "Checksum mismatch for $url" }
}

$yt = Join-Path $work 'yt-dlp.exe'
Get-Checked 'https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe' `
  'https://github.com/yt-dlp/yt-dlp/releases/latest/download/SHA2-256SUMS' 'yt-dlp.exe' $yt
Copy-Item $yt $Out -Force

$denoZip = Join-Path $work 'deno.zip'
Get-Checked 'https://github.com/denoland/deno/releases/latest/download/deno-x86_64-pc-windows-msvc.zip' `
  'https://github.com/denoland/deno/releases/latest/download/deno-x86_64-pc-windows-msvc.zip.sha256sum' '' $denoZip
Expand-Archive -LiteralPath $denoZip -DestinationPath (Join-Path $work 'deno') -Force
Copy-Item (Get-ChildItem (Join-Path $work 'deno') -Recurse -Filter deno.exe | Select-Object -First 1).FullName $Out -Force

$ffZip = Join-Path $work 'ffmpeg.zip'
Get-Checked 'https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip' `
  'https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip.sha256' '' $ffZip
Expand-Archive -LiteralPath $ffZip -DestinationPath (Join-Path $work 'ffmpeg') -Force
foreach ($exe in 'ffmpeg.exe', 'ffprobe.exe') {
  Copy-Item (Get-ChildItem (Join-Path $work 'ffmpeg') -Recurse -Filter $exe | Select-Object -First 1).FullName $Out -Force
}
Remove-Item $work -Recurse -Force
Get-ChildItem $Out | Format-Table Name, Length
