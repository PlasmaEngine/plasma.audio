# Installs the plasma.audio build of this repository into the sample's Plugins folder, for trying the sample before the
# package version it pins is published. Build the package first (PlasmaAudioPlugin, EditorPluginPlasmaAudio and
# EnginePluginPlasmaAudio), close the editor, then run:  powershell -File Samples\AmbisonicsDemo\Tools\InstallPackageBuild.ps1

$ErrorActionPreference = "Stop"

$sample = Split-Path -Parent $PSScriptRoot
$package = Split-Path -Parent (Split-Path -Parent $sample)

$version = ([regex]::Match((Get-Content "$package\Package.plPackage" -Raw), '%Version\{"([^"]+)"\}')).Groups[1].Value
$target = Join-Path $sample "Plugins\plasma.audio\$version"
$bin = "Bin\Windows_x64_Development"

if (-not (Test-Path "$package\$bin\plPlasmaAudioPlugin.dll")) { throw "No package build in $package\$bin" }

if (Test-Path $target) { Remove-Item -Recurse -Force $target }
New-Item -ItemType Directory -Force "$target\$bin" | Out-Null

Copy-Item "$package\$bin\*" "$target\$bin" -Recurse -Force
# test executables are not part of an installed package
Remove-Item -Recurse -Force "$target\$bin\Tests" -ErrorAction SilentlyContinue

Copy-Item "$package\Package.plPackage", "$package\PlasmaAudio.plPluginBundle" $target -Force
foreach ($dir in "Assets", "Branding", "EditorIcons", "Localization") {
  if (Test-Path "$package\$dir") { Copy-Item "$package\$dir" "$target\$dir" -Recurse -Force }
}

"Installed plasma.audio $version into $target"
