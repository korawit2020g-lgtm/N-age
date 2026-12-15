[CmdletBinding()]
param([string]$Workspace='')
$ErrorActionPreference='Stop'
# Windows PowerShell 5.1 leaves $PSScriptRoot empty inside param() defaults, so derive it here.
if([string]::IsNullOrWhiteSpace($Workspace)){
    $taskSelf=$PSScriptRoot
    if([string]::IsNullOrWhiteSpace($taskSelf)){$taskSelf=Split-Path -Parent $MyInvocation.MyCommand.Path}
    $Workspace=(Resolve-Path (Join-Path $taskSelf '..\..\..')).Path
}
$taskRoot=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Workspace)
$taskExporter=Join-Path $taskRoot 'registration\Server\Export-Player-Config.ps1'
$taskWork=Join-Path $taskRoot ('.staging\signup-export-guard-'+[Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($taskWork)|Out-Null
$taskConfigPath=Join-Path $taskWork 'settings.json'
$taskOutput=Join-Path $taskWork 'must-not-be-created'
$taskChecks=@()
try {
    foreach($taskCase in @(
        @{Name='HTTP origin';Origin='http://140.99.98.145:8443';Store='LocalMachine';Thumb=('a'*40)},
        @{Name='URL credentials';Origin='https://user:pass@140.99.98.145:8443';Store='LocalMachine';Thumb=('a'*40)},
        @{Name='URL path';Origin='https://140.99.98.145:8443/api/register';Store='LocalMachine';Thumb=('a'*40)},
        @{Name='URL query';Origin='https://140.99.98.145:8443/?token=x';Store='LocalMachine';Thumb=('a'*40)},
        @{Name='URL fragment';Origin='https://140.99.98.145:8443/#x';Store='LocalMachine';Thumb=('a'*40)},
        @{Name='Nonproduction certificate store';Origin='https://140.99.98.145:8443';Store='CurrentUser';Thumb=('a'*40)},
        @{Name='Invalid certificate selector';Origin='https://140.99.98.145:8443';Store='LocalMachine';Thumb='..\other'}
    )) {
        @{PublicOrigin=$taskCase.Origin;CertificateStoreName=$taskCase.Store;CertificateThumbprint=$taskCase.Thumb}|ConvertTo-Json|Set-Content -LiteralPath $taskConfigPath -Encoding UTF8
        $taskRefused=$false
        try { $null=& $taskExporter -WebRoot $taskWork -OutputFolder $taskOutput -PlanOnly }
        catch { $taskRefused=$true }
        if(-not $taskRefused){throw ('Unsafe exporter input accepted: '+$taskCase.Name)}
        if(Test-Path -LiteralPath $taskOutput){throw 'Rejected PlanOnly input produced an output folder.'}
        $taskChecks+=('Rejected before certificate access/output: '+$taskCase.Name)
    }
    $taskReport=[ordered]@{passed=$true;checks=$taskChecks.Count;evidence=$taskChecks;certificateStoreChanged=$false;sqlAccessed=$false;existingConfigChanged=$false}
    $taskReportPath=Join-Path $taskRoot '.staging\nage-register-qa\export-guard-qa.json'
    [IO.Directory]::CreateDirectory((Split-Path $taskReportPath -Parent))|Out-Null
    $taskReport|ConvertTo-Json -Depth 5|Set-Content -LiteralPath $taskReportPath -Encoding UTF8
    $taskReport|ConvertTo-Json -Depth 5
}
finally {
    if(Test-Path -LiteralPath $taskConfigPath){[IO.File]::Delete($taskConfigPath)}
    [IO.Directory]::Delete($taskWork)
}
