<#
.SYNOPSIS
    Generates patches\manifest.json from every file placed inside patches\files\
    so Nage9-Launcher.exe automatically downloads & verifies changed client files over HTTPS.
.DESCRIPTION
    Workflow for releasing a client patch (no game/web restart required!):
      1. Copy ONLY the updated client files into <WebRoot>\patches\files\
         keeping the same relative folder layout (e.g. N-Age-Play.exe, MSGFILE.msg, item\item15.ntt).
      2. Run 7-Build-Patch-Manifest.cmd (this script).
      3. Players simply open Nage9-Launcher.exe — it automatically downloads only changed files!
#>
[CmdletBinding()]
param(
    [string]$WebRoot = (Split-Path -Parent $PSScriptRoot),
    [string]$PublicOrigin = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Support being run directly from WebRoot (e.g. C:\N-age\Web-Registration\scripts\ or WebRoot itself)
if (-not (Test-Path -LiteralPath (Join-Path $WebRoot 'settings.json'))) {
    if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'settings.json')) {
        $WebRoot = $PSScriptRoot
    }
}

$patchesDir = Join-Path $WebRoot 'patches'
$filesDir = Join-Path $patchesDir 'files'
$manifestPath = Join-Path $patchesDir 'manifest.json'
New-Item -ItemType Directory -Force -Path $filesDir | Out-Null

if ([string]::IsNullOrWhiteSpace($PublicOrigin)) {
    $settingsPath = Join-Path $WebRoot 'settings.json'
    if (Test-Path -LiteralPath $settingsPath) {
        $cfg = Get-Content -LiteralPath $settingsPath -Raw -Encoding UTF8 | ConvertFrom-Json
        $PublicOrigin = [string]$cfg.PublicOrigin
    }
}
$PublicOrigin = $PublicOrigin.TrimEnd('/')
if (-not [string]::IsNullOrWhiteSpace($PublicOrigin) -and -not $PublicOrigin.StartsWith('https://', [StringComparison]::OrdinalIgnoreCase)) {
    throw "PublicOrigin must use https:// (got: $PublicOrigin)"
}

$filesRootFull = (Resolve-Path -LiteralPath $filesDir).Path.TrimEnd('\')
$allFiles = @(Get-ChildItem -LiteralPath $filesRootFull -Recurse -File | Where-Object {
    $_.Name -notmatch '^(Thumbs\.db|desktop\.ini)$' -and
    $_.Name -notmatch '\.(bak|tmp)$'
} | Sort-Object FullName)

$entries = @()
$totalBytes = [int64]0
foreach ($f in $allFiles) {
    $relBack = $f.FullName.Substring($filesRootFull.Length).TrimStart('\')
    $relSlash = $relBack -replace '\\', '/'
    $encodedPath = ($relSlash -split '/' | ForEach-Object { [Uri]::EscapeDataString($_) }) -join '/'
    $sha = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $fileUrl = if ([string]::IsNullOrWhiteSpace($PublicOrigin)) { "/patch/files/$encodedPath" } else { "$PublicOrigin/patch/files/$encodedPath" }
    $entries += [ordered]@{
        path   = $relSlash
        sha256 = $sha
        size   = $f.Length
        url    = $fileUrl
    }
    $totalBytes += $f.Length
}

$version = (Get-Date).ToString('yyyy.MM.dd.HHmm')
$manifestObj = [ordered]@{
    version       = $version
    generatedUtc  = (Get-Date).ToUniversalTime().ToString('o')
    fileCount     = $entries.Count
    totalBytes    = $totalBytes
    files         = $entries
}

$json = $manifestObj | ConvertTo-Json -Depth 5
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText($manifestPath, $json, $utf8NoBom)

Write-Output "=== N-Age 9.0 Client Auto-Patch Manifest Built ==="
Write-Output "Version    : $version"
Write-Output "Manifest   : $manifestPath"
Write-Output "Public URL : $PublicOrigin/patch/manifest.json"
Write-Output ("Files      : {0} file(s), {1:N2} MB total" -f $entries.Count, ($totalBytes / 1MB))
Write-Output ''
if ($entries.Count -eq 0) {
    Write-Output 'NOTE: patches\files\ is currently empty (players will see "up to date").'
    Write-Output 'Drop updated client files into patches\files\ and re-run this command to publish a patch!'
} else {
    foreach ($e in $entries) {
        Write-Output ("  [OK] {0,-38} {1,10:N0} B  {2}..." -f $e.path, $e.size, $e.sha256.Substring(0, 12))
    }
    Write-Output ''
    Write-Output 'LIVE NOW! No service restart needed. Players will auto-download on next Launcher launch.'
}
