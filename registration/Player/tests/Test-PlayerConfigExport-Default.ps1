[CmdletBinding()]
param([string]$Workspace='')
$ErrorActionPreference='Stop'
# Windows PowerShell 5.1 leaves $PSScriptRoot empty inside param() defaults, so derive it here.
if([string]::IsNullOrWhiteSpace($Workspace)){
 $taskSelf=$PSScriptRoot
 if([string]::IsNullOrWhiteSpace($taskSelf)){$taskSelf=Split-Path -Parent $MyInvocation.MyCommand.Path}
 $Workspace=(Resolve-Path (Join-Path $taskSelf '..\..\..')).Path
}
$taskWorkspace=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Workspace)
$taskSource=Join-Path $taskWorkspace 'registration\Server\Export-Player-Config.ps1'
$taskWork=Join-Path $taskWorkspace ('.staging\export-default-qa-'+[Guid]::NewGuid().ToString('N'))
$taskServer=Join-Path $taskWork 'Package With Spaces\Server'
$taskScripts=Join-Path $taskServer 'scripts'
$taskOther=Join-Path $taskWork 'Unrelated Working Directory'
$taskExplicit=Join-Path $taskWork 'Explicit Web Root'
foreach($taskDir in @($taskScripts,$taskOther,$taskExplicit)){[IO.Directory]::CreateDirectory($taskDir)|Out-Null}
$taskScript=Join-Path $taskScripts 'Export-Player-Config.ps1'
[IO.File]::Copy($taskSource,$taskScript)
$taskChecks=New-Object Collections.Generic.List[string]
function Test-ExportCheck([bool]$Ok,[string]$Name){if(-not $Ok){throw $Name};$taskChecks.Add($Name)}
function Invoke-WindowsPowerShell([string]$Arguments){
 $taskStart=New-Object Diagnostics.ProcessStartInfo
 $taskStart.FileName=Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\powershell.exe'
 $taskStart.Arguments='-NoProfile -NonInteractive -ExecutionPolicy Bypass '+$Arguments
 $taskStart.WorkingDirectory=$taskOther;$taskStart.UseShellExecute=$false;$taskStart.CreateNoWindow=$true
 $taskStart.RedirectStandardOutput=$true;$taskStart.RedirectStandardError=$true
 $taskProcess=New-Object Diagnostics.Process;$taskProcess.StartInfo=$taskStart
 try{
  [void]$taskProcess.Start()
  $taskStdout=$taskProcess.StandardOutput.ReadToEndAsync();$taskStderr=$taskProcess.StandardError.ReadToEndAsync()
  if(-not $taskProcess.WaitForExit(15000)){$taskProcess.Kill();throw 'Windows PowerShell fixture timed out'}
  [pscustomobject]@{ExitCode=$taskProcess.ExitCode;Output=$taskStdout.Result+$taskStderr.Result}
 }finally{$taskProcess.Dispose()}
}
function Write-FixtureConfig([string]$Folder,[string]$Origin,[string]$Thumb='aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'){
 [ordered]@{PublicOrigin=$Origin;CertificateStoreName='LocalMachine';CertificateThumbprint=$Thumb;ProtectedCertificatePassword='SYNTHETIC-PRIVATE-SENTINEL';SqlServer='SYNTHETIC-NOT-A-CONNECTION'}|ConvertTo-Json|Set-Content -LiteralPath (Join-Path $Folder 'settings.json') -Encoding UTF8
}
function Invoke-ExportWrapper([string]$Path){
 $taskStart=New-Object Diagnostics.ProcessStartInfo
 $taskStart.FileName=$env:ComSpec;$taskStart.Arguments='/d /c ""'+$Path+'""'
 $taskStart.WorkingDirectory=$taskOther;$taskStart.UseShellExecute=$false;$taskStart.CreateNoWindow=$true
 $taskStart.RedirectStandardInput=$true;$taskStart.RedirectStandardOutput=$true;$taskStart.RedirectStandardError=$true
 $taskProcess=New-Object Diagnostics.Process;$taskProcess.StartInfo=$taskStart
 try{
  [void]$taskProcess.Start();$taskProcess.StandardInput.Close()
  $taskStdout=$taskProcess.StandardOutput.ReadToEndAsync();$taskStderr=$taskProcess.StandardError.ReadToEndAsync()
  if(-not $taskProcess.WaitForExit(15000)){$taskProcess.Kill();throw 'CMD wrapper fixture timed out'}
  [pscustomobject]@{ExitCode=$taskProcess.ExitCode;Output=$taskStdout.Result+$taskStderr.Result}
 }finally{$taskProcess.Dispose()}
}
try{
 $taskVersion=Invoke-WindowsPowerShell '-Command "$PSVersionTable.PSVersion.ToString()"'
 Test-ExportCheck ($taskVersion.ExitCode -eq 0 -and $taskVersion.Output.Trim().StartsWith('5.1.')) 'Regression child host is actual Windows PowerShell5.1'
 # A decoy CWD settings file must not be used by a default-root invocation.
 Write-FixtureConfig $taskOther 'http://wrong-cwd.invalid'
 $taskResult=Invoke-WindowsPowerShell ('-File "'+$taskScript+'" -PlanOnly')
 Test-ExportCheck ($taskResult.ExitCode -ne 0 -and $taskResult.Output.Contains('Web settings.json not found')) 'Default root reaches the script-parent Server folder instead of parameter binding failure or unrelatedCWD'
 Write-FixtureConfig $taskServer 'http://invalid-origin.example'
 $taskResult=Invoke-WindowsPowerShell ('-File "'+$taskScript+'" -PlanOnly')
 Test-ExportCheck ($taskResult.ExitCode -ne 0 -and $taskResult.Output.Contains('PublicOrigin must be')) 'Default root with spaced package path reaches the correct settings validation'
 $taskWrapper=Join-Path $taskServer '2-Export-Player-Config.cmd'
 [IO.File]::Copy((Join-Path $taskWorkspace 'deliverables\Nage9-Player-Registration-v1\Server\2-Export-Player-Config.cmd'),$taskWrapper)
 $taskResult=Invoke-ExportWrapper $taskWrapper
 Test-ExportCheck ($taskResult.ExitCode -ne 0 -and $taskResult.Output.Contains('PublicOrigin must be')) 'Actual CMD wrapper uses its own Server root from an unrelatedCWD and returns exporter failure'
 $taskCanonical=Join-Path $taskWork 'Canonical Server Layout';[IO.Directory]::CreateDirectory($taskCanonical)|Out-Null
 $taskCanonicalScript=Join-Path $taskCanonical 'Export-Player-Config.ps1';[IO.File]::Copy($taskSource,$taskCanonicalScript)
 Write-FixtureConfig $taskCanonical 'http://invalid-canonical-origin.example'
 $taskResult=Invoke-WindowsPowerShell ('-File "'+$taskCanonicalScript+'" -PlanOnly')
 Test-ExportCheck ($taskResult.ExitCode -ne 0 -and $taskResult.Output.Contains('PublicOrigin must be')) 'Canonical direct-in-Server source layout resolves its own settings too'
 Write-FixtureConfig $taskExplicit 'https://140.99.98.145:8443' 'not-a-thumbprint'
 $taskResult=Invoke-WindowsPowerShell ('-File "'+$taskScript+'" -WebRoot "'+$taskExplicit+'" -PlanOnly')
 Test-ExportCheck ($taskResult.ExitCode -ne 0 -and $taskResult.Output.Contains('Expected the website certificate')) 'Explicit WebRoot still selects its own settings independently of script location/CWD'
 Test-ExportCheck (-not(Test-Path -LiteralPath (Join-Path $taskServer 'Player-Config'))) 'Rejected/default PlanOnly attempts produce no output directory'
 # Relative -WebRoot must resolve against the PowerShell location ($PWD), which differs from the process CWD after Set-Location.
 $taskResult=Invoke-WindowsPowerShell ('-Command "Set-Location -LiteralPath '''+$taskWork+'''; & '''+$taskScript+''' -WebRoot ''Explicit Web Root'' -PlanOnly"')
 Test-ExportCheck ($taskResult.ExitCode -ne 0 -and $taskResult.Output.Contains('Expected the website certificate')) 'Relative WebRoot resolves against PowerShell location, not the process working directory'

 # Reuse one public, currently valid Windows root certificate as a fixture.
 # The actual exporter still executes as a file; only its Get-Item certificate
 # provider lookup is mocked in the child harness. No certificate store changes.
 $taskNow=[DateTime]::UtcNow
 $taskPublic=@(Get-ChildItem Cert:\LocalMachine\Root | Where-Object {$_.NotBefore.ToUniversalTime() -lt $taskNow -and $_.NotAfter.ToUniversalTime() -gt $taskNow} | Select-Object -First 1)[0]
 if(-not $taskPublic){throw 'No currently valid public Windows root certificate is available for the isolated fixture'}
 $taskCertFile=Join-Path $taskWork 'public-fixture.cer'
 [IO.File]::WriteAllBytes($taskCertFile,$taskPublic.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
 Write-FixtureConfig $taskServer 'https://140.99.98.145:8443' $taskPublic.Thumbprint
 $taskHarness=Join-Path $taskWork 'Invoke Export With Public Cert.ps1'
 $taskHarnessText=@'
param([switch]$PlanOnly)
$ErrorActionPreference='Stop'
function global:Get-Item {
 param([string]$LiteralPath,[string]$ErrorAction)
 if($LiteralPath -ne 'Cert:\LocalMachine\My\__THUMB__'){throw 'Unexpected certificate lookup'}
 New-Object Security.Cryptography.X509Certificates.X509Certificate2('__CERT__')
}
& '__SCRIPT__' -PlanOnly:$PlanOnly
'@
 $taskHarnessText=$taskHarnessText.Replace('__THUMB__',$taskPublic.Thumbprint).Replace('__CERT__',$taskCertFile.Replace("'","''")).Replace('__SCRIPT__',$taskScript.Replace("'","''"))
 [IO.File]::WriteAllText($taskHarness,$taskHarnessText,(New-Object Text.UTF8Encoding($true)))
 $taskResult=Invoke-WindowsPowerShell ('-File "'+$taskHarness+'" -PlanOnly')
 Test-ExportCheck ($taskResult.ExitCode -eq 0) 'Full default-root PlanOnly executes successfully with a public certificate fixture'
 $taskPlan=$taskResult.Output|ConvertFrom-Json
 Test-ExportCheck ($taskPlan.OutputFolder -eq (Join-Path $taskServer 'Player-Config') -and $taskPlan.RegistrationEndpoint -eq 'https://140.99.98.145:8443' -and $taskPlan.GatewayEndpoint -eq 'https://140.99.98.145:8444') 'Default positive plan resolves both correct endpoints and the Server Player-Config output'
 Test-ExportCheck (-not(Test-Path -LiteralPath $taskPlan.OutputFolder)) 'Successful PlanOnly remains read-only'
 $taskResult=Invoke-WindowsPowerShell ('-File "'+$taskHarness+'"')
 Test-ExportCheck ($taskResult.ExitCode -eq 0 -and $taskResult.Output.Contains('Exported public player settings')) 'Actual default-root export writes public configs in Windows PowerShell5.1'
 $taskRegister=Get-Content -LiteralPath (Join-Path $taskPlan.OutputFolder 'Nage9-Register.json') -Raw -Encoding UTF8|ConvertFrom-Json
 $taskOffline=Get-Content -LiteralPath (Join-Path $taskPlan.OutputFolder 'Nage9-Offline-Shop.json') -Raw -Encoding UTF8|ConvertFrom-Json
 Test-ExportCheck ($taskRegister.Endpoint -eq 'https://140.99.98.145:8443' -and $taskOffline.GatewayUrl -eq 'https://140.99.98.145:8444' -and $taskOffline.LocalPort -eq 17001) 'Exported JSON contains correct registration/gateway/local relay endpoints'
 $taskSha=[Security.Cryptography.SHA256]::Create()
 try{$taskExpectedPin=([BitConverter]::ToString($taskSha.ComputeHash($taskPublic.RawData))).Replace('-','').ToLowerInvariant()}finally{$taskSha.Dispose()}
 Test-ExportCheck ($taskRegister.CertificateSha256 -eq $taskExpectedPin -and $taskOffline.CertificateSha256 -eq $taskExpectedPin) 'Both public configs pin the exact certificate SHA256'
 $taskJsonText=(Get-Content -LiteralPath (Join-Path $taskPlan.OutputFolder 'Nage9-Register.json') -Raw)+(Get-Content -LiteralPath (Join-Path $taskPlan.OutputFolder 'Nage9-Offline-Shop.json') -Raw)
 Test-ExportCheck (-not $taskJsonText.Contains('SYNTHETIC-PRIVATE-SENTINEL') -and -not $taskJsonText.Contains('SqlServer') -and -not $taskJsonText.Contains('Password')) 'Server-only config values are not exported to player JSON'
 Test-ExportCheck ((Get-ChildItem -LiteralPath $taskPlan.OutputFolder -File).Count -eq 4 -and -not(Get-ChildItem -LiteralPath $taskPlan.OutputFolder -File -Filter '*.pfx')) 'Only the two JSON files, public CER and README are emitted'
 $taskReport=[ordered]@{status='PASS';checks=$taskChecks.Count;passed=$taskChecks;host=$taskVersion.Output.Trim();certificateLookupMocked=$true;publicRootCertificateReadOnly=$true;certificateStoreChanged=$false;privateKeyExported=$false;sqlOpened=$false;serviceChanged=$false;actualWindowsServer2019Tested=$false}
 $taskReport|ConvertTo-Json -Depth 6|Set-Content -LiteralPath (Join-Path $taskWorkspace '.staging\nage-register-export-default-qa.json') -Encoding UTF8
 $taskReport|ConvertTo-Json -Depth 6
}finally{
 $taskAbsolute=[IO.Path]::GetFullPath($taskWork);$taskStaging=[IO.Path]::GetFullPath((Join-Path $taskWorkspace '.staging'))+'\'
 if(-not $taskAbsolute.StartsWith($taskStaging,[StringComparison]::OrdinalIgnoreCase) -or (Split-Path $taskAbsolute -Leaf) -notlike 'export-default-qa-*'){throw 'Invalid owned QA cleanup target'}
 if(Test-Path -LiteralPath $taskAbsolute){Remove-Item -LiteralPath $taskAbsolute -Recurse -Force}
}
