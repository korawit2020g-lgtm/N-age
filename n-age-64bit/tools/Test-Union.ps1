<#
Verifies Phase 4 Union/Guild (0x27E9..0x2813, 0x2A0A..0x2A0D) over encrypted TCP against NAGE_TEST.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.9')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-union-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii
$slot = 3; $charId = 199001 * 4 + $slot - 1; $name = 'G{0:D6}' -f (Get-Random -Maximum 999999)
$gname = 'UG{0:D5}' -f (Get-Random -Maximum 99999)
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
    Assert ("$cr" -match 'PROBE-CREATE\] PASS') 'created test character for union'
    $o = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slot", '--union', $gname) 2>&1 | ForEach-Object { "$_" }
    $line = "$($o | Select-String 'LEGACY-PROBE-UNION\]')"
    Write-Host "  $line"
    Assert ($line -match 'PASS create=1 info=1 list=1 chat=1 leave=1') 'union create, info, member list, 0x2A0D chat, leave passed'
    Start-Sleep -Milliseconds 500
    Stop-Zone
    Assert ([int](Invoke-Sql "SELECT COUNT(*) FROM UnionInfo WHERE RTRIM(name) = '$gname'") -eq 0) 'empty union disbanded and deleted from UnionInfo'
} finally {
    Stop-Zone
    Invoke-Sql "DELETE UnionMember WHERE charpropid = $charId" | Out-Null
    Invoke-Sql "DELETE UnionInfo WHERE RTRIM(name) = '$gname'" | Out-Null
    if ($mine) { Invoke-Sql "DELETE CharInfo WHERE charPropID = $charId AND charName = '$name'" | Out-Null }
}
if ($failed) { Write-Host "[union] $failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[union] PASS'
