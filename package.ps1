# package.ps1 <version>: puts build\d3d9.dll and the settings in release\BoilingPoint-RTXRemix-v<version>.zip
param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
$name = "BoilingPoint-RTXRemix-v$Version"; $dir = "$PSScriptRoot\release\$name"
if (Test-Path $dir) { Remove-Item $dir -Recurse }
New-Item -ItemType Directory -Force "$dir\.trex" | Out-Null
Copy-Item "$PSScriptRoot\build\d3d9.dll", "$PSScriptRoot\rtx.conf" $dir
Copy-Item "$PSScriptRoot\bridge.conf" "$dir\.trex"
Copy-Item "$PSScriptRoot\README.md" "$dir\RTXRemix-README.txt"
Copy-Item "$PSScriptRoot\LICENSE" "$dir\RTXRemix-LICENSE.txt"
Compress-Archive -Path (Get-ChildItem $dir -Force).FullName -DestinationPath "$dir.zip" -Force
Get-FileHash "$dir.zip" | ForEach-Object { "$($_.Hash)  $name.zip" }