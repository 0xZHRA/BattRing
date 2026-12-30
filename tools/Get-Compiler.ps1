# Downloads the compiler that builds BattRing into a folder: about 150 MB from GitHub, and 5 MB from NuGet.
# Build.ps1 runs this by itself the first time.
# Both versions are fixed, and their SHA-256 is checked before anything is unpacked.
param([Parameter(Mandatory)][string]$Folder)
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
if(Test-Path -LiteralPath $Folder){throw "$Folder already exists"}
$parts=@(
 @{Name='llvm-mingw.zip';Url='https://github.com/mstorsjo/llvm-mingw/releases/download/20250417/llvm-mingw-20250417-ucrt-x86_64.zip';Hash='3EBA4DA7AF9E0AD3B736C9AC09F772D4D927DA59BFB4E3688003EC21B3ED83FE'},
 @{Name='cppwinrt.zip';Url='https://api.nuget.org/v3-flatcontainer/microsoft.windows.cppwinrt/2.0.240405.15/microsoft.windows.cppwinrt.2.0.240405.15.nupkg';Hash='E889007B5D9235931E7340DDF737D2C346EEBDD23C619F1F4F2426A2AAE47180'}
)
$work="$Folder.download"
$null=New-Item -ItemType Directory -Force $work
foreach($p in $parts){
 $file=Join-Path $work $p.Name
 Invoke-WebRequest $p.Url -OutFile $file -UseBasicParsing
 $hash=(Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash
 "$($p.Name) $hash"
 if($hash -ne $p.Hash){throw "$($p.Name) isn't the expected file"}
 $to=Join-Path $work ([IO.Path]::GetFileNameWithoutExtension($p.Name))
 $null=New-Item -ItemType Directory $to
 & "$env:WINDIR\System32\tar.exe" -xf $file -C $to   # much faster than Expand-Archive
 if($LASTEXITCODE){throw "$($p.Name) could not be unpacked"}
}
Move-Item (Get-ChildItem (Join-Path $work 'llvm-mingw') -Directory).FullName $Folder
# The C++/WinRT headers are made from the descriptions of Windows' own interfaces on this PC.
& (Join-Path $work 'cppwinrt\bin\cppwinrt.exe') -input local -output (Join-Path $Folder 'include')
if($LASTEXITCODE){throw 'The C++/WinRT headers could not be made'}
Remove-Item -Recurse -LiteralPath $work
'The compiler is ready.'
