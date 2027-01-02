<#
Verifies Phase 4 P2P Trade (0x276E..0x278C) over encrypted TCP against isolated NAGE_TEST.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.7')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-trade-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii
$slotA = 3; $cidA = 199001 * 4 + $slotA - 1; $nameA = 'TA{0:D5}' -f (Get-Random -Maximum 99999)
$slotB = 3; $cidB = 199002 * 4 + $slotB - 1; $nameB = 'TB{0:D5}' -f (Get-Random -Maximum 99999)
$procs = @(); $failed = 0; $mineA = $false; $mineB = $false
function Assert([bool]$ok, [string]$what) { Write-Host ('{0} {1}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what); if (-not $ok) { $script:failed++ } }
function Invoke-Sql([string]$sql) {
    $c = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=NAGE_TEST;Integrated Security=SSPI"; $c.Open()
    try { $m = $c.CreateCommand(); $m.CommandText = $sql; $m.ExecuteScalar() } finally { $c.Close() }
}
function Start-Zone {
    $run = { param($exe, $argv) Start-Process (Join-Path $bin $exe) $argv -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\$exe.log" -RedirectStandardError "$work\$exe.err" }
    $script:procs = @(
        (& $run 'nage64_login_server.exe' "--host $Address --port 16001 --legacy-port 300 --agent-host $Address --agent-port 100 --hub-agent-port 17001 --game-connstr `"$db`""),
        (& $run 'nage64_peer_hub.exe' "--host $Address --sys-port 15001 --agent-port 17001 --client-port 100 --spawns `"$root\dist\data\world_spawns.tsv`" --game-connstr `"$db`""))
    Start-Sleep -Milliseconds 1200
    $script:procs += (& $run 'nage64_map_server.exe' "--config `"$work\zone.ini`"")
    Start-Sleep -Milliseconds 1500
}
function Stop-Zone { foreach ($p in $script:procs) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }; $script:procs = @() }
try {
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID IN ($cidA, $cidB)") -ne 0) { throw "test char already exists" }
    $mineA = $true; $mineB = $true
    Start-Zone
    $cA = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slotA", '--create', $nameA, '--state') 2>&1 | ForEach-Object { "$_" }
    $cB = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64b', 'test64b', '--slot', "$slotB", '--create', $nameB, '--state') 2>&1 | ForEach-Object { "$_" }
    Assert ("$cA" -match 'PROBE-CREATE\] PASS' -and "$cB" -match 'PROBE-CREATE\] PASS') 'created two trade characters'
    Stop-Zone

    # Place both on map 1 next to each other; A has 50000 money + item 21001 in bag[0]; B has 20000 money
    $bagA = New-Object byte[] (18 * 60); $bagA[0] = 0x09; $bagA[1] = 0x52; $bagA[6] = 1
    $hexA = '0x' + ([BitConverter]::ToString($bagA) -replace '-', '')
    $hexEmpty = '0x' + ('00' * (18 * 60))
    Invoke-Sql "UPDATE CharInfo SET cmap = 1, x = 2000, z = 2000, money = 50000, iitem_ = $hexA WHERE charPropID = $cidA" | Out-Null
    Invoke-Sql "UPDATE CharInfo SET cmap = 1, x = 2005, z = 2000, money = 20000, iitem_ = $hexEmpty WHERE charPropID = $cidB" | Out-Null

    Start-Zone
    $bProc = Start-Process (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64b', 'test64b', '--slot', "$slotB", '--hold', '12', '--trade-auto') -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\b.log" -RedirectStandardError "$work\b.err"
    Start-Sleep -Milliseconds 1500
    $oA = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slotA", '--trade') 2>&1 | ForEach-Object { "$_" }
    $lineA = "$($oA | Select-String 'LEGACY-PROBE-TRADE\]')"
    Write-Host "  A: $lineA"
    Assert ($lineA -match 'PASS start=1 item=1 money=1 done=1') 'initiator completed P2P trade'
    if (-not $bProc.HasExited) { $bProc.WaitForExit(15000) | Out-Null }
    $bLog = Get-Content "$work\b.log" -Raw
    Assert ($bLog -match 'peer_item acked' -and $bLog -match 'check_on sent' -and $bLog -match 'completed') 'receiver acked item, accepted, and completed'
    Start-Sleep -Milliseconds 800
    Stop-Zone

    Assert ([long](Invoke-Sql "SELECT CAST(money AS bigint) FROM CharInfo WHERE charPropID = $cidA") -eq 40000) 'A money=40000 persisted'
    Assert ([long](Invoke-Sql "SELECT CAST(money AS bigint) FROM CharInfo WHERE charPropID = $cidB") -eq 30000) 'B money=30000 persisted'
    $bItem = '0x' + ([BitConverter]::ToString([byte[]](Invoke-Sql "SELECT SUBSTRING(iitem_, 1, 7) FROM CharInfo WHERE charPropID = $cidB")) -replace '-', '')
    Assert ($bItem -eq '0x09520000000001') "B received item 21001 intact in iitem_ ($bItem)"
} finally {
    Stop-Zone
    if ($mineA) { Invoke-Sql "DELETE CharInfo WHERE charPropID = $cidA AND charName = '$nameA'" | Out-Null }
    if ($mineB) { Invoke-Sql "DELETE CharInfo WHERE charPropID = $cidB AND charName = '$nameB'" | Out-Null }
}
if ($failed) { Write-Host "[trade] $failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[trade] PASS'
