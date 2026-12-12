#include "doc2obs.h"
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>
struct Results
{
    std::atomic<int> frames{0}, audio{0}, media{0}, images{0}, errors{0};
    std::mutex io;
};
#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
    if (argc < 3)
    {
        std::cerr << "doc2obs-demo RUNTIME DOCUMENT [--self-test | --media-test]\n";
        return 2;
    }
    Results r;
    doc_callbacks cb{};
    cb.size = sizeof cb;
    cb.user = &r;
    cb.video = [](void *v, const doc_frame *f) {
        if (f->stride == 4 * f->width)
            ++static_cast<Results *>(v)->frames;
    };
    cb.audio = [](void *v, const doc_audio *a) {
        for (int i = 0; i < a->frames * a->channels; i++)
            if (std::fabs(a->interleaved[i]) > 0.001f)
            {
                ++static_cast<Results *>(v)->audio;
                break;
            }
    };
    cb.event = [](void *v, const char *kind, const char *text) {
        auto &r = *static_cast<Results *>(v);
        std::lock_guard lock(r.io);
        std::cout << kind << " " << text << std::endl;
        if (std::string(kind) == "error")
            ++r.errors;
        if (std::string(kind) == "media")
            ++r.media;
    };
    cb.image = [](void *v, int id, const uint8_t *p, uint32_t size) {
        auto &r = *static_cast<Results *>(v);
        if (size > 8 && p[0] == 137 && p[1] == 'P')
        {
            std::ofstream out("page-" + std::to_string(id) + ".png", std::ios::binary);
            out.write(reinterpret_cast<const char *>(p), size);
            if (out)
                ++r.images;
        }
    };
    cb.state = [](void *, const doc_state *s) {
        std::cout << "page " << s->page << "/" << s->pages << " step " << s->step << "/" << s->steps << std::endl;
    };
    auto s = doc_open(std::filesystem::path(argv[1]).u8string().c_str(),
                      std::filesystem::path(argv[2]).u8string().c_str(), 1280, 720, 30, &cb);
    if (!s)
        return 1;
    auto wait = [&](auto predicate, int seconds) {
        for (int i = 0; i < seconds * 50 && !r.errors; i++)
        {
            if (predicate())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    };
    bool ok = wait([&] { return doc_get_state(s).pages > 0 && r.frames > 0; }, 120);
    if (ok && argc > 3)
    {
        auto first = doc_get_state(s);
        int target = first.pages >= 2 ? 2 : 1;
        doc_goto(s, target, 0);
        ok = wait([&] { return doc_get_state(s).page == target; }, 5);
        auto before = doc_get_state(s);
        doc_page_image(s, 1, target, -1, 320, 180);
        ok = ok && wait([&] { return r.images > 0; }, 10) && doc_get_state(s).step == before.step &&
             doc_get_state(s).page == target;
        if (ok)
        {
            doc_page_image(s, 2, target, 0, 1280, 720);
            ok = wait([&] { return r.images == 2; }, 10) && doc_get_state(s).step == before.step;
        }
        if (ok && before.steps)
        {
            doc_next_step(s);
            ok = wait(
                [&] {
                    auto st = doc_get_state(s);
                    return st.page == target && st.step == 1;
                },
                5);
        }
        if (ok && std::filesystem::path(argv[3]) == "--media-test")
        {
            doc_goto(s, first.pages, 0);
            ok = wait([&] { return doc_get_state(s).page == first.pages; }, 5);
            doc_next_step(s);
            ok = ok && wait([&] { return r.audio > 0 && r.media > 0; }, 12);
        }
    }
    else if (ok)
    {
        std::cout << "Commands: next, prev, goto N, image N, quit\n";
        std::string line;
        int id = 0;
        while (std::getline(std::cin, line) && line != "quit")
        {
            std::istringstream in(line);
            std::string op;
            int n = 0;
            in >> op >> n;
            if (op == "next")
                doc_next_step(s);
            if (op == "prev")
                doc_prev_step(s);
            if (op == "goto")
                doc_goto(s, n, 0);
            if (op == "image")
                doc_page_image(s, ++id, n, -1, 1280, 720);
        }
    }
    doc_close(s);
    std::cout << "frames=" << r.frames << " nonSilentAudio=" << r.audio << " mediaEvents=" << r.media
              << " images=" << r.images << " errors=" << r.errors << std::endl;
    return ok && !r.errors ? 0 : 1;
}
