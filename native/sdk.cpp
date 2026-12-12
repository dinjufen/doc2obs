#include "doc2obs.h"
#ifdef _WIN32
#include "process.hpp"
#include <objbase.h>
#include <shlwapi.h>
#else
#include "mac-process.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

#ifdef _WIN32
static std::wstring unique_name()
{
    GUID id{};
    if (FAILED(CoCreateGuid(&id)))
        throw std::runtime_error("GUID allocation failed");
    wchar_t text[40];
    StringFromGUID2(id, text, 40);
    return text;
}
#endif
static std::string contents(const fs::path &p)
{
    std::ifstream in(p, std::ios::binary);
    std::string data(65536, '\0');
    in.read(data.data(), data.size());
    data.resize(size_t(in.gcount()));
    return data;
}
struct RendererLost : std::runtime_error
{
    using std::runtime_error::runtime_error;
};
struct doc_session
{
    doc_callbacks cb{};
    fs::path runtime, file;
    int w, h, fps;
    int resumePage = 0, resumeStep = 0;
    std::string liveUrl(const std::string &url) const
    {
        if (resumePage <= 0)
            return url;
        return url + "#resume=" + std::to_string(resumePage) + "&step=" + std::to_string(resumeStep);
    }
#ifdef _WIN32
    Handle job, mapping;
#endif
    void *view = nullptr;
    std::mutex mutex;
    doc_state state{};
    bool stopped = false, finished = false;
    int pendingImage = 0;
    std::deque<std::string> commands;
    std::thread thread;
    ~doc_session()
    {
        {
            std::lock_guard lock(mutex);
            stopped = true;
#ifdef _WIN32
            if (job.value)
                TerminateJobObject(job.value, 0);
#endif
        }
        if (thread.joinable())
            thread.join();
        unmap();
    }
    void unmap()
    {
        if (!view)
            return;
#ifdef _WIN32
        UnmapViewOfFile(view);
        mapping.reset();
#else
        munmap(view, wire::map_size(w, h));
#endif
        view = nullptr;
    }
    void event(const char *kind, const std::string &s)
    {
        if (cb.event)
            cb.event(cb.user, kind, s.c_str());
    }
#ifdef _WIN32
    void start(Child &c, const fs::path &exe, const std::vector<std::wstring> &args, HANDLE log)
    {
        std::lock_guard lock(mutex);
        if (stopped)
            throw std::runtime_error("closed");
        c.start(exe, args, job.value, log);
    }
#endif
    int enqueue(std::string line, int target = 0, int request = 0)
    {
        std::lock_guard lock(mutex);
        if (stopped || finished || !state.pages || target > state.pages || commands.size() >= 64 ||
            (request && pendingImage))
            return 0;
        if (request)
            pendingImage = request;
        commands.push_back(std::move(line) + "\n");
        return 1;
    }
    void deliver(unsigned type, const char *data, size_t size)
    {
        if (type == 'V' && size == sizeof(wire::Frame))
        {
            wire::Frame f;
            memcpy(&f, data, size);
            if (f.slot >= wire::slots || f.width != w || f.height != h)
                throw std::runtime_error("unexpected video format");
            auto slot = wire::slot(view, f.slot, w, h);
            doc_frame frame{reinterpret_cast<uint8_t *>(slot + 1), w, h, w * 4, f.time};
            if (cb.video)
                cb.video(cb.user, &frame);
            wire::release(slot);
        }
        else if (type == 'A' && size >= sizeof(wire::Sound))
        {
            wire::Sound a;
            memcpy(&a, data, sizeof a);
            if (a.frames < 1 || a.channels != 2 || size != sizeof a + size_t(a.frames) * 8)
                throw std::runtime_error("invalid PCM packet");
            std::vector<float> samples(size_t(a.frames) * a.channels);
            std::memcpy(samples.data(), data + sizeof a, samples.size() * sizeof(float));
            doc_audio audio{samples.data(), a.frames, a.channels, a.rate, a.time};
            if (cb.audio)
                cb.audio(cb.user, &audio);
        }
        else if (type == 'S' && size == sizeof(doc_state))
        {
            doc_state next;
            memcpy(&next, data, size);
            {
                std::lock_guard lock(mutex);
                state = next;
            }
            if (cb.state)
                cb.state(cb.user, &next);
        }
        else if (type == 'I' && size >= sizeof(int))
        {
            int id;
            memcpy(&id, data, sizeof id);
            {
                std::lock_guard lock(mutex);
                if (id != pendingImage || !id)
                    return;
                pendingImage = 0;
            }
            if (cb.image)
                cb.image(cb.user, id, reinterpret_cast<const uint8_t *>(data + sizeof id), uint32_t(size - sizeof id));
        }
        else if (type == 'R')
            throw RendererLost(std::string(data, size));
        else if (type == 'E')
            throw std::runtime_error(std::string(data, size));
        else if (type == 'M' || type == 'W')
            event(type == 'M' ? "media" : "warning", {data, size});
    }
    void receive(std::vector<char> &bytes, const char *buffer, size_t n)
    {
        bytes.insert(bytes.end(), buffer, buffer + n);
        size_t used = 0;
        while (bytes.size() - used >= sizeof(wire::Header))
        {
            wire::Header hdr;
            memcpy(&hdr, bytes.data() + used, sizeof hdr);
            if (hdr.size > 80 * 1024 * 1024)
                throw std::runtime_error("Invalid renderer packet");
            if (bytes.size() - used - sizeof hdr < hdr.size)
                break;
            deliver(hdr.kind, bytes.data() + used + sizeof hdr, hdr.size);
            used += sizeof hdr + hdr.size;
        }
        bytes.erase(bytes.begin(), bytes.begin() + used);
    }
#ifdef __APPLE__
    void runMac();
#endif
    void worker()
    {
        for (int attempt = 0; ; ++attempt)
        {
            try
            {
                run();
                return;
            }
            catch (const std::exception &e)
            {
                unmap();
                int pending;
                bool retry;
                {
                    std::lock_guard lock(mutex);
                    if (stopped)
                        return;
                    retry = attempt == 0 && state.pages && dynamic_cast<const RendererLost *>(&e);
                    finished = !retry;
                    resumePage = state.page;
                    resumeStep = state.step;
                    state = {};
                    commands.clear();
                    pending = std::exchange(pendingImage, 0);
                }
                if (pending && cb.image)
                    cb.image(cb.user, pending, nullptr, 0);
                event(retry ? "recovering" : "error", e.what());
                if (!retry)
                    return;
            }
        }
    }
    void run()
    {
#ifdef _WIN32
        const auto id = unique_name();
        const auto temp = fs::temp_directory_path() / (L"doc2obs-" + id);
        fs::create_directories(temp);
        struct Temp
        {
            fs::path p;
            ~Temp()
            {
                std::error_code e;
                // Chromium's cache files can remain mapped briefly even when
                // job accounting already reports no active processes.
                const auto until = GetTickCount64() + 750;
                for (DWORD delay = 5; ; delay = std::min<DWORD>(delay * 2, 100))
                {
                    fs::remove_all(p, e);
                    if (!e || GetTickCount64() >= until)
                        return;
                    Sleep(delay);
                }
            }
        } cleaner{temp};
        Child renderer;
        // TerminateJobObject is asynchronous. Drain CEF helpers before deleting their profile.
        struct Drain
        {
            HANDLE job;
            Child &renderer;
            ~Drain()
            {
                TerminateJobObject(job, 0);
                if (renderer.process.value)
                    WaitForSingleObject(renderer.process.value, 750);
                JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
                const auto until = GetTickCount64() + 1500;
                while (QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof info, nullptr)
                       && info.ActiveProcesses && GetTickCount64() < until)
                    Sleep(5);
            }
        } drain{job.value, renderer};
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        Handle log(CreateFileW((temp / L"runtime.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                               CREATE_ALWAYS, 0, nullptr));
        check(log.value != INVALID_HANDLE_VALUE, "runtime log");
        std::string url;
        DWORD code = 0;
        if (file.filename() == L"stage.html")
        {
            if (!fs::exists(file) || !fs::exists(file.parent_path() / L"manifest.json"))
                throw std::runtime_error("Incomplete document bundle");
            wchar_t text[32768];
            DWORD length = 32768;
            if (FAILED(UrlCreateFromPathW(file.c_str(), text, &length, 0)))
                throw std::runtime_error("Invalid bundle path");
            url = fs::path(text).u8string();
        }
        else
        {
            event("loading", "convert");
            Child converter;
            start(converter, runtime / L"node.exe",
                  {(runtime / L"converter/convert.mjs").wstring(), file.wstring(), (temp / L"url").wstring(),
                   (fs::temp_directory_path() / L"doc2obs-cache").wstring()},
                  log.value);
            // Tools may print diagnostics to stdout. Drain them during conversion.
            char buffer[65536];
            DWORD n;
            std::string lines;
            while (ReadFile(converter.output.value, buffer, sizeof buffer, &n, nullptr) && n)
            {
                lines.append(buffer, n);
                size_t end;
                while ((end = lines.find('\n')) != std::string::npos)
                {
                    auto line = lines.substr(0, end);
                    lines.erase(0, end + 1);
                    if (line.rfind("doc2obs-progress ", 0) == 0)
                        event("progress", line.substr(17));
                }
                if (lines.size() > 65536)
                    lines.clear();
            }
            WaitForSingleObject(converter.process.value, INFINITE);
            GetExitCodeProcess(converter.process.value, &code);
            if (code || (url = contents(temp / L"url")).empty())
                throw std::runtime_error("Conversion failed: " + contents(temp / L"runtime.log"));
        }
        const std::wstring mapName = L"Local\\doc2obs-" + id;
        mapping.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(wire::map_size(w, h)),
                                         mapName.c_str()));
        check(mapping.value != nullptr, "video mapping");
        view = MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, 0);
        check(view != nullptr, "map video");
        event("loading", "render");
        start(renderer, runtime / L"renderer/doc2obs-render.exe",
              {fs::u8path(liveUrl(url)).wstring(), mapName, std::to_wstring(w), std::to_wstring(h), std::to_wstring(fps),
               (temp / L"cef").wstring()},
              log.value);
        char buffer[65536];
        DWORD n;
        std::vector<char> bytes;
        for (;;)
        {
            std::deque<std::string> send;
            {
                std::lock_guard lock(mutex);
                if (stopped)
                    return;
                send.swap(commands);
            }
            for (auto &line : send)
                if (!wire::write_all(renderer.input.value, line.data(), line.size()))
                    throw RendererLost("Renderer control channel closed");
            DWORD available = 0;
            if (!PeekNamedPipe(renderer.output.value, nullptr, 0, nullptr, &available, nullptr))
                break;
            if (!available)
            {
                if (WaitForSingleObject(renderer.process.value, 2) == WAIT_OBJECT_0)
                    break;
                continue;
            }
            if (!ReadFile(renderer.output.value, buffer, std::min<DWORD>(available, sizeof buffer), &n, nullptr))
                break;
            receive(bytes, buffer, n);
        }
        GetExitCodeProcess(renderer.process.value, &code);
        throw RendererLost("Renderer exited " + std::to_string(code) + ": " + contents(temp / L"runtime.log") +
                                 contents(temp / L"cef.log"));
#else
        runMac();
#endif
    }
};

#ifdef __APPLE__
void doc_session::runMac()
{
    auto pattern = (fs::temp_directory_path() / "doc2obs-XXXXXX").string();
    check(mkdtemp(pattern.data()) != nullptr, "session directory");
    const fs::path temp(pattern);
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{temp};
    const auto log = temp / "runtime.log";
    auto cancelled = [&] {
        std::lock_guard lock(mutex);
        return stopped;
    };
    char buffer[65536];
    event("loading", "convert");
    {
        Child converter;
        converter.start(runtime / "node", {(runtime / "converter/convert.mjs").string(), file.string(),
                        (temp / "url").string(), (fs::temp_directory_path() / "doc2obs-cache").string()}, log);
        std::string lines;
        pollfd fd{converter.channel.fd, POLLIN, 0};
        while (!cancelled())
        {
            auto ready = poll(&fd, 1, 50);
            if (ready == 0 || (ready < 0 && errno == EINTR))
                continue;
            check(ready > 0, "converter poll");
            auto n = read(fd.fd, buffer, sizeof buffer);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                break;
            lines.append(buffer, n);
            size_t end;
            while ((end = lines.find('\n')) != std::string::npos)
            {
                if (lines.compare(0, 17, "doc2obs-progress ") == 0)
                    event("progress", lines.substr(17, end - 17));
                lines.erase(0, end + 1);
            }
            if (lines.size() > 65536)
                lines.clear();
        }
        if (cancelled())
            return;
        int status = 0;
        pid_t done;
        for (;;)
        {
            done = waitpid(converter.pid, &status, WNOHANG);
            if (done > 0 || (done < 0 && errno != EINTR))
                break;
            if (cancelled())
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (done > 0)
            converter.pid = -1;
        if (done < 0 || !WIFEXITED(status) || WEXITSTATUS(status))
            throw std::runtime_error("Conversion failed: " + contents(log));
    }
    const auto url = contents(temp / "url");
    check(!url.empty(), "Missing document URL");
    const auto name = temp / "frames";
    Descriptor fileMap(open(name.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600));
    const auto size = wire::map_size(w, h);
    check(fileMap.fd >= 0 && ftruncate(fileMap.fd, size) == 0, "allocate video mapping");
    auto memory = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fileMap.fd, 0);
    check(memory != MAP_FAILED, "map video frames");
    view = memory;
    event("loading", "render");
    Child renderer;
    renderer.start(runtime / "renderer/doc2obs-render.app/Contents/MacOS/doc2obs-render",
                   {liveUrl(url), name.string(), std::to_string(w), std::to_string(h), std::to_string(fps),
                    (temp / "cef").string()}, log);
    pollfd fd{renderer.channel.fd, POLLIN, 0};
    std::vector<char> bytes;
    while (!cancelled())
    {
        std::deque<std::string> send;
        {
            std::lock_guard lock(mutex);
            send.swap(commands);
        }
        for (const auto &line : send)
            if (!wire::write_all(fd.fd, line.data(), line.size()))
                throw RendererLost("Renderer channel closed");
        auto ready = poll(&fd, 1, 5);
        if (ready == 0 || (ready < 0 && errno == EINTR))
            continue;
        if (ready < 0)
            throw RendererLost("Renderer poll failed");
        auto n = read(fd.fd, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            throw RendererLost("Renderer exited: " + contents(log) + contents(temp / "cef.log"));
        receive(bytes, buffer, n);
    }
}
#endif

doc_session *doc_open(const char *runtime, const char *file, int w, int h, int fps, const doc_callbacks *cb)
{
    return doc_open_at(runtime, file, w, h, fps, 0, 0, cb);
}
doc_session *doc_open_at(const char *runtime, const char *file, int w, int h, int fps, int page, int step,
                         const doc_callbacks *cb)
{
    if (page < 0 || step < 0 || !runtime || !file || !cb || cb->size != sizeof(*cb) || w < 1 || h < 1 ||
        w > 4096 || h > 4096 || fps < 1 || fps > 60)
        return nullptr;
    try
    {
        auto s = std::make_unique<doc_session>();
        s->runtime = fs::absolute(fs::u8path(runtime));
        s->file = fs::absolute(fs::u8path(file));
        s->cb = *cb;
        s->w = w;
        s->h = h;
        s->fps = fps;
        s->resumePage = page;
        s->resumeStep = step;
#ifdef _WIN32
        s->job.reset(CreateJobObjectW(nullptr, nullptr));
        check(s->job.value != nullptr, "job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
        lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(SetInformationJobObject(s->job.value, JobObjectExtendedLimitInformation, &lim, sizeof lim), "job limit");
#endif
        s->thread = std::thread(&doc_session::worker, s.get());
        return s.release();
    }
    catch (...)
    {
        return nullptr;
    }
}
void doc_close(doc_session *s)
{
    delete s;
}
doc_state doc_get_state(doc_session *s)
{
    if (!s)
        return {};
    std::lock_guard lock(s->mutex);
    return s->state;
}
int doc_next_step(doc_session *s)
{
    return s && s->enqueue("next");
}
int doc_prev_step(doc_session *s)
{
    return s && s->enqueue("prev");
}
int doc_next_page(doc_session *s)
{
    return s && s->enqueue("page");
}
int doc_goto(doc_session *s, int page, int step)
{
    return s && page > 0 && step >= 0 && s->enqueue("goto " + std::to_string(page) + " " + std::to_string(step), page);
}
int doc_click(doc_session *s, int x, int y)
{
    return s && x >= 0 && y >= 0 && x < s->w && y < s->h &&
           s->enqueue("click " + std::to_string(x) + " " + std::to_string(y));
}
int doc_page_image(doc_session *s, int id, int page, int step, int w, int h)
{
    if (!s || id <= 0 || page < 1 || step < -1 || w < 1 || h < 1 || w > 4096 || h > 4096)
        return 0;
    std::ostringstream msg;
    msg << "image " << id << " " << page << " " << step << " " << w << " " << h;
    return s->enqueue(msg.str(), page, id);
}
