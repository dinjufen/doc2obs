#include "doc2obs.h"
#include "bundle.hpp"
#include "include/cef_app.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#ifdef _WIN32
#include "include/cef_sandbox_win.h"
#include <shellapi.h>
#else
#include "mac-renderer.hpp"
#endif
#include <atomic>
#include <cmath>
#include "wire.hpp"
#include <chrono>
#include <thread>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace
{
std::mutex output_mutex;
void packet(unsigned type, const void *data, size_t size, const void *more = nullptr, size_t extra = 0)
{
    wire::Header header{type, uint32_t(size + extra)};
    std::lock_guard lock(output_mutex);
#ifdef _WIN32
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
#else
    int out = STDOUT_FILENO;
#endif
    wire::write_all(out, &header, sizeof header);
    wire::write_all(out, data, size);
    wire::write_all(out, more, extra);
}
void message(char type, const std::string &text)
{
    packet(type, text.data(), text.size());
}

class Bridge final : public CefV8Handler
{
    bool Execute(const CefString &, CefRefPtr<CefV8Value>, const CefV8ValueList &args, CefRefPtr<CefV8Value> &,
                 CefString &) override
    {
        if (args.size() == 4 && args[0]->IsString() && args[0]->GetStringValue() == "pcm" && args[1]->IsArrayBuffer())
        {
            constexpr size_t bytes = 1024 * 2 * sizeof(float);
            const double frame = args[2]->GetDoubleValue();
            const double age = args[3]->GetDoubleValue() - frame / 48000.0;
            if (args[1]->GetArrayBufferByteLength() != bytes || !std::isfinite(frame) || frame < 0 ||
                frame > 9007199254740991.0 || !std::isfinite(age) || age < 0 || age > 1.0)
                return false;
            auto msg = CefProcessMessage::Create("doc2obs");
            auto values = msg->GetArgumentList();
            values->SetString(0, "pcm");
            values->SetBinary(1, CefBinaryValue::Create(args[1]->GetArrayBufferData(), bytes));
            values->SetDouble(2, frame);
            values->SetDouble(3, double(wire::now()) - age * 1e9);
            CefV8Context::GetCurrentContext()->GetFrame()->SendProcessMessage(PID_BROWSER, msg);
            return true;
        }
        if (args.size() != 2 || !args[0]->IsString() || !args[1]->IsString())
            return false;
        auto msg = CefProcessMessage::Create("doc2obs");
        auto values = msg->GetArgumentList();
        values->SetString(0, args[0]->GetStringValue());
        values->SetString(1, args[1]->GetStringValue());
        CefV8Context::GetCurrentContext()->GetFrame()->SendProcessMessage(PID_BROWSER, msg);
        return true;
    }
    IMPLEMENT_REFCOUNTING(Bridge);
};
class App final : public CefApp, public CefRenderProcessHandler
{
    CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override
    {
        return this;
    }
    void OnBeforeCommandLineProcessing(const CefString &, CefRefPtr<CefCommandLine> cmd) override
    {
        cmd->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
        cmd->AppendSwitch("disable-background-networking");
        // An off-screen presentation is live even when no window is visible.
        cmd->AppendSwitch("disable-background-timer-throttling");
        cmd->AppendSwitch("disable-renderer-backgrounding");
        cmd->AppendSwitch("disable-backgrounding-occluded-windows");
        cmd->AppendSwitch("disable-gpu"); // CPU off-screen frames are shared with native callers.
    }
    void OnContextCreated(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> ctx) override
    {
        if (frame->IsMain())
            ctx->GetGlobal()->SetValue("doc2obsEvent", CefV8Value::CreateFunction("doc2obsEvent", new Bridge),
                                       V8_PROPERTY_ATTRIBUTE_READONLY);
    }
    IMPLEMENT_REFCOUNTING(App);
};
class Client final : public CefClient,
                     public CefRenderHandler,
                     public CefLifeSpanHandler,
                     public CefRequestHandler,
                     public CefAudioHandler,
                     public CefDevToolsMessageObserver,
                     public CefLoadHandler
{
  public:
    int w, h, fps, id;
    const bool isPreview;
    uint64_t deadline = 0;
    void *mapping;
    std::string url;
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefRegistration> observer;
    bool ended = false, repaint = false, ready = false;
    int channels = 0, rate = 0, screenshotCall = 0;
    int64_t epochOffset;
    std::atomic<bool> mixer{false};
    uint64_t nextTime = 0, nextFrame = 0, remainder = 0;
    Client(int w, int h, int fps, int id, void *map, std::string url)
        : w(w), h(h), fps(fps), id(id), isPreview(id != 0), mapping(map), url(std::move(url))
    {
        if (isPreview)
            deadline = wire::now() + 15000000000ULL;
        using namespace std::chrono;
        epochOffset = int64_t(wire::now()) - duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
    }
#ifdef __APPLE__
    uint64_t nextPublish = 0;
    int compositorRate() const
    {
        // A missed offscreen tick otherwise costs a whole output frame.
        // Give the decoder two opportunities per frame, capped at 60 Hz.
        return isPreview ? fps : std::min(60, fps * 2);
    }
#endif
    bool open()
    {
        CefWindowInfo win;
        win.SetAsWindowless(nullptr);
#ifdef __APPLE__
        // Off-screen helpers have no display link. Drive the live compositor
        // from the same monotonic clock as the frame timestamps.
        win.external_begin_frame_enabled = !isPreview;
#endif
        CefBrowserSettings settings;
#ifdef __APPLE__
        settings.windowless_frame_rate = compositorRate();
#else
        settings.windowless_frame_rate = fps;
#endif
        return CefBrowserHost::CreateBrowser(win, this, url, settings, nullptr, nullptr);
    }
    CefRefPtr<CefRenderHandler> GetRenderHandler() override
    {
        return this;
    }
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override
    {
        return this;
    }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override
    {
        return this;
    }
    CefRefPtr<CefAudioHandler> GetAudioHandler() override
    {
        return this;
    }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override
    {
        return this;
    }
    bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> req, bool,
                        bool) override
    {
        return !frame->IsMain() || req->GetURL().ToString() != url;
    }
    bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString &, const CefString &,
                       CefLifeSpanHandler::WindowOpenDisposition, bool, const CefPopupFeatures &, CefWindowInfo &,
                       CefRefPtr<CefClient> &, CefBrowserSettings &, CefRefPtr<CefDictionaryValue> &, bool *) override
    {
        return true;
    }
    void OnAfterCreated(CefRefPtr<CefBrowser> b) override
    {
        browser = b;
        if (ended)
        {
            b->GetHost()->CloseBrowser(true);
            return;
        }
        if (id)
            observer = b->GetHost()->AddDevToolsMessageObserver(this);
    }
    void OnBeforeClose(CefRefPtr<CefBrowser>) override
    {
        observer = nullptr;
        browser = nullptr;
        ended = true;
    }
    void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus, int code,
                                   const CefString &reason) override
    {
        if (isPreview)
            discardPreview();
        else
            message('R', "CEF renderer exited " + std::to_string(code) + ": " + reason.ToString());
    }
    void discardPreview()
    {
        imageResult({});
        ended = true;
        if (browser)
            browser->GetHost()->CloseBrowser(true);
    }
    void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, ErrorCode code, const CefString &reason,
                     const CefString &) override
    {
        if (code == ERR_ABORTED)
            return;
        message(isPreview ? 'W' : 'E', reason.ToString());
        if (isPreview)
            discardPreview();
    }
    void GetViewRect(CefRefPtr<CefBrowser>, CefRect &rect) override
    {
        rect = CefRect(0, 0, w, h);
    }
    void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList &, const void *bgra, int width,
                 int height) override
    {
        if (id || !ready || type != PET_VIEW || width != w || height != h)
            return;
#ifdef __APPLE__
        const auto paintTime = wire::now();
        if (paintTime + 2000000ULL < nextPublish)
        {
            // Ask for a fresh paint at the deadline even if this was the
            // final update before a pause or a static slide.
            repaint = true;
            return;
        }
#endif
        for (unsigned i = 0; i < wire::slots; i++)
        {
            auto slot = wire::slot(mapping, i, w, h);
            if (!wire::acquire(slot))
                continue;
            memcpy(slot + 1, bgra, size_t(w) * h * 4);
            std::atomic_thread_fence(std::memory_order_seq_cst);
            wire::Frame frame{i, w, h, wire::now()};
            packet('V', &frame, sizeof frame);
#ifdef __APPLE__
            const auto interval = 1000000000ULL / fps;
            nextPublish = (paintTime >= nextPublish + interval ? paintTime : nextPublish) + interval;
#endif
            repaint = false;
            return;
        }
        repaint = true;
    }
    bool GetAudioParameters(CefRefPtr<CefBrowser>, CefAudioParameters &p) override
    {
        p.channel_layout = CEF_CHANNEL_LAYOUT_STEREO;
        p.sample_rate = 48000;
        p.frames_per_buffer = 1024;
        return true;
    }
    void OnAudioStreamStarted(CefRefPtr<CefBrowser>, const CefAudioParameters &p, int count) override
    {
        channels = count;
        rate = p.sample_rate;
    }
    void OnAudioStreamPacket(CefRefPtr<CefBrowser>, const float **planes, int frames, int64_t pts) override
    {
        if (isPreview || mixer || channels != 2)
            return;
        std::vector<float> block(size_t(frames) * 2);
        for (int i = 0; i < frames; i++)
        {
            block[2 * i] = planes[0][i];
            block[2 * i + 1] = planes[1][i];
        }
        wire::Sound sound{frames, channels, rate, uint64_t(epochOffset + pts * 1000000)};
        packet('A', &sound, sizeof sound, block.data(), block.size() * sizeof(float));
    }
    void OnAudioStreamStopped(CefRefPtr<CefBrowser>) override
    {
    }
    void OnAudioStreamError(CefRefPtr<CefBrowser>, const CefString &err) override
    {
        message('W', err.ToString());
    }
    bool OnProcessMessageReceived(CefRefPtr<CefBrowser> b, CefRefPtr<CefFrame> frame, CefProcessId source,
                                  CefRefPtr<CefProcessMessage> msg) override
    {
        if (source != PID_RENDERER || !frame->IsMain() || msg->GetName() != "doc2obs")
            return false;
        if (ended)
            return true;
        auto args = msg->GetArgumentList();
        auto name = args->GetString(0).ToString();
        if (name == "mixer" && !isPreview)
        {
            mixer = true;
            return true;
        }
        if (name == "pcm" && mixer && !isPreview)
        {
            float samples[1024 * 2];
            auto payload = args->GetBinary(1);
            if (!payload || payload->GetData(samples, sizeof samples, 0) != sizeof samples)
                return true;
            const auto frame = uint64_t(args->GetDouble(2));
            // Map the first sample to the video clock. Count samples between
            // discontinuities so IPC scheduling jitter cannot stretch the mix.
            const auto observed = uint64_t(args->GetDouble(3));
            if (!nextTime || frame != nextFrame || observed > nextTime + 100000000ULL)
            {
                nextTime = std::max(observed, nextTime);
                remainder = 0;
            }
            else
            {
                // Worklet time can stop briefly under CPU pressure. Track its
                // offset from the frame clock without passing IPC jitter on
                // to the consumer or stepping a timestamp backwards.
                const auto error = int64_t(observed) - int64_t(nextTime);
                nextTime = uint64_t(int64_t(nextTime) + std::clamp<int64_t>(error / 16, -500000, 500000));
            }
            wire::Sound sound{1024, 2, 48000, nextTime};
            nextFrame = frame + 1024;
            remainder += 1024ULL * 1000000000;
            nextTime += remainder / 48000;
            remainder %= 48000;
            packet('A', &sound, sizeof sound, samples, sizeof samples);
            return true;
        }
        auto value = args->GetString(1);
        if (name == "snapshot" && id)
        {
            auto params = CefDictionaryValue::Create();
            params->SetString("format", "png");
            screenshotCall = b->GetHost()->ExecuteDevToolsMethod(0, "Page.captureScreenshot", params);
            if (!screenshotCall)
                imageResult({});
        }
        else if (name == "state" && !id)
        {
            auto parsed = CefParseJSON(value, JSON_PARSER_RFC);
            if (parsed && parsed->GetType() == VTYPE_LIST)
            {
                auto l = parsed->GetList();
                doc_state s{l->GetInt(0), l->GetInt(1), l->GetInt(2), l->GetInt(3), l->GetInt(4)};
                packet('S', &s, sizeof s);
                if (!ready)
                {
                    ready = true;
                    b->GetHost()->Invalidate(PET_VIEW);
                }
            }
        }
        else if (name == "media" && !id)
            message('M', value.ToString());
        else if (name == "error")
        {
            message(isPreview ? 'W' : 'E', value.ToString());
            if (isPreview)
                discardPreview();
        }
        else if (name == "warning")
            message('W', value.ToString());
        return true;
    }
    void imageResult(const std::vector<char> &png)
    {
        if (!deadline)
            return;
        deadline = 0;
        screenshotCall = 0;
        packet('I', &id, sizeof id, png.data(), png.size());
    }
    void OnDevToolsMethodResult(CefRefPtr<CefBrowser>, int call, bool success, const void *result, size_t size) override
    {
        if (call != screenshotCall)
            return;
        std::vector<char> png;
        if (success)
        {
            auto json = CefParseJSON(std::string(static_cast<const char *>(result), size), JSON_PARSER_RFC);
            if (json && json->GetType() == VTYPE_DICTIONARY)
            {
                auto bytes = CefBase64Decode(json->GetDictionary()->GetString("data"));
                if (bytes)
                {
                    png.resize(bytes->GetSize());
                    bytes->GetData(png.data(), png.size(), 0);
                }
            }
        }
        imageResult(png);
    }
    IMPLEMENT_REFCOUNTING(Client);
};
void runCommand(const std::string &line, CefRefPtr<Client> live, CefRefPtr<Client> &preview)
{
    std::istringstream in(line);
    std::string op;
    in >> op;
    if (!live->browser)
        return;
    if (op == "image")
    {
        int id, page, step, w, h;
        if (!(in >> id >> page >> step >> w >> h))
            return;
        // Reuse a dedicated preview browser so navigation never interrupts live playback.
        auto url = live->url.substr(0, live->url.find('#')) + "?image=" + std::to_string(wire::now()) + "#page=" + std::to_string(page) +
                   "&step=" + std::to_string(step);
        if (preview && preview->browser && !preview->ended)
        {
            preview->deadline = wire::now() + 15000000000ULL;
            preview->id = id;
            preview->w = w;
            preview->h = h;

            preview->browser->GetHost()->WasResized();
            auto js = "window.previewPage(" + std::to_string(page) + "," + std::to_string(step) +
                      ").catch(e=>window.doc2obsEvent('error',String(e)))";
            preview->browser->GetMainFrame()->ExecuteJavaScript(js, preview->url, 0);
            return;
        }
        preview = new Client(w, h, 30, id, nullptr, url);
        if (!preview->open())
            preview->imageResult({});
    }
    else if (op == "click")
    {
        CefMouseEvent e;
        if (!(in >> e.x >> e.y))
            return;
        auto host = live->browser->GetHost();
        host->SendMouseClickEvent(e, MBT_LEFT, false, 1);
        host->SendMouseClickEvent(e, MBT_LEFT, true, 1);
    }
    else if (op == "next" || op == "prev" || op == "page" || op == "goto")
    {
        int page = 0, step = 0;
        if (op == "goto" && !(in >> page >> step))
            return;
        auto js = "window.documentControl('" + op + "'," + std::to_string(page) + "," + std::to_string(step) + ")";
        live->browser->GetMainFrame()->ExecuteJavaScript(js, live->url, 0);
    }
}
} // namespace
#ifdef _WIN32
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int)
{
    CefMainArgs args(instance);
    CefScopedSandboxInfo sandbox;
    CefRefPtr<App> app = new App;
    int exitCode = CefExecuteProcess(args, app, sandbox.sandbox_info());
    if (exitCode >= 0)
        return exitCode;
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc != 7)
        return 2;
    CefSettings settings;
    settings.windowless_rendering_enabled = true;
    settings.log_severity = LOGSEVERITY_WARNING;
    CefString(&settings.root_cache_path) = argv[6];
    CefString(&settings.log_file) = std::wstring(argv[6]) + L".log";
    int w = _wtoi(argv[3]), h = _wtoi(argv[4]), fps = _wtoi(argv[5]);
    auto map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, argv[2]);
    if (!map)
        return 3;
    auto view = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!view)
        return 3;
    std::string url = CefString(argv[1]).ToString();
    LocalFree(argv);
    if (!CefInitialize(args, settings, app, sandbox.sandbox_info()))
        return 4;
#else
int main(int argc, char **argv)
{
    CefScopedLibraryLoader loader;
    CefMainArgs args(argc, argv);
    if (std::string(argv[0]).find(" Helper") != std::string::npos)
    {
        CefScopedSandboxContext sandbox;
        if (!sandbox.Initialize(argc, argv) || !loader.LoadInHelper())
            return 1;
        PlaybackActivity activity;
        return CefExecuteProcess(args, new App, nullptr);
    }
    if (argc != 7 || !loader.LoadInMain())
        return 2;
    PlaybackActivity activity;
    [DocumentApplication sharedApplication];
    CefSettings settings;
    settings.windowless_rendering_enabled = true;
    settings.log_severity = LOGSEVERITY_WARNING;
    CefString(&settings.root_cache_path) = argv[6];
    CefString(&settings.log_file) = std::string(argv[6]) + ".log";
    int w = atoi(argv[3]), h = atoi(argv[4]), fps = atoi(argv[5]);
    int map = open(argv[2], O_RDWR | O_CLOEXEC);
    if (map < 0)
        return 3;
    auto view = mmap(nullptr, wire::map_size(w, h), PROT_READ | PROT_WRITE, MAP_SHARED, map, 0);
    close(map);
    if (view == MAP_FAILED)
        return 3;
    std::string url = argv[1];
    CefRefPtr<App> app = new App;
    if (!CefInitialize(args, settings, app, nullptr))
        return 4;
#endif
    if (!bundle::mount(url))
        return 6;
    CefRefPtr<Client> live = new Client(w, h, fps, 0, view, url), preview;
    if (!live->open())
        return 5;
    std::string input;
#ifdef _WIN32
    HANDLE pipe = GetStdHandle(STD_INPUT_HANDLE);
#else
    pollfd pipe{STDIN_FILENO, POLLIN, 0};
    const auto period = 1000000000ULL / live->compositorRate();
    uint64_t nextTick = 0;
#endif
    for (;;)
    {
#ifdef _WIN32
        CefDoMessageLoopWork();
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr))
            break;
        if (available)
        {
            char bytes[4096];
            DWORD n = 0;
            if (!ReadFile(pipe, bytes, std::min<DWORD>(available, sizeof bytes), &n, nullptr))
                break;
#else
        @autoreleasepool {
            const auto now = wire::now();
            if (live->browser && now >= nextTick)
            {
                if (live->repaint && now + 2000000ULL >= live->nextPublish)
                {
                    live->repaint = false;
                    live->browser->GetHost()->Invalidate(PET_VIEW);
                }
                live->browser->GetHost()->SendExternalBeginFrame();
                nextTick = (now - nextTick >= period ? now : nextTick) + period;
            }
            CefDoMessageLoopWork();
        }
        if (poll(&pipe, 1, 2) > 0)
        {
            char bytes[4096];
            auto n = read(pipe.fd, bytes, sizeof bytes);
            if (n <= 0)
                break;
#endif
            input.append(bytes, n);
            size_t pos;
            while ((pos = input.find('\n')) != std::string::npos)
            {
                runCommand(input.substr(0, pos), live, preview);
                input.erase(0, pos + 1);
            }
        }
        if (preview && preview->deadline && wire::now() > preview->deadline)
            preview->discardPreview();
#ifdef _WIN32
        if (live->repaint && live->browser)
            live->browser->GetHost()->Invalidate(PET_VIEW);
        Sleep(2);
#endif
    }
    if (preview && preview->browser)
        preview->browser->GetHost()->CloseBrowser(true);
    if (live->browser)
        live->browser->GetHost()->CloseBrowser(true);
    while (!live->ended || (preview && preview->browser))
    {
        CefDoMessageLoopWork();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    live = nullptr;
    preview = nullptr;
    CefShutdown();
#ifdef _WIN32
    UnmapViewOfFile(view);
    CloseHandle(map);
#else
    munmap(view, wire::map_size(w, h));
#endif
    return 0;
}
