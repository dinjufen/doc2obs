#pragma once
#include <cstdint>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <time.h>
#include <cerrno>
#endif
namespace wire
{
constexpr unsigned slots = 3;
struct Slot
{
    int32_t busy;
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
#ifndef _WIN32
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    LARGE_INTEGER ticks, frequency;
    QueryPerformanceCounter(&ticks);
    QueryPerformanceFrequency(&frequency);
    return uint64_t(ticks.QuadPart / frequency.QuadPart) * 1000000000ull +
           uint64_t(ticks.QuadPart % frequency.QuadPart) * 1000000000ull / frequency.QuadPart;
#endif
}
inline bool acquire(Slot *s)
{
#ifdef _WIN32
    return InterlockedCompareExchange(reinterpret_cast<LONG *>(&s->busy), 1, 0) == 0;
#else
    return __atomic_exchange_n(&s->busy, 1, __ATOMIC_ACQUIRE) == 0;
#endif
}
inline void release(Slot *s)
{
#ifdef _WIN32
    InterlockedExchange(reinterpret_cast<LONG *>(&s->busy), 0);
#else
    __atomic_store_n(&s->busy, 0, __ATOMIC_RELEASE);
#endif
}
inline size_t map_size(int w, int h)
{
    return slots * (sizeof(Slot) + size_t(w) * h * 4);
}
inline Slot *slot(void *base, int i, int w, int h)
{
    return reinterpret_cast<Slot *>(static_cast<char *>(base) + size_t(i) * (sizeof(Slot) + size_t(w) * h * 4));
}
#ifdef _WIN32
using Pipe = HANDLE;
#else
using Pipe = int;
#endif
inline bool write_all(Pipe pipe, const void *data, size_t size)
{
    auto p = static_cast<const char *>(data);
    while (size)
    {
#ifdef _WIN32
        DWORD n = 0;
        if (!WriteFile(pipe, p, DWORD(size), &n, nullptr) || !n)
            return false;
#else
        auto n = write(pipe, p, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
#endif
        p += n;
        size -= n;
    }
    return true;
}
} // namespace wire
