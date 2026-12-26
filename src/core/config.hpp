#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace tabmgr {

// Цвет в нормализованном формате RGBA (0.0 .. 1.0) для Cairo.
struct Color {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    double a = 1.0;

    // Парсит цвет из строки "#RRGGBB", "RRGGBB", "#RRGGBBAA" или "RRGGBBAA" (опционально переопределяет прозрачность).
    static Color hex(const std::string& str, double alpha_override = -1.0);
    // Создаёт цвет из значений 0..255 и прозрачности 0.0..1.0.
    static Color rgba(int r, int g, int b, double a);
    // Форматирует цвет в строку "#RRGGBB" или "#RRGGBBAA" (если alpha < 1.0).
    std::string toHex() const;
};

enum class KeyboardMode {
    None,
    OnDemand,
    Exclusive,
};

enum class ContextMenuMode {
    Radial,
    List,
};

enum class TriggerMode {
    None,
    Click,
    Hover,
};

enum class TriggerPosition {
    Bottom,
    Top,
    Left,
    Right,
    BottomLeft,
    BottomRight,
    TopLeft,
    TopRight,
};

struct TriggerConfig {
    TriggerMode mode = TriggerMode::Click;
    TriggerPosition position = TriggerPosition::Bottom;
    int size = 3;
    int hover_delay_ms = 120;
};

struct GeneralConfig {
    KeyboardMode keyboard_mode = KeyboardMode::OnDemand;
    ContextMenuMode context_menu = ContextMenuMode::Radial;
    bool pass_through_top = false;
    std::string icon_pack; // Пусто = авто (hicolor, Papirus, Adwaita, pixmaps)
};

struct BindsConfig {
    std::string app_select = "shift";
    std::string row_select = "ctrl";
    std::string multi_select = "alt";

    // Отбрасывает дублирующиеся комбинации по порядку приоритета:
    // app_select -> row_select -> multi_select.
    void resolveConflicts();
};

struct LayoutConfig {
    double scale_k = 0.1;
    int min_card_width = 40;
    int visible_rows = 4;
    int visible_side_cards = 4;
    int row_height = 76;
    int row_gap = 10;
    int card_gap = 8;
    int peek_height = 36;
    int viewport_padding = 4;
    int scrim_extra_padding = 36;
    int drag_threshold_px = 8;
    int card_padding_x = 8;
    int card_padding_y = 6;
    int card_radius = 4;
    int border_width = 2;
    int drop_indicator_width = 4;

    // Возвращает безопасный коэффициент масштаба scale_k / 0.1 в диапазоне [0.05, 10.0].
    double scaleRatio() const;
    // Возвращает копию геометрии, пропорционально отмасштабированную по scale_k (база 0.1).
    LayoutConfig scaled() const;
};

struct ThemeConfig {
    // Шрифты
    std::string font_family = "Pixelify Sans, JetBrainsMono Nerd Font, monospace";
    double app_font_size = 11.0;
    double title_main_font_size = 12.0;
    double title_sub_font_size = 11.0;

    // Фон нижней области (scrim)
    Color scrim_top = Color::rgba(10, 12, 20, 0.0);
    Color scrim_mid = Color::rgba(10, 12, 20, 0.65);
    Color scrim_bottom = Color::rgba(10, 12, 20, 0.90);

    // Вьюпорт камеры
    Color viewport_fill = Color::rgba(0, 229, 255, 0.05);
    Color viewport_border = Color::rgba(0, 229, 255, 0.42);
    Color viewport_shifted_fill = Color::rgba(0, 229, 255, 0.10);
    Color viewport_shifted_border = Color::hex("#00e5ff");

    // Обычная карточка
    Color card_bg = Color::hex("#121524");
    Color card_border = Color::hex("#2a3352");
    Color card_hover_bg = Color::hex("#1a2034");
    Color card_hover_border = Color::hex("#00e5ff");
    Color card_text_app = Color::hex("#b0bce0");
    Color card_text_main = Color::hex("#d7e0ff");
    Color card_text_sub = Color::hex("#8d9ac4");

    // Активная карточка (текущее фокусное окно)
    Color active_bg = Color::hex("#09263c");
    Color active_border = Color::hex("#ffb700");
    Color active_text_app = Color::hex("#ffffff");
    Color active_text_main = Color::hex("#ffffff");
    Color active_text_sub = Color::hex("#a0f0ff");

    // Якорь неактивного рабочего стола
    Color anchor_bg = Color::hex("#241e12");
    Color anchor_border = Color::hex("#00ffff");
    Color anchor_text_app = Color::hex("#ffe082");
    Color anchor_text_main = Color::hex("#fff8e1");
    Color anchor_text_sub = Color::hex("#e6c885");

    // Призрак при перетаскивании и индикатор вставки
    Color ghost_bg = Color::rgba(13, 30, 48, 0.55);
    Color ghost_border = Color::rgba(0, 255, 255, 0.85);
    Color placeholder_border = Color::rgba(0, 229, 255, 0.35);
    Color drop_indicator = Color::hex("#00e5ff");

    // Слот создания нового стола (+ New)
    Color new_ws_bg = Color::rgba(18, 21, 36, 0.40);
    Color new_ws_border = Color::hex("#2a3352");
    Color new_ws_text = Color::hex("#4a5780");
    Color new_ws_hover_bg = Color::rgba(0, 229, 255, 0.08);
    Color new_ws_hover_border = Color::hex("#00e5ff");
    Color new_ws_hover_text = Color::hex("#00e5ff");

    // Прозрачности фоновой иконки и карточек
    double icon_opacity_normal = 0.22;
    double icon_opacity_anchor = 0.32;
    double icon_opacity_active = 0.46;
    double icon_opacity_peek = 0.15;
    double icon_hover_boost = 0.24;
    double icon_opacity_max = 0.70;
    double peek_card_opacity = 0.35;
    double peek_card_hover_opacity = 0.70;
    double peek_row_opacity = 0.35;
};

struct MenuConfig {
    // Порядок и состав команд верхнего уровня меню (пусто = встроенный дефолт).
    std::vector<std::string> items;
};

struct Config {
    GeneralConfig general;
    LayoutConfig layout;
    ThemeConfig theme;
    BindsConfig binds;
    MenuConfig menu;
    TriggerConfig trigger;
    std::unordered_map<std::string, std::string> apps; // [apps] lower-case app_id -> display_name

    // Путь к config.ini ($XDG_CONFIG_HOME/nirimap/config.ini, иначе ~/.config/nirimap/config.ini, иначе "config.ini").
    static std::string defaultPath();

    // Загружает конфиг из INI-файла; если файла нет — создаёт дефолтную копию с комментариями.
    // Для отсутствующих/закомментированных полей сохраняются встроенные дефолты.
    bool load(const std::string& path = defaultPath());

    // Генерирует дефолтный config.ini с комментариями к каждому разделу и параметру.
    bool writeDefault(const std::string& path = defaultPath()) const;
};

} // namespace tabmgr
