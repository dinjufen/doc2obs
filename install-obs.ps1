param([Parameter(Mandatory)][string]$ObsDirectory, [switch]$Portable)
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
$obs = Get-Item -LiteralPath "$target/bin/64bit/obs64.exe"
if ($obs.VersionInfo.ProductVersion -match '^(\d+)' -and [int]$Matches[1] -ge 33) {
    $isPortable = $Portable -or (@('portable_mode','portable_mode.txt','obs_portable_mode','obs_portable_mode.txt') |
        Where-Object { Test-Path -LiteralPath (Join-Path $target $_) } | Select-Object -First 1)
    $root = if ($isPortable) { Join-Path $target 'plugins' } else { Join-Path $env:ProgramData 'obs-studio/plugins' }
    $bin = Join-Path $root 'doc2obs'
    $dest = Join-Path $bin 'data'
} else {
    $bin = Join-Path $target 'obs-plugins/64bit'
    $dest = Join-Path $target 'data/obs-plugins/doc2obs'
}
New-Item -ItemType Directory -Force -Path $bin | Out-Null
New-Item -ItemType Directory -Force -Path $dest | Out-Null
Get-ChildItem -LiteralPath $runtime | Copy-Item -Destination $dest -Recurse -Force
Copy-Item -LiteralPath $plugin -Destination "$bin/doc2obs.dll" -Force
Write-Output 'Installed doc2obs. Start OBS and add the local document source.'
