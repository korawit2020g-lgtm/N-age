<#
Writes maps.tsv, portals.tsv and stations.tsv: who may enter each map, where the dead come back, the boxes
that lead to another map, and the trips the station attendants sell.

Limits and targets come from the original server's map folder. The boxes come from the client's .fif files,
because the client finds the place of arrival by its own list and crashes when a box is missing there.

  .\Export-MapTables.ps1 -MapDir D:\Server\GameServer\map -ClientDir C:\Nage9-Test64
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$MapDir,
    [string]$ClientDir = 'C:\Nage9-Test64',
    [string]$Server = '.\SQLEXPRESS',
    [string]$Database = 'NAGE_TEST',
    [string]$OutDir = ''
)
$ErrorActionPreference = 'Stop'
if ($OutDir -eq '') { $OutDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'dist\data' }
$inv = [Globalization.CultureInfo]::InvariantCulture
$latin = [Text.Encoding]::GetEncoding(28591)
function Write-Table([string]$name, $lines) {
    $path = Join-Path $OutDir $name
    [IO.File]::WriteAllText("$path.tmp", ($lines -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
    Move-Item -Force "$path.tmp" $path
    Write-Host ("{0}: {1} rows" -f $name, ($lines.Count - 1))
}
function Get-Boxes([byte[]]$d, [int]$at, [int]$count, [int]$size) { # both files: centre, min, max, then somewhere arrival and target
    for ($i = 0; $i -lt $count; $i++) {
        $o = $at + $size * $i
        $f = 0, 8, 12, 20, 24, 32 | ForEach-Object { [BitConverter]::ToSingle($d, $o + $_) }
        $to = if ($size -eq 44) { $o + 36 } else { $o + 60 }
        , @($f + [BitConverter]::ToInt32($d, $to) + [BitConverter]::ToInt32($d, $to + 4))
    }
}

$text = [IO.File]::ReadAllText((Join-Path $MapDir 'map1\mapinfo\mapinfo.txt'), $latin)
$maps = [regex]::Matches($text, '(\S+)\.cub\s*\{([^}]*)\}')
$mapLines = New-Object Collections.Generic.List[string]
$mapLines.Add("map`ttype`tmin_level`tmax_level`tmin_trade`tmax_trade`tdead_map`tdead_x`tdead_z")
$portalLines = New-Object Collections.Generic.List[string]
$portalLines.Add("map`tno`ttarget`tarrival`tx`tz`tmin_x`tmin_z`tmax_x`tmax_z")
$no = 0
foreach ($m in $maps) {
    $no++; $name = $m.Groups[1].Value; $v = @{}
    foreach ($l in $m.Groups[2].Value -split "`n") { $p = $l.Trim() -split '\s+'; if ($p.Count -ge 2) { $v[$p[0]] = $p[1..($p.Count - 1)] } }
    $mapLines.Add((@($no, $v.MAP_TYPE[0].ToLower()) + $v.ENTER_MIN_BLV + $v.ENTER_MAX_BLV + $v.ENTER_MIN_ELV + $v.ENTER_MAX_ELV + $v.EXTRA_MAP_ID + $v.EXTRA_LOGIN_POS) -join "`t")

    $d = [IO.File]::ReadAllBytes((Join-Path $MapDir "map$no\mapfile\$name.cub"))
    $o = 128 + 46
    $o += 4 + 36 * [BitConverter]::ToInt32($d, $o)
    $o += 4 + 24 * [BitConverter]::ToInt32($d, $o)
    $ours = @(Get-Boxes $d ($o + 4) ([BitConverter]::ToInt32($d, $o)) 44)

    $d = [IO.File]::ReadAllBytes((Join-Path $ClientDir "map\$name.fif"))
    $s = $latin.GetString($d); $key = $latin.GetString([BitConverter]::GetBytes(1) + [BitConverter]::GetBytes($no))
    $client = @()
    for ($a = $s.IndexOf($key, [StringComparison]::Ordinal); $a -ge 0; $a = $s.IndexOf($key, $a + 1, [StringComparison]::Ordinal)) {
        $o = $a - 68; if ($o -lt 4) { continue }
        $n = [BitConverter]::ToInt32($d, $o - 4)
        if ($n -lt 1 -or $n -gt 12 -or $o + 84 * $n -gt $d.Length) { continue }
        if (@(0..($n - 1) | Where-Object { [BitConverter]::ToInt32($d, $o + 84 * $_ + 68) -ne $_ + 1 }).Count) { continue }
        $client = @(Get-Boxes $d $o $n 84); break
    }
    if ($client.Count -ne $ours.Count) { Write-Host "map ${no}: $($ours.Count) boxes on the server, $($client.Count) in the client" }
    for ($i = 0; $i -lt [Math]::Min($client.Count, $ours.Count); $i++) {
        $c = $client[$i]; $t = $ours[$i]
        if ($c[7] -ne $t[7]) { Write-Host "map $no box $($i + 1): the client says map $($c[7]), the server $($t[7])" }
        $portalLines.Add((@($no, ($i + 1), $t[7], $t[6]) + ($c[0..5] | ForEach-Object { $_.ToString('0.###', $inv) })) -join "`t")
    }
}

$conn = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=$Database;Integrated Security=SSPI"
$conn.Open()
$cmd = $conn.CreateCommand()
# The table names attendants by an old number; the client opens the window for role 4.
$cmd.CommandText = 'SELECT CAST(i.k_name AS varbinary(40)) n, s.stt_map, s.arr_map, s.arr_x, s.arr_z, s.cost, s.need_lic, s.need_lv FROM dbo.StationInfo s JOIN ' +
    '(SELECT DISTINCT p.map, i.k_name FROM dbo.NpcPos p JOIN dbo.npcinfo i ON i.propid = p.npc_id1 WHERE i.store = 4 AND p.npc_n1 > 0) i ON i.map = s.stt_map ORDER BY s.si'
$stationLines = New-Object Collections.Generic.List[string]
$stationLines.Add("npc`tmap`ttarget`tx`tz`tcost`tneed_trade`tneed_level")
$r = $cmd.ExecuteReader()
while ($r.Read()) {
    $name = [Text.Encoding]::GetEncoding(874).GetString($r['n']).Trim()
    $stationLines.Add((@($name) + (1..7 | ForEach-Object { $r[$_] })) -join "`t")
}
$conn.Close()

Write-Table 'maps.tsv' $mapLines
Write-Table 'portals.tsv' $portalLines
Write-Table 'stations.tsv' $stationLines
