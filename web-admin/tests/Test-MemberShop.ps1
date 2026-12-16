[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Net.Http
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Net.Http -TypeDefinition @'
using System;
using System.Net;
using System.Net.Http;
public static class QaHttpFactory {
    public static HttpClient Create() {
        var h = new HttpClientHandler { UseCookies = true, CookieContainer = new CookieContainer() };
        return new HttpClient(h) { Timeout = TimeSpan.FromSeconds(20) };
    }
}
'@

$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$webRoot = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $webRoot 'publish\Nage9WebAdmin.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw "Publish Nage9WebAdmin.exe first: $exe" }

$passed = 0; $total = 0
function Assert-QA([string]$Name, [bool]$Cond, [string]$Detail = '') {
    $script:total++
    if ($Cond) { $script:passed++; Write-Output "PASS  $Name" }
    else { throw "FAIL  $Name : $Detail" }
}

$serverProc = $null
try {
    Write-Output '--- Preparing isolated QA databases & least-privilege SQL login ---'
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'Prepare-QA.ps1') | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Prepare-QA.ps1 failed' }
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'Prepare-Permissions.ps1') | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Prepare-Permissions.ps1 failed' }

    $state = Get-Content (Join-Path $root '.staging\web-qa-state.json') -Raw | ConvertFrom-Json
    $settingsPath = $state.Settings
    $base = 'http://127.0.0.1:18090'

    # Create owner admin in QA DB (before starting server; run as sysadmin via temp settings without TestSqlLogin)
    $env:NAGEWEB_TEST_MODE = '1'
    $cfgObj = Get-Content -LiteralPath $settingsPath -Raw | ConvertFrom-Json
    $savedLogin = $cfgObj.TestSqlLogin
    $cfgObj.TestSqlLogin = ''
    $cfgObj | ConvertTo-Json | Set-Content -LiteralPath $settingsPath -Encoding UTF8
    $psiAdm = New-Object System.Diagnostics.ProcessStartInfo
    $psiAdm.FileName = $exe
    $psiAdm.Arguments = "--config `"$settingsPath`" --create-admin --admin-name qaowner"
    $psiAdm.UseShellExecute = $false
    $psiAdm.RedirectStandardInput = $true
    $psiAdm.RedirectStandardOutput = $true
    $psiAdm.RedirectStandardError = $true
    $pAdm = [System.Diagnostics.Process]::Start($psiAdm)
    $pAdm.StandardInput.WriteLine('AdminQaPass123!')
    $pAdm.StandardInput.WriteLine('AdminQaPass123!')
    $pAdm.StandardInput.Close()
    $admOut = $pAdm.StandardOutput.ReadToEnd()
    $admErr = $pAdm.StandardError.ReadToEnd()
    $pAdm.WaitForExit()
    if ($admOut) { Write-Host $admOut.Trim() }
    if ($admErr) { Write-Host $admErr.Trim() }
    if ($pAdm.ExitCode -ne 0) { throw "--create-admin failed (exit=$($pAdm.ExitCode))" }
    $cfgObj.TestSqlLogin = $savedLogin
    $cfgObj | ConvertTo-Json | Set-Content -LiteralPath $settingsPath -Encoding UTF8

    # Verify --check-db passes under least-privilege TestSqlLogin!
    & $exe --config $settingsPath --check-db | Out-Host
    Assert-QA 'Least-privilege --check-db passes including ShopSchema tables' ($LASTEXITCODE -eq 0)

    # Start Nage9WebAdmin.exe
    $psi = New-Object System.Diagnostics.ProcessStartInfo($exe, "--config `"$settingsPath`"")
    $psi.WorkingDirectory = Split-Path $exe -Parent
    $psi.UseShellExecute = $false
    $psi.EnvironmentVariables['NAGEWEB_TEST_MODE'] = '1'
    $serverProc = [System.Diagnostics.Process]::Start($psi)

    # Wait for /health
    $playerHttp = [QaHttpFactory]::Create()
    $adminHttp = [QaHttpFactory]::Create()
    $ready = $false
    for ($i = 0; $i -lt 30; $i++) {
        try {
            $r = $playerHttp.GetAsync("$base/health").GetAwaiter().GetResult()
            if ($r.IsSuccessStatusCode) { $ready = $true; break }
        } catch {}
        Start-Sleep -Milliseconds 300
    }
    Assert-QA 'Nage9WebAdmin started and /health returned 200' $ready

    function Get-Csrf($client, [string]$ep = '/api/csrf') {
        return ($client.GetStringAsync("$base$ep").GetAwaiter().GetResult() | ConvertFrom-Json).token
    }
    function Send-Json($client, [string]$method, [string]$path, [object]$obj, [string]$csrf) {
        $req = New-Object System.Net.Http.HttpRequestMessage((New-Object System.Net.Http.HttpMethod($method)), "$base$path")
        $req.Headers.Add('Origin', $base)
        $req.Headers.Add('X-CSRF-TOKEN', $csrf)
        if ($null -ne $obj) {
            $req.Content = New-Object System.Net.Http.StringContent(($obj | ConvertTo-Json -Depth 6 -Compress), [Text.Encoding]::UTF8, 'application/json')
        }
        $resp = $client.SendAsync($req).GetAwaiter().GetResult()
        $body = $resp.Content.ReadAsStringAsync().GetAwaiter().GetResult()
        return [PSCustomObject]@{ Status = [int]$resp.StatusCode; Body = $body }
    }

    # 1. Check /member HTML serves cleanly
    $memHtml = $playerHttp.GetAsync("$base/member").GetAwaiter().GetResult()
    Assert-QA 'GET /member returns 200 HTML' ([int]$memHtml.StatusCode -eq 200)

    # 2. Register real player shopqa1
    $pCsrf = Get-Csrf $playerHttp
    $reg = Send-Json $playerHttp 'POST' '/api/register' @{ login = 'shopqa1'; password = 'Player123!'; confirmPassword = 'Player123!'; website = '' } $pCsrf
    Assert-QA 'Register test player shopqa1 succeeds' ($reg.Status -eq 200) $reg.Body

    # Link fixture character 900004 (WebQA) to shopqa1 in QA NageMember.dbo.charname_1
    $conn = New-Object System.Data.SqlClient.SqlConnection('Server=.\SQLEXPRESS;Database=master;Integrated Security=True;Connect Timeout=15')
    $conn.Open()
    $memDb = $state.Databases.NageMember
    $gameDb = $state.Databases.NAGE
    $cmd = $conn.CreateCommand()
    $cmd.CommandText = "DECLARE @pid int; SELECT @pid=propid FROM [$memDb].dbo.chr_log_info WHERE id_loginid='shopqa1'; INSERT [$memDb].dbo.charname_1(propid,charpropid,charname) VALUES(@pid,900004,'WebQA'); SELECT @pid;"
    $shopQaPropId = [int]$cmd.ExecuteScalar()
    $conn.Close()
    Assert-QA 'Linked fixture char 900004 to shopqa1' ($shopQaPropId -gt 0)

    # 3. Player Login & Dashboard
    $pCsrf = Get-Csrf $playerHttp '/api/member/csrf'
    $plog = Send-Json $playerHttp 'POST' '/api/member/login' @{ login = 'shopqa1'; password = 'Player123!' } $pCsrf
    Assert-QA 'Player login succeeds (PlayerCookie)' ($plog.Status -eq 200) $plog.Body
    $pCsrf = Get-Csrf $playerHttp '/api/member/csrf'

    # Verify player cookie CANNOT access /api/admin/status (strict scheme isolation!)
    $adminLeak = $playerHttp.GetAsync("$base/api/admin/status").GetAwaiter().GetResult()
    Assert-QA 'Player cookie cannot access /api/admin/status (401)' ([int]$adminLeak.StatusCode -eq 401)

    $dash = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    Assert-QA 'Member dashboard loads 5 seeded tiers and 12 seeded mall items' ($dash.tiers.Count -eq 5 -and $dash.mall.Count -eq 12 -and $dash.characters.Count -eq 1)

    # 3b. Real in-game item icon PNG endpoint (sheet items + <extra> bike & lucky bag!)
    foreach ($iconId in @(33008, 36076, 41003, 43501, 43520, 45516)) {
        $icResp = $playerHttp.GetAsync("$base/api/item-icon/$iconId").GetAwaiter().GetResult()
        $icBytes = $icResp.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult()
        $isPng = ($icBytes.Length -gt 100 -and $icBytes[0] -eq 0x89 -and $icBytes[1] -eq 0x50 -and $icBytes[2] -eq 0x4E -and $icBytes[3] -eq 0x47)
        Assert-QA "GET /api/item-icon/$iconId returns real cropped PNG ($($icBytes.Length) bytes)" ([int]$icResp.StatusCode -eq 200 -and $isPng)
    }

    # 4. Generate valid PNG slip in memory + upload via POST /api/member/topup
    $bmp = New-Object System.Drawing.Bitmap(40, 40)
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngBytes = $ms.ToArray()
    $bmp.Dispose(); $ms.Dispose()

    function Upload-Slip([byte[]]$bytes, [string]$fileName, [int]$baht, [string]$ref) {
        $mp = New-Object System.Net.Http.MultipartFormDataContent
        $mp.Add((New-Object System.Net.Http.StringContent("$baht")), 'amountBaht')
        $mp.Add((New-Object System.Net.Http.StringContent($ref)), 'transferRef')
        $mp.Add((New-Object System.Net.Http.StringContent('QA Slip')), 'note')
        $fc = New-Object System.Net.Http.ByteArrayContent(,$bytes)
        $mp.Add($fc, 'slip', $fileName)
        $req = New-Object System.Net.Http.HttpRequestMessage([System.Net.Http.HttpMethod]::Post, "$base/api/member/topup")
        $req.Headers.Add('Origin', $base)
        $req.Headers.Add('X-CSRF-TOKEN', $pCsrf)
        $req.Content = $mp
        $resp = $playerHttp.SendAsync($req).GetAwaiter().GetResult()
        return [PSCustomObject]@{ Status = [int]$resp.StatusCode; Body = $resp.Content.ReadAsStringAsync().GetAwaiter().GetResult() }
    }

    $fakeExe = Upload-Slip ([Text.Encoding]::ASCII.GetBytes('MZ fake exe content')) 'bad.png' 500 'REF-BAD'
    Assert-QA 'Topup rejects non-image magic bytes (400)' ($fakeExe.Status -eq 400 -and $fakeExe.Body -match 'PNG') $fakeExe.Body

    $top1 = Upload-Slip $pngBytes 'slip1.png' 500 'SLIPQA001'
    Assert-QA 'Topup with valid PNG slip succeeds (500 baht -> pending)' ($top1.Status -eq 200) $top1.Body
    $orderId = ($top1.Body | ConvertFrom-Json).orderId

    $topDup = Upload-Slip $pngBytes 'slip1-dup.png' 500 'SLIPQA002'
    Assert-QA 'Duplicate slip image SHA-256 is rejected (409)' ($topDup.Status -eq 409) $topDup.Body

    # 5. Admin Login -> View Slip -> Approve Order
    $aCsrf = Get-Csrf $adminHttp
    $alog = Send-Json $adminHttp 'POST' '/api/admin/login' @{ userName = 'qaowner'; password = 'AdminQaPass123!' } $aCsrf
    Assert-QA 'Admin login succeeds' ($alog.Status -eq 200) $alog.Body
    $aCsrf = Get-Csrf $adminHttp

    $adminShopHtml = $adminHttp.GetAsync("$base/admin/shop").GetAwaiter().GetResult()
    Assert-QA 'GET /admin/shop returns 200 HTML for owner' ([int]$adminShopHtml.StatusCode -eq 200)

    $ov = ($adminHttp.GetStringAsync("$base/api/admin/shop/overview").GetAwaiter().GetResult() | ConvertFrom-Json)
    $ord = $ov.topups | Where-Object { $_.OrderId -eq $orderId } | Select-Object -First 1
    Assert-QA 'Admin overview lists pending order with slip filename' ($null -ne $ord -and $ord.Status -eq 'pending' -and -not [string]::IsNullOrEmpty($ord.SlipFileName))

    $slipImgResp = $adminHttp.GetAsync("$base/api/admin/shop/slips/$($ord.SlipFileName)").GetAwaiter().GetResult()
    Assert-QA 'Admin can preview uploaded slip image (200 image/png)' ([int]$slipImgResp.StatusCode -eq 200 -and $slipImgResp.Content.Headers.ContentType.MediaType -eq 'image/png') ("status=$([int]$slipImgResp.StatusCode) ct=$($slipImgResp.Content.Headers.ContentType) file=$($ord.SlipFileName)")

    $rev1 = Send-Json $adminHttp 'POST' "/api/admin/shop/topups/$orderId/review" @{ approve = $true; reason = 'Verified promptpay transfer 500 baht' } $aCsrf
    Assert-QA 'Admin approves topup order -> credits 5000 points & 500 baht' ($rev1.Status -eq 200 -and (($rev1.Body | ConvertFrom-Json).balanceAfter -eq 5000)) $rev1.Body

    $rev2 = Send-Json $adminHttp 'POST' "/api/admin/shop/topups/$orderId/review" @{ approve = $true; reason = 'Attempt duplicate approve' } $aCsrf
    Assert-QA 'Duplicate approval is blocked (409)' ($rev2.Status -eq 409) $rev2.Body

    # 6. Player claims 500-baht Cumulative Tier (Field Camo Set + Harley + 500 bonus points)
    $dash2 = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    $tier500 = $dash2.tiers | Where-Object { $_.ThresholdBaht -eq 500 } | Select-Object -First 1
    Assert-QA '500-baht tier is now eligible' ($tier500.eligible -eq $true -and $dash2.wallet.SeasonTopupBaht -eq 500)

    $cl1 = Send-Json $playerHttp 'POST' "/api/member/tiers/$($tier500.TierId)/claim" @{} $pCsrf
    Assert-QA 'Claiming 500-baht cumulative tier succeeds' ($cl1.Status -eq 200) $cl1.Body
    $clDup = Send-Json $playerHttp 'POST' "/api/member/tiers/$($tier500.TierId)/claim" @{} $pCsrf
    Assert-QA 'Duplicate tier claim is blocked (409)' ($clDup.Status -eq 409) $clDup.Body

    # 7. Player buys 3-piece Marine Fashion Set from Web Mall (1500 points)
    $marine = $dash2.mall | Where-Object { $_.Title -match 'นาวิกโยธิน' } | Select-Object -First 1
    $buy = Send-Json $playerHttp 'POST' "/api/member/mall/$($marine.MallId)/buy" @{ quantity = 1 } $pCsrf
    Assert-QA 'Buying 3-piece Marine Fashion Set succeeds (5500 - 1500 = 4000 pts)' ($buy.Status -eq 200 -and (($buy.Body | ConvertFrom-Json).balanceAfter -eq 4000)) $buy.Body
    $marineInboxId = ($buy.Body | ConvertFrom-Json).inboxId

    # 8. Deliver Marine Fashion Set into REAL Warehouse (CharInfo.titem_ + proditem)!
    $deliv = Send-Json $playerHttp 'POST' "/api/member/inbox/$marineInboxId/deliver" @{ charPropId = 900004 } $pCsrf
    Assert-QA 'Warehouse delivery succeeds for offline character 900004' ($deliv.Status -eq 200) $deliv.Body

    $delivDup = Send-Json $playerHttp 'POST' "/api/member/inbox/$marineInboxId/deliver" @{ charPropId = 900004 } $pCsrf
    Assert-QA 'Duplicate inbox delivery is blocked (409)' ($delivDup.Status -eq 409) $delivDup.Body

    # Verify via Admin Inventory API that ALL 3 fashion items (33008, 33009, 36076) exist in warehouse with valid serials!
    $inv = ($adminHttp.GetStringAsync("$base/api/admin/characters/900004/inventory").GetAwaiter().GetResult() | ConvertFrom-Json)
    $wh = ($inv.areas | Where-Object { $_.key -eq 'warehouse' }).slots | Where-Object { -not $_.empty }
    $whIds = @($wh | ForEach-Object { [int]$_.itemId })
    $hasAll3 = ($whIds -contains 33008) -and ($whIds -contains 33009) -and ($whIds -contains 36076)
    Assert-QA 'REAL CharInfo.titem_ warehouse contains all 3 Marine Fashion items (33008,33009,36076)' $hasAll3 ("warehouse ids=" + ($whIds -join ','))

    # 9. Same-Browser Dual-Cookie CSRF Test (PlayerCookie already active -> Admin login -> Admin add points -> Player buy!)
    $dualAdminCsrf = Get-Csrf $playerHttp '/api/csrf'
    $dualAdminLogin = Send-Json $playerHttp 'POST' '/api/admin/login' @{ userName = 'qaowner'; password = 'AdminQaPass123!' } $dualAdminCsrf
    Assert-QA 'Same-browser /admin/login succeeds while PlayerCookie is active (no CSRF collision)' ($dualAdminLogin.Status -eq 200) $dualAdminLogin.Body
    $dualAdminCsrf = Get-Csrf $playerHttp '/api/csrf'
    $dualAdj = Send-Json $playerHttp 'POST' '/api/admin/shop/wallets/adjust' @{ loginId = 'shopqa1'; deltaPoints = 10000; addTopupBaht = 0; reason = 'Dual-session GM add points test' } $dualAdminCsrf
    Assert-QA 'Same-browser GM add points succeeds (+10000 -> 14000 pts)' ($dualAdj.Status -eq 200 -and (($dualAdj.Body | ConvertFrom-Json).balance -eq 14000)) $dualAdj.Body
    $dualMemberCsrf = Get-Csrf $playerHttp '/api/member/csrf'
    $dualBuy = Send-Json $playerHttp 'POST' "/api/member/mall/$($marine.MallId)/buy" @{ quantity = 1 } $dualMemberCsrf
    Assert-QA 'Same-browser /member buy succeeds while AdminCookie is also active (14000 - 1500 = 12500)' ($dualBuy.Status -eq 200 -and (($dualBuy.Body | ConvertFrom-Json).balanceAfter -eq 12500)) $dualBuy.Body

    # 10. Auto-Patch Hosting (/patch/manifest.json + /patch/files/* + path traversal guard)
    $emptyMan = ($playerHttp.GetStringAsync("$base/patch/manifest.json").GetAwaiter().GetResult() | ConvertFrom-Json)
    Assert-QA 'GET /patch/manifest.json returns valid empty manifest when no patch published yet' ($emptyMan.version -eq '0' -and $emptyMan.files.Count -eq 0)

    $cfgDir = Split-Path -Parent $settingsPath
    $patchFilesDir = Join-Path $cfgDir 'patches\files\sub'
    New-Item -ItemType Directory -Force -Path $patchFilesDir | Out-Null
    [IO.File]::WriteAllText((Join-Path $patchFilesDir 'hello.txt'), 'Nage9 AutoPatch OK', [Text.Encoding]::UTF8)
    $helloSha = (Get-FileHash -LiteralPath (Join-Path $patchFilesDir 'hello.txt') -Algorithm SHA256).Hash.ToLowerInvariant()
    $manJson = (@{ version = '2026.12.16.2245'; files = @(@{ path = 'sub/hello.txt'; sha256 = $helloSha; size = 18; url = '/patch/files/sub/hello.txt' }) } | ConvertTo-Json -Depth 4)
    [IO.File]::WriteAllText((Join-Path $cfgDir 'patches\manifest.json'), $manJson, (New-Object Text.UTF8Encoding($false)))

    $liveMan = ($playerHttp.GetStringAsync("$base/patch/manifest.json").GetAwaiter().GetResult() | ConvertFrom-Json)
    Assert-QA 'GET /patch/manifest.json serves published manifest version 2026.12.16.2245' ($liveMan.version -eq '2026.12.16.2245' -and $liveMan.files.Count -eq 1)

    $dlFile = $playerHttp.GetStringAsync("$base/patch/files/sub/hello.txt").GetAwaiter().GetResult()
    Assert-QA 'GET /patch/files/sub/hello.txt serves exact patch file content' ($dlFile -eq 'Nage9 AutoPatch OK')

    $travResp = $playerHttp.GetAsync("$base/patch/files/..%2F..%2Fsettings.json").GetAwaiter().GetResult()
    Assert-QA 'GET /patch/files/ traversal is blocked (400/404)' ([int]$travResp.StatusCode -in @(400, 404)) ("status=$([int]$travResp.StatusCode)")

    Write-Output ("=== Member Portal & Warehouse Delivery E2E QA SUMMARY: {0}/{1} PASS ===" -f $passed, $total)
} finally {
    if ($serverProc -and -not $serverProc.HasExited) {
        try { $serverProc.Kill() } catch {}
    }
    try {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'Cleanup-QA.ps1') | Out-Host
    } catch {}
}
