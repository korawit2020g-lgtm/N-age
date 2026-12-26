[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('Apply', 'Rollback')]
    [string]$Mode,
    [string]$SqlInstance = '.\NAGE',
    [string]$GameDatabase = 'NAGE',
    [string]$CsvPath = 'C:\N-age\Operations\iteminfo_sync_opt1.csv',
    [string]$PatchedMapExe = 'C:\N-age\Operations\_stage_map_server_wholemap_party.exe',
    [string]$MapRoot = 'C:\N-age\Server\GameServer\map',
    [string]$BackupMapExe = 'C:\N-age\Server\Backups\map_server_orig_20261226.exe'
)
$ErrorActionPreference = 'Stop'

# Ensure no game server processes are running before mutating CharInfo/iteminfo or map EXEs
$coreNames = @('system_server', 'login_server', 'agent_server', 'agent_server_board', 'board_server')
$running = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
    $_.ProcessName -in $coreNames -or $_.ProcessName -match '^\[\d+\](map|npc)_'
})
if ($running.Count -gt 0) {
    throw ("BLOCKED: Stop N-Age game server first! Running: " + (($running | ForEach-Object { "$($_.ProcessName)($($_.Id))" }) -join ', '))
}

$connStr = "Server=$SqlInstance;Database=$GameDatabase;Integrated Security=True;Connect Timeout=15;Application Name=Nage9.ItemSyncParty"
$conn = New-Object System.Data.SqlClient.SqlConnection($connStr)
$conn.Open()

try {
    function Exec-Sql([string]$sql, $tx = $null) {
        $cmd = $conn.CreateCommand()
        $cmd.CommandTimeout = 120
        if ($tx) { $cmd.Transaction = $tx }
        $cmd.CommandText = $sql
        return $cmd.ExecuteNonQuery()
    }

    if ($Mode -eq 'Apply') {
        if (-not (Test-Path -LiteralPath $CsvPath)) { throw "CSV not found: $CsvPath" }
        if (-not (Test-Path -LiteralPath $PatchedMapExe)) { throw "Patched map EXE not found: $PatchedMapExe" }

        # 1. Create backup tables (idempotent — preserves original baseline if re-run)
        Write-Output "1/5 Creating SQL backup tables (if absent)..."
        [void](Exec-Sql @"
IF OBJECT_ID(N'dbo.NageOps_Backup_ItemInfo_20261226', N'U') IS NULL
    SELECT ItemID, durability, bAttSpeed, bRun, repair, sell_store
    INTO dbo.NageOps_Backup_ItemInfo_20261226
    FROM dbo.iteminfo;

IF OBJECT_ID(N'dbo.NageOps_Backup_CharInfo_Items_20261226', N'U') IS NULL
    SELECT charPropID, eitem_, iitem_, titem_
    INTO dbo.NageOps_Backup_CharInfo_Items_20261226
    FROM dbo.CharInfo;
"@)

        # 2. Load CSV into dictionary + bulk SQL temp table
        Write-Output "2/5 Loading client iteminfo CSV & syncing dbo.iteminfo (Option 1)..."
        $csvRows = Import-Csv -LiteralPath $CsvPath
        $dtSync = New-Object System.Data.DataTable
        [void]$dtSync.Columns.Add('ItemID', [int])
        [void]$dtSync.Columns.Add('durability', [int])
        [void]$dtSync.Columns.Add('bAttSpeed', [int])
        [void]$dtSync.Columns.Add('bRun', [int])
        [void]$dtSync.Columns.Add('repair', [int])
        [void]$dtSync.Columns.Add('sell_store', [int])

        $clientDur = @{}
        foreach ($r in $csvRows) {
            $iid = [int]$r.ItemID
            $dur = [int]$r.durability
            $spd = [int]$r.bAttSpeed
            $rn  = [int]$r.bRun
            $rep = [int]$r.repair
            $st  = [int]$r.sell_store
            [void]$dtSync.Rows.Add($iid, $dur, $spd, $rn, $rep, $st)
            if ($dur -gt 0) { $clientDur[$iid] = $dur }
        }

        $tx = $conn.BeginTransaction()
        try {
            [void](Exec-Sql @"
CREATE TABLE #ClientItemSync (
    ItemID int PRIMARY KEY,
    durability int NOT NULL,
    bAttSpeed int NOT NULL,
    bRun int NOT NULL,
    repair int NOT NULL,
    sell_store int NOT NULL
);
"@ $tx)
            $bulk = New-Object System.Data.SqlClient.SqlBulkCopy($conn, [System.Data.SqlClient.SqlBulkCopyOptions]::Default, $tx)
            $bulk.DestinationTableName = '#ClientItemSync'
            $bulk.BatchSize = 2000
            $bulk.BulkCopyTimeout = 60
            $bulk.WriteToServer($dtSync)
            $bulk.Close()

            $updCount = Exec-Sql @"
UPDATE i
SET
    i.durability = CASE WHEN s.durability > 0 THEN CAST(s.durability AS float) ELSE i.durability END,
    i.bAttSpeed  = CAST(s.bAttSpeed AS float),
    i.bRun       = CAST(s.bRun AS float),
    i.repair     = CAST(s.repair AS float),
    i.sell_store = CAST(s.sell_store AS float)
FROM dbo.iteminfo i
JOIN #ClientItemSync s ON s.ItemID = i.ItemID
WHERE
    (s.durability > 0 AND ISNULL(i.durability, 0) <> s.durability)
    OR ISNULL(i.bAttSpeed, 0) <> s.bAttSpeed
    OR ISNULL(i.bRun, 0) <> s.bRun
    OR ISNULL(i.repair, 0) <> s.repair
    OR ISNULL(i.sell_store, 0) <> s.sell_store;
"@ $tx
            Write-Output ("   Updated dbo.iteminfo rows: $updCount")

            # 3. Clamp dbo.proditem.dura
            Write-Output "3/5 Clamping dbo.proditem.dura <= client max durability..."
            $prodUpd = Exec-Sql @"
UPDATE p
SET p.dura = CAST(i.durability AS int)
FROM dbo.proditem p
JOIN dbo.iteminfo i ON i.ItemID = p.itemid
WHERE i.durability > 0 AND p.dura > i.durability;
"@ $tx
            Write-Output ("   Clamped dbo.proditem rows: $prodUpd")

            # 4. Clamp uint16 durability at offset +8 inside 60-byte slots of CharInfo.eitem_/iitem_/titem_
            Write-Output "4/5 Clamping CharInfo eitem_/iitem_/titem_ slot durability (+8 uint16 only)..."
            $readCmd = $conn.CreateCommand()
            $readCmd.Transaction = $tx
            $readCmd.CommandText = "SELECT charPropID, RTRIM(charName) AS charName, eitem_, iitem_, titem_ FROM dbo.CharInfo"
            $da = New-Object System.Data.SqlClient.SqlDataAdapter $readCmd
            $dtChars = New-Object System.Data.DataTable
            [void]$da.Fill($dtChars)

            $clampedSlots = 0
            $modifiedChars = 0
            foreach ($row in $dtChars.Rows) {
                $cid = [int]$row['charPropID']
                $cname = [string]$row['charName']
                $dirty = $false
                $newBlobs = @{}
                foreach ($col in @('eitem_', 'iitem_', 'titem_')) {
                    if ($row[$col] -eq [DBNull]::Value) { continue }
                    $buf = [byte[]]$row[$col]
                    $colDirty = $false
                    $slotCount = [int][math]::Floor($buf.Length / 60)
                    for ($s = 0; $s -lt $slotCount; $s++) {
                        $off = $s * 60
                        $iid = [int][BitConverter]::ToUInt16($buf, $off)
                        if ($iid -le 0 -or -not $clientDur.ContainsKey($iid)) { continue }
                        $maxD = [int]$clientDur[$iid]
                        $curD = [int][BitConverter]::ToUInt16($buf, $off + 8)
                        if ($curD -gt $maxD) {
                            $nb = [BitConverter]::GetBytes([uint16]$maxD)
                            $buf[$off + 8] = $nb[0]
                            $buf[$off + 9] = $nb[1]
                            $colDirty = $true
                            $dirty = $true
                            $clampedSlots++
                            if ($cid -in @(400044, 400040, 400024, 400020)) {
                                Write-Output ("   CLAMP char=$cid($cname) $col s$s item=$iid : $curD -> $maxD")
                            }
                        }
                    }
                    if ($colDirty) { $newBlobs[$col] = $buf }
                }
                if ($dirty) {
                    $sets = @()
                    $updCmd = $conn.CreateCommand()
                    $updCmd.Transaction = $tx
                    foreach ($col in $newBlobs.Keys) {
                        $pName = "@$col"
                        $sets += "$col = $pName"
                        $p = $updCmd.Parameters.Add($pName, [System.Data.SqlDbType]::VarBinary, -1)
                        $p.Value = $newBlobs[$col]
                    }
                    $updCmd.Parameters.Add('@cid', [System.Data.SqlDbType]::Int).Value = $cid
                    $updCmd.CommandText = "UPDATE dbo.CharInfo SET " + ($sets -join ', ') + " WHERE charPropID = @cid"
                    [void]$updCmd.ExecuteNonQuery()
                    $modifiedChars++
                }
            }
            Write-Output ("   Clamped CharInfo slots: $clampedSlots across $modifiedChars characters")

            # Verify zero remaining mismatches inside tx
            $verifyCmd = $conn.CreateCommand()
            $verifyCmd.Transaction = $tx
            $verifyCmd.CommandText = @"
SELECT
    SUM(CASE WHEN ISNULL(i.bAttSpeed,0) <> s.bAttSpeed THEN 1 ELSE 0 END) AS diff_spd,
    SUM(CASE WHEN ISNULL(i.bRun,0) <> s.bRun THEN 1 ELSE 0 END) AS diff_run,
    SUM(CASE WHEN ISNULL(i.repair,0) <> s.repair THEN 1 ELSE 0 END) AS diff_rep,
    SUM(CASE WHEN ISNULL(i.sell_store,0) <> s.sell_store THEN 1 ELSE 0 END) AS diff_store,
    SUM(CASE WHEN s.durability > 0 AND ISNULL(i.durability,0) > s.durability THEN 1 ELSE 0 END) AS dur_gt_cli
FROM dbo.iteminfo i
JOIN #ClientItemSync s ON s.ItemID = i.ItemID;
"@
            $daV = New-Object System.Data.SqlClient.SqlDataAdapter $verifyCmd
            $dtV = New-Object System.Data.DataTable
            [void]$daV.Fill($dtV)
            $vr = $dtV.Rows[0]
            Write-Output ("   POST-SYNC DIFFS: spd=$($vr.diff_spd) run=$($vr.diff_run) rep=$($vr.diff_rep) store=$($vr.diff_store) dur_gt_cli=$($vr.dur_gt_cli)")
            if ([int]$vr.diff_spd -ne 0 -or [int]$vr.diff_run -ne 0 -or [int]$vr.diff_rep -ne 0 -or [int]$vr.diff_store -ne 0 -or [int]$vr.dur_gt_cli -ne 0) {
                throw "Post-sync verification failed!"
            }

            $tx.Commit()
            Write-Output "   SQL COMMIT PASS!"
        } catch {
            try { $tx.Rollback() } catch {}
            throw
        }

        # 5. Backup & patch all 31 map server EXEs
        Write-Output "5/5 Patching all 31 map_server EXEs (whole-map same-map party EXP)..."
        $mapExes = @(Get-ChildItem -LiteralPath $MapRoot -Recurse -File -Filter '*map_*.exe' | Sort-Object FullName)
        if ($mapExes.Count -ne 31) { throw "Expected 31 map EXEs under $MapRoot, found $($mapExes.Count)" }
        $origDir = Split-Path -Parent $BackupMapExe
        if (-not (Test-Path -LiteralPath $origDir)) { New-Item -ItemType Directory -Path $origDir -Force | Out-Null }
        $patchedSha = (Get-FileHash -LiteralPath $PatchedMapExe -Algorithm SHA256).Hash.ToUpper()
        if (-not (Test-Path -LiteralPath $BackupMapExe)) {
            $firstSha = (Get-FileHash -LiteralPath $mapExes[0].FullName -Algorithm SHA256).Hash.ToUpper()
            if ($firstSha -eq $patchedSha) { throw "Backup missing and map1 already appears patched!" }
            Copy-Item -LiteralPath $mapExes[0].FullName -Destination $BackupMapExe -Force
            Write-Output ("   Backed up original map_server -> $BackupMapExe (SHA256=$firstSha)")
        }
        $expectedOrigSha = (Get-FileHash -LiteralPath $BackupMapExe -Algorithm SHA256).Hash.ToUpper()
        $patchedCount = 0
        foreach ($exe in $mapExes) {
            $curSha = (Get-FileHash -LiteralPath $exe.FullName -Algorithm SHA256).Hash.ToUpper()
            if ($curSha -ne $expectedOrigSha -and $curSha -ne $patchedSha) {
                throw "Unexpected SHA256 on $($exe.FullName): $curSha"
            }
            if ($curSha -ne $patchedSha) {
                Copy-Item -LiteralPath $PatchedMapExe -Destination $exe.FullName -Force
            }
            $verifySha = (Get-FileHash -LiteralPath $exe.FullName -Algorithm SHA256).Hash.ToUpper()
            if ($verifySha -ne $patchedSha) { throw "Copy verify failed on $($exe.FullName)" }
            $patchedCount++
        }
        Write-Output ("   Patched & verified $patchedCount/31 map EXEs (SHA256=$patchedSha)")
        Remove-Item -LiteralPath $PatchedMapExe -Force -ErrorAction SilentlyContinue
        Write-Output "APPLY COMPLETE!"
    }
    elseif ($Mode -eq 'Rollback') {
        Write-Output "1/2 Restoring dbo.iteminfo & dbo.CharInfo items from backup tables..."
        $tx = $conn.BeginTransaction()
        try {
            $r1 = Exec-Sql @"
IF OBJECT_ID(N'dbo.NageOps_Backup_ItemInfo_20261226', N'U') IS NOT NULL
UPDATE i SET
    i.durability = b.durability,
    i.bAttSpeed  = b.bAttSpeed,
    i.bRun       = b.bRun,
    i.repair     = b.repair,
    i.sell_store = b.sell_store
FROM dbo.iteminfo i
JOIN dbo.NageOps_Backup_ItemInfo_20261226 b ON b.ItemID = i.ItemID;
"@ $tx
            $r2 = Exec-Sql @"
IF OBJECT_ID(N'dbo.NageOps_Backup_CharInfo_Items_20261226', N'U') IS NOT NULL
UPDATE c SET c.eitem_ = b.eitem_, c.iitem_ = b.iitem_, c.titem_ = b.titem_
FROM dbo.CharInfo c
JOIN dbo.NageOps_Backup_CharInfo_Items_20261226 b ON b.charPropID = c.charPropID;
"@ $tx
            $tx.Commit()
            Write-Output ("   Restored iteminfo=$r1 rows, CharInfo=$r2 rows")
        } catch {
            try { $tx.Rollback() } catch {}
            throw
        }

        Write-Output "2/2 Restoring 31 map_server EXEs from $BackupMapExe..."
        if (-not (Test-Path -LiteralPath $BackupMapExe)) { throw "Backup EXE missing: $BackupMapExe" }
        $mapExes = @(Get-ChildItem -LiteralPath $MapRoot -Recurse -File -Filter '*map_*.exe' | Sort-Object FullName)
        foreach ($exe in $mapExes) {
            Copy-Item -LiteralPath $BackupMapExe -Destination $exe.FullName -Force
        }
        Write-Output ("   Restored $($mapExes.Count) map EXEs. ROLLBACK COMPLETE!")
    }
} finally {
    $conn.Close()
}
