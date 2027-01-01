<#
Plays a fresh character through combat in NAGE_TEST: kills, experience, levels, drops, stat points, being killed
and coming back, then checks that the database holds the same numbers.
Uses its own address, its own three processes and its own character, and deletes the character at the end.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.7')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-combat-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii

$slot = 4; $charId = 199001 * 4 + $slot - 1; $name = 'F{0:D6}' -f (Get-Random -Maximum 999999)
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

function Get-Column([string]$column) { Invoke-Sql "SELECT $column FROM CharInfo WHERE charPropID = $charId" }

try {
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $charId") -ne 0) { throw "character $charId already exists" }
    Start-Zone
    Assert ("$(Invoke-Probe "--create $name --state")" -match 'PROBE-CREATE\] PASS') 'a new character is made'
    Stop-Zone
    # Strong enough to win quickly, close to a level, among the weakest monsters of the first map, and able to pay for dying.
    Invoke-Sql "UPDATE CharInfo SET Lv = 8, Exp = 30, Str = 150, HP = 400, money = 1000000, x = 4310, z = 11000 WHERE charPropID = $charId" | Out-Null
    Start-Zone
    $o = Invoke-Probe '--state --combat --kills 5'
    $r = "$($o | Select-String 'PROBE-COMBAT')"; Write-Host "  $r"
    Assert ($r -match 'PASS' -and $r -match 'hits=[1-9]') 'five monsters are killed'
    Assert ($r -match 'hurt=[1-9]') 'monsters hit back'
    $levels = if ($r -match 'levels=(\d+) points=(\d+)') { [int]$Matches[1] } else { 0 }; $points = [int]$Matches[2]
    Assert ($levels -ge 1 -and $points -ge 1) 'experience makes a level, and a stat point is spent'
    Assert ($r -match 'refused=0') 'no drop was refused'
    Start-Sleep -Milliseconds 1200
    Assert ((Get-Column 'Lv') -eq 8 + $levels) "level $(Get-Column 'Lv') is saved"
    Assert ((Get-Column 'Str') -eq 150 + $points -and (Get-Column 'lvpoint') -eq 3 * $levels - $points) 'stat points are saved'
    Assert ([int](Get-Column 'CAST(HP AS int)') -gt 0 -and (Get-Column 'CAST(money AS bigint)') -ge 1000000) "HP $(Get-Column 'HP') and money $(Get-Column 'money') are saved"

    Stop-Zone
    Invoke-Sql "UPDATE CharInfo SET HP = 1, x = 4310, z = 11000, Str = 20, Dex = 10, money = 1000000, Exp = nexp, cskill = 0x$('00' * 52) FROM CharInfo JOIN ExpInfo e ON e.lv = CharInfo.Lv WHERE charPropID = $charId" | Out-Null
    $need = [long](Get-Column 'Exp')
    Start-Zone
    $r = "$(Invoke-Probe '--combat --kills 0 --die' | Select-String 'PROBE-COMBAT')"; Write-Host "  $r"
    Assert ($r -match 'PASS.* died=1 revived=1') 'the character dies and comes back in town'
    Start-Sleep -Milliseconds 1200
    Assert ((Get-Column 'CAST(money AS bigint)') -eq 950000) 'that costs five percent of the money'
    Assert ([long](Get-Column 'Exp') -eq $need + [math]::Floor($need * 0.02)) 'and two percent of a level'
    Assert ((Get-Column 'x') -eq 5560 -and (Get-Column 'z') -eq 10000) 'the position is the town'
} finally {
    Stop-Zone
    Invoke-Sql "DELETE CharInfo WHERE charPropID = $charId AND charName = '$name'" | Out-Null
}
if ($script:failed) { Write-Host "[combat] $script:failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[combat] PASS'
