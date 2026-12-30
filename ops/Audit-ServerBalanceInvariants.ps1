param(
    [string]$SqlServer = '.\NAGE',
    [string]$Database = 'NAGE'
)

$ErrorActionPreference = 'Stop'

$conStr = "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$cn = New-Object System.Data.SqlClient.SqlConnection($conStr)
$cn.Open()

$failures = 0
$passed = 0

function Invoke-Table([string]$sql) {
    $cmd = $cn.CreateCommand()
    $cmd.CommandTimeout = 30
    $cmd.CommandText = $sql
    $r = $cmd.ExecuteReader()
    $rows = New-Object System.Collections.Generic.List[object]
    try {
        while ($r.Read()) {
            $obj = [ordered]@{}
            for ($i = 0; $i -lt $r.FieldCount; $i++) {
                $name = $r.GetName($i)
                $val = if ($r.IsDBNull($i)) { $null } else { $r.GetValue($i) }
                if ($val -is [string]) { $val = $val.Trim() }
                $obj[$name] = $val
            }
            $rows.Add([pscustomobject]$obj)
        }
    } finally {
        $r.Close()
    }
    return ,$rows
}

function Report-Check([string]$name, [bool]$ok, [string]$detail) {
    if ($ok) {
        $script:passed++
        Write-Output ("PASS [{0}] {1}" -f $name, $detail)
    } else {
        $script:failures++
        Write-Output ("FAIL [{0}] {1}" -f $name, $detail)
    }
}

try {
    # Check 1: DROP_CAP_50 (NpcDrop & BossDrop <= 50 rows/dropid, 0 orphan itemids)
    $npcCap = Invoke-Table "SELECT dropid, COUNT(*) AS cnt FROM dbo.NpcDrop GROUP BY dropid HAVING COUNT(*) > 50"
    $bossCap = Invoke-Table "SELECT dropid, COUNT(*) AS cnt FROM dbo.BossDrop GROUP BY dropid HAVING COUNT(*) > 50"
    $npcOrphan = Invoke-Table "SELECT COUNT(*) AS cnt FROM dbo.NpcDrop d LEFT JOIN dbo.iteminfo i ON i.ItemID = d.itemid WHERE i.ItemID IS NULL"
    $bossOrphan = Invoke-Table "SELECT COUNT(*) AS cnt FROM dbo.BossDrop d LEFT JOIN dbo.iteminfo i ON i.ItemID = d.itemid WHERE i.ItemID IS NULL"
    $npcMax = Invoke-Table "SELECT ISNULL(MAX(c),0) AS m FROM (SELECT COUNT(*) AS c FROM dbo.NpcDrop GROUP BY dropid) x"
    $bossMax = Invoke-Table "SELECT ISNULL(MAX(c),0) AS m FROM (SELECT COUNT(*) AS c FROM dbo.BossDrop GROUP BY dropid) x"

    $c1Ok = ($npcCap.Count -eq 0) -and ($bossCap.Count -eq 0) -and ([int]$npcOrphan[0].cnt -eq 0) -and ([int]$bossOrphan[0].cnt -eq 0)
    $c1Detail = "NpcDrop max={0}/50 orphans={1}; BossDrop max={2}/50 orphans={3}" -f $npcMax[0].m, $npcOrphan[0].cnt, $bossMax[0].m, $bossOrphan[0].cnt
    if ($npcCap.Count -gt 0) {
        $c1Detail += "; NpcDrop over50=" + (($npcCap | ForEach-Object { "$($_.dropid):$($_.cnt)" }) -join ',')
    }
    if ($bossCap.Count -gt 0) {
        $c1Detail += "; BossDrop over50=" + (($bossCap | ForEach-Object { "$($_.dropid):$($_.cnt)" }) -join ',')
    }
    Report-Check 'DROP_CAP_50' $c1Ok $c1Detail

    # Check 2: LV300_EXP_REACHABLE (max spawned regular mob >= 297, ExpInfo covers 1..300)
    $mobMaxSql = @"
WITH N AS (
    SELECT npc_id1 AS nid FROM dbo.NpcPos WHERE npc_id1 > 0
    UNION SELECT npc_id2 FROM dbo.NpcPos WHERE npc_id2 > 0
    UNION SELECT npc_id3 FROM dbo.NpcPos WHERE npc_id3 > 0
    UNION SELECT npc_id4 FROM dbo.NpcPos WHERE npc_id4 > 0
    UNION SELECT npc_id5 FROM dbo.NpcPos WHERE npc_id5 > 0
    UNION SELECT npc_id6 FROM dbo.NpcPos WHERE npc_id6 > 0
    UNION SELECT npc_id7 FROM dbo.NpcPos WHERE npc_id7 > 0
    UNION SELECT npc_id8 FROM dbo.NpcPos WHERE npc_id8 > 0
    UNION SELECT npc_id9 FROM dbo.NpcPos WHERE npc_id9 > 0
    UNION SELECT npc_id10 FROM dbo.NpcPos WHERE npc_id10 > 0
)
SELECT ISNULL(MAX(n.level), 0) AS max_lv
FROM dbo.npcinfo n
JOIN N p ON p.nid = n.propid
WHERE n.exp > 0 AND n.spec_drop = 0
"@
    $mobMax = Invoke-Table $mobMaxSql
    $expInfo = Invoke-Table "SELECT MIN(lv) AS min_lv, MAX(lv) AS max_lv, COUNT(*) AS cnt FROM dbo.ExpInfo WHERE lv BETWEEN 1 AND 300"
    $maxMobLv = [int]$mobMax[0].max_lv
    $expMin = [int]$expInfo[0].min_lv
    $expMax = [int]$expInfo[0].max_lv
    $expCnt = [int]$expInfo[0].cnt
    $c2Ok = ($maxMobLv -ge 297) -and ($expMin -eq 1) -and ($expMax -eq 300) -and ($expCnt -eq 300)
    Report-Check 'LV300_EXP_REACHABLE' $c2Ok ("max_regular_mob_lv={0} (>=297); ExpInfo lv={1}..{2} cnt={3}/300" -f $maxMobLv, $expMin, $expMax, $expCnt)

    # Check 3: SKILL_DICE_ACCURACY
    $badBr = Invoke-Table "SELECT Spact_No, Dice, Up_Dice FROM dbo.SpBrInfo WHERE Spact_No IN (3,5,6,7,8,9,10) AND (Dice < 150 OR Dice > 255 OR Up_Dice < 5.0)"
    $cntBr = Invoke-Table "SELECT COUNT(*) AS c FROM dbo.SpBrInfo WHERE Spact_No IN (3,5,6,7,8,9,10)"
    $badMs = Invoke-Table "SELECT Spact_No, Dice, Up_Dice FROM dbo.SpMsInfo WHERE Spact_No IN (4,5,6) AND (Dice < 150 OR Dice > 255 OR Up_Dice < 5.0)"
    $cntMs = Invoke-Table "SELECT COUNT(*) AS c FROM dbo.SpMsInfo WHERE Spact_No IN (4,5,6)"
    $badCes = Invoke-Table "SELECT EspCesAct_No, DiceBase FROM dbo.EspCesAct WHERE ApPerBase > 0 AND DiceBase > 0 AND DiceBase < 150"
    $badPes = Invoke-Table "SELECT EspPesAct_No, DiceBase FROM dbo.EspPesAct WHERE ApPerBase > 0 AND DiceBase > 0 AND DiceBase < 150"
    $c3Ok = ($cntBr[0].c -eq 7) -and ($badBr.Count -eq 0) -and ($cntMs[0].c -eq 3) -and ($badMs.Count -eq 0) -and ($badCes.Count -eq 0) -and ($badPes.Count -eq 0)
    $c3Detail = "SpBr bad={0} (rows={1}/7); SpMs bad={2} (rows={3}/3); EspCes bad={4}; EspPes bad={5}" -f $badBr.Count, $cntBr[0].c, $badMs.Count, $cntMs[0].c, $badCes.Count, $badPes.Count
    if ($badBr.Count -gt 0) { $c3Detail += "; Br=" + (($badBr | ForEach-Object { "$($_.Spact_No):$($_.Dice)/$($_.Up_Dice)" }) -join ',') }
    if ($badMs.Count -gt 0) { $c3Detail += "; Ms=" + (($badMs | ForEach-Object { "$($_.Spact_No):$($_.Dice)/$($_.Up_Dice)" }) -join ',') }
    if ($badCes.Count -gt 0) { $c3Detail += "; Ces=" + (($badCes | ForEach-Object { "$($_.EspCesAct_No):$($_.DiceBase)" }) -join ',') }
    if ($badPes.Count -gt 0) { $c3Detail += "; Pes=" + (($badPes | ForEach-Object { "$($_.EspPesAct_No):$($_.DiceBase)" }) -join ',') }
    Report-Check 'SKILL_DICE_ACCURACY' $c3Ok $c3Detail

    # Check 4: UPGRADE_NO_ZERO_SLOTS (add1..add6: addN_1 > 0 and addN_10 = 0)
    $upgConds = @(1..6 | ForEach-Object { "(ISNULL(add${_}_1,0) > 0 AND ISNULL(add${_}_10,0) = 0)" }) -join ' OR '
    $badUpg = Invoke-Table "SELECT ItemID FROM dbo.UpgradeInfo WHERE $upgConds"
    $c4Ok = ($badUpg.Count -eq 0)
    $c4Detail = "zero_slot_items={0}" -f $badUpg.Count
    if ($badUpg.Count -gt 0) {
        $c4Detail += " ids=" + (($badUpg | ForEach-Object { "$($_.ItemID)" }) -join ',')
    }
    Report-Check 'UPGRADE_NO_ZERO_SLOTS' $c4Ok $c4Detail

    # Check 5: ATTO_ENDGAME_RATES (dropid 13..17, itemid 45516 share between 3.0% and 15.0%)
    $attoSql = @"
SELECT d.dropid,
       SUM(CASE WHEN d.itemid = 45516 THEN CAST(d.prob AS BIGINT) ELSE 0 END) AS atto_prob,
       SUM(CAST(d.prob AS BIGINT)) AS total_prob
FROM dbo.NpcDrop d
WHERE d.dropid IN (13,14,15,16,17)
GROUP BY d.dropid
ORDER BY d.dropid
"@
    $attoRows = Invoke-Table $attoSql
    $attoBad = New-Object System.Collections.Generic.List[string]
    $attoParts = New-Object System.Collections.Generic.List[string]
    foreach ($dId in 13..17) {
        $row = $attoRows | Where-Object { [int]$_.dropid -eq $dId } | Select-Object -First 1
        if (-not $row -or [double]$row.total_prob -le 0) {
            $attoBad.Add("${dId}:MISSING")
            $attoParts.Add("${dId}:MISSING")
            continue
        }
        $pct = ([double]$row.atto_prob * 100.0) / [double]$row.total_prob
        $attoParts.Add(("{0}:{1:N2}%" -f $dId, $pct))
        if ($pct -lt 3.0 -or $pct -gt 15.0) {
            $attoBad.Add(("{0}:{1:N2}%" -f $dId, $pct))
        }
    }
    $c5Ok = ($attoBad.Count -eq 0)
    $c5Detail = ($attoParts -join ', ')
    if ($attoBad.Count -gt 0) { $c5Detail += " (out_of_range=" + ($attoBad -join ',') + ")" }
    Report-Check 'ATTO_ENDGAME_RATES' $c5Ok $c5Detail

    # Check 6: BOSS_SANITY (spawned spec_drop > 0: hp >= 1000000, ap <= 3000; blood I 32001: ap=100, dp=10)
    $bossSql = @"
WITH N AS (
    SELECT npc_id1 AS nid FROM dbo.NpcPos WHERE npc_id1 > 0
    UNION SELECT npc_id2 FROM dbo.NpcPos WHERE npc_id2 > 0
    UNION SELECT npc_id3 FROM dbo.NpcPos WHERE npc_id3 > 0
    UNION SELECT npc_id4 FROM dbo.NpcPos WHERE npc_id4 > 0
    UNION SELECT npc_id5 FROM dbo.NpcPos WHERE npc_id5 > 0
    UNION SELECT npc_id6 FROM dbo.NpcPos WHERE npc_id6 > 0
    UNION SELECT npc_id7 FROM dbo.NpcPos WHERE npc_id7 > 0
    UNION SELECT npc_id8 FROM dbo.NpcPos WHERE npc_id8 > 0
    UNION SELECT npc_id9 FROM dbo.NpcPos WHERE npc_id9 > 0
    UNION SELECT npc_id10 FROM dbo.NpcPos WHERE npc_id10 > 0
)
SELECT n.propid, RTRIM(n.k_name) AS k_name, n.hp, n.ap, n.dp
FROM dbo.npcinfo n
JOIN N p ON p.nid = n.propid
WHERE n.spec_drop > 0
ORDER BY n.propid
"@
    $bossRows = Invoke-Table $bossSql
    $badBoss = @($bossRows | Where-Object { ([int64]$_.hp -lt 1000000) -or ([int]$_.ap -gt 3000) })
    $blood1 = Invoke-Table "SELECT propid, ap, dp FROM dbo.npcinfo WHERE propid = 32001"
    $blood1Ok = ($blood1.Count -eq 1) -and ([int]$blood1[0].ap -eq 100) -and ([int]$blood1[0].dp -eq 10)
    $c6Ok = ($bossRows.Count -gt 0) -and ($badBoss.Count -eq 0) -and $blood1Ok
    $c6Detail = "spawned_bosses={0} bad={1}; bloodI_ap={2} bloodI_dp={3}" -f $bossRows.Count, $badBoss.Count, $(if ($blood1.Count -eq 1) { $blood1[0].ap } else { 'MISSING' }), $(if ($blood1.Count -eq 1) { $blood1[0].dp } else { 'MISSING' })
    if ($badBoss.Count -gt 0) {
        $c6Detail += "; bad_ids=" + (($badBoss | ForEach-Object { "$($_.propid)(hp=$($_.hp),ap=$($_.ap))" }) -join ',')
    }
    Report-Check 'BOSS_SANITY' $c6Ok $c6Detail

    # Check 7: MAP_ENGLISH_NAMES (all 31 rows mid 1..31 non-empty printable ASCII)
    $mapRows = Invoke-Table "SELECT mid, RTRIM(mapname) AS mapname FROM dbo.mapprop WHERE mid BETWEEN 1 AND 31 ORDER BY mid"
    $badMaps = New-Object System.Collections.Generic.List[string]
    foreach ($m in $mapRows) {
        $nm = [string]$m.mapname
        $isAscii = ($nm.Length -gt 0) -and ($nm -match '^[\x20-\x7E]+$')
        if (-not $isAscii) {
            $badMaps.Add("$($m.mid):'$nm'")
        }
    }
    $c7Ok = ($mapRows.Count -eq 31) -and ($badMaps.Count -eq 0)
    $c7Detail = "maps={0}/31 non_ascii_or_empty={1}" -f $mapRows.Count, $badMaps.Count
    if ($badMaps.Count -gt 0) { $c7Detail += " bad=" + ($badMaps -join ',') }
    Report-Check 'MAP_ENGLISH_NAMES' $c7Ok $c7Detail

    Write-Output ("SUMMARY: PASS={0} FAIL={1}" -f $passed, $failures)
    if ($failures -gt 0) { exit 1 } else { exit 0 }
} finally {
    $cn.Close()
}
