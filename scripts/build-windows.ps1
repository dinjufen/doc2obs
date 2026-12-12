$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$obs = (Resolve-Path obs-studio).Path
$qt = "$obs/.deps/obs-deps-qt6-2025-08-23-x64/lib/cmake/Qt6"
cmake -S . -B build -A x64 "-DOBS_SOURCE_DIR=$obs" "-DQt6_DIR=$qt"
cmake --build build --config Release --parallel 3
cmake --install build --config Release --prefix dist
./dist/sdk/bin/doc2obs-demo.exe ./dist/data/obs-plugins/doc2obs ./vendor/doc2h5/test/fixtures/pages.pdf --self-test
if (!(Get-Command ffmpeg -ErrorAction SilentlyContinue)) {
    npm install --prefix build/fixture-tools --ignore-scripts --no-audit --no-fund '@ffmpeg-installer/ffmpeg@1.1.0'
    $env:PATH = "$PWD/build/fixture-tools/node_modules/@ffmpeg-installer/win32-x64;$env:PATH"
}
node scripts/make-media-fixture.mjs build/sync.pptx --sync
python scripts/test-stability.py dist --sync build/sync.pptx
$compiler = "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe"
if (!(Test-Path -LiteralPath $compiler)) {
    choco install innosetup --yes --no-progress --version=6.7.3
}
./scripts/package-windows.ps1 -Dist dist -Output release -Iscc $compiler
