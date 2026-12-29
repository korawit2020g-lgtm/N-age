param(
    [switch]$DeployToLocalClient
)

$ErrorActionPreference = 'Stop'
$botDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$outDir = Join-Path $botDir 'build'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

# Locate Visual Studio vcvars32.bat
$vsPaths = @(
    'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat',
    'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat',
    'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat'
)
$vcvars = $vsPaths | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $vcvars) { throw 'vcvars32.bat not found!' }

$outDll = Join-Path $outDir 'ijl11.dll'
$cmd = @"
call "$vcvars" >nul
cd /d "$botDir"
cl.exe /nologo /std:c++17 /O2 /MT /EHsc /W3 /GS /guard:cf /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /utf-8 /LD ^
  dllmain.cpp game_api.cpp bot_config.cpp bot_engine.cpp bot_ui.cpp shop_ui.cpp anti_cheat.cpp discord_rpc.cpp stack_mover.cpp client_i18n.cpp restart_notice.cpp buff_timer.cpp ^
  /Fe:"$outDll" /Fo:"$outDir\\" /link /DEF:"$botDir\ijl11_proxy.def" /DYNAMICBASE /NXCOMPAT /SAFESEH user32.lib gdi32.lib comctl32.lib bcrypt.lib crypt32.lib winhttp.lib gdiplus.lib ole32.lib winmm.lib
"@

Write-Host "Building 32-bit ijl11.dll (N-Station • N-Age 9.0 v3.0.0)..." -ForegroundColor Cyan
$tmpBat = Join-Path $outDir '_build_bot.bat'
Set-Content -Path $tmpBat -Value $cmd -Encoding ASCII
& cmd.exe /c "`"$tmpBat`""
if ($LASTEXITCODE -ne 0) { throw "MSVC x86 build failed with exit code $LASTEXITCODE" }

if (-not (Test-Path $outDll)) { throw "Output DLL missing: $outDll" }
$fi = Get-Item $outDll
$hash = (Get-FileHash $outDll -Algorithm SHA256).Hash
Write-Host "BUILD PASS: $($fi.FullName) ($($fi.Length) bytes, SHA256=$hash)" -ForegroundColor Green

if ($DeployToLocalClient) {
    $clientDir = 'C:\Nage9-TH'
    $origDll = Join-Path $clientDir 'ijl11_orig.dll'
    $liveDll = Join-Path $clientDir 'ijl11.dll'
    if (-not (Test-Path $origDll)) {
        if (-not (Test-Path $liveDll)) { throw "Original ijl11.dll not found in $clientDir" }
        Copy-Item $liveDll $origDll -Force
        Write-Host "Backed up original ijl11.dll -> ijl11_orig.dll" -ForegroundColor Yellow
    }
    Copy-Item $outDll $liveDll -Force
    Write-Host "Deployed proxy ijl11.dll -> $liveDll" -ForegroundColor Green
}
