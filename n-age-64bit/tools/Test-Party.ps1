<#
Verifies Phase 4 party lifecycle + 0x0CB5 party chat fanout over encrypted TCP (two offline synthetic players).
#>
[CmdletBinding()]
param([string]$Address = '127.0.0.7')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-party-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii
$procs = @()
$failed = 0
function Assert([bool]$ok, [string]$what) { Write-Host ('{0} {1}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what); if (-not $ok) { $script:failed++ } }
try {
    $run = { param($exe, $argv) Start-Process (Join-Path $bin $exe) $argv -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\$exe.log" -RedirectStandardError "$work\$exe.err" }
    $procs = @(
        (& $run 'nage64_login_server.exe' "--host $Address --port 16001 --legacy-port 300 --agent-host $Address --agent-port 100 --hub-agent-port 17001"),
        (& $run 'nage64_peer_hub.exe' "--host $Address --sys-port 15001 --agent-port 17001 --client-port 100 --spawns `"$root\dist\data\world_spawns.tsv`""))
    Start-Sleep -Milliseconds 1200
    $procs += (& $run 'nage64_map_server.exe' "--config `"$work\zone.ini`"")
    Start-Sleep -Milliseconds 1500

    $watch = Start-Process (Join-Path $bin 'nage64_login_server.exe') "--probe-full $Address 300 100 test64b test64b --hold 8" -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\watch.log"
    $procs += $watch
    Start-Sleep -Milliseconds 2000

    $leader = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--party') 2>&1 | ForEach-Object { "$_" }
    $line = "$($leader | Select-String 'LEGACY-PROBE-PARTY\]')"
    Write-Host "  leader: $line"
    Assert ($line -match 'PASS formed=1 chat=1 leave=1') 'leader invited, chatted, and left party'
    Start-Sleep -Milliseconds 1000
    if (-not $watch.HasExited) { $watch.Kill(); $watch.WaitForExit() }
    $wlog = Get-Content "$work\watch.log" -ErrorAction SilentlyContinue
    Write-Host "  member: $($wlog | Select-String 'LEGACY-PROBE-PARTY\]')"
    Assert ("$wlog" -match 'accepted 400016' -and "$wlog" -match 'joined' -and "$wlog" -match 'chat party-yo' -and "$wlog" -match 'left') 'member accepted, joined, received 0x0CB5 party chat, and saw leave'
} finally {
    foreach ($p in $procs) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }
}
if ($failed) { Write-Host "[party] $failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[party] PASS'
