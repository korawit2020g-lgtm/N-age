$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Security
$root=Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$state=Get-Content "$root\.staging\web-qa-state.json" -Raw | ConvertFrom-Json
$c=New-SelfSignedCertificate -Type Custom -Subject 'CN=Nage9-Web-QA' -CertStoreLocation 'Cert:\CurrentUser\My' -FriendlyName 'Nage9 disposable web QA' -KeyAlgorithm RSA -KeyLength 2048 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddDays(1) -KeyExportPolicy Exportable -TextExtension @('2.5.29.17={text}IPAddress=140.99.98.145&DNS=localhost','2.5.29.37={text}1.3.6.1.5.5.7.3.1')
$raw=New-Object byte[] 32;$rng=[Security.Cryptography.RandomNumberGenerator]::Create();$rng.GetBytes($raw);$rng.Dispose();$pw=[Convert]::ToBase64String($raw)
$pfx=Join-Path $state.Work 'qa-server.pfx';$cer=Join-Path $state.Work 'qa-server.cer'
Export-PfxCertificate -Cert $c -FilePath $pfx -Password (ConvertTo-SecureString $pw -AsPlainText -Force) | Out-Null
Export-Certificate -Cert $c -FilePath $cer | Out-Null
$config=Get-Content $state.Settings -Raw | ConvertFrom-Json
$config.ListenUrl='https://127.0.0.1:18443';$config.PublicOrigin='https://localhost:18443'
$config | Add-Member -NotePropertyName CertificatePath -NotePropertyValue $pfx -Force
$config | Add-Member -NotePropertyName CertificateThumbprint -NotePropertyValue $c.Thumbprint -Force
$config | Add-Member -NotePropertyName CertificateStoreName -NotePropertyValue 'CurrentUser' -Force
$protected=[Convert]::ToBase64String([Security.Cryptography.ProtectedData]::Protect([Text.Encoding]::UTF8.GetBytes($pw),$null,[Security.Cryptography.DataProtectionScope]::LocalMachine))
$config | Add-Member -NotePropertyName ProtectedCertificatePassword -NotePropertyValue $protected -Force
$config | ConvertTo-Json | Set-Content (Join-Path $state.Work 'tls-settings.json') -Encoding UTF8
$state | Add-Member -NotePropertyName TlsThumbprint -NotePropertyValue $c.Thumbprint -Force
$state | ConvertTo-Json -Depth 5 | Set-Content "$root\.staging\web-qa-state.json" -Encoding UTF8
$pw=$null;Write-Output 'QA certificate created in CurrentUser Personal (not Trusted Root); PFX secret protected with machine DPAPI.'
