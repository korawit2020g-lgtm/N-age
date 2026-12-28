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
    [string]$PublicOrigin = '',
    [string]$SigningKeyPath = '',
    [switch]$GenerateSigningKey
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Defensively strip stray quotes/trailing slash (e.g. batch "%~dp0" passes trailing \" to PowerShell)
$WebRoot = $WebRoot.Trim().Trim('"').TrimEnd('\', '/')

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

# Reject symbolic links / junctions on patches root and files root
foreach ($dirToCheck in @($patchesDir, $filesDir)) {
    $attrs = [IO.File]::GetAttributes($dirToCheck)
    if (($attrs -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw "Refusing to build patch manifest: symbolic link or junction detected at '$dirToCheck'."
    }
}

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

# Strict client-asset allowlist matching gm-tool\PatchPack.cs plus launcher/helper binaries & configs
$allowedAssetExtensions = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
foreach ($ext in @(
    '.mes', '.ntb', '.bin', '.bmp', '.eif', '.ntt', '.amb', '.wav', '.tga', '.mao', '.phy', '.sqb', '.hel',
    '.tbl', '.seq', '.ifl', '.fif', '.map', '.bif', '.imp', '.cub', '.mp3', '.msg', '.dob', '.efb',
    '.b', '.urs', '.dbs', '.dat', '.med', '.lst', '.ico', '.dll'
)) { [void]$allowedAssetExtensions.Add($ext) }

$allowedExactFiles = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
foreach ($name in @(
    'N-Age-Play.exe', 'N-Age-Play.normal-192.exe', 'Nage.exe',
    'Nage9-Launcher.exe',
    'Nage9-Register.exe',
    'Nage9-Offline-Shop.exe',
    'ijl11.dll', 'ijl11_orig.dll',
    'Wrongword.txt'
)) { [void]$allowedExactFiles.Add($name) }

$blockedExtensions = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
foreach ($ext in @(
    '.pfx', '.key', '.p12', '.pem', '.cer', '.crt', '.bak', '.tmp',
    '.ps1', '.psm1', '.psd1', '.cmd', '.bat', '.vbs', '.js', '.msi', '.sql', '.dpapi'
)) { [void]$blockedExtensions.Add($ext) }

$blockedFileNames = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
foreach ($name in @(
    'settings.json', 'GMToolConfig.json', 'nage.ini', 'NAge.opt',
    'Nage9-Launcher.json', 'Nage9-Register.json', 'Nage9-Offline-Shop.json',
    'DeviceInfo.txt', 'verification.txt', 'update.txt'
)) { [void]$blockedFileNames.Add($name) }

$privateFolders = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
foreach ($folder in @(
    'logs', 'log', 'config-backups', 'backups', 'secrets', 'source', 'reports', 'regdll',
    'server-template', 'server-setup', 'system_server', 'login_server', 'agent_server',
    'agent_server_board', 'board_server', '.git', '.vs', 'obj'
)) { [void]$privateFolders.Add($folder) }

$ignoredOsNoise = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
[void]$ignoredOsNoise.Add('Thumbs.db')
[void]$ignoredOsNoise.Add('desktop.ini')

# The game keeps map textures in these two folders; every other "source" folder stays blocked
$mapTextureExtensions = @('.bmp', '.tga', '.ntb', '.ntt')
function Test-MapTextureFolder([string]$RelSlash) { return $RelSlash -match '(?i)^map/(eif|obj)/source$' }

function Test-ReservedDeviceName([string]$Segment) {
    $trimmed = $Segment.TrimEnd(' ', '.')
    return ($trimmed -match '^(?i)(CON|PRN|AUX|NUL|COM[0-9\u00B9\u00B2\u00B3]|LPT[0-9\u00B9\u00B2\u00B3])(\..*)?$')
}

function Assert-SafeClientPatchFile([string]$RelSlash) {
    $segments = $RelSlash -split '/'
    $parent = if ($segments.Count -gt 1) { $segments[0..($segments.Count - 2)] -join '/' } else { '' }
    $isMapTexture = (Test-MapTextureFolder $parent) -and ($mapTextureExtensions -contains [IO.Path]::GetExtension($RelSlash))
    foreach ($seg in $segments) {
        if ([string]::IsNullOrEmpty($seg) -or $seg -eq '.' -or $seg -eq '..' -or $seg.Contains(':')) {
            throw "Blocked unsafe relative path in patches\files\: '$RelSlash'"
        }
        if (Test-ReservedDeviceName $seg) {
            throw "Blocked Windows reserved device name in patches\files\: '$RelSlash'"
        }
    }
    if ($segments.Count -gt 1 -and -not $isMapTexture) {
        for ($i = 0; $i -lt $segments.Count - 1; $i++) {
            if ($privateFolders.Contains($segments[$i])) {
                throw "Blocked private/server folder in patches\files\: '$RelSlash'"
            }
        }
    }

    $fileName = $segments[$segments.Count - 1]
    $ext = [IO.Path]::GetExtension($fileName)

    if ($blockedFileNames.Contains($fileName) -or
        $blockedExtensions.Contains($ext) -or
        $fileName -match '(?i)(password|credential|secret)') {
        throw "Blocked sensitive/disallowed file in patches\files\: '$RelSlash'"
    }

    if ($allowedExactFiles.Contains($fileName)) { return }
    if ($ext -ieq '.ini') {
        if ($RelSlash -match '(?i)^effect/[0-9]+\.ini$') { return }
        throw "Blocked disallowed .ini file in patches\files\: '$RelSlash' (only effect/<digits>.ini is allowed)"
    }
    if ($ext -ieq '.txt') {
        if ($fileName -match '(?i)^efp[0-9]+\.txt$') { return }
        throw "Blocked disallowed .txt file in patches\files\: '$RelSlash'"
    }
    if ($allowedAssetExtensions.Contains($ext)) { return }

    throw "Blocked file outside client asset allowlist in patches\files\: '$RelSlash'"
}

# Walk patches\files manually so reparse points (symlinks/junctions) are never traversed
$filesRootFull = (Resolve-Path -LiteralPath $filesDir).Path.TrimEnd('\')
$collectedFiles = New-Object System.Collections.Generic.List[IO.FileInfo]
$pendingDirs = New-Object System.Collections.Generic.Stack[string]
$pendingDirs.Push($filesRootFull)

while ($pendingDirs.Count -gt 0) {
    $currentDir = $pendingDirs.Pop()
    if (([IO.File]::GetAttributes($currentDir) -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw "Refusing to traverse symbolic link or junction: '$currentDir'"
    }
    foreach ($entryPath in [IO.Directory]::EnumerateFileSystemEntries($currentDir)) {
        $attrs = [IO.File]::GetAttributes($entryPath)
        if (($attrs -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "Blocked symbolic link or junction inside patches\files\: '$entryPath'"
        }
        if (($attrs -band [IO.FileAttributes]::Directory) -ne 0) {
            $dirName = [IO.Path]::GetFileName($entryPath)
            if (Test-ReservedDeviceName $dirName) {
                throw "Blocked Windows reserved device directory name: '$entryPath'"
            }
            $relDir = $entryPath.Substring($filesRootFull.Length).TrimStart('\') -replace '\\', '/'
            if ($privateFolders.Contains($dirName) -and $relDir -ne 'map/obj' -and -not (Test-MapTextureFolder $relDir)) {
                throw "Blocked private/server directory inside patches\files\: '$entryPath'"
            }
            $pendingDirs.Push($entryPath)
        } else {
            $fi = New-Object IO.FileInfo($entryPath)
            if ($ignoredOsNoise.Contains($fi.Name)) { continue }
            $collectedFiles.Add($fi)
        }
    }
}

$allFiles = @($collectedFiles | Sort-Object FullName)

$entries = @()
$totalBytes = [int64]0
foreach ($f in $allFiles) {
    $relBack = $f.FullName.Substring($filesRootFull.Length).TrimStart('\')
    $relSlash = $relBack -replace '\\', '/'
    Assert-SafeClientPatchFile $relSlash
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
$tempManifest = Join-Path $patchesDir ('.manifest-' + [Guid]::NewGuid().ToString('N') + '.tmp')
try {
    [IO.File]::WriteAllText($tempManifest, $json, $utf8NoBom)
    if (Test-Path -LiteralPath $manifestPath) {
        [IO.File]::Replace($tempManifest, $manifestPath, [NullString]::Value)
    } else {
        [IO.File]::Move($tempManifest, $manifestPath)
    }
} finally {
    if (Test-Path -LiteralPath $tempManifest) {
        Remove-Item -LiteralPath $tempManifest -Force -ErrorAction SilentlyContinue
    }
}

# Optional ECDSA P-256 signing (writes patches\manifest.sig using private key stored outside webroot)
$defaultKeyPath = Join-Path (Join-Path $WebRoot 'data') 'patch-signing-key.cng'
if ([string]::IsNullOrWhiteSpace($SigningKeyPath) -and (Test-Path -LiteralPath $defaultKeyPath)) {
    $SigningKeyPath = $defaultKeyPath
}
if ($GenerateSigningKey -and [string]::IsNullOrWhiteSpace($SigningKeyPath)) {
    $SigningKeyPath = $defaultKeyPath
}
if (-not [string]::IsNullOrWhiteSpace($SigningKeyPath)) {
    $keyDir = Split-Path -Parent $SigningKeyPath
    if (-not (Test-Path -LiteralPath $keyDir)) { New-Item -ItemType Directory -Force -Path $keyDir | Out-Null }
    $ecdsa = $null
    try {
        if (-not (Test-Path -LiteralPath $SigningKeyPath)) {
            if (-not $GenerateSigningKey) { throw "Signing key not found: $SigningKeyPath (pass -GenerateSigningKey to create one)" }
            $ecdsa = [System.Security.Cryptography.ECDsa]::Create([System.Security.Cryptography.ECCurve]::NamedCurves.nistP256)
            $privB64 = [Convert]::ToBase64String($ecdsa.ExportECPrivateKey())
            $pubB64  = [Convert]::ToBase64String($ecdsa.ExportSubjectPublicKeyInfo())
            [IO.File]::WriteAllText($SigningKeyPath, $privB64, $utf8NoBom)
            [IO.File]::WriteAllText(($SigningKeyPath + '.pub'), $pubB64, $utf8NoBom)
            Write-Output "[CREATED] ECDSA P-256 signing key: $SigningKeyPath"
            Write-Output "[PUBKEY]  Set PatchSigningPublicKey in Nage9-Launcher.json to: $pubB64"
        } else {
            $ecdsa = [System.Security.Cryptography.ECDsa]::Create()
            $privBytes = [Convert]::FromBase64String((Get-Content -LiteralPath $SigningKeyPath -Raw).Trim())
            $bytesRead = 0
            $ecdsa.ImportECPrivateKey($privBytes, [ref]$bytesRead)
        }
        $manifestBytes = [IO.File]::ReadAllBytes($manifestPath)
        $sigBytes = $ecdsa.SignData($manifestBytes, [System.Security.Cryptography.HashAlgorithmName]::SHA256)
        $sigPath = Join-Path $patchesDir 'manifest.sig'
        [IO.File]::WriteAllText($sigPath, [Convert]::ToBase64String($sigBytes), $utf8NoBom)
        Write-Output "[SIGNED]   Manifest signature written: $sigPath"
    } finally {
        if ($ecdsa) { $ecdsa.Dispose() }
    }
}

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
