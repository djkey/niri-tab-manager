#pragma once

#include "config.hpp"
#include "layout.hpp"
#include "niri_ipc.hpp"
#include "radial_menu.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tabmgr {

struct Modifiers {
    bool shift = false; // App (все окна программы)
    bool ctrl = false;  // Row (вся строка)
    bool alt = false;   // Multi (произвольный мультивыбор)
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
        const Config& cfg);
    InputResult onModifiersChanged(const Modifiers& mods, MapLayout& layout, NiriIpc& niri);
    InputResult onScroll(double dx, double dy, bool shift_held, MapLayout& layout, const Config& cfg);
    InputResult onKey(uint32_t keysym, bool pressed, MapLayout& layout, NiriIpc& niri, const Config& cfg);

    // Единая функция выбора целевых окон для ЛКМ, СКМ и ПКМ по активным модификаторам.
    std::vector<uint64_t> resolveTargetWindows(
        const WindowCard* card,
        const Modifiers& mods,
        const NiriIpc& niri) const;

    double cursorX() const { return cursor_x_; }
    double cursorY() const { return cursor_y_; }
    bool isNewWsHovered() const { return new_ws_hovered_; }
    const DragState& dragState() const { return drag_; }
    const DropTarget& dropTarget() const { return drop_target_; }
    const RadialMenu& radialMenu() const { return radial_menu_; }
    double verticalScrollRow() const { return vscroll_row_; }
    std::unordered_map<uint64_t, int>& colScrollMap() { return col_scroll_map_; }

private:
    int computeTargetColIndex(const MapLayout& layout, const DropTarget& dt, uint64_t moved_id) const;
    void syncSelectionFlags(const MapLayout& layout, NiriIpc& niri) const;
    void applyRadialResult(
        const RadialResult& rr,
        const std::vector<uint64_t>& ids,
        bool apply_to_app,
        NiriIpc& niri);
    InputResult handleMiddleClick(int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri);
    InputResult handleRightButton(bool pressed, int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri);
    InputResult handleLeftButton(bool pressed, int ix, int iy, const Modifiers& mods, MapLayout& layout, NiriIpc& niri, const Config& cfg);

    double cursor_x_ = 0.0;
    double cursor_y_ = 0.0;
    uint64_t hovered_card_id_ = 0;
    bool new_ws_hovered_ = false;
    uint64_t initial_active_win_id_ = 0;

    Modifiers mods_;
    std::unordered_set<uint64_t> multi_selected_;

    double vscroll_row_ = 0.0;
    std::unordered_map<uint64_t, int> col_scroll_map_;

    DragState drag_;
    DropTarget drop_target_;
    RadialMenu radial_menu_;
};

} // namespace tabmgr
