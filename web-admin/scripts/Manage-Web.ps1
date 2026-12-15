[CmdletBinding()]
param([ValidateSet('Setup','Start','Stop','Check','Console','ResetAdmin')][string]$Mode='Check',[switch]$PlanOnly)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Security
$root=Split-Path $PSScriptRoot -Parent
$exe=Join-Path $root 'app\Nage9WebAdmin.exe'
$configPath=Join-Path $root 'settings.json'
$serviceName='Nage9WebAdmin';$serviceAccount='NT SERVICE\Nage9WebAdmin'
$publicIP='140.99.98.145';$port=8443
if(-not(Test-Path -LiteralPath $exe)){throw 'Extract the whole ZIP first. app\Nage9WebAdmin.exe is missing.'}
if($root -match '["\r\n]'){throw 'Unsupported package path.'}
$binary='"'+$exe+'" --config "'+$configPath+'"'
if($PlanOnly){[pscustomobject]@{Mode=$Mode;Service=$serviceName;ServiceAccount=$serviceAccount;Binary=$binary;Sql='.\NAGE';NewDatabase='NageWebAdmin';PlayerURL="https://${publicIP}:$port/";AdminURL="https://${publicIP}:$port/admin";ExistingGameDatabasesRestored=$false;GameProcessesStopped=$false}|Format-List;return}
$principal=New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if(-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){
 $p=Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList ('-NoProfile -ExecutionPolicy Bypass -File "'+$PSCommandPath+'" -Mode '+$Mode) -Verb RunAs -WindowStyle Normal -Wait -PassThru
 exit $p.ExitCode
}
function SqlOpen {
 $c=New-Object Data.SqlClient.SqlConnection 'Server=.\NAGE;Integrated Security=SSPI;Database=master;Encrypt=True;TrustServerCertificate=True;Connect Timeout=10;Application Name=Nage9 Web Setup'
 $c.Open();return $c
}
function Query($c,[string]$sql){$q=$c.CreateCommand();$q.CommandText=$sql;$q.CommandTimeout=60;$da=New-Object Data.SqlClient.SqlDataAdapter $q;$dt=New-Object Data.DataTable;[void]$da.Fill($dt);return ,$dt}
function Execute($c,[string]$sql){$q=$c.CreateCommand();$q.CommandText=$sql;$q.CommandTimeout=120;[void]$q.ExecuteNonQuery()}
function ServiceOwned {
 $svc=Get-CimInstance Win32_Service -Filter "Name='$serviceName'"
 if($svc -and -not ([string]$svc.PathName).Equals($binary,[StringComparison]::OrdinalIgnoreCase)){throw 'A service with this name uses a different folder. Stop and review the old installation before replacing it.'}
 return $svc
}
function Protect-Secret([string]$path,[bool]$directory){
 $acl=if($directory){New-Object Security.AccessControl.DirectorySecurity}else{New-Object Security.AccessControl.FileSecurity}
 $acl.SetAccessRuleProtection($true,$false)
 $inherit=if($directory){[Security.AccessControl.InheritanceFlags]'ContainerInherit,ObjectInherit'}else{[Security.AccessControl.InheritanceFlags]::None}
 foreach($sid in @('S-1-5-18','S-1-5-32-544')){$rule=New-Object Security.AccessControl.FileSystemAccessRule((New-Object Security.Principal.SecurityIdentifier($sid)),[Security.AccessControl.FileSystemRights]::FullControl,$inherit,[Security.AccessControl.PropagationFlags]::None,[Security.AccessControl.AccessControlType]::Allow);$acl.AddAccessRule($rule)}
 $rights=if($directory){[Security.AccessControl.FileSystemRights]::Modify}else{[Security.AccessControl.FileSystemRights]::ReadAndExecute}
 $rule=New-Object Security.AccessControl.FileSystemAccessRule($serviceAccount,$rights,$inherit,[Security.AccessControl.PropagationFlags]::None,[Security.AccessControl.AccessControlType]::Allow);$acl.AddAccessRule($rule)
 Set-Acl -LiteralPath $path -AclObject $acl
}
function Test-OwnedHttps([string]$thumbprint){
 if(-not('NageWebTlsProbe' -as [type])){
 Add-Type -TypeDefinition @'
using System;
using System.Net;
using System.Security.Cryptography.X509Certificates;
public static class NageWebTlsProbe {
 public static void Check(string url,string thumbprint) {
  var previous=ServicePointManager.SecurityProtocol;
  try {
   ServicePointManager.SecurityProtocol=SecurityProtocolType.Tls12;
   var request=(HttpWebRequest)WebRequest.Create(url);request.Timeout=8000;
   request.ServerCertificateValidationCallback=(sender,certificate,chain,errors)=>certificate!=null&&string.Equals(new X509Certificate2(certificate).Thumbprint,thumbprint,StringComparison.OrdinalIgnoreCase);
   using(var response=(HttpWebResponse)request.GetResponse())if(response.StatusCode!=HttpStatusCode.OK)throw new Exception("HTTPS health response failed");
  } finally {ServicePointManager.SecurityProtocol=previous;}
 }
}
'@
 }
 [NageWebTlsProbe]::Check("https://127.0.0.1:$port/health",$thumbprint)
}
$svc=ServiceOwned
switch($Mode){
 'Start' {if(-not $svc){throw 'Run 1-Setup-Web.cmd first.'};Start-Service $serviceName;(Get-Service $serviceName).WaitForStatus('Running',[TimeSpan]::FromSeconds(30));Write-Output "Web service started. https://${publicIP}:$port/"}
 'Stop' {if($svc){Stop-Service $serviceName;(Get-Service $serviceName).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))};Write-Output 'Web service stopped. Game and SQL services were kept running.'}
 'Console' {if($svc -and $svc.State -eq 'Running'){throw 'Web service is already running. Use its URL or stop only the web service before console mode.'};& $exe --config $configPath}
 'ResetAdmin' {& $exe --config $configPath --reset-admin;if($LASTEXITCODE){throw 'Owner reset did not complete.'}}
 'Check' {
  & $exe --config $configPath --check-db;if($LASTEXITCODE){throw 'Web database check failed.'}
  if($svc){$svc|Select-Object Name,State,StartName,PathName|Format-List}else{Write-Output 'Web Windows service is not installed yet.'}
  Write-Output "Player: https://${publicIP}:$port/";Write-Output "Admin: https://${publicIP}:$port/admin"
 }
 'Setup' {
  if($svc -and $svc.State -eq 'Running'){throw 'Stop only the website with 3-Stop-Web.cmd before rerunning setup.'}
  $c=SqlOpen
  try {
   $v=Query $c "SELECT CONVERT(varchar(40),SERVERPROPERTY('ProductVersion')) AS V,CONVERT(nvarchar(128),SERVERPROPERTY('InstanceName')) AS InstanceName,IS_SRVROLEMEMBER('sysadmin') AS IsAdmin;"
   if([version]$v.Rows[0].V -lt [version]'12.0.6024.0' -or ([version]$v.Rows[0].V).Major -ne 12 -or [string]$v.Rows[0].InstanceName -ine 'NAGE' -or [int]$v.Rows[0].IsAdmin -ne 1){throw 'Run setup on the SQL Server 2014 SP3 instance NAGE host using its Windows SQL administrator.'}
   $dbs=Query $c "SELECT COUNT(*) AS N FROM sys.databases WHERE name IN('NAGE','NageMember') AND state_desc='ONLINE';"
   if([int]$dbs.Rows[0].N -ne 2){throw 'Existing NAGE and NageMember databases must be ONLINE. This installer never restores or replaces them.'}
   $manifest=Import-Csv (Join-Path $root 'APP-SHA256.csv')
   foreach($entry in $manifest){if($entry.Path -match '(^[\\/]|\.\.|:)'){throw 'Invalid app manifest path'};$f=Join-Path $root $entry.Path;if(-not(Test-Path -LiteralPath $f) -or (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash -ine $entry.SHA256){throw ('App file hash differs: '+$entry.Path)}}
   if(-not $svc){
    $result=Invoke-CimMethod -ClassName Win32_Service -MethodName Create -Arguments @{Name=$serviceName;DisplayName='N-age 9 Web Admin';PathName=$binary;ServiceType=[byte]16;ErrorControl=[byte]1;StartMode='Automatic';DesktopInteract=$false;StartName=$serviceAccount}
    if($result.ReturnValue -ne 0){throw ('Windows service creation failed, code '+$result.ReturnValue)}
    $svc=ServiceOwned
   }
   if([string]$svc.StartName -ine $serviceAccount){throw 'Web service must use its dedicated NT SERVICE\Nage9WebAdmin account.'}
   $existing=Query $c "SELECT DB_ID('NageWebAdmin') AS Id"
   if($existing.Rows[0].Id -is [DBNull]){Execute $c 'CREATE DATABASE [NageWebAdmin];'}
   else {
    $marker=Query $c "USE NageWebAdmin;SELECT OBJECT_ID('dbo.WebSchemaInfo') AS Id;"
    if($marker.Rows[0].Id -is [DBNull]){throw 'NageWebAdmin already exists without the application marker. No existing database was changed.'}
    $owned=Query $c "USE NageWebAdmin;SELECT Product,Version FROM dbo.WebSchemaInfo WHERE Id=1"
    if($owned.Rows.Count -ne 1 -or [string]$owned.Rows[0].Product -cne 'Nage9WebAdmin' -or [int]$owned.Rows[0].Version -notin @(1,2)){throw 'Unsupported web database product/version.'}
   }
   Execute $c ('USE NageWebAdmin;'+(Get-Content (Join-Path $root 'sql\AdminSchema.sql') -Raw)+(Get-Content (Join-Path $root 'sql\ContentSchema.sql') -Raw))
   Execute $c "USE master;IF SUSER_ID(N'$serviceAccount') IS NULL CREATE LOGIN [$serviceAccount] FROM WINDOWS;"
   $role=Query $c "SELECT IS_SRVROLEMEMBER('sysadmin',N'$serviceAccount') AS IsAdmin"
   if([int]$role.Rows[0].IsAdmin -eq 1){throw 'Dedicated web service account unexpectedly has SQL sysadmin. Setup refused to use it.'}
   Execute $c (Get-Content (Join-Path $root 'sql\Grant-AppPermissions.sql') -Raw)
   $data=Join-Path $root 'data';[void](New-Item -ItemType Directory -Path $data -Force)
   $pfx=Join-Path $data 'server.pfx'
   if(-not(Test-Path -LiteralPath $configPath) -or -not(Test-Path -LiteralPath $pfx)){
    $cert=New-SelfSignedCertificate -Type Custom -Subject "CN=$publicIP" -CertStoreLocation 'Cert:\LocalMachine\My' -FriendlyName 'Nage9 Web HTTPS' -KeyAlgorithm RSA -KeyLength 2048 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(1) -KeyExportPolicy Exportable -TextExtension @("2.5.29.17={text}IPAddress=$publicIP&DNS=localhost&DNS=$env:COMPUTERNAME",'2.5.29.37={text}1.3.6.1.5.5.7.3.1')
    $random=New-Object byte[] 32;$rng=[Security.Cryptography.RandomNumberGenerator]::Create();try{$rng.GetBytes($random)}finally{$rng.Dispose()}
    $plain=[Convert]::ToBase64String($random);$secure=ConvertTo-SecureString $plain -AsPlainText -Force
    Export-PfxCertificate -Cert $cert -FilePath $pfx -Password $secure | Out-Null
    Export-Certificate -Cert $cert -FilePath (Join-Path $root 'Nage9-Web-Server.cer') | Out-Null
    $protected=[Convert]::ToBase64String([Security.Cryptography.ProtectedData]::Protect([Text.Encoding]::UTF8.GetBytes($plain),$null,[Security.Cryptography.DataProtectionScope]::LocalMachine))
    $config=@{SqlServer='.\NAGE';GameDatabase='NAGE';MemberDatabase='NageMember';AdminDatabase='NageWebAdmin';ServerRoot='C:\N-age\Nage9-WS2019-SQL2014\Nage9-WS2019-SQL2014\server-template';ListenUrl="https://0.0.0.0:$port";PublicOrigin="https://${publicIP}:$port";EncryptSql=$true;CertificatePath=$pfx;CertificateThumbprint=$cert.Thumbprint;CertificateStoreName='LocalMachine';ProtectedCertificatePassword=$protected;Testing=$false}
    $config|ConvertTo-Json|Set-Content -LiteralPath $configPath -Encoding UTF8
    $plain=$null;$secure=$null;$random=$null
   }
   Protect-Secret $data $true;Protect-Secret $configPath $false;Protect-Secret $pfx $false
   $savedConfig=Get-Content -LiteralPath $configPath -Raw | ConvertFrom-Json
   if([string]$savedConfig.CertificateThumbprint -notmatch '^[A-Fa-f0-9]{40}$'){throw 'HTTPS certificate thumbprint is missing. Review settings/certificate before reinstalling.'}
   $tlsCert=Get-Item -LiteralPath ('Cert:\LocalMachine\My\'+$savedConfig.CertificateThumbprint)
   $rsa=[Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($tlsCert)
   try {
    if($rsa -is [Security.Cryptography.RSACng]){$keyFile=Join-Path $env:ProgramData ('Microsoft\Crypto\Keys\'+$rsa.Key.UniqueName)}
    elseif($rsa -is [Security.Cryptography.RSACryptoServiceProvider]){$keyFile=Join-Path $env:ProgramData ('Microsoft\Crypto\RSA\MachineKeys\'+$rsa.CspKeyContainerInfo.UniqueKeyContainerName)}
    else{throw 'Unsupported HTTPS private-key provider'}
    $keyAcl=Get-Acl -LiteralPath $keyFile
    $keyAcl.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule($serviceAccount,'Read','Allow')))
    Set-Acl -LiteralPath $keyFile -AclObject $keyAcl
   }finally{if($rsa){$rsa.Dispose()}}
   & icacls.exe (Join-Path $root 'app') /grant ($serviceAccount+':(OI)(CI)(RX)') /T | Out-Null
   if($LASTEXITCODE){throw 'Web app folder permission failed'}
   $admins=Query $c 'SELECT COUNT(*) AS N FROM NageWebAdmin.dbo.AdminUsers'
   if([int]$admins.Rows[0].N -eq 0){& $exe --config $configPath --create-admin;if($LASTEXITCODE){throw 'Administrator setup did not complete.'}}
   & $exe --config $configPath --check-db;if($LASTEXITCODE){throw 'App SQL check failed.'}
   if(-not(Get-NetFirewallRule -Name 'Nage9-WebAdmin-8443' -ErrorAction SilentlyContinue)){New-NetFirewallRule -Name 'Nage9-WebAdmin-8443' -DisplayName 'Nage9 Web HTTPS 8443' -Direction Inbound -Action Allow -Protocol TCP -LocalPort $port -Profile Any | Out-Null}
   if(-not [Diagnostics.EventLog]::SourceExists('Nage9WebAdmin')){New-EventLog -LogName Application -Source 'Nage9WebAdmin'}
   Start-Service $serviceName;(Get-Service $serviceName).WaitForStatus('Running',[TimeSpan]::FromSeconds(30))
   $listening=$false
   for($attempt=0;$attempt -lt 20;$attempt++){
    $current=ServiceOwned
    if($current.State -ne 'Running'){throw 'Web service exited during startup. Check Windows Application event log.'}
    if(Get-NetTCPConnection -State Listen -LocalPort $port -ErrorAction SilentlyContinue | Where-Object OwningProcess -eq $current.ProcessId){$listening=$true;break}
    Start-Sleep -Seconds 1
   }
   if(-not $listening){throw 'Web service did not open its owned HTTPS listener. Check Windows Application event log.'}
   Test-OwnedHttps ([string]$savedConfig.CertificateThumbprint)
   Write-Output 'Setup completed. Existing game data was not restored, and no game process was stopped.'
   Write-Output "Player: https://${publicIP}:$port/";Write-Output "Admin: https://${publicIP}:$port/admin"
   Write-Output 'The starter IP certificate is self-signed. Distribute Nage9-Web-Server.cer through a trusted channel or replace it with a trusted certificate before public use.'
  }finally{$c.Close()}
 }
}
