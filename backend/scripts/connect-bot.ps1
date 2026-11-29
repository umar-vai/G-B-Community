<#
Connects the login bot (@GnBfeedBot) to the GB backend. Run it yourself:
the bot token is typed here and goes only to Cloudflare and Telegram.

  powershell -ExecutionPolicy Bypass -File backend\scripts\connect-bot.ps1

What it does:
  1. Stores the token as the Worker secret TG_BOT_TOKEN (wrangler secret put).
  2. Tells Telegram to send the bot's messages to the Worker
     (setWebhook with the secret from D:\GB\.keys\tg-webhook-secret.txt).
  3. Prints getWebhookInfo so you can see it worked.
#>
param(
  [string]$WebhookSecretFile = 'D:\GB\.keys\tg-webhook-secret.txt',
  [string]$WorkerUrl = 'https://gb-api.muhammadabdullahfahad5.workers.dev'
)
$ErrorActionPreference = 'Stop'
$backend = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)

$secure = Read-Host 'Paste the bot token from @BotFather' -AsSecureString
$token = [Runtime.InteropServices.Marshal]::PtrToStringBSTR(
  [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure))
if ($token -notmatch '^\d+:[A-Za-z0-9_-]{30,}$') { throw 'That does not look like a bot token.' }
$secret = (Get-Content -LiteralPath $WebhookSecretFile -Raw).Trim()

$env:CLOUDFLARE_ACCOUNT_ID = '1fdb3252722874771d6dc733d7cd6cb4'
$env:npm_config_cache = 'D:\GB\.cache\npm'
Push-Location $backend
try {
  $token | npx wrangler secret put TG_BOT_TOKEN
  if ($LASTEXITCODE -ne 0) { throw 'wrangler secret put failed' }
} finally { Pop-Location }

$body = @{
  url = "$WorkerUrl/v1/tg/webhook"
  secret_token = $secret
  allowed_updates = @('message', 'my_chat_member', 'channel_post')
  drop_pending_updates = $true
} | ConvertTo-Json
$r = Invoke-RestMethod -Method Post -Uri "https://api.telegram.org/bot$token/setWebhook" -ContentType 'application/json' -Body $body
Write-Host "setWebhook: $($r.description)"
$info = Invoke-RestMethod -Uri "https://api.telegram.org/bot$token/getWebhookInfo"
$info.result | Select-Object url, pending_update_count, last_error_message | Format-List
$me = Invoke-RestMethod -Uri "https://api.telegram.org/bot$token/getMe"
Write-Host "Bot: @$($me.result.username)"
if ($me.result.username -ne 'GnBfeedBot') {
  Write-Warning "The backend expects @GnBfeedBot. Change BOT_USERNAME in backend\wrangler.jsonc and redeploy if you use another bot."
}
