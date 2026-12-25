#!/usr/bin/env pwsh

param (
    $Prefix = "/usr"
)

$ErrorActionPreference = "Stop"
if (-not $IsMacOS) {
    throw "Fovelle supports macOS only."
}

# Keep bin/Fovelle.app for download-plugins.ps1 and existing PowerShell callers.
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$build = Join-Path $root "bin"
$options = @("-DCMAKE_INSTALL_PREFIX=$Prefix", "-DCMAKE_BUILD_TYPE=Release",
             "-DFOVELLE_BUILD_TRANSLATIONS=ON", "-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0",
             "-UNIGHTLY", "-DCMAKE_OSX_ARCHITECTURES=arm64")
if ($env:buildArch -and $env:buildArch -ne "Arm64") {
    throw "Fovelle requires buildArch=Arm64."
}
if ($env:FOVELLE_SPARKLE_ROOT) {
    $options += "-DFOVELLE_SPARKLE_ROOT=$env:FOVELLE_SPARKLE_ROOT"
}
if ($env:nightlyDefines) {
    if ($env:nightlyDefines -notmatch '^NIGHTLY=([a-zA-Z0-9_.+-]+)$') {
        throw "Expected nightlyDefines=NIGHTLY=<version>. Use CMake options for other definitions."
    }
    $options += "-DNIGHTLY=$($Matches[1])"
}
$options += "-DFOVELLE_UPDATE_FEED_URL=$env:FOVELLE_UPDATE_FEED_URL"
$options += "-DFOVELLE_UPDATE_PUBLIC_KEY=$env:FOVELLE_UPDATE_PUBLIC_KEY"
if ($env:FOVELLE_UPDATE_FEED_URL -or $env:FOVELLE_UPDATE_PUBLIC_KEY) {
    $options += "-DFOVELLE_REQUIRE_UPDATE_CONFIG=ON"
} else {
    $options += "-DFOVELLE_REQUIRE_UPDATE_CONFIG=OFF"
}
cmake -S $root -B $build -G "Unix Makefiles" @options
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
cmake --build $build --parallel
exit $LASTEXITCODE
