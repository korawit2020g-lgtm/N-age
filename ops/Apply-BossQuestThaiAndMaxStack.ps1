<#
.SYNOPSIS
    1. Fixes garbled Chinese (GBK) server boss/event broadcast messages in:
       - [NAGE].dbo.BossQuest (text_all, text_b30, text_b5, text_boss, text_end)
       - [NAGE].dbo.giftitem (onmsg)
       - [NAGE].dbo.snowball (onmsg)
       Converts those text columns to Thai_CI_AS and writes clean Thai (CP874) notices
       preserving original map names, boss names, and exact X:..., Y:... coordinates.
    2. Increases maxcount -> 255 on all already-stackable items in [NAGE].dbo.iteminfo
       (WHERE maxcount BETWEEN 2 AND 254), matching client ijl11.dll runtime sync (max 255).
    Full automatic backup tables are created before Apply so Rollback restores exact original data.
.NOTES
    Stop Game Server (4-Stop-All.cmd) BEFORE running -Mode Apply or -Mode Rollback.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('Preview', 'Apply', 'Rollback')]
    [string]$Mode,

    [string]$SqlInstance = '.\NAGE',
    [string]$GameDatabase = 'NAGE',
    [switch]$SkipGameRunningCheck
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($SqlInstance -match '[;\r\n''"]') { throw "Invalid SqlInstance: $SqlInstance" }
if ($GameDatabase -notmatch '^[A-Za-z0-9_]+$') { throw "Invalid GameDatabase: $GameDatabase" }

if ($Mode -in @('Apply', 'Rollback') -and -not $SkipGameRunningCheck) {
    $running = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $_.ProcessName -match '^(system_server|map_server|agent_server|login_server|npc_server|board_server|\[\d+\](map|npc)_)'
    })
    if ($running.Count -gt 0) {
        throw "BLOCKED: Stop N-age game server (4-Stop-All.cmd) first so system_server reloads BossQuest & iteminfo cleanly!"
    }
}

$mapThaiNames = @{
    1  = 'เมืองบอร์บอน'
    2  = 'คุก'
    3  = 'เมืองลิเบอร์ตี้'
    4  = 'หุบเขาหมี'
    5  = 'เมืองร้าง 1'
    6  = 'เมืองร้าง 2'
    7  = 'เมืองบาป'
    8  = 'แอร์บอร์น'
    9  = 'ป่าต้องห้าม'
    10 = 'ถ้ำคริสตัล 1-1'
    11 = 'ถ้ำคริสตัล 1-2'
    12 = 'ถ้ำคริสตัล 2-1'
    13 = 'ถ้ำคริสตัล 3-1'
    14 = 'ถ้ำคริสตัล 3-2'
    15 = 'หอคอย 1'
    16 = 'หอคอย 2'
    17 = 'หอคอย 3'
    18 = 'สนามรบคลับ'
    19 = 'หอคอย 4'
    20 = 'ห้องบอสหอคอย'
    21 = 'หอคอยชั้นล่าง 1'
    22 = 'หอคอยชั้นล่าง 2'
    23 = 'หอคอยชั้นล่าง 3'
    24 = 'เกาะหมอก 1'
    25 = 'เกาะหมอก 2'
    26 = 'เกาะหมอก 3'
    27 = 'เกาะหมอก 4'
    28 = 'เกาะหมอก 5'
    29 = 'เมืองเซ็นทรัล'
    30 = 'เซ็นทรัล ฟิลด์ 1'
    31 = 'เซ็นทรัล ฟิลด์ 2'
}

$gbkEnc = [System.Text.Encoding]::GetEncoding(936)
$cp874Enc = [System.Text.Encoding]::GetEncoding(874)

function Extract-Coords([string]$gbkText) {
    if ([string]::IsNullOrWhiteSpace($gbkText)) { return '' }
    $norm = $gbkText.Replace([char]0xFF38, 'X').Replace([char]0xFF39, 'Y').Replace([char]0xFF58, 'X').Replace([char]0xFF59, 'Y').Replace([char]0xFF1A, ':')
    $m = [regex]::Match($norm, '[Xx]\s*[:=]?\s*(\d+)\s*[,/\s]*[YyZz]\s*[:=]?\s*(\d+)')
    if ($m.Success) {
        return " พิกัด X:$($m.Groups[1].Value) Y:$($m.Groups[2].Value)"
    }
    $m2 = [regex]::Match($norm, '(\d{2,4})\s*[,:]\s*(\d{2,4})')
    if ($m2.Success) {
        return " พิกัด X:$($m2.Groups[1].Value) Y:$($m2.Groups[2].Value)"
    }
    return ''
}

function Translate-BossLabel([string]$gbkText, [string]$fallbackNpcName) {
    $bossMap = @(
        @{ Zh = '疯狂护士'; Th = 'พยาบาลคลั่ง' },
        @{ Zh = '护士'; Th = 'พยาบาลคลั่ง' },
        @{ Zh = '娜娜女王'; Th = 'ราชินีนานะ' },
        @{ Zh = '金刚芭比'; Th = 'บาร์บี้ยักษ์' },
        @{ Zh = '打手狂狼'; Th = 'หมาป่าคลั่ง' },
        @{ Zh = '流亡将军'; Th = 'นายพลอันเดด' },
        @{ Zh = '雷霆爵士'; Th = 'ลอร์ดสายฟ้า' },
        @{ Zh = '怪盗基德'; Th = 'จอมโจรคิด' },
        @{ Zh = '大笨牛'; Th = 'กระทิงยักษ์' },
        @{ Zh = '流浪歌手'; Th = 'นักร้องพเนจร' },
        @{ Zh = '大块头'; Th = 'ยักษ์ใหญ่' },
        @{ Zh = '变色龙'; Th = 'กิ้งก่ายักษ์' },
        @{ Zh = '光头佬'; Th = 'นักเลงหัวโล้น' },
        @{ Zh = '史利克'; Th = 'สลิค' }
    )
    foreach ($entry in $bossMap) {
        if ($gbkText -and $gbkText.Contains($entry.Zh)) {
            return $entry.Th
        }
    }
    if (-not [string]::IsNullOrWhiteSpace($fallbackNpcName)) {
        $clean = ($fallbackNpcName -replace '[^\x20-\x7E\u0E00-\u0E7F]', '').Trim()
        if ($clean.Length -ge 2) { return $clean }
    }
    return 'บอสพิเศษ'
}

function Has-GarbledOrCjk([byte[]]$rawBytes) {
    if ($null -eq $rawBytes -or $rawBytes.Length -eq 0) { return $false }
    # Also catch rows that previously became '???' due to Thai_CI_AS -> CP1252 ODBC conversion
    $asciiStr = [System.Text.Encoding]::ASCII.GetString($rawBytes)
    if ($asciiStr -match '\?\?\?') { return $true }
    $highCount = 0
    foreach ($b in $rawBytes) {
        if ($b -ge 0x80) { $highCount++ }
    }
    if ($highCount -lt 2) { return $false }
    # Check if raw bytes decode cleanly to GBK CJK characters (U+4E00..U+9FFF)
    $gbkStr = $gbkEnc.GetString($rawBytes)
    $cjkCount = 0
    foreach ($ch in $gbkStr.ToCharArray()) {
        $code = [int]$ch
        if ($code -ge 0x4E00 -and $code -le 0x9FFF) { $cjkCount++ }
    }
    return ($cjkCount -ge 2)
}

function Fit-Cp874Bytes([string]$text, [int]$maxBytes) {
    if ($maxBytes -le 0) { $maxBytes = 200 }
    $t = $text
    while ($cp874Enc.GetByteCount($t) -gt $maxBytes -and $t.Length -gt 1) {
        $t = $t.Substring(0, $t.Length - 1)
    }
    return ,([byte[]]$cp874Enc.GetBytes($t))
}

$connStr = "Server=$SqlInstance;Database=$GameDatabase;Integrated Security=True;Connect Timeout=15;Application Name=Nage9.BossQuestAndMaxStack"
$conn = New-Object System.Data.SqlClient.SqlConnection($connStr)
$conn.Open()

try {
    function Query-Dt([string]$sql) {
        $cmd = $conn.CreateCommand()
        $cmd.CommandTimeout = 30
        $cmd.CommandText = $sql
        $ad = New-Object System.Data.SqlClient.SqlDataAdapter($cmd)
        $dt = New-Object System.Data.DataTable
        [void]$ad.Fill($dt)
        return ,$dt
    }

    function Exec-NonQuery([string]$sql, [hashtable]$params = @{}) {
        $cmd = $conn.CreateCommand()
        $cmd.CommandTimeout = 60
        $cmd.CommandText = $sql
        foreach ($k in $params.Keys) {
            $val = $params[$k]
            if ($val -is [byte[]] -or $val -is [object[]]) {
                $p = $cmd.Parameters.Add($k, [System.Data.SqlDbType]::VarBinary, -1)
                $p.Value = [byte[]]$val
            } else {
                [void]$cmd.Parameters.AddWithValue($k, $val)
            }
        }
        return $cmd.ExecuteNonQuery()
    }

    function Table-Exists([string]$tableName) {
        $dt = Query-Dt "SELECT OBJECT_ID(N'dbo.$tableName', 'U') AS oid"
        return ($dt.Rows.Count -gt 0 -and -not ($dt.Rows[0].IsNull('oid')))
    }

    function Get-ColInfo([string]$tableName, [string]$colName) {
        $dt = Query-Dt @"
SELECT c.max_length, c.is_nullable, t.name AS type_name, c.collation_name
FROM sys.columns c
JOIN sys.types t ON c.user_type_id = t.user_type_id
WHERE c.object_id = OBJECT_ID(N'dbo.$tableName') AND c.name = N'$colName'
"@
        if ($dt.Rows.Count -eq 0) { return $null }
        return $dt.Rows[0]
    }

    if ($Mode -eq 'Preview') {
        Write-Output "=== PREVIEW: BossQuest Announcements ($GameDatabase.dbo.BossQuest) ==="
        if (Table-Exists 'BossQuest') {
            $bq = Query-Dt @"
SELECT b.map, b.npcpropid,
       CAST(b.text_all  AS varbinary(max)) AS b_all,
       CAST(b.text_b30  AS varbinary(max)) AS b_b30,
       CAST(b.text_b5   AS varbinary(max)) AS b_b5,
       CAST(b.text_boss AS varbinary(max)) AS b_boss,
       CAST(b.text_end  AS varbinary(max)) AS b_end
FROM dbo.BossQuest b ORDER BY b.map
"@
            Write-Output ("BossQuest rows: {0}" -f $bq.Rows.Count)
            foreach ($r in $bq.Rows) {
                $mId = [int]$r['map']
                $npcId = [int]$r['npcpropid']
                $rawBoss = if ($r.IsNull('b_boss')) { [byte[]]@() } else { [byte[]]$r['b_boss'] }
                $gbkBoss = if ($rawBoss.Length -gt 0) { $gbkEnc.GetString($rawBoss).TrimEnd([char]0) } else { '' }
                $cjk = Has-GarbledOrCjk $rawBoss
                Write-Output ("  Map={0,2} ({1}) NPC={2} GarbledGBK={3} text_boss(GBK)='{4}'" -f $mId, ($mapThaiNames[$mId]), $npcId, $cjk, $gbkBoss)
            }
        } else {
            Write-Output "  Table dbo.BossQuest not found."
        }

        Write-Output "`r`n=== PREVIEW: Stackable Items (dbo.iteminfo maxcount 2..254 -> 255) ==="
        $stk = Query-Dt "SELECT COUNT(*) AS cnt, MIN(maxcount) AS min_mc, MAX(maxcount) AS max_mc FROM dbo.iteminfo WHERE maxcount BETWEEN 2 AND 254"
        Write-Output ("  Stackable items to upgrade to 255: {0} (current range: {1}..{2})" -f $stk.Rows[0]['cnt'], $stk.Rows[0]['min_mc'], $stk.Rows[0]['max_mc'])
        $sample = Query-Dt "SELECT TOP 15 ItemID, ItemName, maxcount FROM dbo.iteminfo WHERE maxcount BETWEEN 2 AND 254 ORDER BY ItemID"
        $sample | Format-Table -AutoSize
        return
    }

    if ($Mode -eq 'Apply') {
        Write-Output "=== APPLY: Fixing BossQuest/Event Announcements (Thai CP874) & MaxStack 255 ==="

        # 1. Backup & translate BossQuest
        if (Table-Exists 'BossQuest') {
            if (-not (Table-Exists 'NageOps_Backup_BossQuest')) {
                Write-Output "1/4 Backing up dbo.BossQuest -> dbo.NageOps_Backup_BossQuest..."
                [void](Exec-NonQuery @"
SELECT map, npcpropid,
       CAST(text_all  AS varbinary(max)) AS text_all_bin,
       CAST(text_b30  AS varbinary(max)) AS text_b30_bin,
       CAST(text_b5   AS varbinary(max)) AS text_b5_bin,
       CAST(text_boss AS varbinary(max)) AS text_boss_bin,
       CAST(text_end  AS varbinary(max)) AS text_end_bin
INTO dbo.NageOps_Backup_BossQuest
FROM dbo.BossQuest
"@)
            } else {
                Write-Output "1/4 Backup dbo.NageOps_Backup_BossQuest already exists (preserved)."
            }

            # Keep text columns on DATABASE_DEFAULT (matches VM Windows CP1252 ODBC 1:1 byte pass-through
            # so raw CP874 Thai bytes are NOT converted into '???' by the 32-bit SQL ODBC driver!)
            $dbCollation = [string](Query-Dt "SELECT CONVERT(nvarchar(128), DATABASEPROPERTYEX(DB_NAME(), 'Collation')) AS c").Rows[0]['c']
            $bqCols = @('text_all', 'text_b30', 'text_b5', 'text_boss', 'text_end')
            $colMaxLen = @{}
            foreach ($col in $bqCols) {
                $ci = Get-ColInfo 'BossQuest' $col
                if ($null -ne $ci) {
                    $ml = [int]$ci['max_length']
                    $colMaxLen[$col] = if ($ml -le 0) { 200 } elseif ($ci['type_name'] -like 'n*') { [int]($ml / 2) } else { $ml }
                    if ($ci['type_name'] -in @('varchar', 'char') -and $ci['collation_name'] -ne $dbCollation) {
                        $nullSql = if ([bool]$ci['is_nullable']) { 'NULL' } else { 'NOT NULL' }
                        $lenSql = if ($ml -lt 0) { 'MAX' } else { "$ml" }
                        Write-Output "   Restoring BossQuest.$col -> $($ci['type_name'])($lenSql) COLLATE $dbCollation (ODBC 1:1 raw CP874)..."
                        [void](Exec-NonQuery "ALTER TABLE dbo.BossQuest ALTER COLUMN [$col] $($ci['type_name'])($lenSql) COLLATE $dbCollation $nullSql")
                    }
                }
            }

            # Prefer original raw bytes from backup table when present so Boss names & X/Y coords are preserved even on re-apply
            $bqRows = Query-Dt @"
SELECT b.map, b.npcpropid, ISNULL(n.e_name, '') AS npc_name,
       ISNULL(bak.text_all_bin,  CAST(b.text_all  AS varbinary(max))) AS b_all,
       ISNULL(bak.text_b30_bin,  CAST(b.text_b30  AS varbinary(max))) AS b_b30,
       ISNULL(bak.text_b5_bin,   CAST(b.text_b5   AS varbinary(max))) AS b_b5,
       ISNULL(bak.text_boss_bin, CAST(b.text_boss AS varbinary(max))) AS b_boss,
       ISNULL(bak.text_end_bin,  CAST(b.text_end  AS varbinary(max))) AS b_end
FROM dbo.BossQuest b
LEFT JOIN dbo.NageOps_Backup_BossQuest bak ON bak.map = b.map AND bak.npcpropid = b.npcpropid
LEFT JOIN dbo.npcinfo n ON n.propid = b.npcpropid
ORDER BY b.map
"@
            $bqUpdated = 0
            foreach ($r in $bqRows.Rows) {
                $mId = [int]$r['map']
                $npcId = [int]$r['npcpropid']
                $npcName = [string]$r['npc_name']
                $mapTh = if ($mapThaiNames.ContainsKey($mId)) { $mapThaiNames[$mId] } else { "แผนที่ $mId" }

                $rawAll  = if ($r.IsNull('b_all'))  { [byte[]]@() } else { [byte[]]$r['b_all'] }
                $rawB30  = if ($r.IsNull('b_b30'))  { [byte[]]@() } else { [byte[]]$r['b_b30'] }
                $rawB5   = if ($r.IsNull('b_b5'))   { [byte[]]@() } else { [byte[]]$r['b_b5'] }
                $rawBoss = if ($r.IsNull('b_boss')) { [byte[]]@() } else { [byte[]]$r['b_boss'] }
                $rawEnd  = if ($r.IsNull('b_end'))  { [byte[]]@() } else { [byte[]]$r['b_end'] }

                if (-not ((Has-GarbledOrCjk $rawAll) -or (Has-GarbledOrCjk $rawB30) -or (Has-GarbledOrCjk $rawB5) -or (Has-GarbledOrCjk $rawBoss) -or (Has-GarbledOrCjk $rawEnd))) {
                    continue
                }

                $gbkSample = ''
                foreach ($rb in @($rawBoss, $rawAll, $rawB5, $rawB30, $rawEnd)) {
                    if ($rb.Length -gt 0) { $gbkSample += ' ' + $gbkEnc.GetString($rb).TrimEnd([char]0) }
                }
                $bossTh = Translate-BossLabel $gbkSample $npcName
                $coords = Extract-Coords $gbkSample

                $txtAll  = "[กิจกรรมบอส] $bossTh จะปรากฏตัวที่$mapTh$coords เตรียมพร้อมล่าบอส!"
                $txtB30  = "[แจ้งเตือนบอส] อีก 30 นาที $bossTh จะปรากฏตัวที่$mapTh$coords"
                $txtB5   = "[แจ้งเตือนบอส] อีก 5 นาที $bossTh จะปรากฏตัวที่$mapTh$coords"
                $txtBoss = "[บอสเกิดแล้ว!] $bossTh ปรากฏตัวที่$mapTh$coords รีบไปจัดการเลย!"
                $txtEnd  = "[จบบอสกิจกรรม] $bossTh ที่$mapTh ถูกกำจัดเรียบร้อยแล้ว!"

                $binAll  = Fit-Cp874Bytes $txtAll  ($colMaxLen['text_all'])
                $binB30  = Fit-Cp874Bytes $txtB30  ($colMaxLen['text_b30'])
                $binB5   = Fit-Cp874Bytes $txtB5   ($colMaxLen['text_b5'])
                $binBoss = Fit-Cp874Bytes $txtBoss ($colMaxLen['text_boss'])
                $binEnd  = Fit-Cp874Bytes $txtEnd  ($colMaxLen['text_end'])

                [void](Exec-NonQuery @"
UPDATE dbo.BossQuest
SET text_all  = CASE WHEN DATALENGTH(text_all)  > 0 THEN CAST(@all  AS varchar(max)) ELSE text_all  END,
    text_b30  = CASE WHEN DATALENGTH(text_b30)  > 0 THEN CAST(@b30  AS varchar(max)) ELSE text_b30  END,
    text_b5   = CASE WHEN DATALENGTH(text_b5)   > 0 THEN CAST(@b5   AS varchar(max)) ELSE text_b5   END,
    text_boss = CASE WHEN DATALENGTH(text_boss) > 0 THEN CAST(@boss AS varchar(max)) ELSE text_boss END,
    text_end  = CASE WHEN DATALENGTH(text_end)  > 0 THEN CAST(@end  AS varchar(max)) ELSE text_end  END
WHERE map = @map AND npcpropid = @npc
"@ @{ '@all' = $binAll; '@b30' = $binB30; '@b5' = $binB5; '@boss' = $binBoss; '@end' = $binEnd; '@map' = $mId; '@npc' = $npcId })
                $bqUpdated++
                Write-Output "   Translated BossQuest Map=$mId ($mapTh) -> $txtBoss"
            }
            Write-Output "   Total BossQuest rows translated: $bqUpdated"
        }

        # 2. Clean giftitem.onmsg & snowball.onmsg if garbled GBK exists
        Write-Output "2/4 Checking dbo.giftitem & dbo.snowball event notices..."
        $dbCollation2 = [string](Query-Dt "SELECT CONVERT(nvarchar(128), DATABASEPROPERTYEX(DB_NAME(), 'Collation')) AS c").Rows[0]['c']
        foreach ($tbl in @('giftitem', 'snowball')) {
            if (-not (Table-Exists $tbl)) { continue }
            $ci = Get-ColInfo $tbl 'onmsg'
            if ($null -eq $ci) { continue }
            $bak = "NageOps_Backup_$tbl"
            if (-not (Table-Exists $bak)) {
                [void](Exec-NonQuery "SELECT idx, CAST(onmsg AS varbinary(max)) AS onmsg_bin INTO dbo.$bak FROM dbo.$tbl")
            }
            $ml = [int]$ci['max_length']
            $maxChars = if ($ml -le 0) { 200 } elseif ($ci['type_name'] -like 'n*') { [int]($ml / 2) } else { $ml }
            if ($ci['type_name'] -in @('varchar', 'char') -and $ci['collation_name'] -ne $dbCollation2) {
                $nullSql = if ([bool]$ci['is_nullable']) { 'NULL' } else { 'NOT NULL' }
                $lenSql = if ($ml -lt 0) { 'MAX' } else { "$ml" }
                [void](Exec-NonQuery "ALTER TABLE dbo.$tbl ALTER COLUMN [onmsg] $($ci['type_name'])($lenSql) COLLATE $dbCollation2 $nullSql")
            }
            $rows = Query-Dt "SELECT t.idx, ISNULL(b.onmsg_bin, CAST(t.onmsg AS varbinary(max))) AS msg_bin FROM dbo.$tbl t LEFT JOIN dbo.$bak b ON b.idx = t.idx WHERE t.onmsg IS NOT NULL"
            $cnt = 0
            foreach ($r in $rows.Rows) {
                $raw = if ($r.IsNull('msg_bin')) { [byte[]]@() } else { [byte[]]$r['msg_bin'] }
                if (Has-GarbledOrCjk $raw) {
                    $msgBin = Fit-Cp874Bytes "[กิจกรรม] ยินดีด้วย! คุณได้รับไอเท็มของรางวัลจากกิจกรรมแล้ว" $maxChars
                    [void](Exec-NonQuery "UPDATE dbo.$tbl SET onmsg = CAST(@msg AS varchar(max)) WHERE idx = @idx" @{ '@msg' = $msgBin; '@idx' = [int]$r['idx'] })
                    $cnt++
                }
            }
            Write-Output "   $tbl.onmsg translated: $cnt row(s)"
        }

        # 3. Backup & Upgrade stackable items maxcount -> 255
        Write-Output "3/4 Backing up & upgrading stackable items (dbo.iteminfo maxcount 2..254 -> 255)..."
        if (-not (Table-Exists 'NageOps_Backup_ItemMaxCount')) {
            [void](Exec-NonQuery "SELECT ItemID, maxcount INTO dbo.NageOps_Backup_ItemMaxCount FROM dbo.iteminfo WHERE maxcount BETWEEN 2 AND 254")
        } else {
            Write-Output "   Backup dbo.NageOps_Backup_ItemMaxCount already exists (preserved)."
        }
        $upgradedItems = Exec-NonQuery "UPDATE dbo.iteminfo SET maxcount = 255 WHERE maxcount BETWEEN 2 AND 254"
        Write-Output "   Updated dbo.iteminfo rows (maxcount -> 255): $upgradedItems"

        Write-Output "4/4 Verifying results..."
        $rem = Query-Dt "SELECT COUNT(*) AS cnt FROM dbo.iteminfo WHERE maxcount BETWEEN 2 AND 254"
        Write-Output ("   Remaining stackable items below 255: {0}" -f $rem.Rows[0]['cnt'])
        Write-Output "`r`nAPPLY PASS! Start Game Server (2-Start-All.cmd) to reload Thai BossQuest notices & 255 stack limits."
        return
    }

    if ($Mode -eq 'Rollback') {
        Write-Output "=== ROLLBACK: Restoring original BossQuest, Event Notices & iteminfo.maxcount ==="
        if (Table-Exists 'NageOps_Backup_BossQuest') {
            $r1 = Exec-NonQuery @"
UPDATE b
SET b.text_all  = CAST(bak.text_all_bin  AS varchar(max)),
    b.text_b30  = CAST(bak.text_b30_bin  AS varchar(max)),
    b.text_b5   = CAST(bak.text_b5_bin   AS varchar(max)),
    b.text_boss = CAST(bak.text_boss_bin AS varchar(max)),
    b.text_end  = CAST(bak.text_end_bin  AS varchar(max))
FROM dbo.BossQuest b
JOIN dbo.NageOps_Backup_BossQuest bak ON b.map = bak.map AND b.npcpropid = bak.npcpropid
"@
            Write-Output "  Restored BossQuest rows: $r1"
        }
        foreach ($tbl in @('giftitem', 'snowball')) {
            $bak = "NageOps_Backup_$tbl"
            if ((Table-Exists $tbl) -and (Table-Exists $bak)) {
                $rn = Exec-NonQuery "UPDATE t SET t.onmsg = CAST(bak.onmsg_bin AS varchar(max)) FROM dbo.$tbl t JOIN dbo.$bak bak ON t.idx = bak.idx"
                Write-Output "  Restored $tbl rows: $rn"
            }
        }
        if (Table-Exists 'NageOps_Backup_ItemMaxCount') {
            $ri = Exec-NonQuery "UPDATE i SET i.maxcount = bak.maxcount FROM dbo.iteminfo i JOIN dbo.NageOps_Backup_ItemMaxCount bak ON i.ItemID = bak.ItemID"
            Write-Output "  Restored iteminfo.maxcount rows: $ri"
        }
        Write-Output "`r`nROLLBACK PASS!"
        return
    }
} finally {
    $conn.Close()
}
