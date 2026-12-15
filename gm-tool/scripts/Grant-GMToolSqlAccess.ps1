param(
 [Parameter(Mandatory=$true)][string]$LoginName,
 [string]$SqlServer='.\NAGE',
 [string]$GameDatabase='NAGE',
 [string]$MemberDatabase='NageMember',
 [string]$AdminDatabase='NageWebAdmin',
 [switch]$PlanOnly
)
$ErrorActionPreference='Stop'
if($SqlServer -ine '.\NAGE' -and $SqlServer -ine ($env:COMPUTERNAME+'\NAGE')){throw 'Run this setup on the SQL server using the local NAGE instance.'}
foreach($db in @($GameDatabase,$MemberDatabase,$AdminDatabase)){if($db -notmatch '^[A-Za-z][A-Za-z0-9_]{0,100}$'){throw 'Invalid database name'}}
if(@($GameDatabase,$MemberDatabase,$AdminDatabase | Select-Object -Unique).Count -ne 3){throw 'Game, member and admin databases must differ.'}
if($LoginName -notmatch '^[A-Za-z][A-Za-z0-9_@.\\-]{0,127}$'){throw 'Invalid existing SQL/Windows login name'}
$sql=Get-Content (Join-Path $PSScriptRoot '..\sql\Grant-GMToolLogin.sql') -Raw
$sql=$sql.Replace('[GMTOOL_LOGIN]','['+$LoginName+']').Replace('GMTOOL_LOGIN_NAME',$LoginName).Replace('[NageWebAdmin]','['+$AdminDatabase+']').Replace('[NageMember]','['+$MemberDatabase+']').Replace('[NAGE]','['+$GameDatabase+']')
if($PlanOnly){Write-Output $sql;exit 0}
$builder=New-Object System.Data.SqlClient.SqlConnectionStringBuilder
$builder.DataSource=$SqlServer;$builder.InitialCatalog='master';$builder.IntegratedSecurity=$true;$builder.ApplicationName='Nage9 GMTool SQL permissions setup';$builder.ConnectTimeout=7
$cn=New-Object System.Data.SqlClient.SqlConnection($builder.ConnectionString)
try{
 $cn.Open()
 $check=$cn.CreateCommand();$check.CommandText='SELECT SUSER_ID(@name)';[void]$check.Parameters.AddWithValue('@name',$LoginName)
 try{$exists=$check.ExecuteScalar()}finally{$check.Dispose()}
 if($exists -is [DBNull] -or $null -eq $exists){throw 'Create the dedicated SQL Login in SSMS first. This script does not create logins or passwords.'}
 $tx=$cn.BeginTransaction()
 try{$cmd=$cn.CreateCommand();$cmd.Transaction=$tx;$cmd.CommandText=$sql;$cmd.CommandTimeout=30;try{[void]$cmd.ExecuteNonQuery()}finally{$cmd.Dispose()};$tx.Commit()}catch{$tx.Rollback();throw}finally{$tx.Dispose()}
 Write-Output 'GMTool permissions granted to the existing login. No game values, SQL authentication settings, service or firewall settings changed.'
}finally{$cn.Dispose()}
