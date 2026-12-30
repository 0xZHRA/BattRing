# Tests and builds BattRing, then packs it into one installer. Everything lands in the build folder.
#   .\Build.ps1                   downloads the compiler into the compiler folder the first time (about 150 MB)
#   -Compiler <folder>            uses another one, with bin\clang++.exe in it
#   -Certificate <thumbprint>     also signs everything with a code signing certificate from your certificate store
param([string]$Compiler="$PSScriptRoot\compiler",[version]$Version='3.0.1',[string]$Certificate)
$ErrorActionPreference='Stop'
if(!(Test-Path "$Compiler\bin\clang++.exe")){& "$PSScriptRoot\tools\Get-Compiler.ps1" -Folder $Compiler}
$src=Join-Path $PSScriptRoot 'src'
$out=Join-Path $PSScriptRoot 'build'
$clang=Join-Path (Resolve-Path $Compiler).Path 'bin\clang++.exe'
$null=New-Item -ItemType Directory -Force $out

$flags=@('-std=c++23','-O2','-target','x86_64-w64-mingw32','-static',"-I$src",'-DUNICODE','-D_UNICODE','-D_WIN32_WINNT=0x0A00','-DWINVER=0x0A00',
 '-DNTDDI_VERSION=0x0A000008','-D__USE_MINGW_ANSI_STDIO=0',"-DBATTRING_VERSION=$Version",'-Wall','-Wno-pragma-pack','-Wno-pragma-system-header-outside-header','-Wno-dll-attribute-on-redeclaration',
 '-include','exception', # the C++/WinRT headers use it without asking for it
 # Keep this PC's folder names out of the binaries.
 "-ffile-prefix-map=$PSScriptRoot=.","-ffile-prefix-map=$((Resolve-Path $Compiler).Path)=toolchain")
$libs='propsys','bluetoothapis','user32','gdi32','gdiplus','runtimeobject','ole32','oleaut32','advapi32','shell32','setupapi','hid','cfgmgr32','uuid','windowsapp','xinput1_4','winhttp','dwmapi','oleacc'|ForEach-Object{"-l$_"}
$libs+='-Wl,-s'

# Tells Windows that the app knows Windows 11 and uses its modern controls.
$manifest=@'
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
<assemblyIdentity type="win32" name="BattRing" version="1.0.0.0"/>
<dependency><dependentAssembly><assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0" processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/></dependentAssembly></dependency>
<trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security></trustInfo>
<compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"><application><supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/></application></compatibility>
</assembly>
'@

# Writes the version details that Explorer and the installer show, as a compiled resource file.
function New-VersionResource([string]$Path,[string]$File,[string]$Description,[string]$Manifest,[string]$Icon){
 $enc=[Text.Encoding]::Unicode
 function Join-Block([string]$key,[byte[]]$value,[int]$length,[int]$text,[byte[][]]$children){
  $m=New-Object IO.MemoryStream; $w=New-Object IO.BinaryWriter $m
  $pad={while($m.Length%4){$w.Write([byte]0)}}
  $w.Write([uint16]0);$w.Write([uint16]$length);$w.Write([uint16]$text);$w.Write($enc.GetBytes("$key`0"));&$pad
  if($value){$w.Write($value)}
  foreach($child in $children){&$pad;$w.Write($child)}
  $bytes=$m.ToArray();[BitConverter]::GetBytes([uint16]$bytes.Length).CopyTo($bytes,0);,$bytes
 }
 $number=[uint32[]](4277077181,0x10000,($Version.Major*65536+$Version.Minor),($Version.Build*65536),($Version.Major*65536+$Version.Minor),($Version.Build*65536),0x3F,0,0x40004,1,0,0,0)
 $fixed=[byte[]]($number|ForEach-Object{[BitConverter]::GetBytes($_)})
 $strings=[ordered]@{CompanyName='w2v9';FileDescription=$Description;FileVersion="$Version.0";OriginalFilename=$File;ProductName='BattRing';ProductVersion="$Version"}
 $rows=[byte[][]]@(foreach($s in $strings.GetEnumerator()){,(Join-Block $s.Key $enc.GetBytes("$($s.Value)`0") ($s.Value.Length+1) 1 $null)})
 $table=Join-Block '040904B0' $null 0 1 $rows
 $translation=Join-Block 'Translation' ([byte[]](9,4,0xB0,4)) 4 0 $null
 $root=Join-Block 'VS_VERSION_INFO' $fixed 52 0 ([byte[][]]@((Join-Block 'StringFileInfo' $null 0 1 ([byte[][]]@(,$table))),(Join-Block 'VarFileInfo' $null 0 1 ([byte[][]]@(,$translation)))))
 $m=New-Object IO.MemoryStream; $w=New-Object IO.BinaryWriter $m
 foreach($n in 0,32,0xFFFF,0xFFFF,0,0,0,0){$w.Write([BitConverter]::GetBytes([uint32]$n))}            # empty first entry
 foreach($n in $root.Length,32,0x10FFFF,0x1FFFF,0,0x4090030,0,0){$w.Write([BitConverter]::GetBytes([uint32]$n))} # RT_VERSION, ID 1
 $w.Write($root); while($m.Length%4){$w.Write([byte]0)}
 if($Manifest){
  $xml=[Text.Encoding]::UTF8.GetBytes($Manifest)
  foreach($n in $xml.Length,32,0x18FFFF,0x1FFFF,0,0x4090030,0,0){$w.Write([BitConverter]::GetBytes([uint32]$n))} # RT_MANIFEST, ID 1
  $w.Write($xml); while($m.Length%4){$w.Write([byte]0)}
 }
 if($Icon){
  # An .ico file is a list of images. As a resource, the images are separate and the list refers to them by ID.
  $ico=[IO.File]::ReadAllBytes($Icon); $count=[BitConverter]::ToUInt16($ico,4)
  $list=New-Object IO.MemoryStream; $list.Write($ico,0,6)
  for($i=0;$i -lt $count;++$i){
   $size=[BitConverter]::ToUInt32($ico,14+16*$i); $at=[BitConverter]::ToUInt32($ico,18+16*$i)
   foreach($n in $size,32,0x3FFFF,(($i+1)*65536+0xFFFF),0,0x4090030,0,0){$w.Write([BitConverter]::GetBytes([uint32]$n))} # RT_ICON
   $w.Write($ico,$at,$size); while($m.Length%4){$w.Write([byte]0)}
   $list.Write($ico,6+16*$i,12); $list.Write([BitConverter]::GetBytes([uint16]($i+1)),0,2)
  }
  foreach($n in $list.Length,32,0xEFFFF,0x1FFFF,0,0x4090030,0,0){$w.Write([BitConverter]::GetBytes([uint32]$n))} # RT_GROUP_ICON, ID 1
  $w.Write($list.ToArray()); while($m.Length%4){$w.Write([byte]0)}
 }
 [IO.File]::WriteAllBytes($Path,$m.ToArray())
}

# Compiles several programs at the same time and stops if any of them fails.
function Invoke-Compiler([hashtable[]]$Jobs){
 $running=foreach($job in $Jobs){
  $list="$out\$($job.Name).rsp"
  [IO.File]::WriteAllLines($list,[string[]]@($flags+$job.Arguments|ForEach-Object{'"'+$_.Replace('\','/')+'"'}))
  $p=Start-Process $clang "`"@$list`"" -NoNewWindow -PassThru; $null=$p.Handle; @{Name=$job.Name;Process=$p}
 }
 foreach($r in $running){$r.Process.WaitForExit()}
 foreach($r in $running){Remove-Item "$out\$($r.Name).rsp"; if($r.Process.ExitCode){throw "$($r.Name) did not compile"}}
}

New-VersionResource "$out\app.res" 'BattRing.exe' 'BattRing' $manifest "$src\BattRing.ico"
New-VersionResource "$out\panel.res" 'BattRingPanel.dll' 'BattRing Quick Settings panel'
Invoke-Compiler @(
 @{Name='reader';Arguments=@('-c',"$src\reader\Reader.cpp",'-o',"$out\Reader.o")},
 @{Name='taskbar';Arguments=@('-c',"$src\taskbar\Taskbar.cpp",'-o',"$out\Taskbar.o")},
 @{Name='flyout';Arguments=@('-c',"$src\taskbar\Flyout.cpp",'-o',"$out\Flyout.o")},
 @{Name='panel';Arguments=@('-shared',"$src\panel\Panel.cpp","$out\panel.res",'-o',"$out\BattRingPanel.dll")+$libs},
 @{Name='reader-tests';Arguments=@("$PSScriptRoot\tests\ReaderTests.cpp",'-o',"$out\ReaderTests.exe")+$libs},
 @{Name='panel-tests';Arguments=@('-municode',"$PSScriptRoot\tests\PanelTests.cpp","$src\taskbar\Flyout.cpp",'-o',"$out\PanelTests.exe")+$libs},
 @{Name='list-tests';Arguments=@("$PSScriptRoot\tests\ListTests.cpp",'-o',"$out\ListTests.exe")+$libs}
)
foreach($test in 'ReaderTests','ListTests','PanelTests'){& "$out\$test.exe"; if($LASTEXITCODE){throw "$test failed"}}
Invoke-Compiler @(@{Name='app';Arguments=@('-municode','-mwindows',"$src\main.cpp","$src\panel\Loader.cpp","$out\Reader.o","$out\Taskbar.o","$out\Flyout.o","$out\app.res",'-o',"$out\BattRing.exe")+$libs})
function Add-Signature([string[]]$Files){
 if(!$Certificate){return}
 $cert=Get-ChildItem "Cert:\CurrentUser\My\$Certificate"
 foreach($file in $Files){
  $result=Set-AuthenticodeSignature $file $cert -HashAlgorithm SHA256 -TimestampServer 'http://timestamp.digicert.com'
  if($result.Status -ne 'Valid'){throw "$file was not signed: $($result.StatusMessage)"}
 }
}
Add-Signature "$out\BattRing.exe","$out\BattRingPanel.dll"
& "$PSScriptRoot\installer\Package.ps1" -Version $Version -Folder $out
Add-Signature "$out\BattRing.msi"
