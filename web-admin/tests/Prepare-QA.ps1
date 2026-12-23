$ErrorActionPreference='Stop'
$root=Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
. "$root\deliverables\Nage9-VM-192.168.1.13\Server\Setup-Scripts\Nage.Common.ps1"
$work=Join-Path $root ('.staging\web-qa-'+[guid]::NewGuid().ToString('N'))
[void](New-Item -ItemType Directory -Path $work)
& icacls.exe $work /grant '*S-1-5-20:(OI)(CI)(M)' | Out-Null
if($LASTEXITCODE){throw 'QA folder access failed'}
$tag=[guid]::NewGuid().ToString('N').Substring(0,8)
$names=@{NAGE="CodexWebTest_Game_$tag";NageMember="CodexWebTest_Member_$tag";Admin="CodexWebTest_Admin_$tag"}
$cn=Open-NageSql '.\SQLEXPRESS'
try {
 foreach($original in @('NAGE','NageMember')){
  $temp=$names[$original];$backup=ConvertTo-NageSqlLiteral "$root\deliverables\Nage9-VM-192.168.1.13\Server\backups-sql2005\${original}_SQL2005.bak"
  $files=Get-NageSqlTable $cn "RESTORE FILELISTONLY FROM DISK=$backup"
  $moves=foreach($r in $files.Rows){$ext=if($r.Type -eq 'D'){'mdf'}else{'ldf'};'MOVE '+(ConvertTo-NageSqlLiteral $r.LogicalName)+' TO '+(ConvertTo-NageSqlLiteral (Join-Path $work ($temp+'.'+$ext)))}
  Invoke-NageSql $cn ("RESTORE DATABASE [$temp] FROM DISK=$backup WITH "+($moves -join ', ')+',CHECKSUM,RECOVERY;')
 }
 $admin=$names.Admin
 Invoke-NageSql $cn "CREATE DATABASE [$admin] ON (NAME=N'$admin',FILENAME=N'$work\$admin.mdf',SIZE=8MB) LOG ON(NAME=N'${admin}_log',FILENAME=N'$work\$admin.ldf',SIZE=2MB);"
 $schema=Get-Content "$PSScriptRoot\..\sql\AdminSchema.sql" -Raw
 Invoke-NageSql $cn ("USE [$admin];"+$schema)
 # ContentBackups is required by Grant-AppPermissions.sql (Prepare-Permissions.ps1) and the content editor.
 $contentSchema=Get-Content "$PSScriptRoot\..\sql\ContentSchema.sql" -Raw
 Invoke-NageSql $cn ("USE [$admin];"+$contentSchema)
 $shopSchema=Get-Content "$PSScriptRoot\..\sql\ShopSchema.sql" -Raw -Encoding UTF8
 Invoke-NageSql $cn ("USE [$admin];"+$shopSchema)
 $game=$names.NAGE;$member=$names.NageMember
 $cols=Get-NageSqlTable $cn "USE [$game];SELECT name FROM sys.columns WHERE object_id=OBJECT_ID('dbo.CharInfo') AND is_identity=0 ORDER BY column_id;"
 $fields=@();$values=@()
 foreach($r in $cols.Rows){$name=[string]$r.name;$fields+='['+$name+']';$values+=switch($name){'charPropID'{'900004'};'charName'{"'WebQA'"};'used'{'1'};'Lv'{'10'};'Exp'{'1000'};'money'{'100'};'bankmoney'{'200'};'glogin'{"DATEADD(minute,-20,GETDATE())"};'glogout'{"DATEADD(minute,-5,GETDATE())"};default{'['+$name+']'}}}
 Invoke-NageSql $cn ("INSERT [$game].dbo.CharInfo("+($fields -join ',')+") SELECT TOP 1 "+($values -join ',')+" FROM [$game].dbo.CharInfo;")
 $sample=Get-NageSqlTable $cn "SELECT MIN(mpropid) AS MinGM,MAX(mpropid) AS MaxGM,COUNT(*) AS TotalGM FROM [$game].dbo.manage"
 $config=@{SqlServer='.\SQLEXPRESS';GameDatabase=$game;MemberDatabase=$member;AdminDatabase=$admin;ServerRoot=(Join-Path $work 'NoGameServer');ListenUrl='http://127.0.0.1:18090';PublicOrigin='http://127.0.0.1:18090';EncryptSql=$false;Testing=$true;TestGameState='stopped'}
 $config | ConvertTo-Json | Set-Content (Join-Path $work 'settings.json') -Encoding UTF8
 $state=@{Work=$work;Settings=(Join-Path $work 'settings.json');Databases=$names;FixtureCharacter=900004}
 $state | ConvertTo-Json -Depth 4 | Set-Content "$root\.staging\web-qa-state.json" -Encoding UTF8
 Write-Output ('GM reference ID range: '+$sample.Rows[0].MinGM+'..'+$sample.Rows[0].MaxGM+'; count='+$sample.Rows[0].TotalGM)
 Write-Output ('QA settings: '+$state.Settings)
}finally{$cn.Close()}
