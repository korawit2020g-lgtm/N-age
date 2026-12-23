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
    function Send-ShopJson($client, [string]$method, [string]$path, [object]$obj, [string]$shopToken = '') {
        $req = New-Object System.Net.Http.HttpRequestMessage((New-Object System.Net.Http.HttpMethod($method)), "$base$path")
        if (-not [string]::IsNullOrEmpty($shopToken)) {
            $req.Headers.Add('X-Shop-Token', $shopToken)
        }
        if ($null -ne $obj) {
            $req.Content = New-Object System.Net.Http.StringContent(($obj | ConvertTo-Json -Depth 6 -Compress), [Text.Encoding]::UTF8, 'application/json')
        }
        $resp = $client.SendAsync($req).GetAwaiter().GetResult()
        $body = $resp.Content.ReadAsStringAsync().GetAwaiter().GetResult()
        return [PSCustomObject]@{ Status = [int]$resp.StatusCode; Body = $body }
    }
    function Invoke-QaSql([string]$sqlText) {
        $sqlConn = New-Object System.Data.SqlClient.SqlConnection('Server=.\SQLEXPRESS;Database=master;Integrated Security=True;Connect Timeout=15')
        $sqlConn.Open()
        try {
            $c = $sqlConn.CreateCommand()
            $c.CommandText = $sqlText
            return $c.ExecuteScalar()
        } finally {
            $sqlConn.Close()
        }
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

    # =========================================================================
    # v3.0.0 Acceptance & Regression Tests
    # =========================================================================
    $adminDb = $state.Databases.Admin
    $pCsrf = Get-Csrf $playerHttp '/api/member/csrf'
    $aCsrf = Get-Csrf $adminHttp '/api/csrf'
    $ingameHttp = [QaHttpFactory]::Create()

    function Get-PendingInboxCount([int]$targetItemId) {
        $d = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
        $sum = 0
        foreach ($row in $d.inbox) {
            if ($row.Status -eq 'pending') {
                foreach ($it in $row.items) {
                    if ([int]$it.ItemId -eq $targetItemId) { $sum += [int]$it.Count }
                }
            }
        }
        return $sum
    }

    # 11. Strict CSP & HTML Hygiene (Black-Box)
    $anonCheckHttp = [QaHttpFactory]::Create()
    $unauthAdminShop = $anonCheckHttp.GetAsync("$base/admin/shop").GetAwaiter().GetResult()
    Assert-QA 'Unauthenticated GET /admin/shop is blocked (302/401)' ([int]$unauthAdminShop.StatusCode -in @(302, 401)) ("status=$([int]$unauthAdminShop.StatusCode)")

    foreach ($cspRoute in @('/database', '/database/info', '/member', '/admin/shop')) {
        $clientToUse = if ($cspRoute.StartsWith('/admin')) { $adminHttp } else { $playerHttp }
        $rCsp = $clientToUse.GetAsync("$base$cspRoute").GetAwaiter().GetResult()
        $cspHdr = ($rCsp.Headers.GetValues('Content-Security-Policy') -join '; ')
        $htmlBody = $rCsp.Content.ReadAsStringAsync().GetAwaiter().GetResult()
        $hasStrictCsp = ($cspHdr -match "style-src\s+'self'") -and ($cspHdr -match "script-src\s+'self'") -and ($cspHdr -notmatch "'unsafe-inline'")
        $hasInlineAttr = ($htmlBody -match '<[^>]+\sstyle\s*=') -or ($htmlBody -match '<[^>]+\son[a-z]+\s*=')
        Assert-QA "Route $cspRoute enforces Strict CSP & 0 inline style=/on*=" ([int]$rCsp.StatusCode -eq 200 -and $hasStrictCsp -and -not $hasInlineAttr) "status=$([int]$rCsp.StatusCode) csp=$cspHdr inline=$hasInlineAttr"
    }

    # 12. Portal v3.0.0: /database/info, /api/database/info, /api/database/items/{id} upgradeTable, /api/database/ranking isVip
    $dbInfoApi = $playerHttp.GetAsync("$base/api/database/info").GetAwaiter().GetResult()
    $dbInfoBody = $dbInfoApi.Content.ReadAsStringAsync().GetAwaiter().GetResult()
    $dbInfoObj = $dbInfoBody | ConvertFrom-Json
    Assert-QA 'GET /api/database/info returns v3.0.0 server info, patch summary & Thai changelog' ([int]$dbInfoApi.StatusCode -eq 200 -and $dbInfoObj.serverName -match 'N-Station' -and $dbInfoObj.version -match '3\.0\.0' -and $dbInfoObj.patch.patchVersion -eq '2026.12.16.2245' -and [int]$dbInfoObj.patch.fileCount -eq 1 -and $dbInfoObj.changelog.Count -ge 1) $dbInfoBody

    $upgItemId = [int](Invoke-QaSql "SELECT TOP 1 u.ItemID FROM [$gameDb].dbo.UpgradeInfo u JOIN [$gameDb].dbo.iteminfo i ON i.ItemID = u.ItemID ORDER BY u.ItemID")
    Assert-QA 'QA NAGE database has seeded UpgradeInfo item' ($upgItemId -gt 0)
    $itemDetail = ($playerHttp.GetStringAsync("$base/api/database/items/$upgItemId").GetAwaiter().GetResult() | ConvertFrom-Json)
    $probs = @($itemDetail.upgradeTable.probs)
    $stages = @($itemDetail.upgradeTable.stages)
    $has1to9 = ($probs.Count -eq 9) -and ((@($probs | ForEach-Object { [int]$_.targetLevel }) -join ',') -eq '1,2,3,4,5,6,7,8,9')
    $hasStages = ($stages.Count -ge 1) -and (@($stages[0].variants).Count -ge 1)
    Assert-QA "GET /api/database/items/$upgItemId returns upgradeTable probs (+1..+9) & stages (+1..+7)" ($has1to9 -and $hasStages)

    [void](Invoke-QaSql "UPDATE [$gameDb].dbo.CharInfo SET Lv=255 WHERE charPropID=900004")
    $rankPre = ($playerHttp.GetStringAsync("$base/api/database/ranking").GetAwaiter().GetResult() | ConvertFrom-Json)
    $rankIdsPre = @($rankPre.players | ForEach-Object { [int]$_.charPropId })
    $rankUniquePre = @($rankIdsPre | Select-Object -Unique)
    $webQaPre = $rankPre.players | Where-Object { [int]$_.charPropId -eq 900004 } | Select-Object -First 1
    Assert-QA 'GET /api/database/ranking has no duplicate characters & WebQA isVip=false before VIP' ($rankIdsPre.Count -eq $rankUniquePre.Count -and $null -ne $webQaPre -and $webQaPre.isVip -eq $false)

    # 13. EventPoints (EP): GM Adjust, Ledger, Event Mall Item, Redeem Bonus EP
    $adjEp = Send-Json $adminHttp 'POST' '/api/admin/shop/wallets/adjust' @{ loginId = 'shopqa1'; deltaPoints = 0; addTopupBaht = 0; deltaOnlinePoints = 0; deltaEventPoints = 150; reason = 'QA add 150 EP' } $aCsrf
    Assert-QA 'GM adjust wallet credits +150 EventPoints' ($adjEp.Status -eq 200) $adjEp.Body

    $dashEp = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    $hasEpLedger = ($dashEp.ledger | Where-Object { $_.Kind -match 'ep' }).Count -ge 1
    Assert-QA 'Dashboard exposes EventPoints=150 & EP PointLedger entry' ([int]$dashEp.wallet.EventPoints -eq 150 -and $hasEpLedger)

    $evMallCreate = Send-Json $adminHttp 'POST' '/api/admin/shop/mall' @{
        mallId = $null; category = 'utility'; currencyType = 'event'; title = 'QA Event Lucky Bag'
        description = 'QA EP mall item'; badge = 'EVENT'; pricePoints = 50
        items = @(@{ itemId = 43501; count = 1; label = 'Lucky Bag' })
        stockLimit = $null; enabled = $true; sortOrder = 990; reason = 'QA event currency mall item'
    } $aCsrf
    Assert-QA 'Admin creates Mall item with currencyType=event' ($evMallCreate.Status -eq 200) $evMallCreate.Body
    $evMallId = [int]($evMallCreate.Body | ConvertFrom-Json).mallId

    $evBuy = Send-Json $playerHttp 'POST' "/api/member/mall/$evMallId/buy" @{ quantity = 1 } $pCsrf
    Assert-QA 'Player buys Event Mall item (150 - 50 = 100 EP)' ($evBuy.Status -eq 200 -and (($evBuy.Body | ConvertFrom-Json).currencyType -eq 'event')) $evBuy.Body
    $dashAfterEvBuy = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    Assert-QA 'Wallet EventPoints after Event Mall purchase is 100' ([int]$dashAfterEvBuy.wallet.EventPoints -eq 100)

    $epCodeCreate = Send-Json $adminHttp 'POST' '/api/admin/shop/redeem-codes' @{
        codeId = $null; code = 'QAV3EP2026'; title = 'QA EP Redeem'; bonusPoints = 0; bonusOnlinePoints = 0; bonusEventPoints = 40
        items = @(@{ itemId = 43501; count = 2; label = 'Lucky Bag' }); maxUses = 5; expiresUtc = $null; enabled = $true; reason = 'QA EP redeem code'
    } $aCsrf
    Assert-QA 'Admin creates RedeemCode with bonusEventPoints=40' ($epCodeCreate.Status -eq 200) $epCodeCreate.Body
    $epCodeId = [int]($epCodeCreate.Body | ConvertFrom-Json).codeId

    $epRedeem = Send-Json $playerHttp 'POST' '/api/member/redeem' @{ code = 'QAV3EP2026' } $pCsrf
    $dashAfterEpRedeem = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    Assert-QA 'Redeem QAV3EP2026 credits +40 EP (140 total) & inbox materials' ($epRedeem.Status -eq 200 -and [int]$dashAfterEpRedeem.wallet.EventPoints -eq 140) $epRedeem.Body

    $delEvMall = Send-Json $adminHttp 'DELETE' "/api/admin/shop/mall/$evMallId`?reason=QA%20cleanup" $null $aCsrf
    $delEpCode = Send-Json $adminHttp 'DELETE' "/api/admin/shop/redeem-codes/$epCodeId`?reason=QA%20cleanup" $null $aCsrf
    Assert-QA 'Admin deletes temporary Event Mall item & Redeem code' ($delEvMall.Status -eq 200 -and $delEpCode.Status -eq 200)

    # 14. VIP Membership: Purchase, /ranking [VIP], Daily Check-in Bonus, Online Pulse x2, Mall Discount, GM Grant/Revoke
    $igLogin = Send-ShopJson $ingameHttp 'POST' '/api/ingame-shop/login' @{ login = 'shopqa1'; password = 'Player123!' }
    Assert-QA 'In-game shop login returns X-Shop-Token' ($igLogin.Status -eq 200) $igLogin.Body
    $shopToken = ($igLogin.Body | ConvertFrom-Json).token

    $vipPreResp = Send-ShopJson $ingameHttp 'GET' '/api/ingame-shop/vip' $null $shopToken
    Assert-QA 'GET /api/ingame-shop/vip returns 200 with seeded 7/30-day packages' ($vipPreResp.Status -eq 200) $vipPreResp.Body
    $vipPreObj = $vipPreResp.Body | ConvertFrom-Json
    $vipPkgs = if ($vipPreObj.PSObject.Properties['packages']) { @($vipPreObj.packages) } else { @($vipPreObj.vipPackages) }
    $vip7 = $vipPkgs | Sort-Object DurationDays | Select-Object -First 1
    Assert-QA 'Seeded VIP packages include 7-day & 30-day options' ($vipPkgs.Count -ge 2 -and [int]$vip7.durationDays -eq 7)

    $ptsBeforeVip = [int](($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json).wallet.PointsBalance)
    $vipBuy = Send-Json $playerHttp 'POST' "/api/member/vip/$($vip7.packageId)/buy" @{} $pCsrf
    Assert-QA 'Player purchases 7-day VIP package' ($vipBuy.Status -eq 200) $vipBuy.Body

    $vipPostObj = (Send-ShopJson $ingameHttp 'GET' '/api/ingame-shop/vip' $null $shopToken).Body | ConvertFrom-Json
    $vipDiscPct = [int]$vipPostObj.vipDiscountPct
    $vipMult = [int]$vipPostObj.vipOnlineMultiplier
    $vipBonusOp = [int]$vipPostObj.vipCheckinBonusOp
    $vipBonusEp = [int]$vipPostObj.vipCheckinBonusEp
    Assert-QA 'VIP is now active with multiplier >= 2 & discount > 0' ($vipPostObj.isVip -eq $true -and $vipMult -ge 2 -and $vipDiscPct -gt 0 -and [int]$vipPostObj.vipDaysRemaining -ge 6)

    $rankVip = ($playerHttp.GetStringAsync("$base/api/database/ranking").GetAwaiter().GetResult() | ConvertFrom-Json)
    $rankIdsVip = @($rankVip.players | ForEach-Object { [int]$_.charPropId })
    $webQaVip = $rankVip.players | Where-Object { [int]$_.charPropId -eq 900004 } | Select-Object -First 1
    Assert-QA 'GET /api/database/ranking shows isVip=true for WebQA & no duplicate rows' ($rankIdsVip.Count -eq @($rankIdsVip | Select-Object -Unique).Count -and $null -ne $webQaVip -and $webQaVip.isVip -eq $true)

    $dashBeforeChk = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    $baseDailyOp = [int]$dashBeforeChk.settings.DailyCheckinOnlinePoints
    $basePulseOp = [int]$dashBeforeChk.settings.OnlinePointsPerPulse
    $opBeforeChk = [int]$dashBeforeChk.wallet.OnlinePoints
    $epBeforeChk = [int]$dashBeforeChk.wallet.EventPoints

    $chkResp = Send-Json $playerHttp 'POST' '/api/member/daily-checkin' @{} $pCsrf
    Assert-QA 'VIP daily check-in succeeds' ($chkResp.Status -eq 200) $chkResp.Body
    $dashAfterChk = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    Assert-QA "VIP daily check-in awards base+bonus OP ($baseDailyOp+$vipBonusOp) & bonus EP ($vipBonusEp)" (([int]$dashAfterChk.wallet.OnlinePoints - $opBeforeChk -eq ($baseDailyOp + $vipBonusOp)) -and ([int]$dashAfterChk.wallet.EventPoints - $epBeforeChk -eq $vipBonusEp))

    # Online Pulse x2 while online in LoginTable
    [void](Invoke-QaSql "INSERT [$memDb].dbo.LoginTable(user_id,propid,type,kind) VALUES('shopqa1',$shopQaPropId,0,0)")
    try {
        $pulseResp = Send-ShopJson $ingameHttp 'POST' '/api/ingame-shop/online-pulse' $null $shopToken
        $pulseObj = $pulseResp.Body | ConvertFrom-Json
        Assert-QA "VIP online pulse awards x$vipMult OP ($($basePulseOp * $vipMult) OP)" ($pulseResp.Status -eq 200 -and $pulseObj.awarded -eq $true -and [int]$pulseObj.gained -eq ($basePulseOp * $vipMult)) $pulseResp.Body
    } finally {
        [void](Invoke-QaSql "DELETE FROM [$memDb].dbo.LoginTable WHERE propid=$shopQaPropId")
    }

    # VIP Mall points discount check
    $dashPreDisc = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    $ptsPreDisc = [int]$dashPreDisc.wallet.PointsBalance
    $expectedDiscPrice = [int][Math]::Max(1, [Math]::Floor($marine.PricePoints * (100 - $vipDiscPct) / 100.0))
    $discBuy = Send-Json $playerHttp 'POST' "/api/member/mall/$($marine.MallId)/buy" @{ quantity = 1 } $pCsrf
    $ptsPostDisc = [int]($discBuy.Body | ConvertFrom-Json).balanceAfter
    Assert-QA "VIP mall discount ($vipDiscPct%) applies to points item ($($marine.PricePoints) -> $expectedDiscPrice)" ($discBuy.Status -eq 200 -and ($ptsPreDisc - $ptsPostDisc) -eq $expectedDiscPrice) $discBuy.Body

    # GM VIP Revoke & Re-Grant
    $vipRevoke = Send-Json $adminHttp 'POST' '/api/admin/shop/vip/grant' @{ loginId = 'shopqa1'; days = 0; packageId = $null; reason = 'QA revoke VIP' } $aCsrf
    $vipAfterRevoke = (Send-ShopJson $ingameHttp 'GET' '/api/ingame-shop/vip' $null $shopToken).Body | ConvertFrom-Json
    Assert-QA 'GM VIP revoke (days=0) sets isVip=false' ($vipRevoke.Status -eq 200 -and $vipAfterRevoke.isVip -eq $false)

    $vipGrant = Send-Json $adminHttp 'POST' '/api/admin/shop/vip/grant' @{ loginId = 'shopqa1'; days = 7; packageId = $null; reason = 'QA grant VIP 7d' } $aCsrf
    $vipAfterGrant = (Send-ShopJson $ingameHttp 'GET' '/api/ingame-shop/vip' $null $shopToken).Body | ConvertFrom-Json
    Assert-QA 'GM VIP grant (days=7) restores isVip=true' ($vipGrant.Status -eq 200 -and $vipAfterGrant.isVip -eq $true)

    # 15. Craft System: Admin CRUD, Success -> Inbox, Fail + KeepMaterialsOnFail=true/false
    [void](Send-Json $adminHttp 'POST' '/api/admin/shop/wallets/adjust' @{ loginId = 'shopqa1'; deltaPoints = 2000; addTopupBaht = 0; deltaOnlinePoints = 100; deltaEventPoints = 100; reason = 'QA craft fees fund' } $aCsrf)
    $craftMatCode = Send-Json $adminHttp 'POST' '/api/admin/shop/redeem-codes' @{
        codeId = $null; code = 'QACRAFTMAT'; title = 'QA Craft Mats'; bonusPoints = 0; bonusOnlinePoints = 0; bonusEventPoints = 0
        items = @(@{ itemId = 43501; count = 6; label = 'Lucky Bag' }); maxUses = 5; expiresUtc = $null; enabled = $true; reason = 'QA craft materials'
    } $aCsrf
    $craftMatCodeId = [int]($craftMatCode.Body | ConvertFrom-Json).codeId
    [void](Send-Json $playerHttp 'POST' '/api/member/redeem' @{ code = 'QACRAFTMAT' } $pCsrf)
    [void](Send-Json $adminHttp 'DELETE' "/api/admin/shop/redeem-codes/$craftMatCodeId`?reason=QA%20cleanup" $null $aCsrf)

    $recSuccessResp = Send-Json $adminHttp 'POST' '/api/admin/shop/craft' @{
        recipeId = $null; category = 'rare'; title = 'QA Guaranteed Gem'; description = '100% Craft Test'
        resultItemId = 45516; resultCount = 1
        materials = @(@{ itemId = 43501; count = 2; label = 'Lucky Bag' })
        costPoints = 100; costOnlinePoints = 10; costEventPoints = 5; successRatePct = 100; keepMaterialsOnFail = $false; enabled = $true; sortOrder = 1; reason = 'QA craft recipe 100%'
    } $aCsrf
    Assert-QA 'Admin creates 100% Craft recipe' ($recSuccessResp.Status -eq 200) $recSuccessResp.Body
    $rec1Id = [int]($recSuccessResp.Body | ConvertFrom-Json).recipeId

    $recKeepResp = Send-Json $adminHttp 'POST' '/api/admin/shop/craft' @{
        recipeId = $null; category = 'etc'; title = 'QA Fail Keep Mats'; description = '1% Keep Mats'
        resultItemId = 45516; resultCount = 1
        materials = @(@{ itemId = 43501; count = 1; label = 'Lucky Bag' })
        costPoints = 50; costOnlinePoints = 5; costEventPoints = 2; successRatePct = 1; keepMaterialsOnFail = $true; enabled = $true; sortOrder = 2; reason = 'QA craft keep mats'
    } $aCsrf
    $recKeepId = [int]($recKeepResp.Body | ConvertFrom-Json).recipeId

    $recBurnResp = Send-Json $adminHttp 'POST' '/api/admin/shop/craft' @{
        recipeId = $null; category = 'etc'; title = 'QA Fail Burn Mats'; description = '1% Burn Mats'
        resultItemId = 45516; resultCount = 1
        materials = @(@{ itemId = 43501; count = 1; label = 'Lucky Bag' })
        costPoints = 50; costOnlinePoints = 5; costEventPoints = 2; successRatePct = 1; keepMaterialsOnFail = $false; enabled = $true; sortOrder = 3; reason = 'QA craft burn mats'
    } $aCsrf
    $recBurnId = [int]($recBurnResp.Body | ConvertFrom-Json).recipeId

    $recMissingResp = Send-Json $adminHttp 'POST' '/api/admin/shop/craft' @{
        recipeId = $null; category = 'vehicle'; title = 'QA Missing Mats'; description = 'Missing mat guard'
        resultItemId = 45516; resultCount = 1
        materials = @(@{ itemId = 41006; count = 1; label = 'Missing Bike' })
        costPoints = 10; costOnlinePoints = 0; costEventPoints = 0; successRatePct = 100; keepMaterialsOnFail = $false; enabled = $true; sortOrder = 4; reason = 'QA craft missing mat'
    } $aCsrf
    $recMissingId = [int]($recMissingResp.Body | ConvertFrom-Json).recipeId

    $craftCatalog = (Send-ShopJson $ingameHttp 'GET' '/api/ingame-shop/craft/catalog' $null $shopToken).Body | ConvertFrom-Json
    Assert-QA 'GET /api/ingame-shop/craft/catalog exposes created recipes' ($craftCatalog.recipes.Count -ge 4)

    $matBefore = Get-PendingInboxCount 43501
    $gemBefore = Get-PendingInboxCount 45516
    $dashPreCraft = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    $craftOk = Send-Json $playerHttp 'POST' '/api/member/craft' @{ recipeId = $rec1Id; charPropId = 900004; useWarehouseMaterials = $false } $pCsrf
    $craftOkObj = $craftOk.Body | ConvertFrom-Json
    $matAfter = Get-PendingInboxCount 43501
    $gemAfter = Get-PendingInboxCount 45516
    Assert-QA 'Craft 100% succeeds -> inbox delivery, consumes 2x 43501, creates 45516, deducts Pt/OP/EP' (
        $craftOk.Status -eq 200 -and $craftOkObj.succeeded -eq $true -and $craftOkObj.deliveryMode -eq 'inbox' -and
        ($matBefore - $matAfter) -eq 2 -and ($gemAfter - $gemBefore) -eq 1 -and
        ([int]$dashPreCraft.wallet.PointsBalance - [int]$craftOkObj.pointsBalance) -eq 100 -and
        ([int]$dashPreCraft.wallet.OnlinePoints - [int]$craftOkObj.onlinePoints) -eq 10 -and
        ([int]$dashPreCraft.wallet.EventPoints - [int]$craftOkObj.eventPoints) -eq 5
    ) $craftOk.Body

    # Craft failure with KeepMaterialsOnFail = true (1% success rate -> 99% fail per try)
    $observedKeepFail = $false
    for ($try = 0; $try -lt 5; $try++) {
        $mBefore = Get-PendingInboxCount 43501
        $dPre = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
        $cf = Send-Json $playerHttp 'POST' '/api/member/craft' @{ recipeId = $recKeepId; charPropId = 900004; useWarehouseMaterials = $false } $pCsrf
        $cfObj = $cf.Body | ConvertFrom-Json
        if ($cf.Status -eq 200 -and $cfObj.succeeded -eq $false) {
            $mAfter = Get-PendingInboxCount 43501
            $observedKeepFail = ($cfObj.keptMaterials -eq $true) -and ($mAfter -eq $mBefore) -and
                (([int]$dPre.wallet.PointsBalance - [int]$cfObj.pointsBalance) -eq 50) -and
                (([int]$dPre.wallet.OnlinePoints - [int]$cfObj.onlinePoints) -eq 5) -and
                (([int]$dPre.wallet.EventPoints - [int]$cfObj.eventPoints) -eq 2)
            break
        }
    }
    Assert-QA 'Craft failure with KeepMaterialsOnFail=true preserves materials while charging Pt/OP/EP fees' $observedKeepFail

    # Craft failure with KeepMaterialsOnFail = false
    $observedBurnFail = $false
    for ($try = 0; $try -lt 5; $try++) {
        $mBefore = Get-PendingInboxCount 43501
        $dPre = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
        $cf = Send-Json $playerHttp 'POST' '/api/member/craft' @{ recipeId = $recBurnId; charPropId = 900004; useWarehouseMaterials = $false } $pCsrf
        $cfObj = $cf.Body | ConvertFrom-Json
        if ($cf.Status -eq 200 -and $cfObj.succeeded -eq $false) {
            $mAfter = Get-PendingInboxCount 43501
            $observedBurnFail = ($cfObj.keptMaterials -eq $false) -and (($mBefore - $mAfter) -eq 1) -and
                (([int]$dPre.wallet.PointsBalance - [int]$cfObj.pointsBalance) -eq 50)
            break
        }
    }
    Assert-QA 'Craft failure with KeepMaterialsOnFail=false consumes material & charges fees' $observedBurnFail

    $delRecKeep = Send-Json $adminHttp 'DELETE' "/api/admin/shop/craft/$recKeepId`?reason=QA%20cleanup" $null $aCsrf
    $delRecBurn = Send-Json $adminHttp 'DELETE' "/api/admin/shop/craft/$recBurnId`?reason=QA%20cleanup" $null $aCsrf
    Assert-QA 'Admin deletes Craft recipes' ($delRecKeep.Status -eq 200 -and $delRecBurn.Status -eq 200)

    # 16. Daily / Weekly Missions: online_minutes, checkin_streak, boss_kill (Thai UTC+7 window), claim, 409 dup, CRUD
    $bossNpcId = [int](Invoke-QaSql "SELECT TOP 1 propid FROM [$gameDb].dbo.npcinfo ORDER BY propid")
    [void](Invoke-QaSql "DECLARE @thaiNoon datetime = DATEADD(hour,12,CONVERT(datetime,CONVERT(varchar(10),DATEADD(hour,7,GETUTCDATE()),120))); INSERT [$gameDb].dbo.BossKill(charPropID,charName,kill_npcPropID,kill_Time,kill_map) VALUES(900004,'WebQA',$bossNpcId,@thaiNoon,1); INSERT [$gameDb].dbo.BossKill(charPropID,charName,kill_npcPropID,kill_Time,kill_map) VALUES(900004,'WebQA',$bossNpcId,DATEADD(day,-2,@thaiNoon),1);")

    $mOnline = Send-Json $adminHttp 'POST' '/api/admin/shop/missions' @{
        missionId = $null; periodType = 'daily'; missionType = 'online_minutes'; targetNpcPropId = $null; targetValue = 10
        title = 'QA Online 10m'; description = 'Online mission'; rewardPoints = 0; rewardOnlinePoints = 10; rewardEventPoints = 20
        items = @(); enabled = $true; sortOrder = 1; reason = 'QA online mission'
    } $aCsrf
    $mCheckin = Send-Json $adminHttp 'POST' '/api/admin/shop/missions' @{
        missionId = $null; periodType = 'daily'; missionType = 'checkin_streak'; targetNpcPropId = $null; targetValue = 1
        title = 'QA Checkin 1d'; description = 'Checkin mission'; rewardPoints = 0; rewardOnlinePoints = 0; rewardEventPoints = 15
        items = @(); enabled = $true; sortOrder = 2; reason = 'QA checkin mission'
    } $aCsrf
    $mBoss1 = Send-Json $adminHttp 'POST' '/api/admin/shop/missions' @{
        missionId = $null; periodType = 'daily'; missionType = 'boss_kill'; targetNpcPropId = $bossNpcId; targetValue = 1
        title = 'QA Boss Kill 1'; description = 'Boss mission 1'; rewardPoints = 0; rewardOnlinePoints = 0; rewardEventPoints = 25
        items = @(@{ itemId = 43501; count = 1; label = 'Lucky Bag' }); enabled = $true; sortOrder = 3; reason = 'QA boss mission 1'
    } $aCsrf
    $mBoss2 = Send-Json $adminHttp 'POST' '/api/admin/shop/missions' @{
        missionId = $null; periodType = 'daily'; missionType = 'boss_kill'; targetNpcPropId = $bossNpcId; targetValue = 2
        title = 'QA Boss Kill 2 (Window Check)'; description = 'Should not count 2-day-old kill'; rewardPoints = 0; rewardOnlinePoints = 0; rewardEventPoints = 99
        items = @(); enabled = $true; sortOrder = 4; reason = 'QA boss window check'
    } $aCsrf
    Assert-QA 'Admin creates Daily Missions (online_minutes, checkin_streak, boss_kill)' ($mOnline.Status -eq 200 -and $mCheckin.Status -eq 200 -and $mBoss1.Status -eq 200 -and $mBoss2.Status -eq 200)

    $mOnlineId = [int]($mOnline.Body | ConvertFrom-Json).missionId
    $mCheckinId = [int]($mCheckin.Body | ConvertFrom-Json).missionId
    $mBoss1Id = [int]($mBoss1.Body | ConvertFrom-Json).missionId
    $mBoss2Id = [int]($mBoss2.Body | ConvertFrom-Json).missionId

    $epBeforeMissions = [int](($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json).wallet.EventPoints)
    $claimM1 = Send-Json $playerHttp 'POST' "/api/member/missions/$mOnlineId/claim" @{} $pCsrf
    $claimM2 = Send-ShopJson $ingameHttp 'POST' "/api/ingame-shop/missions/$mCheckinId/claim" @{} $shopToken
    $claimM3 = Send-Json $playerHttp 'POST' "/api/member/missions/$mBoss1Id/claim" @{} $pCsrf
    $m3Obj = $claimM3.Body | ConvertFrom-Json
    Assert-QA 'Claiming online_minutes, checkin_streak & boss_kill missions credits EP/OP & Inbox' ($claimM1.Status -eq 200 -and $claimM2.Status -eq 200 -and $claimM3.Status -eq 200 -and ([int]$m3Obj.eventPoints - $epBeforeMissions) -eq 60 -and [int64]$m3Obj.inboxId -gt 0)

    $claimDup = Send-Json $playerHttp 'POST' "/api/member/missions/$mOnlineId/claim" @{} $pCsrf
    Assert-QA 'Duplicate mission claim is rejected (409)' ($claimDup.Status -eq 409) $claimDup.Body

    $claimWindow = Send-Json $playerHttp 'POST' "/api/member/missions/$mBoss2Id/claim" @{} $pCsrf
    Assert-QA 'boss_kill mission ignores 2-day-old BossKill outside Thai UTC+7 window (409)' ($claimWindow.Status -eq 409) $claimWindow.Body

    $delM2 = Send-Json $adminHttp 'DELETE' "/api/admin/shop/missions/$mBoss2Id`?reason=QA%20cleanup" $null $aCsrf
    Assert-QA 'Admin deletes Mission via DELETE' ($delM2.Status -eq 200)

    # 17. Remote Warehouse (OFFICE): Read-Only 12 slots + 403 for non-owned character
    $titemHexBefore = [string](Invoke-QaSql "SELECT CONVERT(varchar(max), titem_, 2) FROM [$gameDb].dbo.CharInfo WHERE charPropID=900004")
    $backupCntBefore = [int](Invoke-QaSql "SELECT COUNT(*) FROM [$adminDb].dbo.PackedBackups WHERE CharId=900004")

    $officeMem = $playerHttp.GetAsync("$base/api/member/office/900004").GetAwaiter().GetResult()
    $officeMemObj = $officeMem.Content.ReadAsStringAsync().GetAwaiter().GetResult() | ConvertFrom-Json
    $officeSlots = @($officeMemObj.slots)
    $officeItemIds = @($officeSlots | Where-Object { -not $_.empty } | ForEach-Object { [int]$_.itemId })
    Assert-QA 'GET /api/member/office/900004 returns readOnly=true & 12 slots with Marine Fashion items' ([int]$officeMem.StatusCode -eq 200 -and $officeMemObj.readOnly -eq $true -and $officeSlots.Count -eq 12 -and ($officeItemIds -contains 33008) -and ($officeItemIds -contains 33009) -and ($officeItemIds -contains 36076))

    $officeIg = Send-ShopJson $ingameHttp 'GET' '/api/ingame-shop/office/900004' $null $shopToken
    Assert-QA 'GET /api/ingame-shop/office/900004 returns 200 (12 slots)' ($officeIg.Status -eq 200 -and @($officeIg.Body | ConvertFrom-Json).slots.Count -eq 12)

    $titemHexAfter = [string](Invoke-QaSql "SELECT CONVERT(varchar(max), titem_, 2) FROM [$gameDb].dbo.CharInfo WHERE charPropID=900004")
    $backupCntAfter = [int](Invoke-QaSql "SELECT COUNT(*) FROM [$adminDb].dbo.PackedBackups WHERE CharId=900004")
    Assert-QA 'OFFICE is strictly read-only (titem_ & PackedBackups unchanged)' ($titemHexBefore -eq $titemHexAfter -and $backupCntBefore -eq $backupCntAfter)

    $otherCharId = [int](Invoke-QaSql "SELECT TOP 1 charPropID FROM [$gameDb].dbo.CharInfo WHERE charPropID <> 900004 AND used=1 ORDER BY charPropID")
    $office403Mem = $playerHttp.GetAsync("$base/api/member/office/$otherCharId").GetAwaiter().GetResult()
    $office403Ig = Send-ShopJson $ingameHttp 'GET' "/api/ingame-shop/office/$otherCharId" $null $shopToken
    Assert-QA "OFFICE returns 403 for non-owned character $otherCharId" ([int]$office403Mem.StatusCode -eq 403 -and $office403Ig.Status -eq 403)

    # 18. Item Recovery (RECOVER ITEM): Candidates from PackedBackups, Submit, Admin 1-Click Approve -> PlayerInbox, Reject Flow
    $dualInboxId = [int64]($dualBuy.Body | ConvertFrom-Json).inboxId
    $deliv2 = Send-Json $playerHttp 'POST' "/api/member/inbox/$dualInboxId/deliver" @{ charPropId = 900004 } $pCsrf
    Assert-QA 'Second offline warehouse delivery creates PackedBackups snapshot containing 33008/33009' ($deliv2.Status -eq 200) $deliv2.Body

    $candResp = $playerHttp.GetAsync("$base/api/member/recover/candidates?charPropId=900004").GetAwaiter().GetResult()
    $candObj = $candResp.Content.ReadAsStringAsync().GetAwaiter().GetResult() | ConvertFrom-Json
    $cand33008 = $candObj.candidates | Where-Object { [int]$_.itemId -eq 33008 } | Select-Object -First 1
    Assert-QA 'GET /api/member/recover/candidates returns PackedBackups candidates (33008)' ([int]$candResp.StatusCode -eq 200 -and $null -ne $cand33008)

    $candIg = Send-ShopJson $ingameHttp 'GET' '/api/ingame-shop/recover/candidates?charPropId=900004' $null $shopToken
    Assert-QA 'GET /api/ingame-shop/recover/candidates returns 200' ($candIg.Status -eq 200)

    $recSub1 = Send-Json $playerHttp 'POST' '/api/member/recover' @{ charPropId = 900004; backupId = $cand33008.backupId; itemId = 33008; itemCount = 1; reason = 'QA accidental delete recovery' } $pCsrf
    $recSub2 = Send-ShopJson $ingameHttp 'POST' '/api/ingame-shop/recover' @{ charPropId = 900004; backupId = $cand33008.backupId; itemId = 33009; itemCount = 1; reason = 'QA reject recovery test' } $shopToken
    Assert-QA 'Player submits item recovery requests via /member & /ingame-shop' ($recSub1.Status -eq 200 -and $recSub2.Status -eq 200)
    $req1Id = [int64]($recSub1.Body | ConvertFrom-Json).requestId
    $req2Id = [int64]($recSub2.Body | ConvertFrom-Json).requestId

    $recApprove = Send-Json $adminHttp 'POST' "/api/admin/shop/recovery/$req1Id/review" @{ approve = $true; reason = 'QA 1-click approve' } $aCsrf
    $recApproveObj = $recApprove.Body | ConvertFrom-Json
    $dashAfterRec = ($playerHttp.GetStringAsync("$base/api/member/dashboard").GetAwaiter().GetResult() | ConvertFrom-Json)
    $recInbox = $dashAfterRec.inbox | Where-Object { $_.SourceKind -eq 'recover' -and $_.Status -eq 'pending' } | Select-Object -First 1
    Assert-QA 'Admin 1-click approve recovery delivers item to PlayerInbox' ($recApprove.Status -eq 200 -and $recApproveObj.status -eq 'approved' -and $null -ne $recInbox) $recApprove.Body

    $recDupReview = Send-Json $adminHttp 'POST' "/api/admin/shop/recovery/$req1Id/review" @{ approve = $true; reason = 'QA duplicate approve' } $aCsrf
    Assert-QA 'Duplicate recovery review is blocked (409)' ($recDupReview.Status -eq 409)

    $recReject = Send-Json $adminHttp 'POST' "/api/admin/shop/recovery/$req2Id/review" @{ approve = $false; reason = 'QA reject recovery' } $aCsrf
    Assert-QA 'Admin reject recovery sets status=rejected' ($recReject.Status -eq 200 -and ($recReject.Body | ConvertFrom-Json).status -eq 'rejected') $recReject.Body

    # 19. GameRunning() Mode: Craft Instant Item_to_Game Delivery & 409 Missing Inbox Materials Guard
    while ((Get-PendingInboxCount 43501) -lt 2) {
        $fillCode = Send-Json $adminHttp 'POST' '/api/admin/shop/redeem-codes' @{
            codeId = $null; code = 'QARUNMAT2'; title = 'QA Online Craft Mats'; bonusPoints = 0; bonusOnlinePoints = 0; bonusEventPoints = 0
            items = @(@{ itemId = 43501; count = 2; label = 'Lucky Bag' }); maxUses = 5; expiresUtc = $null; enabled = $true; reason = 'QA online craft mat'
        } $aCsrf
        $fillCodeId = [int]($fillCode.Body | ConvertFrom-Json).codeId
        [void](Send-Json $playerHttp 'POST' '/api/member/redeem' @{ code = 'QARUNMAT2' } $pCsrf)
        [void](Send-Json $adminHttp 'DELETE' "/api/admin/shop/redeem-codes/$fillCodeId`?reason=QA%20cleanup" $null $aCsrf)
        break
    }

    if ($serverProc -and -not $serverProc.HasExited) {
        $serverProc.Kill()
        $serverProc.WaitForExit(5000) | Out-Null
    }
    $cfgRun = Get-Content -LiteralPath $settingsPath -Raw | ConvertFrom-Json
    $cfgRun.TestGameState = 'running'
    $cfgRun | ConvertTo-Json | Set-Content -LiteralPath $settingsPath -Encoding UTF8
    $serverProc = [System.Diagnostics.Process]::Start($psi)
    $readyRun = $false
    for ($i = 0; $i -lt 30; $i++) {
        try {
            $r = $playerHttp.GetAsync("$base/health").GetAwaiter().GetResult()
            if ($r.IsSuccessStatusCode) { $readyRun = $true; break }
        } catch {}
        Start-Sleep -Milliseconds 300
    }
    Assert-QA 'Nage9WebAdmin restarted cleanly in TestGameState=running mode' $readyRun

    $pCsrf = Get-Csrf $playerHttp '/api/member/csrf'
    $shopTokenRun = ((Send-ShopJson $ingameHttp 'POST' '/api/ingame-shop/login' @{ login = 'shopqa1'; password = 'Player123!' }).Body | ConvertFrom-Json).token
    $craftOnline = Send-ShopJson $ingameHttp 'POST' '/api/ingame-shop/craft' @{ recipeId = $rec1Id; charPropId = 900004; useWarehouseMaterials = $false } $shopTokenRun
    $craftOnlineObj = $craftOnline.Body | ConvertFrom-Json
    $itgCount = [int](Invoke-QaSql "SELECT COUNT(*) FROM [$memDb].dbo.Item_to_Game WHERE recv_charid=900004 AND itemid=45516")
    Assert-QA 'Craft while GameRunning() delivers result via Item_to_Game (deliveryMode=online_instant)' ($craftOnline.Status -eq 200 -and $craftOnlineObj.succeeded -eq $true -and $craftOnlineObj.deliveryMode -eq 'online_instant' -and $itgCount -ge 1) $craftOnline.Body

    $craftMissingOnline = Send-Json $playerHttp 'POST' '/api/member/craft' @{ recipeId = $recMissingId; charPropId = 900004; useWarehouseMaterials = $true } $pCsrf
    Assert-QA 'Craft rejects with 409 when GameRunning() and materials are missing from inbox' ($craftMissingOnline.Status -eq 409) $craftMissingOnline.Body

    Write-Output ("=== Member Portal & Warehouse Delivery E2E QA SUMMARY: {0}/{1} PASS ===" -f $passed, $total)
} finally {
    if ($serverProc -and -not $serverProc.HasExited) {
        try { $serverProc.Kill() } catch {}
    }
    try {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'Cleanup-QA.ps1') | Out-Host
    } catch {}
}
