param([string]$InstanceName='NAGE')
$ErrorActionPreference='Stop'
if($InstanceName -notmatch '^[A-Za-z][A-Za-z0-9_]{0,30}$'){throw 'Invalid instance name'}
Write-Output ('Computer: '+$env:COMPUTERNAME)
Write-Output ('SQL instance: .\'+$InstanceName)
Write-Output 'READ ONLY: no service, network, firewall or SQL settings are changed.'
$found=$false
foreach($view in @([Microsoft.Win32.RegistryView]::Registry64,[Microsoft.Win32.RegistryView]::Registry32)){
 $base=[Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine,$view)
 try{
  $names=$base.OpenSubKey('SOFTWARE\Microsoft\Microsoft SQL Server\Instance Names\SQL')
  if(!$names){continue}
  try{$instanceId=[string]$names.GetValue($InstanceName)}finally{$names.Dispose()}
  if(!$instanceId){continue}
  $tcp=$base.OpenSubKey(('SOFTWARE\Microsoft\Microsoft SQL Server\'+$instanceId+'\MSSQLServer\SuperSocketNetLib\Tcp'))
  if(!$tcp){continue}
  try{
   $found=$true
   Write-Output ('Registry view: '+$view+'; instance ID: '+$instanceId+'; TCP Enabled: '+$tcp.GetValue('Enabled'))
   foreach($sub in $tcp.GetSubKeyNames()){
    $ip=$tcp.OpenSubKey($sub)
    try{
     $static=[string]$ip.GetValue('TcpPort');$dynamic=[string]$ip.GetValue('TcpDynamicPorts')
     if($sub -eq 'IPAll' -or $static -or $dynamic){Write-Output ('  '+$sub+' address='+$ip.GetValue('IpAddress')+' enabled='+$ip.GetValue('Enabled')+' static='+$static+' dynamic='+$dynamic)}
    }finally{$ip.Dispose()}
   }
  }finally{$tcp.Dispose()}
 }finally{$base.Dispose()}
}
if(!$found){Write-Output 'Instance registry not found. Run this file on the real SQL server.'}
try{
 $serviceName=if($InstanceName -eq 'MSSQLSERVER'){'MSSQLSERVER'}else{'MSSQL$'+$InstanceName}
 $service=Get-CimInstance Win32_Service -Filter ("Name='"+$serviceName+"'")
 if($service -and $service.ProcessId -gt 0){
  Write-Output ('Service: '+$service.Name+'; state='+$service.State)
  $ports=@(Get-NetTCPConnection -State Listen -ErrorAction Stop | Where-Object {$_.OwningProcess -eq $service.ProcessId} | Select-Object -ExpandProperty LocalPort -Unique)
  Write-Output ('Active TCP listener ports for SQL process: '+($ports -join ', '))
  if(!$ports.Count){Write-Output 'No TCP listener found. The instance may currently use only Shared Memory / Named Pipes.'}
 }else{Write-Output 'SQL service is not running or not found.'}
}catch{Write-Output ('Could not read active TCP listeners: '+$_.Exception.Message)}
Write-Output 'Match the active port against the TCP settings above. Multiple ports may include the SQL administrative connection.'
Write-Output 'GMToolConfig defaults to port 1290 as supplied by the administrator. Use Test SQL to verify. Web port 8443 is separate.'
