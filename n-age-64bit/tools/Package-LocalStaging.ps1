<#
.SYNOPSIS
    Updates n-age-64bit/dist/nage64-win-x64/ with freshly built Release x64 EXEs and
    creates the isolated local staging package + ZIP under .staging\nage64-win-x64-staging\.
.DESCRIPTION
    Preserves any unrelated contents in .staging\ (such as web-qa-*), never touches
    n-age-64bit/dist/logs/, live servers, or live SQL databases, and writes
    MANIFEST-SHA256.csv + Review-Staging.ps1 for read-only verification.
#>
[CmdletBinding()]
param(
    [string]$Configuration = 'Release',
    [string]$StagingRoot = ''
)

$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$repoRoot = Split-Path -Parent $projectRoot
$buildDir = Join-Path $projectRoot "build\x64-$Configuration"
$distDir = Join-Path $projectRoot 'dist'
$distBinDir = Join-Path $distDir 'nage64-win-x64'
$distDataDir = Join-Path $distDir 'data'

if (-not $StagingRoot) {
    $StagingRoot = Join-Path $repoRoot '.staging'
}
$stageDir = Join-Path $StagingRoot 'nage64-win-x64-staging'
$stageZip = Join-Path $StagingRoot 'nage64-win-x64-staging.zip'
$stageBinDir = Join-Path $stageDir 'nage64-win-x64'
$stageDataDir = Join-Path $stageDir 'data'

$exeList = @(
    'nage64_login_server.exe',
    'nage64_map_server.exe',
    'nage64_peer_hub.exe',
    'nage64_shadow_proxy.exe',
    'nage64_tests.exe',
    'nage64_soak_load.exe'
)

foreach ($exe in $exeList) {
    $src = Join-Path $buildDir $exe
    if (-not (Test-Path $src)) {
        throw "Missing built binary: $src. Run Build.ps1 -Configuration $Configuration first."
    }
}

# 1. Update n-age-64bit/dist/nage64-win-x64/ with fresh Release x64 EXEs
New-Item -ItemType Directory -Force $distBinDir | Out-Null
foreach ($exe in $exeList) {
    Copy-Item -Force (Join-Path $buildDir $exe) (Join-Path $distBinDir $exe)
}
Write-Host "[staging] Updated $($exeList.Count) EXEs in $distBinDir"

# 2. Rebuild ONLY nage64-win-x64-staging/ (never touch unrelated dirs in .staging/)
if (Test-Path $stageDir) {
    Remove-Item -Recurse -Force $stageDir
}
if (Test-Path $stageZip) {
    Remove-Item -Force $stageZip
}
New-Item -ItemType Directory -Force $stageBinDir | Out-Null
New-Item -ItemType Directory -Force $stageDataDir | Out-Null

# Copy nage64-win-x64/ binaries + docs + example config + Start-MapServer.cmd
foreach ($exe in $exeList) {
    Copy-Item -Force (Join-Path $distBinDir $exe) (Join-Path $stageBinDir $exe)
}
foreach ($aux in @('nage64_map.ini.example', 'Start-MapServer.cmd', 'OPCODE-TABLE.csv', 'OPCODE-CATALOG.csv', 'README-TH.md')) {
    $src = Join-Path $distBinDir $aux
    if (-not (Test-Path $src)) {
        throw "Missing dist file: $src"
    }
    Copy-Item -Force $src (Join-Path $stageBinDir $aux)
}

# Copy sanitized test tables (.tsv only, never .gitignore or logs)
$tsvFiles = Get-ChildItem $distDataDir -Filter '*.tsv' -File
if ($tsvFiles.Count -eq 0) {
    throw "No .tsv data files found in $distDataDir"
}
foreach ($tsv in $tsvFiles) {
    Copy-Item -Force $tsv.FullName (Join-Path $stageDataDir $tsv.Name)
}

# Copy nage64_test_zone_local.ini and Start-TestZone-DB.cmd
Copy-Item -Force (Join-Path $distDir 'nage64_test_zone_local.ini') (Join-Path $stageDir 'nage64_test_zone_local.ini')
Copy-Item -Force (Join-Path $distDir 'Start-TestZone-DB.cmd') (Join-Path $stageDir 'Start-TestZone-DB.cmd')

# Write self-contained Start-TestZone-LocalPorts.cmd (resolves %~dp0nage64-win-x64\ and %~dp0data\)
$startLocalCmd = @'
@echo off
setlocal
cd /d "%~dp0"
if not exist logs mkdir logs
rem "db": characters come from and are saved to NAGE_TEST on this computer. Without it everything is made up and forgotten.
set "GAMEDB="
if /i "%~1"=="db" set GAMEDB=--game-connstr "Driver={SQL Server};Server=.\SQLEXPRESS;Database=NAGE_TEST;Trusted_Connection=Yes"
echo Starting isolated n-age 64bit LOCALHOST STAGING TEST ZONE (127.0.0.1 ONLY)...
echo   login_server : 127.0.0.1:16001 (native) / 127.0.0.1:300 (legacy)
echo   peer_hub     : sys=15001, agent=17001, client=127.0.0.1:100
echo   map_server   : 127.0.0.1:17101
echo NOTE: Binds 127.0.0.1 ONLY (isolated test zone).
start "nage64_login_server" "%~dp0nage64-win-x64\nage64_login_server.exe" --host 127.0.0.1 --port 16001 --legacy-port 300 --agent-host 127.0.0.1 --agent-port 100 --hub-agent-port 17001 %GAMEDB%
start "nage64_peer_hub" "%~dp0nage64-win-x64\nage64_peer_hub.exe" --host 127.0.0.1 --sys-port 15001 --agent-port 17001 --client-port 100 --log-client-ops --spawns "%~dp0data\world_spawns.tsv" %GAMEDB%
timeout /t 1 /nobreak >nul
"%~dp0nage64-win-x64\nage64_map_server.exe" --config "%~dp0nage64_test_zone_local.ini"
endlocal
exit /b 0
'@
Set-Content -Path (Join-Path $stageDir 'Start-TestZone-LocalPorts.cmd') -Value $startLocalCmd -Encoding ascii

# Write README-STAGING-TH.md
$readmeTh = @'
# N-Age 64bit (`nage64-win-x64-staging`) — ชุดแพ็กเกจ Staging สำหรับตรวจสอบในเครื่อง

แพ็กเกจนี้จัดเตรียมไว้สำหรับการตรวจสอบ (Review) และทดสอบบนเครื่องทดสอบแบบแยกอิสระ (`127.0.0.1` / `NAGE_TEST` เท่านั้น) โดยยังไม่ได้นำไปแทนที่ระบบที่ใช้งานอยู่

## โครงสร้างไฟล์ภายในชุด Staging
- `nage64-win-x64\` — ไบนารี x64 C++20 (`/MT` ไม่ต้องพึ่ง VC++ Redistributable), `nage64_map.ini.example`, `Start-MapServer.cmd`, ตาราง opcode และคู่มือภาษาไทย
- `data\` — ตารางข้อมูลทดสอบที่ผ่านการคัดกรองแล้ว (`*.tsv`)
- `Start-TestZone-LocalPorts.cmd` — สคริปต์รันโซนทดสอบบน `127.0.0.1` (โหมดความจำชั่วคราว)
- `Start-TestZone-DB.cmd` — สคริปต์รันโซนทดสอบเชื่อมต่อฐานข้อมูลทดสอบ `.\SQLEXPRESS` (`Database=NAGE_TEST`)
- `nage64_test_zone_local.ini` — ไฟล์ตั้งค่าโซนทดสอบ (`bind_address = 127.0.0.1`)
- `MANIFEST-SHA256.csv` — รายการไฟล์และแฮช SHA-256 สำหรับตรวจสอบความถูกต้อง
- `Review-Staging.ps1` — สคริปต์ตรวจสอบแบบอ่านอย่างเดียว (ตรวจสอบ SHA-256, โครงสร้าง PE x64 `/MT`, การอ้างอิงพาธใน `.cmd`, และสแกนยืนยันว่าไม่มีค่าอ้างอิงระบบจริง)

## วิธีตรวจสอบแพ็กเกจ (Read-Only)
```powershell
powershell -ExecutionPolicy Bypass -File .\Review-Staging.ps1
```
'@
Set-Content -Path (Join-Path $stageDir 'README-STAGING-TH.md') -Value $readmeTh -Encoding utf8

# Write Review-Staging.ps1 (read-only verifier)
$reviewPs1 = @'
<#
.SYNOPSIS
    Read-only verification of the local staging package (SHA-256 manifest, PE x64 /MT
    no-VCRedist imports, .cmd relative path resolution, and forbidden target scan).
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$stageDir = $PSScriptRoot
$failed = 0

function Assert([bool]$ok, [string]$msg) {
    Write-Host ('{0} {1}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $msg)
    if (-not $ok) { $script:failed++ }
}

# Pure managed PE x64 import table inspector (no external dumpbin required)
Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

public static class PeInspector {
    public static string[] ReadImportedDlls(string path, out ushort machine) {
        byte[] data = File.ReadAllBytes(path);
        int peOff = BitConverter.ToInt32(data, 0x3C);
        if (BitConverter.ToUInt32(data, peOff) != 0x00004550u) throw new InvalidDataException("Not PE");
        machine = BitConverter.ToUInt16(data, peOff + 4);
        ushort numSections = BitConverter.ToUInt16(data, peOff + 6);
        ushort optSize = BitConverter.ToUInt16(data, peOff + 20);
        int optOff = peOff + 24;
        ushort magic = BitConverter.ToUInt16(data, optOff);
        if (magic != 0x20B) throw new InvalidDataException("Not PE32+");
        int importRva = BitConverter.ToInt32(data, optOff + 112 + 8);
        if (importRva == 0) return Array.Empty<string>();

        int secOff = optOff + optSize;
        Func<uint, int> rvaToFile = (uint rva) => {
            for (int i = 0; i < numSections; i++) {
                int s = secOff + i * 40;
                uint vsize = BitConverter.ToUInt32(data, s + 8);
                uint vaddr = BitConverter.ToUInt32(data, s + 12);
                uint rsize = BitConverter.ToUInt32(data, s + 16);
                uint rptr  = BitConverter.ToUInt32(data, s + 20);
                uint span = Math.Max(vsize, rsize);
                if (rva >= vaddr && rva < vaddr + span) return (int)(rptr + (rva - vaddr));
            }
            return -1;
        };

        int impOff = rvaToFile((uint)importRva);
        if (impOff < 0) return Array.Empty<string>();
        var dlls = new List<string>();
        while (impOff + 20 <= data.Length) {
            uint nameRva = BitConverter.ToUInt32(data, impOff + 12);
            if (nameRva == 0) break;
            int noff = rvaToFile(nameRva);
            if (noff >= 0) {
                int end = noff;
                while (end < data.Length && data[end] != 0) end++;
                dlls.Add(Encoding.ASCII.GetString(data, noff, end - noff));
            }
            impOff += 20;
        }
        return dlls.ToArray();
    }
}
"@

# 1. Verify MANIFEST-SHA256.csv hashes and completeness
$manifestPath = Join-Path $stageDir 'MANIFEST-SHA256.csv'
Assert (Test-Path $manifestPath) 'MANIFEST-SHA256.csv exists'
if (Test-Path $manifestPath) {
    $rows = Import-Csv $manifestPath
    $hashOk = $true
    $listed = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($r in $rows) {
        $rel = $r.RelativePath
        [void]$listed.Add($rel)
        $full = Join-Path $stageDir $rel
        if (-not (Test-Path $full)) {
            Write-Host "  MISSING: $rel"
            $hashOk = $false
            continue
        }
        $actualHash = (Get-FileHash -Algorithm SHA256 -Path $full).Hash
        $actualLen = (Get-Item $full).Length
        if ($actualHash -ne $r.SHA256 -or "$actualLen" -ne "$($r.Bytes)") {
            Write-Host "  MISMATCH: $rel"
            $hashOk = $false
        }
    }
    $actualFiles = Get-ChildItem $stageDir -Recurse -File | Where-Object { $_.FullName -ne $manifestPath }
    foreach ($af in $actualFiles) {
        $rel = $af.FullName.Substring($stageDir.Length + 1)
        if (-not $listed.Contains($rel)) {
            Write-Host "  UNLISTED: $rel"
            $hashOk = $false
        }
    }
    Assert $hashOk "all $($rows.Count) manifest SHA-256 hashes and file sizes match"
}

# 2. Verify /MT (zero VCRedist/MSVCP/UCRTBASE dynamic DLL imports) and PE x64 header on all EXEs
$binDir = Join-Path $stageDir 'nage64-win-x64'
$expectedExes = @('nage64_login_server.exe','nage64_map_server.exe','nage64_peer_hub.exe','nage64_shadow_proxy.exe','nage64_tests.exe','nage64_soak_load.exe')
foreach ($exeName in $expectedExes) {
    $exePath = Join-Path $binDir $exeName
    $exists = Test-Path $exePath
    if (-not $exists) {
        Assert $false "$exeName present in nage64-win-x64/"
        continue
    }
    [uint16]$machine = 0
    $dlls = [PeInspector]::ReadImportedDlls($exePath, [ref]$machine)
    $badDlls = @($dlls | Where-Object { $_ -match '^(vcruntime|msvcp|ucrtbase|concrt|vcomp)' })
    Assert ($machine -eq 0x8664 -and $badDlls.Count -eq 0) "$exeName is PE x64 /MT (imports=$($dlls -join ', '))"
}

# 3. Verify .cmd relative path resolution
$cmdChecks = @(
    @{ Cmd = (Join-Path $stageDir 'Start-TestZone-LocalPorts.cmd'); Base = $stageDir; Targets = @(
        'nage64-win-x64\nage64_login_server.exe',
        'nage64-win-x64\nage64_peer_hub.exe',
        'nage64-win-x64\nage64_map_server.exe',
        'data\world_spawns.tsv',
        'nage64_test_zone_local.ini'
    )},
    @{ Cmd = (Join-Path $stageDir 'Start-TestZone-DB.cmd'); Base = $stageDir; Targets = @(
        'Start-TestZone-LocalPorts.cmd'
    )},
    @{ Cmd = (Join-Path $binDir 'Start-MapServer.cmd'); Base = $binDir; Targets = @(
        'nage64_map_server.exe',
        'nage64_map.ini.example'
    )}
)
foreach ($chk in $cmdChecks) {
    $txt = Get-Content $chk.Cmd -Raw
    $okAll = $true
    foreach ($t in $chk.Targets) {
        $resolved = Join-Path $chk.Base $t
        $needle = [regex]::Escape($t)
        if ($t -eq 'nage64_map.ini.example') {
            if (($txt -notmatch 'nage64_map\.ini\.example') -or (-not (Test-Path $resolved))) { $okAll = $false }
        } else {
            if (($txt -notmatch ('%~dp0' + $needle)) -or (-not (Test-Path $resolved))) { $okAll = $false }
        }
    }
    Assert $okAll "$(Split-Path -Leaf $chk.Cmd) %~dp0 relative paths resolve to staged files"
}

# 4. Verify ZERO forbidden live references across all text files in staging
$forbidden = @(
    ('100\.80\.' + '134\.74'),
    ('C:\\N-age\\' + 'Server'),
    ('C:\\Nage9' + '-TH'),
    ('\.\\' + 'NAGE\b'),
    ('\bNage' + 'Member\b')
)
$textFiles = Get-ChildItem $stageDir -Recurse -File | Where-Object { $_.Extension -in '.cmd','.ini','.md','.tsv','.csv','.ps1','.json','.example' }
$hits = @()
foreach ($tf in $textFiles) {
    $m = Select-String -Path $tf.FullName -Pattern $forbidden -CaseSensitive:$false
    if ($m) { $hits += $m }
}
Assert ($hits.Count -eq 0) "zero forbidden live IP/path/DB references across $($textFiles.Count) text files"

# 5. Verify no logs directory bundled and ZIP exists alongside staging root
Assert (-not (Test-Path (Join-Path $stageDir 'logs'))) 'no logs directory bundled in staging'
$zipPath = Join-Path (Split-Path -Parent $stageDir) 'nage64-win-x64-staging.zip'
Assert (Test-Path $zipPath) "staging archive exists ($zipPath)"

if ($failed -gt 0) {
    Write-Host "[review-staging] $failed FAILED"
    exit 1
}
Write-Host '[review-staging] PASS'
'@
Set-Content -Path (Join-Path $stageDir 'Review-Staging.ps1') -Value $reviewPs1 -Encoding utf8

# Generate MANIFEST-SHA256.csv across all files inside $stageDir
$manifestPath = Join-Path $stageDir 'MANIFEST-SHA256.csv'
$allStageFiles = Get-ChildItem $stageDir -Recurse -File | Sort-Object FullName
$manifestRows = foreach ($f in $allStageFiles) {
    $rel = $f.FullName.Substring($stageDir.Length + 1)
    [PSCustomObject]@{
        RelativePath = $rel
        Bytes        = $f.Length
        SHA256       = (Get-FileHash -Algorithm SHA256 -Path $f.FullName).Hash
    }
}
$manifestRows | Export-Csv -NoTypeInformation -Path $manifestPath -Encoding utf8

# Create .staging\nage64-win-x64-staging.zip
Compress-Archive -Path $stageDir -DestinationPath $stageZip -Force

Write-Host "[staging] Packaged $($manifestRows.Count) files into $stageDir"
Write-Host "[staging] Created archive $stageZip ($([math]::Round((Get-Item $stageZip).Length / 1MB, 2)) MB)"
