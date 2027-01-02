<#
Verifies In-Game GM Commands (/money, /lv, /item, /notice) over encrypted TCP against NAGE_TEST.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.10')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-gm-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii
$slot = 3; $charId = 199001 * 4 + $slot - 1; $name = 'GM{0:D5}' -f (Get-Random -Maximum 99999)
$procs = @(); $failed = 0; $mine = $false
function Assert([bool]$ok, [string]$what) { Write-Host ('{0} {1}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what); if (-not $ok) { $script:failed++ } }
function Invoke-Sql([string]$sql) {
    $c = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=NAGE_TEST;Integrated Security=SSPI"; $c.Open()
    try { $m = $c.CreateCommand(); $m.CommandText = $sql; $m.ExecuteScalar() } finally { $c.Close() }
}
function Start-Zone([string]$gmName) {
    $run = { param($exe, $argv) Start-Process (Join-Path $bin $exe) $argv -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\$exe.log" -RedirectStandardError "$work\$exe.err" }
    $gmArg = if ($gmName) { " --gm $gmName" } else { '' }
    $script:procs = @(
        (& $run 'nage64_login_server.exe' "--host $Address --port 16001 --legacy-port 300 --agent-host $Address --agent-port 100 --hub-agent-port 17001 --game-connstr `"$db`""),
        (& $run 'nage64_peer_hub.exe' "--host $Address --sys-port 15001 --agent-port 17001 --client-port 100 --spawns `"$root\dist\data\world_spawns.tsv`" --game-connstr `"$db`"$gmArg"))
    Start-Sleep -Milliseconds 1200
    $script:procs += (& $run 'nage64_map_server.exe' "--config `"$work\zone.ini`"")
    Start-Sleep -Milliseconds 1500
}
function Stop-Zone { foreach ($p in $script:procs) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }; $script:procs = @() }
try {
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $charId") -ne 0) { throw "char already exists" }
    $mine = $true
    Start-Zone ''
    $cr = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slot", '--create', $name, '--state') 2>&1 | ForEach-Object { "$_" }
    Assert ("$cr" -match 'PROBE-CREATE\] PASS') 'created test GM character'
    # First verify non-GM cannot run commands
    $noGm = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slot", '--gm-test') 2>&1 | ForEach-Object { "$_" }
    Assert ("$noGm" -match 'LEGACY-PROBE-GM\] FAIL') 'non-GM player blocked from GM commands'
    Stop-Zone

    # Now start with --gm $name
    Start-Zone $name
    $o = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slot", '--gm-test') 2>&1 | ForEach-Object { "$_" }
    $line = "$($o | Select-String 'LEGACY-PROBE-GM\]')"
    Write-Host "  $line"
    Assert ($line -match 'PASS money=1 lv=1 item=1 notice=1') 'GM commands executed'
    Start-Sleep -Milliseconds 600
    Stop-Zone

    Assert ([long](Invoke-Sql "SELECT CAST(money AS bigint) FROM CharInfo WHERE charPropID = $charId") -eq 77777) 'GM /money persisted to NAGE_TEST'
    Assert ([int](Invoke-Sql "SELECT Lv FROM CharInfo WHERE charPropID = $charId") -eq 55) 'GM /lv persisted to NAGE_TEST'
} finally {
    Stop-Zone
    if ($mine) { Invoke-Sql "DELETE CharInfo WHERE charPropID = $charId AND charName = '$name'" | Out-Null }
}
if ($failed) { Write-Host "[gm] $failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[gm] PASS'
