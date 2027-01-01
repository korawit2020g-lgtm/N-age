<#
.SYNOPSIS
Creates an isolated N-Age-Play.test64.exe copy pointing at 127.0.0.1 (loopback)
for testing against the isolated n-age 64bit server stack.

.DESCRIPTION
STRICT SAFETY GUARD:
- NEVER modifies the source EXE.
- Refuses to write inside C:\Nage9-TH or overwrite SourceExe.
- Patches only the 7 verified 16-byte ASCII IP slots at 0x2CF514..0x2CF574
  (preserving exact file size and PE layout).
- Sets the default of the "windowed" start argument (VA 0x0290A360) to 1, so the
  copy opens in a window even when started without "1 0". -FullScreenDefault skips this.
#>
param(
    [string]$SourceExe = 'C:\Users\admin\Documents\ChatGPT\N-age\deliverables\Nage9-VM-192.168.1.13\Web-Registration\patches\files\N-Age-Play.exe',
    [string]$OutputExe = 'C:\Users\admin\Documents\ChatGPT\N-age\n-age-64bit\dist\test64-client\N-Age-Play.test64.exe',
    [string]$TargetIp  = '127.0.0.1',
    [switch]$FullScreenDefault
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $SourceExe)) {
    throw "Source EXE not found: $SourceExe"
}
$srcFull = [System.IO.Path]::GetFullPath($SourceExe)
$dstFull = [System.IO.Path]::GetFullPath($OutputExe)

if ($srcFull.Equals($dstFull, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "SAFETY GUARD: OutputExe must differ from SourceExe."
}
if ($dstFull.StartsWith('C:\Nage9-TH', [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "SAFETY GUARD: Refusing to write inside live C:\Nage9-TH."
}
if ($TargetIp.Length -eq 0 -or $TargetIp.Length -gt 15 -or $TargetIp -notmatch '^\d{1,3}(\.\d{1,3}){3}$') {
    throw "Invalid IPv4 TargetIp: $TargetIp"
}

$slotOffsets = @(0x2CF514, 0x2CF524, 0x2CF534, 0x2CF544, 0x2CF554, 0x2CF564, 0x2CF574)
$bytes = [System.IO.File]::ReadAllBytes($srcFull)
$srcHash = (Get-FileHash -LiteralPath $srcFull -Algorithm SHA256).Hash

$targetBytes = [System.Text.Encoding]::ASCII.GetBytes($TargetIp)
$slotBuf = New-Object byte[] 16
[Array]::Copy($targetBytes, 0, $slotBuf, 0, $targetBytes.Length)

$patched = 0
foreach ($off in $slotOffsets) {
    if ($off + 16 -gt $bytes.Length) {
        throw "Offset 0x{0:X} out of bounds for {1}" -f $off, $srcFull
    }
    $existing = [System.Text.Encoding]::ASCII.GetString($bytes, $off, 16).TrimEnd([char]0)
    if ($existing -notmatch '^\d{1,3}(\.\d{1,3}){3}$') {
        throw ("Unexpected content at 0x{0:X}: '{1}' (expected IPv4 string)" -f $off, $existing)
    }
    [Array]::Copy($slotBuf, 0, $bytes, $off, 16)
    $patched++
    Write-Output ("PATCHED slot 0x{0:X}: {1} -> {2}" -f $off, $existing, $TargetIp)
}

if (-not $FullScreenDefault) {
    $winOff = 0x250A360
    if ($winOff + 4 -gt $bytes.Length) { throw "Windowed default offset out of bounds for $srcFull" }
    $old = [BitConverter]::ToUInt32($bytes, $winOff)
    if ($old -gt 1) { throw ("Unexpected windowed default at 0x{0:X}: {1}" -f $winOff, $old) }
    $bytes[$winOff] = 1
    Write-Output ("PATCHED windowed default 0x{0:X}: {1} -> 1" -f $winOff, $old)
}

$outDir = Split-Path -Parent $dstFull
if (-not (Test-Path -LiteralPath $outDir)) {
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
}
[System.IO.File]::WriteAllBytes($dstFull, $bytes)
$dstHash = (Get-FileHash -LiteralPath $dstFull -Algorithm SHA256).Hash

Write-Output "SOURCE=$srcFull"
Write-Output "SOURCE_SHA256=$srcHash"
Write-Output "OUTPUT=$dstFull"
Write-Output "OUTPUT_SHA256=$dstHash"
Write-Output "SIZE=$($bytes.Length) SLOTS_PATCHED=$patched"
