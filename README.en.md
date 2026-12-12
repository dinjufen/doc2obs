# doc2obs

[简体中文](README.md) · **English**

doc2obs adds local documents to OBS as a native source. The same C++ engine exposes a C API for applications that need video, audio, slide state, thumbnails and playback events without OBS.

## Install

The example filename uses v0.3.0. Close OBS and download the package for your platform from [Releases](https://github.com/dinjufen/doc2obs/releases).

- **Windows x64, OBS 33** — Run `doc2obs-0.3.0-windows-x64-Setup.exe`. The installer writes to `%ProgramData%\obs-studio\plugins\doc2obs`. Use Windows Installed Apps to uninstall. If you previously installed the legacy layout, move the old `obs-plugins\64bit\doc2obs.dll` and `data\obs-plugins\doc2obs` out of your OBS directory first.
- **Portable Windows x64, OBS 33** — Extract the entire `doc2obs` folder from the portable ZIP into `plugins` under your portable OBS root. Remove that folder to uninstall.
- **macOS arm64** — Extract the macOS ZIP. Copy `doc2obs.plugin` to `~/Library/Application Support/obs-studio/plugins/`. Delete that bundle to uninstall. The macOS build is ad hoc signed and has no Apple notarization.

## Present a document

In Sources, choose **+ → 本地文档 (doc2obs)**. Choose a file, output dimensions and frame rate. Select the source to show the toolbar and thumbnail dock. **上一步** and **下一步** move by animation step. Hover over the page counter for the current step. Type a one-based page number and click **跳转**, or click a thumbnail. Reopen the dock from Docks → 文档缩略图. Studio Mode follows the preview scene. Use Interact to click shapes and media.

- PPTX, PPSX and POTX support animation steps, transitions, triggers and embedded media subject to converter and codec support.
- PPT, PPS and ODP require LibreOffice to convert to PPTX. Conversion can change effects or linked media.
- PDF pages are rendered as stills. DOC, DOCX, RTF and ODT use LibreOffice to paginate to PDF. Interactive media in these formats is unsupported.

Starting in v0.3.0, OBS saves the page and animation step with the scene collection. The same file path restores that position. Selecting a different file uses its default page. Use **重新加载文档** in source properties to reload an edited or repaired file. Media playback time is not saved.

OBS displays the newest frame after static slides. Newly converted documents mix audio on a sample clock in a local player. A warning identifies fallback to browser capture if the mixer cannot start. Existing `stage.html` bundles keep their original scripts. Open the source document again to use the new mixer.

Use `DOC2H5_SOFFICE` and `DOC2H5_FFMPEG` to select binaries when needed. Fonts affect layout. Network media is disabled by default. Audio goes to the OBS source mixer. The source emits `document_media(string json)` with the event, object ID, page, type and playback time.

## Native SDK

Use `sdk/include/doc2obs.h` and the packaged library. The Windows portable ZIP includes `sdk/lib/doc2obs-sdk.lib` and `sdk/bin/doc2obs-sdk.dll`. On macOS link against `sdk/bin/libdoc2obs-sdk.dylib`. Pass absolute UTF-8 paths to the runtime and document. On Windows the runtime is `doc2obs/data`. On macOS it is `doc2obs.plugin/Contents/Resources`.

Video and PCM callbacks carry presentation times on the same monotonic clock in `timestamp_ns`. Schedule playback by timestamp. On macOS, PCM includes one frame of lookahead for offscreen composition, capped at about 33 ms.

- `doc_open` starts an asynchronous session. Call `doc_close` from the owning thread after stopping other calls. Callback buffers are borrowed until return.
- `doc_get_state` returns page, page count, current step, step count and end flag. Pages start at 1. Use `doc_next_step`, `doc_prev_step`, `doc_next_page`, `doc_goto` and `doc_click` to control playback. A successful return means the command was queued.
- `doc_page_image` returns a PNG asynchronously. Use step −1 for the final slide state and smaller dimensions for thumbnails. Only one image request can be pending.
- Video callbacks deliver BGRA with stride. Audio callbacks deliver interleaved stereo float PCM. Timestamps are monotonic nanoseconds. Keep callbacks short. Clear the temporary `doc2obs-cache` directory after closing sessions to regenerate cached documents.

In v0.3.0, `doc_open_at` accepts a one-based page and a zero-based step. Existing `doc_open` callers require no changes. If a running renderer exits unexpectedly, the SDK fails any outstanding image request with zero bytes, emits `recovering`, drops queued commands and retries once at the last confirmed position. Wait for the next `state` callback before sending commands. Conversion failures and repeated crashes produce `error`. Close and reopen outside callbacks.

## Build and verify

Both packaging jobs run the checks below (use `python3` on macOS). This standard-library test exercises the C ABI with a corrupt file, early closes, two concurrent sessions on a 120-page PDF, navigation, thumbnails and full-size snapshots. Add `--seconds 360` for a six-minute run. With FFmpeg installed, the sync fixture adds 60 one-second flash and tone pairs to measure timestamp alignment and verify that a second session stays silent.

```sh
node scripts/make-media-fixture.mjs sync.pptx --sync
python scripts/test-stability.py dist --sync sync.pptx
```

Use Node.js 24.12.0, CMake 3.28+, a native x64 MSVC or Apple Silicon Xcode toolchain and OBS 32.0.2 sources in `obs-studio/`. Initialize the pinned private submodule with `git submodule update --init`, or extract its matching source archive from `ci/` to `vendor/doc2h5/`.

```sh
npm ci
npm run setup
node scripts/bundle.mjs stage/runtime
node vendor/doc2h5/test/fixtures/build-fixtures.mjs
python scripts/build-deps.py
```

On Windows use PowerShell 7 and Inno Setup 6 to run `./scripts/build-windows.ps1`. On Apple Silicon use `bash scripts/build-macos.sh` on a clean build machine. The macOS test launches OBS in the runner account. The [packaging workflow](.github/workflows/package.yml) builds and tests both platforms. A version tag publishes the complete set after both jobs pass.
