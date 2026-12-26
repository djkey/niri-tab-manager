#include "ui/shm_buffer.hpp"

#include <cstdint>
#include <fcntl.h>
#include <limits>
#include <sys/mman.h>
#include <unistd.h>

namespace tabmgr {

namespace {

// Создаёт анонимный файл в памяти (memfd) для передачи пикселей композитору через wl_shm.
int createShmFile(size_t size) {
    int fd = ::memfd_create("nirimap-shm", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return -1;
    if (::ftruncate(fd, static_cast<off_t>(size)) < 0) {
        ::close(fd);
        return -1;
    }
    ::fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_SEAL);
    return fd;
}

} // namespace

// Освобождает поверхность Cairo, Wayland-буфер и отображённую SHM-память.
void ShmBuffer::destroy() {
    if (cairo_surface) {
        cairo_surface_destroy(cairo_surface);
        cairo_surface = nullptr;
    }
    if (buffer) {
        wl_buffer_destroy(buffer);
        buffer = nullptr;
    }
    if (data && size > 0) {
        ::munmap(data, size);
        data = nullptr;
        size = 0;
    }
    width = 0;
    height = 0;
    busy = false;
}

// Выделяет новый SHM-буфер Wayland и оборачивает его в поверхность Cairo ARGB32.
bool allocateShmBuffer(wl_shm* shm, ShmBuffer& out, int w, int h) {
    out.destroy();
    if (!shm || w <= 0 || h <= 0) return false;

    int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, w);
    if (stride <= 0) return false;
    if (static_cast<size_t>(h) > static_cast<size_t>(std::numeric_limits<int32_t>::max()) / static_cast<size_t>(stride)) {
        return false;
    }
    size_t size = static_cast<size_t>(stride) * static_cast<size_t>(h);
    int fd = createShmFile(size);
    if (fd < 0) return false;

    void* data = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        ::close(fd);
        return false;
    }

    wl_shm_pool* pool = wl_shm_create_pool(shm, fd, static_cast<int32_t>(size));
    if (!pool) {
        ::munmap(data, size);
        ::close(fd);
        return false;
    }
    wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    ::close(fd);
    if (!buffer) {
        ::munmap(data, size);
        return false;
    }

    cairo_surface_t* surf = cairo_image_surface_create_for_data(
        static_cast<unsigned char*>(data), CAIRO_FORMAT_ARGB32, w, h, stride);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        wl_buffer_destroy(buffer);
        ::munmap(data, size);
        return false;
    }

    out.buffer = buffer;
    out.data = data;
    out.size = size;
    out.width = w;
    out.height = h;
    out.busy = false;
    out.cairo_surface = surf;
    return true;
}

} // namespace tabmgr
