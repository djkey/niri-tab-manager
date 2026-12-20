#pragma once

#include <string>

namespace tabmgr {

// Цвет в нормализованном формате RGBA (0.0 .. 1.0) для Cairo.
struct Color {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    double a = 1.0;

    // Парсит цвет из строки "#RRGGBB" или "#RRGGBBAA" (опционально переопределяет прозрачность).
    static Color hex(const std::string& str, double alpha_override = -1.0);
    // Создаёт цвет из значений 0..255 и прозрачности 0.0..1.0.
    static Color rgba(int r, int g, int b, double a);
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
    int trigger_height = 3;
    int drag_threshold_px = 8;
    int card_padding_x = 8;
    int card_padding_y = 6;
    int card_radius = 4;
    int border_width = 2;
    int drop_indicator_width = 4;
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
    Color active_border = Color::hex("#00ffff");
    Color active_text_app = Color::hex("#ffffff");
    Color active_text_main = Color::hex("#ffffff");
    Color active_text_sub = Color::hex("#a0f0ff");

    // Якорь неактивного рабочего стола
    Color anchor_bg = Color::hex("#241e12");
    Color anchor_border = Color::hex("#ffb700");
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

struct Config {
    LayoutConfig layout;
    ThemeConfig theme;

    // Путь к ~/.config/niri-tab-manager/config.json
    static std::string defaultPath();

    // Загружает конфиг из файла; если файла нет — оставляет дефолты.
    bool load(const std::string& path = defaultPath());
};

} // namespace tabmgr
