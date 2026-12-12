param(
    [string] $Dist = 'dist',
    [string] $Output = 'release',
    [string] $Iscc = 'ISCC.exe'
)
$ErrorActionPreference = 'Stop'
$distRoot = (Resolve-Path -LiteralPath $Dist).Path
$compiler = (Get-Command $Iscc -CommandType Application).Source
$version = (Get-Content -LiteralPath "$distRoot/VERSION.txt" -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "Invalid release version: $version" }
foreach ($path in @('obs-plugins/64bit/doc2obs.dll','data/obs-plugins/doc2obs/doc2obs-panel.dll',
    'data/obs-plugins/doc2obs/renderer/doc2obs-render.exe','data/obs-plugins/doc2obs/node.exe',
    'data/obs-plugins/doc2obs/converter','sdk/bin/doc2obs-sdk.dll','licenses','README.md')) {
    if (!(Test-Path -LiteralPath (Join-Path $distRoot $path))) { throw "Missing build output: $path" }
}
$out = (New-Item -ItemType Directory -Force -Path $Output).FullName
$base = "doc2obs-$version-windows-x64"
$names = @("$base-portable.zip","$base-Setup.exe")
foreach ($name in $names) {
    if (Test-Path -LiteralPath (Join-Path $out $name)) { throw "Release asset already exists: $name" }
}
$work = Join-Path $out ('.pkg-' + [guid]::NewGuid().ToString('N').Substring(0,12))
$plugin = New-Item -ItemType Directory -Path "$work/layout/doc2obs" -Force
try {
    Copy-Item -LiteralPath "$distRoot/obs-plugins/64bit/doc2obs.dll" -Destination $plugin.FullName
    Copy-Item -LiteralPath "$distRoot/data/obs-plugins/doc2obs" -Destination "$plugin/data" -Recurse
    foreach ($path in @('sdk','licenses','README.md','README.en.md','VERSION.txt')) {
        Copy-Item -LiteralPath (Join-Path $distRoot $path) -Destination $plugin.FullName -Recurse
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory("$work/layout", "$work/$base-portable.zip")
    # Older manual installs may already own these directories. Only remove them if empty.
    $dirs = @(Get-ChildItem -LiteralPath $plugin.FullName -Recurse -Directory | Sort-Object { $_.FullName.Length } -Descending)
    $cleanup = foreach ($dir in $dirs) {
        $relative = $dir.FullName.Substring($plugin.FullName.Length + 1)
        'Type: dirifempty; Name: "{commonappdata}\obs-studio\plugins\doc2obs\' + $relative + '"'
    }
    $cleanup += 'Type: dirifempty; Name: "{commonappdata}\obs-studio\plugins\doc2obs"'
    Set-Content -LiteralPath "$work/cleanup.iss" -Value $cleanup -Encoding UTF8
    & $compiler "/DReleaseVersion=$version" "/DPluginFiles=$plugin" "/DCleanupFile=$work/cleanup.iss" "/O$work" "$PSScriptRoot/windows-installer.iss"
    if ($LASTEXITCODE) { throw "Installer compilation failed ($LASTEXITCODE)" }
    foreach ($name in $names) {
        Copy-Item -LiteralPath (Join-Path $work $name) -Destination $out
        Get-FileHash -LiteralPath (Join-Path $out $name)
    }
} finally {
    $dir = Get-Item -LiteralPath $work
    if ($dir.Parent.FullName -eq $out -and $dir.Name -match '^\.pkg-[0-9a-f]{12}$') {
        Remove-Item -LiteralPath $dir.FullName -Force -Recurse
    }
}
