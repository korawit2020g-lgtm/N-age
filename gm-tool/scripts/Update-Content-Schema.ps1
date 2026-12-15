[CmdletBinding()]
param(
    [string]$SqlServer='.\NAGE',
    [string]$AdminDatabase='NageWebAdmin',
    [switch]$PlanOnly
)
$ErrorActionPreference='Stop'
if($SqlServer -ine '.\NAGE' -and $SqlServer -ine ($env:COMPUTERNAME+'\NAGE')){throw 'Run this on the NAGE SQL server using the local named instance.'}
if($AdminDatabase -notmatch '^[A-Za-z][A-Za-z0-9_]{0,100}$' -or $AdminDatabase -in @('NAGE','NageMember','master','model','msdb','tempdb')){throw 'Specify the dedicated GMTool Admin database.'}
# Prefer the copy shipped with gm-tool (gm-tool\sql\ContentSchema.sql, kept identical to web-admin\sql);
# fall back to the repository layout only when running from a source checkout.
$taskSchemaPath=Join-Path $PSScriptRoot '..\sql\ContentSchema.sql'
if(-not (Test-Path -LiteralPath $taskSchemaPath)){$taskSchemaPath=Join-Path $PSScriptRoot '..\..\web-admin\sql\ContentSchema.sql'}
$taskSchema=Get-Content -LiteralPath $taskSchemaPath -Raw -Encoding UTF8
if($PlanOnly){Write-Output ('USE ['+$AdminDatabase+'];'+[Environment]::NewLine+$taskSchema);exit 0}
$taskBuilder=New-Object System.Data.SqlClient.SqlConnectionStringBuilder
$taskBuilder.DataSource=$SqlServer;$taskBuilder.InitialCatalog=$AdminDatabase;$taskBuilder.IntegratedSecurity=$true
$taskBuilder.ApplicationName='Nage9 GMTool content-backup setup';$taskBuilder.ConnectTimeout=10
$taskConnection=New-Object System.Data.SqlClient.SqlConnection($taskBuilder.ConnectionString)
try{
    $taskConnection.Open()
    $taskCheck=$taskConnection.CreateCommand()
    $taskCheck.CommandText="SELECT CONVERT(varchar(40),SERVERPROPERTY('ProductVersion')) AS Version,CONVERT(nvarchar(128),SERVERPROPERTY('InstanceName')) AS InstanceName"
    $taskAdapter=New-Object System.Data.SqlClient.SqlDataAdapter($taskCheck)
    $taskFacts=New-Object System.Data.DataTable
    [void]$taskAdapter.Fill($taskFacts)
    $taskVersion=[version]([string]$taskFacts.Rows[0].Version)
    if([string]$taskFacts.Rows[0].InstanceName -ine 'NAGE' -or $taskVersion.Major -ne 12 -or $taskVersion -lt [version]'12.0.6024.0'){throw 'The local NAGE SQL Server 2014 SP3 instance is required.'}
    $taskTransaction=$taskConnection.BeginTransaction()
    try{
        $taskCommand=$taskConnection.CreateCommand();$taskCommand.Transaction=$taskTransaction
        $taskCommand.CommandTimeout=30;$taskCommand.CommandText=$taskSchema
        [void]$taskCommand.ExecuteNonQuery();$taskTransaction.Commit()
    }catch{$failure=$_;try{$taskTransaction.Rollback()}catch{};throw $failure}finally{$taskTransaction.Dispose()}
    Write-Output ('Content backup tables are ready in '+$AdminDatabase+'. Owner credentials and game data were not changed.')
}finally{$taskConnection.Dispose()}
