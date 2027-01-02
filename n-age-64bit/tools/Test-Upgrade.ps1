<#
Verifies Phase 4 Item Upgrade (+1..+10, 0x29B2 -> 0x29B3/0x29B4/0x29B5) over encrypted TCP against NAGE_TEST.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.8')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-upg-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii
$slot = 3; $charId = 199001 * 4 + $slot - 1; $name = 'U{0:D6}' -f (Get-Random -Maximum 999999)
$procs = @(); $failed = 0; $mine = $false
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
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $charId") -ne 0) { throw "char already exists" }
    $mine = $true
    Start-Zone
    $cr = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slot", '--create', $name, '--state') 2>&1 | ForEach-Object { "$_" }
    Assert ("$cr" -match 'PROBE-CREATE\] PASS') 'created test character for upgrade'
    Stop-Zone

    # Put Square Stick (21001 = 0x5209) in bag[0] and NanoGem A x2 (45501 = 0xB1BD) in bag[1]
    $bag = New-Object byte[] (18 * 60)
    $bag[0] = 0x09; $bag[1] = 0x52; $bag[6] = 1
    $bag[60] = 0xBD; $bag[61] = 0xB1; $bag[66] = 2
    $hex = '0x' + ([BitConverter]::ToString($bag) -replace '-', '')
    Invoke-Sql "UPDATE CharInfo SET money = 1000000, iitem_ = $hex WHERE charPropID = $charId" | Out-Null

    Start-Zone
    $o = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slot", '--upgrade') 2>&1 | ForEach-Object { "$_" }
    $line = "$($o | Select-String 'LEGACY-PROBE-UPGRADE\]')"
    Write-Host "  $line"
    Assert ($line -match 'PASS op=0x29B[34]') 'upgrade request executed with valid legacy response'
    Start-Sleep -Milliseconds 800
    Stop-Zone

    $stoneCnt = [int]([byte[]](Invoke-Sql "SELECT SUBSTRING(iitem_, 67, 1) FROM CharInfo WHERE charPropID = $charId"))[0]
    Assert ($stoneCnt -eq 1) "NanoGem A consumed (remaining=$stoneCnt)"
    $itemId = [BitConverter]::ToUInt16([byte[]](Invoke-Sql "SELECT SUBSTRING(iitem_, 1, 2) FROM CharInfo WHERE charPropID = $charId"), 0)
    Assert ($itemId -in 0, 21001, 51501) "bag[0] item_id persisted validly ($itemId)"
} finally {
    Stop-Zone
    if ($mine) { Invoke-Sql "DELETE CharInfo WHERE charPropID = $charId AND charName = '$name'" | Out-Null }
}
if ($failed) { Write-Host "[upgrade] $failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[upgrade] PASS'
