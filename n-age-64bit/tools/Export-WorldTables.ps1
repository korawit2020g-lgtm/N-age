<#
Reads the game's own tables (NpcPos, npcinfo, StoreItem, iteminfo) and writes the three files the
server loads: world_spawns.tsv, npc_shops.tsv and items.tsv. Only SELECTs run on the database.

  .\Export-WorldTables.ps1 -Server .\SQLEXPRESS -ClientDir C:\Nage9-Test64
#>
[CmdletBinding()]
param(
    [string]$Server = '.\SQLEXPRESS',
    [string]$Database = 'NAGE_TEST',
    [string]$ClientDir = 'C:\Nage9-Test64',
    [string]$OutDir = ''
)
$ErrorActionPreference = 'Stop'
if ($OutDir -eq '') { $OutDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'dist\data' }
$inv = [Globalization.CultureInfo]::InvariantCulture
$thai = [Text.Encoding]::GetEncoding(874)

$conn = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=$Database;Integrated Security=SSPI"
$conn.Open()
function Get-Rows([string]$sql) {
    $cmd = $conn.CreateCommand(); $cmd.CommandText = $sql; $cmd.CommandTimeout = 60
    $t = New-Object Data.DataTable
    $r = $cmd.ExecuteReader(); $t.Load($r); $r.Close()
    , $t.Rows
}
# Names are Thai bytes inside Chinese columns, so they are read as bytes.
function ConvertTo-Name($bytes) { ($thai.GetString($bytes) -replace '[\x00-\x1F\u0080-\u009F\uFFFD]', ' ').Trim() }
function Write-Table([string]$name, $lines) {
    $path = Join-Path $OutDir $name
    [IO.File]::WriteAllText("$path.tmp", ($lines -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
    Move-Item -Force "$path.tmp" $path
    Write-Host ("{0}: {1} rows" -f $name, ($lines.Count - 1))
}

# Models each map of the client can draw; anything else crashes it.
$d = [IO.File]::ReadAllBytes((Join-Path $ClientDir 'CharacterInfobyMap.tbl'))
$columns = [BitConverter]::ToInt32($d, 0)
$cells = New-Object Collections.Generic.List[string]
for ($at = 8; $at -lt $d.Length; $at += 1 + $d[$at]) {
    $s = ''; for ($i = 1; $i -le $d[$at]; $i++) { $s += [char](($d[$at + $i] - 0x64) -band 255) }
    $cells.Add($s)
}
$models = @{}
for ($m = 1; $m -le 31; $m++) {
    $models[$m] = @{}
    foreach ($c in $cells.GetRange($columns * ($m + 1) + 2, $columns - 2)) { $v = 0; if ([int]::TryParse($c, [ref]$v) -and $v -ge 0) { $models[$m][$v] = 1 } }
}

$info = @{}
foreach ($r in (Get-Rows 'SELECT propid, CAST(k_name AS varbinary(40)) n, attribute, hp, model_index, store, npc_speed FROM dbo.npcinfo')) {
    $name = ConvertTo-Name $r.n
    while ($thai.GetByteCount($name) -gt 16) { $name = $name.Substring(0, $name.Length - 1) }
    if ($name -eq '') { $name = "NPC $($r.propid)" }
    $info[[int]$r.propid] = @{ Name = $name; Monster = ([int]$r.attribute -ne 15 -and [int]$r.store -eq 0); Still = [int]$r.attribute -eq 15
        Hp = [Math]::Max(1, [int64]$r.hp); Model = [int]$r.model_index; Role = [int]$r.store; Speed = [int]$r.npc_speed }
}

$spawns = New-Object Collections.Generic.List[string]
$spawns.Add("kind`tmap`tmodel`tname`thp`tx`tz`tdir`tcount`tradius`tspeed")
$shopAt = @{}   # "name|map" -> store id
$skipped = @{}
function Add-Spawn($n, $map, $x, $z, $dir, $count, $radius) {
    $kind = if ($n.Monster) { 'monster' } else { 'npc' }
    $speed = if ($n.Monster) { [Math]::Max(0.5, $n.Speed / 20.0) } else { 1.9 }
    while ($count -gt 0) {
        $c = [Math]::Min($count, 50); $count -= $c
        $spawns.Add((@($kind, $map, $n.Model, $n.Name, $n.Hp, $x.ToString('0.##', $inv), $z.ToString('0.##', $inv), $dir, $c,
            $radius.ToString('0.##', $inv), $speed.ToString('0.##', $inv)) -join "`t"))
    }
}
foreach ($r in (Get-Rows 'SELECT * FROM dbo.NpcPos ORDER BY map, posindex')) {
    $map = [int]$r.map
    $x0 = [Math]::Min([double]$r.minx, [double]$r.maxx); $x1 = [Math]::Max([double]$r.minx, [double]$r.maxx)
    $z0 = [Math]::Min([double]$r.minz, [double]$r.maxz); $z1 = [Math]::Max([double]$r.minz, [double]$r.maxz)
    for ($k = 1; $k -le 10; $k++) {
        $count = [int]$r["npc_n$k"]; $id = [int]$r["npc_id$k"]
        if ($count -le 0 -or -not $info.ContainsKey($id)) { continue }
        $n = $info[$id]
        if (-not $models[$map].ContainsKey($n.Model)) { $skipped["map $map model $($n.Model) $($n.Name)"] = 1; continue }
        $dir = ([int]$r.dir) -band 31
        if ($n.Still) {
            Add-Spawn $n $map ([double]$r.cx) ([double]$r.cz) $dir $count 0.0
            if ([int]$r.npc_storeid -gt 0) { $shopAt["$($n.Name)|$map"] = @([int]$r.npc_storeid, $n.Role) }
            continue
        }
        # The table gives rectangles and the server roams in circles: cover a long rectangle with a row of them.
        $w = $x1 - $x0; $h = $z1 - $z0
        $short = [Math]::Max(3.0, [Math]::Min($w, $h)); $long = [Math]::Max($w, $h)
        $parts = [int][Math]::Max(1, [Math]::Min($count, [Math]::Floor($long / $short)))
        for ($i = 0; $i -lt $parts; $i++) {
            $share = [int]([Math]::Floor($count * ($i + 1) / $parts) - [Math]::Floor($count * $i / $parts))
            $f = ($i + 0.5) / $parts
            $x = if ($w -ge $h) { $x0 + $w * $f } else { ($x0 + $x1) / 2 }
            $z = if ($w -ge $h) { ($z0 + $z1) / 2 } else { $z0 + $h * $f }
            Add-Spawn $n $map $x $z $dir $share ([Math]::Min(50.0, $short / 2))
        }
    }
}

$items = @{}
$itemLines = New-Object Collections.Generic.List[string]
$itemLines.Add("item`tname`tprice`tstack`tslot`tdurability`tusable")
foreach ($r in (Get-Rows ('SELECT ItemID, CAST(ItemName AS varbinary(60)) n, CAST(Buy_Price AS bigint) price, maxcount, item_part, durability, ' +
        'CASE WHEN item_part = 0 AND (HP > 0 OR SP > 0 OR stamina > 0) THEN 1 ELSE 0 END usable FROM dbo.iteminfo ORDER BY ItemID'))) {
    $tail = @((ConvertTo-Name $r.n), $r.price, [Math]::Max(1, [int]$r.maxcount), $r.item_part, [int]$r.durability) -join "`t"
    $items[[int]$r.ItemID] = $tail
    $itemLines.Add("$($r.ItemID)`t$tail`t$($r.usable)")
}

$stock = @{}
foreach ($r in (Get-Rows 'SELECT storeid, itemid FROM dbo.StoreItem ORDER BY storeid, aindex')) {
    if (-not $stock.ContainsKey([int]$r.storeid)) { $stock[[int]$r.storeid] = New-Object Collections.Generic.List[int] }
    $stock[[int]$r.storeid].Add([int]$r.itemid)
}
$conn.Close()

$shopLines = New-Object Collections.Generic.List[string]
$shopLines.Add("npc`trole`titem`tname`tprice`tstack`tslot`tdurability")
$groups = $shopAt.Keys | Where-Object { $stock.ContainsKey($shopAt[$_][0]) } | Group-Object { $_.Split('|')[0] } | Sort-Object Name
foreach ($g in $groups) {
    # Role 11 is the pharmacy; the client sells its goods under 8. Roles such as 16 and 132 are not plain shops.
    $role = $shopAt[$g.Group[0]][1]; if ($role -eq 11) { $role = 8 }
    if (@(1, 3, 5, 6, 7, 8, 9, 10) -notcontains $role) { continue }
    $byStock = $g.Group | Group-Object { $stock[$shopAt[$_][0]] -join ',' } | Sort-Object Count -Descending
    $first = $true
    foreach ($s in $byStock) {
        # The commonest stock goes under the plain name, others under name@map.
        $names = if ($first) { @($g.Name) } else { $s.Group | ForEach-Object { $_.Replace('|', '@') } | Sort-Object }
        $first = $false
        foreach ($n in $names) { foreach ($i in $stock[$shopAt[$s.Group[0]][0]]) { $shopLines.Add("$n`t$role`t$i`t$($items[$i])") } }
    }
}

Write-Table 'items.tsv' $itemLines
Write-Table 'npc_shops.tsv' $shopLines
Write-Table 'world_spawns.tsv' $spawns # last: the server reloads when this one changes
foreach ($s in ($skipped.Keys | Sort-Object)) { Write-Host "left out, the client has no such model there: $s" }
