<#
Gives GitHub Actions what it needs to publish builds. Run it yourself, once:

  powershell -ExecutionPolicy Bypass -File scripts\set-github-secrets.ps1

It reads the Telegram API credentials and the update signing key from the key
folder, asks for a Cloudflare API token, and stores all of them as encrypted
repository secrets with the GitHub CLI (gh). Nothing is printed or written to
the repository.

Cloudflare token: dash.cloudflare.com (account Muhammadabdullahfahad5) >
My Profile > API Tokens > Create Token > template "Edit Cloudflare Workers",
then add the permission  Account > D1 > Edit. Limit it to that account and to
the zone abdullahfahad.com.
#>
param(
  [string]$KeyDir = 'D:\GB\.keys',
  [string]$Repo = 'umar-vai/G-B-Community'
)
$ErrorActionPreference = 'Stop'

$api = @{}
foreach ($line in Get-Content -LiteralPath (Join-Path $KeyDir 'telegram-api.txt')) {
  if ($line -match '^\s*(TDESKTOP_API_ID|TDESKTOP_API_HASH)\s*=\s*(\S+)') { $api[$Matches[1]] = $Matches[2] }
}
if ($api.Count -ne 2) { throw 'telegram-api.txt must contain TDESKTOP_API_ID= and TDESKTOP_API_HASH=' }
$pem = [IO.File]::ReadAllText((Join-Path $KeyDir 'gb-update-ed25519.pem'))

function Set-RepoSecret([string]$name, [string]$value) {
  # Through stdin, so the value never shows up in the process list.
  $value | gh secret set $name --repo $Repo
  if ($LASTEXITCODE -ne 0) { throw "Could not set $name (is 'gh auth login' done?)" }
}

Set-RepoSecret 'TDESKTOP_API_ID' $api['TDESKTOP_API_ID']
Set-RepoSecret 'TDESKTOP_API_HASH' $api['TDESKTOP_API_HASH']
Set-RepoSecret 'GB_UPDATE_KEY' $pem

$secure = Read-Host 'Paste the Cloudflare API token (Enter to skip)' -AsSecureString
$token = [Runtime.InteropServices.Marshal]::PtrToStringAuto([Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure))
if ($token) {
  Set-RepoSecret 'CLOUDFLARE_API_TOKEN' $token.Trim()
} else {
  Write-Host 'Skipped CLOUDFLARE_API_TOKEN: builds will run but nothing is published or deployed.'
}
gh secret list --repo $Repo
