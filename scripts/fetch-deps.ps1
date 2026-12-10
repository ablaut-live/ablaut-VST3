# Downloads the two third-party dependencies into external/:
#   - JUCE (source, AGPLv3 / commercial)
#   - LiveKit C++ client SDK, prebuilt for Windows x64 (Apache-2.0)
param(
  [string]$JuceTag = "8.0.12",
  [string]$LiveKitVersion = "1.13.2"
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$ext = Join-Path $root "external"
New-Item -ItemType Directory -Force $ext | Out-Null

$juce = Join-Path $ext "JUCE"
if (-not (Test-Path (Join-Path $juce "CMakeLists.txt"))) {
  Write-Host "Cloning JUCE $JuceTag"
  git clone --depth 1 --branch $JuceTag https://github.com/juce-framework/JUCE.git $juce
} else {
  Write-Host "JUCE already present"
}

$lkName = "livekit-sdk-windows-x64-$LiveKitVersion"
$lkDir = Join-Path $ext "livekit-sdk"
if (-not (Test-Path (Join-Path $lkDir "$lkName\bin\livekit.dll"))) {
  Write-Host "Downloading LiveKit C++ SDK $LiveKitVersion"
  $zip = Join-Path $ext "$lkName.zip"
  Invoke-WebRequest -Uri "https://github.com/livekit/client-sdk-cpp/releases/download/v$LiveKitVersion/$lkName.zip" -OutFile $zip
  Expand-Archive $zip -DestinationPath $lkDir -Force
  Remove-Item $zip
} else {
  Write-Host "LiveKit SDK already present"
}
