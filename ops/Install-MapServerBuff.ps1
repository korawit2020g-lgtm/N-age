# Installs the buff add-on (NageBuff.dll, see server-ext/) in all map servers, or removes it again.
# The map servers must be stopped. Order for a live change:
#   Restart-GameServersSafely.ps1 -Mode Stop -NoticeMinutes 10  ->  this script -Mode Apply  ->  Manage-Server.ps1 -Mode Start
#   -Mode Preview   read-only (default)
#   -Mode Apply     keeps the original program in -BackupDir, then puts the patched program, DLL and ini in every map folder
#   -Mode Rollback  puts the original program back; the DLL and ini stay behind unused
param(
    [ValidateSet('Preview','Apply','Rollback')][string]$Mode = 'Preview',
    [string]$Source = $PSScriptRoot,        # folder with map_buff.exe, NageBuff.dll and NageBuff.ini
    [string]$MapRoot = 'C:\N-age\Server\GameServer\map',
    [string]$BackupDir = 'C:\N-age\Backups\MapServerBuff',
    [int]$ExpectedMaps = 31
)
$ErrorActionPreference = 'Stop'
$origSha = '55BD45F7681019F0EBFD3E0E7A43DB7AD4129EFAF3CA6373290C32F996931F25'   # made from by Patch-MapServerBuff.py
$newSha = 'E8A4377E81EC99C2D6D6F5D2E8622EC5004EE55F3FA6F26492D5D4929F932673'
function Get-Sha([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash }
$exe = @(Get-ChildItem -LiteralPath $MapRoot -Directory | Where-Object Name -match '^map\d+$' | ForEach-Object { Get-ChildItem -LiteralPath $_.FullName -File | Where-Object Name -match '^\[\d+\]map_.*\.exe$' })
if ($exe.Count -ne $ExpectedMaps) { throw "Expected $ExpectedMaps map programs, found $($exe.Count). Nothing changed." }
$sha = @{}; foreach ($e in $exe) { $sha[$e.FullName] = Get-Sha $e.FullName }
$orig = @($exe | Where-Object { $sha[$_.FullName] -eq $origSha }).Count
$patched = @($exe | Where-Object { $sha[$_.FullName] -eq $newSha }).Count
"Map programs: $($exe.Count), original $orig, with buff add-on $patched"
if ($orig + $patched -ne $exe.Count) { throw 'At least one map program is another version. Nothing changed.' }
$new = Join-Path $Source 'map_buff.exe'; $dll = Join-Path $Source 'NageBuff.dll'; $ini = Join-Path $Source 'NageBuff.ini'
$keep = Join-Path $BackupDir 'map_borbon.original.exe'
if ($Mode -ne 'Rollback') {
    foreach ($f in $new, $dll, $ini) { if (-not (Test-Path -LiteralPath $f)) { throw "Missing file: $f. Nothing changed." } }
    if ((Get-Sha $new) -ne $newSha) { throw 'map_buff.exe is not the tested file. Nothing changed.' }
}
$running = @(Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($MapRoot + '\', [StringComparison]::OrdinalIgnoreCase) }).Count
if ($Mode -eq 'Preview') { "Map servers running now: $running (must be 0 for Apply and Rollback)"; 'PREVIEW ONLY: nothing changed.'; return }
if ($running) { throw "$running map server(s) are running. Nothing changed." }

$from = if ($Mode -eq 'Apply') { $new } else { $keep }; $want = if ($Mode -eq 'Apply') { $newSha } else { $origSha }
if ($Mode -eq 'Apply' -and -not (Test-Path -LiteralPath $keep)) {
    $one = $exe | Where-Object { $sha[$_.FullName] -eq $origSha } | Select-Object -First 1
    if (-not $one) { throw 'No original program left to back up. Nothing changed.' }
    [void](New-Item -ItemType Directory -Force -Path $BackupDir); Copy-Item -LiteralPath $one.FullName -Destination $keep
}
if ((Get-Sha $keep) -ne $origSha) { throw "The backup $keep is damaged. Nothing changed." }
if ($Mode -eq 'Apply') {
    # DLL first: the patched program cannot start without it.
    foreach ($e in $exe) { Copy-Item -LiteralPath $dll, $ini -Destination $e.DirectoryName -Force }
    $dllSha = Get-Sha $dll
    foreach ($e in $exe) { if ((Get-Sha (Join-Path $e.DirectoryName 'NageBuff.dll')) -ne $dllSha) { throw "DLL copy failed in $($e.DirectoryName). The programs were not changed." } }
}
$done = 0
try {
    foreach ($e in $exe) {
        if ($sha[$e.FullName] -ne $want) { Copy-Item -LiteralPath $from -Destination $e.FullName -Force }
        if ((Get-Sha $e.FullName) -ne $want) { throw "Copy failed: $($e.FullName)" }
        $done++
    }
} catch {
    if ($Mode -eq 'Apply') { foreach ($e in $exe) { Copy-Item -LiteralPath $keep -Destination $e.FullName -Force } ; "Put the original program back in all folders." }
    throw
}
"$(if ($Mode -eq 'Apply') { 'APPLIED' } else { 'ROLLED BACK' }): $done of $($exe.Count) map programs. Start the servers to use them."
