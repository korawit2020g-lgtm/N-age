[CmdletBinding()]
param(
    [string]$SqlInstance='WIN-V61IEHIOU8I\NAGE',
    [string]$OutputDirectory=''
)
$ErrorActionPreference='Stop'
if(-not $OutputDirectory){
    $OutputDirectory=Join-Path ([Environment]::GetFolderPath('Desktop')) ('Nage9-Drop-Scope-'+(Get-Date -Format 'yyyyMMdd-HHmmss'))
}
if(Test-Path -LiteralPath $OutputDirectory){throw 'Output directory already exists. Choose a new -OutputDirectory.'}
$taskQueryPath=Join-Path $PSScriptRoot 'DiscoverScope.sql'
$taskQuery=Get-Content -LiteralPath $taskQueryPath -Raw -Encoding UTF8
if($taskQuery -match '(?im)^\s*GO\s*$'){throw 'DiscoverScope.sql must be one SQL batch.'}
$taskBuilder=New-Object System.Data.SqlClient.SqlConnectionStringBuilder
$taskBuilder.DataSource=$SqlInstance
$taskBuilder.InitialCatalog='NAGE'
$taskBuilder.IntegratedSecurity=$true
$taskBuilder.ConnectTimeout=15
$taskBuilder.ApplicationName='Nage9.DropScope.ReadOnlyReport'
$taskConnection=New-Object System.Data.SqlClient.SqlConnection($taskBuilder.ConnectionString)
$taskSet=New-Object System.Data.DataSet
try{
    Write-Output ('Reading NPC/drop scope from '+$SqlInstance+' / NAGE with Windows authentication...')
    $taskConnection.Open()
    $taskGuard=$taskConnection.CreateCommand()
    $taskGuard.CommandText="SELECT CONVERT(nvarchar(128),SERVERPROPERTY('ServerName')) AS ServerName, CONVERT(nvarchar(128),SERVERPROPERTY('InstanceName')) AS InstanceName, DB_NAME() AS DatabaseName"
    $taskAdapter=New-Object System.Data.SqlClient.SqlDataAdapter($taskGuard)
    $taskTarget=New-Object System.Data.DataTable
    [void]$taskAdapter.Fill($taskTarget)
    if($taskTarget.Rows.Count -ne 1 -or $taskTarget.Rows[0].InstanceName -ine 'NAGE' -or $taskTarget.Rows[0].DatabaseName -ine 'NAGE'){
        throw 'Connected target is not the NAGE instance and NAGE database.'
    }
    $taskServerName=[string]$taskTarget.Rows[0].ServerName
    $taskCommand=$taskConnection.CreateCommand()
    $taskCommand.CommandTimeout=60
    $taskCommand.CommandText=$taskQuery
    $taskAdapter=New-Object System.Data.SqlClient.SqlDataAdapter($taskCommand)
    [void]$taskAdapter.Fill($taskSet)
}finally{$taskConnection.Dispose()}
$taskResultNames=@('Metadata','ColumnMetadata','NpcTemplates','BossQuestReferences','NpcDropRows','GroupNpcReferences','GroupTotals')
if($taskSet.Tables.Count -ne $taskResultNames.Count){throw 'The scope query result count differs from the reviewed seven-set report.'}
New-Item -ItemType Directory -Path $OutputDirectory | Out-Null
$taskTableReports=@()
for($taskIndex=0;$taskIndex -lt $taskSet.Tables.Count;$taskIndex++){
    $taskTable=$taskSet.Tables[$taskIndex]
    $taskColumns=@($taskTable.Columns | ForEach-Object {$_.ColumnName})
    $taskName=('{0:D2}-{1}.csv' -f ($taskIndex+1),$taskResultNames[$taskIndex])
    $taskPath=Join-Path $OutputDirectory $taskName
    if($taskTable.Rows.Count){
        # byte[] columns (e.g. NpcNameBytes) would export as 'System.Byte[]'; write 0x-prefixed hex instead.
        $taskRows=foreach($taskRow in $taskTable.Rows){
            $taskRecord=[ordered]@{}
            foreach($taskColumnName in $taskColumns){
                $taskValue=$taskRow[$taskColumnName]
                if($taskValue -is [byte[]]){
                    $taskValue='0x'+[BitConverter]::ToString($taskValue).Replace('-','')
                }
                $taskRecord[$taskColumnName]=$taskValue
            }
            New-Object -TypeName PSObject -Property $taskRecord
        }
        $taskRows | Export-Csv -LiteralPath $taskPath -NoTypeInformation -Encoding UTF8
    }else{
        ('"'+(($taskColumns | ForEach-Object {$_ -replace '"','""'}) -join '","')+'"') | Set-Content -LiteralPath $taskPath -Encoding UTF8
    }
    $taskTableReports+=[ordered]@{file=$taskName;rows=$taskTable.Rows.Count;columns=$taskColumns}
}
$taskReport=[ordered]@{
    status='READ_ONLY_SCOPE_EXPORTED'
    server_name=$taskServerName
    database='NAGE'
    captured_utc=[DateTime]::UtcNow.ToString('o')
    query_sha256=(Get-FileHash -LiteralPath $taskQueryPath -Algorithm SHA256).Hash.ToLowerInvariant()
    sql_data_modified=$false
    account_or_password_tables_queried=$false
    tables=$taskTableReports
}
$taskReport | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $OutputDirectory 'Scope-Summary.json') -Encoding UTF8
$taskArchive=$OutputDirectory+'.zip'
if(Test-Path -LiteralPath $taskArchive){throw 'Report ZIP already exists. CSV output was preserved.'}
Compress-Archive -LiteralPath $OutputDirectory -DestinationPath $taskArchive
Write-Output ('Saved read-only NPC/drop report: '+$taskArchive)
Write-Output 'No drop values were changed. This report is needed to select normal NPC groups without changing shared/protected boss groups.'
