[CmdletBinding()]
param(
    [string]$BindHost = $(if ($env:BAM_MCP_HOST) { $env:BAM_MCP_HOST } else { "127.0.0.1" }),
    [int]$Port = $(if ($env:BAM_MCP_PORT) { [int]$env:BAM_MCP_PORT } else { 3333 }),
    [string]$HttpPath = $(if ($env:BAM_MCP_PATH) { $env:BAM_MCP_PATH } else { "/mcp" }),
    [string]$PublicUrl = $env:BAM_MCP_PUBLIC_URL,
    [string]$OAuthPassword = $env:BAM_MCP_OAUTH_PASSWORD,
    [string]$TunnelName = $env:BAM_MCP_TUNNEL_NAME,
    [switch]$StartTunnel,
    [switch]$Rebuild
)

$ErrorActionPreference = "Stop"
$McpRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$EntryJs = Join-Path $McpRoot "dist\src\index.js"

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

if ([string]::IsNullOrWhiteSpace($OAuthPassword)) {
    $secure = Read-Host "Enter OAuth owner password (BAM_MCP_OAUTH_PASSWORD)" -AsSecureString
    $ptr = [System.Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    try {
        $OAuthPassword = [System.Runtime.InteropServices.Marshal]::PtrToStringBSTR($ptr)
    } finally {
        [System.Runtime.InteropServices.Marshal]::ZeroFreeBSTR($ptr)
    }
}

if ([string]::IsNullOrWhiteSpace($OAuthPassword)) {
    throw "OAuth password cannot be empty."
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

$env:BAM_MCP_OAUTH_PASSWORD = $OAuthPassword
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

Write-Host "[bamengine-mcp] Starting Streamable HTTP + OAuth server on http://${BindHost}:${Port}${HttpPath}" -ForegroundColor Green
if (-not [string]::IsNullOrWhiteSpace($PublicUrl)) {
    Write-Host "[bamengine-mcp] Public URL: $PublicUrl" -ForegroundColor DarkGray
}
& node @nodeArgs
