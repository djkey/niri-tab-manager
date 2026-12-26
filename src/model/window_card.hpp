#pragma once

#include "core/config.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json_fwd.hpp>

namespace tabmgr {

class AppInfo;

enum class CardState {
    Normal,
    TargetAnchor,
    FocusedActive,
};

// Прямоугольник карточки на экране (в пикселях) и проверка попадания курсора.
struct CardRect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    bool contains(int px, int py) const {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }
};

// Базовый класс окна. Для каждого окна Niri создаётся свой экземпляр.
// Хранит данные из системы, состояние, вычисленную позицию на карте и текстовое представление.
class WindowCard {
public:
    uint64_t id = 0;
    std::string title;
    std::string app_id;
    int32_t pid = 0;
    uint64_t workspace_id = 0;
    bool is_focused = false;
    bool is_floating = false;
    bool is_fullscreen = false; // Локальный трекинг (Niri 26.04 IPC пока не отдаёт is_fullscreen)
    bool is_frozen = false;     // Кэшированный статус SIGSTOP (обновляется вне цикла рендера)

    // Позиция в scrolling layout Niri (0 = отсутствует, например floating)
    int col = 0;
    int row = 0;
    int tile_w = 0;
    int tile_h = 0;
    int window_w = 0;
    int window_h = 0;
    uint64_t focus_timestamp_ns = 0;

    // Ссылка на общий объект программы (1:N). Может быть nullptr до привязки в NiriIpc.
    AppInfo* app = nullptr;

    // Локальные переопределения окна (приоритет выше, чем у AppInfo).
    std::optional<Color> custom_color;

    // Вычисляемые поля раскладки и взаимодействия
    int ws_idx = 0;
    int slot_idx = 0;
    int orig_col_idx = 0;
    int card_w = 0;
    CardRect rect;
    CardState state = CardState::Normal;
    bool is_peek = false;
    bool is_hovered = false;
    double hover_t = 0.0; // Плавный прогресс наведения 0.0..1.0 для анимации
    bool is_selected = false;
    bool is_dragging = false;

    // Возвращает кэшированный статус заморозки процесса (SIGSTOP).
    bool effectiveFrozen() const { return is_frozen; }
    // Возвращает эффективный акцентный цвет (локальный у окна, иначе глобальный у AppInfo).
    std::optional<Color> effectiveCustomColor() const;

    // Полностью обновляет поля окна из JSON-объекта Niri (Windows / WindowOpenedOrChanged).
    // Безопасно разбирает focus_timestamp (secs + nanos) с защитой от переполнения uint64_t.
    static uint64_t parseFocusTimestampNs(const nlohmann::json& ts);
    void updateFromJson(const nlohmann::json& j);
    // Обновляет только геометрию/позицию из вложенного поля layout (WindowLayoutsChanged).
    void updateLayoutFromJson(const nlohmann::json& layout);

    // Проверяет, попал ли клик/курсор в границы этой карточки.
    bool hitTest(int px, int py) const { return rect.contains(px, py); }
    // Считает ширину карточки на миникарте пропорционально реальной ширине окна.
    int computeCardWidth(int monitor_width, double scale_k, int min_width) const;

    // Возвращает короткое имя приложения для верхней строки карточки (например, "VS Code").
    std::string displayAppName() const;
    // Режет заголовок по разделителям и возвращает до max_lines строк (последний сегмент отбрасывается).
    std::vector<std::string> splitTitleLines(size_t max_lines = 3) const;
    // Возвращает список возможных имён иконки в порядке приоритета для поиска на диске.
    std::vector<std::string> iconCandidates() const;
};

} // namespace tabmgr
