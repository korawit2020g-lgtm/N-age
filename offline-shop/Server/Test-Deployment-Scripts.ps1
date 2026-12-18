$ErrorActionPreference='Stop'
$taskChecks=New-Object Collections.Generic.List[string]
function Test-Check([bool]$Condition,[string]$Message){if(-not $Condition){throw $Message};$taskChecks.Add($Message)}
$taskTokens=$null;$taskErrors=$null
foreach($taskName in @('Manage-Gateway.ps1','Export-Test-Characters.ps1')){
 $taskAst=[Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot $taskName),[ref]$taskTokens,[ref]$taskErrors)
 Test-Check ($taskErrors.Count -eq 0) ('PowerShell syntax valid: '+$taskName)
 if($taskName -eq 'Manage-Gateway.ps1'){
  $taskListenerFunction=$taskAst.Find({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Get-PlayerListener'},$true)
  $taskManageText=$taskAst.Extent.Text
  foreach($taskFn in @('Get-GatewayServiceSid','Get-TlsPrivateKeyFile','Assert-GatewayAppManifest','New-GatewayTunnelAuthToken','Export-CompanionConfig')){
   $taskFound=$taskAst.Find({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $taskFn},$true)
   Test-Check ($null -ne $taskFound) ('Manage-Gateway defines '+$taskFn)
   Invoke-Expression $taskFound.Extent.Text
  }
 }
 else{
  $taskInventoryFunction=$taskAst.Find({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Get-InventorySnapshot'},$true)
  foreach($taskFn in @('ConvertFrom-SqlText','ConvertFrom-SqlDate','ConvertFrom-SqlInventory')){
   $taskFound=$taskAst.Find({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $taskFn},$true)
   Test-Check ($null -ne $taskFound) ('Export-Test-Characters defines '+$taskFn)
   Invoke-Expression $taskFound.Extent.Text
  }
 }
}
Test-Check ($taskManageText -notmatch '(?i)\b(Get|Set)-Acl\b') 'Key ACL uses icacls (DACL only), never Get-Acl/Set-Acl owner rewrites'
Test-Check ($taskManageText -notmatch '(?i)PathName\s+-cne') 'Service PathName comparison is case-insensitive'
Test-Check ($taskManageText -match 'ECDsaCertificateExtensions') 'ECDSA TLS keys are supported'
$taskKeyAt=$taskManageText.IndexOf('Get-TlsPrivateKeyFile $taskCert');$taskCreateAt=$taskManageText.IndexOf('-MethodName Create');$taskAclAt=$taskManageText.IndexOf('TLS private key permission failed');$taskRollbackAt=$taskManageText.IndexOf('-MethodName Delete');$taskSettingsAt=$taskManageText.IndexOf('ConvertTo-Json | Set-Content -LiteralPath $taskSettingsPath')
Test-Check ($taskKeyAt -gt 0 -and $taskKeyAt -lt $taskCreateAt -and $taskCreateAt -lt $taskAclAt -and $taskAclAt -lt $taskRollbackAt -and $taskRollbackAt -lt $taskSettingsAt) 'Key resolution precedes service creation, ACL grant runs with service rollback on failure, and settings write happens after ACL grant'
Test-Check ($taskManageText -match "Get-NetFirewallRule -Name 'Nage9-OfflineShop-\*'" -and $taskManageText -match 'Remove-NetFirewallRule') 'Stale old-port firewall rules are removed on port change'
$taskShowSid=@(& sc.exe showsid Nage9OfflineShop 2>$null | Where-Object {$_ -match 'S-1-5-80-[0-9-]+'} | ForEach-Object {$Matches[0]})
if($taskShowSid.Count -eq 1){Test-Check ((Get-GatewayServiceSid 'Nage9OfflineShop') -eq $taskShowSid[0]) 'Computed service SID matches sc.exe showsid before the service exists'}
else{Test-Check ((Get-GatewayServiceSid 'Nage9OfflineShop') -match '^S-1-5-80(-\d+){5}$') 'Computed service SID has the virtual-account shape'}
Test-Check ((Get-GatewayServiceSid 'nage9offlineshop') -eq (Get-GatewayServiceSid 'Nage9OfflineShop')) 'Service SID is case-insensitive in the service name'
$taskEcdsa=[Security.Cryptography.ECDsa]::Create()
try{
 $taskRequest=New-Object Security.Cryptography.X509Certificates.CertificateRequest('CN=nage9-qa',$taskEcdsa,[Security.Cryptography.HashAlgorithmName]::SHA256)
 $taskEcCert=$taskRequest.CreateSelfSigned([DateTimeOffset]::UtcNow.AddMinutes(-5),[DateTimeOffset]::UtcNow.AddMinutes(5))
 $taskMessage='';try{Get-TlsPrivateKeyFile $taskEcCert|Out-Null}catch{$taskMessage=$_.Exception.Message}
 Test-Check ($taskMessage -notmatch 'Unsupported|no RSA or ECDSA') 'ECDSA private key is recognized (ephemeral QA key is rejected only as not persisted)'
}finally{$taskEcdsa.Dispose()}
Invoke-Expression $taskListenerFunction.Extent.Text
Invoke-Expression $taskInventoryFunction.Extent.Text
$taskArea=Join-Path ([IO.Path]::GetTempPath()) ('Nage9-Offline-Deploy-QA-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path (Join-Path $taskArea 'agent_server') -Force | Out-Null
$script:taskFakeAgentPath=Join-Path $taskArea 'agent_server\agent_server.exe'
$script:taskFakeAddress='0.0.0.0';$script:taskHaveProcess=$true;$script:taskHaveListener=$true
function Get-CimInstance {param($ClassName,$Filter)if($script:taskHaveProcess){[pscustomobject]@{ExecutablePath=$script:taskFakeAgentPath;ProcessId=12345}}}
function Get-NetTCPConnection {param($State,$LocalPort,$ErrorAction)if($script:taskHaveListener -and $LocalPort -eq 100){[pscustomobject]@{LocalAddress=$script:taskFakeAddress;OwningProcess=12345}}}
try{
 'OWN_SERVER AGENT_SERVER 127.0.0.1 7001 140.99.98.145 100' | Set-Content -LiteralPath (Join-Path $taskArea 'agent_server\serverlist.txt')
 $taskGot=Get-PlayerListener $taskArea
 Test-Check ($taskGot.Host -eq '127.0.0.1' -and $taskGot.Port -eq 100) 'Selects the public PLAYER port100 and maps wildcard binding to loopback'
 $script:taskFakeAddress='140.99.98.145';$taskGot=Get-PlayerListener $taskArea
 Test-Check ($taskGot.Host -eq '140.99.98.145' -and $taskGot.Port -eq 100) 'Uses the actual Agent-owned public NIC listener when not bound to loopback'
 $script:taskHaveListener=$false;$taskRejected=$false;try{Get-PlayerListener $taskArea|Out-Null}catch{$taskRejected=$true}
 Test-Check $taskRejected 'Missing PLAYER listener never falls back to internalport7001'
 $script:taskHaveListener=$true;$script:taskHaveProcess=$false;$taskRejected=$false;try{Get-PlayerListener $taskArea|Out-Null}catch{$taskRejected=$true}
 Test-Check $taskRejected 'Process from another game/path is not accepted as this Agent'
 $taskInventory=New-Object byte[] 120
 [Array]::Copy([BitConverter]::GetBytes([uint16]11001),0,$taskInventory,0,2)
 [Array]::Copy([BitConverter]::GetBytes([uint32]4000000001),0,$taskInventory,2,4)
 [Array]::Copy([BitConverter]::GetBytes([uint16]7),0,$taskInventory,56,2)
 $taskSnapshot=Get-InventorySnapshot $taskInventory
 Test-Check ($taskSnapshot.Items.Count -eq 1 -and $taskSnapshot.Items[0].ItemId -eq 11001 -and $taskSnapshot.Items[0].Serial -eq '4000000001' -and $taskSnapshot.Items[0].Count -eq 7) 'Read-only test snapshot preserves itemId, uint32serial and count without exposing binary blobs'
 Test-Check ($taskSnapshot.Sha256.Length -eq 64 -and $taskSnapshot.Bytes -eq 120) 'Inventory report includes full binary fingerprint'
 $taskRejected=$false;try{Get-InventorySnapshot (New-Object byte[] 61)|Out-Null}catch{$taskRejected=$true}
 Test-Check $taskRejected 'Malformed packed inventory length is rejected'
 Test-Check ((ConvertFrom-SqlText ([DBNull]::Value)) -eq '' -and $null -eq (ConvertFrom-SqlDate ([DBNull]::Value)) -and $null -eq (ConvertFrom-SqlInventory ([DBNull]::Value))) 'SQL NULL columns do not crash the read-only snapshot'
 Test-Check ((ConvertFrom-SqlDate ([DateTime]'2026-01-02 03:04:05')) -eq '2026-01-02 03:04:05' -and (ConvertFrom-SqlText ([decimal]12.5)) -eq '12.5' -and (ConvertFrom-SqlInventory $taskInventory).Items.Count -eq 1) 'Non-null SQL values keep their invariant formatting'
 $taskAppRoot=Join-Path $taskArea 'gw';New-Item -ItemType Directory -Path (Join-Path $taskAppRoot 'app') -Force | Out-Null
 $taskExeFile=Join-Path $taskAppRoot 'app\NageOfflineShopGateway.exe';[IO.File]::WriteAllBytes($taskExeFile,[byte[]](1,2,3))
 $taskExeHash=(Get-FileHash -LiteralPath $taskExeFile -Algorithm SHA256).Hash
 $taskCsv=Join-Path $taskAppRoot 'APP-SHA256.csv'
 Set-Content -LiteralPath $taskCsv -Value 'Path,Bytes,SHA256' -Encoding ASCII
 $taskRejected=$false;try{Assert-GatewayAppManifest $taskAppRoot}catch{$taskRejected=$true}
 Test-Check $taskRejected 'Empty APP-SHA256.csv is rejected before setup changes anything'
 Set-Content -LiteralPath $taskCsv -Value @('Path,Bytes,SHA256',('app\other.dll,3,'+$taskExeHash)) -Encoding ASCII
 $taskRejected=$false;try{Assert-GatewayAppManifest $taskAppRoot}catch{$taskRejected=$true}
 Test-Check $taskRejected 'APP-SHA256.csv without the Gateway EXE is rejected'
 Set-Content -LiteralPath $taskCsv -Value @('Path,Bytes,SHA256',('app\NageOfflineShopGateway.exe,3,'+$taskExeHash)) -Encoding ASCII
 Assert-GatewayAppManifest $taskAppRoot
 Test-Check $true 'Matching APP-SHA256.csv with the Gateway EXE is accepted'
 [IO.File]::WriteAllBytes($taskExeFile,[byte[]](9))
 $taskRejected=$false;try{Assert-GatewayAppManifest $taskAppRoot}catch{$taskRejected=$true}
 Test-Check $taskRejected 'Tampered Gateway EXE fails the app manifest hash'
 $taskTok1=New-GatewayTunnelAuthToken;$taskTok2=New-GatewayTunnelAuthToken
 Test-Check ($taskTok1.Length -eq 43 -and $taskTok1 -match '^[A-Za-z0-9_-]{43}$' -and $taskTok1 -ne $taskTok2) 'New-GatewayTunnelAuthToken generates unique 32-byte random base64url tokens'
 $taskCompPath=Join-Path $taskArea 'Nage9-Offline-Shop.json'
 @{GatewayUrl='https://old:8444';GameSha256=('a'*64);Ijl11Sha256=('b'*64)} | ConvertTo-Json | Set-Content -LiteralPath $taskCompPath -Encoding UTF8
 Export-CompanionConfig -Path $taskCompPath -GatewayUrl 'https://192.168.1.13:8444' -CertificateSha256 ('c'*64) -TunnelAuthToken $taskTok1
 $taskExported=Get-Content -LiteralPath $taskCompPath -Raw -Encoding UTF8 | ConvertFrom-Json
 Test-Check ($taskExported.GatewayUrl -eq 'https://192.168.1.13:8444' -and $taskExported.CertificateSha256 -eq ('c'*64) -and $taskExported.TunnelAuthToken -eq $taskTok1 -and $taskExported.GameSha256 -eq ('a'*64) -and $taskExported.Ijl11Sha256 -eq ('b'*64)) 'Export-CompanionConfig writes TunnelAuthToken & cert pin while preserving GameSha256/Ijl11Sha256'
 [pscustomobject]@{status='PASS';checks=$taskChecks.Count;passed=$taskChecks;ServiceInstalled=$false;FirewallModified=$false;SqlOpened=$false;NativeGameExecuted=$false}|ConvertTo-Json -Depth 4
}finally{
 $taskAbsolute=[IO.Path]::GetFullPath($taskArea);$taskTemp=[IO.Path]::GetFullPath([IO.Path]::GetTempPath())
 if(-not $taskAbsolute.StartsWith($taskTemp,[StringComparison]::OrdinalIgnoreCase) -or (Split-Path $taskAbsolute -Leaf) -notlike 'Nage9-Offline-Deploy-QA-*'){throw 'Invalid QA cleanup target'}
 Remove-Item -LiteralPath $taskAbsolute -Recurse -Force
}
