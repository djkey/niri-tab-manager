#pragma once

#include "config.hpp"
#include "layout.hpp"
#include "list_menu.hpp"
#include "niri_ipc.hpp"
#include "radial_menu.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tabmgr {

// Логические модификаторы выбора (заполняются по [binds]: по умолчанию Shift / Ctrl / Alt).
struct Modifiers {
    bool shift = false; // app_select (все окна программы)
    bool ctrl = false;  // row_select (вся строка)
    bool alt = false;   // multi_select (произвольный мультивыбор)
};

struct DragState {
    bool active_press = false;
    bool is_dragging = false;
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

struct InputResult {
    bool dirty = false;
    bool request_close = false;
};

class InputController {
public:
    void reset(const MapLayout& layout, uint64_t active_win_id);

    InputResult onPointerMotion(double x, double y, MapLayout& layout, NiriIpc& niri, const Config& cfg);
    InputResult onPointerButton(
        uint32_t button,
        bool pressed,
        const Modifiers& mods,
        MapLayout& layout,
        NiriIpc& niri,
        const Config& cfg,
        bool close_on_empty_click = true);
    InputResult onModifiersChanged(const Modifiers& mods, MapLayout& layout, NiriIpc& niri);
    InputResult onScroll(double dx, double dy, bool shift_held, MapLayout& layout, const Config& cfg);
    InputResult onKey(uint32_t keysym, bool pressed, MapLayout& layout, NiriIpc& niri, const Config& cfg);

    // Единая функция выбора целевых окон для ЛКМ, СКМ и ПКМ по активным модификаторам.
    std::vector<uint64_t> resolveTargetWindows(
        const WindowCard* card,
        const Modifiers& mods,
        const NiriIpc& niri) const;

    // Делает один шаг плавных анимаций (скролл, hover, доводка drag-and-drop).
    // Возвращает true, если кадр нужно перерисовать.
    bool stepAnimations(double dt, NiriIpc& niri, const MapLayout& layout);
    bool isAnimating() const { return animating_; }
    // Проверяет, есть ли среди закрываемых карточек окна, уже удалённые из Niri (нужно будить анимацию исчезновения).
    bool hasPendingClosingFade(const NiriIpc& niri) const;

    double cursorX() const { return cursor_x_; }
    double cursorY() const { return cursor_y_; }
    bool isNewWsHovered() const { return new_ws_hovered_; }
    double newWsHoverT() const { return new_ws_hover_t_; }
    const DragState& dragState() const { return drag_; }
    const DropAnim& dropAnim() const { return drop_anim_; }
    const std::unordered_map<uint64_t, ClosingCardAnim>& closingCards() const { return closing_cards_; }
    const DropTarget& dropTarget() const { return drop_target_; }
    const RadialMenu& radialMenu() const { return radial_menu_; }
    const ListMenu& listMenu() const { return list_menu_; }
    bool isAnyMenuOpen() const { return radial_menu_.isOpen() || list_menu_.isOpen(); }
    double verticalScrollRow() const { return vscroll_row_; }
    std::unordered_map<uint64_t, int>& colScrollMap() { return col_scroll_map_; }
    const std::unordered_map<uint64_t, double>& rowSlidePx() const { return row_slide_px_; }
    void seedRowSlide(uint64_t ws_id, double delta_px);

private:
    int computeTargetColIndex(const MapLayout& layout, const DropTarget& dt, uint64_t moved_id) const;
    void syncSelectionFlags(const MapLayout& layout, NiriIpc& niri) const;
    void applyMenuResult(
        const MenuResult& rr,
        const std::vector<uint64_t>& ids,
        bool apply_to_app,
        NiriIpc& niri);
    void startClosingAnim(const std::vector<uint64_t>& ids, const NiriIpc& niri);
    InputResult handleMiddleClick(int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri);
    InputResult handleRightButton(bool pressed, int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri, const Config& cfg);
    InputResult handleLeftButton(bool pressed, int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri, const Config& cfg, bool close_on_empty_click);

    double cursor_x_ = 0.0;
    double cursor_y_ = 0.0;
    uint64_t hovered_card_id_ = 0;
    bool new_ws_hovered_ = false;
    double new_ws_hover_t_ = 0.0;
    uint64_t initial_active_win_id_ = 0;

    Modifiers mods_;
    std::unordered_set<uint64_t> multi_selected_;

    double vscroll_row_ = 0.0;
    double vscroll_target_ = 0.0;
    std::unordered_map<uint64_t, int> col_scroll_map_;
    std::unordered_map<uint64_t, double> row_slide_px_;
    bool animating_ = false;

    DragState drag_;
    DropAnim drop_anim_;
    std::unordered_map<uint64_t, ClosingCardAnim> closing_cards_;
    DropTarget drop_target_;
    RadialMenu radial_menu_;
    ListMenu list_menu_;
};

} // namespace tabmgr
