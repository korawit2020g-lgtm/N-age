<#
.SYNOPSIS
    Patches N-Age 9.0 client EXE (both Normal and OfflineShop builds) for:
      1. Thai (Windows-874 / TIS-620) character/union/rename support
         - FUN_0054ce40 (VA 0x0054CE40): allow ASCII (<0x80) and valid single-byte CP874 Thai
           (0xA1..0xDA, 0xE0..0xEC, 0xF0..0xF9), returning 2 so caller advances +1 byte.
         - FUN_0054cd20 (VA 0x0054CD65) & FUN_00501250 (VA 0x00501288): remove DBCS extra-skip
           after high-bit byte so ASCII quotes/spaces/symbols right after a Thai char remain blocked.
      2. Crisp pixel-perfect Tahoma rendering across all 13 game CreateFontA fonts
         - FUN_0046cc00 (VA 0x0046CD76): 10 HUD/chat/tooltip/nameplate fonts -> Tahoma,
           THAI_CHARSET (0xDE), FW_NORMAL (400), nWidth=0 (natural proportion), NONANTIALIASED_QUALITY (3)
           for clean 1-bit DirectDraw text rasterization (eliminates GetPixel!=0 AA bloat).
         - FUN_0046cc00 (VA 0x0046CDC9, 0x0046CE11): replace Arial Black with Tahoma + THAI_CHARSET +
           FW_NORMAL (0) + nWidth=0 + NONANTIALIASED_QUALITY.
         - FUN_0056a2b0 (VA 0x0056A359): Login/Loading/CharSelect/CharCreate font -> Tahoma,
           THAI_CHARSET (0xDE), FW_NORMAL (0), nWidth=0, NONANTIALIASED_QUALITY (3).
.PARAMETER ExePaths
    One or more N-Age-Play EXE paths to patch.
.PARAMETER UpdateOfflineShopJson
    Optional path(s) to Nage9-Offline-Shop.json whose GameSha256 should be updated from the first patched EXE.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string[]]$ExePaths,

    [string[]]$UpdateOfflineShopJson = @(),

    [switch]$VerifyOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function ConvertFrom-Hex([string]$hex) {
    $tokens = ($hex -replace '[^0-9A-Fa-f]', ' ').Trim() -split '\s+'
    $out = New-Object byte[] $tokens.Length
    for ($i = 0; $i -lt $tokens.Length; $i++) {
        $out[$i] = [Convert]::ToByte($tokens[$i], 16)
    }
    return $out
}

function Test-BytesEqual([byte[]]$buf, [int]$offset, [byte[]]$expected) {
    if ($offset -lt 0 -or ($offset + $expected.Length) -gt $buf.Length) { return $false }
    for ($i = 0; $i -lt $expected.Length; $i++) {
        if ($buf[$offset + $i] -ne $expected[$i]) { return $false }
    }
    return $true
}

# Exact 111-byte replacement for FUN_0054ce40 (44 bytes code + 67 NOPs)
$ce40Code = ConvertFrom-Hex '8B 44 24 04 0F B6 00 A8 80 74 18 3C A1 72 1A 3C DA 76 10 3C E0 72 12 3C EC 76 08 3C F0 72 0A 3C F9 77 06 B8 02 00 00 00 C3 33 C0 C3'
$ce40Patch = New-Object byte[] 111
[Array]::Copy($ce40Code, 0, $ce40Patch, 0, $ce40Code.Length)
for ($i = $ce40Code.Length; $i -lt 111; $i++) { $ce40Patch[$i] = 0x90 }

$hunks = @(
    [PSCustomObject]@{
        Name     = 'FUN_0054ce40_ThaiAllow'
        FileOff  = 0x14CE40
        Original = ConvertFrom-Hex '55 8B EC 83 EC 40 53 56 57 8B 45 08 33 C9 8A 08 81 E1 80 00 00 00 85 C9 74 45 8B 55 08 33 C0 8A 02 3D B0 00 00 00 7C 35 8B 4D 08 33 D2 8A 11 81 FA C8 00 00 00 7F 26 8B 45 08 33 C9 8A 48 01 81 F9 A1 00 00 00 7C 16 8B 55 08 33 C0 8A 42 01 3D FE 00 00 00 7F 07 B8 01 00 00 00 EB 0B EB 07 B8 02 00 00 00 EB 02 33 C0 5F 5E 5B 8B E5 5D C3'
        Patched  = $ce40Patch
    },
    [PSCustomObject]@{
        Name     = 'FUN_0054cd20_SingleByteStep'
        FileOff  = 0x14CD65
        Original = ConvertFrom-Hex '8B 4D F8 83 C1 01 89 4D F8'
        Patched  = ConvertFrom-Hex '90 90 90 90 90 90 90 90 90'
    },
    [PSCustomObject]@{
        Name     = 'FUN_00501250_SingleByteStep'
        FileOff  = 0x101288
        Original = ConvertFrom-Hex '8B 45 FC 83 C0 01 89 45 FC'
        Patched  = ConvertFrom-Hex '90 90 90 90 90 90 90 90 90'
    },
    [PSCustomObject]@{
        Name     = 'FUN_0046cc00_Main10Fonts_CrispTahoma'
        FileOff  = 0x06CD76
        Original = ConvertFrom-Hex '68 08 E6 A6 00 6A 00 6A 00 6A 00 6A 00 6A 01 6A 00 6A 00 6A 00 6A 7F 6A 00 6A 00 8B 4D A8 8B 55 FC 8B 44 8A 24 50'
        Patched  = ConvertFrom-Hex '68 08 E6 A6 00 6A 00 6A 03 6A 00 6A 00 68 DE 00 00 00 6A 00 6A 00 6A 00 68 90 01 00 00 6A 00 6A 00 6A 00 90 90 90'
    },
    [PSCustomObject]@{
        Name     = 'FUN_0046cc00_BigFont1_Tahoma'
        FileOff  = 0x06CDC9
        Original = ConvertFrom-Hex '68 58 8B 6C 00 6A 00 6A 00 6A 00 6A 00 6A 01 6A 00 6A 00 6A 00 6A 64 6A 00 6A 00 8B 55 FC 8B 42 48 50'
        Patched  = ConvertFrom-Hex '68 08 E6 A6 00 6A 00 6A 03 6A 00 6A 00 68 DE 00 00 00 6A 00 6A 00 6A 00 6A 00 6A 00 6A 00 6A 00 90 90'
    },
    [PSCustomObject]@{
        Name     = 'FUN_0046cc00_BigFont2_Tahoma'
        FileOff  = 0x06CE11
        Original = ConvertFrom-Hex '68 58 8B 6C 00 6A 00 6A 00 6A 00 6A 00 6A 01 6A 00 6A 00 6A 00 6A 64 6A 00 6A 00 8B 4D FC 8B 51 40 52'
        Patched  = ConvertFrom-Hex '68 08 E6 A6 00 6A 00 6A 03 6A 00 6A 00 68 DE 00 00 00 6A 00 6A 00 6A 00 6A 00 6A 00 6A 00 6A 00 90 90'
    },
    [PSCustomObject]@{
        Name     = 'FUN_0056a2b0_FrontendFont_CrispTahoma'
        FileOff  = 0x16A359
        Original = ConvertFrom-Hex '68 08 E6 A6 00 6A 00 6A 00 6A 00 6A 00 6A 01 6A 00 6A 00 6A 00 68 90 01 00 00 6A 00 6A 00 6A 06'
        Patched  = ConvertFrom-Hex '68 08 E6 A6 00 6A 00 6A 03 6A 00 6A 00 68 DE 00 00 00 6A 00 6A 00 6A 00 6A 00 6A 00 6A 00 6A 00'
    }
)

foreach ($h in $hunks) {
    if ($h.Original.Length -ne $h.Patched.Length) {
        throw "Internal length mismatch in hunk $($h.Name): orig=$($h.Original.Length) patched=$($h.Patched.Length)"
    }
}

$firstSha256 = $null

foreach ($exe in $ExePaths) {
    if (-not (Test-Path -LiteralPath $exe)) { throw "EXE not found: $exe" }
    $bytes = [IO.File]::ReadAllBytes($exe)
    $needsPatch = $false
    $alreadyCount = 0

    foreach ($h in $hunks) {
        if (Test-BytesEqual $bytes $h.FileOff $h.Original) {
            $needsPatch = $true
        } elseif (Test-BytesEqual $bytes $h.FileOff $h.Patched) {
            $alreadyCount++
        } else {
            $actual = [BitConverter]::ToString($bytes, $h.FileOff, [Math]::Min(16, $h.Original.Length))
            throw "Unexpected bytes in $exe at $($h.Name) (0x$($h.FileOff.ToString('X'))): $actual"
        }
    }

    if ($VerifyOnly) {
        $sha = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()
        $state = if ($alreadyCount -eq $hunks.Count) { 'PATCHED' } elseif ($alreadyCount -eq 0) { 'ORIGINAL' } else { 'PARTIAL' }
        Write-Output "VERIFY [$state] $exe (SHA256=$sha)"
        continue
    }

    if ($needsPatch) {
        $bak = "$exe.pre-thai-tahoma.bak"
        if (-not (Test-Path -LiteralPath $bak)) {
            [IO.File]::WriteAllBytes($bak, $bytes)
            Write-Output "Backup saved: $bak"
        }
        foreach ($h in $hunks) {
            [Array]::Copy($h.Patched, 0, $bytes, $h.FileOff, $h.Patched.Length)
        }
        [IO.File]::WriteAllBytes($exe, $bytes)
        Write-Output "PATCHED ($($hunks.Count)/$($hunks.Count) hunks): $exe"
    } else {
        Write-Output "ALREADY PATCHED ($alreadyCount/$($hunks.Count)): $exe"
    }

    # Re-verify every hunk from disk
    $verifyBytes = [IO.File]::ReadAllBytes($exe)
    foreach ($h in $hunks) {
        if (-not (Test-BytesEqual $verifyBytes $h.FileOff $h.Patched)) {
            throw "Post-write verification failed on $exe hunk $($h.Name)"
        }
    }
    $sha = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()
    if (-not $firstSha256) { $firstSha256 = $sha }
    Write-Output "SHA256 ($exe): $sha"
}

if (-not $VerifyOnly -and $UpdateOfflineShopJson.Count -gt 0 -and $firstSha256) {
    foreach ($jsonPath in $UpdateOfflineShopJson) {
        if (-not (Test-Path -LiteralPath $jsonPath)) { throw "JSON not found: $jsonPath" }
        $raw = Get-Content -LiteralPath $jsonPath -Raw -Encoding UTF8
        $updated = [regex]::Replace($raw, '"GameSha256"\s*:\s*"[0-9a-fA-F]{64}"', ('"GameSha256": "' + $firstSha256 + '"'))
        if ($updated -eq $raw -and $raw -notmatch $firstSha256) {
            throw "Could not update GameSha256 in $jsonPath"
        }
        $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
        [IO.File]::WriteAllText($jsonPath, $updated, $utf8NoBom)
        Write-Output "Updated GameSha256 -> $firstSha256 in $jsonPath"
    }
}
