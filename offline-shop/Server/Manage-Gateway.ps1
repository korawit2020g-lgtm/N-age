[CmdletBinding()]
param(
 [ValidateSet('Setup','Start','Stop','Check','Console')][string]$Mode='Check',
 [string]$WebRoot='C:\N-age\Nage9-Player-Registration-v1\Server',
 [string]$GameRoot='C:\N-age\Nage9-WS2019-SQL2014\Nage9-WS2019-SQL2014\server-template',
 [ValidateRange(1,65535)][int]$Port=8444,
 [string]$CompanionConfigPath='',
 [switch]$PlanOnly
)
$ErrorActionPreference='Stop'
$taskRoot=Split-Path $PSScriptRoot -Parent
$taskExe=Join-Path $taskRoot 'app\NageOfflineShopGateway.exe'
$taskSettingsPath=Join-Path $taskRoot 'settings.json'
$taskService='Nage9OfflineShop';$taskAccount='NT SERVICE\Nage9OfflineShop'
if(-not(Test-Path -LiteralPath $taskExe)){throw 'Extract the complete Server folder first. Gateway EXE is missing.'}
if($taskRoot -match '["\r\n]'){throw 'Unsupported package path.'}
$taskBinary='"'+$taskExe+'" --config "'+$taskSettingsPath+'"'
$taskSvc=Get-CimInstance Win32_Service -Filter "Name='Nage9OfflineShop'" -ErrorAction Stop
if($taskSvc -and ([string]$taskSvc.PathName -ine $taskBinary -or [string]$taskSvc.StartName -ine $taskAccount)){throw 'An existing Nage9OfflineShop service belongs to another path/account. Use that existing folder; nothing was replaced.'}
function New-GatewayTunnelAuthToken {
 $taskBytes=New-Object byte[] 32
 $taskRng=[Security.Cryptography.RandomNumberGenerator]::Create()
 try{$taskRng.GetBytes($taskBytes)}finally{$taskRng.Dispose()}
 [Convert]::ToBase64String($taskBytes).TrimEnd('=').Replace('+','-').Replace('/','_')
}
function Export-CompanionConfig {
 param(
  [Parameter(Mandatory=$true)][string]$Path,
  [Parameter(Mandatory=$true)][string]$GatewayUrl,
  [Parameter(Mandatory=$true)][string]$CertificateSha256,
  [Parameter(Mandatory=$true)][string]$TunnelAuthToken
 )
 $taskOut=[ordered]@{
  GatewayUrl=$GatewayUrl
  CertificateSha256=$CertificateSha256
  LocalPort=17001
  TunnelAuthToken=$TunnelAuthToken
 }
 if(Test-Path -LiteralPath $Path -PathType Leaf){
  $taskExisting=Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
  if($taskExisting.PSObject.Properties['GameSha256'] -and -not [string]::IsNullOrWhiteSpace([string]$taskExisting.GameSha256)){$taskOut['GameSha256']=[string]$taskExisting.GameSha256}
  if($taskExisting.PSObject.Properties['Ijl11Sha256'] -and -not [string]::IsNullOrWhiteSpace([string]$taskExisting.Ijl11Sha256)){$taskOut['Ijl11Sha256']=[string]$taskExisting.Ijl11Sha256}
 }
 $taskDir=Split-Path -Parent $Path
 if($taskDir -and -not (Test-Path -LiteralPath $taskDir)){[void](New-Item -ItemType Directory -Path $taskDir -Force)}
 $taskOut | ConvertTo-Json | Set-Content -LiteralPath $Path -Encoding UTF8
}
function Get-GatewayServiceSid {
 # Per-service virtual account SID (same algorithm as `sc.exe showsid`). It is
 # deterministic, so ACLs can be granted BEFORE the service exists.
 param([string]$Name)
 $taskSha=[Security.Cryptography.SHA1]::Create()
 try{$taskDigest=$taskSha.ComputeHash([Text.Encoding]::Unicode.GetBytes($Name.ToUpperInvariant()))}finally{$taskSha.Dispose()}
 $taskParts=for($taskIndex=0;$taskIndex -lt 5;$taskIndex++){[BitConverter]::ToUInt32($taskDigest,$taskIndex*4).ToString([Globalization.CultureInfo]::InvariantCulture)}
 'S-1-5-80-'+($taskParts -join '-')
}
function Get-TlsPrivateKeyFile {
 # Supports RSA and ECDSA keys from CNG or legacy CSP providers.
 param([Security.Cryptography.X509Certificates.X509Certificate2]$Certificate)
 $taskKey=[Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($Certificate)
 if($null -eq $taskKey){$taskKey=[Security.Cryptography.X509Certificates.ECDsaCertificateExtensions]::GetECDsaPrivateKey($Certificate)}
 if($null -eq $taskKey){throw 'The TLS certificate has no RSA or ECDSA private key.'}
 try{
  $taskUnique=$null
  if($taskKey -is [Security.Cryptography.RSACng] -or $taskKey -is [Security.Cryptography.ECDsaCng]){$taskUnique=$taskKey.Key.UniqueName;$taskDir='Microsoft\Crypto\Keys'}
  elseif($taskKey -is [Security.Cryptography.RSACryptoServiceProvider]){$taskUnique=$taskKey.CspKeyContainerInfo.UniqueKeyContainerName;$taskDir='Microsoft\Crypto\RSA\MachineKeys'}
  else{throw ('Unsupported TLS private key provider: '+$taskKey.GetType().FullName)}
  if([string]::IsNullOrWhiteSpace($taskUnique) -or $taskUnique -match '[\\/:]'){throw 'The TLS private key is not a persisted machine key file.'}
  Join-Path (Join-Path $env:ProgramData $taskDir) $taskUnique
 }finally{$taskKey.Dispose()}
}
function Assert-GatewayAppManifest {
 param([string]$Root)
 $taskEntries=@(Import-Csv -LiteralPath (Join-Path $Root 'APP-SHA256.csv'))
 if($taskEntries.Count -eq 0){throw 'APP-SHA256.csv is empty.'}
 if(-not @($taskEntries | Where-Object {[string]$_.Path -ieq 'app\NageOfflineShopGateway.exe'}).Count){throw 'APP-SHA256.csv does not list app\NageOfflineShopGateway.exe.'}
 foreach($taskEntry in $taskEntries){
  if([string]::IsNullOrWhiteSpace([string]$taskEntry.Path) -or [string]$taskEntry.Path -match '(^[\\/]|\.\.|:)'){throw 'Invalid app manifest path'}
  if([string]$taskEntry.SHA256 -notmatch '^[A-Fa-f0-9]{64}$'){throw ('Invalid app manifest hash: '+$taskEntry.Path)}
  $taskFile=Join-Path $Root $taskEntry.Path
  if((Get-FileHash -LiteralPath $taskFile -Algorithm SHA256).Hash -ine $taskEntry.SHA256){throw ('Gateway app hash mismatch: '+$taskEntry.Path)}
 }
}
function Get-PlayerListener {
 param([string]$Root)
 $taskListPath=Join-Path $Root 'agent_server\serverlist.txt'
 $taskOwn=@(Get-Content -LiteralPath $taskListPath | Where-Object {$_ -match '^\s*OWN_SERVER\s+AGENT_SERVER\s+'})
 if($taskOwn.Count -ne 1){throw 'Expected one OWN_SERVER AGENT_SERVER line in the actual game serverlist.txt.'}
 $taskParts=$taskOwn[0].Trim() -split '\s+'
 if($taskParts.Count -ne 6 -or $taskParts[5] -notmatch '^\d+$' -or [int]$taskParts[5] -lt 1 -or [int]$taskParts[5] -gt 65535){throw 'The player listener port could not be parsed.'}
 $taskPlayerPort=[int]$taskParts[5]
 $taskAgentPath=[IO.Path]::GetFullPath((Join-Path $Root 'agent_server\agent_server.exe'))
 $taskProcesses=@(Get-CimInstance Win32_Process -Filter "Name='agent_server.exe'" | Where-Object {$_.ExecutablePath -and [IO.Path]::GetFullPath([string]$_.ExecutablePath) -ieq $taskAgentPath})
 if($taskProcesses.Count -ne 1){throw 'Start the intended game Agent first. Exactly one process from this GameRoot must be found.'}
 $taskListeners=@(Get-NetTCPConnection -State Listen -LocalPort $taskPlayerPort -ErrorAction SilentlyContinue | Where-Object {$_.OwningProcess -eq $taskProcesses[0].ProcessId})
 if($taskListeners.Count -eq 0){throw 'The intended Agent does not own the configured PLAYER listener. Do not substitute its internal port7001.'}
 $taskAddresses=@($taskListeners | Select-Object -ExpandProperty LocalAddress -Unique)
 if($taskAddresses -contains '0.0.0.0'){$taskHost='127.0.0.1'}
 elseif($taskAddresses -contains '127.0.0.1'){$taskHost='127.0.0.1'}
 elseif($taskAddresses -contains '::'){$taskHost='::1'}
 elseif($taskAddresses -contains $taskParts[4]){$taskHost=$taskParts[4]}
 elseif($taskAddresses.Count -eq 1){$taskHost=$taskAddresses[0]}
 else{throw 'Multiple player listener addresses exist; review the report before configuring a Gateway.'}
 [pscustomobject]@{Host=$taskHost;Port=$taskPlayerPort;ProcessId=$taskProcesses[0].ProcessId;Path=$taskAgentPath}
}
if($Mode -eq 'Setup'){
 $taskWeb=Get-Content -LiteralPath (Join-Path $WebRoot 'settings.json') -Raw -Encoding UTF8 | ConvertFrom-Json
 if([string]$taskWeb.CertificateStoreName -ne 'LocalMachine' -or [string]$taskWeb.CertificateThumbprint -notmatch '^[A-Fa-f0-9]{40}$'){throw 'Set up the registration HTTPS certificate first.'}
 $taskCert=Get-Item -LiteralPath ('Cert:\LocalMachine\My\'+$taskWeb.CertificateThumbprint)
 if(-not $taskCert.HasPrivateKey -or $taskCert.NotBefore -gt (Get-Date) -or $taskCert.NotAfter -le (Get-Date)){throw 'A currently valid server certificate/private key is required.'}
 $taskListener=Get-PlayerListener $GameRoot
 $taskTunnelToken=''
 if(Test-Path -LiteralPath $taskSettingsPath -PathType Leaf){
  try{
   $taskExistingSettings=Get-Content -LiteralPath $taskSettingsPath -Raw -Encoding UTF8 | ConvertFrom-Json
   if($taskExistingSettings.PSObject.Properties['TunnelAuthToken'] -and -not [string]::IsNullOrWhiteSpace([string]$taskExistingSettings.TunnelAuthToken)){
    $taskTunnelToken=[string]$taskExistingSettings.TunnelAuthToken
   }
  }catch{}
 }
 if([string]::IsNullOrWhiteSpace($taskTunnelToken)){$taskTunnelToken=New-GatewayTunnelAuthToken}
 $taskCertSha=[Security.Cryptography.SHA256]::Create()
 try{$taskCertSha256=([BitConverter]::ToString($taskCertSha.ComputeHash($taskCert.RawData))).Replace('-','').ToLowerInvariant()}finally{$taskCertSha.Dispose()}
 $taskConfig=[ordered]@{ListenUrl=('https://0.0.0.0:'+$Port);LocalMachineThumbprint=[string]$taskWeb.CertificateThumbprint;TunnelAuthToken=$taskTunnelToken;UpstreamHost=$taskListener.Host;UpstreamPort=$taskListener.Port;MaxSessions=200;MaxConnectionsPerIp=16;MaxSessionsPerAddress=8;MaxRetainedSessionsPerAddress=4;MaxTotalSessionsPerAddress=6;MaxRetainedDurationHours=48;WriteTimeoutSeconds=10;AttachedIdleTimeoutSeconds=300;MaxAttachedHours=24;MaxClientBytesPerSecond=65536;MaxClientFramesPerSecond=80;FirstMessageTimeoutSeconds=30;MaxServerPayloadBytes=65535;MaxClientMessageBytes=65536;ConnectTimeoutSeconds=5;Testing=$false}
 if($PlanOnly){[pscustomobject]@{Mode=$Mode;Service=$taskService;Binary=$taskBinary;Upstream=$taskListener;ListenUrl=$taskConfig.ListenUrl;TunnelAuthTokenConfigured=$true;SqlChanges=$false;GameConfigChanges=$false;EnginePlaytested=$false}|ConvertTo-Json -Depth 5;return}
}elseif($PlanOnly){[pscustomobject]@{Mode=$Mode;Service=$taskService;Binary=$taskBinary;SqlChanges=$false;GameConfigChanges=$false}|ConvertTo-Json;return}
if($Mode -in @('Setup','Start','Stop')){
 $taskPrincipal=New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
 if(-not $taskPrincipal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){throw 'Run this command from an Administrator PowerShell on the game server.'}
}
switch($Mode){
 'Setup'{
  if($taskSvc -and $taskSvc.State -eq 'Running'){throw 'Stop only Nage9OfflineShop before rerunning setup. Retained shops close when the Gateway stops.'}
  Assert-GatewayAppManifest $taskRoot
  # Validate the TLS private key file BEFORE creating the service.
  # Windows only maps NT SERVICE\Nage9OfflineShop (S-1-5-80-...) after the service
  # exists in SCM, so create the service first and roll it back if ACL setup fails.
  $taskKeyFile=Get-TlsPrivateKeyFile $taskCert
  if(-not (Test-Path -LiteralPath $taskKeyFile -PathType Leaf)){throw ('TLS private key file was not found: '+$taskKeyFile)}
  $taskCreatedNow=$false
  if(-not $taskSvc){
   $taskCreated=Invoke-CimMethod -ClassName Win32_Service -MethodName Create -Arguments @{Name=$taskService;DisplayName='N-age Offline Shop Gateway (TEST)';PathName=$taskBinary;ServiceType=[byte]16;ErrorControl=[byte]1;StartMode='Manual';DesktopInteract=$false;StartName=$taskAccount}
   if($taskCreated.ReturnValue -ne 0){throw ('Gateway service creation failed: '+$taskCreated.ReturnValue)}
   $taskCreatedNow=$true
  }
  try{
   # icacls edits only the DACL (the PowerShell ACL cmdlets also rewrite the owner
   # of SYSTEM-owned MachineKeys files and fail on PowerShell 5.1).
   & icacls.exe $taskKeyFile /grant ($taskAccount+':(R)') | Out-Null
   if($LASTEXITCODE){throw 'TLS private key permission failed'}
   & icacls.exe $taskRoot /grant ($taskAccount+':(OI)(CI)(RX)') /T | Out-Null
   if($LASTEXITCODE){throw 'Gateway folder permission failed'}
  }catch{
   if($taskCreatedNow){
    $taskRollback=Get-CimInstance Win32_Service -Filter "Name='$taskService'" -ErrorAction SilentlyContinue
    if($taskRollback){try{[void](Invoke-CimMethod -InputObject $taskRollback -MethodName Delete)}catch{}}
   }
   throw
  }
  if(Test-Path -LiteralPath $taskSettingsPath){$taskBackup=Join-Path $taskRoot ('settings.before-'+(Get-Date -Format 'yyyyMMdd-HHmmss')+'-'+[guid]::NewGuid().ToString('N').Substring(0,6)+'.json');Copy-Item -LiteralPath $taskSettingsPath -Destination $taskBackup}
  $taskConfig | ConvertTo-Json | Set-Content -LiteralPath $taskSettingsPath -Encoding UTF8
  & icacls.exe $taskSettingsPath /inheritance:r /grant 'SYSTEM:(F)' /grant 'Administrators:(F)' /grant ($taskAccount+':(R)') | Out-Null
  if($LASTEXITCODE){throw 'Gateway settings.json permission failed'}
  $taskExportTarget=if(-not [string]::IsNullOrWhiteSpace($CompanionConfigPath)){$CompanionConfigPath}else{Join-Path $taskRoot 'Nage9-Offline-Shop.json'}
  $taskPublicHost=$taskListener.Host
  if($taskListener.Host -in @('127.0.0.1','::1')){
   if($taskWeb.PSObject.Properties['PublicHost'] -and -not [string]::IsNullOrWhiteSpace([string]$taskWeb.PublicHost)){$taskPublicHost=[string]$taskWeb.PublicHost}
   elseif($taskWeb.PSObject.Properties['PublicOrigin'] -and -not [string]::IsNullOrWhiteSpace([string]$taskWeb.PublicOrigin)){
    $taskWebUri=$null
    if([Uri]::TryCreate([string]$taskWeb.PublicOrigin,[UriKind]::Absolute,[ref]$taskWebUri) -and -not [string]::IsNullOrWhiteSpace($taskWebUri.Host)){$taskPublicHost=$taskWebUri.Host}
   }
  }
  Export-CompanionConfig -Path $taskExportTarget -GatewayUrl ('https://'+$taskPublicHost+':'+$Port) -CertificateSha256 $taskCertSha256 -TunnelAuthToken $taskTunnelToken
  $taskRule='Nage9-OfflineShop-'+$Port
  # A port change must not leave the previous inbound port open.
  foreach($taskOld in @(Get-NetFirewallRule -Name 'Nage9-OfflineShop-*' -ErrorAction SilentlyContinue)){if($taskOld.Name -ne $taskRule){Remove-NetFirewallRule -Name $taskOld.Name}}
  if(-not(Get-NetFirewallRule -Name $taskRule -ErrorAction SilentlyContinue)){New-NetFirewallRule -Name $taskRule -DisplayName ('Nage9 Offline Shop TEST HTTPS '+$Port) -Direction Inbound -Action Allow -Protocol TCP -LocalPort $Port -Program $taskExe -Profile Any | Out-Null}
  if(-not[Diagnostics.EventLog]::SourceExists('NageOfflineShopGateway')){New-EventLog -LogName Application -Source 'NageOfflineShopGateway'}
  Write-Output 'Gateway configured with Manual startup. Start it explicitly for the isolated player test. No SQL/game config was changed.'
 }
 'Start'{if(-not $taskSvc){throw 'Run Setup first'};Start-Service $taskService;(Get-Service $taskService).WaitForStatus('Running',[TimeSpan]::FromSeconds(30));Write-Output 'Gateway started. This is still a prototype until the two-account gameplay test passes.'}
 'Stop'{if($taskSvc){Stop-Service $taskService;(Get-Service $taskService).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))};Write-Output 'Gateway stopped. Retained sessions use normal game disconnect/save; game/SQL services were not stopped.'}
 'Console'{if($taskSvc -and $taskSvc.State -eq 'Running'){throw 'The Gateway service already runs. Do not start a second instance.'};& $taskExe --config $taskSettingsPath}
 'Check'{
  if($taskSvc){$taskSvc | Select-Object Name,State,StartName,ProcessId,PathName | Format-List}else{Write-Output 'Gateway is not installed.'}
  if(Test-Path -LiteralPath $taskSettingsPath){$taskSaved=Get-Content -LiteralPath $taskSettingsPath -Raw | ConvertFrom-Json;$taskSaved | Select-Object ListenUrl,UpstreamHost,UpstreamPort,MaxSessions,MaxConnectionsPerIp,MaxTotalSessionsPerAddress,Testing,@{Name='TunnelAuthTokenConfigured';Expression={-not [string]::IsNullOrWhiteSpace([string]$_.TunnelAuthToken)}} | Format-List}
  Write-Output 'A listening process is not proof of a successful offline sale. Complete the separate two-account test.'
 }
}
