#include "doc2obs.h"
#include "process.hpp"
#include <algorithm>
#include <atomic>
#include <deque>
#include <fstream>
#include <mutex>
#include <objbase.h>
#include <shlwapi.h>
#include <sstream>
#include <thread>

static std::wstring unique_name()
{
    GUID id{};
    if (FAILED(CoCreateGuid(&id)))
        throw std::runtime_error("GUID allocation failed");
    wchar_t text[40];
    StringFromGUID2(id, text, 40);
    return text;
}
static std::string contents(const fs::path &p)
{
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
struct doc_session
{
    doc_callbacks cb{};
    fs::path runtime, file;
    int w, h, fps;
    Handle job, mapping;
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
            if (job.value)
                TerminateJobObject(job.value, 0);
        }
        if (thread.joinable())
            thread.join();
        if (view)
            UnmapViewOfFile(view);
    }
    void event(const char *kind, const std::string &s)
    {
        if (cb.event)
            cb.event(cb.user, kind, s.c_str());
    }
    void start(Child &c, const fs::path &exe, const std::vector<std::wstring> &args, HANDLE log)
    {
        std::lock_guard lock(mutex);
        if (stopped)
            throw std::runtime_error("closed");
        c.start(exe, args, job.value, log);
    }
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
            InterlockedExchange(&slot->busy, 0);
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
                pendingImage = 0;
            }
            if (cb.image)
                cb.image(cb.user, id, reinterpret_cast<const uint8_t *>(data + sizeof id), uint32_t(size - sizeof id));
        }
        else if (type == 'M' || type == 'E' || type == 'W')
            event(type == 'M' ? "media" : type == 'E' ? "error" : "warning", {data, size});
    }
    void run()
    {
        const auto id = unique_name();
        const auto temp = fs::temp_directory_path() / (L"doc2obs-" + id);
        fs::create_directories(temp);
        struct Temp
        {
            fs::path p;
            ~Temp()
            {
                std::error_code e;
                fs::remove_all(p, e);
            }
        } cleaner{temp};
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
        Child renderer;
        event("loading", "render");
        start(renderer, runtime / L"renderer/doc2obs-render.exe",
              {fs::u8path(url).wstring(), mapName, std::to_wstring(w), std::to_wstring(h), std::to_wstring(fps),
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
                    throw std::runtime_error("Renderer control channel closed");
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
        GetExitCodeProcess(renderer.process.value, &code);
        throw std::runtime_error("Renderer exited " + std::to_string(code) + ": " + contents(temp / L"runtime.log") +
                                 contents(temp / L"cef.log"));
    }
};

doc_session *doc_open(const char *runtime, const char *file, int w, int h, int fps, const doc_callbacks *cb)
{
    if (!runtime || !file || !cb || cb->size != sizeof(*cb) || w < 1 || h < 1 || w > 4096 || h > 4096 || fps < 1 ||
        fps > 60)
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
        s->job.reset(CreateJobObjectW(nullptr, nullptr));
        check(s->job.value != nullptr, "job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
        lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(SetInformationJobObject(s->job.value, JobObjectExtendedLimitInformation, &lim, sizeof lim), "job limit");
        s->thread = std::thread([p = s.get()] {
            try
            {
                p->run();
            }
            catch (const std::exception &e)
            {
                int pending;
                {
                    std::lock_guard lock(p->mutex);
                    if (p->stopped)
                        return;
                    p->finished = true;
                    pending = p->pendingImage;
                    p->state = {};
                }
                if (pending && p->cb.image)
                    p->cb.image(p->cb.user, pending, nullptr, 0);
                p->event("error", e.what());
            }
        });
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
