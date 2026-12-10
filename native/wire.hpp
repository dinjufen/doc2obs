#pragma once
#include <cstdint>
#include <cstring>
#include <windows.h>
namespace wire
{
constexpr unsigned slots = 3;
struct Slot
{
    LONG busy;
};
struct Frame
{
    uint32_t slot;
    int width, height;
    uint64_t time;
};
struct Sound
{
    int frames, channels, rate;
    uint64_t time;
};
struct Header
{
    uint32_t kind, size;
};
inline uint64_t now()
{
    LARGE_INTEGER ticks, frequency;
    QueryPerformanceCounter(&ticks);
    QueryPerformanceFrequency(&frequency);
    return uint64_t(ticks.QuadPart / frequency.QuadPart) * 1000000000ull +
           uint64_t(ticks.QuadPart % frequency.QuadPart) * 1000000000ull / frequency.QuadPart;
}
inline size_t map_size(int w, int h)
{
    return slots * (sizeof(Slot) + size_t(w) * h * 4);
}
inline Slot *slot(void *base, int i, int w, int h)
{
    return reinterpret_cast<Slot *>(static_cast<char *>(base) + size_t(i) * (sizeof(Slot) + size_t(w) * h * 4));
}
inline bool write_all(HANDLE pipe, const void *data, size_t size)
{
    auto p = static_cast<const char *>(data);
    while (size)
    {
        DWORD n = 0;
        if (!WriteFile(pipe, p, DWORD(size), &n, nullptr) || !n)
            return false;
        p += n;
        size -= n;
    }
    return true;
}
} // namespace wire
