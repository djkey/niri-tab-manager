#pragma once

#include "menu/list_menu.hpp"
#include "menu/radial_menu.hpp"
#include "model/layout.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace tabmgr {

struct DragState {
    bool active_press = false;
    bool is_dragging = false;
    int float_target_ws_idx = 0;    // Целевой стол при перетаскивании в правую зону плавающих окон (0 = левая тайловая область)
    uint64_t source_card_id = 0;
    // Копия карточки по значению: безопасно даже если окно закроется во время перетаскивания.
    std::optional<WindowCard> ghost_card;
    int source_ws_idx = 0;
    int orig_slot_idx = 0;
    int ghost_w = 0;
    int ghost_h = 0;
    double press_x = 0.0;
    double press_y = 0.0;
    double grab_offset_x = 0.0;
    double grab_offset_y = 0.0;
    std::vector<uint64_t> moving_ids;
};

struct DropAnim {
    bool active = false;
    uint64_t target_id = 0;
    std::optional<WindowCard> card;
    double start_x = 0.0;
    double start_y = 0.0;
    double target_x = 0.0;
    double target_y = 0.0;
    int w = 0;
    int h = 0;
    double elapsed = 0.0;
    double duration = 0.16;
};

struct ClosingCardAnim {
    WindowCard card;
    double tilt_t = 0.0;        // 0..1 наклон («потеряла опору») — висит под наклоном, пока окно живо в Niri
    double fade_t = 0.0;        // 0..1 исчезновение — стартует только после исчезновения окна из Niri
    bool gone_from_niri = false;
};

// Лёгкий read-only снимок состояния взаимодействия для Renderer (без зависимости от InputController).
struct RenderView {
    double cursor_x = 0.0;
    double cursor_y = 0.0;
    double new_ws_hover_t = 0.0;
    const DragState* drag = nullptr;
    const DropTarget* drop_target = nullptr;
    const DropAnim* drop_anim = nullptr;
    const std::unordered_map<uint64_t, ClosingCardAnim>* closing_cards = nullptr;
    const RadialMenu* radial_menu = nullptr;
    const ListMenu* list_menu = nullptr;
};

} // namespace tabmgr
