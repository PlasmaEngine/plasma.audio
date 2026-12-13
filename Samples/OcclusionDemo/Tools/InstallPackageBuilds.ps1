# Installs the plasma.audio build of this repository and a plasma.jolt build into the sample's Plugins folder, for trying the
# sample before package versions with computed occlusion are published. Build the packages first (PlasmaAudioPlugin,
# EditorPluginPlasmaAudio and EnginePluginPlasmaAudio here; JoltPlugin, EditorPluginJolt and EnginePluginJolt in plasma.jolt),
# close the editor, then run:
#   powershell -File Samples\OcclusionDemo\Tools\InstallPackageBuilds.ps1 -JoltPackage <plasma.jolt checkout>

#
# -EngineAbiTag stamps the installed copies with the ABI tag of the engine the builds were made against (for example
# win64-msvc19-0.13.0-abi17-dev), for a package checkout whose manifest has not been updated to that engine yet. Only use
# it for builds you made against that engine.

param(
  [Parameter(Mandatory = $true)][string]$JoltPackage,
  [string]$Configuration = "Development",
  [string]$EngineAbiTag = ""
)

$ErrorActionPreference = "Stop"

$sample = Split-Path -Parent $PSScriptRoot
$audioPackage = Split-Path -Parent (Split-Path -Parent $sample)
$bin = "Bin\Windows_x64_$Configuration"

function Install-Package([string]$package, [string]$id, [string]$runtimeDll, [string]$bundle) {
  $version = ([regex]::Match((Get-Content "$package\Package.plPackage" -Raw), '%Version\{"([^"]+)"\}')).Groups[1].Value
  $target = Join-Path $sample "Plugins\$id\$version"

  if (-not (Test-Path "$package\$bin\$runtimeDll")) { throw "No $id build in $package\$bin" }

  if (Test-Path $target) { Remove-Item -Recurse -Force $target }
  New-Item -ItemType Directory -Force "$target\$bin" | Out-Null

  Copy-Item "$package\$bin\*" "$target\$bin" -Recurse -Force
  # test executables are not part of an installed package
  Remove-Item -Recurse -Force "$target\$bin\Tests" -ErrorAction SilentlyContinue
  Get-ChildItem "$target\$bin" -Filter "*Test*.exe" | Remove-Item -Force

  Copy-Item "$package\Package.plPackage", "$package\$bundle" $target -Force
  if ($EngineAbiTag) {
    $manifest = Get-Content "$target\Package.plPackage" -Raw
    $manifest = [regex]::Replace($manifest, 'string %AbiTag\{"win64-[^"]*"\}', "string %AbiTag{`"$EngineAbiTag`"}")
    # without a byte order mark, which the manifest reader rejects
    [System.IO.File]::WriteAllText("$target\Package.plPackage", $manifest, (New-Object System.Text.UTF8Encoding($false)))
  }
  foreach ($dir in "Assets", "Branding", "EditorIcons", "Localization") {
    if (Test-Path "$package\$dir") { Copy-Item "$package\$dir" "$target\$dir" -Recurse -Force }
  }

  Write-Host "Installed $id $version into $target"
  return $version
}

$audioVersion = Install-Package $audioPackage "plasma.audio" "plPlasmaAudioPlugin.dll" "PlasmaAudio.plPluginBundle"
$joltVersion = Install-Package (Resolve-Path $JoltPackage).Path "plasma.jolt" "plJoltPlugin.dll" "Jolt.plPluginBundle"

# the project asks for the versions it was installed with
$packages = "Package`n{`n`tstring %Id{`"plasma.audio`"}`n`tstring %Version{`"$audioVersion`"}`n}`nPackage`n{`n`tstring %Id{`"plasma.jolt`"}`n`tstring %Version{`"$joltVersion`"}`n}`n"
Set-Content -Path (Join-Path $sample "Editor\Packages.ddl") -Value $packages -NoNewline -Encoding ascii
