[CmdletBinding()]
param(
 [ValidateSet('Setup','Start','Stop','Check','Console')][string]$Mode='Check',
 [string]$WebRoot='C:\N-age\Nage9-Player-Registration-v1\Server',
 [string]$GameRoot='C:\N-age\Nage9-WS2019-SQL2014\Nage9-WS2019-SQL2014\server-template',
 [ValidateRange(1,65535)][int]$Port=8444,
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
if($taskSvc -and ([string]$taskSvc.PathName -cne $taskBinary -or [string]$taskSvc.StartName -ine $taskAccount)){throw 'An existing Nage9OfflineShop service belongs to another path/account. Use that existing folder; nothing was replaced.'}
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
 $taskConfig=[ordered]@{ListenUrl=('https://0.0.0.0:'+$Port);LocalMachineThumbprint=[string]$taskWeb.CertificateThumbprint;UpstreamHost=$taskListener.Host;UpstreamPort=$taskListener.Port;MaxSessions=200;MaxServerPayloadBytes=65535;MaxClientMessageBytes=65536;ConnectTimeoutSeconds=5;Testing=$false}
 if($PlanOnly){[pscustomobject]@{Mode=$Mode;Service=$taskService;Binary=$taskBinary;Upstream=$taskListener;ListenUrl=$taskConfig.ListenUrl;SqlChanges=$false;GameConfigChanges=$false;EnginePlaytested=$false}|ConvertTo-Json -Depth 5;return}
}elseif($PlanOnly){[pscustomobject]@{Mode=$Mode;Service=$taskService;Binary=$taskBinary;SqlChanges=$false;GameConfigChanges=$false}|ConvertTo-Json;return}
if($Mode -in @('Setup','Start','Stop')){
 $taskPrincipal=New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
 if(-not $taskPrincipal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){throw 'Run this command from an Administrator PowerShell on the game server.'}
}
switch($Mode){
 'Setup'{
  if($taskSvc -and $taskSvc.State -eq 'Running'){throw 'Stop only Nage9OfflineShop before rerunning setup. Retained shops close when the Gateway stops.'}
  foreach($taskEntry in (Import-Csv -LiteralPath (Join-Path $taskRoot 'APP-SHA256.csv'))){
   if($taskEntry.Path -match '(^[\\/]|\.\.|:)'){throw 'Invalid app manifest path'}
   $taskFile=Join-Path $taskRoot $taskEntry.Path
   if((Get-FileHash -LiteralPath $taskFile -Algorithm SHA256).Hash -ine $taskEntry.SHA256){throw ('Gateway app hash mismatch: '+$taskEntry.Path)}
  }
  if(-not $taskSvc){
   $taskCreated=Invoke-CimMethod -ClassName Win32_Service -MethodName Create -Arguments @{Name=$taskService;DisplayName='N-age Offline Shop Gateway (TEST)';PathName=$taskBinary;ServiceType=[byte]16;ErrorControl=[byte]1;StartMode='Manual';DesktopInteract=$false;StartName=$taskAccount}
   if($taskCreated.ReturnValue -ne 0){throw ('Gateway service creation failed: '+$taskCreated.ReturnValue)}
  }
  if(Test-Path -LiteralPath $taskSettingsPath){$taskBackup=Join-Path $taskRoot ('settings.before-'+(Get-Date -Format 'yyyyMMdd-HHmmss')+'-'+[guid]::NewGuid().ToString('N').Substring(0,6)+'.json');Copy-Item -LiteralPath $taskSettingsPath -Destination $taskBackup}
  $taskConfig | ConvertTo-Json | Set-Content -LiteralPath $taskSettingsPath -Encoding UTF8
  $taskRsa=[Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($taskCert)
  try{
   if($taskRsa -is [Security.Cryptography.RSACng]){$taskKeyFile=Join-Path $env:ProgramData ('Microsoft\Crypto\Keys\'+$taskRsa.Key.UniqueName)}
   elseif($taskRsa -is [Security.Cryptography.RSACryptoServiceProvider]){$taskKeyFile=Join-Path $env:ProgramData ('Microsoft\Crypto\RSA\MachineKeys\'+$taskRsa.CspKeyContainerInfo.UniqueKeyContainerName)}
   else{throw 'Unsupported TLS private key provider'}
   $taskAcl=Get-Acl -LiteralPath $taskKeyFile
   $taskAcl.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule($taskAccount,'Read','Allow')))
   Set-Acl -LiteralPath $taskKeyFile -AclObject $taskAcl
  }finally{if($taskRsa){$taskRsa.Dispose()}}
  & icacls.exe $taskRoot /grant ($taskAccount+':(OI)(CI)(RX)') /T | Out-Null
  if($LASTEXITCODE){throw 'Gateway folder permission failed'}
  $taskRule='Nage9-OfflineShop-'+$Port
  if(-not(Get-NetFirewallRule -Name $taskRule -ErrorAction SilentlyContinue)){New-NetFirewallRule -Name $taskRule -DisplayName ('Nage9 Offline Shop TEST HTTPS '+$Port) -Direction Inbound -Action Allow -Protocol TCP -LocalPort $Port -Profile Any | Out-Null}
  if(-not[Diagnostics.EventLog]::SourceExists('NageOfflineShopGateway')){New-EventLog -LogName Application -Source 'NageOfflineShopGateway'}
  Write-Output 'Gateway configured with Manual startup. Start it explicitly for the isolated player test. No SQL/game config was changed.'
 }
 'Start'{if(-not $taskSvc){throw 'Run Setup first'};Start-Service $taskService;(Get-Service $taskService).WaitForStatus('Running',[TimeSpan]::FromSeconds(30));Write-Output 'Gateway started. This is still a prototype until the two-account gameplay test passes.'}
 'Stop'{if($taskSvc){Stop-Service $taskService;(Get-Service $taskService).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))};Write-Output 'Gateway stopped. Retained sessions use normal game disconnect/save; game/SQL services were not stopped.'}
 'Console'{if($taskSvc -and $taskSvc.State -eq 'Running'){throw 'The Gateway service already runs. Do not start a second instance.'};& $taskExe --config $taskSettingsPath}
 'Check'{
  if($taskSvc){$taskSvc | Select-Object Name,State,StartName,ProcessId,PathName | Format-List}else{Write-Output 'Gateway is not installed.'}
  if(Test-Path -LiteralPath $taskSettingsPath){$taskSaved=Get-Content -LiteralPath $taskSettingsPath -Raw | ConvertFrom-Json;$taskSaved | Select-Object ListenUrl,UpstreamHost,UpstreamPort,MaxSessions,Testing | Format-List}
  Write-Output 'A listening process is not proof of a successful offline sale. Complete the separate two-account test.'
 }
}
