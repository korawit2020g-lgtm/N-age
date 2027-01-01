<#
Lets a character wait for a boss of the schedule in NAGE_TEST: it is announced, comes, uses its skills, dies, drops from
its own table and is announced again. The boss is the game's own with fewer HP and shorter waits, in a copy of the tables.
Uses its own address, its own three processes and its own character, and deletes the character at the end.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.9')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-bosses-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii

$slot = 4; $charId = 199001 * 4 + $slot - 1; $name = 'B{0:D6}' -f (Get-Random -Maximum 999999)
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
        (& $run 'nage64_peer_hub.exe' "--host $Address --sys-port 15001 --agent-port 17001 --client-port 100 --spawns `"$work\data\world_spawns.tsv`" --game-connstr `"$db`""))
    Start-Sleep -Milliseconds 1200
    $script:procs += (& $run 'nage64_map_server.exe' "--config `"$work\zone.ini`"")
    Start-Sleep -Milliseconds 1500
}
function Stop-Zone { foreach ($p in $script:procs) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }; $script:procs = @() }
function Invoke-Probe([string]$extra) { & (Join-Path $bin 'nage64_login_server.exe') ("--probe-full $Address 300 100 test64 test64 --slot $slot $extra" -split ' ') }

function Edit-Table([string]$file, [scriptblock]$row) {
    $path = "$work\data\$file"
    $lines = [IO.File]::ReadAllLines($path)
    $out = @($lines[0]) + @($lines | Select-Object -Skip 1 | ForEach-Object { $f = $_ -split "`t"; & $row $f } | ForEach-Object { $_ -join "`t" } | Where-Object { $_ })
    [IO.File]::WriteAllText($path, ($out -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
}

try {
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $charId") -ne 0) { throw "character $charId already exists" }
    Copy-Item -Recurse (Join-Path $root 'dist\data') "$work\data"
    $boss = 'blood I'; $hp = 5000
    Edit-Table 'world_spawns.tsv' { param($f) if ($f[3] -eq $boss) { $f[4] = $hp; , $f } }
    Edit-Table 'boss_quests.tsv' { param($f) if ($f[0] -eq $boss) { $f[2] = $hp; $f[4] = 4; $f[5] = 4; $f[6] = 4; , $f } }
    # It also gets the draining skill of Justice II, so that one fight shows every sort, and is too weak to win.
    Edit-Table 'monsters.tsv' { param($f) if ($f[0] -eq $boss) { $f[2] = $hp; $f[3] = 300; $f[5] = 1; $f[6] = 1; $f[7] = 0; $f[8] = 0; $f[18] = '45:2:0:0:0:0:30:0,' + $f[18] + ',356:1:0:17:1:1:60:1' }; , $f }
    $sure = @([IO.File]::ReadAllLines("$work\data\boss_drops.tsv") | Where-Object { $_ -match '^4\t\d+\t1\t' }).Count
    Start-Zone
    Assert ("$(Invoke-Probe "--create $name --state")" -match 'PROBE-CREATE\] PASS') 'a new character is made'
    Stop-Zone
    Invoke-Sql "UPDATE CharInfo SET Lv = 300, Exp = 1000000000, Str = 2000, Dex = 2000, HP = 30000, money = 1000000, x = 7550, z = 10090 WHERE charPropID = $charId" | Out-Null
    Start-Zone
    $o = Invoke-Probe '--combat --kills 6'
    $r = "$($o | Select-String 'PROBE-COMBAT')"; $b = "$($o | Select-String 'PROBE-BOSS')"; $s = "$($o | Select-String 'PROBE-SPECIAL')"
    Write-Host "  $r"; Write-Host "  $b"; Write-Host "  $s"
    Assert ($r -match 'kills=[2-9]') 'the boss comes, falls, comes back and falls again'
    Assert ($b -match 'notices=0x\d,2x\d,3x[2-9],4x[2-9],') 'it is announced before, when it comes and when it falls'
    Assert ($b -match '75x\d' -and $b -match '78x\d') 'it uses its two skills'
    Assert ($b -match '356x\d' -and $s -match 'buffs=[1-9]') 'its draining skill works'
    Assert ($s -match 'marks=[1-9]') 'it strengthens itself'
    Stop-Zone
    $log = "$(Get-Content "$work\nage64_peer_hub.exe.2.log" | Select-String 'peer-hub:boss')"; Write-Host "  $log"
    Assert ([regex]::Matches($log, 'blood I fell to char_id=').Count -ge 2) 'the server counts both'
    $counts = @([regex]::Matches($log, '(\d+) drops') | ForEach-Object { [int]$_.Groups[1].Value })
    Assert ($counts.Count -ge 2 -and $counts[0] -ge $sure -and $counts[1] -ge $sure) "each time at least the $sure sure items fall"
    Assert ($r -match 'picked=(\d+)' -and [int]$Matches[1] -ge 5) 'drops of the boss can be picked up'
} finally {
    Stop-Zone
    Invoke-Sql "DELETE CharInfo WHERE charPropID = $charId AND charName = '$name'" | Out-Null
}
if ($script:failed) { Write-Host "[bosses] $script:failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[bosses] PASS'
