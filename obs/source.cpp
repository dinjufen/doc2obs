#include "panel-api.hpp"
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <obs-module.h>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
extern "C" void install_document_panel(const PanelApi *);
extern "C" void remove_document_panel();
#endif
OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_description(void)
{
    return "Local documents, slide builds and embedded media";
}
struct Source
{
    obs_source_t *source;
    std::mutex lock, updateLock;
    int page = 0, step = 0;
    bool reload = false;
    std::string path;
    int width = 0, height = 0, fps = 0;
    uint64_t generation = 0;
    bool failed = false;
    int last_request = 0, completed_request = 0;
    std::vector<uint8_t> image;
    doc_session *session = nullptr;
    explicit Source(obs_source_t *s) : source(s)
    {
    }
    ~Source()
    {
        doc_close(session);
    }
};
static void video(void *data, const doc_frame *frame)
{
    obs_source_frame f{};
    f.data[0] = const_cast<uint8_t *>(frame->bgra);
    f.linesize[0] = frame->stride;
    f.width = frame->width;
    f.height = frame->height;
    f.timestamp = frame->timestamp_ns;
    f.format = VIDEO_FORMAT_BGRA;
    obs_source_output_video(static_cast<Source *>(data)->source, &f);
}
static void audio(void *data, const doc_audio *audio)
{
    obs_source_audio a{};
    a.data[0] = reinterpret_cast<const uint8_t *>(audio->interleaved);
    a.frames = audio->frames;
    a.samples_per_sec = audio->sample_rate;
    a.timestamp = audio->timestamp_ns;
    a.format = AUDIO_FORMAT_FLOAT;
    a.speakers = SPEAKERS_STEREO;
    obs_source_output_audio(static_cast<Source *>(data)->source, &a);
}
static void event(void *data, const char *kind, const char *payload)
{
    auto *s = static_cast<Source *>(data);
    if (!strcmp(kind, "error"))
    {
        std::lock_guard guard(s->lock);
        s->failed = true;
    }
    if (!strcmp(kind, "media"))
    {
        calldata_t cd{};
        calldata_set_string(&cd, "json", payload);
        signal_handler_signal(obs_source_get_signal_handler(s->source), "document_media", &cd);
        calldata_free(&cd);
    }
    else
        blog(!strcmp(kind, "error") ? LOG_ERROR : LOG_INFO, "[doc2obs] %s: %s", kind, payload);
}
static void update(void *data, obs_data_t *settings)
{
    auto *s = static_cast<Source *>(data);
    // A close joins callbacks that use lock. Serialize replacement separately.
    std::lock_guard updating(s->updateLock);
    std::string path = obs_data_get_string(settings, "file");
    int w = int(obs_data_get_int(settings, "width")), h = int(obs_data_get_int(settings, "height")),
        fps = int(obs_data_get_int(settings, "fps"));
    doc_session *old = nullptr;
    {
        std::lock_guard guard(s->lock);
        if (!s->reload && !s->failed && s->path == path && s->width == w && s->height == h && s->fps == fps)
            return;
        ++s->generation;
        s->reload = false;
        std::swap(old, s->session);
    }
    doc_close(old);
    obs_source_output_video(s->source, nullptr);
    std::lock_guard guard(s->lock);
    s->failed = false;
    s->completed_request = 0;
    s->image.clear();
    if (path != s->path)
    {
        const bool restoring = s->generation == 1 && path == obs_data_get_string(settings, "resume_file");
        s->page = restoring ? int(obs_data_get_int(settings, "resume_page")) : 0;
        s->step = restoring ? int(obs_data_get_int(settings, "resume_step")) : 0;
        if (s->page <= 0 || s->step < 0)
            s->page = s->step = 0;
    }
    s->path = path;
    s->width = w;
    s->height = h;
    s->fps = fps;
    if (path.empty())
        return;
    doc_callbacks cb{};
    cb.state = [](void *data, const doc_state *position) {
        auto *s = static_cast<Source *>(data);
        std::lock_guard guard(s->lock);
        s->page = position->page;
        s->step = position->step;
    };
    cb.size = sizeof cb;
    cb.user = s;
    cb.image = [](void *data, int id, const uint8_t *png, uint32_t size) {
        auto *s = static_cast<Source *>(data);
        std::lock_guard guard(s->lock);
        s->image.clear();
        if (size)
            s->image.assign(png, png + size);
        s->completed_request = id;
    };
    cb.video = video;
    cb.audio = audio;
    cb.event = event;
    s->session = doc_open_at(obs_get_module_data_path(obs_current_module()), path.c_str(), w, h, fps,
                             s->page, s->step, &cb);
    if (!s->session)
        blog(LOG_ERROR, "[doc2obs] Could not open native session");
}
static void hotkey(void *data, obs_hotkey_id, obs_hotkey_t *key, bool pressed)
{
    if (!pressed)
        return;
    auto *s = static_cast<Source *>(data);
    std::lock_guard guard(s->lock);
    if (!strcmp(obs_hotkey_get_name(key), "doc2obs.next"))
        doc_next_step(s->session);
    else
        doc_prev_step(s->session);
}
static void *create(obs_data_t *d, obs_source_t *source)
{
    auto *s = new Source(source);
    // Static slides generate no frames. Do not queue that idle interval
    // ahead of the next animation or movie while PCM is already live.
    obs_source_set_async_unbuffered(source, true);
    signal_handler_add(obs_source_get_signal_handler(source), "void document_media(string json)");
    obs_hotkey_register_source(source, "doc2obs.next", "文档下一步", hotkey, s);
    obs_hotkey_register_source(source, "doc2obs.prev", "文档上一步", hotkey, s);
    update(s, d);
    return s;
}
static bool control(obs_properties_t *, obs_property_t *p, void *data)
{
    auto *s = static_cast<Source *>(data);
    if (!s)
        return false;
    if (!strcmp(obs_property_name(p), "reload"))
    {
        {
            std::lock_guard guard(s->lock);
            s->reload = true;
        }
        obs_source_update(s->source, nullptr);
        return false;
    }
    auto *settings = obs_source_get_settings(s->source);
    int target = int(obs_data_get_int(settings, "target"));
    obs_data_release(settings);
    std::lock_guard guard(s->lock);
    auto name = obs_property_name(p);
    if (!strcmp(name, "next"))
        doc_next_step(s->session);
    else if (!strcmp(name, "prev"))
        doc_prev_step(s->session);
    else
        doc_goto(s->session, target, 0);
    return false;
}
static obs_properties_t *properties(void *data)
{
    auto *p = obs_properties_create();
    auto *s = static_cast<Source *>(data);
    obs_properties_add_path(
        p, "file", "本地文档", OBS_PATH_FILE,
        "Documents (*.doc *.docx *.pdf *.ppt *.pptx *.pps *.ppsx *.potx *.pptm *.odp *.odt *.rtf);;All files (*.*)",
        nullptr);
    obs_properties_add_button2(p, "reload", "重新加载文档", control, s);
    doc_state pos{};
    if (s)
    {
        std::lock_guard guard(s->lock);
        pos = doc_get_state(s->session);
    }
    auto label = "当前页 " + std::to_string(pos.page) + " / " + std::to_string(pos.pages);
    obs_properties_add_text(p, "position", label.c_str(), OBS_TEXT_INFO);
    obs_properties_add_button2(p, "prev", "上一步", control, s);
    obs_properties_add_button2(p, "next", "下一步", control, s);
    obs_properties_add_int(p, "target", "目标页码", 1, pos.pages ? pos.pages : 100000, 1);
    obs_properties_add_button2(p, "goto", "跳转", control, s);
    obs_properties_add_int(p, "width", "宽度", 1, 4096, 1);
    obs_properties_add_int(p, "height", "高度", 1, 4096, 1);
    obs_properties_add_int(p, "fps", "最高帧率", 1, 60, 1);
    return p;
}
bool obs_module_load()
{
    obs_source_info i{};
    i.id = "doc2obs_source";
    i.type = OBS_SOURCE_TYPE_INPUT;
    i.output_flags = OBS_SOURCE_ASYNC_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_INTERACTION;
    i.get_name = [](void *) { return "本地文档 (doc2obs)"; };
    i.create = create;
    i.destroy = [](void *s) { delete static_cast<Source *>(s); };
    i.update = update;
    i.save = [](void *data, obs_data_t *settings) {
        auto *s = static_cast<Source *>(data);
        std::lock_guard guard(s->lock);
        obs_data_set_string(settings, "resume_file", s->path.c_str());
        obs_data_set_int(settings, "resume_page", s->page);
        obs_data_set_int(settings, "resume_step", s->step);
    };
    i.get_properties = properties;
    i.get_defaults = [](obs_data_t *d) {
        obs_data_set_default_int(d, "width", 1280);
        obs_data_set_default_int(d, "height", 720);
        obs_data_set_default_int(d, "fps", 30);
        obs_data_set_default_int(d, "target", 1);
    };
    i.mouse_click = [](void *data, const obs_mouse_event *e, int32_t button, bool up, uint32_t) {
        if (up && button == MOUSE_LEFT)
        {
            auto *s = static_cast<Source *>(data);
            std::lock_guard guard(s->lock);
            doc_click(s->session, e->x, e->y);
        }
    };
    obs_register_source(&i);
    blog(LOG_INFO, "doc2obs: module registered");
    return true;
}

static Source *instance(obs_source_t *source)
{
    return static_cast<Source *>(obs_obj_get_data(source));
}
static const PanelApi panel_api{
    [](obs_source_t *source) -> PanelState {
        auto *s = instance(source);
        if (!s)
            return {};
        std::lock_guard guard(s->lock);
        return {doc_get_state(s->session), s->generation, !s->path.empty(),
                s->failed || (!s->path.empty() && !s->session)};
    },
    [](obs_source_t *source, uint64_t generation, Navigation action, int page) {
        auto *s = instance(source);
        if (!s)
            return;
        std::lock_guard guard(s->lock);
        if (s->generation != generation)
            return;
        switch (action)
        {
        case Navigation::previous:
            doc_prev_step(s->session);
            break;
        case Navigation::next:
            doc_next_step(s->session);
            break;
        case Navigation::jump:
            doc_goto(s->session, page, 0);
            break;
        }
    },
    [](obs_source_t *source, uint64_t generation, int page) {
        auto *s = instance(source);
        if (!s)
            return 0;
        std::lock_guard guard(s->lock);
        if (s->generation != generation)
            return 0;
        int id = s->last_request == std::numeric_limits<int>::max() ? 1 : s->last_request + 1;
        if (!doc_page_image(s->session, id, page, -1, 288, 162))
            return 0;
        s->last_request = id;
        s->completed_request = 0;
        return id;
    },
    [](obs_source_t *source, int request, void *context, void (*copy)(void *, const uint8_t *, size_t)) {
        auto *s = instance(source);
        if (!s)
            return false;
        std::vector<uint8_t> png;
        {
            std::lock_guard guard(s->lock);
            if (s->completed_request != request)
                return false;
            s->completed_request = 0;
            png.swap(s->image);
        }
        copy(context, png.data(), png.size());
        return true;
    }};
#ifdef _WIN32
static HMODULE panel_module;
void obs_module_post_load()
{
    const bool debug_qt = GetModuleHandleW(L"Qt6Widgetsd.dll") != nullptr;
    if (!debug_qt && !GetModuleHandleW(L"Qt6Widgets.dll"))
        return;
    const auto path = std::filesystem::u8path(obs_get_module_data_path(obs_current_module())) /
                      (debug_qt ? L"doc2obs-paneld.dll" : L"doc2obs-panel.dll");
    panel_module = LoadLibraryW(path.c_str());
    if (!panel_module)
    {
        blog(LOG_WARNING, "[doc2obs] Could not load document controls (%lu)", GetLastError());
        return;
    }
    auto init = reinterpret_cast<void (*)(const PanelApi *)>(GetProcAddress(panel_module, "install_document_panel"));
    if (init)
        init(&panel_api);
}
void obs_module_unload()
{
    if (!panel_module)
        return;
    auto finish = reinterpret_cast<void (*)()>(GetProcAddress(panel_module, "remove_document_panel"));
    if (finish)
        finish();
    FreeLibrary(panel_module);
    panel_module = nullptr;
}
#else
void obs_module_post_load() { install_document_panel(&panel_api); }
void obs_module_unload() { remove_document_panel(); }
#endif
