[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',
    [switch]$SkipTests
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

Write-Host "[nage64] VS: $vsPath"
Write-Host "[nage64] Build dir: $buildDir ($Configuration, x64)"

$cmd = @"
call "$vcvars" >nul && cmake -S "$projectRoot" -B "$buildDir" -G Ninja -DCMAKE_BUILD_TYPE=$Configuration && cmake --build "$buildDir"
"@
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}

if (-not $SkipTests) {
    $testExe = Join-Path $buildDir 'nage64_tests.exe'
    Write-Host "[nage64] Running $testExe"
    & $testExe
    if ($LASTEXITCODE -ne 0) {
        throw "Tests failed with exit code $LASTEXITCODE"
    }

    $srvExe = Join-Path $buildDir 'nage64_map_server.exe'
    Write-Host "[nage64] Running self-test: $srvExe --self-test"
    & $srvExe --self-test
    if ($LASTEXITCODE -ne 0) {
        throw "Server self-test failed with exit code $LASTEXITCODE"
    }
}

Write-Host "[nage64] SUCCESS ($buildDir)"
