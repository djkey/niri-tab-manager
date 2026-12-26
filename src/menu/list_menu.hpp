#pragma once

#include "core/config.hpp"
#include "menu/menu_types.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace tabmgr {

struct ListMenuItem {
    MenuAction action = MenuAction::None;
    const char* label = "";
    bool enabled = true;
    bool alt_icon = false;
    bool has_submenu = false;
    std::optional<Color> color;
    double width_proportion = 1.0;
    FloatSnap float_snap = FloatSnap::CenterFull;
};

// Состояние классического выпадающего контекстного меню с подменю (режим context_menu = list).
class ListMenu {
public:
    static constexpr double kPadY = 4.0;
    static constexpr int kWidth = 172;
    static constexpr int kSubWidth = 148;
    static constexpr int kItemHeight = 28;

    bool isOpen() const { return open_; }
    double x() const { return x_; }
    double y() const { return y_; }
    int hoveredIndex() const { return hovered_idx_; }
    double openProgress() const { return open_progress_; }
    bool applyToApp() const { return apply_to_app_; }
    bool isFullscreen() const { return is_fullscreen_; }
    const std::vector<uint64_t>& targetWindowIds() const { return target_ids_; }
    const std::vector<ListMenuItem>& items() const { return items_; }

    bool isSubOpen() const { return sub_open_; }
    int subParentIndex() const { return sub_parent_idx_; }
    double subX() const { return sub_x_; }
    double subY() const { return sub_y_; }
    int subHoveredIndex() const { return sub_hovered_idx_; }
    double subOpenProgress() const { return sub_open_progress_; }
    const std::vector<ListMenuItem>& subItems() const { return sub_items_; }

    // Открывает основное выпадающее меню в точке (x, y) с ограничением по размерам монитора.
    void open(
        double x,
        double y,
        int monitor_w,
        int monitor_h,
        std::vector<uint64_t> targets,
        const MenuContext& ctx,
        const std::vector<std::string>& menu_items = {});

    // Возвращает true, если точка (x, y) попадает внутрь основной панели или открытого подменю.
    bool containsPoint(double x, double y) const;

    // Обновляет наведение и раскрывает подменю Color/Size. Возвращает true, если состояние изменилось.
    bool updateCursor(double x, double y, int monitor_w, int monitor_h);

    // Обрабатывает клик ЛКМ: на активном пункте заполняет out_result, закрывает меню и возвращает true;
    // на disabled-пункте, заголовке подменю, отступе или вне меню возвращает false (не закрывает).
    bool handleClick(MenuResult& out_result, std::vector<uint64_t>& out_targets, bool& out_apply_to_app);

    // Продвигает анимацию раскрытия списка и подменю (от 1-го пункта вниз).
    bool stepAnimation(double dt);

    // Закрывает меню и подменю.
    void cancel();

private:
    void openSubmenu(int parent_idx, int monitor_w, int monitor_h);

    bool open_ = false;
    double x_ = 0.0;
    double y_ = 0.0;
    int hovered_idx_ = -1;
    double open_progress_ = 1.0;
    bool apply_to_app_ = false;
    bool is_fullscreen_ = false;
    bool is_floating_single_ = false;
    std::vector<uint64_t> target_ids_;
    std::vector<ListMenuItem> items_;

    bool sub_open_ = false;
    int sub_parent_idx_ = -1;
    double sub_x_ = 0.0;
    double sub_y_ = 0.0;
    int sub_hovered_idx_ = -1;
    double sub_open_progress_ = 1.0;
    std::vector<ListMenuItem> sub_items_;
};

} // namespace tabmgr
