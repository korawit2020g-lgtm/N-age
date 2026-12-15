[CmdletBinding()]
param(
    [ValidateSet('Audit','Apply')][string]$Mode='Audit',
    [string]$GatewayRoot='C:\N-age\Nage9-Offline-Shop-Lab\Server',
    [string]$PayloadPath='',
    [switch]$RequireStopped
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version 2.0

function Get-GatewayUpdateHash([byte[]]$Bytes){
    $sha=[Security.Cryptography.SHA256]::Create()
    try{return ([BitConverter]::ToString($sha.ComputeHash($Bytes))).Replace('-','').ToLowerInvariant()}finally{$sha.Dispose()}
}
function Assert-GatewayUpdatePlainPath([string]$Path,[bool]$Directory){
    $item=Get-Item -LiteralPath $Path -Force
    if($item.PSIsContainer -ne $Directory -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw "Unexpected file/directory or reparse point: $Path"}
}
function Test-GatewayUpdateAdministrator {
    $principal=New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}
function Get-GatewayUpdateService([string]$Root,[bool]$RequireStopped){
    $expected='"'+(Join-Path $Root 'app\NageOfflineShopGateway.exe')+'" --config "'+(Join-Path $Root 'settings.json')+'"'
    $services=@(Get-CimInstance -ClassName Win32_Service -Filter "Name='Nage9OfflineShop'" -ErrorAction Stop)
    if($services.Count -ne 1){throw 'Expected exactly one installed Nage9OfflineShop service. No service was installed or changed.'}
    $service=$services[0]
    if([string]$service.PathName -ine $expected -or [string]$service.StartName -ine 'NT SERVICE\Nage9OfflineShop'){throw 'Gateway service path/account differs from this installed GatewayRoot. No file or service was changed.'}
    if($RequireStopped -and $service.State -ne 'Stopped'){throw 'Gateway is not Stopped. Manually run the existing Server\3-Stop-Gateway.cmd first; retained shops disconnect when it stops. This updater never stops a service.'}
    if($RequireStopped){
        foreach($process in @(Get-CimInstance -ClassName Win32_Process -Filter "Name='NageOfflineShopGateway.exe'" -ErrorAction Stop)){
            if([string]::IsNullOrWhiteSpace([string]$process.ExecutablePath)){throw 'A Gateway process has an unknown executable path. Update refused.'}
            if([IO.Path]::GetFullPath([string]$process.ExecutablePath) -ieq (Join-Path $Root 'app\NageOfflineShopGateway.exe')){throw 'The installed Gateway EXE is still running outside or inside the service. Update refused.'}
        }
    }
    return $service
}
function Set-GatewayUpdateBytes([string]$Path,[byte[]]$Bytes){
    $temporary=$Path+'.nage9-'+[guid]::NewGuid().ToString('N')+'.tmp'
    try{
        $stream=New-Object IO.FileStream($temporary,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try{$stream.Write($Bytes,0,$Bytes.Length);$stream.Flush($true)}finally{$stream.Dispose()}
        [IO.File]::Replace($temporary,$Path,[System.Management.Automation.Language.NullString]::Value)
    }finally{if(Test-Path -LiteralPath $temporary){Remove-Item -LiteralPath $temporary -Force}}
}
function Invoke-GatewayBinaryUpdate([string]$GatewayRoot,[string]$PayloadPath,[string]$Mode,[string]$ScriptRoot,[bool]$RequireStopped=$false){
    $supportedOld=@(
        @{Hash='6f254ab7a6b4140462907fab0ad6398d417889650757e5ffbfb9c8ef52275d9d';Length=103866097},
        @{Hash='a7c01d8c6d7bfc8224193e812a3f2b528f377cc3f6a2906bccf8eddc843b6734';Length=50376998}
    )
    $newHash='d478b94cf57df75729225289226556e0ba0c66e1ac7d9d14fead97db1dc0f5b3';$newLength=50379124
    if([string]::IsNullOrWhiteSpace($GatewayRoot) -or [string]::IsNullOrWhiteSpace($ScriptRoot)){throw 'GatewayRoot and ScriptRoot are required.'}
    $GatewayRoot=[IO.Path]::GetFullPath($GatewayRoot).TrimEnd('\')
    if($GatewayRoot -match '["\r\n]'){throw 'Unsupported GatewayRoot.'}
    if([string]::IsNullOrWhiteSpace($PayloadPath)){$PayloadPath=Join-Path $ScriptRoot 'app\NageOfflineShopGateway.exe'}
    $PayloadPath=[IO.Path]::GetFullPath($PayloadPath)
    $exe=Join-Path $GatewayRoot 'app\NageOfflineShopGateway.exe';$appManifest=Join-Path $GatewayRoot 'APP-SHA256.csv';$settings=Join-Path $GatewayRoot 'settings.json'
    Assert-GatewayUpdatePlainPath $GatewayRoot $true
    Assert-GatewayUpdatePlainPath (Join-Path $GatewayRoot 'app') $true
    foreach($path in @($exe,$appManifest,$settings,$PayloadPath)){Assert-GatewayUpdatePlainPath $path $false}
    $mustBeStopped=($Mode -eq 'Apply' -or $RequireStopped)
    if($mustBeStopped -and -not (Test-GatewayUpdateAdministrator)){throw 'Apply or Audit -RequireStopped needs administrator rights to verify service and process paths.'}
    $service=Get-GatewayUpdateService $GatewayRoot $mustBeStopped
    $payload=[IO.File]::ReadAllBytes($PayloadPath)
    if($payload.Length -ne $newLength -or (Get-GatewayUpdateHash $payload) -ne $newHash){throw 'New Gateway payload SHA256/length does not match this hotfix.'}
    $beforeExe=[IO.File]::ReadAllBytes($exe);$beforeHash=Get-GatewayUpdateHash $beforeExe
    $matchesOld=@($supportedOld | Where-Object { $_.Hash -eq $beforeHash -and $_.Length -eq $beforeExe.Length }).Count -gt 0
    if(-not ($matchesOld -or ($beforeHash -eq $newHash -and $beforeExe.Length -eq $newLength))){throw 'Installed Gateway EXE is not one of the exact supported builds. Update refused.'}
    $entries=@(Import-Csv -LiteralPath $appManifest)
    if($entries.Count -ne 1 -or $entries[0].Path -cne 'app\NageOfflineShopGateway.exe' -or [string]$entries[0].Bytes -cne [string]$beforeExe.Length -or $entries[0].SHA256 -ine $beforeHash){throw 'Installed APP-SHA256.csv is not the matching single-EXE manifest. No files changed.'}
    $beforeManifest=[IO.File]::ReadAllBytes($appManifest);$beforeManifestHash=Get-GatewayUpdateHash $beforeManifest
    $settingsHash=(Get-FileHash -LiteralPath $settings -Algorithm SHA256).Hash
    Write-Host "GatewayRoot: $GatewayRoot`nService: $($service.State); account/path verified`nInstalled EXE: $beforeHash`nNew EXE: $newHash"
    if($Mode -eq 'Audit'){
        Write-Host 'GATEWAY AUDIT PASS. No files, settings, certificate, service, ports, firewall or SQL changed.'
        return [pscustomobject]@{Status='Audited';Changed=0;AlreadyUpdated=($beforeHash -eq $newHash);BackupPath=$null}
    }
    if($Mode -ne 'Apply'){throw 'Unsupported mode.'}
    if($beforeHash -eq $newHash){Write-Host 'Gateway already updated. Nothing changed.';return [pscustomobject]@{Status='AlreadyUpdated';Changed=0;AlreadyUpdated=$true;BackupPath=$null}}
    $backupBase=Join-Path $ScriptRoot 'backups'
    if(-not (Test-Path -LiteralPath $backupBase)){[void][IO.Directory]::CreateDirectory($backupBase)}
    Assert-GatewayUpdatePlainPath $backupBase $true
    $backup=Join-Path $backupBase ((Get-Date -Format 'yyyyMMdd-HHmmss')+'-'+[guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory($backup)
    $backupExe=Join-Path $backup 'NageOfflineShopGateway.exe';$backupCsv=Join-Path $backup 'APP-SHA256.csv'
    [IO.File]::WriteAllBytes($backupExe,$beforeExe);[IO.File]::WriteAllBytes($backupCsv,$beforeManifest)
    if((Get-FileHash -LiteralPath $backupExe -Algorithm SHA256).Hash -ine $beforeHash -or (Get-FileHash -LiteralPath $backupCsv -Algorithm SHA256).Hash -ine $beforeManifestHash){throw 'Gateway backup verification failed. Installed files were not changed.'}
    $backupRecord=[ordered]@{schemaVersion=1;gatewayRoot=$GatewayRoot;createdUtc=[DateTime]::UtcNow.ToString('o');beforeExeSha256=$beforeHash;beforeManifestSha256=$beforeManifestHash;afterExeSha256=$newHash;status='BackupVerified'}
    $backupJson=Join-Path $backup 'backup-manifest.json'
    [IO.File]::WriteAllText($backupJson,($backupRecord|ConvertTo-Json),(New-Object Text.UTF8Encoding($false)))
    $csv="Path,Bytes,SHA256`r`napp\NageOfflineShopGateway.exe,$newLength,$newHash`r`n"
    $newManifest=[Text.Encoding]::ASCII.GetBytes($csv);$newManifestHash=Get-GatewayUpdateHash $newManifest
    $wroteExe=$false;$wroteManifest=$false
    # Hashes this script actually left on disk; rollback compares against these
    # so a file that failed post-write verification can still be restored.
    $writtenExeHash=$newHash;$writtenManifestHash=$newManifestHash
    try{
        [void](Get-GatewayUpdateService $GatewayRoot $true)
        if((Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -ine $beforeHash -or (Get-FileHash -LiteralPath $appManifest -Algorithm SHA256).Hash -ine $beforeManifestHash -or (Get-FileHash -LiteralPath $settings -Algorithm SHA256).Hash -ine $settingsHash){throw 'Installed Gateway files/settings changed after preflight.'}
        Set-GatewayUpdateBytes $exe $payload;$wroteExe=$true
        $writtenExeHash=(Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
        if($writtenExeHash -ine $newHash){throw 'Gateway post-write hash mismatch.'}
        Set-GatewayUpdateBytes $appManifest $newManifest;$wroteManifest=$true
        $writtenManifestHash=(Get-FileHash -LiteralPath $appManifest -Algorithm SHA256).Hash
        if($writtenManifestHash -ine $newManifestHash){throw 'APP manifest post-write hash mismatch.'}
        if((Get-FileHash -LiteralPath $settings -Algorithm SHA256).Hash -ine $settingsHash){throw 'Gateway settings changed during update; they were not written by this script.'}
        $backupRecord.status='Applied'
        [IO.File]::WriteAllText($backupJson,($backupRecord|ConvertTo-Json),(New-Object Text.UTF8Encoding($false)))
    }catch{
        $failure=$_.Exception.Message;$errors=New-Object Collections.Generic.List[string]
        if($wroteManifest){try{if((Get-FileHash -LiteralPath $appManifest -Algorithm SHA256).Hash -ine $writtenManifestHash){throw 'Manifest was edited externally.'};Set-GatewayUpdateBytes $appManifest $beforeManifest;if((Get-FileHash -LiteralPath $appManifest -Algorithm SHA256).Hash -ine $beforeManifestHash){throw 'Manifest rollback hash mismatch.'}}catch{$errors.Add($_.Exception.Message)}}
        if($wroteExe){try{if((Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -ine $writtenExeHash){throw 'EXE was edited externally.'};Set-GatewayUpdateBytes $exe $beforeExe;if((Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -ine $beforeHash){throw 'EXE rollback hash mismatch.'}}catch{$errors.Add($_.Exception.Message)}}
        if($errors.Count){throw ($failure+' ROLLBACK INCOMPLETE: '+($errors -join '; ')+' Backup: '+$backup)}
        throw ($failure+' All changed Gateway files were rolled back. Backup: '+$backup)
    }
    Write-Host "GATEWAY UPDATE PASS. EXE and APP-SHA256.csv updated. Backup: $backup"
    Write-Host 'settings.json, certificate, service account and ports were preserved. No service was started/stopped. Use the existing Server\2-Start-Gateway.cmd after starting N-age.'
    return [pscustomobject]@{Status='Applied';Changed=2;AlreadyUpdated=$false;BackupPath=$backup}
}
try{
    Invoke-GatewayBinaryUpdate -GatewayRoot $GatewayRoot -PayloadPath $PayloadPath -Mode $Mode -ScriptRoot $PSScriptRoot -RequireStopped ([bool]$RequireStopped) | Format-List
    exit 0
}catch{Write-Error $_;exit 1}
