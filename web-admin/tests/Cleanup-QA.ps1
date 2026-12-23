$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
. "$root\deliverables\Nage9-VM-192.168.1.13\Server\Setup-Scripts\Nage.Common.ps1"
$state=Get-Content "$root\.staging\web-qa-state.json" -Raw | ConvertFrom-Json
$cn=Open-NageSql '.\SQLEXPRESS'
try {
 foreach($p in $state.Databases.PSObject.Properties){
  $name=[string]$p.Value
  if($name -notmatch '^CodexWebTest_(Game|Member|Admin)_[a-f0-9]{8}$'){throw 'Refusing to detach an unexpected database'}
  $exists=Get-NageSqlTable $cn "SELECT DB_ID(N'$name') AS Id"
  if($exists.Rows[0].Id -isnot [DBNull]){Invoke-NageSql $cn "USE master; EXEC master.dbo.sp_detach_db @dbname=N'$name';"}
 }
 $login=[string]$state.SqlLogin
 if($login -notmatch '^CodexWebTest_App_[a-f0-9]{8}$'){throw 'Refusing to remove an unexpected test principal'}
 Invoke-NageSql $cn "IF SUSER_ID(N'$login') IS NOT NULL DROP LOGIN [$login];"
}finally{$cn.Close()}
# Certificates were created only by Prepare-TLS in the user's Personal store.
# Never touch LocalMachine or Trusted Root certificates.
Get-ChildItem 'Cert:\CurrentUser\My' | Where-Object {$_.Subject -eq 'CN=Nage9-Web-QA' -and $_.FriendlyName -eq 'Nage9 disposable web QA' -and $_.NotAfter -lt (Get-Date).AddDays(2)} | ForEach-Object {
 $certPath='Cert:\CurrentUser\My\'+$_.Thumbprint
 if($certPath -notmatch '^Cert:\\CurrentUser\\My\\[A-Fa-f0-9]{40}$'){throw 'Unexpected certificate path'}
 Remove-Item -LiteralPath $certPath -DeleteKey
}
Write-Output 'Isolated web databases detached, owned test SQL login removed, disposable Personal-store certificates removed. No game/SQL service was stopped.'
