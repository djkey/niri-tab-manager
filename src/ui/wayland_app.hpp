#pragma once

#include "core/config.hpp"
#include "input/input.hpp"
#include "model/layout.hpp"
#include "model/window_store.hpp"
#include "ui/renderer.hpp"
#include "ui/shm_buffer.hpp"

#include <cairo/cairo.h>
#include <chrono>
#include <cstdint>
#include <unordered_map>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;

namespace tabmgr {

class WaylandApp {
public:
    WaylandApp(Config& cfg, WindowStore& store, MapLayout& layout, InputController& input, Renderer& renderer);
    ~WaylandApp();

    WaylandApp(const WaylandApp&) = delete;
    WaylandApp& operator=(const WaylandApp&) = delete;

    bool init();
    void shutdown();

    int displayFd() const;
    bool prepareRead();
    void cancelRead();
    bool readAndDispatch();
    void flush();

    bool isVisible() const { return visible_; }
    bool isClosing() const { return closing_; }
    bool isPinned() const { return pinned_; }
    void show(bool pinned = false);
    void hide();
    void forceHide();
    void toggle();

    void markDirty();
    void redrawIfNeeded();
    void applyConfigChanges(const Config& prev_cfg);
    void stepAnimations();
    int nextTimeoutMs() const;
    void handleTimeout();

    int monitorWidth() const { return width_; }
    int monitorHeight() const { return height_; }

private:
    bool createOverlaySurface();
    void destroyOverlaySurface();
    bool createTriggerSurface();
    void destroyTriggerSurface();
    ShmBuffer* acquireOverlayBuffer(int w, int h);
    void paintTriggerBuffer();
    void updateMods();
    void updateInputRegion();
    void handleInputResult(const InputResult& res);

    // Wayland listeners
    static void onRegistryGlobal(void* data, wl_registry* reg, uint32_t name, const char* iface, uint32_t ver);
    static void onRegistryRemove(void* data, wl_registry* reg, uint32_t name);
    static void onSeatCapabilities(void* data, wl_seat* seat, uint32_t caps);
    static void onSeatName(void* data, wl_seat* seat, const char* name);

    static void onPointerEnter(void* data, wl_pointer* ptr, uint32_t serial, wl_surface* surf, wl_fixed_t sx, wl_fixed_t sy);
    static void onPointerLeave(void* data, wl_pointer* ptr, uint32_t serial, wl_surface* surf);
    static void onPointerMotion(void* data, wl_pointer* ptr, uint32_t time, wl_fixed_t sx, wl_fixed_t sy);
    static void onPointerButton(void* data, wl_pointer* ptr, uint32_t serial, uint32_t time, uint32_t button, uint32_t state);
    static void onPointerAxis(void* data, wl_pointer* ptr, uint32_t time, uint32_t axis, wl_fixed_t value);
    static void onPointerFrame(void* data, wl_pointer* ptr);
    static void onPointerAxisSource(void* data, wl_pointer* ptr, uint32_t source);
    static void onPointerAxisStop(void* data, wl_pointer* ptr, uint32_t time, uint32_t axis);
    static void onPointerAxisDiscrete(void* data, wl_pointer* ptr, uint32_t axis, int32_t discrete);

    static void onKeyboardKeymap(void* data, wl_keyboard* kb, uint32_t format, int32_t fd, uint32_t size);
    static void onKeyboardEnter(void* data, wl_keyboard* kb, uint32_t serial, wl_surface* surf, wl_array* keys);
    static void onKeyboardLeave(void* data, wl_keyboard* kb, uint32_t serial, wl_surface* surf);
    static void onKeyboardKey(void* data, wl_keyboard* kb, uint32_t serial, uint32_t time, uint32_t key, uint32_t state);
    static void onKeyboardModifiers(void* data, wl_keyboard* kb, uint32_t serial, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group);
    static void onKeyboardRepeatInfo(void* data, wl_keyboard* kb, int32_t rate, int32_t delay);

    static void onOverlayConfigure(void* data, zwlr_layer_surface_v1* ls, uint32_t serial, uint32_t w, uint32_t h);
    static void onOverlayClosed(void* data, zwlr_layer_surface_v1* ls);
    static void onTriggerConfigure(void* data, zwlr_layer_surface_v1* ls, uint32_t serial, uint32_t w, uint32_t h);
    static void onTriggerClosed(void* data, zwlr_layer_surface_v1* ls);

    static void onBufferRelease(void* data, wl_buffer* buffer);
    static void onFrameDone(void* data, wl_callback* cb, uint32_t time);

    Config& cfg_;
    WindowStore& store_;
    MapLayout& layout_;
    InputController& input_;
    Renderer& renderer_;

    wl_display* display_ = nullptr;
    wl_registry* registry_ = nullptr;
    wl_compositor* compositor_ = nullptr;
    wl_shm* shm_ = nullptr;
    wl_seat* seat_ = nullptr;
    wl_pointer* pointer_ = nullptr;
    wl_keyboard* keyboard_ = nullptr;
    zwlr_layer_shell_v1* layer_shell_ = nullptr;
    uint32_t compositor_name_ = 0;
    uint32_t shm_name_ = 0;
    uint32_t seat_name_ = 0;
    uint32_t layer_shell_name_ = 0;

    wl_surface* overlay_surface_ = nullptr;
    zwlr_layer_surface_v1* overlay_layer_ = nullptr;
    ShmBuffer overlay_bufs_[2];
    wl_callback* frame_cb_ = nullptr;
    bool overlay_configured_ = false;

    wl_surface* trigger_surface_ = nullptr;
    zwlr_layer_surface_v1* trigger_layer_ = nullptr;
    ShmBuffer trigger_buf_;
    int trigger_w_ = 0;
    int trigger_h_ = 0;
    bool hover_trigger_pending_ = false;
    std::chrono::steady_clock::time_point hover_trigger_deadline_{};

    wl_surface* pointer_focus_ = nullptr;
    Modifiers mods_;
    InputBindings bindings_;

    xkb_context* xkb_ctx_ = nullptr;
    xkb_keymap* xkb_keymap_ = nullptr;
    xkb_state* xkb_state_ = nullptr;

    int width_ = 1920;
    int height_ = 1080;
    bool visible_ = false;
    bool pinned_ = false;
    bool dirty_ = false;
    bool closing_ = false;
    bool overlay_animating_ = false;
    double open_progress_ = 0.0;
    int last_input_scrim_y_ = -1;

    std::unordered_map<uint64_t, int> view_left_cache_;
    std::unordered_map<uint64_t, int> prev_spacer_x_;
    std::chrono::steady_clock::time_point last_anim_time_{};
    bool has_anim_time_ = false;

    double pending_axis_x_ = 0.0;
    double pending_axis_y_ = 0.0;
    bool has_pending_axis_ = false;
};

} // namespace tabmgr
