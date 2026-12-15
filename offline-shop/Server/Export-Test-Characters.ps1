[CmdletBinding()]
param(
 [Parameter(Mandatory=$true)][ValidateRange(1,2147483647)][int]$SellerCharId,
 [Parameter(Mandatory=$true)][ValidateRange(1,2147483647)][int]$BuyerCharId,
 [string]$SqlServer='.\NAGE',
 [ValidateSet('before','after')][string]$Label='before',
 [string]$OutputFolder=''
)
$ErrorActionPreference='Stop'
if($SellerCharId -eq $BuyerCharId){throw 'Use two different TEST characters.'}
if($SqlServer -ine '.\NAGE' -and $SqlServer -ine ($env:COMPUTERNAME+'\NAGE')){throw 'Run on the game SQL host using the local NAGE instance.'}
if(-not $OutputFolder){$OutputFolder=Join-Path ([Environment]::GetFolderPath('Desktop')) 'Nage9-Offline-Shop-Test'}
function Get-InventorySnapshot {
 param([byte[]]$Data)
 if($null -eq $Data -or $Data.Length -eq 0 -or $Data.Length%60 -ne 0){throw 'Packed inventory length does not match the verified60-byte item format.'}
 $taskHash=[Security.Cryptography.SHA256]::Create()
 try{$taskDigest=([BitConverter]::ToString($taskHash.ComputeHash($Data))).Replace('-','').ToLowerInvariant()}finally{$taskHash.Dispose()}
 $taskItems=@(for($taskOffset=0;$taskOffset -lt $Data.Length;$taskOffset+=60){
  $taskItemId=[BitConverter]::ToUInt16($Data,$taskOffset)
  if($taskItemId -ne 0){[pscustomobject]@{Slot=1+($taskOffset/60);ItemId=$taskItemId;Serial=([BitConverter]::ToUInt32($Data,$taskOffset+2)).ToString([Globalization.CultureInfo]::InvariantCulture);Count=[BitConverter]::ToUInt16($Data,$taskOffset+56)}}
 })
 [pscustomobject]@{Bytes=$Data.Length;Sha256=$taskDigest;Items=$taskItems}
}
$taskBuilder=New-Object Data.SqlClient.SqlConnectionStringBuilder
$taskBuilder.DataSource=$SqlServer;$taskBuilder.InitialCatalog='NAGE';$taskBuilder.IntegratedSecurity=$true;$taskBuilder.ConnectTimeout=8;$taskBuilder.ApplicationName='Nage9 OfflineShop read-only test snapshot'
$taskConnection=New-Object Data.SqlClient.SqlConnection($taskBuilder.ConnectionString)
try{
 $taskConnection.Open();$taskCheck=$taskConnection.CreateCommand();$taskCheck.CommandText="SELECT CONVERT(varchar(40),SERVERPROPERTY('ProductVersion')),CONVERT(nvarchar(128),SERVERPROPERTY('InstanceName'))"
 $taskReader=$taskCheck.ExecuteReader()
 try{[void]$taskReader.Read();$taskVersion=[version]$taskReader.GetString(0);if($taskReader.GetString(1) -ine 'NAGE' -or $taskVersion.Major -ne 12 -or $taskVersion -lt [version]'12.0.6024.0'){throw 'The local NAGE SQL2014SP3 instance is required.'}}finally{$taskReader.Dispose();$taskCheck.Dispose()}
 $taskQuery=$taskConnection.CreateCommand();$taskQuery.CommandTimeout=15
 $taskQuery.CommandText='SELECT charPropID,charName,money,bankmoney,glogin,glogout,iitem_,titem_ FROM dbo.CharInfo WHERE charPropID IN(@seller,@buyer) ORDER BY charPropID'
 [void]$taskQuery.Parameters.Add('@seller',[Data.SqlDbType]::Int);$taskQuery.Parameters['@seller'].Value=$SellerCharId
 [void]$taskQuery.Parameters.Add('@buyer',[Data.SqlDbType]::Int);$taskQuery.Parameters['@buyer'].Value=$BuyerCharId
 $taskReader=$taskQuery.ExecuteReader();$taskRows=@()
 try{while($taskReader.Read()){
  $taskRows += [pscustomobject]@{CharacterId=[int]$taskReader['charPropID'];Name=([string]$taskReader['charName']).TrimEnd();Money=[Convert]::ToString($taskReader['money'],[Globalization.CultureInfo]::InvariantCulture);BankMoney=[Convert]::ToString($taskReader['bankmoney'],[Globalization.CultureInfo]::InvariantCulture);SqlLoginTime=([DateTime]$taskReader['glogin']).ToString('yyyy-MM-dd HH:mm:ss',[Globalization.CultureInfo]::InvariantCulture);SqlLogoutTime=([DateTime]$taskReader['glogout']).ToString('yyyy-MM-dd HH:mm:ss',[Globalization.CultureInfo]::InvariantCulture);Inventory=Get-InventorySnapshot ([byte[]]$taskReader['iitem_']);Warehouse=Get-InventorySnapshot ([byte[]]$taskReader['titem_'])}
 }}finally{$taskReader.Dispose();$taskQuery.Dispose()}
 if($taskRows.Count -ne 2){throw 'Both TEST character IDs must exist uniquely.'}
 New-Item -ItemType Directory -Path $OutputFolder -Force | Out-Null
 $taskFile=Join-Path $OutputFolder ('offline-shop-'+$Label+'-'+[DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss',[Globalization.CultureInfo]::InvariantCulture)+'-'+[guid]::NewGuid().ToString('N').Substring(0,6)+'.json')
 [pscustomobject]@{Format='Nage9.OfflineShop.TestSnapshot.v1';Label=$Label;CapturedUtc=[DateTime]::UtcNow.ToString('O');SellerCharacter=$SellerCharId;BuyerCharacter=$BuyerCharId;ReadOnly=$true;SqlValuesMayLagUntilNativeSave=$true;NoPasswordsIncluded=$true;Characters=$taskRows} | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $taskFile -Encoding UTF8
 Write-Output ('Read-only TEST-character snapshot: '+$taskFile)
 Write-Output 'SQL snapshots may lag native memory. Compare after both test characters finish normal logout/save. This script does not declare a trade successful.'
}finally{$taskConnection.Dispose()}
