[CmdletBinding()]
param(
 [string]$WebRoot='',
 [string]$OutputFolder='',
 [ValidateRange(1,65535)][int]$GatewayPort=8444,
 [switch]$PlanOnly
)
$ErrorActionPreference='Stop'
if([string]::IsNullOrWhiteSpace($WebRoot)){
 $taskScriptFile=$PSCommandPath
 if([string]::IsNullOrWhiteSpace($taskScriptFile)){$taskScriptFile=$MyInvocation.MyCommand.Path}
 if([string]::IsNullOrWhiteSpace($taskScriptFile)){throw 'Run Export-Player-Config.ps1 as a script file, or specify -WebRoot.'}
 $taskScriptDirectory=[IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($taskScriptFile))
 if([IO.Path]::GetFileName($taskScriptDirectory) -ieq 'scripts'){$WebRoot=[IO.Directory]::GetParent($taskScriptDirectory).FullName}
 else{$WebRoot=$taskScriptDirectory}
}
# Resolve relative paths against the PowerShell location ($PWD), not the process working directory.
$taskWebRoot=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($WebRoot)
if(-not $OutputFolder){$OutputFolder=Join-Path $taskWebRoot 'Player-Config'}
$taskOutput=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputFolder)
$taskConfigPath=Join-Path $taskWebRoot 'settings.json'
if(-not(Test-Path -LiteralPath $taskConfigPath)){throw 'Web settings.json not found. Set up the registration website first, or pass -WebRoot pointing to the existing website folder.'}
$taskConfig=Get-Content -LiteralPath $taskConfigPath -Raw -Encoding UTF8 | ConvertFrom-Json
$taskOrigin=$null
if(-not[Uri]::TryCreate([string]$taskConfig.PublicOrigin,[UriKind]::Absolute,[ref]$taskOrigin) -or $taskOrigin.Scheme -ne 'https' -or $taskOrigin.UserInfo -or $taskOrigin.Query -or $taskOrigin.Fragment -or $taskOrigin.AbsolutePath -ne '/') {throw 'PublicOrigin must be the HTTPS server origin.'}
if([string]$taskConfig.CertificateStoreName -ne 'LocalMachine' -or [string]$taskConfig.CertificateThumbprint -notmatch '^[A-Fa-f0-9]{40}$'){throw 'Expected the website certificate in LocalMachine\My.'}
$taskCertPath='Cert:\LocalMachine\My\'+[string]$taskConfig.CertificateThumbprint
$taskCert=Get-Item -LiteralPath $taskCertPath -ErrorAction Stop
$taskNow=[DateTime]::UtcNow
if($taskCert.NotBefore.ToUniversalTime() -gt $taskNow -or $taskCert.NotAfter.ToUniversalTime() -le $taskNow){throw 'The server certificate is not currently valid. Renew it before exporting the player config.'}
$taskHasher=[Security.Cryptography.SHA256]::Create()
try{$taskPin=([BitConverter]::ToString($taskHasher.ComputeHash($taskCert.RawData))).Replace('-','').ToLowerInvariant()}finally{$taskHasher.Dispose()}
$taskGatewayBuilder=New-Object UriBuilder($taskOrigin)
$taskGatewayBuilder.Port=$GatewayPort
$taskPlayerConfig=[ordered]@{Endpoint=$taskOrigin.GetLeftPart([UriPartial]::Authority);CertificateSha256=$taskPin}
$taskOfflineConfig=[ordered]@{GatewayUrl=$taskGatewayBuilder.Uri.GetLeftPart([UriPartial]::Authority);CertificateSha256=$taskPin;LocalPort=17001}
if($PlanOnly){[pscustomobject]@{OutputFolder=$taskOutput;RegistrationEndpoint=$taskPlayerConfig.Endpoint;GatewayEndpoint=$taskOfflineConfig.GatewayUrl;CertificateSha256=$taskPin;ExportsPrivateKey=$false;ConnectsSql=$false}|ConvertTo-Json;return}
New-Item -ItemType Directory -Path $taskOutput -Force | Out-Null
$taskPlayerConfig | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $taskOutput 'Nage9-Register.json') -Encoding UTF8
$taskOfflineConfig | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $taskOutput 'Nage9-Offline-Shop.json') -Encoding UTF8
[IO.File]::WriteAllBytes((Join-Path $taskOutput 'Nage9-Register-Server.cer'),$taskCert.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
@('Player connection settings only. No SQL/admin password or private key is included.',('Registration: '+$taskPlayerConfig.Endpoint),('Gateway prototype: '+$taskOfflineConfig.GatewayUrl),('Certificate SHA256: '+$taskPin),'Copy Nage9-Register.json beside Nage9-Register.exe in the game folder.','Nage9-Offline-Shop.json is only for the separate offline-shop test client.','Do not distribute settings.json, data, server.pfx or GMToolConfig.json.') | Set-Content -LiteralPath (Join-Path $taskOutput 'READ-ME.txt') -Encoding UTF8
Write-Output ('Exported public player settings to '+$taskOutput)
Write-Output ('Certificate SHA256: '+$taskPin)
