#!/bin/bash
set -euo pipefail
test "$(uname -m)" = arm64
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/qt" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0
cmake --build build --parallel 3
cmake --install build --prefix "$PWD/dist"
version=$(cat dist/VERSION.txt)
plugin="$PWD/dist/doc2obs.plugin"
runtime="$plugin/Contents/Resources"
app="$runtime/renderer/doc2obs-render.app"
frameworks="$app/Contents/Frameworks"
mkdir -p "$frameworks"
ditto "cef/Release/Chromium Embedded Framework.framework" "$frameworks/Chromium Embedded Framework.framework"

plist() {
  local bundle="$1" exe="$2" id="$3" type="$4"
  local info="$bundle/Contents/Info.plist"
  plutil -create xml1 "$info"
  plutil -insert CFBundleIdentifier -string "com.dinjufen.doc2obs$id" "$info"
  plutil -insert CFBundleExecutable -string "$exe" "$info"
  plutil -insert CFBundleName -string "$exe" "$info"
  plutil -insert CFBundlePackageType -string "$type" "$info"
  plutil -insert CFBundleShortVersionString -string "$version" "$info"
  plutil -insert CFBundleVersion -string "$version" "$info"
  plutil -insert LSUIElement -bool YES "$info"
}

plist "$plugin" doc2obs "" BNDL
plist "$app" doc2obs-render .renderer APPL
for kind in '' Alerts GPU Plugin Renderer; do
  helper="doc2obs-render Helper${kind:+ ($kind)}"
  dest="$frameworks/$helper.app"
  mkdir -p "$dest/Contents/MacOS"
  cp "$app/Contents/MacOS/doc2obs-render" "$dest/Contents/MacOS/$helper"
  plist "$dest" "$helper" ".renderer.helper${kind:+.$kind}" APPL
  codesign --force --sign - "$dest"
done
codesign --force --deep --sign - "$app"
codesign --force --sign - "$plugin"
codesign --verify --deep --strict "$plugin"
lipo "$plugin/Contents/MacOS/doc2obs" -verify_arch arm64
otool -L "$plugin/Contents/MacOS/doc2obs"
status=0
dist/sdk/bin/doc2obs-demo "$runtime" vendor/doc2h5/test/fixtures/pages.pdf --self-test || status=1
dist/sdk/bin/doc2obs-demo "$runtime" vendor/doc2h5/test/fixtures/animations.pptx --self-test || status=1
if ! command -v ffmpeg >/dev/null; then
  npm install --prefix build/fixture-tools --ignore-scripts --no-audit --no-fund @ffmpeg-installer/ffmpeg@1.1.0
  export PATH="$PWD/build/fixture-tools/node_modules/@ffmpeg-installer/darwin-arm64:$PATH"
fi
node scripts/make-media-fixture.mjs build/with-audio.pptx || status=1
dist/sdk/bin/doc2obs-demo "$runtime" build/with-audio.pptx --media-test || status=1
node scripts/make-media-fixture.mjs build/sync.pptx --sync || status=1
python3 scripts/test-stability.py dist --sync build/sync.pptx || status=1
bash scripts/test-macos-obs.sh || status=1
if ((status)); then exit 1; fi
mkdir -p release
ditto -c -k --sequesterRsrc dist "release/doc2obs-$version-macos-arm64.zip"
