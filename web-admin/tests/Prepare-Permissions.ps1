$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
. "$root\deliverables\Nage9-VM-192.168.1.13\Server\Setup-Scripts\Nage.Common.ps1"
$state=Get-Content "$root\.staging\web-qa-state.json" -Raw | ConvertFrom-Json
$cn=Open-NageSql '.\SQLEXPRESS'
try {
 $existing=Get-NageSqlTable $cn ("USE ["+$state.Databases.Admin+"]; SELECT SUSER_SNAME(sid) AS LoginName FROM sys.database_principals WHERE name='NageWebApp'")
 if($existing.Rows.Count -eq 1){$login=[string]$existing.Rows[0].LoginName;if($login -notmatch '^CodexWebTest_App_[a-f0-9]+$'){throw 'Unexpected test principal'}}
 else {
  $login='CodexWebTest_App_'+[guid]::NewGuid().ToString('N').Substring(0,8)
  $testSecret=[guid]::NewGuid().ToString('N')+'aA!19'
  Invoke-NageSql $cn "CREATE LOGIN [$login] WITH PASSWORD=N'$testSecret',CHECK_POLICY=OFF;"
 }
 $grant=Get-Content "$PSScriptRoot\..\sql\Grant-AppPermissions.sql" -Raw
 $grant=$grant.Replace('[NT SERVICE\Nage9WebAdmin]','['+$login+']').Replace('[NageWebAdmin]','['+$state.Databases.Admin+']').Replace('[NageMember]','['+$state.Databases.NageMember+']').Replace('[NAGE]','['+$state.Databases.NAGE+']')
 Invoke-NageSql $cn $grant
 $config=Get-Content $state.Settings -Raw | ConvertFrom-Json
 $config | Add-Member -NotePropertyName TestSqlLogin -NotePropertyValue $login -Force
 $config | ConvertTo-Json | Set-Content $state.Settings -Encoding UTF8
 $state | Add-Member -NotePropertyName SqlLogin -NotePropertyValue $login -Force
 $state | ConvertTo-Json -Depth 5 | Set-Content "$root\.staging\web-qa-state.json" -Encoding UTF8
 Write-Output 'Isolated limited SQL principal and column permissions created.'
}finally{$testSecret=$null;$cn.Close()}
