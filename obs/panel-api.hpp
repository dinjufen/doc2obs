#pragma once
#include "doc2obs.h"
#include <obs.h>

// Only POD values and function pointers cross the host Qt build boundary.
struct PanelState
{
    doc_state position;
    uint64_t generation;
    bool has_file;
    bool failed;
};
enum class Navigation
{
    previous,
    next,
    jump
};
struct PanelApi
{
    PanelState (*state)(obs_source_t *);
    void (*navigate)(obs_source_t *, uint64_t generation, Navigation, int page);
    int (*request)(obs_source_t *, uint64_t generation, int page);
    bool (*take)(obs_source_t *, int request, void *context, void (*copy)(void *, const uint8_t *, size_t));
};
