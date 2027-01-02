<#
Verifies Phase 4 chat over encrypted TCP with two offline synthetic players (no SQL needed):
local chat (0x0BF9), party echo (0x0CB5), union reject (0x2A0C), whisper self/offline reject (0x2746),
and whisper delivery (0x2744 -> 0x2743 + 0x2745).
#>
[CmdletBinding()]
param([string]$Address = '127.0.0.8')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-chat-$PID"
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

    $sender = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--chat', 'Test64Hero2') 2>&1 | ForEach-Object { "$_" }
    $chatLine = "$($sender | Select-String 'LEGACY-PROBE-CHAT\]')"
    Write-Host "  $chatLine"
    Assert ($chatLine -match 'PASS local=1 party=1 union=1 self=1 miss=1 whisper=1') 'sender verified local, party, union and whisper replies'
    Start-Sleep -Milliseconds 1000
    if (-not $watch.HasExited) { $watch.Kill(); $watch.WaitForExit() }
    $wlog = Get-Content "$work\watch.log" -ErrorAction SilentlyContinue
    Write-Host "  receiver: $($wlog | Select-String 'LEGACY-PROBE-CHAT\]')"
    Assert ("$wlog" -match 'LEGACY-PROBE-CHAT\] local hi-all') 'receiver got local chat 0x0BF9'
    Assert ("$wlog" -match 'LEGACY-PROBE-CHAT\] whisper Test64Hero: secret') 'receiver got whisper 0x2743'
} finally {
    foreach ($p in $procs) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }
}
if ($failed) { Write-Host "[chat] $failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[chat] PASS'
