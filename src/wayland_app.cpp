#include "wayland_app.hpp"
#define namespace namespace_
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <sys/mman.h>
#include <unistd.h>

namespace tabmgr {

namespace {

// Создаёт анонимный файл в памяти (memfd) для передачи пикселей композитору через wl_shm.
int createShmFile(size_t size) {
    int fd = ::memfd_create("niri-tab-manager-shm", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return -1;
    if (::ftruncate(fd, static_cast<off_t>(size)) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// Выделяет новый SHM-буфер Wayland и оборачивает его в поверхность Cairo ARGB32.
bool allocateShmBuffer(wl_shm* shm, ShmBuffer& out, int w, int h) {
    out.destroy();
    if (!shm || w <= 0 || h <= 0) return false;

    int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, w);
    size_t size = static_cast<size_t>(stride) * static_cast<size_t>(h);
    int fd = createShmFile(size);
    if (fd < 0) return false;

    void* data = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        ::close(fd);
        return false;
    }

    wl_shm_pool* pool = wl_shm_create_pool(shm, fd, static_cast<int32_t>(size));
    wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    ::close(fd);

    cairo_surface_t* surf = cairo_image_surface_create_for_data(
        static_cast<unsigned char*>(data), CAIRO_FORMAT_ARGB32, w, h, stride);

    out.buffer = buffer;
    out.data = data;
    out.size = size;
    out.width = w;
    out.height = h;
    out.busy = false;
    out.cairo_surface = surf;
    return true;
}

} // namespace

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

WaylandApp::WaylandApp(
    Config& cfg,
    NiriIpc& niri,
    MapLayout& layout,
    InputController& input,
    Renderer& renderer)
    : cfg_(cfg), niri_(niri), layout_(layout), input_(input), renderer_(renderer) {}

WaylandApp::~WaylandApp() {
    shutdown();
}

bool WaylandApp::init() {
    xkb_ctx_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    display_ = wl_display_connect(nullptr);
    if (!display_) {
        std::cerr << "[wayland] Failed to connect to Wayland display\n";
        return false;
    }

    static const wl_registry_listener reg_listener = {
        onRegistryGlobal,
        onRegistryRemove,
    };
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &reg_listener, this);
    wl_display_roundtrip(display_);

    if (!compositor_ || !shm_ || !layer_shell_) {
        std::cerr << "[wayland] Missing required globals (compositor/shm/wlr-layer-shell)\n";
        return false;
    }

    wl_display_roundtrip(display_);
    createTriggerSurface();
    flush();
    return true;
}

void WaylandApp::shutdown() {
    destroyOverlaySurface();
    trigger_buf_.destroy();
    if (trigger_layer_) {
        zwlr_layer_surface_v1_destroy(trigger_layer_);
        trigger_layer_ = nullptr;
    }
    if (trigger_surface_) {
        wl_surface_destroy(trigger_surface_);
        trigger_surface_ = nullptr;
    }
    if (pointer_) { wl_pointer_destroy(pointer_); pointer_ = nullptr; }
    if (keyboard_) { wl_keyboard_destroy(keyboard_); keyboard_ = nullptr; }
    if (seat_) { wl_seat_destroy(seat_); seat_ = nullptr; }
    if (layer_shell_) { zwlr_layer_shell_v1_destroy(layer_shell_); layer_shell_ = nullptr; }
    if (shm_) { wl_shm_destroy(shm_); shm_ = nullptr; }
    if (compositor_) { wl_compositor_destroy(compositor_); compositor_ = nullptr; }
    if (registry_) { wl_registry_destroy(registry_); registry_ = nullptr; }
    if (display_) { wl_display_disconnect(display_); display_ = nullptr; }

    if (xkb_state_) { xkb_state_unref(xkb_state_); xkb_state_ = nullptr; }
    if (xkb_keymap_) { xkb_keymap_unref(xkb_keymap_); xkb_keymap_ = nullptr; }
    if (xkb_ctx_) { xkb_context_unref(xkb_ctx_); xkb_ctx_ = nullptr; }
}

int WaylandApp::displayFd() const {
    return display_ ? wl_display_get_fd(display_) : -1;
}

void WaylandApp::dispatchPending() {
    if (!display_) return;
    wl_display_dispatch(display_);
}

void WaylandApp::flush() {
    if (display_) wl_display_flush(display_);
}

// Создаёт невидимую полоску-триггер высотой trigger_height у нижнего края экрана (клик открывает карту).
bool WaylandApp::createTriggerSurface() {
    if (trigger_surface_) return true;
    trigger_surface_ = wl_compositor_create_surface(compositor_);
    trigger_layer_ = zwlr_layer_shell_v1_get_layer_surface(
        layer_shell_, trigger_surface_, nullptr,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, "niri-tab-manager-trigger");

    static const zwlr_layer_surface_v1_listener listener = {
        onTriggerConfigure,
        onTriggerClosed,
    };
    zwlr_layer_surface_v1_add_listener(trigger_layer_, &listener, this);
    zwlr_layer_surface_v1_set_anchor(
        trigger_layer_,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(trigger_layer_, 0, static_cast<uint32_t>(cfg_.layout.trigger_height));
    zwlr_layer_surface_v1_set_exclusive_zone(trigger_layer_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        trigger_layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    wl_surface_commit(trigger_surface_);
    return true;
}

// Заполняет буфер нижней полоски-триггера полностью прозрачными пикселями.
void WaylandApp::paintTriggerBuffer() {
    int h = cfg_.layout.trigger_height;
    if (trigger_w_ <= 0 || h <= 0) return;
    if (!allocateShmBuffer(shm_, trigger_buf_, trigger_w_, h)) return;

    cairo_t* cr = cairo_create(trigger_buf_.cairo_surface);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_destroy(cr);

    wl_surface_attach(trigger_surface_, trigger_buf_.buffer, 0, 0);
    wl_surface_damage_buffer(trigger_surface_, 0, 0, trigger_w_, h);
    wl_surface_commit(trigger_surface_);
}

// Создаёт полноэкранную layer-shell поверхность для отрисовки карты поверх обычных окон.
bool WaylandApp::createOverlaySurface() {
    if (overlay_surface_) return true;
    overlay_configured_ = false;
    overlay_surface_ = wl_compositor_create_surface(compositor_);
    overlay_layer_ = zwlr_layer_shell_v1_get_layer_surface(
        layer_shell_, overlay_surface_, nullptr,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, "niri-tab-manager");

    static const zwlr_layer_surface_v1_listener listener = {
        onOverlayConfigure,
        onOverlayClosed,
    };
    zwlr_layer_surface_v1_add_listener(overlay_layer_, &listener, this);
    zwlr_layer_surface_v1_set_anchor(
        overlay_layer_,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(overlay_layer_, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(overlay_layer_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        overlay_layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
    wl_surface_commit(overlay_surface_);
    return true;
}

// Уничтожает overlay-поверхность и её буфер при скрытии карты.
void WaylandApp::destroyOverlaySurface() {
    overlay_configured_ = false;
    for (auto& buf : overlay_bufs_) buf.destroy();
    if (overlay_layer_) {
        zwlr_layer_surface_v1_destroy(overlay_layer_);
        overlay_layer_ = nullptr;
    }
    if (overlay_surface_) {
        if (pointer_focus_ == overlay_surface_) pointer_focus_ = nullptr;
        wl_surface_destroy(overlay_surface_);
        overlay_surface_ = nullptr;
    }
}

// Выбирает свободный SHM-буфер из пары (double buffering), чтобы не писать в память,
// которую прямо сейчас читает композитор (убирает моргание при перерисовке).
ShmBuffer* WaylandApp::acquireOverlayBuffer(int w, int h) {
    static const wl_buffer_listener buf_listener = {
        onBufferRelease,
    };

    for (auto& buf : overlay_bufs_) {
        if (buf.busy) continue;
        if (!buf.buffer || buf.width != w || buf.height != h) {
            if (!allocateShmBuffer(shm_, buf, w, h)) return nullptr;
            wl_buffer_add_listener(buf.buffer, &buf_listener, &buf);
        }
        return &buf;
    }
    return nullptr;
}

void WaylandApp::onBufferRelease(void* data, wl_buffer*) {
    auto* buf = static_cast<ShmBuffer*>(data);
    buf->busy = false;
}

void WaylandApp::show() {
    if (visible_) return;
    visible_ = true;
    layout_.rebuild(
        niri_, cfg_, width_, height_, 0.0,
        view_left_cache_, input_.colScrollMap());
    // Сразу пересчитываем активную строку и ставим скролл на неё
    input_.reset(layout_, niri_.activeWindowId());
    createOverlaySurface();
    dirty_ = true;
    flush();
}

void WaylandApp::hide() {
    if (!visible_) return;
    visible_ = false;
    dirty_ = false;
    destroyOverlaySurface();
    flush();
}

void WaylandApp::toggle() {
    if (visible_) hide();
    else show();
}

void WaylandApp::markDirty() {
    if (visible_) dirty_ = true;
}

// Перерисовывает и отправляет кадр композитору, только если стоит флаг dirty и поверхность настроена.
void WaylandApp::redrawIfNeeded() {
    if (!visible_ || !dirty_ || !overlay_configured_ || !overlay_surface_) return;
    ShmBuffer* buf = acquireOverlayBuffer(width_, height_);
    if (!buf) return;

    // Перед отрисовкой актуализируем геометрию (например, после события Niri или скролла)
    layout_.rebuild(
        niri_, cfg_, width_, height_, input_.verticalScrollRow(),
        view_left_cache_, input_.colScrollMap());

    cairo_t* cr = cairo_create(buf->cairo_surface);
    renderer_.render(cr, layout_, input_, cfg_);
    cairo_destroy(cr);

    buf->busy = true;
    wl_surface_attach(overlay_surface_, buf->buffer, 0, 0);
    wl_surface_damage_buffer(overlay_surface_, 0, 0, width_, height_);
    wl_surface_commit(overlay_surface_);
    dirty_ = false;
    flush();
}

// Применяет результат обработчика ввода: скрыть карту или пометить кадр к перерисовке.
void WaylandApp::handleInputResult(const InputResult& res) {
    if (res.request_close) {
        hide();
    } else if (res.dirty) {
        markDirty();
    }
}

void WaylandApp::onRegistryGlobal(void* data, wl_registry* reg, uint32_t name, const char* iface, uint32_t ver) {
    auto* self = static_cast<WaylandApp*>(data);
    std::string_view name_sv(iface);

    if (name_sv == wl_compositor_interface.name) {
        self->compositor_ = static_cast<wl_compositor*>(
            wl_registry_bind(reg, name, &wl_compositor_interface, std::min<uint32_t>(ver, 4)));
    } else if (name_sv == wl_shm_interface.name) {
        self->shm_ = static_cast<wl_shm*>(
            wl_registry_bind(reg, name, &wl_shm_interface, 1));
    } else if (name_sv == zwlr_layer_shell_v1_interface.name) {
        self->layer_shell_ = static_cast<zwlr_layer_shell_v1*>(
            wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, std::min<uint32_t>(ver, 4)));
    } else if (name_sv == wl_seat_interface.name && !self->seat_) {
        static const wl_seat_listener seat_listener = {
            onSeatCapabilities,
            onSeatName,
        };
        self->seat_ = static_cast<wl_seat*>(
            wl_registry_bind(reg, name, &wl_seat_interface, std::min<uint32_t>(ver, 7)));
        wl_seat_add_listener(self->seat_, &seat_listener, self);
    }
}

void WaylandApp::onRegistryRemove(void*, wl_registry*, uint32_t) {}

void WaylandApp::onSeatCapabilities(void* data, wl_seat* seat, uint32_t caps) {
    auto* self = static_cast<WaylandApp*>(data);
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !self->pointer_) {
        static const wl_pointer_listener ptr_listener = {
            onPointerEnter,
            onPointerLeave,
            onPointerMotion,
            onPointerButton,
            onPointerAxis,
            onPointerFrame,
            onPointerAxisSource,
            onPointerAxisStop,
            onPointerAxisDiscrete,
            nullptr,
            nullptr,
        };
        self->pointer_ = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(self->pointer_, &ptr_listener, self);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !self->keyboard_) {
        static const wl_keyboard_listener kb_listener = {
            onKeyboardKeymap,
            onKeyboardEnter,
            onKeyboardLeave,
            onKeyboardKey,
            onKeyboardModifiers,
            onKeyboardRepeatInfo,
        };
        self->keyboard_ = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(self->keyboard_, &kb_listener, self);
    }
}

void WaylandApp::onSeatName(void*, wl_seat*, const char*) {}

void WaylandApp::onPointerEnter(void* data, wl_pointer*, uint32_t, wl_surface* surf, wl_fixed_t sx, wl_fixed_t sy) {
    auto* self = static_cast<WaylandApp*>(data);
    self->pointer_focus_ = surf;
    if (surf == self->overlay_surface_) {
        auto res = self->input_.onPointerMotion(wl_fixed_to_double(sx), wl_fixed_to_double(sy), self->layout_, self->cfg_);
        self->handleInputResult(res);
    }
}

void WaylandApp::onPointerLeave(void* data, wl_pointer*, uint32_t, wl_surface* surf) {
    auto* self = static_cast<WaylandApp*>(data);
    if (self->pointer_focus_ == surf) self->pointer_focus_ = nullptr;
}

void WaylandApp::onPointerMotion(void* data, wl_pointer*, uint32_t, wl_fixed_t sx, wl_fixed_t sy) {
    auto* self = static_cast<WaylandApp*>(data);
    if (self->pointer_focus_ == self->overlay_surface_) {
        auto res = self->input_.onPointerMotion(wl_fixed_to_double(sx), wl_fixed_to_double(sy), self->layout_, self->cfg_);
        self->handleInputResult(res);
    }
}

void WaylandApp::onPointerButton(void* data, wl_pointer*, uint32_t, uint32_t, uint32_t button, uint32_t state) {
    auto* self = static_cast<WaylandApp*>(data);
    bool pressed = (state == WL_POINTER_BUTTON_STATE_PRESSED);
    if (self->pointer_focus_ == self->trigger_surface_) {
        if (pressed) self->show();
        return;
    }
    if (self->pointer_focus_ == self->overlay_surface_) {
        auto res = self->input_.onPointerButton(button, pressed, self->layout_, self->niri_, self->cfg_);
        self->handleInputResult(res);
    }
}

void WaylandApp::onPointerAxis(void* data, wl_pointer*, uint32_t, uint32_t axis, wl_fixed_t value) {
    auto* self = static_cast<WaylandApp*>(data);
    if (self->pointer_focus_ != self->overlay_surface_) return;
    double v = wl_fixed_to_double(value);
    if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) self->pending_axis_x_ += v;
    else if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) self->pending_axis_y_ += v;
    self->has_pending_axis_ = true;
}

void WaylandApp::onPointerFrame(void* data, wl_pointer*) {
    auto* self = static_cast<WaylandApp*>(data);
    if (!self->has_pending_axis_) return;
    auto res = self->input_.onScroll(
        self->pending_axis_x_, self->pending_axis_y_, self->shift_held_, self->layout_, self->cfg_);
    self->pending_axis_x_ = 0.0;
    self->pending_axis_y_ = 0.0;
    self->has_pending_axis_ = false;
    self->handleInputResult(res);
}

void WaylandApp::onPointerAxisSource(void*, wl_pointer*, uint32_t) {}
void WaylandApp::onPointerAxisStop(void*, wl_pointer*, uint32_t, uint32_t) {}
void WaylandApp::onPointerAxisDiscrete(void*, wl_pointer*, uint32_t, int32_t) {}

void WaylandApp::onKeyboardKeymap(void* data, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size) {
    auto* self = static_cast<WaylandApp*>(data);
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        ::close(fd);
        return;
    }
    char* map = static_cast<char*>(::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0));
    if (map == MAP_FAILED) {
        ::close(fd);
        return;
    }
    if (self->xkb_state_) xkb_state_unref(self->xkb_state_);
    if (self->xkb_keymap_) xkb_keymap_unref(self->xkb_keymap_);
    self->xkb_keymap_ = xkb_keymap_new_from_string(
        self->xkb_ctx_, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    ::munmap(map, size);
    ::close(fd);
    self->xkb_state_ = self->xkb_keymap_ ? xkb_state_new(self->xkb_keymap_) : nullptr;
}

void WaylandApp::onKeyboardEnter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {}
void WaylandApp::onKeyboardLeave(void*, wl_keyboard*, uint32_t, wl_surface*) {}

void WaylandApp::onKeyboardKey(void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state) {
    auto* self = static_cast<WaylandApp*>(data);
    if (!self->visible_ || !self->xkb_state_) return;
    xkb_keysym_t sym = xkb_state_key_get_one_sym(self->xkb_state_, key + 8);
    bool pressed = (state == WL_KEYBOARD_KEY_STATE_PRESSED);
    auto res = self->input_.onKey(sym, pressed, self->layout_, self->niri_, self->cfg_);
    self->handleInputResult(res);
}

void WaylandApp::onKeyboardModifiers(void* data, wl_keyboard*, uint32_t, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
    auto* self = static_cast<WaylandApp*>(data);
    if (!self->xkb_state_) return;
    xkb_state_update_mask(self->xkb_state_, depressed, latched, locked, 0, 0, group);
    self->shift_held_ = xkb_state_mod_name_is_active(self->xkb_state_, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
}

void WaylandApp::onKeyboardRepeatInfo(void*, wl_keyboard*, int32_t, int32_t) {}

void WaylandApp::onOverlayConfigure(void* data, zwlr_layer_surface_v1* ls, uint32_t serial, uint32_t w, uint32_t h) {
    auto* self = static_cast<WaylandApp*>(data);
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    if (w > 0) self->width_ = static_cast<int>(w);
    if (h > 0) self->height_ = static_cast<int>(h);
    self->overlay_configured_ = true;
    self->dirty_ = true;
    self->redrawIfNeeded();
}

void WaylandApp::onOverlayClosed(void* data, zwlr_layer_surface_v1*) {
    auto* self = static_cast<WaylandApp*>(data);
    self->hide();
}

void WaylandApp::onTriggerConfigure(void* data, zwlr_layer_surface_v1* ls, uint32_t serial, uint32_t w, uint32_t h) {
    auto* self = static_cast<WaylandApp*>(data);
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    if (w > 0) {
        self->width_ = static_cast<int>(w);
        self->trigger_w_ = static_cast<int>(w);
    }
    if (h > 0 && self->width_ <= 0) self->height_ = static_cast<int>(h);
    self->paintTriggerBuffer();
}

void WaylandApp::onTriggerClosed(void*, zwlr_layer_surface_v1*) {}

} // namespace tabmgr
