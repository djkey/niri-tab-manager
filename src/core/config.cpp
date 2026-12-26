#include "core/config.hpp"
#include "core/config_template.hpp"
#include "core/paths.hpp"
#include "core/string_util.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_set>

namespace fs = std::filesystem;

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

using strutil::trim;
using strutil::toLower;

// Безопасно парсит целое число; при ошибке оставляет исходное значение.
void parseInt(const std::string& val, int& out) {
    try {
        size_t pos = 0;
        int v = std::stoi(val, &pos);
        if (pos == val.size()) out = v;
    } catch (...) {}
}

// Безопасно парсит дробное число (отсеивает NaN/Inf); при ошибке оставляет исходное значение.
void parseDouble(const std::string& val, double& out) {
    try {
        size_t pos = 0;
        double v = std::stod(val, &pos);
        if (pos == val.size() && std::isfinite(v)) out = v;
    } catch (...) {}
}

// Безопасно парсит логическое значение (true/false/1/0/yes/no/on/off).
void parseBool(const std::string& val, bool& out) {
    std::string l = toLower(val);
    if (l == "true" || l == "1" || l == "yes" || l == "on") out = true;
    else if (l == "false" || l == "0" || l == "no" || l == "off") out = false;
}

// Безопасно парсит HEX-цвет ("#RRGGBB"/"#RRGGBBAA", можно без #); при ошибке оставляет исходное значение.
void parseColor(const std::string& val, Color& out) {
    if (!strutil::isValidHexColor(val)) return;
    out = Color::hex(val);
}

// Применяет одну пару (key = value) из секции [general].
void applyGeneral(GeneralConfig& g, const std::string& key, const std::string& val) {
    if (key == "keyboard_mode") {
        std::string l = toLower(val);
        if (l == "none") g.keyboard_mode = KeyboardMode::None;
        else if (l == "on_demand") g.keyboard_mode = KeyboardMode::OnDemand;
        else if (l == "exclusive") g.keyboard_mode = KeyboardMode::Exclusive;
    } else if (key == "context_menu") {
        std::string l = toLower(val);
        if (l == "radial") g.context_menu = ContextMenuMode::Radial;
        else if (l == "list") g.context_menu = ContextMenuMode::List;
    } else if (key == "pass_through_top") {
        parseBool(val, g.pass_through_top);
    } else if (key == "icon_pack") {
        g.icon_pack = val;
    }
}

// Применяет одну пару (key = value) из секции [layout] с безопасными ограничениями диапазонов.
void applyLayout(LayoutConfig& l, const std::string& key, const std::string& val) {
    auto clampInt = [](int& v, int lo, int hi) { v = std::max(lo, std::min(hi, v)); };
    if (key == "scale_k") {
        parseDouble(val, l.scale_k);
        l.scale_k = std::max(0.005, std::min(1.0, l.scale_k));
    }
    else if (key == "min_card_width") { parseInt(val, l.min_card_width); clampInt(l.min_card_width, 4, 2000); }
    else if (key == "visible_rows") { parseInt(val, l.visible_rows); clampInt(l.visible_rows, 1, 32); }
    else if (key == "visible_side_cards") { parseInt(val, l.visible_side_cards); clampInt(l.visible_side_cards, 0, 32); }
    else if (key == "row_height") { parseInt(val, l.row_height); clampInt(l.row_height, 8, 1000); }
    else if (key == "row_gap") { parseInt(val, l.row_gap); clampInt(l.row_gap, 0, 200); }
    else if (key == "card_gap") { parseInt(val, l.card_gap); clampInt(l.card_gap, 0, 200); }
    else if (key == "peek_height") { parseInt(val, l.peek_height); clampInt(l.peek_height, 0, 400); }
    else if (key == "viewport_padding") { parseInt(val, l.viewport_padding); clampInt(l.viewport_padding, 0, 100); }
    else if (key == "scrim_extra_padding") { parseInt(val, l.scrim_extra_padding); clampInt(l.scrim_extra_padding, 0, 400); }
    else if (key == "drag_threshold_px") { parseInt(val, l.drag_threshold_px); clampInt(l.drag_threshold_px, 0, 200); }
    else if (key == "card_padding_x") { parseInt(val, l.card_padding_x); clampInt(l.card_padding_x, 0, 100); }
    else if (key == "card_padding_y") { parseInt(val, l.card_padding_y); clampInt(l.card_padding_y, 0, 100); }
    else if (key == "card_radius") { parseInt(val, l.card_radius); clampInt(l.card_radius, 0, 100); }
    else if (key == "border_width") { parseInt(val, l.border_width); clampInt(l.border_width, 0, 32); }
    else if (key == "drop_indicator_width") { parseInt(val, l.drop_indicator_width); clampInt(l.drop_indicator_width, 1, 32); }
}

// Применяет одну пару (key = value) из секции [theme].
void applyTheme(ThemeConfig& t, const std::string& key, const std::string& val) {
    auto clampFs = [](double& v) { v = std::max(4.0, std::min(128.0, v)); };
    auto clampOp = [](double& v) { v = std::max(0.0, std::min(1.0, v)); };
    if (key == "font_family") t.font_family = val;
    else if (key == "app_font_size") { parseDouble(val, t.app_font_size); clampFs(t.app_font_size); }
    else if (key == "title_main_font_size") { parseDouble(val, t.title_main_font_size); clampFs(t.title_main_font_size); }
    else if (key == "title_sub_font_size") { parseDouble(val, t.title_sub_font_size); clampFs(t.title_sub_font_size); }

    else if (key == "scrim_top") parseColor(val, t.scrim_top);
    else if (key == "scrim_mid") parseColor(val, t.scrim_mid);
    else if (key == "scrim_bottom") parseColor(val, t.scrim_bottom);

    else if (key == "viewport_fill") parseColor(val, t.viewport_fill);
    else if (key == "viewport_border") parseColor(val, t.viewport_border);
    else if (key == "viewport_shifted_fill") parseColor(val, t.viewport_shifted_fill);
    else if (key == "viewport_shifted_border") parseColor(val, t.viewport_shifted_border);

    else if (key == "card_bg") parseColor(val, t.card_bg);
    else if (key == "card_border") parseColor(val, t.card_border);
    else if (key == "card_hover_bg") parseColor(val, t.card_hover_bg);
    else if (key == "card_hover_border") parseColor(val, t.card_hover_border);
    else if (key == "card_text_app") parseColor(val, t.card_text_app);
    else if (key == "card_text_main") parseColor(val, t.card_text_main);
    else if (key == "card_text_sub") parseColor(val, t.card_text_sub);

    else if (key == "active_bg") parseColor(val, t.active_bg);
    else if (key == "active_border") parseColor(val, t.active_border);
    else if (key == "active_text_app") parseColor(val, t.active_text_app);
    else if (key == "active_text_main") parseColor(val, t.active_text_main);
    else if (key == "active_text_sub") parseColor(val, t.active_text_sub);

    else if (key == "anchor_bg") parseColor(val, t.anchor_bg);
    else if (key == "anchor_border") parseColor(val, t.anchor_border);
    else if (key == "anchor_text_app") parseColor(val, t.anchor_text_app);
    else if (key == "anchor_text_main") parseColor(val, t.anchor_text_main);
    else if (key == "anchor_text_sub") parseColor(val, t.anchor_text_sub);

    else if (key == "ghost_bg") parseColor(val, t.ghost_bg);
    else if (key == "ghost_border") parseColor(val, t.ghost_border);
    else if (key == "placeholder_border") parseColor(val, t.placeholder_border);
    else if (key == "drop_indicator") parseColor(val, t.drop_indicator);

    else if (key == "new_ws_bg") parseColor(val, t.new_ws_bg);
    else if (key == "new_ws_border") parseColor(val, t.new_ws_border);
    else if (key == "new_ws_text") parseColor(val, t.new_ws_text);
    else if (key == "new_ws_hover_bg") parseColor(val, t.new_ws_hover_bg);
    else if (key == "new_ws_hover_border") parseColor(val, t.new_ws_hover_border);
    else if (key == "new_ws_hover_text") parseColor(val, t.new_ws_hover_text);

    else if (key == "icon_opacity_normal") { parseDouble(val, t.icon_opacity_normal); clampOp(t.icon_opacity_normal); }
    else if (key == "icon_opacity_anchor") { parseDouble(val, t.icon_opacity_anchor); clampOp(t.icon_opacity_anchor); }
    else if (key == "icon_opacity_active") { parseDouble(val, t.icon_opacity_active); clampOp(t.icon_opacity_active); }
    else if (key == "icon_opacity_peek") { parseDouble(val, t.icon_opacity_peek); clampOp(t.icon_opacity_peek); }
    else if (key == "icon_hover_boost") { parseDouble(val, t.icon_hover_boost); clampOp(t.icon_hover_boost); }
    else if (key == "icon_opacity_max") { parseDouble(val, t.icon_opacity_max); clampOp(t.icon_opacity_max); }
    else if (key == "peek_card_opacity") { parseDouble(val, t.peek_card_opacity); clampOp(t.peek_card_opacity); }
    else if (key == "peek_card_hover_opacity") { parseDouble(val, t.peek_card_hover_opacity); clampOp(t.peek_card_hover_opacity); }
    else if (key == "peek_row_opacity") { parseDouble(val, t.peek_row_opacity); clampOp(t.peek_row_opacity); }
}

// Применяет одну пару (key = value) из секции [binds].
void applyBinds(BindsConfig& b, const std::string& key, const std::string& val) {
    std::string l = toLower(val);
    if (key == "app_select") b.app_select = l;
    else if (key == "row_select") b.row_select = l;
    else if (key == "multi_select") b.multi_select = l;
}

// Применяет одну пару (key = value) из секции [menu].
void applyMenu(MenuConfig& m, const std::string& key, const std::string& val) {
    if (key != "items") return;
    m.items.clear();
    size_t start = 0;
    while (start <= val.size()) {
        size_t comma = val.find(',', start);
        std::string token = (comma == std::string::npos) ? val.substr(start) : val.substr(start, comma - start);
        token = toLower(trim(token));
        if (!token.empty()) m.items.push_back(std::move(token));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
}

// Применяет одну пару (key = value) из секции [trigger].
void applyTrigger(TriggerConfig& tr, const std::string& key, const std::string& val) {
    std::string l = toLower(val);
    if (key == "mode") {
        if (l == "none" || l == "off" || l == "disabled") tr.mode = TriggerMode::None;
        else if (l == "click") tr.mode = TriggerMode::Click;
        else if (l == "hover") tr.mode = TriggerMode::Hover;
    } else if (key == "position") {
        if (l == "bottom") tr.position = TriggerPosition::Bottom;
        else if (l == "top") tr.position = TriggerPosition::Top;
        else if (l == "left") tr.position = TriggerPosition::Left;
        else if (l == "right") tr.position = TriggerPosition::Right;
        else if (l == "bottom_left" || l == "bottom-left") tr.position = TriggerPosition::BottomLeft;
        else if (l == "bottom_right" || l == "bottom-right") tr.position = TriggerPosition::BottomRight;
        else if (l == "top_left" || l == "top-left") tr.position = TriggerPosition::TopLeft;
        else if (l == "top_right" || l == "top-right") tr.position = TriggerPosition::TopRight;
    } else if (key == "size") {
        parseInt(val, tr.size);
        tr.size = std::max(1, std::min(64, tr.size));
    } else if (key == "hover_delay_ms") {
        parseInt(val, tr.hover_delay_ms);
        tr.hover_delay_ms = std::max(0, std::min(2000, tr.hover_delay_ms));
    }
}

} // namespace

// Парсит цвет из строки "#RRGGBB"/"#RRGGBBAA" (можно без #), с опциональным переопределением alpha.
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

// Форматирует цвет в "#RRGGBB" или "#RRGGBBAA" (если alpha < 1.0).
std::string Color::toHex() const {
    auto clamp255 = [](double v) {
        return std::max(0, std::min(255, static_cast<int>(std::lround(v * 255.0))));
    };
    char buf[16];
    int ri = clamp255(r), gi = clamp255(g), bi = clamp255(b), ai = clamp255(a);
    if (ai >= 255) std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", ri, gi, bi);
    else std::snprintf(buf, sizeof(buf), "#%02x%02x%02x%02x", ri, gi, bi, ai);
    return buf;
}

// Возвращает безопасный коэффициент масштаба относительно базы 0.1.
double LayoutConfig::scaleRatio() const {
    return std::isfinite(scale_k)
        ? std::max(0.05, std::min(10.0, scale_k / 0.1))
        : 1.0;
}

// Масштабирует все размеры и отступы пропорционально scale_k относительно базы 0.1.
LayoutConfig LayoutConfig::scaled() const {
    LayoutConfig out = *this;
    const double ratio = scaleRatio();
    auto sc = [ratio](int v, int min_v) {
        return std::max(min_v, static_cast<int>(std::lround(v * ratio)));
    };
    out.min_card_width = sc(min_card_width, 4);
    out.row_height = sc(row_height, 8);
    out.row_gap = sc(row_gap, 0);
    out.card_gap = sc(card_gap, 0);
    out.peek_height = sc(peek_height, 0);
    out.viewport_padding = sc(viewport_padding, 0);
    out.scrim_extra_padding = sc(scrim_extra_padding, 0);
    out.card_padding_x = sc(card_padding_x, 0);
    out.card_padding_y = sc(card_padding_y, 0);
    out.card_radius = sc(card_radius, 0);
    out.border_width = sc(border_width, 0);
    out.drop_indicator_width = sc(drop_indicator_width, 1);
    return out;
}

// Отбрасывает дублирующиеся бинды (с учётом алиасов ctrl/control и super/mod/meta)
// по порядку приоритета: app_select -> row_select -> multi_select.
void BindsConfig::resolveConflicts() {
    std::unordered_set<std::string> used;
    auto check = [&](const char* name, std::string& bind) {
        if (bind.empty()) return;
        std::string key = strutil::canonicalBindName(strutil::toLower(strutil::trim(bind)));
        if (!used.insert(key).second) {
            std::cerr << "[config] Duplicate bind '" << bind << "' for '" << name << "' ignored\n";
            bind.clear();
        }
    };
    check("app_select", app_select);
    check("row_select", row_select);
    check("multi_select", multi_select);
}

// Возвращает путь по умолчанию к INI-файлу конфигурации пользователя.
std::string Config::defaultPath() {
    return paths::defaultConfigPath();
}

// Генерирует дефолтный config.ini с комментариями ко всем разделам и параметрам.
bool Config::writeDefault(const std::string& path) const {
    std::error_code ec;
    fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }

    std::ofstream out(path);
    if (!out.is_open()) {
        std::cerr << "[config] Failed to create default config at " << path << "\n";
        return false;
    }

    writeConfigTemplate(out, *this);

    std::cout << "[config] Created default config at " << path << "\n";
    return out.good();
}

// Загружает параметры из INI-файла; если файла нет — генерирует дефолтный config.ini.
bool Config::load(const std::string& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        writeDefault(path);
        return false; // Используются встроенные дефолты
    }
    if (!fs::is_regular_file(path, ec)) {
        std::cerr << "[config] Not a regular file: " << path << "\n";
        return false;
    }
    auto fsize = fs::file_size(path, ec);
    if (ec || fsize > 1024 * 1024) {
        std::cerr << "[config] Config file too large or unreadable: " << path << "\n";
        return false;
    }

    std::ifstream file(path);
    if (!file.is_open()) {
        return false;
    }

    std::string section;
    std::string line;
    while (std::getline(file, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        if (line.front() == '[' && line.back() == ']') {
            section = toLower(trim(line.substr(1, line.size() - 2)));
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string raw_key = trim(line.substr(0, eq));
        std::string key = toLower(raw_key);
        std::string val = trim(line.substr(eq + 1));

        if (section == "general") applyGeneral(general, key, val);
        else if (section == "layout") applyLayout(layout, key, val);
        else if (section == "theme") applyTheme(theme, key, val);
        else if (section == "binds") applyBinds(binds, key, val);
        else if (section == "menu") applyMenu(menu, key, val);
        else if (section == "trigger") applyTrigger(trigger, key, val);
        else if (section == "apps" && !raw_key.empty() && !val.empty()) apps[toLower(raw_key)] = val;
    }

    binds.resolveConflicts();
    return true;
}

} // namespace tabmgr
