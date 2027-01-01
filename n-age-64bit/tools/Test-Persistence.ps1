<#
Proves that a character survives the servers being killed: makes one in NAGE_TEST, shops with it, kills
the servers without warning while it is online, starts them again and compares what it owns.
Uses its own address, its own three processes and its own character, and deletes the character at the end.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.5')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-persist-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii

$slot = 4; $charId = 199001 * 4 + $slot - 1; $name = 'T{0:D6}' -f (Get-Random -Maximum 999999)
$script:procs = @(); $script:failed = 0; $script:round = 0
function Assert([bool]$ok, [string]$what) { Write-Host ('{0} {1}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what); if (-not $ok) { $script:failed++ } }
function Invoke-Sql([string]$sql) {
    $c = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=NAGE_TEST;Integrated Security=SSPI"; $c.Open()
    try { $m = $c.CreateCommand(); $m.CommandText = $sql; $m.ExecuteScalar() } finally { $c.Close() }
}
function Start-Zone {
    $script:round++
    $run = { param($exe, $argv) Start-Process (Join-Path $bin $exe) $argv -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\$exe.$script:round.log" -RedirectStandardError "$work\$exe.$script:round.err" }
    $script:procs = @(
        (& $run 'nage64_login_server.exe' "--host $Address --port 16001 --legacy-port 300 --agent-host $Address --agent-port 100 --hub-agent-port 17001 --game-connstr `"$db`""),
        (& $run 'nage64_peer_hub.exe' "--host $Address --sys-port 15001 --agent-port 17001 --client-port 100 --spawns `"$root\dist\data\world_spawns.tsv`" --game-connstr `"$db`""))
    Start-Sleep -Milliseconds 1200
    $script:procs += (& $run 'nage64_map_server.exe' "--config `"$work\zone.ini`"")
    Start-Sleep -Milliseconds 1500
}
function Stop-Zone { foreach ($p in $script:procs) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }; $script:procs = @() }
function Invoke-Probe([string]$extra) { & (Join-Path $bin 'nage64_login_server.exe') ("--probe-full $Address 300 100 test64 test64 --slot $slot $extra" -split ' ') }
function Get-State($lines) { ($lines | Select-String 'PROBE-STATE\] (.*)').Matches[0].Groups[1].Value }

try {
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $charId") -ne 0) { throw "character $charId already exists" }
    Start-Zone
    $o = Invoke-Probe "--create $name --state"
    Assert ("$o" -match 'PROBE-CREATE\] PASS') 'a new character is made'
    $s = Get-State $o
    Assert ($s -match 'money=0 lv=1 ' -and $s -match 'x=278.00 z=500.00' -and $s -match 'bag0=21001x1#\d+') "it enters the world with its starting stick: $s"
    Assert ("$(Invoke-Probe "--create $name")" -match 'PROBE-CREATE\] FAIL .*code=2010') 'the same slot cannot be used twice'
    Invoke-Sql "UPDATE CharInfo SET money = 500000000, Lv = 7, Exp = 1234 WHERE charPropID = $charId" | Out-Null

    # Shop, leave one item on the cursor, walk, then stay online while everything is killed.
    $job = Start-Job -ArgumentList (Join-Path $bin 'nage64_login_server.exe'), $Address, $slot {
        param($exe, $a, $slot) & $exe --probe-full $a 300 100 test64 test64 --slot $slot --state --shop --keep --walk 300 430 --hold 60 }
    $o = @(); $until = (Get-Date).AddSeconds(45)
    while ("$o" -notmatch 'PROBE-HOLD\]' -and (Get-Date) -lt $until -and $job.State -eq 'Running') { Start-Sleep -Milliseconds 300; $o += Receive-Job $job }
    $o | Where-Object { $_ -match 'SHOP|KEEP' } | ForEach-Object { Write-Host "  $_" }
    Assert ("$o" -match 'PROBE-HOLD\] staying' -and "$o" -notmatch 'FAIL') 'shopping worked'
    $kept = @($o | Select-String 'KEEP\] bag\d+=(\S+) money=(\d+)' | ForEach-Object { $_.Matches[0] })
    Stop-Zone # Process.Kill: no shutdown code runs
    Stop-Job $job; Remove-Job $job -Force
    Assert ($kept.Count -ge 2) "$($kept.Count) items were bought before the kill"

    Start-Zone
    $s = Get-State (Invoke-Probe '--state --walk 310.5 440.25')
    Write-Host "  after restart: $s"
    foreach ($k in $kept) { Assert ($s.Contains('=' + $k.Groups[1].Value)) "still owns $($k.Groups[1].Value)" }
    Assert ($s -match "money=$($kept[-1].Groups[2].Value) lv=7 exp=1234 ") 'same money, level and EXP'
    Assert (([regex]::Matches($s, '#')).Count -eq $kept.Count + 1) 'nothing was lost or doubled'
    $serials = [regex]::Matches($s, '#(\d+)') | ForEach-Object { $_.Groups[1].Value }
    Assert (@($serials | Select-Object -Unique).Count -eq @($serials).Count) 'every item has its own serial'
    Start-Sleep -Milliseconds 800
    Stop-Zone
    Start-Zone
    $s = Get-State (Invoke-Probe '--state')
    Assert ($s -match 'x=310.50 z=440.25') "leaving the game saved the position: $s"
    Assert ("$(Invoke-Probe '--delete')" -match 'PROBE-DELETE\] PASS') 'the character is deleted'
    Assert ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $charId") -eq 0) 'and is gone from the database'
} finally {
    Stop-Zone
    Invoke-Sql "DELETE CharInfo WHERE charPropID = $charId AND charName = '$name'" | Out-Null
}
if ($script:failed) { Write-Host "[persistence] $script:failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[persistence] PASS'
