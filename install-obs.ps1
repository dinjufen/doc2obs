param([Parameter(Mandatory)][string]$ObsDirectory)
$ErrorActionPreference = 'Stop'
$target = (Resolve-Path -LiteralPath $ObsDirectory).Path
if (!(Test-Path -LiteralPath (Join-Path $target 'bin/64bit/obs64.exe'))) {
    throw 'Select the Windows x64 OBS installation directory containing bin/64bit/obs64.exe.'
}
$plugin = Join-Path $PSScriptRoot 'obs-plugins/64bit/doc2obs.dll'
$runtime = Join-Path $PSScriptRoot 'data/obs-plugins/doc2obs'
if (!(Test-Path -LiteralPath $plugin) -or !(Test-Path -LiteralPath "$runtime/renderer/doc2obs-render.exe")) {
    throw 'Run this script from the extracted Windows distribution.'
}
$dest = Join-Path $target 'data/obs-plugins/doc2obs'
New-Item -ItemType Directory -Force -Path $dest | Out-Null
Get-ChildItem -LiteralPath $runtime | Copy-Item -Destination $dest -Recurse -Force
Copy-Item -LiteralPath $plugin -Destination "$target/obs-plugins/64bit/doc2obs.dll" -Force
Write-Output 'Installed doc2obs. Start OBS and add the local document source.'
