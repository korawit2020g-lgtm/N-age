<#
Verifies Phase 4.5 BItem/TItm/FTItm (0x2878..0x2883) and Personal Shop (0x2A7D..0x2A92) over encrypted TCP against isolated NAGE_TEST.
#>
[CmdletBinding()]
param([string]$Server = '.\SQLEXPRESS', [string]$Address = '127.0.0.11')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\x64-Release'
$work = Join-Path ([IO.Path]::GetTempPath()) "nage64-pshop-$PID"
New-Item -ItemType Directory -Force "$work\logs" | Out-Null
$db = "Driver={SQL Server};Server=$Server;Database=NAGE_TEST;Trusted_Connection=Yes"
(Get-Content (Join-Path $root 'dist\nage64_test_zone_local.ini')) -replace '127\.0\.0\.1', $Address | Set-Content "$work\zone.ini" -Encoding ascii

$slotA = 3; $cidA = 199001 * 4 + $slotA - 1; $nameA = 'SA{0:D5}' -f (Get-Random -Maximum 99999)
$slotB = 2; $cidB = 199002 * 4 + $slotB - 1; $nameB = 'SB{0:D5}' -f (Get-Random -Maximum 99999)
$script:procs = @(); $script:failed = 0; $script:round = 0; $mineA = $false; $mineB = $false

function Assert([bool]$ok, [string]$what) {
    Write-Host ('{0} {1}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what)
    if (-not $ok) { $script:failed++ }
}
function Invoke-Sql([string]$sql) {
    $c = New-Object Data.SqlClient.SqlConnection "Server=$Server;Database=NAGE_TEST;Integrated Security=SSPI"; $c.Open()
    try { $m = $c.CreateCommand(); $m.CommandText = $sql; $m.ExecuteScalar() } finally { $c.Close() }
}
function Start-Zone {
    $script:round++
    $run = { param($exe, $argv) Start-Process (Join-Path $bin $exe) $argv -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardOutput "$work\$exe.$script:round.log" -RedirectStandardError "$work\$exe.$script:round.err" }
    $script:procs = @(
        (& $run 'nage64_login_server.exe' "--host $Address --port 16001 --legacy-port 300 --agent-host $Address --agent-port 100 --hub-agent-port 17001 --game-connstr `"$db`""),
        (& $run 'nage64_peer_hub.exe' "--host $Address --sys-port 15001 --agent-port 17001 --client-port 100 --spawns `"$root\dist\data\world_spawns.tsv`" --game-connstr `"$db`""))
    Start-Sleep -Milliseconds 1200
    $script:procs += (& $run 'nage64_map_server.exe' "--config `"$work\zone.ini`"")
    Start-Sleep -Milliseconds 1500
}
function Stop-Zone {
    foreach ($p in $script:procs) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }
    $script:procs = @()
}

try {
    if ([int](Invoke-Sql "SELECT COUNT(*) FROM CharInfo WHERE charPropID IN ($cidA, $cidB)") -ne 0) {
        throw "test char slot already exists ($cidA or $cidB)"
    }
    $mineA = $true; $mineB = $true

    # Create temporary test characters for Part A and Part B
    Start-Zone
    $cA = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slotA", '--create', $nameA, '--state') 2>&1 | ForEach-Object { "$_" }
    $cB = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64b', 'test64b', '--slot', "$slotB", '--create', $nameB, '--state') 2>&1 | ForEach-Object { "$_" }
    Assert ("$cA" -match 'PROBE-CREATE\] PASS' -and "$cB" -match 'PROBE-CREATE\] PASS') 'created two test characters'
    Stop-Zone

    # Part A: BItem / TItm / FTItm flows (0x2878..0x2883)
    Invoke-Sql "UPDATE CharInfo SET money = 1000000 WHERE charPropID = $cidA" | Out-Null
    Start-Zone
    $oB = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slotA", '--bitem-titem') 2>&1 | ForEach-Object { "$_" }
    $lineB = "$($oB | Select-String 'LEGACY-PROBE-BITEM\]')"
    Write-Host "  Part A: $lineB"
    Assert ($lineB -match 'PASS buyt=1 sellt=1 buyft=1 openb=1 rej=1') 'BItem/TItm/FTItm buy, sell, unpack, and duplicate-open reject passed'
    Start-Sleep -Milliseconds 800
    Stop-Zone

    $moneyAfterA = [long](Invoke-Sql "SELECT CAST(money AS bigint) FROM CharInfo WHERE charPropID = $cidA")
    Assert ($moneyAfterA -lt 1000000) "Part A money updated in NAGE_TEST ($moneyAfterA)"
    $tinvA = [byte[]](Invoke-Sql "SELECT titem_ FROM CharInfo WHERE charPropID = $cidA")
    $tinvNonEmpty = $false
    for ($s = 0; $s -lt 12; $s++) {
        if (([BitConverter]::ToUInt16($tinvA, $s * 60)) -ne 0) { $tinvNonEmpty = $true }
    }
    Assert (-not $tinvNonEmpty) 'Part A titem_ empty after sell + OpenBItem unpack'
    $bagA = [byte[]](Invoke-Sql "SELECT iitem_ FROM CharInfo WHERE charPropID = $cidA")
    $id10 = [BitConverter]::ToUInt16($bagA, 10 * 60); $cnt10 = [BitConverter]::ToUInt16($bagA, 10 * 60 + 56)
    $id11 = [BitConverter]::ToUInt16($bagA, 11 * 60); $cnt11 = [BitConverter]::ToUInt16($bagA, 11 * 60 + 56)
    Assert ($id10 -ne 0 -and $cnt10 -eq 5 -and $id11 -ne 0 -and $cnt11 -eq 5) "Part A unpacked items persisted to bag[10]/bag[11] (id10=$id10 x$cnt10, id11=$id11 x$cnt11)"

    # Part B: Personal Shop 2-client flow (0x2A7D..0x2A92)
    $sellBag = New-Object byte[] (18 * 60)
    $sellBag[0] = 0x09; $sellBag[1] = 0x52; $sellBag[2] = 0x11; $sellBag[8] = 100; $sellBag[56] = 1; $sellBag[58] = 100
    $sellBagHex = '0x' + ([BitConverter]::ToString($sellBag) -replace '-', '')

    $sellTinv = New-Object byte[] (12 * 60)
    $sellTinv[0] = 0x05; $sellTinv[1] = 0xA6; $sellTinv[2] = 0x22; $sellTinv[8] = 100; $sellTinv[56] = 1; $sellTinv[58] = 100
    $sellTinvHex = '0x' + ([BitConverter]::ToString($sellTinv) -replace '-', '')

    $emptyBagHex = '0x' + ('00' * (18 * 60))
    $emptyTinvHex = '0x' + ('00' * (12 * 60))

    Invoke-Sql "UPDATE CharInfo SET cmap = 1, x = 2000, z = 2000, money = 5000, iitem_ = $sellBagHex, titem_ = $sellTinvHex WHERE charPropID = $cidA" | Out-Null
    Invoke-Sql "UPDATE CharInfo SET cmap = 1, x = 2005, z = 2000, money = 50000, iitem_ = $emptyBagHex, titem_ = $emptyTinvHex WHERE charPropID = $cidB" | Out-Null

    Start-Zone
    $sellerLog = "$work\seller.log"
    $sellerProc = Start-Process (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64', 'test64', '--slot', "$slotA", '--personal-shop-seller', '--hold', '15') -WindowStyle Hidden -PassThru -RedirectStandardOutput $sellerLog -RedirectStandardError "$work\seller.err"
    $sellerReady = $false
    $waitUntil = (Get-Date).AddSeconds(12)
    while ((Get-Date) -lt $waitUntil) {
        if (Test-Path $sellerLog) {
            $txt = Get-Content $sellerLog -Raw -ErrorAction SilentlyContinue
            if ($txt -match 'LEGACY-PROBE-PSHOP-SELLER\] PASS setup=1 open=1 lock=1 has_titm=1') { $sellerReady = $true; break }
            if ($txt -match 'LEGACY-PROBE-PSHOP-SELLER\] FAIL') { break }
        }
        Start-Sleep -Milliseconds 200
    }
    Assert $sellerReady 'seller opened Personal Shop (bag + TItm) and verified bag lock'

    $oBuyer = & (Join-Path $bin 'nage64_login_server.exe') @('--probe-full', $Address, '300', '100', 'test64b', 'test64b', '--slot', "$slotB", '--personal-shop') 2>&1 | ForEach-Object { "$_" }
    $lineBuyer = "$($oBuyer | Select-String 'LEGACY-PROBE-PSHOP\]')"
    Write-Host "  Buyer: $lineBuyer"
    Assert ($lineBuyer -match 'PASS inspect=1 buy_bag=1 buy_titm=1 end=1') 'buyer inspected, bought bag + TItm items, and saw shop end'

    if (-not $sellerProc.HasExited) { $sellerProc.WaitForExit(18000) | Out-Null }
    $sTxt = if (Test-Path $sellerLog) { Get-Content $sellerLog -Raw } else { '' }
    Write-Host ("  Seller: " + (($sTxt -split "`r?`n" | Where-Object { $_ -match 'LEGACY-PROBE-PSHOP-SELLER' }) -join ' | '))
    Assert ($sTxt -match 'sold slot=' -and $sTxt -match 'auto_closed') 'seller received sold notify and auto_closed'
    Start-Sleep -Milliseconds 800
    Stop-Zone

    Assert ([long](Invoke-Sql "SELECT CAST(money AS bigint) FROM CharInfo WHERE charPropID = $cidA") -eq 17000) 'seller money=17000 persisted'
    Assert ([long](Invoke-Sql "SELECT CAST(money AS bigint) FROM CharInfo WHERE charPropID = $cidB") -eq 38000) 'buyer money=38000 persisted'

    $sBagPost = [byte[]](Invoke-Sql "SELECT SUBSTRING(iitem_, 1, 2) FROM CharInfo WHERE charPropID = $cidA")
    $sTinvPost = [byte[]](Invoke-Sql "SELECT SUBSTRING(titem_, 1, 2) FROM CharInfo WHERE charPropID = $cidA")
    Assert (([BitConverter]::ToUInt16($sBagPost, 0) -eq 0) -and ([BitConverter]::ToUInt16($sTinvPost, 0) -eq 0)) 'seller bag[0] and titem_[0] cleared in DB'

    $bBagPost = [byte[]](Invoke-Sql "SELECT SUBSTRING(iitem_, 61, 2) FROM CharInfo WHERE charPropID = $cidB")
    $bTinvPost = [byte[]](Invoke-Sql "SELECT SUBSTRING(titem_, 61, 2) FROM CharInfo WHERE charPropID = $cidB")
    Assert (([BitConverter]::ToUInt16($bBagPost, 0) -eq 21001) -and ([BitConverter]::ToUInt16($bTinvPost, 0) -eq 42501)) 'buyer received 21001 in iitem_[1] and 42501 in titem_[1]'
} finally {
    Stop-Zone
    if ($mineA) { Invoke-Sql "DELETE CharInfo WHERE charPropID = $cidA AND charName = '$nameA'" | Out-Null }
    if ($mineB) { Invoke-Sql "DELETE CharInfo WHERE charPropID = $cidB AND charName = '$nameB'" | Out-Null }
}
if ($script:failed) { Write-Host "[pshop] $script:failed FAILED, logs: $work"; exit 1 }
Remove-Item -Recurse -Force $work
Write-Host '[pshop] PASS'
