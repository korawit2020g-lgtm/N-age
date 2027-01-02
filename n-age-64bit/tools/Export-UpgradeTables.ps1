<#
Exports N-Age 9.0 upgrade tables (UpgradeProb + UpgradeInfo + stone bCreate_Upgrade flags)
from isolated NAGE_TEST (read-only SELECTs) into dist\data\upgrade_*.tsv.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Database = 'NAGE_TEST', [string]$OutDir = '')
$ErrorActionPreference = 'Stop'
if ($OutDir -eq '') { $OutDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'dist\data' }

$conn = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=$Database;Integrated Security=SSPI"
$conn.Open()
try {
    function Get-Rows([string]$sql) {
        $cmd = $conn.CreateCommand(); $cmd.CommandText = $sql
        $t = New-Object Data.DataTable; $r = $cmd.ExecuteReader(); $t.Load($r); $r.Close(); , $t.Rows
    }
    function Write-Tsv([string]$name, $lines) {
        $p = Join-Path $OutDir $name
        [IO.File]::WriteAllText("$p.tmp", ($lines -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
        Move-Item -Force "$p.tmp" $p
        Write-Host ("{0}: {1} rows" -f $name, ($lines.Count - 1))
    }

    $probs = New-Object Collections.Generic.List[string]
    $probs.Add("level`trating`tup_min`tup_max`tsame_min`tsame_max`tlost_min`tlost_max`tcost")
    foreach ($r in (Get-Rows 'SELECT upgrade, rating, upgrade_Min, upgrade_Max, same_Min, same_Max, lost_min, lost_Max, cost FROM dbo.UpgradeProb ORDER BY upgrade')) {
        $probs.Add((@($r.upgrade, $r.rating, $r.upgrade_Min, $r.upgrade_Max, $r.same_Min, $r.same_Max, $r.lost_min, $r.lost_Max, $r.cost) -join "`t"))
    }
    Write-Tsv 'upgrade_probs.tsv' $probs

    $chains = New-Object Collections.Generic.List[string]
    $chains.Add("item_id`tnext_id`tcur_level")
    $seen = @{}
    foreach ($r in (Get-Rows 'SELECT ItemID, add1_1, add1_2, add1_3, add1_4, add1_5, add1_6, add1_7, add1_8, add1_9, add1_10 FROM dbo.UpgradeInfo ORDER BY ItemID')) {
        $prev = [int]$r.ItemID
        for ($lv = 1; $lv -le 10; $lv++) {
            $next = [int]$r["add1_$lv"]
            if ($next -le 0) { break }
            if (-not $seen.ContainsKey($prev)) {
                $seen[$prev] = 1
                $chains.Add("$prev`t$next`t$($lv - 1)")
            }
            $prev = $next
        }
    }
    Write-Tsv 'upgrade_chains.tsv' $chains

    $stones = New-Object Collections.Generic.List[string]
    $stones.Add("item_id`tstone_type")
    foreach ($r in (Get-Rows 'SELECT ItemID, bCreate_Upgrade FROM dbo.iteminfo WHERE bCreate_Upgrade IN (2, 3) ORDER BY ItemID')) {
        $stones.Add("$($r.ItemID)`t$($r.bCreate_Upgrade)")
    }
    Write-Tsv 'upgrade_stones.tsv' $stones
} finally {
    $conn.Close()
}
