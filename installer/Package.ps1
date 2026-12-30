# Packs the build folder into BattRing.msi, using only tools that Windows includes.
# Per user, no administrator rights. It installs, starts BattRing, and replaces any earlier version.
param([Parameter(Mandatory)][version]$Version,[Parameter(Mandatory)][string]$Folder)
$ErrorActionPreference='Stop'
$engine=$db=$helper=$stream=$sum=$null
Push-Location $Folder
try {
$dest=Join-Path $Folder 'BattRing.msi'
$upgrade='{25B2E15C-F496-4C06-9587-9B023A7B2581}'   # Never change this. It is how a new version finds the old one.
$component='{8DB95999-68DA-4AFA-88AF-BAB3BFB0176B}'
$product,$package=1..2|ForEach-Object{[guid]::NewGuid().ToString('B').ToUpperInvariant()}
Copy-Item (Join-Path $PSScriptRoot '..\LICENSE') LICENSE.txt
# Key, short name, name. The keys match the names inside the cabinet.
$files=@(@('AppExe','BATTRING.EXE','BattRing.exe'),@('PanelDll','BRPANEL.DLL','BattRingPanel.dll'),@('LicenseText','LICENSE.TXT','LICENSE.txt'))
$cab='BattRing.cab'
@('.OPTION EXPLICIT','.Set Cabinet=ON','.Set Compress=ON','.Set CompressionType=LZX','.Set CompressionMemory=21',"`.Set CabinetNameTemplate=$cab",
 '.Set DiskDirectoryTemplate=.','.Set MaxDiskSize=0','.Set RptFileName=nul','.Set InfFileName=nul')+
 ($files|ForEach-Object{"`"$($_[2])`" $($_[0])"})|Set-Content BattRing.ddf -Encoding Ascii
& "$env:WINDIR\System32\makecab.exe" /F BattRing.ddf | Out-Null
if($LASTEXITCODE -or !(Test-Path -LiteralPath $cab)){throw 'The cabinet could not be created'}
$engine=New-Object -ComObject WindowsInstaller.Installer
function Invoke-InstallerMethod([object]$obj,[string]$method,[object[]]$parameters=@()){
 $obj.GetType().InvokeMember($method,[Reflection.BindingFlags]::InvokeMethod,$null,$obj,$parameters)
}
function Set-InstallerProperty([object]$obj,[string]$prop,[int]$key,$value){
 $null=$obj.GetType().InvokeMember($prop,[Reflection.BindingFlags]::SetProperty,$null,$obj,@($key,$value))
}
$db=Invoke-InstallerMethod $engine OpenDatabase @([string]$dest,[int]3)
function Invoke-MsiSql([string]$query,$record=$null){
 $view=$null
 $query=$query.Replace('~',[char]96)
 try{
   $view=Invoke-InstallerMethod $db OpenView @($query)
   if($null -eq $record){$null=Invoke-InstallerMethod $view Execute}
   else{$null=Invoke-InstallerMethod $view Execute @($record)}
   $null=Invoke-InstallerMethod $view Close
 }catch{throw "Failed SQL $query. $($_.Exception.Message)"}
 finally{if($null -ne $view){$null=[Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)}}
}
$tables=@{}
function New-Table([string]$table,[string]$keys,[string]$columns){
 $names=@()
 $defs=foreach($col in $columns.Split(',')){
    $bits=$col.Trim().Split(' ',2)
    $names+="~$($bits[0])~"
    "~$($bits[0])~ $($bits[1])"
 }
 $tables[$table]=$names
 $primary=($keys.Split(',')|ForEach-Object{"~$_~"}) -join ','
 Invoke-MsiSql "CREATE TABLE ~$table~ ($($defs -join ',') PRIMARY KEY $primary)"
}
function Add-Row([string]$table,[object[]]$values){
 $names=$tables[$table]
 if($values.Count -ne $names.Count){throw "Bad $table column count $($values.Count)"}
 $record=Invoke-InstallerMethod $engine CreateRecord @([int]$values.Count)
 for($i=0;$i -lt $values.Count;++$i){
    $val=$values[$i]
    if($null -eq $val){continue}
    if($val -is [int]){Set-InstallerProperty $record IntegerData ($i+1) $val}
    else{Set-InstallerProperty $record StringData ($i+1) ([string]$val)}
 }
 $marks=(@('?')*$names.Count)-join ','
 Invoke-MsiSql "INSERT INTO ~$table~ ($($names -join ',')) VALUES ($marks)" $record
}
New-Table Property Property 'Property CHAR(72) NOT NULL,Value CHAR(0) NOT NULL LOCALIZABLE'
New-Table Directory Directory 'Directory CHAR(72) NOT NULL,Directory_Parent CHAR(72),DefaultDir CHAR(255) NOT NULL LOCALIZABLE'
New-Table Component Component 'Component CHAR(72) NOT NULL,ComponentId CHAR(38),Directory_ CHAR(72) NOT NULL,Attributes SHORT NOT NULL,Condition CHAR(255),KeyPath CHAR(72)'
New-Table Feature Feature 'Feature CHAR(38) NOT NULL,Feature_Parent CHAR(38),Title CHAR(64) LOCALIZABLE,Description CHAR(255) LOCALIZABLE,Display SHORT,Level SHORT NOT NULL,Directory_ CHAR(72),Attributes SHORT NOT NULL'
New-Table FeatureComponents 'Feature_,Component_' 'Feature_ CHAR(38) NOT NULL,Component_ CHAR(72) NOT NULL'
New-Table File File 'File CHAR(72) NOT NULL,Component_ CHAR(72) NOT NULL,FileName CHAR(255) NOT NULL LOCALIZABLE,FileSize LONG NOT NULL,Version CHAR(72),Language CHAR(20),Attributes SHORT,Sequence SHORT NOT NULL'
New-Table Shortcut Shortcut 'Shortcut CHAR(72) NOT NULL,Directory_ CHAR(72) NOT NULL,Name CHAR(128) NOT NULL LOCALIZABLE,Component_ CHAR(72) NOT NULL,Target CHAR(72) NOT NULL,Arguments CHAR(255),Description CHAR(255) LOCALIZABLE,Hotkey SHORT,Icon_ CHAR(72),IconIndex SHORT,ShowCmd SHORT,WkDir CHAR(72)'
New-Table Media DiskId 'DiskId SHORT NOT NULL,LastSequence SHORT NOT NULL,DiskPrompt CHAR(64) LOCALIZABLE,Cabinet CHAR(255),VolumeLabel CHAR(32),Source CHAR(72)'
New-Table Registry Registry 'Registry CHAR(72) NOT NULL,Root SHORT NOT NULL,Key CHAR(255) NOT NULL LOCALIZABLE,Name CHAR(255) LOCALIZABLE,Value CHAR(0) LOCALIZABLE,Component_ CHAR(72) NOT NULL'
New-Table Upgrade 'UpgradeCode,VersionMin,VersionMax,Language,Attributes' 'UpgradeCode CHAR(38) NOT NULL,VersionMin CHAR(20),VersionMax CHAR(20),Language CHAR(255),Attributes LONG NOT NULL,Remove CHAR(255),ActionProperty CHAR(72) NOT NULL'
New-Table LaunchCondition Condition 'Condition CHAR(255) NOT NULL,Description CHAR(255) NOT NULL LOCALIZABLE'
New-Table Binary Name 'Name CHAR(72) NOT NULL,Data OBJECT NOT NULL'
New-Table CustomAction Action 'Action CHAR(72) NOT NULL,Type SHORT NOT NULL,Source CHAR(72),Target CHAR(255),ExtendedType LONG'
foreach($sequence in 'InstallExecuteSequence','InstallUISequence','AdminExecuteSequence','AdminUISequence'){
 New-Table $sequence Action 'Action CHAR(72) NOT NULL,Condition CHAR(255),Sequence SHORT'
}
$properties=[ordered]@{
 ProductCode=$product;UpgradeCode=$upgrade;ProductVersion="$Version";ProductLanguage='1033'
 ProductName='BattRing';Manufacturer='w2v9'
 ARPCOMMENTS='Wireless batteries on the taskbar and in Quick Settings.'
 ARPNOMODIFY='1';INSTALLLEVEL='1';SecureCustomProperties='OLDERVERSION;NEWERVERSION'
}
foreach($p in $properties.GetEnumerator()){Add-Row Property @($p.Key,$p.Value)}
Add-Row Directory @('TARGETDIR',$null,'SourceDir')
Add-Row Directory @('LocalAppDataFolder','TARGETDIR','.')
Add-Row Directory @('Programs','LocalAppDataFolder','Programs')
Add-Row Directory @('AppFolder','Programs','BattRing')
Add-Row Directory @('ProgramMenuFolder','TARGETDIR','.')
Add-Row Component @('BattRing',$component,'AppFolder',260,$null,'InstallPath')
Add-Row Feature @('BattRing',$null,'BattRing','Wireless batteries on the taskbar and in Quick Settings',1,1,$null,0)
Add-Row FeatureComponents @('BattRing','BattRing')
$sequence=0
foreach($f in $files){
 $item=Get-Item $f[2]; $number=if($item.VersionInfo.FileVersion){$item.VersionInfo.FileVersion}
 if($item.Name -notlike '*.txt' -and $number -ne "$Version.0"){throw "$($item.Name) has version '$number'"}
 Add-Row File @($f[0],'BattRing',"$($f[1])|$($f[2])",[int]$item.Length,$number,$(if($number){'1033'}),16384,(++$sequence))
}
Add-Row Registry @('InstallPath',1,'Software\BattRing\Settings','InstallPath','[#AppExe]','BattRing')
Add-Row Shortcut @('StartMenu','ProgramMenuFolder','BattRing','BattRing','[#AppExe]',$null,'Wireless batteries',$null,$null,$null,$null,'AppFolder')
Add-Row Media @(1,$files.Count,$null,"#$cab",$null,$null)
# 768 includes the same version, so a rebuild also replaces itself.
Add-Row Upgrade @($upgrade,'0.0.0',"$Version",$null,768,$null,'OLDERVERSION')
Add-Row Upgrade @($upgrade,"$Version",$null,$null,2,$null,'NEWERVERSION')
Add-Row LaunchCondition @('Installed OR (VersionNT64 AND NOT NEWERVERSION)','BattRing needs 64-bit Windows 11. If a newer BattRing is installed, uninstall it first.')
Add-Row LaunchCondition @('NOT ALLUSERS','BattRing installs for one user only.')
# 66 runs the program stored in this installer and carries on if it fails. 210 starts the installed one without waiting.
Add-Row CustomAction @('CloseBattRing',66,'BattRing','--quit',$null)
Add-Row CustomAction @('RemoveTraces',66,'BattRing','--uninstall',$null)
Add-Row CustomAction @('StartBattRing',210,'AppExe','',$null)
function Add-Sequence([string]$table,[string]$list){
 foreach($item in $list.Trim().Split(' ',[StringSplitOptions]::RemoveEmptyEntries)){
    $a=$item.Split(':',2)
    Add-Row $table @($a[0],$null,[int]$a[1])
 }
}
$cost='CostInitialize:800 FileCost:900 CostFinalize:1000'
Add-Sequence InstallUISequence "FindRelatedProducts:25 LaunchConditions:100 ValidateProductID:700 $cost ExecuteAction:1300"
Add-Sequence InstallExecuteSequence "FindRelatedProducts:25 LaunchConditions:100 ValidateProductID:700 $cost MigrateFeatureStates:1200 InstallValidate:1400 InstallInitialize:1500 ProcessComponents:1600 UnpublishFeatures:1800 RemoveRegistryValues:2600 RemoveShortcuts:3200 RemoveFiles:3500 InstallFiles:4000 CreateShortcuts:4500 WriteRegistryValues:5000 RegisterUser:6000 RegisterProduct:6100 PublishFeatures:6300 PublishProduct:6400 InstallFinalize:6600"
Add-Row InstallExecuteSequence @('CloseBattRing',$null,1310)
Add-Row InstallExecuteSequence @('RemoveTraces','REMOVE="ALL" AND NOT UPGRADINGPRODUCTCODE',1320)
Add-Row InstallExecuteSequence @('RemoveExistingProducts','OLDERVERSION',1510)
Add-Row InstallExecuteSequence @('StartBattRing','NOT REMOVE',6700)
Add-Sequence AdminUISequence "$cost ExecuteAction:1300"
Add-Sequence AdminExecuteSequence "$cost InstallValidate:1400 InstallInitialize:1500 InstallAdminPackage:3900 InstallFiles:4000 InstallFinalize:6600"
$helper=Invoke-InstallerMethod $engine CreateRecord @(2)
Set-InstallerProperty $helper StringData 1 'BattRing'
$null=Invoke-InstallerMethod $helper SetStream @(2,[string](Join-Path $Folder 'BattRing.exe'))
Invoke-MsiSql 'INSERT INTO ~Binary~ (~Name~,~Data~) VALUES (?,?)' $helper
$stream=Invoke-InstallerMethod $engine CreateRecord @(2)
Set-InstallerProperty $stream StringData 1 $cab
$null=Invoke-InstallerMethod $stream SetStream @(2,[string](Join-Path $Folder $cab))
Invoke-MsiSql 'INSERT INTO ~_Streams~ (~Name~,~Data~) VALUES (?,?)' $stream
$sum=$db.GetType().InvokeMember('SummaryInformation',[Reflection.BindingFlags]::GetProperty,$null,$db,@(15))
$fields=@{1=[int]1252;2='Installation Database';3='BattRing';4='w2v9';5='Installer,MSI';7='x64;1033';9=$package;14=500;15=10;18='Windows Installer';19=2}
foreach($p in $fields.GetEnumerator()){Set-InstallerProperty $sum Property $p.Key $p.Value}
$null=Invoke-InstallerMethod $sum Persist
$null=Invoke-InstallerMethod $db Commit
Remove-Item $cab,BattRing.ddf,LICENSE.txt -ErrorAction SilentlyContinue
"Created $dest"
} finally {
 foreach($obj in @($sum,$stream,$helper,$db,$engine)){
    if($null -ne $obj){$null=[Runtime.InteropServices.Marshal]::FinalReleaseComObject($obj)}
 }
 Pop-Location
}
