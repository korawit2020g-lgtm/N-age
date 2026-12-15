[CmdletBinding()]
param(
    [ValidateSet('Debug','Release')][string]$Configuration='Release',
    [string]$VisualStudioPath='',
    [switch]$SkipTests
)
$ErrorActionPreference='Stop'
$taskRoot=Split-Path $PSScriptRoot -Parent
$taskOutput=Join-Path $taskRoot ('build\win32-'+$Configuration)
if(-not $VisualStudioPath){
    $taskVswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if(Test-Path -LiteralPath $taskVswhere){
        $VisualStudioPath=(& $taskVswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
    }
}
if(-not $VisualStudioPath){throw 'Install Visual Studio C++ x86 build tools or pass -VisualStudioPath.'}
$taskVcvars=Join-Path $VisualStudioPath 'VC\Auxiliary\Build\vcvarsall.bat'
if(-not (Test-Path -LiteralPath $taskVcvars)){throw ('MSVC environment script not found: '+$taskVcvars)}
if($taskVcvars -match '["%&|<>^\r\n]'){throw 'Unsupported characters in Visual Studio path.'}
$env:VSCMD_SKIP_SENDTELEMETRY='1'
$taskEnvironment=@(& $env:ComSpec /d /c ('call "'+$taskVcvars+'" x64_x86 >nul && set'))
if($LASTEXITCODE -ne 0){throw 'Could not load MSVC x86 environment.'}
foreach($taskLine in $taskEnvironment){
    if($taskLine -match '^([^=]+)=(.*)$'){
        [Environment]::SetEnvironmentVariable($matches[1],$matches[2],'Process')
    }
}
$taskCompiler=(Get-Command cl.exe -ErrorAction Stop).Source
New-Item -ItemType Directory -Path $taskOutput -Force | Out-Null
$taskCommon=@('/nologo','/TC','/std:c17','/W4','/WX','/MT','/Z7','/utf-8','/D_CRT_SECURE_NO_WARNINGS')
if($Configuration -eq 'Debug'){$taskCommon+=@('/Od','/RTC1')}else{$taskCommon+='/O2'}
$taskClient=Join-Path $taskRoot 'src\client'
$taskServer=Join-Path $taskRoot 'src\server'
$taskClientDll=Join-Path $taskOutput 'Nage9.ClientLogic.dll'
$taskServerDll=Join-Path $taskOutput 'Nage9.ServerLogic.dll'
$taskClientLib=Join-Path $taskOutput 'Nage9.ClientLogic.lib'
$taskServerLib=Join-Path $taskOutput 'Nage9.ServerLogic.lib'
$taskClientObj=Join-Path $taskOutput 'client'
$taskServerObj=Join-Path $taskOutput 'server'
$taskTestObj=Join-Path $taskOutput 'tests'
New-Item -ItemType Directory -Path $taskClientObj,$taskServerObj,$taskTestObj -Force | Out-Null

function Invoke-NativeCompiler([string[]]$Arguments,[string]$LogFile){
    $taskSavedPreference=$ErrorActionPreference
    $ErrorActionPreference='Continue'
    try{
        $taskText=@(& $taskCompiler @Arguments 2>&1)
        $taskExit=$LASTEXITCODE
    }finally{$ErrorActionPreference=$taskSavedPreference}
    $taskText | Set-Content -LiteralPath $LogFile -Encoding UTF8
    if($taskExit -ne 0){
        $taskText | Select-Object -First 22 | ForEach-Object { Write-Output $_ }
        throw ('Native compilation failed; full log: '+$LogFile)
    }
    $taskText | ForEach-Object { Write-Output $_ }
}

$taskClientSources=@(Join-Path $taskClient 'nage9_client_logic.c';Join-Path $taskClient 'nage9_client_original_abi_x86.c')
Invoke-NativeCompiler -Arguments ($taskCommon+@('/LD','/DNAGE9LAB_CLIENT_EXPORTS',('/I'+$taskClient),('/Fo'+$taskClientObj+'\'))+$taskClientSources+@('/link','/MACHINE:X86','/INCREMENTAL:NO','/DEBUG:FULL',('/OUT:'+$taskClientDll),('/IMPLIB:'+$taskClientLib),('/PDB:'+(Join-Path $taskOutput 'Nage9.ClientLogic.pdb')))) -LogFile (Join-Path $taskOutput 'client-build.log')

# Server sources and tests are explicit so the build cannot accidentally link original game files.
$taskServerSources=@(Get-ChildItem -LiteralPath $taskServer -Filter '*.c' | Sort-Object Name | Select-Object -ExpandProperty FullName)
if(-not $taskServerSources.Count){throw 'No reconstructed Server C source found.'}
Invoke-NativeCompiler -Arguments ($taskCommon+@('/LD','/DNAGE9_SERVER_BUILD',('/I'+$taskServer),('/Fo'+$taskServerObj+'\'))+$taskServerSources+@('/link','/MACHINE:X86','/INCREMENTAL:NO','/DEBUG:FULL',('/OUT:'+$taskServerDll),('/IMPLIB:'+$taskServerLib),('/PDB:'+(Join-Path $taskOutput 'Nage9.ServerLogic.pdb')))) -LogFile (Join-Path $taskOutput 'server-build.log')

$taskTestExe=Join-Path $taskOutput 'Nage9.NativeTests.exe'
$taskTestSources=@(Get-ChildItem -LiteralPath (Join-Path $taskRoot 'tests') -Filter '*.c' | Sort-Object Name | Select-Object -ExpandProperty FullName)
Invoke-NativeCompiler -Arguments ($taskCommon+@('/Oy-','/DNAGE9LAB_CLIENT_IMPORTS',('/I'+$taskClient),('/I'+$taskServer),('/Fo'+$taskTestObj+'\'))+$taskTestSources+@('/link',$taskClientLib,$taskServerLib,'/MACHINE:X86','/INCREMENTAL:NO','/DEBUG:FULL',('/OUT:'+$taskTestExe),('/PDB:'+(Join-Path $taskOutput 'Nage9.NativeTests.pdb')))) -LogFile (Join-Path $taskOutput 'tests-build.log')

$taskPreviewExe=Join-Path $taskOutput 'Nage9.DropPreview.exe'
Invoke-NativeCompiler -Arguments ($taskCommon+@(('/I'+$taskServer),('/Fo'+(Join-Path $taskOutput 'drop_preview.obj')),(Join-Path $taskRoot 'tools\drop_preview.c'),'/link',$taskServerLib,'/MACHINE:X86','/INCREMENTAL:NO','/DEBUG:FULL',('/OUT:'+$taskPreviewExe),('/PDB:'+(Join-Path $taskOutput 'Nage9.DropPreview.pdb')))) -LogFile (Join-Path $taskOutput 'drop-preview-build.log')

$taskTestsPassed=$false
if(-not $SkipTests){
    $taskSavedPreference=$ErrorActionPreference
    $ErrorActionPreference='Continue'
    try{
        $taskResult=@(& $taskTestExe 2>&1 | ForEach-Object {[string]$_})
        $taskExit=$LASTEXITCODE
    }finally{$ErrorActionPreference=$taskSavedPreference}
    $taskResult | Set-Content -LiteralPath (Join-Path $taskOutput 'test-results.txt') -Encoding UTF8
    $taskResult | ForEach-Object {Write-Output $_}
    if($taskExit -ne 0){throw 'Native tests failed.'}
    $taskTestsPassed=$true
}
$taskFiles=@($taskClientDll,$taskServerDll,$taskTestExe,$taskPreviewExe) | ForEach-Object {
    $taskFile=Get-Item -LiteralPath $_
    [ordered]@{name=$taskFile.Name;size_bytes=$taskFile.Length;sha256=(Get-FileHash -LiteralPath $_ -Algorithm SHA256).Hash.ToLowerInvariant()}
}
$taskReport=[ordered]@{
    status='COMPILED_RECONSTRUCTED_LOGIC_MODULES'
    architecture='x86'
    built_utc=[DateTime]::UtcNow.ToString('o')
    configuration=$Configuration
    compiler=$taskCompiler
    tests_passed=$taskTestsPassed
    full_client_rebuilt=$false
    full_server_rebuilt=$false
    original_game_files_linked=$false
    original_game_files_modified=$false
    original_game_runtime_executed=$false
    game_deployment_performed=$false
    files=$taskFiles
}
$taskReport | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $taskOutput 'build-report.json') -Encoding UTF8
Write-Output ('Built reconstructed logic DLLs and native test EXE: '+$taskOutput)
Write-Output 'These DLLs are a reconstruction lab and are not replacements for the complete game Client/Server.'
