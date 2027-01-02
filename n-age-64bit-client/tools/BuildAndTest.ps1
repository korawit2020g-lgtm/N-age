[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',
    [string]$AssetDir = 'C:\Nage9-Test64',
    [switch]$SkipAssets
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $projectRoot "build\x64-$Configuration"

$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found at $vswhere"
}
$vsPath = & $vswhere -latest -property installationPath
if (-not $vsPath) {
    throw "Visual Studio installation not found."
}
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

Write-Host "[nage64_client] VS: $vsPath"
Write-Host "[nage64_client] Build dir: $buildDir ($Configuration, x64)"

$cmd = @"
call "$vcvars" >nul && cmake -S "$projectRoot" -B "$buildDir" -G Ninja -DCMAKE_BUILD_TYPE=$Configuration && cmake --build "$buildDir"
"@
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}

$testExe = Join-Path $buildDir 'nage64_client_tests.exe'
Write-Host "[nage64_client] Running $testExe"
& $testExe
if ($LASTEXITCODE -ne 0) {
    throw "Unit tests failed with exit code $LASTEXITCODE"
}

if (-not $SkipAssets) {
    $clientExe = Join-Path $buildDir 'nage64_client.exe'
    Write-Host "[nage64_client] Verifying assets in $AssetDir"
    & $clientExe --verify-assets $AssetDir
    if ($LASTEXITCODE -ne 0) {
        throw "Asset verification failed with exit code $LASTEXITCODE"
    }
}

Write-Host "[nage64_client] SUCCESS ($buildDir)"
