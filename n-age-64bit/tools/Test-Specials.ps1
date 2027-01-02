<#
Lets a fresh character of each of the four classes learn a special, put a buff on itself and fight with a special
in NAGE_TEST, then checks that the database holds the special levels and the buffs that are kept.
Uses its own address, its own three processes and its own character, and deletes the character at the end.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.8')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-specials-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii

$slot = 4; $charId = 199001 * 4 + $slot - 1; $name = 'S{0:D6}' -f (Get-Random -Maximum 999999)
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
function Get-Column([string]$column) { Invoke-Sql "SELECT $column FROM CharInfo WHERE charPropID = $charId" }

# At class skill 60 a character has 52 points. known: number=level of what it has learned already.
$classes = @(
    @{ job = 0; what = 'martial';  known = @{ 1 = 3; 7 = 10 };  learn = 4;  selfAct = 45;  act = 52;  marks = $true;  kept = 1 },
    @{ job = 2; what = 'weapon';   known = @{ 1 = 3; 4 = 10 };  learn = 5;  selfAct = 69;  act = 72;  marks = $true;  kept = 1 },
    @{ job = 6; what = 'chakra';   known = @{ 24 = 5; 15 = 10 }; learn = 1; selfAct = 368; act = 348; marks = $true;  kept = 0 },
    @{ job = 7; what = 'prana';    known = @{ 13 = 3; 1 = 10 };  learn = 10; selfAct = 620; act = 562; marks = $false; kept = 0 })
try {
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID = $charId") -ne 0) { throw "character $charId already exists" }
    Start-Zone
    Assert ("$(Invoke-Probe "--create $name --state")" -match 'PROBE-CREATE\] PASS') 'a new character is made'
    foreach ($c in $classes) {
        Stop-Zone
        $levels = New-Object byte[] 32; $spent = 0
        foreach ($k in $c.known.Keys) { $levels[$k - 1] = $c.known[$k]; $spent += $c.known[$k] }
        $skills = New-Object byte[] 52
        foreach ($i in $c.job, 3) { [BitConverter]::GetBytes(60000000).CopyTo($skills, 4 * $i) } # the class skill and tactic
        $hex = { param($b) '0x' + [BitConverter]::ToString($b).Replace('-', '') }
        Invoke-Sql ("UPDATE CharInfo SET baseskill = $($c.job), Lv = 60, Exp = 1000000, Str = 60, Dex = 500, Esp = 60, Spt = 200, [Int] = 200, HP = 3000, SP = 3000, x = 4310, z = 11000, " +
            "cskill = $(& $hex $skills), pskill = $(& $hex $levels), skpoint = $(52 - $spent), natt = 0 WHERE charPropID = $charId") | Out-Null
        Start-Zone
        $o = Invoke-Probe "--combat --kills 1 --learn $($c.learn) --self-act $($c.selfAct) --act $($c.act)"
        $r = "$($o | Select-String 'PROBE-COMBAT')"; $s = "$($o | Select-String 'PROBE-SPECIAL')"; Write-Host "  $r"; Write-Host "  $s"
        Assert ($r -match 'PASS' -and $s -match 'special_hits=[1-9]') "$($c.what): specials hit and a monster falls"
        Assert ($s -match 'learned=1 ') "$($c.what): special $($c.learn) is learned"
        Assert ($s -match 'key_set=1 ') "$($c.what): it goes on F2"
        Assert ($s -match 'buffs=[1-9]') "$($c.what): the character has its buff"
        if ($c.marks) { Assert ($s -match 'marks=[1-9]') "$($c.what): the special leaves its mark on the monster" }
        Assert ($s -match 'sp=(\d+)->(\d+)' -and [int]$Matches[2] -lt [int]$Matches[1]) "$($c.what): specials cost SP"
        Start-Sleep -Milliseconds 1500
        Assert ((Get-Column "CAST(SUBSTRING(pskill, $($c.learn), 1) AS int)") -eq 1 -and (Get-Column 'skpoint') -eq 51 - $spent) "$($c.what): what it learned is saved"
        Assert ((Get-Column 'CAST(SUBSTRING(skey, 2, 1) AS int)') -eq $c.learn) "$($c.what): the key is saved"
        Assert ((Get-Column 'natt') -eq $c.kept) "$($c.what): $($c.kept) buff(s) are saved"
        if ($c.kept) {
            $s = "$(Invoke-Probe '--combat --kills 0' | Select-String 'PROBE-SPECIAL')"
            Assert ($s -match 'buffs=1 ') "$($c.what): the buff is still there after coming back"
        }
    }
} finally {
    Stop-Zone
    Invoke-Sql "DELETE CharInfo WHERE charPropID = $charId AND charName = '$name'" | Out-Null
}
if ($script:failed) { Write-Host "[specials] $script:failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[specials] PASS'
