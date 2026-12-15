$ErrorActionPreference='Stop'
$taskChecks=New-Object Collections.Generic.List[string]
function Test-Check([bool]$Condition,[string]$Message){if(-not $Condition){throw $Message};$taskChecks.Add($Message)}
$taskTokens=$null;$taskErrors=$null
foreach($taskName in @('Manage-Gateway.ps1','Export-Test-Characters.ps1')){
 $taskAst=[Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot $taskName),[ref]$taskTokens,[ref]$taskErrors)
 Test-Check ($taskErrors.Count -eq 0) ('PowerShell syntax valid: '+$taskName)
 if($taskName -eq 'Manage-Gateway.ps1'){$taskListenerFunction=$taskAst.Find({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Get-PlayerListener'},$true)}
 else{$taskInventoryFunction=$taskAst.Find({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Get-InventorySnapshot'},$true)}
}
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
 [pscustomobject]@{status='PASS';checks=$taskChecks.Count;passed=$taskChecks;ServiceInstalled=$false;FirewallModified=$false;SqlOpened=$false;NativeGameExecuted=$false}|ConvertTo-Json -Depth 4
}finally{
 $taskAbsolute=[IO.Path]::GetFullPath($taskArea);$taskTemp=[IO.Path]::GetFullPath([IO.Path]::GetTempPath())
 if(-not $taskAbsolute.StartsWith($taskTemp,[StringComparison]::OrdinalIgnoreCase) -or (Split-Path $taskAbsolute -Leaf) -notlike 'Nage9-Offline-Deploy-QA-*'){throw 'Invalid QA cleanup target'}
 Remove-Item -LiteralPath $taskAbsolute -Recurse -Force
}
