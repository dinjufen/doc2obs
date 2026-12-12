#!/bin/bash
set -euo pipefail
url=https://github.com/obsproject/obs-studio/releases/download/33.0.3/OBS-Studio-33.0.3-macOS-Apple.dmg
curl -fsSL --retry 3 -o obs.dmg "$url"
echo "92212873b6f84c54285203cac3f846590ac00dfad76b312cf266100ff5edf0c8  obs.dmg" | shasum -a 256 -c -
mkdir -p obs-volume
hdiutil attach obs.dmg -nobrowse -mountpoint "$PWD/obs-volume"
ditto obs-volume/OBS.app OBS.app
hdiutil detach "$PWD/obs-volume"
config="$HOME/Library/Application Support/obs-studio"
if [[ -e "$config" ]]; then
  echo "Use a clean runner account for the OBS launch test."
  exit 1
fi
mkdir -p "$config/plugins" "$config/basic/scenes" "$config/basic/profiles"
ditto dist/doc2obs.plugin "$config/plugins/doc2obs.plugin"
printf '[General]\nLastVersion=553648131\nMacOSPermissionsDialogLastShown=1\nEnableAutoUpdates=false\n' > "$config/global.ini"
printf '[General]\nFirstRun=true\n' > "$config/user.ini"
./OBS.app/Contents/MacOS/OBS --disable-updater --disable-shutdown-check --verbose > host.log 2>&1 &
pid=$!
trap 'kill "$pid" 2>/dev/null || true' EXIT
for i in {1..60}; do
  if grep -q 'doc2obs: module registered' host.log; then
    grep doc2obs host.log
    exit 0
  fi
  kill -0 "$pid" 2>/dev/null || break
  sleep 1
done
tail -100 host.log
if [[ -d "$config/logs" ]]; then tail -80 "$config"/logs/*.txt; fi
exit 1
