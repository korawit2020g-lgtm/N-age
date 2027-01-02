<#
.SYNOPSIS
  Packages the standalone N-Age 64-bit client folder, builds a SHA-256 manifest.json
  for Auto-Patcher verification, and produces a ready-to-distribute ZIP archive.
#>
[CmdletBinding()]
param(
    [string]$ClientExe = 'C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit-client\build\x64-Release\nage64_client.exe',
    [string]$IniTemplate = 'C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit-client\nage64.ini.example',
    [string]$ReadmeFile = 'C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit-client\README-PLAY-TH.md',
    [string]$OutDir = 'C:\Nage9-Release',
    [string]$Version = '0.2.0',
    [string]$ServerHost = '127.0.0.10',
    [string]$DefaultAssetDir = 'C:\Nage9-Test64'
)
$ErrorActionPreference = 'Stop'

if (-not (Test-Path $ClientExe)) { throw "Client binary not found: $ClientExe" }
$stage = Join-Path $OutDir ("N-Age64-v{0}" -f $Version)
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stage | Out-Null

Copy-Item -Force $ClientExe (Join-Path $stage 'N-Age64.exe')
if (Test-Path $ReadmeFile) { Copy-Item -Force $ReadmeFile (Join-Path $stage 'README-PLAY-TH.md') }
$patcherSrc = Join-Path $PSScriptRoot 'Update-Nage64Client.ps1'
if (Test-Path $patcherSrc) { Copy-Item -Force $patcherSrc (Join-Path $stage 'Update-Nage64Client.ps1') }
$lanEx = Join-Path (Split-Path -Parent $IniTemplate) 'nage64.lan.ini.example'
if (Test-Path $lanEx) { Copy-Item -Force $lanEx (Join-Path $stage 'nage64.lan.ini.example') }

$iniOut = Join-Path $stage 'nage64.ini'
(Get-Content $IniTemplate) `
    -replace '^server_host=.*', "server_host=$ServerHost" `
    -replace '^asset_dir=.*', "asset_dir=$DefaultAssetDir" |
    Set-Content -Path $iniOut -Encoding ascii

# Build SHA-256 manifest.json for auto-patcher verification.
$files = @()
Get-ChildItem -Path $stage -File | Sort-Object Name | ForEach-Object {
    $hash = (Get-FileHash -Path $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $files += [ordered]@{
        path   = $_.Name
        size   = $_.Length
        sha256 = $hash
    }
}
$manifest = [ordered]@{
    product = 'N-Age64'
    version = $Version
    built   = (Get-Date -Format 'o')
    files   = $files
}
$manifestPath = Join-Path $stage 'manifest.json'
$manifest | ConvertTo-Json -Depth 4 | Set-Content -Path $manifestPath -Encoding utf8

$zipPath = Join-Path $OutDir ("N-Age64-v{0}.zip" -f $Version)
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zipPath -CompressionLevel Optimal

$zipKb = [math]::Round((Get-Item $zipPath).Length / 1KB, 1)
Write-Host "[PACKAGE] PASS version=$Version stage=$stage zip=$zipPath (${zipKb}KB) files=$($files.Count)"
