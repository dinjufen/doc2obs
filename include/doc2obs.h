#pragma once
#include <stdint.h>
#if !defined(_WIN32)
#define DOC_API __attribute__((visibility("default")))
#elif defined(DOC2OBS_BUILD)
#define DOC_API __declspec(dllexport)
#elif defined(DOC2OBS_STATIC)
#define DOC_API
#else
#define DOC_API __declspec(dllimport)
#endif
#ifdef __cplusplus
extern "C"
{
#endif
    typedef struct doc_session doc_session;
    typedef struct
    {
        int page, pages, step, steps, at_end;
    } doc_state;
    typedef struct
    {
        const uint8_t *bgra;
        int width, height, stride;
        uint64_t timestamp_ns;
    } doc_frame;
    typedef struct
    {
        const float *interleaved;
        int frames, channels, sample_rate;
        uint64_t timestamp_ns;
    } doc_audio;
    typedef struct
    {
        uint32_t size;
        void *user;
        void (*video)(void *, const doc_frame *);
        void (*audio)(void *, const doc_audio *);
        void (*state)(void *, const doc_state *);
        void (*event)(void *, const char *kind, const char *utf8_payload);
        void (*image)(void *, int request_id, const uint8_t *png, uint32_t bytes);
    } doc_callbacks;
    // A running renderer can restart once. Event "recovering" precedes the new loading/state callbacks.
    // UTF-8 paths. runtime holds Node, converter/ and renderer/. Opens asynchronously.
    // Pointers passed to callbacks are borrowed until return. Callbacks run on the session thread.
    // doc_close joins this thread. Call it from the owner thread, outside callbacks.
    DOC_API doc_session *doc_open(const char *runtime, const char *file, int width, int height, int fps,
                                  const doc_callbacks *);
    // Resume a 1-based page and 0-based animation step. Unknown pages use the document default.
    DOC_API doc_session *doc_open_at(const char *runtime, const char *file, int width, int height, int fps,
                                     int page, int step, const doc_callbacks *);
    DOC_API void doc_close(doc_session *);
    DOC_API doc_state doc_get_state(doc_session *);
    DOC_API int doc_next_step(doc_session *);
    DOC_API int doc_prev_step(doc_session *);
    DOC_API int doc_next_page(doc_session *);
    DOC_API int doc_goto(doc_session *, int page, int step);
    DOC_API int doc_click(doc_session *, int x, int y);
    // step=-1 selects the final animation state. A single image request may be in flight.
    // Callback returns zero bytes on failure. For thumbnails pass a smaller viewport.
    DOC_API int doc_page_image(doc_session *, int request_id, int page, int step, int width, int height);
#ifdef __cplusplus
}
#endif
