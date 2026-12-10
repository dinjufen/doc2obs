#include "doc2obs.h"
#include <cstring>
#include <mutex>
#include <obs-module.h>
#include <string>
OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_description(void)
{
    return "Local documents, slide builds and embedded media";
}
struct Source
{
    obs_source_t *source;
    std::mutex lock;
    std::string path;
    int width = 0, height = 0, fps = 0;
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
    std::string path = obs_data_get_string(settings, "file");
    int w = int(obs_data_get_int(settings, "width")), h = int(obs_data_get_int(settings, "height")),
        fps = int(obs_data_get_int(settings, "fps"));
    doc_session *old = nullptr;
    {
        std::lock_guard guard(s->lock);
        if (s->path == path && s->width == w && s->height == h && s->fps == fps)
            return;
        s->path = path;
        s->width = w;
        s->height = h;
        s->fps = fps;
        std::swap(old, s->session);
    }
    doc_close(old);
    obs_source_output_video(s->source, nullptr);
    if (path.empty())
        return;
    doc_callbacks cb{};
    cb.size = sizeof cb;
    cb.user = s;
    cb.video = video;
    cb.audio = audio;
    cb.event = event;
    std::lock_guard guard(s->lock);
    s->session = doc_open(obs_get_module_data_path(obs_current_module()), path.c_str(), w, h, fps, &cb);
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
    return true;
}
