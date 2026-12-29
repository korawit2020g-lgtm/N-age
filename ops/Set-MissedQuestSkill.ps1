# Gives characters who missed the level 1-2 beginner quests what those quests give: class skill 100 and dodge 100.
# Works while the game server runs, but only for a character whose account has been logged out for 30 seconds
# (the server would overwrite the change otherwise). Others are skipped: run it again once they are out.
#   -Mode Preview (default, read-only) | Apply | Rollback. No restart needed.
param(
    [ValidateSet('Preview','Apply','Rollback')][string]$Mode = 'Preview',
    [int[]]$CharId = @(400200, 400005, 400032),
    [string]$SqlServer = '.\NAGE', [string]$Database = 'NAGE', [string]$MemberDatabase = 'NageMember'
)
$ErrorActionPreference = 'Stop'; $backup = 'CharInfo_bak_questskill'
$classIndex = @{ 0 = 0; 2 = 2; 6 = 6; 7 = 7 }; $full = 100000000
$con = New-Object System.Data.SqlClient.SqlConnection "Data Source=$SqlServer;Initial Catalog=$Database;Integrated Security=SSPI;Connect Timeout=15"
$con.Open(); $tx = $null
function New-Query([string]$Sql) { $q = $con.CreateCommand(); $q.CommandText = $Sql; $q.CommandTimeout = 15; if ($script:tx) { $q.Transaction = $script:tx }; $q }
function Read-Row([string]$Sql) { $t = New-Object System.Data.DataTable; $r = (New-Query $Sql).ExecuteReader(); try { $t.Load($r) } finally { $r.Close() }; , @($t.Rows) }
function Set-Skill([int]$Id, [byte[]]$New, [byte[]]$Old) {
    $q = New-Query "UPDATE dbo.CharInfo SET cskill=@n WHERE charPropID=$Id AND cskill=@o"
    [void]$q.Parameters.Add('@n', 'Binary', 52); $q.Parameters['@n'].Value = $New
    [void]$q.Parameters.Add('@o', 'Binary', 52); $q.Parameters['@o'].Value = $Old
    if ($q.ExecuteNonQuery() -ne 1) { throw "Character $Id changed meanwhile. Nothing changed for this character." }
}
function Get-Text([byte[]]$Skill, [int]$Index) { "class skill $([Math]::Floor([BitConverter]::ToInt32($Skill, $Index*4)/1000000)), dodge $([Math]::Floor([BitConverter]::ToInt32($Skill, 4)/1000000))" }
$skipped = 0
try {
    if ($Mode -ne 'Preview') { [void](New-Query "SET LOCK_TIMEOUT 5000; IF OBJECT_ID('dbo.$backup') IS NULL CREATE TABLE dbo.$backup(charPropID int NOT NULL PRIMARY KEY, cskill binary(52) NOT NULL, saved datetime NOT NULL)").ExecuteNonQuery() }
    foreach ($id in $CharId) {
        $script:tx = $con.BeginTransaction([System.Data.IsolationLevel]::Serializable)
        try {
            $hint = if ($Mode -eq 'Preview') { '' } else { 'WITH(TABLOCKX,HOLDLOCK)' }   # nobody can log in until this one row is written
            $login = Read-Row "SELECT l.propid FROM [$MemberDatabase].dbo.LoginTable l $hint JOIN [$MemberDatabase].dbo.charname_1 n ON n.propid=l.propid WHERE n.charpropid=$id"
            $owner = Read-Row "SELECT propid FROM [$MemberDatabase].dbo.charname_1 WHERE charpropid=$id"
            $c = Read-Row "SELECT RTRIM(charName) AS name, baseskill, cskill, CASE WHEN glogout IS NULL OR glogin>glogout THEN -1 ELSE DATEDIFF(second,glogout,GETDATE()) END AS away FROM dbo.CharInfo WHERE charPropID=$id"
            if ($c.Count -ne 1 -or $owner.Count -ne 1) { "$id  SKIPPED: character or account not found"; $skipped++; continue }
            $c = $c[0]; $index = $classIndex[[int]$c.baseskill]; [byte[]]$old = $c.cskill
            if ($null -eq $index -or $old.Length -ne 52) { "$id  SKIPPED: unexpected data"; $skipped++; continue }
            $label = "$id $($c.name): $(Get-Text $old $index)"
            if ($login.Count -or [int]$c.away -lt 30) { "$label  SKIPPED: still in the game or just left"; $skipped++; continue }
            if ($Mode -eq 'Rollback') {
                $b = Read-Row "SELECT cskill FROM dbo.$backup WHERE charPropID=$id"
                if (-not $b.Count) { "$label  nothing to roll back"; continue }
                [byte[]]$new = $old.Clone(); foreach ($i in 1, $index) { [Array]::Copy([byte[]]$b[0].cskill, $i*4, $new, $i*4, 4) }
                Set-Skill $id $new $old; [void](New-Query "DELETE dbo.$backup WHERE charPropID=$id").ExecuteNonQuery()
            } else {
                [byte[]]$new = $old.Clone(); foreach ($i in 1, $index) { [Array]::Copy([BitConverter]::GetBytes([int]$full), 0, $new, $i*4, 4) }
                if (-not (Compare-Object $old $new -SyncWindow 0)) { "$label  already full"; continue }
                if ($Mode -eq 'Preview') { "$label  ->  $(Get-Text $new $index)"; continue }
                $q = New-Query "IF NOT EXISTS(SELECT 1 FROM dbo.$backup WHERE charPropID=$id) INSERT dbo.$backup VALUES($id,@o,GETDATE())"
                [void]$q.Parameters.Add('@o', 'Binary', 52); $q.Parameters['@o'].Value = $old; [void]$q.ExecuteNonQuery()
                Set-Skill $id $new $old
            }
            $script:tx.Commit(); $script:tx = $null
            "$label  ->  $(Get-Text $new $index)  SAVED"
        } finally { if ($script:tx) { try { $script:tx.Rollback() } catch {}; $script:tx = $null } }
    }
    if ($Mode -eq 'Preview') { 'PREVIEW ONLY: nothing changed.' } else { "Finished. Skipped: $skipped" }
}
finally { $con.Close() }
