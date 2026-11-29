<#
Publishes a build as an in-app update and as the website's download.
Normally run by .github/workflows/desktop.yml; kVersion in
desktop/Telegram/SourceFiles/gb/gb_version.h decides whether there is
anything new to publish.

The script packs Telegram.exe, engine\p2pd.exe and modules\ into a zip,
uploads it to R2 (bucket gb-media, key dl/win64/gb-<version>.zip), uploads
the installer, signs a manifest with the Ed25519 key and uploads it last as
updates/win64-<channel>.json. Every running app with a lower kVersion then
downloads the zip in the background and shows "Update GB".

Needs CLOUDFLARE_API_TOKEN (or a wrangler login). The signing key must never
be committed or shared. If it is lost, ship a build with a new public key by
hand.
#>
param(
  [string]$Notes = '',
  [string]$Channel = 'beta',
  [string]$BuildDir = (Join-Path $PSScriptRoot '..\dist'),
  [string]$Installer = '',
  [string]$VersionHeader = (Join-Path $PSScriptRoot '..\desktop\Telegram\SourceFiles\gb\gb_version.h'),
  [Parameter(Mandatory)][string]$Key,
  [string]$Work = (Join-Path $PSScriptRoot '..\.cache\publish'),
  [int]$VersionOverride = 0,  # testing only: announce another build number
  [switch]$DryRun
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$backend = Join-Path (Split-Path -Parent $here) 'backend'

$header = Get-Content -LiteralPath $VersionHeader -Raw
if ($header -notmatch 'kVersion = (\d+);') { throw "kVersion not found in $VersionHeader" }
$version = [int]$Matches[1]
if ($header -notmatch 'kVersionString = "([^"]+)"') { throw 'kVersionString not found' }
$versionString = $Matches[1]
if ($VersionOverride -gt 0) { Write-Warning "Announcing build $VersionOverride instead of $version (test)"; $version = $VersionOverride }
Write-Host "Publishing GB $versionString (build $version) to channel '$Channel'"

$exe = Join-Path $BuildDir 'Telegram.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw "No build at $exe" }
$age = (Get-Date) - (Get-Item -LiteralPath $exe).LastWriteTime
if ($age.TotalHours -gt 12) { Write-Warning "Telegram.exe is $([int]$age.TotalHours) hours old. Did you rebuild after raising kVersion?" }
if (-not (Test-Path -LiteralPath $Key)) { throw "Signing key missing: $Key" }

New-Item -ItemType Directory -Force -Path $Work | Out-Null
$stage = Join-Path $Work 'stage'
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stage | Out-Null
Copy-Item -LiteralPath $exe -Destination $stage
$modules = Join-Path $BuildDir 'modules'
if (Test-Path -LiteralPath $modules) { Copy-Item -LiteralPath $modules -Destination $stage -Recurse }
# Only our own engine goes into updates. yt-dlp, deno and ffmpeg come with
# the installer and the app keeps them current itself (gb_dl_engine.cpp).
$p2pd = Join-Path $BuildDir 'engine\p2pd.exe'
if (Test-Path -LiteralPath $p2pd) {
  New-Item -ItemType Directory -Force -Path (Join-Path $stage 'engine') | Out-Null
  Copy-Item -LiteralPath $p2pd -Destination (Join-Path $stage 'engine')
}
$zipName = "gb-$version.zip"
$zip = Join-Path $Work $zipName
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal
$size = (Get-Item -LiteralPath $zip).Length
$sha = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host ("Package: {0} ({1:N1} MB) sha256 {2}" -f $zip, ($size / 1MB), $sha)
if ($size -gt 300MB) { throw 'Package is over 300 MB, too big for wrangler r2 object put. Use a Release build.' }

$payload = [ordered]@{
  platform = 'win64'
  channel = $Channel
  version = $version
  version_string = $versionString
  url = "/dl/win64/$zipName"
  size = $size
  sha256 = $sha
  notes = $Notes
  published_at = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
}
$payloadPath = Join-Path $Work 'payload.json'
[IO.File]::WriteAllText($payloadPath, ($payload | ConvertTo-Json -Compress), (New-Object Text.UTF8Encoding $false))
$manifest = Join-Path $Work "win64-$Channel.json"
node (Join-Path $here 'sign-manifest.mjs') $payloadPath $Key $manifest
if ($LASTEXITCODE -ne 0) { throw 'Signing failed' }

# Installed apps only accept the key compiled into them.
$updates = Get-Content -LiteralPath (Join-Path (Split-Path -Parent $VersionHeader) 'updates\gb_updates.cpp') -Raw
if ($updates -notmatch '"([0-9a-f]{64})"') { throw 'Public key not found in gb_updates.cpp' }
$expectedKey = $Matches[1]
$derive = "const c=require('crypto'),f=require('fs');process.stdout.write(c.createPublicKey(c.createPrivateKey(f.readFileSync(process.argv[1]))).export({type:'spki',format:'der'}).subarray(-32).toString('hex'))"
$actualKey = node -e $derive $Key
if ($actualKey -ne $expectedKey) { throw 'The signing key does not match the public key in the app' }

if ($DryRun) { Write-Host "Dry run: not uploading. Files in $Work"; exit 0 }

$env:CLOUDFLARE_ACCOUNT_ID = '1fdb3252722874771d6dc733d7cd6cb4'
Push-Location $backend
try {
  for ($i = 1; $i -le 3; $i++) {
    npx wrangler r2 object put "gb-media/dl/win64/$zipName" --file $zip --content-type application/zip --remote
    if ($LASTEXITCODE -eq 0) { break }
  }
  if ($LASTEXITCODE -ne 0) { throw 'Zip upload failed' }
  # The installer and zip go up before the manifest.
  if ($Installer) {
    for ($i = 1; $i -le 3; $i++) {
      npx wrangler r2 object put 'gb-media/dl/GB-Setup.exe' --file $Installer --content-type application/octet-stream --remote
      if ($LASTEXITCODE -eq 0) { break }
    }
    if ($LASTEXITCODE -ne 0) { throw 'Installer upload failed' }
  }
  # The manifest goes last, so nobody is offered a zip that is not there yet.
  for ($i = 1; $i -le 3; $i++) {
    npx wrangler r2 object put "gb-media/updates/win64-$Channel.json" --file $manifest --content-type application/json --remote
    if ($LASTEXITCODE -eq 0) { break }
  }
  if ($LASTEXITCODE -ne 0) { throw 'Manifest upload failed' }
} finally { Pop-Location }

$base = 'https://gb-api.muhammadabdullahfahad5.workers.dev'
Write-Host "Published. Manifest: $base/v1/app/latest?channel=$Channel"
Write-Host "Direct download for new testers: $base/dl/win64/$zipName"
