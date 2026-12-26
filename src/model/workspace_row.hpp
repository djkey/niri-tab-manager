#pragma once

#include "core/config.hpp"
#include "model/window_card.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tabmgr {

struct WorkspaceInfo {
    uint64_t id = 0;
    int idx = 0;
    std::string name;
    std::string output;
    bool is_active = false;
    bool is_focused = false;
    uint64_t active_window_id = 0;
};

struct RowCard {
    uint64_t card_id = 0;
    int width = 0;
    int orig_col_idx = 0;
    bool is_peek = false;
    int col = 0;
    CardRect rect;
};

struct WorkspaceRow {
    uint64_t ws_id = 0;
    int ws_idx = 0;
    bool is_active = false;
    bool is_new_ws_row = false;
    uint64_t active_window_id = 0;

    std::vector<RowCard> cards;
    std::vector<RowCard> float_cards; // Отдельная правая карусель плавающих окон этого стола
    int left_width = 0;
    int right_span = 0;
    int spacer_x = 0;
    int float_x = 0; // Экранная координата X начала правой зоны плавающих окон
    std::optional<int> active_screen_x;
    bool is_shifted = false;

    int first_vp_idx = 0;
    int total_tiled = 0;
    int min_scroll_step = 0;
    int max_scroll_step = 0;

    // Позиция на экране после layout
    int y = 0;
    int height = 0;
    int track_x = 0;
    double opacity = 1.0;
};

// Вычисляет строку рабочего стола с реконструкцией камеры Niri (viewLeft) и обрезкой по side_cards.
WorkspaceRow buildWorkspaceRow(
    const WorkspaceInfo& ws,
    const std::vector<WindowCard*>& ws_windows,
    int monitor_width,
    const LayoutConfig& cfg,
    std::unordered_map<uint64_t, int>& view_left_cache,
    const std::unordered_map<uint64_t, int>& col_scroll_map);

// Вычисляет последовательность focus-window, чтобы восстановить левую/правую половину вьюпорта
// вокруг якорного окна после перемещения карточки.
std::vector<uint64_t> computeViewportRestoreSequence(
    const std::vector<WindowCard>& all_windows,
    uint64_t ws_id,
    uint64_t anchor_win_id,
    const WindowCard& moved_win,
    int new_col_idx,
    bool is_moved_into_ws,
    int monitor_width,
    const LayoutConfig& cfg);

} // namespace tabmgr
