<#
Makes dist\Captionear-<version>-x64-setup.exe and dist\Captionear-<version>-x64.zip.
Needs Visual Studio with C++, Qt 6, the Vulkan SDK and Inno Setup; see the README.
Usage: packaging\build-packages.ps1 [-Qt C:\Qt\6.12.1\msvc2022_64] [-Vulkan C:\VulkanSDK\...] [-InnoSetup "C:\Program Files (x86)\Inno Setup 6"]
#>
param([string]$Qt = $env:QT_ROOT_DIR, [string]$Vulkan = $env:VULKAN_SDK, [string]$InnoSetup, [string]$Ninja)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path "$PSScriptRoot\..").Path
$build = "$source\build-packages"
$dist = "$source\dist"

function Run {  # a program that has to succeed
    $program, $arguments = $args
    & $program @arguments
    if ($LASTEXITCODE -ne 0) { throw "$program failed ($LASTEXITCODE)" }
}

if (-not $Qt -or -not (Test-Path "$Qt\bin\windeployqt.exe")) { throw 'Qt not found: pass its folder with -Qt' }
if (-not $Vulkan -or -not (Test-Path "$Vulkan\Lib\vulkan-1.lib")) { throw 'The Vulkan SDK was not found: pass its folder with -Vulkan' }
$env:VULKAN_SDK = $Vulkan
$folders = @($InnoSetup) + (7, 6 | ForEach-Object { "$env:ProgramFiles\Inno Setup $_"; "${env:ProgramFiles(x86)}\Inno Setup $_"; "$env:LOCALAPPDATA\Programs\Inno Setup $_" })
$iscc = $folders | Where-Object { $_ } | ForEach-Object { "$_\ISCC.exe" } | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw 'Inno Setup was not found: pass its folder with -InnoSetup' }

if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio with C++ was not found' }
    Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
}

$options = @("-DCMAKE_PREFIX_PATH=$($Qt -replace '\\', '/')", '-DCAPTIONEAR_PORTABLE=ON')
if ($Ninja) { $options += "-DCMAKE_MAKE_PROGRAM=$($Ninja -replace '\\', '/')" }
Run cmake -S $source -B $build -G Ninja @options
Run cmake --build $build
$env:PATH = "$Qt\bin;$env:PATH"
Run ctest --test-dir $build --output-on-failure

$version = (Select-String "$build\CMakeCache.txt" -Pattern '^CMAKE_PROJECT_VERSION:STATIC=(.+)$').Matches[0].Groups[1].Value

# --- The program with everything it needs besides Windows itself.
$app = "$build\Captionear"
if (Test-Path $app) { Remove-Item -Recurse -Force $app }
New-Item -ItemType Directory -Force "$app\licences", $dist | Out-Null
Copy-Item "$build\src\captionear.exe" $app
Run "$Qt\bin\windeployqt.exe" --release --no-compiler-runtime --no-system-d3d-compiler --no-system-dxc-compiler --no-opengl-sw "$app\captionear.exe"
foreach ($library in 'CRT\msvcp140.dll', 'CRT\msvcp140_1.dll', 'CRT\msvcp140_2.dll', 'CRT\msvcp140_atomic_wait.dll', 'CRT\vcruntime140.dll', 'CRT\vcruntime140_1.dll', 'OpenMP\vcomp140.dll') {
    $kind, $file = $library -split '\\'
    Copy-Item "${env:VCToolsRedistDir}x64\Microsoft.VC*.$kind\$file" $app
    if (-not (Test-Path "$app\$file")) { throw "$file was not found" }
}
# PCs with other software often have these already, so here nobody would notice.
foreach ($file in Get-ChildItem $app -Recurse -Include *.exe, *.dll) {
    $needed = & dumpbin /nologo /dependents $file.FullName | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '^(msvcp|vcruntime|vcomp|concrt|Qt6).*\.dll$' }
    foreach ($library in $needed) { if (-not (Test-Path "$app\$library")) { throw "$($file.Name) needs $library, which isn't there" } }
}
Copy-Item "$source\LICENSE" "$app\licences\captionear.txt"
Copy-Item "$source\licences\*.txt" "$app\licences"

$zip = "$dist\Captionear-$version-x64.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path $app -DestinationPath $zip -CompressionLevel Optimal

# --- The installer.
Run $iscc /Qp "/DVersion=$version" "/DApp=$app" "/DSource=$source" "/O$dist" "$PSScriptRoot\captionear.iss"
Get-ChildItem $dist | Format-Table Name, @{ Name = 'MB'; Expression = { [math]::Round($_.Length / 1MB, 1) } }
