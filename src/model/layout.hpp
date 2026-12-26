#pragma once

#include "core/config.hpp"
#include "model/workspace_row.hpp"

#include <unordered_map>
#include <vector>

namespace tabmgr {

struct DropTarget {
    bool valid = false;
    int target_ws_idx = 0;
    int slot = 0;
    bool is_new_ws_row = false;
    bool is_between_rows = false; // Вставка нового рабочего стола в зазор между строками: ------[+]------
    int indicator_x = 0;
    int indicator_y = 0;
    int indicator_h = 0;
};

struct MapLayout {
    int monitor_w = 1920;
    int monitor_h = 1080;
    int scrim_y = 0;
    int scrim_h = 0;
    int scroll_area_y = 0;
    int scroll_area_h = 0;

    int viewport_x = 0;
    int viewport_w = 192;
    bool has_floating = false;
    int float_divider_x = 0;
    int float_zone_x = 0;
    int float_zone_w = 0;
    int float_card_size = 0;
    double open_progress = 1.0; // 0..1 для двухфазного появления/закрытия карты (scrim -> контент)

    std::vector<WorkspaceRow> rows;

    void rebuild(
        const std::vector<WorkspaceInfo>& wss,
        std::vector<WindowCard>& wins,
        const Config& cfg,
        int mon_w,
        int mon_h,
        double vertical_scroll_row,
        std::unordered_map<uint64_t, int>& view_left_cache,
        const std::unordered_map<uint64_t, int>& col_scroll_map,
        const std::unordered_map<uint64_t, double>* row_slide_px = nullptr);

    double maxScrollRow(const Config& cfg) const;
    int rowIndexForActive() const;

    // Возвращает id карточки окна под координатами (px, py) или 0, если мимо.
    uint64_t hitTestCard(int px, int py) const;
    const WorkspaceRow* hitTestNewWsRow(int px, int py) const;
    // Возвращает строку, в чью правую зону плавающих окон попала точка (px, py).
    const WorkspaceRow* hitTestFloatZone(int px, int py) const;
    DropTarget computeDropTarget(
        int px,
        int py,
        int source_ws_idx,
        int orig_slot_idx,
        const LayoutConfig& cfg) const;
};

} // namespace tabmgr
