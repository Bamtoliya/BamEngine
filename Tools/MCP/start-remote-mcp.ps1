[CmdletBinding()]
param(
    [string]$BindHost = $env:BAM_MCP_HOST,
    [int]$Port = $(if ($env:BAM_MCP_PORT) { [int]$env:BAM_MCP_PORT } else { 0 }),
    [string]$HttpPath = $env:BAM_MCP_PATH,
    [string]$PublicUrl = $env:BAM_MCP_PUBLIC_URL,
    [string]$OAuthPassword = $env:BAM_MCP_OAUTH_PASSWORD,
    [string]$GoogleClientId = $env:BAM_MCP_GOOGLE_CLIENT_ID,
    [string]$GoogleClientSecret = $env:BAM_MCP_GOOGLE_CLIENT_SECRET,
    [string]$AllowedEmails = $env:BAM_MCP_ALLOWED_EMAILS,
    [string]$TunnelName = $env:BAM_MCP_TUNNEL_NAME,
    [switch]$StartTunnel,
    [switch]$Rebuild
)

$ErrorActionPreference = "Stop"
$McpRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$EntryJs = Join-Path $McpRoot "dist\src\index.js"
$LocalConfigPath = Join-Path $McpRoot ".env.local.json"

if (Test-Path $LocalConfigPath) {
    $cfg = Get-Content -Raw -Encoding UTF8 $LocalConfigPath | ConvertFrom-Json
    if (-not $BindHost -and $cfg.host) { $BindHost = [string]$cfg.host }
    if ($Port -eq 0 -and $cfg.port) { $Port = [int]$cfg.port }
    if (-not $HttpPath -and $cfg.httpPath) { $HttpPath = [string]$cfg.httpPath }
    if (-not $PublicUrl -and $cfg.publicUrl) { $PublicUrl = [string]$cfg.publicUrl }
    if (-not $OAuthPassword -and $cfg.oauthPassword) { $OAuthPassword = [string]$cfg.oauthPassword }
    if (-not $GoogleClientId -and $cfg.googleClientId) { $GoogleClientId = [string]$cfg.googleClientId }
    if (-not $GoogleClientSecret -and $cfg.googleClientSecret) { $GoogleClientSecret = [string]$cfg.googleClientSecret }
    if (-not $AllowedEmails -and $cfg.allowedEmails) {
        if ($cfg.allowedEmails -is [System.Array]) {
            $AllowedEmails = ($cfg.allowedEmails | ForEach-Object { [string]$_ }) -join ","
        } else {
            $AllowedEmails = [string]$cfg.allowedEmails
        }
    }
    if (-not $TunnelName -and $cfg.tunnelName) { $TunnelName = [string]$cfg.tunnelName }
    if (-not $StartTunnel -and $cfg.startTunnel -eq $true) { $StartTunnel = $true }
}

if ([string]::IsNullOrWhiteSpace($BindHost)) { $BindHost = "127.0.0.1" }
if ($Port -eq 0) { $Port = 3333 }
if ([string]::IsNullOrWhiteSpace($HttpPath)) { $HttpPath = "/mcp" }

if ($Rebuild -or -not (Test-Path $EntryJs)) {
    Write-Host "[bamengine-mcp] Building TypeScript..." -ForegroundColor Cyan
    Push-Location $McpRoot
    try {
        npm run build
        if ($LASTEXITCODE -ne 0) {
            throw "npm run build failed with exit code $LASTEXITCODE"
        }
    } finally {
        Pop-Location
    }
}

$useGoogleOAuth = -not [string]::IsNullOrWhiteSpace($GoogleClientId)
if ($useGoogleOAuth) {
    if ([string]::IsNullOrWhiteSpace($GoogleClientSecret) -or [string]::IsNullOrWhiteSpace($AllowedEmails)) {
        throw "Google OAuth mode requires googleClientId, googleClientSecret, and allowedEmails (via .env.local.json, env vars, or flags)."
    }
    $env:BAM_MCP_GOOGLE_CLIENT_ID = $GoogleClientId
    $env:BAM_MCP_GOOGLE_CLIENT_SECRET = $GoogleClientSecret
    $env:BAM_MCP_ALLOWED_EMAILS = $AllowedEmails
} elseif ([string]::IsNullOrWhiteSpace($OAuthPassword)) {
    $secure = Read-Host "Enter OAuth owner password (BAM_MCP_OAUTH_PASSWORD)" -AsSecureString
    $ptr = [System.Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    try {
        $OAuthPassword = [System.Runtime.InteropServices.Marshal]::PtrToStringBSTR($ptr)
    } finally {
        [System.Runtime.InteropServices.Marshal]::ZeroFreeBSTR($ptr)
    }
    if ([string]::IsNullOrWhiteSpace($OAuthPassword)) {
        throw "OAuth password cannot be empty."
    }
}

if (-not [string]::IsNullOrWhiteSpace($OAuthPassword)) {
    $env:BAM_MCP_OAUTH_PASSWORD = $OAuthPassword
}

if ($StartTunnel) {
    if ([string]::IsNullOrWhiteSpace($TunnelName)) {
        $TunnelName = Read-Host "Enter Cloudflare tunnel name (e.g. bam-mcp)"
    }
    if (-not [string]::IsNullOrWhiteSpace($TunnelName)) {
        $localTarget = "http://${BindHost}:${Port}"
        $cloudflared = Get-Command cloudflared -ErrorAction SilentlyContinue
        $cfExe = if ($cloudflared) { $cloudflared.Source } else {
            @(
                "C:\Program Files (x86)\cloudflared\cloudflared.exe",
                "C:\Program Files\cloudflared\cloudflared.exe"
            ) | Where-Object { Test-Path $_ } | Select-Object -First 1
        }
        if (-not $cfExe) {
            throw "cloudflared executable not found. Install via: winget install Cloudflare.cloudflared"
        }
        Write-Host "[bamengine-mcp] Starting Cloudflare Tunnel '$TunnelName' -> $localTarget" -ForegroundColor Cyan
        Start-Process -FilePath $cfExe -ArgumentList @("tunnel", "run", "--url", $localTarget, $TunnelName) | Out-Null
    }
}

$nodeArgs = @(
    $EntryJs,
    "--transport", "http",
    "--host", $BindHost,
    "--port", "$Port",
    "--http-path", $HttpPath,
    "--oauth"
)
if (-not [string]::IsNullOrWhiteSpace($PublicUrl)) {
    $nodeArgs += @("--public-url", $PublicUrl)
}

$modeText = if ($useGoogleOAuth) { "Google OAuth allowlist" } else { "password OAuth" }
Write-Host "[bamengine-mcp] Starting Streamable HTTP ($modeText) on http://${BindHost}:${Port}${HttpPath}" -ForegroundColor Green
if (-not [string]::IsNullOrWhiteSpace($PublicUrl)) {
    Write-Host "[bamengine-mcp] Public URL: $PublicUrl" -ForegroundColor DarkGray
}
& node @nodeArgs
