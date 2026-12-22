#include "config.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace tabmgr {

namespace {

// Переводит один шестнадцатеричный символ ('0'..'9', 'a'..'f', 'A'..'F') в число 0..15.
int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
}

// Читает пару hex-символов как байт 0..255.
int hexByte(const std::string& s, size_t pos) {
    return (hexDigit(s[pos]) << 4) | hexDigit(s[pos + 1]);
}

// Читает целое число из JSON по ключу, если оно там есть и имеет нужный тип.
void readInt(const nlohmann::json& j, const char* key, int& out) {
    if (j.contains(key) && j[key].is_number_integer()) out = j[key].get<int>();
}

// Читает дробное число из JSON по ключу.
void readDouble(const nlohmann::json& j, const char* key, double& out) {
    if (j.contains(key) && j[key].is_number()) out = j[key].get<double>();
}

// Читает строку из JSON по ключу.
void readString(const nlohmann::json& j, const char* key, std::string& out) {
    if (j.contains(key) && j[key].is_string()) out = j[key].get<std::string>();
}

// Читает цвет из JSON: поддерживает строку "#RRGGBB[AA]" или массив [r, g, b, a].
void readColor(const nlohmann::json& j, const char* key, Color& out) {
    if (!j.contains(key)) return;
    const auto& v = j[key];
    if (v.is_string()) {
        out = Color::hex(v.get<std::string>());
    } else if (v.is_array() && v.size() >= 3) {
        int r = v[0].get<int>();
        int g = v[1].get<int>();
        int b = v[2].get<int>();
        double a = (v.size() >= 4) ? v[3].get<double>() : 1.0;
        out = Color::rgba(r, g, b, a);
    }
}

} // namespace

// Парсит цвет из строки "#RRGGBB" или "#RRGGBBAA" (с опциональным переопределением alpha).
Color Color::hex(const std::string& str, double alpha_override) {
    Color c;
    std::string s = str;
    if (!s.empty() && s[0] == '#') s.erase(0, 1);
    if (s.size() == 6 || s.size() == 8) {
        c.r = hexByte(s, 0) / 255.0;
        c.g = hexByte(s, 2) / 255.0;
        c.b = hexByte(s, 4) / 255.0;
        c.a = (s.size() == 8) ? (hexByte(s, 6) / 255.0) : 1.0;
    }
    if (alpha_override >= 0.0) c.a = alpha_override;
    return c;
}

// Создаёт цвет из компонент 0..255 и прозрачности 0.0..1.0.
Color Color::rgba(int r, int g, int b, double a) {
    return Color{r / 255.0, g / 255.0, b / 255.0, a};
}

// Возвращает путь по умолчанию к файлу конфигурации пользователя.
std::string Config::defaultPath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return std::string(xdg) + "/niri-tab-manager/config.json";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::string(home) + "/.config/niri-tab-manager/config.json";
    }
    return "config.json";
}

// Загружает параметры layout и theme из файла; при его отсутствии оставляет дефолты.
bool Config::load(const std::string& path) {
    std::ifstream file(path);
    if (!file.is_open()) {
        return false; // Используем дефолты
    }

    try {
        nlohmann::json root;
        file >> root;

        if (root.contains("layout") && root["layout"].is_object()) {
            const auto& l = root["layout"];
            readDouble(l, "scale_k", layout.scale_k);
            readInt(l, "min_card_width", layout.min_card_width);
            readInt(l, "visible_rows", layout.visible_rows);
            readInt(l, "visible_side_cards", layout.visible_side_cards);
            readInt(l, "row_height", layout.row_height);
            readInt(l, "row_gap", layout.row_gap);
            readInt(l, "card_gap", layout.card_gap);
            readInt(l, "peek_height", layout.peek_height);
            readInt(l, "viewport_padding", layout.viewport_padding);
            readInt(l, "scrim_extra_padding", layout.scrim_extra_padding);
            readInt(l, "trigger_height", layout.trigger_height);
            readInt(l, "drag_threshold_px", layout.drag_threshold_px);
            readInt(l, "card_padding_x", layout.card_padding_x);
            readInt(l, "card_padding_y", layout.card_padding_y);
            readInt(l, "card_radius", layout.card_radius);
            readInt(l, "border_width", layout.border_width);
            readInt(l, "drop_indicator_width", layout.drop_indicator_width);
        }

        if (root.contains("theme") && root["theme"].is_object()) {
            const auto& t = root["theme"];
            readString(t, "font_family", theme.font_family);
            readDouble(t, "app_font_size", theme.app_font_size);
            readDouble(t, "title_main_font_size", theme.title_main_font_size);
            readDouble(t, "title_sub_font_size", theme.title_sub_font_size);

            readColor(t, "scrim_top", theme.scrim_top);
            readColor(t, "scrim_mid", theme.scrim_mid);
            readColor(t, "scrim_bottom", theme.scrim_bottom);

            readColor(t, "viewport_fill", theme.viewport_fill);
            readColor(t, "viewport_border", theme.viewport_border);
            readColor(t, "viewport_shifted_fill", theme.viewport_shifted_fill);
            readColor(t, "viewport_shifted_border", theme.viewport_shifted_border);

            readColor(t, "card_bg", theme.card_bg);
            readColor(t, "card_border", theme.card_border);
            readColor(t, "card_hover_bg", theme.card_hover_bg);
            readColor(t, "card_hover_border", theme.card_hover_border);
            readColor(t, "card_text_app", theme.card_text_app);
            readColor(t, "card_text_main", theme.card_text_main);
            readColor(t, "card_text_sub", theme.card_text_sub);

            readColor(t, "active_bg", theme.active_bg);
            readColor(t, "active_border", theme.active_border);
            readColor(t, "active_text_app", theme.active_text_app);
            readColor(t, "active_text_main", theme.active_text_main);
            readColor(t, "active_text_sub", theme.active_text_sub);

            readColor(t, "anchor_bg", theme.anchor_bg);
            readColor(t, "anchor_border", theme.anchor_border);
            readColor(t, "anchor_text_app", theme.anchor_text_app);
            readColor(t, "anchor_text_main", theme.anchor_text_main);
            readColor(t, "anchor_text_sub", theme.anchor_text_sub);

            readColor(t, "ghost_bg", theme.ghost_bg);
            readColor(t, "ghost_border", theme.ghost_border);
            readColor(t, "placeholder_border", theme.placeholder_border);
            readColor(t, "drop_indicator", theme.drop_indicator);

            readColor(t, "new_ws_bg", theme.new_ws_bg);
            readColor(t, "new_ws_border", theme.new_ws_border);
            readColor(t, "new_ws_text", theme.new_ws_text);
            readColor(t, "new_ws_hover_bg", theme.new_ws_hover_bg);
            readColor(t, "new_ws_hover_border", theme.new_ws_hover_border);
            readColor(t, "new_ws_hover_text", theme.new_ws_hover_text);

            readDouble(t, "icon_opacity_normal", theme.icon_opacity_normal);
            readDouble(t, "icon_opacity_anchor", theme.icon_opacity_anchor);
            readDouble(t, "icon_opacity_active", theme.icon_opacity_active);
            readDouble(t, "icon_opacity_peek", theme.icon_opacity_peek);
            readDouble(t, "icon_hover_boost", theme.icon_hover_boost);
            readDouble(t, "icon_opacity_max", theme.icon_opacity_max);
            readDouble(t, "peek_card_opacity", theme.peek_card_opacity);
            readDouble(t, "peek_card_hover_opacity", theme.peek_card_hover_opacity);
            readDouble(t, "peek_row_opacity", theme.peek_row_opacity);
        }
        return true;
    } catch (const std::exception& e) {
        std::cerr << "[config] Failed to parse " << path << ": " << e.what() << "\n";
        return false;
    }
}

} // namespace tabmgr
