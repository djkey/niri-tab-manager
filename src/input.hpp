#pragma once

#include "config.hpp"
#include "layout.hpp"
#include "niri_ipc.hpp"

#include <cstdint>
#include <unordered_map>

namespace tabmgr {

struct DragState {
    bool active_press = false;
    bool is_dragging = false;
    uint64_t source_card_id = 0;
    const WindowCard* ghost_card = nullptr;
    int source_ws_idx = 0;
    int orig_slot_idx = 0;
    int ghost_w = 0;
    int ghost_h = 0;
    double press_x = 0.0;
    double press_y = 0.0;
    double grab_offset_x = 0.0;
    double grab_offset_y = 0.0;
};

struct InputResult {
    bool dirty = false;
    bool request_close = false;
};

class InputController {
public:
    void reset(const MapLayout& layout, uint64_t active_win_id);

    InputResult onPointerMotion(double x, double y, MapLayout& layout, const Config& cfg);
    InputResult onPointerButton(uint32_t button, bool pressed, MapLayout& layout, NiriIpc& niri, const Config& cfg);
    InputResult onScroll(double dx, double dy, bool shift_held, MapLayout& layout, const Config& cfg);
    InputResult onKey(uint32_t keysym, bool pressed, MapLayout& layout, NiriIpc& niri, const Config& cfg);

    double cursorX() const { return cursor_x_; }
    double cursorY() const { return cursor_y_; }
    bool isNewWsHovered() const { return new_ws_hovered_; }
    const DragState& dragState() const { return drag_; }
    const DropTarget& dropTarget() const { return drop_target_; }
    double verticalScrollRow() const { return vscroll_row_; }
    std::unordered_map<uint64_t, int>& colScrollMap() { return col_scroll_map_; }

private:
    int computeTargetColIndex(const MapLayout& layout, const DropTarget& dt, uint64_t moved_id) const;

    double cursor_x_ = 0.0;
    double cursor_y_ = 0.0;
    uint64_t hovered_card_id_ = 0;
    bool new_ws_hovered_ = false;
    uint64_t initial_active_win_id_ = 0;

    double vscroll_row_ = 0.0;
    std::unordered_map<uint64_t, int> col_scroll_map_;

    DragState drag_;
    DropTarget drop_target_;
};

} // namespace tabmgr
