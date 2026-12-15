[CmdletBinding()]
param(
    [ValidateSet('Audit','Apply','Restore')][string]$Mode='Audit',
    [string]$GameRoot='C:\N-age\Nage9-WS2019-SQL2014\Nage9-WS2019-SQL2014\server-template',
    [string]$BackupPath=''
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version 2.0

function Get-MapShopFixHash([byte[]]$Bytes) {
    $sha=[Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($sha.ComputeHash($Bytes))).Replace('-','').ToLowerInvariant() }
    finally { $sha.Dispose() }
}
function ConvertFrom-MapShopFixHex([string]$Hex) {
    if(($Hex.Length % 2) -ne 0 -or $Hex -notmatch '^[0-9a-fA-F]+$'){throw 'Invalid patch hex.'}
    $bytes=New-Object byte[] ($Hex.Length/2)
    for($i=0;$i -lt $bytes.Length;$i++){ $bytes[$i]=[Convert]::ToByte($Hex.Substring($i*2,2),16) }
    return ,$bytes
}
function Assert-MapShopFixDirectory([string]$Path) {
    $item=Get-Item -LiteralPath $Path -Force
    if(-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw "Not a plain directory: $Path"}
}
function Get-MapShopFixTarget([string]$GameRoot,[string]$Relative) {
    if($Relative -notmatch '^map\\map([1-9]|[12][0-9]|3[01])\\\[[1-9][0-9]?\]map_[^\\/:]+\.exe$'){throw "Invalid map relative path: $Relative"}
    $path=[IO.Path]::GetFullPath((Join-Path $GameRoot $Relative))
    if(-not $path.StartsWith($GameRoot.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase)){throw 'Map path escaped GameRoot.'}
    Assert-MapShopFixDirectory (Join-Path $GameRoot 'map')
    Assert-MapShopFixDirectory ([IO.Path]::GetDirectoryName($path))
    $item=Get-Item -LiteralPath $path -Force
    if($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw "Not a plain map file: $path"}
    return $path
}
function Get-MapShopFixSpec([string]$ScriptRoot) {
    $spec=Get-Content -LiteralPath (Join-Path $ScriptRoot 'patch-manifest.json') -Raw | ConvertFrom-Json
    if($spec.schemaVersion -ne 1 -or $spec.patchId -notmatch '^Nage9-MapShopTimeout-') {throw 'Unsupported patch manifest.'}
    if($spec.originalSha256 -ne 'e9722a2f8a9db5c16e7112247474b0eba81300a008affd28d4c16c7ba5e979fa' -or $spec.fileLength -ne 1560576){throw 'Unrecognized native map build.'}
    if($spec.patchedSha256 -notmatch '^[0-9a-f]{64}$' -or $spec.patchedSha256 -eq $spec.originalSha256){throw 'Invalid patched hash.'}
    $paths=@($spec.mapPaths)
    if($paths.Count -ne 31 -or @($paths | Sort-Object -Unique).Count -ne 31){throw 'The patch must describe exactly 31 distinct maps.'}
    if(@($spec.chunks).Count -lt 1){throw 'Patch chunks are missing.'}
    $end=0
    foreach($chunk in @($spec.chunks | Sort-Object offset)){
        $old=ConvertFrom-MapShopFixHex $chunk.originalHex
        $new=ConvertFrom-MapShopFixHex $chunk.patchedHex
        if($old.Length -ne $new.Length -or $chunk.offset -lt $end -or ($chunk.offset+$old.Length) -gt $spec.fileLength){throw 'Invalid or overlapping patch chunks.'}
        $end=$chunk.offset+$old.Length
    }
    return $spec
}
function Get-MapShopFixInventory([string]$GameRoot,$Spec) {
    Assert-MapShopFixDirectory $GameRoot
    Assert-MapShopFixDirectory (Join-Path $GameRoot 'map')
    $found=New-Object Collections.Generic.List[string]
    foreach($dir in @(Get-ChildItem -LiteralPath (Join-Path $GameRoot 'map') -Directory -Force)){
        foreach($file in @(Get-ChildItem -LiteralPath $dir.FullName -File -Force | Where-Object {$_.Name -match '(?i)map.*\.exe$'})){
            $found.Add($file.FullName.Substring($GameRoot.TrimEnd('\').Length+1))
        }
    }
    if($found.Count -ne 31 -or @(Compare-Object @($Spec.mapPaths) @($found)).Count -ne 0){throw 'Map file list differs from the exact 31 supported maps. Nothing was changed.'}
    $result=New-Object Collections.Generic.List[object]
    foreach($relative in $Spec.mapPaths){
        $path=Get-MapShopFixTarget $GameRoot $relative
        $bytes=[IO.File]::ReadAllBytes($path); $hash=Get-MapShopFixHash $bytes
        if($bytes.Length -ne $Spec.fileLength -or ($hash -ne $Spec.originalSha256 -and $hash -ne $Spec.patchedSha256)){throw "Unsupported or modified map: $relative (SHA256 $hash). Nothing was changed."}
        $result.Add([pscustomobject]@{Relative=$relative;Path=$path;Bytes=$bytes;Hash=$hash;Patched=($hash -eq $Spec.patchedSha256)})
    }
    return ,$result.ToArray()
}
function Test-MapShopFixAdministrator {
    $identity=[Security.Principal.WindowsIdentity]::GetCurrent()
    $principal=New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}
function Assert-MapShopFixStopped([string]$GameRoot) {
    if(-not (Test-MapShopFixAdministrator)){throw 'Apply/Restore requires Run as administrator to verify process paths. No process was stopped.'}
    $names=@{}
    foreach($file in @(Get-ChildItem -LiteralPath $GameRoot -File -Recurse -Filter '*.exe' -ErrorAction Stop)){ $names[$file.Name.ToLowerInvariant()]=$true }
    $busy=New-Object Collections.Generic.List[string]
    $unknown=New-Object Collections.Generic.List[string]
    foreach($proc in @(Get-CimInstance -ClassName Win32_Process -ErrorAction Stop)){
        $name=[string]$proc.Name; $path=[string]$proc.ExecutablePath
        if([string]::IsNullOrWhiteSpace($path)){
            if($names.ContainsKey($name.ToLowerInvariant()) -or $name -match '^(?:\[\d+\])?(?:map_|npc_)|^(?:system_server|login_server|agent_server|agent_server_board|board_server)\.exe$'){
                $unknown.Add(('{0} PID={1}' -f $name,$proc.ProcessId))
            }
            continue
        }
        $full=[IO.Path]::GetFullPath($path)
        if($full.StartsWith($GameRoot.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase) -and [IO.Path]::GetExtension($full) -ieq '.exe'){
            $busy.Add(('{0} PID={1}' -f $name,$proc.ProcessId))
        }
    }
    if($unknown.Count){throw ('Cannot verify paths for possible N-age processes: '+($unknown -join ', ')+'. Nothing was changed; no process was stopped.')}
    if($busy.Count){throw ('N-age is still running from GameRoot: '+($busy -join ', ')+'. Manually stop this N-age server first. Nothing was changed; SQL and other games were not stopped.')}
}
function Get-MapShopFixPatchedBytes([byte[]]$Original,$Spec) {
    if((Get-MapShopFixHash $Original) -ne $Spec.originalSha256){throw 'Patch input hash mismatch.'}
    [byte[]]$output=$Original.Clone()
    foreach($chunk in $Spec.chunks){
        $old=ConvertFrom-MapShopFixHex $chunk.originalHex; $new=ConvertFrom-MapShopFixHex $chunk.patchedHex
        for($i=0;$i -lt $old.Length;$i++){if($output[$chunk.offset+$i] -ne $old[$i]){throw 'Patch byte guard mismatch.'}}
        [Array]::Copy($new,0,$output,[int]$chunk.offset,$new.Length)
    }
    if((Get-MapShopFixHash $output) -ne $Spec.patchedSha256){throw 'Generated patch hash mismatch.'}
    return ,$output
}
function Set-MapShopFixBytes([string]$Path,[byte[]]$Bytes) {
    $temporary=$Path+'.nage9-'+[guid]::NewGuid().ToString('N')+'.tmp'
    try {
        $stream=New-Object IO.FileStream($temporary,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try {$stream.Write($Bytes,0,$Bytes.Length);$stream.Flush($true)} finally {$stream.Dispose()}
        [IO.File]::Replace($temporary,$Path,[System.Management.Automation.Language.NullString]::Value)
    } finally {if(Test-Path -LiteralPath $temporary){Remove-Item -LiteralPath $temporary -Force}}
}
function Write-MapShopFixManifest([string]$Path,$Manifest) {
    $temporary=$Path+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
    try {
        $json=$Manifest | ConvertTo-Json -Depth 8
        [IO.File]::WriteAllText($temporary,$json,(New-Object Text.UTF8Encoding($false)))
        if(Test-Path -LiteralPath $Path){[IO.File]::Replace($temporary,$Path,[System.Management.Automation.Language.NullString]::Value)}else{[IO.File]::Move($temporary,$Path)}
    } finally {if(Test-Path -LiteralPath $temporary){Remove-Item -LiteralPath $temporary -Force}}
}
function New-MapShopFixBackup([string]$ScriptRoot,[string]$GameRoot,$Inventory,$Spec) {
    $base=Join-Path $ScriptRoot 'backups'
    if(-not (Test-Path -LiteralPath $base)){[void][IO.Directory]::CreateDirectory($base)}
    Assert-MapShopFixDirectory $base
    $folder=Join-Path $base ((Get-Date -Format 'yyyyMMdd-HHmmss')+'-'+[guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory($folder)
    $records=New-Object Collections.Generic.List[object]
    foreach($item in $Inventory){
        $destination=Join-Path $folder $item.Relative
        $parent=[IO.Path]::GetDirectoryName($destination)
        # Map folders contain brackets ([1]map_...); never pass them to wildcard -Path.
        if(-not (Test-Path -LiteralPath $parent)){[void][IO.Directory]::CreateDirectory($parent)}
        [IO.File]::WriteAllBytes($destination,$item.Bytes)
        if((Get-MapShopFixHash ([IO.File]::ReadAllBytes($destination))) -ne $item.Hash){throw 'Backup verification failed. No map has been changed.'}
        $records.Add([pscustomobject]@{relativePath=$item.Relative;beforeSha256=$item.Hash;afterSha256=$Spec.patchedSha256;changed=(-not $item.Patched)})
    }
    $manifest=[pscustomobject]@{schemaVersion=1;patchId=$Spec.patchId;gameRoot=$GameRoot;createdUtc=[DateTime]::UtcNow.ToString('o');status='BackupVerified';files=$records.ToArray()}
    Write-MapShopFixManifest (Join-Path $folder 'backup-manifest.json') $manifest
    return [pscustomobject]@{Folder=$folder;Manifest=$manifest}
}
function Get-MapShopFixBackup([string]$ScriptRoot,[string]$BackupPath,[string]$GameRoot,$Spec) {
    if([string]::IsNullOrWhiteSpace($BackupPath)){
        $base=Join-Path $ScriptRoot 'backups'
        if(-not (Test-Path -LiteralPath $base)){throw 'No backup exists. Specify -BackupPath to a verified backup folder.'}
        $choices=@(Get-ChildItem -LiteralPath $base -Directory)
        $committed=New-Object Collections.Generic.List[object]
        $verified=New-Object Collections.Generic.List[object]
        foreach($choice in $choices){
            $candidate=Join-Path $choice.FullName 'backup-manifest.json'
            if(-not (Test-Path -LiteralPath $candidate)){continue}
            try {
                $record=Get-Content -LiteralPath $candidate -Raw | ConvertFrom-Json
                if($null -eq $record -or $record.gameRoot -ine $GameRoot -or $record.patchId -ne $Spec.patchId){continue}
                $created=[DateTime]::Parse([string]$record.createdUtc,[Globalization.CultureInfo]::InvariantCulture,[Globalization.DateTimeStyles]::RoundtripKind)
                $entry=[pscustomobject]@{Folder=$choice.FullName;CreatedUtcTicks=$created.ToUniversalTime().Ticks}
                if($record.status -in @('Applied','Restored')){$committed.Add($entry)}
                elseif($record.status -eq 'BackupVerified'){$verified.Add($entry)}
            } catch {
                # A corrupt or partial manifest must not block restoring from a good backup.
                Write-Warning ('Skipping unreadable backup manifest: '+$candidate)
                continue
            }
        }
        if($committed.Count){$BackupPath=@($committed | Sort-Object CreatedUtcTicks -Descending)[0].Folder}
        elseif($verified.Count){$BackupPath=@($verified | Sort-Object CreatedUtcTicks -Descending)[0].Folder}
        if([string]::IsNullOrWhiteSpace($BackupPath)){throw 'No committed backup for this GameRoot and patch was found.'}
    }
    $folder=[IO.Path]::GetFullPath($BackupPath)
    Assert-MapShopFixDirectory $folder
    $manifest=Get-Content -LiteralPath (Join-Path $folder 'backup-manifest.json') -Raw | ConvertFrom-Json
    # BackupVerified = an Apply/Restore that failed before committing (possibly with an
    # incomplete rollback). Its files are SHA-verified below, so it is a valid restore source.
    if($manifest.schemaVersion -ne 1 -or $manifest.patchId -ne $Spec.patchId -or $manifest.gameRoot -ine $GameRoot -or $manifest.status -notin @('Applied','Restored','BackupVerified')){throw 'Backup identity, status or GameRoot mismatch.'}
    if(@($manifest.files).Count -ne 31 -or @(Compare-Object @($Spec.mapPaths) @($manifest.files.relativePath)).Count -ne 0){throw 'Backup must contain the same exact 31 maps.'}
    foreach($file in $manifest.files){
        if($file.beforeSha256 -notin @($Spec.originalSha256,$Spec.patchedSha256) -or $file.afterSha256 -ne $Spec.patchedSha256 -or [bool]$file.changed -ne ($file.beforeSha256 -eq $Spec.originalSha256)){throw 'Backup file metadata mismatch.'}
        $path=Get-MapShopFixTarget $folder $file.relativePath
        $bytes=[IO.File]::ReadAllBytes($path)
        if($bytes.Length -ne $Spec.fileLength -or (Get-MapShopFixHash $bytes) -ne $file.beforeSha256){throw ('Backup file integrity check failed: '+$file.relativePath)}
    }
    return [pscustomobject]@{Folder=$folder;Manifest=$manifest}
}
function Invoke-MapShopTimeoutFix([string]$GameRoot,[string]$Mode,[string]$BackupPath,[string]$ScriptRoot) {
    if([string]::IsNullOrWhiteSpace($GameRoot) -or [string]::IsNullOrWhiteSpace($ScriptRoot)){throw 'GameRoot and ScriptRoot must be provided.'}
    $GameRoot=[IO.Path]::GetFullPath($GameRoot).TrimEnd('\')
    $spec=Get-MapShopFixSpec $ScriptRoot
    $inventory=Get-MapShopFixInventory $GameRoot $spec
    $patched=@($inventory | Where-Object Patched).Count
    Write-Host "Mode: $Mode`nGameRoot: $GameRoot`nVerified maps: 31; patched: $patched; original: $(31-$patched)"
    if($Mode -eq 'Audit'){
        Write-Host 'AUDIT PASS. Read-only; no file, process, SQL, ODBC, firewall or service setting changed.'
        return [pscustomobject]@{Mode=$Mode;Status='Audited';Maps=31;Patched=$patched;Changed=0;BackupPath=$null}
    }
    Assert-MapShopFixStopped $GameRoot
    if($Mode -eq 'Apply' -and $patched -eq 31){
        Write-Host 'Already patched. No files changed.'
        return [pscustomobject]@{Mode=$Mode;Status='AlreadyPatched';Maps=31;Patched=31;Changed=0;BackupPath=$null}
    }
    $writes=New-Object Collections.Generic.List[object]
    if($Mode -eq 'Apply'){
        $source=@($inventory | Where-Object {-not $_.Patched})[0]
        $newBytes=Get-MapShopFixPatchedBytes $source.Bytes $spec
        $backup=New-MapShopFixBackup $ScriptRoot $GameRoot $inventory $spec
        foreach($item in $inventory){if(-not $item.Patched){$writes.Add([pscustomobject]@{Item=$item;Bytes=$newBytes;TargetHash=$spec.patchedSha256})}}
    } elseif($Mode -eq 'Restore'){
        $backup=Get-MapShopFixBackup $ScriptRoot $BackupPath $GameRoot $spec
        foreach($item in $inventory){
            $record=@($backup.Manifest.files | Where-Object {$_.relativePath -eq $item.Relative})[0]
            if($record.changed){
                if($item.Hash -eq $spec.originalSha256){continue}
                if($item.Hash -ne $spec.patchedSha256){throw 'Restore refused because a map has other edits.'}
                $bytes=[IO.File]::ReadAllBytes((Join-Path $backup.Folder $item.Relative))
                $writes.Add([pscustomobject]@{Item=$item;Bytes=$bytes;TargetHash=$record.beforeSha256})
            } elseif($item.Hash -ne $record.beforeSha256){throw 'An unchanged map differs from its backup; restore refused.'}
        }
    } else {throw 'Unsupported mode.'}
    $changed=New-Object Collections.Generic.List[object]
    try {
        # Recheck immediately before mutation, after all maps and backups were verified.
        Assert-MapShopFixStopped $GameRoot
        foreach($write in $writes){
            if((Get-MapShopFixHash ([IO.File]::ReadAllBytes($write.Item.Path))) -ne $write.Item.Hash){throw ('Map changed after preflight: '+$write.Item.Relative)}
            Set-MapShopFixBytes $write.Item.Path $write.Bytes
            # Track the state this script actually left on disk, so a file that
            # fails post-write verification can still be rolled back.
            $entry=[pscustomobject]@{Write=$write;WrittenHash=$write.TargetHash}
            $changed.Add($entry)
            $entry.WrittenHash=Get-MapShopFixHash ([IO.File]::ReadAllBytes($write.Item.Path))
            if($entry.WrittenHash -ne $write.TargetHash){throw ('Post-write verification failed: '+$write.Item.Relative)}
        }
        $backup.Manifest.status=if($Mode -eq 'Apply'){'Applied'}else{'Restored'}
        Write-MapShopFixManifest (Join-Path $backup.Folder 'backup-manifest.json') $backup.Manifest
    } catch {
        $failure=$_.Exception.Message
        $rollbackErrors=New-Object Collections.Generic.List[string]
        for($index=$changed.Count-1;$index -ge 0;$index--){
            $entry=$changed[$index];$write=$entry.Write
            try{
                if((Get-MapShopFixHash ([IO.File]::ReadAllBytes($write.Item.Path))) -ne $entry.WrittenHash){throw 'File changed externally; rollback will not overwrite it.'}
                Set-MapShopFixBytes $write.Item.Path $write.Item.Bytes
                if((Get-MapShopFixHash ([IO.File]::ReadAllBytes($write.Item.Path))) -ne $write.Item.Hash){throw 'Rollback hash mismatch.'}
            } catch {$rollbackErrors.Add($write.Item.Relative+': '+$_.Exception.Message)}
        }
        if($rollbackErrors.Count){throw ($failure+' ROLLBACK INCOMPLETE: '+($rollbackErrors -join '; ')+' Backup: '+$backup.Folder)}
        throw ($failure+' All changed map files were rolled back. Backup: '+$backup.Folder)
    }
    Write-Host "$Mode PASS. Changed maps: $($writes.Count). Backup: $($backup.Folder)"
    Write-Host 'No process was stopped. SQL, ODBC, firewall and services were not changed. Start N-age with your existing start command.'
    return [pscustomobject]@{Mode=$Mode;Status=if($Mode -eq 'Apply'){'Applied'}else{'Restored'};Maps=31;Patched=if($Mode -eq 'Apply'){31}else{$patched-$writes.Count};Changed=$writes.Count;BackupPath=$backup.Folder}
}

try {
    # Resolve script location in the body; do not use PSScriptRoot in param defaults (PS5.1).
    Invoke-MapShopTimeoutFix -GameRoot $GameRoot -Mode $Mode -BackupPath $BackupPath -ScriptRoot $PSScriptRoot | Format-List
    exit 0
} catch {
    Write-Error $_
    exit 1
}
