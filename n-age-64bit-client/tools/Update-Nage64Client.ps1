<#
.SYNOPSIS
    N-Age 64-bit Client Auto-Patcher & Integrity Verifier (v1.0.0).
.DESCRIPTION
    Compares installed files in -InstallDir against a local folder, LAN share, or HTTP manifest.json,
    downloads only changed files, verifies SHA-256 checksums, and optionally launches N-Age64.exe.
#>
param(
    [string]$InstallDir = $PSScriptRoot,
    [string]$Source = '',
    [switch]$LaunchAfterUpdate,
    [switch]$CheckOnly
)

$ErrorActionPreference = 'Stop'

function Get-ManifestData([string]$Src) {
    if ($Src -match '^https?://') {
        $url = if ($Src.EndsWith('manifest.json')) { $Src } else { $Src.TrimEnd('/') + '/manifest.json' }
        $resp = Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 15
        return @{
            IsHttp = $true
            Base   = $url.Substring(0, $url.LastIndexOf('/'))
            Json   = ($resp.Content | ConvertFrom-Json)
        }
    }
    $mpath = if (Test-Path $Src -PathType Leaf) { $Src } else { Join-Path $Src 'manifest.json' }
    if (-not (Test-Path $mpath)) { throw "manifest.json not found at: $mpath" }
    return @{
        IsHttp = $false
        Base   = (Split-Path -Parent $mpath)
        Json   = (Get-Content -Raw -Path $mpath | ConvertFrom-Json)
    }
}

if ([string]::IsNullOrWhiteSpace($Source)) {
    $localManifest = Join-Path $InstallDir 'manifest.json'
    if (-not (Test-Path $localManifest)) {
        Write-Host "[PATCHER] No -Source specified and no local manifest.json in $InstallDir"
        exit 1
    }
    $Source = $localManifest
    $CheckOnly = $true
}

$m = Get-ManifestData $Source
$ver = $m.Json.version
Write-Host "[PATCHER] Target version=$ver source=$Source install=$InstallDir"

$updated = 0
$verified = 0
$mismatched = 0

foreach ($f in $m.Json.files) {
    $rel = if ($f.path) { [string]$f.path } else { [string]$f.name }
    if ([string]::IsNullOrWhiteSpace($rel)) { continue }
    $dst = Join-Path $InstallDir $rel
    $wantHash = ([string]$f.sha256).ToLowerInvariant()
    $curHash = if (Test-Path $dst) { (Get-FileHash -Algorithm SHA256 -Path $dst).Hash.ToLowerInvariant() } else { '' }
    if ($curHash -eq $wantHash) {
        $verified++
        continue
    }
    if ($CheckOnly) {
        Write-Host "[PATCHER] MISMATCH $rel (local=$($curHash.Substring(0, [Math]::Min(12, $curHash.Length))) want=$($wantHash.Substring(0, [Math]::Min(12, $wantHash.Length))))"
        $mismatched++
        continue
    }
    $tmp = "$dst.patchtmp"
    $parent = Split-Path -Parent $dst
    if ($parent -and -not (Test-Path $parent)) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
    if ($m.IsHttp) {
        $fileUrl = "$($m.Base)/$rel"
        Write-Host "[PATCHER] Downloading $fileUrl ..."
        Invoke-WebRequest -Uri $fileUrl -OutFile $tmp -UseBasicParsing -TimeoutSec 60
    } else {
        $srcFile = Join-Path $m.Base $rel
        if (-not (Test-Path $srcFile)) { throw "Missing patch source file: $srcFile" }
        Copy-Item -Path $srcFile -Destination $tmp -Force
    }
    $gotHash = (Get-FileHash -Algorithm SHA256 -Path $tmp).Hash.ToLowerInvariant()
    if ($gotHash -ne $wantHash) {
        Remove-Item -Path $tmp -Force -ErrorAction SilentlyContinue
        throw "SHA-256 verification failed for $rel (got=$gotHash want=$wantHash)"
    }
    Move-Item -Path $tmp -Destination $dst -Force
    Write-Host "[PATCHER] UPDATED $rel (sha256 OK)"
    $updated++
}

if (-not $CheckOnly) {
    $dstManifest = Join-Path $InstallDir 'manifest.json'
    if ($m.IsHttp) {
        ($m.Json | ConvertTo-Json -Depth 6) | Set-Content -Path $dstManifest -Encoding UTF8
    } else {
        $srcManifest = Join-Path $m.Base 'manifest.json'
        if ((Resolve-Path $srcManifest).Path -ne (Resolve-Path $dstManifest -ErrorAction SilentlyContinue)) {
            Copy-Item -Path $srcManifest -Destination $dstManifest -Force
        }
    }
}

Write-Host "[PATCHER] DONE version=$ver verified=$verified updated=$updated mismatched=$mismatched"
if ($CheckOnly -and $mismatched -gt 0) { exit 2 }

if ($LaunchAfterUpdate) {
    $exe = Join-Path $InstallDir 'N-Age64.exe'
    if (Test-Path $exe) { Start-Process -FilePath $exe -WorkingDirectory $InstallDir }
}
