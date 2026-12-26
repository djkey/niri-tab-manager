#pragma once

#include <cairo/cairo.h>
#include <cstddef>
#include <wayland-client.h>

namespace tabmgr {

// Один SHM-буфер Wayland, обёрнутый в поверхность Cairo ARGB32 (для double buffering используется пара).
struct ShmBuffer {
    wl_buffer* buffer = nullptr;
    void* data = nullptr;
    size_t size = 0;
    int width = 0;
    int height = 0;
    bool busy = false;
    cairo_surface_t* cairo_surface = nullptr;

    void destroy();
};

// Выделяет новый SHM-буфер Wayland и оборачивает его в поверхность Cairo ARGB32.
bool allocateShmBuffer(wl_shm* shm, ShmBuffer& out, int w, int h);

} // namespace tabmgr
