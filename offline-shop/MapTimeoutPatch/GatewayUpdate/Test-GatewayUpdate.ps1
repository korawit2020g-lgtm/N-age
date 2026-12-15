$ErrorActionPreference='Stop'
Set-StrictMode -Version 2.0
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'Update-Gateway.ps1'),[ref]$tokens,[ref]$errors)
if($errors.Count){throw ($errors|Out-String)}
foreach($definition in $ast.FindAll({param($node)$node -is [Management.Automation.Language.FunctionDefinitionAst]},$false)){Invoke-Expression $definition.Extent.Text}
$checks=New-Object Collections.Generic.List[string]
function Assert-Check([bool]$Value,[string]$Text){if(-not $Value){throw $Text};$checks.Add($Text)}
function Assert-Rejected([scriptblock]$Action,[string]$Text){$rejected=$false;try{&$Action|Out-Null}catch{$rejected=$true};Assert-Check $rejected $Text}
$workspace=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..'))
$oldSource=Join-Path $workspace 'deliverables\Nage9-OfflineShop-Fix-v1\Server\GatewayUpdate\app\NageOfflineShopGateway.exe'
$payload=Join-Path $workspace 'deliverables\Nage9-OfflineShop-Fix-v2\Server\GatewayUpdate\app\NageOfflineShopGateway.exe'
if(-not (Test-Path -LiteralPath $payload)){$payload=Join-Path $workspace '.staging\publish\gateway\NageOfflineShopGateway.exe'}
$area=Join-Path ([IO.Path]::GetTempPath()) ('Nage9-GatewayUpdate-QA-'+[guid]::NewGuid().ToString('N'))
$script:qaRoot=Join-Path $area 'Server';$package=Join-Path $area 'Update'
$script:qaState='Stopped';$script:qaAccount='NT SERVICE\Nage9OfflineShop';$script:qaAdmin=$true;$script:qaPathOverride='';$script:qaProcesses=@()
function Test-GatewayUpdateAdministrator{return $script:qaAdmin}
function Get-CimInstance{
    param($ClassName,$Filter,$ErrorAction)
    if($ClassName -eq 'Win32_Process'){return $script:qaProcesses}
    $path='"'+(Join-Path $script:qaRoot 'app\NageOfflineShopGateway.exe')+'" --config "'+(Join-Path $script:qaRoot 'settings.json')+'"'
    if($script:qaPathOverride){$path=$script:qaPathOverride}
    return [pscustomobject]@{Name='Nage9OfflineShop';State=$script:qaState;PathName=$path;StartName=$script:qaAccount;ProcessId=0}
}
$writer=${function:Set-GatewayUpdateBytes}
try{
    New-Item -ItemType Directory -Path (Join-Path $script:qaRoot 'app') -Force | Out-Null
    New-Item -ItemType Directory -Path $package -Force | Out-Null
    $exe=Join-Path $script:qaRoot 'app\NageOfflineShopGateway.exe';$csv=Join-Path $script:qaRoot 'APP-SHA256.csv';$settings=Join-Path $script:qaRoot 'settings.json'
    Copy-Item -LiteralPath $oldSource -Destination $exe
    $oldBytes=(Get-Item -LiteralPath $exe).Length
    $oldHashLower=(Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText($csv,"Path,Bytes,SHA256`r`napp\NageOfflineShopGateway.exe,$oldBytes,$oldHashLower`r`n",[Text.Encoding]::ASCII)
    [IO.File]::WriteAllText($settings,'{"ListenUrl":"https://0.0.0.0:8444","UpstreamPort":100,"LocalMachineThumbprint":"SYNTHETIC-TEST"}')
    $settingsBefore=(Get-FileHash -LiteralPath $settings -Algorithm SHA256).Hash
    $oldHash=(Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash;$oldCsv=(Get-FileHash -LiteralPath $csv -Algorithm SHA256).Hash
    $audit=Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Audit' $package
    Assert-Check ($audit.Status -eq 'Audited' -and -not (Test-Path -LiteralPath (Join-Path $package 'backups'))) 'Audit validates the installed service and old/new EXE hashes without writing any file'
    $audit=Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Audit' $package $true
    Assert-Check ($audit.Status -eq 'Audited' -and -not (Test-Path -LiteralPath (Join-Path $package 'backups'))) 'Audit RequireStopped verifies the stopped service and process gate while remaining read-only'
    $script:qaState='Running'
    Assert-Rejected {Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Audit' $package $true} 'Audit RequireStopped refuses a running Gateway before a combined installer can change maps'
    Assert-Rejected {Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package} 'Apply refuses a running service without stopping it'
    $script:qaState='Stopped';$script:qaAccount='LocalSystem'
    Assert-Rejected {Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package} 'A different service account is refused'
    $script:qaAccount='NT SERVICE\Nage9OfflineShop';$script:qaPathOverride='"C:\AnotherGame\gateway.exe"'
    Assert-Rejected {Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package} 'A different service command/path is refused'
    $script:qaPathOverride='';$script:qaAdmin=$false
    Assert-Rejected {Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package} 'Apply requires administrator rights'
    $script:qaAdmin=$true;$script:qaProcesses=@([pscustomobject]@{Name='NageOfflineShopGateway.exe';ExecutablePath=$null;ProcessId=987})
    Assert-Rejected {Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package} 'An unknown Gateway executable path fails closed'
    $script:qaProcesses=@([pscustomobject]@{Name='NageOfflineShopGateway.exe';ExecutablePath=$exe;ProcessId=987})
    Assert-Rejected {Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package} 'A surviving Gateway process is refused even when its service reports Stopped'
    $script:qaProcesses=@();$script:qaWrites=0
    function Set-GatewayUpdateBytes([string]$Path,[byte[]]$Bytes){$script:qaWrites++;if($script:qaWrites -eq 2){throw 'Injected APP manifest write failure'};&$writer $Path $Bytes}
    Assert-Rejected {Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package} 'An injected manifest-write failure is reported'
    Assert-Check ((Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -eq $oldHash -and (Get-FileHash -LiteralPath $csv -Algorithm SHA256).Hash -eq $oldCsv) 'After the injected failure both installed EXE and APP manifest match their original hashes'
    Set-Item -LiteralPath Function:\Set-GatewayUpdateBytes -Value $writer
    $applied=Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package
    Assert-Check ($applied.Status -eq 'Applied' -and $applied.Changed -eq 2) 'Apply replaces only the EXE and APP manifest from the exact supported old build'
    Assert-Check ((Get-FileHash -LiteralPath $settings -Algorithm SHA256).Hash -eq $settingsBefore) 'settings.json remains byte-identical; its ports and certificate reference are preserved'
    $manifest=Import-Csv -LiteralPath $csv
    Assert-Check ($manifest.Path -eq 'app\NageOfflineShopGateway.exe' -and $manifest.Bytes -eq '50379124' -and $manifest.SHA256 -eq 'd478b94cf57df75729225289226556e0ba0c66e1ac7d9d14fead97db1dc0f5b3') 'New APP manifest is compatible with the existing Gateway setup verification'
    Assert-Check ((Get-FileHash -LiteralPath (Join-Path $applied.BackupPath 'NageOfflineShopGateway.exe') -Algorithm SHA256).Hash -eq $oldHash -and (Get-FileHash -LiteralPath (Join-Path $applied.BackupPath 'APP-SHA256.csv') -Algorithm SHA256).Hash -eq $oldCsv) 'Both previous installed files are backed up with verified full hashes'
    $again=Invoke-GatewayBinaryUpdate $script:qaRoot $payload 'Apply' $package
    Assert-Check ($again.Status -eq 'AlreadyUpdated' -and $again.Changed -eq 0) 'Applying the Gateway hotfix twice is idempotent'
    [pscustomobject]@{status='PASS';checks=$checks.Count;passed=$checks;NativeGameExecuted=$false;GatewayExecuted=$false;RealServerModified=$false;SqlOpened=$false;ServicesStopped=$false;PowerShellVersion=$PSVersionTable.PSVersion.ToString()} | ConvertTo-Json -Depth 5
}finally{
    $absolute=[IO.Path]::GetFullPath($area);$temp=[IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')+'\'
    if(-not $absolute.StartsWith($temp,[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::GetFileName($absolute) -notmatch '^Nage9-GatewayUpdate-QA-[0-9a-f]{32}$'){throw 'Unsafe fixture cleanup target.'}
    if(Test-Path -LiteralPath $absolute){Remove-Item -LiteralPath $absolute -Recurse -Force}
}
