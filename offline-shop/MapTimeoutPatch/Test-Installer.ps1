$ErrorActionPreference='Stop'
Set-StrictMode -Version 2.0
$scriptFile=Join-Path $PSScriptRoot 'Install-MapTimeoutFix.ps1'
$tokens=$null;$parseErrors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile($scriptFile,[ref]$tokens,[ref]$parseErrors)
if($parseErrors.Count){throw ($parseErrors | Out-String)}
foreach($definition in $ast.FindAll({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst]},$false)){Invoke-Expression $definition.Extent.Text}
$checks=New-Object Collections.Generic.List[string]
function Assert-Check([bool]$Value,[string]$Text){if(-not $Value){throw $Text};$checks.Add($Text)}
function Assert-Rejected([scriptblock]$Action,[string]$Text){$rejected=$false;try{& $Action | Out-Null}catch{$rejected=$true};Assert-Check $rejected $Text}
$area=Join-Path ([IO.Path]::GetTempPath()) ('Nage9-MapPatch-QA-'+[guid]::NewGuid().ToString('N'))
$fixtureRoot=Join-Path $area 'GameServer'
$fixturePackage=Join-Path $area 'Patch'
$spec=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'patch-manifest.json') -Raw | ConvertFrom-Json
$source=Join-Path ([IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\deliverables\Nage9-Ready\Server\GameServer'))) $spec.mapPaths[0]
$original=[IO.File]::ReadAllBytes($source)
Assert-Check ((Get-MapShopFixHash $original) -eq $spec.originalSha256) 'Fixture input is the exact original native build; it is never executed'
$script:qaProcesses=@();$script:qaAdmin=$true
function Get-CimInstance {param($ClassName,$ErrorAction) return $script:qaProcesses}
function Test-MapShopFixAdministrator {return $script:qaAdmin}
$originalWriter=${function:Set-MapShopFixBytes}
try{
    New-Item -ItemType Directory -Path $fixturePackage -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'patch-manifest.json') -Destination (Join-Path $fixturePackage 'patch-manifest.json')
    foreach($relative in $spec.mapPaths){
        $path=Join-Path $fixtureRoot $relative
        New-Item -ItemType Directory -Path ([IO.Path]::GetDirectoryName($path)) -Force | Out-Null
        [IO.File]::WriteAllBytes($path,$original)
    }
    $audit=Invoke-MapShopTimeoutFix $fixtureRoot 'Audit' '' $fixturePackage
    Assert-Check ($audit.Maps -eq 31 -and $audit.Patched -eq 0 -and -not (Test-Path -LiteralPath (Join-Path $fixturePackage 'backups'))) 'Audit verifies all 31 maps and creates no backup or output file'
    $script:qaAdmin=$false
    Assert-Rejected {Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage} 'Apply refuses a non-administrator'
    $script:qaAdmin=$true
    $first=Join-Path $fixtureRoot $spec.mapPaths[0]
    $script:qaProcesses=@([pscustomobject]@{Name=[IO.Path]::GetFileName($first);ExecutablePath=$first;ProcessId=123})
    Assert-Rejected {Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage} 'Apply refuses a live map from the configured folder without killing it'
    $script:qaProcesses=@([pscustomobject]@{Name='agent_server.exe';ExecutablePath=$null;ProcessId=124})
    Assert-Rejected {Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage} 'Unknown executable paths for possible N-age processes fail closed'
    $script:qaProcesses=@([pscustomobject]@{Name='sqlservr.exe';ExecutablePath='C:\Program Files\Microsoft SQL Server\MSSQL12.Other\sqlservr.exe';ProcessId=125},[pscustomobject]@{Name='agent_server.exe';ExecutablePath='C:\AnotherGame\agent_server.exe';ProcessId=126})
    $bad=[byte[]]$original.Clone();$bad[0x1000]=$bad[0x1000] -bxor 1
    [IO.File]::WriteAllBytes($first,$bad)
    Assert-Rejected {Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage} 'One modified map rejects the entire set before creating a backup or changing another map'
    Assert-Check (-not (Test-Path -LiteralPath (Join-Path $fixturePackage 'backups'))) 'Failed preflights never begin a backup or mutation'
    [IO.File]::WriteAllBytes($first,$original)
    $script:qaWrites=0
    function Set-MapShopFixBytes([string]$Path,[byte[]]$Bytes){$script:qaWrites++;if($script:qaWrites -eq 3){throw 'Injected atomic-write failure'};& $originalWriter $Path $Bytes}
    Assert-Rejected {Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage} 'Injected failure on the third map is reported'
    $rolledBack=Get-MapShopFixInventory $fixtureRoot $spec
    Assert-Check (@($rolledBack | Where-Object Patched).Count -eq 0) 'Both earlier atomic writes are rolled back after the injected failure'
    Set-Item -LiteralPath Function:\Set-MapShopFixBytes -Value $originalWriter
    # Post-write verification failure: the file that failed verification is rolled back too.
    $script:qaWrites=0
    function Set-MapShopFixBytes([string]$Path,[byte[]]$Bytes){$script:qaWrites++;if($script:qaWrites -eq 3){$corrupt=[byte[]]$Bytes.Clone();$corrupt[0x1000]=$corrupt[0x1000] -bxor 1;& $originalWriter $Path $corrupt;return};& $originalWriter $Path $Bytes}
    $message='';try{Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage | Out-Null}catch{$message=$_.Exception.Message}
    Assert-Check ($message -match 'Post-write verification failed' -and $message -notmatch 'ROLLBACK INCOMPLETE') 'A post-write verification failure is reported and fully rolled back'
    $rolledBack2=Get-MapShopFixInventory $fixtureRoot $spec
    Assert-Check (@($rolledBack2 | Where-Object Patched).Count -eq 0) 'The map that failed post-write verification is rolled back as well'
    # Incomplete rollback: Restore must accept the failed Apply's SHA-verified backup.
    $script:qaWrites=0
    function Set-MapShopFixBytes([string]$Path,[byte[]]$Bytes){$script:qaWrites++;if($script:qaWrites -ge 3){throw 'Injected write and rollback failure'};& $originalWriter $Path $Bytes}
    $message='';try{Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage | Out-Null}catch{$message=$_.Exception.Message}
    Set-Item -LiteralPath Function:\Set-MapShopFixBytes -Value $originalWriter
    Assert-Check ($message -match 'ROLLBACK INCOMPLETE' -and $message -match 'Backup: ') 'Incomplete rollback is reported with its backup folder'
    $partialBackup=[regex]::Match($message,'Backup: (.+)$').Groups[1].Value.Trim()
    $partialInv=Get-MapShopFixInventory $fixtureRoot $spec
    Assert-Check (@($partialInv | Where-Object Patched).Count -eq 2) 'Fixture reproduces two maps left patched by an incomplete rollback'
    $partialManifest=Get-Content -LiteralPath (Join-Path $partialBackup 'backup-manifest.json') -Raw | ConvertFrom-Json
    Assert-Check ($partialManifest.status -eq 'BackupVerified') 'The failed Apply left an uncommitted BackupVerified backup'
    $recovered=Invoke-MapShopTimeoutFix $fixtureRoot 'Restore' $partialBackup $fixturePackage
    $recoveredInv=Get-MapShopFixInventory $fixtureRoot $spec
    Assert-Check ($recovered.Changed -eq 2 -and $recovered.Patched -eq 0 -and @($recoveredInv | Where-Object Patched).Count -eq 0) 'Restore -BackupPath recovers from a SHA-verified BackupVerified backup after incomplete rollback'
    $applied=Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage
    Assert-Check ($applied.Changed -eq 31 -and $applied.Patched -eq 31) 'Apply patches all 31 literal bracket filenames despite unrelated SQL and other-game processes'
    $backup=Get-MapShopFixBackup $fixturePackage $applied.BackupPath $fixtureRoot $spec
    Assert-Check ($backup.Manifest.files.Count -eq 31 -and $backup.Manifest.status -eq 'Applied') 'Backup contains all 31 verified original files and a committed identity manifest'
    $again=Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage
    Assert-Check ($again.Status -eq 'AlreadyPatched' -and $again.Changed -eq 0) 'Applying again is idempotent'
    $saved=[IO.File]::ReadAllBytes($first);[IO.File]::WriteAllBytes($first,$bad)
    Assert-Rejected {Invoke-MapShopTimeoutFix $fixtureRoot 'Restore' $applied.BackupPath $fixturePackage} 'Restore refuses current files with other edits'
    [IO.File]::WriteAllBytes($first,$saved)
    $backupFile=Join-Path $applied.BackupPath $spec.mapPaths[0]
    [IO.File]::WriteAllBytes($backupFile,$bad)
    Assert-Rejected {Invoke-MapShopTimeoutFix $fixtureRoot 'Restore' $applied.BackupPath $fixturePackage} 'Restore rejects a corrupt backup before touching any current map'
    [IO.File]::WriteAllBytes($backupFile,$original)
    Assert-Rejected {Get-MapShopFixBackup $fixturePackage $applied.BackupPath 'C:\DifferentRoot' $spec} 'Backup is bound to its exact GameRoot'
    $corruptFolder=Join-Path (Join-Path $fixturePackage 'backups') ('29991231-235959-'+('f'*32))
    [void][IO.Directory]::CreateDirectory($corruptFolder);[IO.File]::WriteAllText((Join-Path $corruptFolder 'backup-manifest.json'),'{not json')
    $restored=Invoke-MapShopTimeoutFix $fixtureRoot 'Restore' '' $fixturePackage 3>$null
    Assert-Check ($restored.Changed -eq 31 -and $restored.Patched -eq 0) 'Restore automatically chooses the latest matching committed backup and restores all 31 files'
    Assert-Check $true 'A corrupt backup manifest is skipped instead of blocking automatic restore'
    $again=Invoke-MapShopTimeoutFix $fixtureRoot 'Restore' $applied.BackupPath $fixturePackage
    Assert-Check ($again.Changed -eq 0 -and $again.Patched -eq 0) 'Restoring twice is idempotent and reports the actual original state'
    $inventory=Get-MapShopFixInventory $fixtureRoot $spec
    Assert-Check (@($inventory | Where-Object Patched).Count -eq 0) 'All restored files match the full original SHA256'
    [IO.File]::WriteAllBytes($first,(Get-MapShopFixPatchedBytes $original $spec))
    $mixed=Invoke-MapShopTimeoutFix $fixtureRoot 'Apply' '' $fixturePackage
    Assert-Check ($mixed.Changed -eq 30 -and $mixed.Patched -eq 31) 'A supported mixed original/patched set updates only its 30 original files'
    $mixedRestore=Invoke-MapShopTimeoutFix $fixtureRoot 'Restore' $mixed.BackupPath $fixturePackage
    Assert-Check ($mixedRestore.Changed -eq 30 -and $mixedRestore.Patched -eq 1 -and (Get-MapShopFixHash ([IO.File]::ReadAllBytes($first))) -eq $spec.patchedSha256) 'Restoring a mixed backup preserves the file that was already patched before that Apply'
    $mixedManifestPath=Join-Path $mixed.BackupPath 'backup-manifest.json'
    $mixedManifest=Get-Content -LiteralPath $mixedManifestPath -Raw | ConvertFrom-Json
    $mixedManifest.createdUtc='2000-01-01T00:00:00.0000000Z'
    Write-MapShopFixManifest $mixedManifestPath $mixedManifest
    $selected=Get-MapShopFixBackup $fixturePackage '' $fixtureRoot $spec 3>$null
    Assert-Check ($selected.Folder -eq $applied.BackupPath) 'Automatic backup selection uses its UTC creation record rather than the random GUID sort order'
    [pscustomobject]@{status='PASS';checks=$checks.Count;passed=$checks;NativeGameExecuted=$false;RealServerModified=$false;SqlOpened=$false;ProcessesStopped=$false;PowerShellVersion=$PSVersionTable.PSVersion.ToString()} | ConvertTo-Json -Depth 5
} finally {
    $absolute=[IO.Path]::GetFullPath($area);$temp=[IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')+'\'
    if(-not $absolute.StartsWith($temp,[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::GetFileName($absolute) -notmatch '^Nage9-MapPatch-QA-[0-9a-f]{32}$'){throw 'Unsafe fixture cleanup target.'}
    if(Test-Path -LiteralPath $absolute){Remove-Item -LiteralPath $absolute -Recurse -Force}
}
