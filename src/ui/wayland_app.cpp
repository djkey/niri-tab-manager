#include "ui/wayland_app.hpp"
#define namespace namespace_
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace tabmgr {

namespace {

// Возвращает значение wlr-layer-shell keyboard_interactivity для выбранного режима в конфиге.
uint32_t keyboardInteractivityFor(KeyboardMode mode) {
    switch (mode) {
    case KeyboardMode::None:      return ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;
    case KeyboardMode::Exclusive: return ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
    case KeyboardMode::OnDemand:
    default:                      return ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND;
    }
}

} // namespace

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

// Подключается к Wayland, получает глобальные объекты, создаёт триггер согласно секции [trigger].
bool WaylandApp::init() {
    xkb_ctx_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!xkb_ctx_) {
        std::cerr << "[wayland] Failed to create xkb context\n";
        return false;
    }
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

    bindings_.configure(cfg_.binds);
    wl_display_roundtrip(display_);
    createTriggerSurface();
    flush();
    return true;
}

// Корректно освобождает все Wayland- и xkbcommon-ресурсы.
void WaylandApp::shutdown() {
    destroyOverlaySurface();
    destroyTriggerSurface();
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

// Возвращает файловый дескриптор Wayland-подключения для использования в poll().
int WaylandApp::displayFd() const {
    return display_ ? wl_display_get_fd(display_) : -1;
}

// Обрабатывает уже поставленные в очередь Wayland-события и готовит неблокирующее чтение перед poll().
bool WaylandApp::prepareRead() {
    if (!display_) return false;
    while (wl_display_prepare_read(display_) != 0) {
        if (wl_display_dispatch_pending(display_) < 0) return false;
    }
    return true;
}

// Отменяет ожидание чтения Wayland, если poll() проснулся по другому fd или таймауту.
void WaylandApp::cancelRead() {
    if (display_) wl_display_cancel_read(display_);
}

// Читает и обрабатывает входящие Wayland-события без блокирующего ожидания новых данных.
bool WaylandApp::readAndDispatch() {
    if (!display_) return false;
    if (wl_display_read_events(display_) < 0) return false;
    return wl_display_dispatch_pending(display_) >= 0;
}

// Принудительно отправляет накопленные Wayland-запросы композитору.
void WaylandApp::flush() {
    if (display_) wl_display_flush(display_);
}

// Уничтожает поверхность-триггер и сбрасывает отложенный hover.
void WaylandApp::destroyTriggerSurface() {
    hover_trigger_pending_ = false;
    trigger_buf_.destroy();
    if (trigger_layer_) {
        zwlr_layer_surface_v1_destroy(trigger_layer_);
        trigger_layer_ = nullptr;
    }
    if (trigger_surface_) {
        if (pointer_focus_ == trigger_surface_) pointer_focus_ = nullptr;
        wl_surface_destroy(trigger_surface_);
        trigger_surface_ = nullptr;
    }
    trigger_w_ = 0;
    trigger_h_ = 0;
}

// Создаёт невидимую полоску/угол-триггер согласно [trigger] (при mode = none не создаётся).
bool WaylandApp::createTriggerSurface() {
    if (cfg_.trigger.mode == TriggerMode::None) {
        destroyTriggerSurface();
        return false;
    }
    if (trigger_surface_) return true;
    if (!compositor_ || !layer_shell_) return false;

    const uint32_t sz = static_cast<uint32_t>(std::max(1, cfg_.trigger.size));
    uint32_t anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                      ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                      ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    uint32_t req_w = 0;
    uint32_t req_h = sz;

    switch (cfg_.trigger.position) {
    case TriggerPosition::Bottom:
        break;
    case TriggerPosition::Top:
        anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                 ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
        break;
    case TriggerPosition::Left:
        anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                 ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                 ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
        req_w = sz;
        req_h = 0;
        break;
    case TriggerPosition::Right:
        anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
                 ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                 ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
        req_w = sz;
        req_h = 0;
        break;
    case TriggerPosition::BottomLeft:
        anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
        req_w = sz;
        req_h = sz;
        break;
    case TriggerPosition::BottomRight:
        anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
        req_w = sz;
        req_h = sz;
        break;
    case TriggerPosition::TopLeft:
        anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
        req_w = sz;
        req_h = sz;
        break;
    case TriggerPosition::TopRight:
        anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
        req_w = sz;
        req_h = sz;
        break;
    }

    trigger_w_ = static_cast<int>(req_w);
    trigger_h_ = static_cast<int>(req_h);
    trigger_surface_ = wl_compositor_create_surface(compositor_);
    trigger_layer_ = zwlr_layer_shell_v1_get_layer_surface(
        layer_shell_, trigger_surface_, nullptr,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, "nirimap-trigger");

    static const zwlr_layer_surface_v1_listener listener = {
        onTriggerConfigure,
        onTriggerClosed,
    };
    zwlr_layer_surface_v1_add_listener(trigger_layer_, &listener, this);
    zwlr_layer_surface_v1_set_anchor(trigger_layer_, anchor);
    zwlr_layer_surface_v1_set_size(trigger_layer_, req_w, req_h);
    zwlr_layer_surface_v1_set_exclusive_zone(trigger_layer_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        trigger_layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    wl_surface_commit(trigger_surface_);
    return true;
}

// Заполняет буфер триггера полностью прозрачными пикселями.
void WaylandApp::paintTriggerBuffer() {
    if (!trigger_surface_ || trigger_w_ <= 0 || trigger_h_ <= 0) return;
    if (trigger_buf_.buffer && trigger_buf_.width == trigger_w_ && trigger_buf_.height == trigger_h_) {
        return;
    }
    if (!allocateShmBuffer(shm_, trigger_buf_, trigger_w_, trigger_h_)) return;

    cairo_t* cr = cairo_create(trigger_buf_.cairo_surface);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_destroy(cr);

    wl_surface_attach(trigger_surface_, trigger_buf_.buffer, 0, 0);
    if (compositor_ && wl_compositor_get_version(compositor_) >= 4) {
        wl_surface_damage_buffer(trigger_surface_, 0, 0, trigger_w_, trigger_h_);
    } else {
        wl_surface_damage(trigger_surface_, 0, 0, trigger_w_, trigger_h_);
    }
    wl_surface_commit(trigger_surface_);
}

// Создаёт полноэкранную layer-shell поверхность для отрисовки карты поверх обычных окон.
bool WaylandApp::createOverlaySurface() {
    if (overlay_surface_) return true;
    if (!compositor_ || !layer_shell_) return false;
    overlay_configured_ = false;
    overlay_surface_ = wl_compositor_create_surface(compositor_);
    overlay_layer_ = zwlr_layer_shell_v1_get_layer_surface(
        layer_shell_, overlay_surface_, nullptr,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "nirimap");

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
        overlay_layer_, keyboardInteractivityFor(cfg_.general.keyboard_mode));
    wl_surface_commit(overlay_surface_);
    return true;
}

// Уничтожает overlay-поверхность и её буфер при скрытии карты.
void WaylandApp::destroyOverlaySurface() {
    overlay_configured_ = false;
    if (frame_cb_) {
        wl_callback_destroy(frame_cb_);
        frame_cb_ = nullptr;
    }
    if (overlay_layer_) {
        zwlr_layer_surface_v1_destroy(overlay_layer_);
        overlay_layer_ = nullptr;
    }
    if (overlay_surface_) {
        if (pointer_focus_ == overlay_surface_) pointer_focus_ = nullptr;
        wl_surface_destroy(overlay_surface_);
        overlay_surface_ = nullptr;
    }
    for (auto& buf : overlay_bufs_) buf.destroy();
    bindings_.clear();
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

// Помечает SHM-буфер свободным, когда композитор закончил его читать.
void WaylandApp::onBufferRelease(void* data, wl_buffer*) {
    auto* buf = static_cast<ShmBuffer*>(data);
    buf->busy = false;
}

// Колбэк wl_surface_frame: композитор будит нас ровно в такт герцовке монитора (60/120/144+ Гц).
void WaylandApp::onFrameDone(void* data, wl_callback* cb, uint32_t) {
    auto* self = static_cast<WaylandApp*>(data);
    wl_callback_destroy(cb);
    self->frame_cb_ = nullptr;
    if (!self->visible_) return;
    self->stepAnimations();
    self->redrawIfNeeded();
}

// Ограничивает область приёма кликов мыши: в режиме pin или pass_through_top область выше
// layout_.scrim_y прозрачна для мыши, и клики уходят в окна/таскбар/лаунчер под картой.
void WaylandApp::updateInputRegion() {
    if (!overlay_surface_ || !compositor_) return;
    bool pass_through = pinned_ || cfg_.general.pass_through_top;
    if (!pass_through) {
        wl_surface_set_input_region(overlay_surface_, nullptr);
        last_input_scrim_y_ = -1;
        return;
    }

    int top_y = std::max(0, std::min(height_, layout_.scrim_y));
    int reg_h = std::max(0, height_ - top_y);
    wl_region* region = wl_compositor_create_region(compositor_);
    wl_region_add(region, 0, top_y, width_, reg_h);
    wl_surface_set_input_region(overlay_surface_, region);
    wl_region_destroy(region);
    last_input_scrim_y_ = top_y;
}

// Открывает overlay-поверхность карты и сбрасывает состояние ввода/скролла на активный стол.
// При pinned == true карта не закрывается кликом мимо и пропускает клики сверху.
void WaylandApp::show(bool pinned) {
    if (visible_) {
        if (pinned_ != pinned) {
            pinned_ = pinned;
            updateInputRegion();
            if (overlay_surface_) wl_surface_commit(overlay_surface_);
            flush();
        }
        if (closing_) {
            closing_ = false;
            overlay_animating_ = true;
            dirty_ = true;
            flush();
        }
        return;
    }
    visible_ = true;
    pinned_ = pinned;
    closing_ = false;
    open_progress_ = 0.0;
    overlay_animating_ = true;
    last_input_scrim_y_ = -1;
    niri_.store().refreshFrozenStates();
    // Сбрасываем старые смещения перед первым rebuild(), чтобы не тащить скролл с прошлого открытия.
    std::unordered_map<uint64_t, int> empty_col_scroll;
    layout_.rebuild(
        niri_.store().workspaces(), niri_.store().windowsMut(), cfg_, width_, height_, 0.0,
        view_left_cache_, empty_col_scroll);
    // Сразу пересчитываем активную строку и ставим скролл на неё
    input_.reset(layout_, niri_.store().activeWindowId(), layout_.maxScrollRow(cfg_));
    prev_spacer_x_.clear();
    // Чистим кэш позиций камер от уже закрытых рабочих столов.
    for (auto it = view_left_cache_.begin(); it != view_left_cache_.end(); ) {
        if (!niri_.store().findWorkspaceById(it->first)) it = view_left_cache_.erase(it);
        else ++it;
    }
    has_anim_time_ = false;
    if (!createOverlaySurface()) {
        forceHide();
        return;
    }
    updateInputRegion();
    dirty_ = true;
    flush();
}

// Немедленно закрывает карту и освобождает overlay-поверхность без ожидания анимации.
void WaylandApp::forceHide() {
    overlay_animating_ = false;
    closing_ = false;
    visible_ = false;
    pinned_ = false;
    dirty_ = false;
    open_progress_ = 0.0;
    has_anim_time_ = false;
    destroyOverlaySurface();
    flush();
}

// Плавно скрывает карту (обратный fade: контент -> затемнение), затем уничтожает поверхность.
void WaylandApp::hide() {
    if (!visible_) return;
    if (!overlay_configured_ || !overlay_surface_ || open_progress_ <= 0.01) {
        forceHide();
        return;
    }
    if (closing_) return;
    closing_ = true;
    overlay_animating_ = true;
    dirty_ = true;
    redrawIfNeeded();
    flush();
}

// Переключает видимость карты (открывает, если скрыта; скрывает, если открыта).
void WaylandApp::toggle() {
    if (visible_ && !closing_) hide();
    else show();
}

// Применяет только те системные настройки, которые реально изменились после reload конфига.
void WaylandApp::applyConfigChanges(const Config& prev_cfg) {
    if (overlay_layer_ && prev_cfg.general.keyboard_mode != cfg_.general.keyboard_mode) {
        zwlr_layer_surface_v1_set_keyboard_interactivity(
            overlay_layer_, keyboardInteractivityFor(cfg_.general.keyboard_mode));
        wl_surface_commit(overlay_surface_);
    }
    bool trigger_changed =
        prev_cfg.trigger.mode != cfg_.trigger.mode ||
        prev_cfg.trigger.position != cfg_.trigger.position ||
        prev_cfg.trigger.size != cfg_.trigger.size;
    if (trigger_changed) {
        destroyTriggerSurface();
        createTriggerSurface();
    }
    if (overlay_surface_ && prev_cfg.general.pass_through_top != cfg_.general.pass_through_top) {
        updateInputRegion();
        wl_surface_commit(overlay_surface_);
    }
    bindings_.configure(cfg_.binds);
    updateMods();
    markDirty();
    flush();
}

// Помечает кадр к перерисовке, если карта сейчас видна.
void WaylandApp::markDirty() {
    if (visible_) dirty_ = true;
}

// Перерисовывает и отправляет кадр композитору, только если стоит флаг dirty и поверхность настроена.
void WaylandApp::redrawIfNeeded() {
    if (!visible_ || !dirty_ || !overlay_configured_ || !overlay_surface_) return;
    // Актуализируем геометрию до acquireOverlayBuffer(), чтобы hit-test оставался валидным даже если оба SHM-буфера заняты.
    layout_.rebuild(
        niri_.store().workspaces(), niri_.store().windowsMut(), cfg_, width_, height_, input_.verticalScrollRow(),
        view_left_cache_, input_.colScrollMap(), &input_.rowSlidePx());

    ShmBuffer* buf = acquireOverlayBuffer(width_, height_);
    if (!buf) {
        // Оба буфера заняты: ставим frame-callback, чтобы не потерять текущий dirty-кадр/закрытие/анимацию.
        if (!frame_cb_) {
            static const wl_callback_listener frame_listener = { onFrameDone };
            frame_cb_ = wl_surface_frame(overlay_surface_);
            wl_callback_add_listener(frame_cb_, &frame_listener, this);
            wl_surface_commit(overlay_surface_);
            flush();
        }
        return;
    }

    // Компенсируем любой скачок базового spacer_x (горизонтальный скролл, клик ЛКМ, стрелки/Tab) плавным сдвигом.
    bool seeded_slide = false;
    for (const auto& row : layout_.rows) {
        if (row.is_new_ws_row) continue;
        auto rit = input_.rowSlidePx().find(row.ws_id);
        int cur_slide = (rit != input_.rowSlidePx().end()) ? static_cast<int>(std::lround(rit->second)) : 0;
        int base_x = row.spacer_x - cur_slide;

        auto prev_x_it = prev_spacer_x_.find(row.ws_id);
        if (prev_x_it != prev_spacer_x_.end() && prev_x_it->second != base_x) {
            int dx = base_x - prev_x_it->second;
            input_.seedRowSlide(row.ws_id, -static_cast<double>(dx));
            seeded_slide = true;
        }
        prev_spacer_x_[row.ws_id] = base_x;
    }
    if (seeded_slide) {
        layout_.rebuild(
            niri_.store().workspaces(), niri_.store().windowsMut(), cfg_, width_, height_, input_.verticalScrollRow(),
            view_left_cache_, input_.colScrollMap(), &input_.rowSlidePx());
    }

    layout_.open_progress = open_progress_;
    bool pass_through = pinned_ || cfg_.general.pass_through_top;
    if (pass_through && last_input_scrim_y_ != layout_.scrim_y) {
        updateInputRegion();
    }
    cairo_t* cr = cairo_create(buf->cairo_surface);
    RenderView view{
        input_.cursorX(),
        input_.cursorY(),
        input_.newWsHoverT(),
        &input_.dragState(),
        &input_.dropTarget(),
        &input_.dropAnim(),
        &input_.closingCards(),
        &input_.radialMenu(),
        &input_.listMenu(),
    };
    renderer_.render(cr, layout_, niri_.store().windows(), view, cfg_);
    cairo_destroy(cr);

    buf->busy = true;
    wl_surface_attach(overlay_surface_, buf->buffer, 0, 0);
    if (compositor_ && wl_compositor_get_version(compositor_) >= 4) {
        wl_surface_damage_buffer(overlay_surface_, 0, 0, width_, height_);
    } else {
        wl_surface_damage(overlay_surface_, 0, 0, width_, height_);
    }
    if ((input_.isAnimating() || overlay_animating_ || input_.hasPendingClosingFade(niri_)) && !frame_cb_) {
        static const wl_callback_listener frame_listener = {
            onFrameDone,
        };
        frame_cb_ = wl_surface_frame(overlay_surface_);
        wl_callback_add_listener(frame_cb_, &frame_listener, this);
    }
    wl_surface_commit(overlay_surface_);
    dirty_ = false;
    flush();
}

// Делает один тик анимаций (вызывается из wl_surface_frame только пока есть активные анимации).
void WaylandApp::stepAnimations() {
    if (!visible_ || (!input_.isAnimating() && !overlay_animating_ && !input_.hasPendingClosingFade(niri_))) {
        has_anim_time_ = false;
        return;
    }
    auto now = std::chrono::steady_clock::now();
    double dt = has_anim_time_
        ? std::chrono::duration<double>(now - last_anim_time_).count()
        : (1.0 / 60.0);
    if (dt > 0.05) dt = 0.05;
    last_anim_time_ = now;
    has_anim_time_ = true;

    if (overlay_animating_) {
        if (!closing_) {
            constexpr double kOpenDuration = 0.24;
            open_progress_ = std::min(1.0, open_progress_ + dt / kOpenDuration);
            if (open_progress_ >= 1.0) overlay_animating_ = false;
            dirty_ = true;
        } else {
            constexpr double kCloseDuration = 0.18;
            open_progress_ = std::max(0.0, open_progress_ - dt / kCloseDuration);
            dirty_ = true;
            if (open_progress_ <= 0.0) {
                forceHide();
                return;
            }
        }
    }

    if (input_.stepAnimations(dt, niri_, layout_)) {
        dirty_ = true;
    }
    if (!input_.isAnimating() && !overlay_animating_) {
        has_anim_time_ = false;
    }
}

// Возвращает таймаут (мс) для poll(): 16 мс при закрытии, остаток hover-задержки или -1 в покое.
int WaylandApp::nextTimeoutMs() const {
    if (closing_) return 16;
    if (hover_trigger_pending_) {
        auto now = std::chrono::steady_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(hover_trigger_deadline_ - now).count();
        return (ms <= 0) ? 0 : static_cast<int>(ms);
    }
    return -1;
}

// Обрабатывает срабатывание таймера poll() (фаза закрытия или hover-триггер).
void WaylandApp::handleTimeout() {
    if (closing_) {
        stepAnimations();
        return;
    }
    if (hover_trigger_pending_ && std::chrono::steady_clock::now() >= hover_trigger_deadline_) {
        hover_trigger_pending_ = false;
        if (!visible_) show();
    }
}

// Применяет результат обработчика ввода: скрыть карту или пометить кадр к перерисовке.
void WaylandApp::handleInputResult(const InputResult& res) {
    if (res.request_close) {
        hide();
    } else if (res.dirty) {
        markDirty();
    }
}

// Привязывает нужные Wayland-глобалы (compositor, shm, wlr-layer-shell, seat).
void WaylandApp::onRegistryGlobal(void* data, wl_registry* reg, uint32_t name, const char* iface, uint32_t ver) {
    auto* self = static_cast<WaylandApp*>(data);
    std::string_view name_sv(iface);

    if (name_sv == wl_compositor_interface.name) {
        self->compositor_name_ = name;
        self->compositor_ = static_cast<wl_compositor*>(
            wl_registry_bind(reg, name, &wl_compositor_interface, std::min<uint32_t>(ver, 4)));
    } else if (name_sv == wl_shm_interface.name) {
        self->shm_name_ = name;
        self->shm_ = static_cast<wl_shm*>(
            wl_registry_bind(reg, name, &wl_shm_interface, 1));
    } else if (name_sv == zwlr_layer_shell_v1_interface.name) {
        self->layer_shell_name_ = name;
        self->layer_shell_ = static_cast<zwlr_layer_shell_v1*>(
            wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, std::min<uint32_t>(ver, 4)));
    } else if (name_sv == wl_seat_interface.name && !self->seat_) {
        static const wl_seat_listener seat_listener = {
            onSeatCapabilities,
            onSeatName,
        };
        self->seat_name_ = name;
        self->seat_ = static_cast<wl_seat*>(
            wl_registry_bind(reg, name, &wl_seat_interface, std::min<uint32_t>(ver, 7)));
        wl_seat_add_listener(self->seat_, &seat_listener, self);
    }
}

// Освобождает привязанные Wayland-глобалы при их удалении композитором.
void WaylandApp::onRegistryRemove(void* data, wl_registry*, uint32_t name) {
    auto* self = static_cast<WaylandApp*>(data);
    if (name == self->seat_name_) {
        if (self->pointer_) { wl_pointer_destroy(self->pointer_); self->pointer_ = nullptr; }
        if (self->keyboard_) { wl_keyboard_destroy(self->keyboard_); self->keyboard_ = nullptr; }
        if (self->seat_) { wl_seat_destroy(self->seat_); self->seat_ = nullptr; }
        self->pointer_focus_ = nullptr;
        self->hover_trigger_pending_ = false;
        self->bindings_.clear();
        self->seat_name_ = 0;
    } else if (name == self->layer_shell_name_) {
        self->forceHide();
        self->destroyTriggerSurface();
        if (self->layer_shell_) { zwlr_layer_shell_v1_destroy(self->layer_shell_); self->layer_shell_ = nullptr; }
        self->layer_shell_name_ = 0;
    } else if (name == self->shm_name_) {
        self->forceHide();
        self->destroyTriggerSurface();
        if (self->shm_) { wl_shm_destroy(self->shm_); self->shm_ = nullptr; }
        self->shm_name_ = 0;
    } else if (name == self->compositor_name_) {
        self->forceHide();
        self->destroyTriggerSurface();
        if (self->compositor_) { wl_compositor_destroy(self->compositor_); self->compositor_ = nullptr; }
        self->compositor_name_ = 0;
    }
}

// Создаёт обработчики мыши и клавиатуры, когда композитор объявляет их возможности.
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
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && self->pointer_) {
        wl_pointer_destroy(self->pointer_);
        self->pointer_ = nullptr;
        self->pointer_focus_ = nullptr;
        self->hover_trigger_pending_ = false;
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
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && self->keyboard_) {
        wl_keyboard_destroy(self->keyboard_);
        self->keyboard_ = nullptr;
        self->bindings_.clear();
    }
}

// Заглушка имени seat.
void WaylandApp::onSeatName(void*, wl_seat*, const char*) {}

// Сохраняет поверхность под курсором и передаёт начальные координаты в InputController.
void WaylandApp::onPointerEnter(void* data, wl_pointer*, uint32_t, wl_surface* surf, wl_fixed_t sx, wl_fixed_t sy) {
    auto* self = static_cast<WaylandApp*>(data);
    self->pointer_focus_ = surf;
    if (surf == self->trigger_surface_ && self->cfg_.trigger.mode == TriggerMode::Hover && !self->visible_) {
        if (self->cfg_.trigger.hover_delay_ms <= 0) {
            self->show();
        } else {
            self->hover_trigger_pending_ = true;
            self->hover_trigger_deadline_ =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(self->cfg_.trigger.hover_delay_ms);
        }
        return;
    }
    if (surf == self->overlay_surface_ && !self->closing_) {
        auto res = self->input_.onPointerMotion(wl_fixed_to_double(sx), wl_fixed_to_double(sy), self->layout_, self->niri_, self->cfg_);
        self->handleInputResult(res);
    }
}

// Сбрасывает ссылку на поверхность под курсором и залипшие кнопки мыши при выходе указателя.
void WaylandApp::onPointerLeave(void* data, wl_pointer*, uint32_t, wl_surface* surf) {
    auto* self = static_cast<WaylandApp*>(data);
    if (surf == self->trigger_surface_) self->hover_trigger_pending_ = false;
    if (surf == self->overlay_surface_) {
        self->bindings_.clearButtons();
        self->updateMods();
    }
    if (self->pointer_focus_ == surf) self->pointer_focus_ = nullptr;
}

// Передаёт движение курсора по overlay в InputController.
void WaylandApp::onPointerMotion(void* data, wl_pointer*, uint32_t, wl_fixed_t sx, wl_fixed_t sy) {
    auto* self = static_cast<WaylandApp*>(data);
    if (self->overlay_surface_ && self->pointer_focus_ == self->overlay_surface_ && !self->closing_) {
        auto res = self->input_.onPointerMotion(wl_fixed_to_double(sx), wl_fixed_to_double(sy), self->layout_, self->niri_, self->cfg_);
        self->handleInputResult(res);
    }
}

// Обрабатывает клик по экранному триггеру (открывает карту) или по overlay.
void WaylandApp::onPointerButton(void* data, wl_pointer*, uint32_t, uint32_t, uint32_t button, uint32_t state) {
    auto* self = static_cast<WaylandApp*>(data);
    bool pressed = (state == WL_POINTER_BUTTON_STATE_PRESSED);
    if (self->trigger_surface_ && self->pointer_focus_ == self->trigger_surface_) {
        if (pressed && self->cfg_.trigger.mode == TriggerMode::Click) self->show();
        return;
    }
    if (self->overlay_surface_ && self->pointer_focus_ == self->overlay_surface_) {
        if (self->closing_) {
            if (pressed) self->forceHide();
            return;
        }
        if (self->bindings_.onPointerButton(button, pressed)) {
            self->updateMods();
            return;
        }
        bool close_on_empty = !(self->pinned_ || self->cfg_.general.pass_through_top);
        auto res = self->input_.onPointerButton(
            button, pressed, self->mods_, self->layout_, self->niri_, self->cfg_, close_on_empty);
        self->handleInputResult(res);
    }
}

// Накапливает дельты горизонтального/вертикального скролла до события wl_pointer::frame.
void WaylandApp::onPointerAxis(void* data, wl_pointer*, uint32_t, uint32_t axis, wl_fixed_t value) {
    auto* self = static_cast<WaylandApp*>(data);
    if (self->closing_ || !self->overlay_surface_ || self->pointer_focus_ != self->overlay_surface_) return;
    double v = wl_fixed_to_double(value);
    if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) self->pending_axis_x_ += v;
    else if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) self->pending_axis_y_ += v;
    self->has_pending_axis_ = true;
}

// Применяет накопленные за кадр дельты скролла в InputController.
void WaylandApp::onPointerFrame(void* data, wl_pointer*) {
    auto* self = static_cast<WaylandApp*>(data);
    if (!self->has_pending_axis_) return;
    auto res = self->input_.onScroll(
        self->pending_axis_x_, self->pending_axis_y_, self->bindings_.shiftHeld(), self->layout_, self->cfg_);
    self->pending_axis_x_ = 0.0;
    self->pending_axis_y_ = 0.0;
    self->has_pending_axis_ = false;
    self->handleInputResult(res);
}

// Заглушки вспомогательных событий оси колеса.
void WaylandApp::onPointerAxisSource(void*, wl_pointer*, uint32_t) {}
void WaylandApp::onPointerAxisStop(void*, wl_pointer*, uint32_t, uint32_t) {}
void WaylandApp::onPointerAxisDiscrete(void*, wl_pointer*, uint32_t, int32_t) {}

// Загружает XKB-раскладку клавиатуры, переданную композитором.
void WaylandApp::onKeyboardKeymap(void* data, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size) {
    auto* self = static_cast<WaylandApp*>(data);
    constexpr uint32_t kMaxKeymapBytes = 16 * 1024 * 1024;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0 || size > kMaxKeymapBytes) {
        ::close(fd);
        return;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(size)) {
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
    self->xkb_keymap_ = xkb_keymap_new_from_buffer(
        self->xkb_ctx_, map, size, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    ::munmap(map, size);
    ::close(fd);
    self->xkb_state_ = self->xkb_keymap_ ? xkb_state_new(self->xkb_keymap_) : nullptr;
}

// Заглушка входа фокуса клавиатуры.
void WaylandApp::onKeyboardEnter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {}

// Сбрасывает все модификаторы при потере фокуса клавиатуры, чтобы клавиши не «залипали».
void WaylandApp::onKeyboardLeave(void* data, wl_keyboard*, uint32_t, wl_surface*) {
    auto* self = static_cast<WaylandApp*>(data);
    self->bindings_.clear();
    self->updateMods();
}

// Единая точка обновления флагов модификаторов через адаптер InputBindings.
void WaylandApp::updateMods() {
    mods_ = bindings_.resolve();
    auto res = input_.onModifiersChanged(mods_, layout_, niri_);
    handleInputResult(res);
}

// Обрабатывает нажатие/отпускание клавиши (бинды через InputBindings, навигацию через XKB).
void WaylandApp::onKeyboardKey(void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state) {
    auto* self = static_cast<WaylandApp*>(data);
    if (!self->visible_) return;
    if (self->closing_) {
        if (state == WL_KEYBOARD_KEY_STATE_PRESSED) self->forceHide();
        return;
    }
    bool pressed = (state == WL_KEYBOARD_KEY_STATE_PRESSED);

    if (self->bindings_.onKey(key, pressed)) {
        self->updateMods();
        return;
    }

    if (!self->xkb_state_) return;
    xkb_keysym_t sym = xkb_state_key_get_one_sym(self->xkb_state_, key + 8);
    auto res = self->input_.onKey(sym, pressed, self->layout_, self->niri_, self->cfg_);
    self->handleInputResult(res);
}

// Обновляет состояние системных модификаторов Shift/Ctrl/Alt/Super от XKB.
void WaylandApp::onKeyboardModifiers(void* data, wl_keyboard*, uint32_t, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
    auto* self = static_cast<WaylandApp*>(data);
    if (!self->xkb_state_) return;
    xkb_state_update_mask(self->xkb_state_, depressed, latched, locked, 0, 0, group);
    self->bindings_.setXkbMods(
        xkb_state_mod_name_is_active(self->xkb_state_, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0,
        xkb_state_mod_name_is_active(self->xkb_state_, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0,
        xkb_state_mod_name_is_active(self->xkb_state_, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0,
        xkb_state_mod_name_is_active(self->xkb_state_, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0);
    self->updateMods();
}

// Заглушка параметров автоповтора клавиш.
void WaylandApp::onKeyboardRepeatInfo(void*, wl_keyboard*, int32_t, int32_t) {}

// Подтверждает размер overlay-поверхности от композитора и рисует первый кадр.
void WaylandApp::onOverlayConfigure(void* data, zwlr_layer_surface_v1* ls, uint32_t serial, uint32_t w, uint32_t h) {
    auto* self = static_cast<WaylandApp*>(data);
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    constexpr uint32_t kMaxSurfDim = 32768;
    if (w > 0) self->width_ = static_cast<int>(std::min(w, kMaxSurfDim));
    if (h > 0) self->height_ = static_cast<int>(std::min(h, kMaxSurfDim));
    self->overlay_configured_ = true;
    self->updateInputRegion();
    self->dirty_ = true;
    self->redrawIfNeeded();
}

// Закрывает карту, если композитор принудительно закрыл overlay-поверхность.
void WaylandApp::onOverlayClosed(void* data, zwlr_layer_surface_v1*) {
    auto* self = static_cast<WaylandApp*>(data);
    self->forceHide();
}

// Подтверждает размер поверхности-триггера и создаёт для неё прозрачный буфер.
void WaylandApp::onTriggerConfigure(void* data, zwlr_layer_surface_v1* ls, uint32_t serial, uint32_t w, uint32_t h) {
    auto* self = static_cast<WaylandApp*>(data);
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    constexpr uint32_t kMaxSurfDim = 32768;
    int cw = (w > 0) ? static_cast<int>(std::min(w, kMaxSurfDim)) : 0;
    int ch = (h > 0) ? static_cast<int>(std::min(h, kMaxSurfDim)) : 0;
    if (cw > 0) self->trigger_w_ = cw;
    if (ch > 0) self->trigger_h_ = ch;
    if (cw > 0 && (self->cfg_.trigger.position == TriggerPosition::Bottom ||
                   self->cfg_.trigger.position == TriggerPosition::Top)) {
        self->width_ = cw;
    }
    if (ch > 0 && (self->cfg_.trigger.position == TriggerPosition::Left ||
                   self->cfg_.trigger.position == TriggerPosition::Right)) {
        self->height_ = ch;
    }
    self->paintTriggerBuffer();
}

// Освобождает триггер при его закрытии композитором (например, при отключении монитора).
void WaylandApp::onTriggerClosed(void* data, zwlr_layer_surface_v1*) {
    auto* self = static_cast<WaylandApp*>(data);
    self->destroyTriggerSurface();
}

} // namespace tabmgr
