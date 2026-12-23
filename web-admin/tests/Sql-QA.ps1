$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
. "$root\deliverables\Nage9-VM-192.168.1.13\Server\Setup-Scripts\Nage.Common.ps1"
$state=Get-Content "$root\.staging\web-qa-state.json" -Raw | ConvertFrom-Json
$inputData=[Console]::In.ReadToEnd() | ConvertFrom-Json
$game=[string]$state.Databases.NAGE;$member=[string]$state.Databases.NageMember;$admin=[string]$state.Databases.Admin
foreach($db in @($game,$member,$admin)){if($db -notmatch '^CodexWebTest_[A-Za-z0-9_]+$'){throw 'Not an isolated test database'}}
$sql=([string]$inputData.Sql).Replace('{GAME}','['+$game+']').Replace('{MEMBER}','['+$member+']').Replace('{ADMIN}','['+$admin+']').Replace('{LOGIN}',[string]$state.SqlLogin)
$cn=Open-NageSql '.\SQLEXPRESS'
try {
 $table=Get-NageSqlTable $cn $sql
 $rows=@(foreach($r in $table.Rows){$v=[ordered]@{};foreach($c in $table.Columns){$v[$c.ColumnName]=if($r[$c] -is [DBNull]){$null}else{$r[$c]}};[pscustomobject]$v})
 ConvertTo-Json -InputObject $rows -Depth 8 -Compress
}finally{$cn.Close()}
