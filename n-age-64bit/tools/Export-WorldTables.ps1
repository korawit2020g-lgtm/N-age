<#
Reads the game's own tables and writes the files the server loads: world_spawns.tsv, npc_shops.tsv and
items.tsv, and for combat monsters.tsv, levels.tsv, skills.tsv, acts.tsv, item_stats.tsv, specials.tsv
and drops.tsv. Only SELECTs run on the database.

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
# Combat. Numbers go out as the original server reads them; the rules are in src/combat_rules.cpp.
function Get-Table([string]$header, [string]$sql, [scriptblock]$row) {
    $lines = New-Object Collections.Generic.List[string]
    $lines.Add($header.Replace(' ', "`t"))
    foreach ($r in (Get-Rows $sql)) { $line = & $row $r; if ($line) { $lines.Add($line) } }
    , $lines
}
$asRow = { param($r) $r.ItemArray -join "`t" }
$monsterLines = Get-Table 'name model hp level exp ap max_addap dp dodge martial find run attack_ms respawn_ms flee drops' `
    ('SELECT propid, level, exp, ap, max_addap, dp, dodge, martial, find_dist, run_dist, attack_time, response_time, RunAwayPer, norm_drop ' +
     'FROM dbo.npcinfo WHERE attribute <> 15 AND store = 0 ORDER BY propid') `
    { param($r) $n = $info[[int]$r.propid]; (@($n.Name, $n.Model, $n.Hp) + $r.ItemArray[1..13]) -join "`t" }
$levelLines = Get-Table 'level next_exp' 'SELECT lv, nexp FROM dbo.ExpInfo ORDER BY lv' $asRow
# gain_*: experience for one use, prob_*: how often one counts. The original keeps the low 16 bits of a gain.
$skillLines = Get-Table 'level gain_martial gain_dodge gain_brandish gain_tactic gain_chakra gain_prana gain_luck prob_martial prob_brandish prob_chakra prob_prana prob_tactic' @'
SELECT t.level, m.g & 65535, d.g & 65535, b.g & 65535, t.g & 65535, c.g & 65535, p.g & 65535, f.g, m.n, b.n, c.n, p.n, t.n
FROM (SELECT level, MAX(getexp) g, MAX(prob_mb) n FROM dbo.TacticInfo GROUP BY level) t
JOIN (SELECT level, MAX(getexp) g, MAX(nprob) n FROM dbo.MartialInfo GROUP BY level) m ON m.level = t.level
JOIN (SELECT level, MAX(getexp) g FROM dbo.DodgeInfo GROUP BY level) d ON d.level = t.level
JOIN (SELECT level, MAX(getexp) g, MAX(nprob) n FROM dbo.BrandishInfo GROUP BY level) b ON b.level = t.level
JOIN (SELECT level, MAX(getexp) g, MAX(nprob) n FROM dbo.ChakraInfo GROUP BY level) c ON c.level = t.level
JOIN (SELECT level, MAX(getexp) g, MAX(nprob) n FROM dbo.PranaInfo GROUP BY level) p ON p.level = t.level
JOIN (SELECT lv, MAX(getexp) g FROM dbo.FortuneInfo GROUP BY lv) f ON f.lv = t.level
ORDER BY t.level
'@ $asRow
$actLines = Get-Table 'act special skill need_level add_ap min_ap crit_bonus crit_chance' `
    'SELECT act_no, spact_no, need_skill, need_sk_lv, add_ap, min_ap, over_heat, over_heat_prob FROM dbo.ActInfo ORDER BY act_no' $asRow
$bonuses = 'attack defence add_Str add_Dex add_INT add_esp add_spt wAddHp wAddSp bAddSt bAddAp bAddDp bAddMartial bAddBrandish bAddDodge bAddTactic ' +
    'add_chakra add_prana bAddHitPer bAddDefPer bAddApPer att_spec_ratio'
$statSql = ($bonuses.Split(' ') | ForEach-Object { "CAST($_ AS int)" }) -join ', '
$statLines = Get-Table ('item attack defence str dex int esp spt hp sp stm ap dp martial brandish dodge tactic chakra prana hit_pct def_pct ap_pct ratio ' +
    'use_hp use_sp use_stm') ("SELECT CAST(ItemID AS int), $statSql, CAST(HP AS int), CAST(SP AS int), CAST(stamina AS int), " +
    'CAST(att_spec_flag AS int) FROM dbo.iteminfo ORDER BY ItemID') `
    { param($r) $v = $r.ItemArray; if ($v[26] -eq 0) { $v[22] = 0 }; $v = $v[0..25]
      if (@($v[1..25] | Where-Object { $_ -ne 0 }).Count) { $v -join "`t" } }
# Specials of the four classes in one table. Martial and weapon ones have a duration where the others have a cooldown.
$needs = @{}
foreach ($r in (Get-Rows 'SELECT 6 skill, EspCesAct_No a, NeedCesAct_No b, Need_Point n FROM dbo.EspCesNeedLearn UNION ALL SELECT 7, EspPesAct_No, NeedPesAct_No, Need_Point FROM dbo.EspPesNeedLearn ORDER BY 1, 2, 3')) {
    $k = "$($r.skill)|$($r.a)"; $needs[$k] = (@($needs[$k]) + "$($r.b):$($r.n)" | Where-Object { $_ }) -join ','
}
$effects = @{}
foreach ($r in (Get-Rows 'SELECT u.UseEffect_No, u.Need_Point, e.* FROM dbo.EspUseEffect u JOIN dbo.EspEffect e ON e.EspEffect_No = u.EspEffect_No ORDER BY u.UseEffect_No, u.EspEffect_No')) {
    $v = @($r.EffectNo, $r.Need_Point, $r.EffectProbBase, $r.EffectProbUp, $r.EffectValueBase, $r.EffectValueUp, $r.KeepTimeBase, $r.KeepTimeUp)
    $v += 1..10 | ForEach-Object { $r["DisableEffectNo{0:D2}" -f $_] } | Where-Object { [int]$_ -ne 0 }
    $k = "$($r.UseEffect_No)"; $text = ($v | ForEach-Object { ([double]$_).ToString('0.####', $inv) }) -join ':'
    $effects[$k] = (@($effects[$k]) + $text | Where-Object { $_ }) -join ','
}
$weaponSql = 'SELECT {0} skill, Spact_No no, 0 kind, CASE WHEN {0} = 0 AND Spact_No IN (8, 9) THEN 1 ELSE 0 END passive, 0 tree, 0 target, need_sk_lv need_level, ' +
    '0 need_blv, 1 blv_step, Max_Spact_PT max_level, Effect effect, Max_Delay max_delay, Base_Ap_Per ap, Up_AP ap_up, Up_DP dp_up, Up_Speed speed_up, Need_SP sp, Up_Need_SP sp_up, ' +
    'Delay cool, Up_Delay cool_up, CASE WHEN Dist > H_Range AND Dist > V_Range THEN Dist WHEN H_Range > V_Range THEN H_Range ELSE V_Range END length, 0 length_up, ' +
    '0 scope, 0 scope_up, Dice dice, Up_Dice dice_up, 0 uses FROM dbo.{1}'
$mindSql = 'SELECT {0}, {1}Act_No, Attribute, Passive, SkillTree, TargetEspAct, need_skill_lv, need_blv, CASE WHEN EnableIncPntBLv > 0 THEN EnableIncPntBLv ELSE 1 END, maxSpactPt, ' +
    '0, 0, ApPerBase, ApPerUp, 0, 0, NeedSpBase, NeedSpUp, CoolDownTimeBase, CoolDownTimeUp, LengthBase, LengthUp, ScopeBase, ScopeUp, DiceBase, DiceUp, UseEffect_No FROM dbo.{1}Act'
$specialLines = Get-Table ('skill no kind passive tree target need_level need_blv blv_step max_level effect max_delay ap ap_up dp_up speed_up sp sp_up cool cool_up ' +
    'length length_up scope scope_up dice dice_up needs effects') `
    ((($weaponSql -f 0, 'SpMsInfo'), ($weaponSql -f 2, 'SpBrInfo'), ($mindSql -f 6, 'EspCes'), ($mindSql -f 7, 'EspPes')) -join ' UNION ALL ') `
    { param($r) $v = @($r.ItemArray[0..25] | ForEach-Object { ([double]$_).ToString('0.####', $inv) })
      $n = $needs["$($v[0])|$($v[1])"]; $e = $effects["$($r.ItemArray[26])"]
      ($v + $(if ($n) { $n } else { '-' }) + $(if ($e) { $e } else { '-' })) -join "`t" }
$dropLines = Get-Table 'group item prob min max' 'SELECT dropid, itemid, prob, minMoney, maxMoney FROM dbo.NpcDrop ORDER BY dropid, di' $asRow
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

Write-Table 'monsters.tsv' $monsterLines
Write-Table 'levels.tsv' $levelLines
Write-Table 'skills.tsv' $skillLines
Write-Table 'acts.tsv' $actLines
Write-Table 'item_stats.tsv' $statLines
Write-Table 'specials.tsv' $specialLines
Write-Table 'drops.tsv' $dropLines
Write-Table 'items.tsv' $itemLines
Write-Table 'npc_shops.tsv' $shopLines
Write-Table 'world_spawns.tsv' $spawns # last: the server reloads when this one changes
foreach ($s in ($skipped.Keys | Sort-Object)) { Write-Host "left out, the client has no such model there: $s" }
