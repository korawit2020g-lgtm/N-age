<#
Walks a fresh character through every portal and station trip it can reach in NAGE_TEST, at three levels, while a second
one waits on the way and must see it come and go. Also dies in a dungeon, and checks map, place and money in the database.
Uses its own address, its own three processes and its own two characters, and deletes the characters at the end.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.9', [ValidateSet('tours', 'death', 'all')][string]$Part = 'all')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-maps-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii

$slot = 4; $charId = 199001 * 4 + $slot - 1; $name = 'M{0:D6}' -f (Get-Random -Maximum 999999)
if ($Part -eq 'death') { $charId = 199002 * 4 + 1; $slot = 2 } # so both parts can run at the same time
$otherId = 199002 * 4 + $slot - 1; $otherName = 'W{0:D6}' -f (Get-Random -Maximum 999999)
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
$script:probe = 0
function Invoke-Probe([string]$extra, [string]$who = $(if ($Part -eq 'death') { 'test64b' } else { 'test64' })) { $ErrorActionPreference = 'Continue'; & (Join-Path $bin 'nage64_login_server.exe') ("--probe-full $Address 300 100 $who $who --slot $slot $extra" -split ' ') 2>&1 | ForEach-Object { "$_" } | Tee-Object "$work\probe.$script:round.$((++$script:probe)).log" }
function Get-State($lines) { ($lines | Select-String 'PROBE-STATE\] (.*)').Matches[0].Groups[1].Value }

function Get-Column([string]$column) { Invoke-Sql "SELECT $column FROM CharInfo WHERE charPropID = $charId" }

function Set-Char([int]$id, [string]$what) { Invoke-Sql "UPDATE CharInfo SET $what WHERE charPropID = $id" | Out-Null }
$mine = $false
$box = Import-Csv "$root\dist\data\portals.tsv" -Delimiter "`t" | Where-Object { $_.map -eq 4 -and $_.no -eq 2 }
$boxX = [math]::Floor([double]$box.x); $boxZ = [math]::Floor([double]$box.z)
$beast = Get-Content "$root\dist\data\world_spawns.tsv" | Where-Object { $_ -match '^(?!npc)\w+\t10\t' } | Select-Object -First 1
$deadX, $deadZ = ($beast -split "`t")[5, 6]

try {
    foreach ($id in $charId, $otherId) { if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $id") -ne 0) { throw "character $id already exists" } }
    $mine = $true
    Start-Zone
    Assert ("$(Invoke-Probe "--create $name --state")" -match 'PROBE-CREATE\] PASS') 'a new character is made'
    if ($Part -ne 'death') {
    Assert ("$(Invoke-Probe "--create $otherName --state" 'test64b')" -match 'PROBE-CREATE\] PASS') 'and another one'
    Stop-Zone

    # High enough for every map but 11, and too strong to be killed on the way. The other one waits beside the box on map 4 where the first portal of map 1 leads.
    Set-Char $charId 'Lv = 200, ecLv = 20, HP = 30000, Str = 2000, Dex = 2000, Esp = 2000, Spt = 2000, money = 1000000, cmap = 1, x = 5440, z = 9960'
    Set-Char $otherId "cmap = 4, x = $(20 * $boxX), z = $(20 * $boxZ)"
    Start-Zone
    $watch = Start-Process (Join-Path $bin 'nage64_login_server.exe') "--probe-full $Address 300 100 test64b test64b --slot $slot --hold 75" -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\watch.log"
    $script:procs += $watch
    Start-Sleep -Milliseconds 2500
    $o = Invoke-Probe "--tour $root\dist\data"
    $r = "$($o | Select-String 'PROBE-TOUR\] (PASS|FAIL)')"; Write-Host "  $r"
    Assert ($r -match 'PASS') 'every box within reach leads to the right map or is refused for the right reason'
    $maps = if ($r -match 'maps=(\S+)') { $Matches[1] -split ',' } else { @() }
    $missing = 1..31 | Where-Object { "$_" -notin $maps }
    Assert ("$missing" -eq '7 11 18 23 24 25 26 27 28') "maps not reached: $missing"
    Assert ($r -match 'trips=[1-9]') 'stations work'
    Assert ("$($o | Select-String 'map=4 ')" -match 'players=1') 'the one who arrives sees the one who waits'
    Start-Sleep -Milliseconds 800
    $seen = @(Get-Content "$work\watch.log" | Select-String 'PROBE-SEEN\] (.*)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    $visits = @($o | Select-String 'TOUR\] map=4 .*players=1').Count # others arrive far from there
    Write-Host "  met on map 4: $visits times, seen: $($seen -join ', ')"
    Assert (@($seen -eq "appears $name").Count -eq $visits -and $visits -gt 0 -and @($seen -eq "leaves $name").Count -eq @($seen -eq "appears $name").Count) 'the one who waits sees the other come and go each time'
    $at = if ($r -match ' at=(\d+)') { [int]$Matches[1] } else { 0 }
    Assert ([int](Get-Column 'cmap') -eq $at) "map $at is saved"
    Assert ("$(Invoke-Probe '--state' | Select-String 'PROBE-STATE')" -match " map=$at ") 'and entering again leads there'
    Assert ([long](Get-Column 'CAST(money AS bigint)') -lt 1000000) 'trips were paid for'
    Stop-Zone

    Set-Char $charId 'Lv = 60, ecLv = 1, HP = 30000, cmap = 1, x = 5440, z = 9960, money = 1000000'
    Start-Zone
    $r = "$(Invoke-Probe "--tour $root\dist\data" | Select-String 'PROBE-TOUR\] (PASS|FAIL)')"; Write-Host "  $r"
    Assert ($r -match 'PASS' -and $r -match 'maps=\S*\b11\b') 'level 60 gets into map 11'
    Assert ($r -match 'refused=[1-9]' -and $r -notmatch 'maps=\S*\b(12|15|21)\b') 'and not into the maps above it'
    Stop-Zone

    Set-Char $charId 'Lv = 1, ecLv = 1, HP = 40, cmap = 1, x = 5440, z = 9960, money = 0'
    Start-Zone
    $r = "$(Invoke-Probe "--tour $root\dist\data" | Select-String 'PROBE-TOUR\] (PASS|FAIL)|PROBE-TOUR\] .*station')"; Write-Host "  $r"
    Assert ($r -match 'the trip was refused') 'without money there is no trip'
    Assert ([int](Get-Column 'cmap') -eq 1) 'level 1 stays on map 1'
    Stop-Zone

    # Verify station-only map 7 (crime) directly via Gate Railman from map 1
    Set-Char $charId 'Lv = 200, ecLv = 20, HP = 30000, cmap = 1, x = 5440, z = 9960, money = 1000000'
    Start-Zone
    $r = "$(Invoke-Probe "--tour $root\dist\data --ride-to 7" | Select-String 'PROBE-TOUR\] (PASS|FAIL)')"; Write-Host "  $r"
    Assert ($r -match 'PASS' -and $r -match 'at=7' -and $r -match 'trips=1') 'station train reaches map 7 (crime)'
    Assert ([int](Get-Column 'cmap') -eq 7 -and [long](Get-Column 'CAST(money AS bigint)') -eq 990000) 'map 7 and train fare (10000) are saved'
    Stop-Zone

    }
    if ($Part -ne 'tours') {
    Stop-Zone
    Set-Char $charId "HP = 1, Lv = 40, Str = 20, Dex = 10, money = 1000000, cmap = 10, x = $(20 * $deadX), z = $(20 * $deadZ)"
    Start-Zone
    $o = Invoke-Probe '--combat --kills 0 --die'
    Write-Host "  $($o | Select-String 'PROBE-REVIVE|PROBE-COMBAT')"
    Assert ("$o" -match 'PROBE-REVIVE\] map=2 lost=50000' -and "$o" -match 'died=1 revived=1') 'who dies in a dungeon wakes up on another map'
    Start-Sleep -Milliseconds 1200
    Assert ([int](Get-Column 'cmap') -eq 2 -and [int](Get-Column 'x') -eq 14700 -and [int](Get-Column 'z') -eq 10500) 'at the place the map names'
    Assert ([long](Get-Column 'CAST(money AS bigint)') -eq 950000) 'and has paid for it'
    }
} finally {
    Stop-Zone
    if ($mine) { Invoke-Sql "DELETE CharInfo WHERE (charPropID = $charId AND charName = '$name') OR (charPropID = $otherId AND charName = '$otherName')" | Out-Null }
}
if ($script:failed) { Write-Host "[maps] $script:failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[maps] PASS'
