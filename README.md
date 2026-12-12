# doc2obs

**简体中文** · [English](README.en.md)

面向 Windows x64 和 macOS arm64 的本地文档播放 SDK 和 OBS Studio 输入源。C++ SDK 导出 C ABI，独立程序和 OBS 插件共用相同的播放会话。文档转换复用固定版本的 doc2h5，CEF 独立进程负责离屏渲染。逐帧输出使用共享内存 BGRA，文档音频通过 PCM 回调进入宿主。

## 安装插件

下方文件名以 v0.3.0 为例，实际版本以发布页为准。在 [GitHub Releases](https://github.com/dinjufen/doc2obs/releases) 下载与系统对应的发布包。

- **OBS 33 正式安装版**：退出 OBS，双击 `doc2obs-0.3.0-windows-x64-Setup.exe`。插件安装到 `%ProgramData%\obs-studio\plugins\doc2obs`。更新时运行新版安装器。卸载时退出 OBS，在 Windows「已安装的应用」中卸载 doc2obs。
- **OBS 33 便携版**：退出 OBS，将 `doc2obs-0.3.0-windows-x64-portable.zip` 内的整个 `doc2obs` 文件夹解压到便携 OBS 根目录的 `plugins\` 下。确认 `plugins\doc2obs\doc2obs.dll` 与 `plugins\doc2obs\data\` 同级。移除这个插件文件夹即可卸载。
- **macOS arm64（Apple Silicon）**：退出 OBS，解压 `doc2obs-0.3.0-macos-arm64.zip`，将 `doc2obs.plugin` 复制到 `~/Library/Application Support/obs-studio/plugins/`。移走此插件包即可卸载。macOS 包使用本地临时签名，未经 Apple 公证。
- **从旧目录迁移**：如果曾将 v0.2.0 装到 OBS 根目录的 `obs-plugins\64bit\doc2obs.dll` 和 `data\obs-plugins\doc2obs\`，请在退出 OBS 后移走这两个旧版项目，避免卸载新版后 OBS 又加载旧版。OBS 32 的安装目录布局不同，从源码构建后可用 `dist\install-obs.ps1 -ObsDirectory <OBS 根目录>` 安装。

## 播放与控制

打开 OBS，在“来源”下点击 **+ → 本地文档 (doc2obs)**，在属性中选择文档并设置尺寸、帧率。单击来源列表里的文档源，预览下方的来源工具栏会显示 **上一步、下一步、当前页 / 总页数、目标页码、跳转、缩略图**。上一步和下一步遵循 PPT 动画步骤。将鼠标停在页码上可查看本页步骤。

第一次选中文档时，右侧会出现 **文档缩略图**。点击缩略图即可跳页，高亮跟随当前页。面板可以拖动，也可以从 **停靠窗口 → 文档缩略图** 再次打开。关闭来源工具栏时，面板内也提供播放控件。每次只控制一个选中的文档源；工作室模式跟随预览场景。翻页和选页均在主界面完成。需要点击课件里的形状或嵌入视频时，右击来源打开“交互”。

从 v0.3.0 开始，OBS 保存场景集合时会记录当前文档的页码和动画步骤。重新打开同一路径时恢复位置，切换到其他文件则从默认页开始。文档内容有更新，或打开失败后修复了文件，可以在来源属性中点击 **重新加载文档**。恢复位置不包含音视频播放进度。

文档源在画面变化时提交新帧。OBS 直接显示最新帧，避免静态页的停留时间延迟后续视频。新转换的文档使用独立的本地播放器，按采样时钟混合音频。若混音器初始化失败，日志会提示已回退到浏览器音频捕获。旧的 `stage.html` 包继续使用原有的播放脚本，建议重新打开源文档以使用新版混音器。

设置中的快捷键按源实例绑定。声音进入该源的 OBS 混音通道，源信号 `document_media(string json)` 提供媒体事件。

| 输入 | 播放能力与依赖 |
|---|---|
| PPTX、PPSX、POTX | 动画步进、切换、触发器、嵌入音视频。支持程度随 doc2h5 的解析能力及 CEF 编解码器而定 |
| PPT、PPS、ODP | LibreOffice 先转换为 PPTX。旧格式转换可能改变效果，遗失的外链媒体需要源文件配套资源 |
| PDF | 按页渲染，支持逐页图、缩略图、跳转 |
| DOC、DOCX、ODT、RTF | LibreOffice 排版为 PDF 后按页渲染 |

Word 和 PDF 走静态页面模式，其附件及富媒体对象的交互播放尚未实现。外部网络媒体默认关闭。安装 LibreOffice 后由转换器检测，也可设置 `DOC2H5_SOFFICE` 指向 soffice.exe。旧媒体转码需要 FFmpeg，可通过 PATH 或 `DOC2H5_FFMPEG` 提供。Windows 包包含转换用 Node 运行时。中文课件的分页和字体回退取决于转换机器安装的字体，转换告警通过 SDK 回调及 OBS 日志提供。

## 独立 C/C++ 使用

Windows 下解压便携包，进入其中的 `doc2obs` 目录。包含 `sdk/include/doc2obs.h`，链接 `sdk/lib/doc2obs-sdk.lib`，将 `sdk/bin/doc2obs-sdk.dll` 放到宿主可加载的位置。打开时传入同级的 `data` 目录和文档的 UTF-8 路径。也可直接打开此版本转换器生成的 `stage.html`，跳过原始文件转换。下面的交互示例支持 next、prev、goto N、image N、quit。

```powershell
.\sdk\bin\doc2obs-demo.exe .\data 'D:\课件\示例.pptx'
```

macOS 下链接 `sdk/bin/libdoc2obs-sdk.dylib`，运行时目录为 `doc2obs.plugin/Contents/Resources`。两个平台的接口都使用 UTF-8 路径。

音视频回调中的 `timestamp_ns` 是同一单调时钟上的呈现时间。宿主应按时间戳安排播放。macOS 的 PCM 会为离屏合成预留一帧，最多约 33 毫秒。

| 接口 | 约定 |
|---|---|
| doc_open / doc_close | 异步打开。关闭时停止会话和子进程，等待正在执行的回调结束。从宿主控制线程关闭 |
| doc_get_state | 返回当前页、总页数、已完成步骤、本页步骤总数、末尾标志。页码从 1 开始，未就绪时为 0 |
| doc_next_step / doc_prev_step / doc_next_page | 分别按步骤或整页导航。顺序播放跳过隐藏页，显式跳转保留原始页码 |
| doc_goto / doc_click | 跳到指定页及动画步，或传入源画布像素坐标触发交互。步骤从 0 开始，播放器将超出本页步骤数的值限制到最后一步 |
| doc_page_image | 按页码、步骤和尺寸异步取得 PNG。步骤 -1 表示最终状态。缩略图使用较小的尺寸。每个会话同时受理一个图片请求，返回 0 表示未受理 |
| video / audio 回调 | 画面变化时返回 BGRA、步幅和尺寸。音频为双声道交错 float32，附实际采样率、样本帧数。两者时间戳使用单调时钟的纳秒值 |
| state / event / image 回调 | 播放器状态变化、加载阶段、转换进度、告警、错误、媒体事件和请求的图片。媒体 JSON 提供对象 ID、原始页码、类型、动作及媒体时间（秒） |

v0.3.0 增加 `doc_open_at`，可在打开文档时指定页码（从 1 开始）和动画步骤（从 0 开始）。原有 `doc_open` 用法不变。已就绪的渲染进程异常退出时，每个会话最多自动重启一次。SDK 先用空结果结束未完成的取图请求，发出 `recovering` 事件，丢弃旧的排队命令，再按最后一次确认的位置重新加载。收到新的 `state` 后再发送命令。转换失败或再次崩溃会触发 `error`，宿主可在回调之外关闭并重开会话。

同一会话的回调在 SDK 线程串行触发。回调内的数据指针在返回前有效，异步使用时请复制。慢消费者会占用音视频交付线程。视频提供三块共享缓存，可丢弃中间帧并重绘最新画面。多媒体对象的事件分别发送，PCM 为该会话的混音。导航函数返回 1 表示请求进入队列，实际完成以 state 回调为准。先停止宿主对句柄的并发调用，再调用 doc_close。

缓存位于系统临时目录的 `doc2obs-cache`，以文件内容、文件名及适配版本生成键。可在关闭会话后清理该目录。更换系统字体或 LibreOffice 后如需重新排版，可清理相应缓存。

## GitHub Actions 双平台打包

在「Actions → Package doc2obs → Run workflow」手动构建 Windows x64 和 macOS arm64。两个任务并行运行，构建产物保留一天。推送与 CMake 版本相符的 `vX.Y.Z` 标签后，两个平台都通过构建和测试才会发布三个文件及 SHA-256 校验清单。普通主分支提交不会触发打包。

流水线从 `vendor/doc2h5` 的 Git 提交号选取 `ci/` 内对应的源码快照，避免跨仓库授权。更新子模块时，在项目根目录重新导出该版本的构建输入，随子模块指针一同提交。

```sh
rev=$(git -C vendor/doc2h5 rev-parse HEAD)
git -C vendor/doc2h5 archive --format=tar.gz "$rev" -- package.json pnpm-lock.yaml pnpm-workspace.yaml tsconfig.base.json packages test/fixtures LICENSE > "ci/doc2h5-$rev.tar.gz"
```

## 从源码构建

### macOS arm64

在 Apple Silicon 上安装 Xcode、CMake 3.28+、Python 3.11+ 和 Node.js 24.12.0。将 OBS Studio 32.0.2 源码放到项目内的 `obs-studio/`，初始化子模块后执行以下命令。完整打包脚本会在专用构建账户中启动官方 OBS 做加载测试。

```sh
npm ci
npm run setup
node scripts/bundle.mjs stage/runtime
node vendor/doc2h5/test/fixtures/build-fixtures.mjs
python3 scripts/build-deps.py
bash scripts/build-macos.sh
```

### Windows x64

准备 Node.js 24.12 或更高版本、CMake、Visual Studio C++ x64 工具链和 Windows SDK。原生渲染器当前适配 **CEF 6533 / Chromium 127** 的 Windows x64 二进制包及 Release 静态运行库版本的 libcef_dll_wrapper。可使用同级已构建的 OBS 源码树及其 .deps。若构建独立 SDK，可用 `-DBUILD_OBS_PLUGIN=OFF`，同时显式提供 `CEF_ROOT` 和 `CEF_WRAPPER`。

```powershell
git clone --recurse-submodules https://github.com/dinjufen/doc2obs.git
cd doc2obs
npm ci
npm run setup
node scripts/bundle.mjs stage/runtime
cmake -S . -B build -A x64 -DOBS_SOURCE_DIR=D:/code/github/obs-studio
cmake --build build --config Release
cmake --install build --config Release --prefix dist
```

打包需要 PowerShell 和 Inno Setup 6。运行 `.\scripts\package-windows.ps1 -Dist dist -Output release -Iscc 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'`，从同一份构建输出生成安装器和便携 ZIP。

`OBS_BUILD_DIR` 默认指向 OBS 源码树中的 build_x64。若 OBS 只生成过 Debug 导入库，可传 `-DOBS_LIBRARY=D:/code/github/obs-studio/build_x64/libobs/Debug/obs.lib`。面板使用与 OBS 宿主对应的 Qt 6 Widgets。CMake 从 OBS 缓存取得 Qt6_DIR；如需覆盖前端导入库，指定 OBS_FRONTEND_LIBRARY 指向 obs-frontend-api.lib。Release 生成 doc2obs-panel.dll。为 Debug OBS 构建时，使用同一 Qt 开发包生成 Debug 面板，并将它加入相同发行目录：

```powershell
cmake --build build --config Debug --target doc2obs-panel
cmake --install build --config Debug --component Panel --prefix dist
```

构建使用 OBS Studio 32.0.2 的头文件和前端 API。首次递归检出需要具备两个私有仓库的读取权限，也可以将对应源码快照解压到 `vendor/doc2h5/`。

## 回归验证

在完成构建并暂存到 `dist` 后，运行 `python scripts/test-stability.py dist`（macOS 使用 `python3`）。脚本使用 Python 标准库调用原生 SDK，检查损坏文件、提前关闭、双实例打开 120 页 PDF、跳页、缩略图及全尺寸取图。可加 `--seconds 360` 持续测试 6 分钟。两个平台打包时还会生成一段 60 秒的嵌入视频，每秒同步闪白并播放一次 440 Hz 提示音。测试比对视频和 PCM 时间戳，同时确认另一会话保持静音。在安装 FFmpeg 后，可用以下命令复测。

```powershell
node scripts/make-media-fixture.mjs sync.pptx --sync
python scripts/test-stability.py dist --sync sync.pptx
node scripts/make-media-fixture.mjs with-audio.pptx
.\dist\sdk\bin\doc2obs-demo.exe .\dist\data\obs-plugins\doc2obs with-audio.pptx --media-test
```

测试用 PPTX 有五页，第二页含五次点击动画，末页嵌入带 440 Hz 音轨的视频。测试逐项验证真实画面、指定页跳转、独立取图、同页步进、媒体事件和非零 PCM。图片会写入当前目录。可在生成文件时传 `--audio-only` 改用嵌入音频对象。对于普通文档，示例的 `--self-test` 检查分页和静态图。Node.js SDK 留待原生接口稳定后再封装。
