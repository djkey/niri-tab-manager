#include "window_card.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace tabmgr {

// Вспомогательные функции для работы со строками (используются только внутри этого файла).
namespace {

// Переводит строку в нижний регистр для сравнения app_id без учёта регистра.
std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Убирает пробелы в начале и в конце строки.
std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

// Убирает маркер несохранённого файла ("● " или "* ") в начале заголовка.
std::string stripLeadingUnsavedMarker(const std::string& s) {
    std::string t = trim(s);
    // Убираем ведущие маркеры "● " (UTF-8: E2 97 8F) или "* "
    if (t.rfind("\xE2\x97\x8F", 0) == 0) {
        return trim(t.substr(3));
    }
    if (!t.empty() && t[0] == '*') {
        return trim(t.substr(1));
    }
    return t;
}

// Проверяет, начинается ли строка с одного из разделителей (окружённого пробелами)
size_t matchSeparator(const std::string& s, size_t pos) {
    if (pos >= s.size() || !std::isspace(static_cast<unsigned char>(s[pos]))) return 0;
    size_t i = pos;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;

    static const char* kSeps[] = {"-", "\xE2\x80\x93", "\xE2\x80\x94", "\xE2\x88\x92", "|", "\xE2\x80\xA2", "\xC2\xB7"};
    for (const char* sep : kSeps) {
        std::string_view sv(sep);
        if (s.compare(i, sv.size(), sv) == 0) {
            size_t after = i + sv.size();
            if (after < s.size() && std::isspace(static_cast<unsigned char>(s[after]))) {
                while (after < s.size() && std::isspace(static_cast<unsigned char>(s[after]))) ++after;
                return after - pos;
            }
        }
    }
    return 0;
}

} // namespace

// Читает позицию в ленте (col, row) и размеры тайла/окна из JSON-поля layout от Niri.
void WindowCard::updateLayoutFromJson(const nlohmann::json& layout) {
    col = 0;
    row = 0;
    if (layout.contains("pos_in_scrolling_layout") && layout["pos_in_scrolling_layout"].is_array()) {
        const auto& pos = layout["pos_in_scrolling_layout"];
        if (pos.size() >= 2 && pos[0].is_number_integer() && pos[1].is_number_integer()) {
            col = pos[0].get<int>();
            row = pos[1].get<int>();
        }
    }
    if (layout.contains("tile_size") && layout["tile_size"].is_array()) {
        const auto& sz = layout["tile_size"];
        if (sz.size() >= 2 && sz[0].is_number() && sz[1].is_number()) {
            tile_w = static_cast<int>(std::lround(sz[0].get<double>()));
            tile_h = static_cast<int>(std::lround(sz[1].get<double>()));
        }
    }
    if (layout.contains("window_size") && layout["window_size"].is_array()) {
        const auto& sz = layout["window_size"];
        if (sz.size() >= 2 && sz[0].is_number() && sz[1].is_number()) {
            window_w = static_cast<int>(std::lround(sz[0].get<double>()));
            window_h = static_cast<int>(std::lround(sz[1].get<double>()));
        }
    }
}

// Заполняет все системные поля окна из JSON-объекта Niri (id, title, app_id, pid, фокус, layout, timestamp).
void WindowCard::updateFromJson(const nlohmann::json& j) {
    if (j.contains("id") && j["id"].is_number_unsigned()) id = j["id"].get<uint64_t>();
    title = (j.contains("title") && j["title"].is_string()) ? j["title"].get<std::string>() : "";
    app_id = (j.contains("app_id") && j["app_id"].is_string()) ? j["app_id"].get<std::string>() : "";
    pid = (j.contains("pid") && j["pid"].is_number_integer()) ? j["pid"].get<int32_t>() : 0;
    workspace_id = (j.contains("workspace_id") && j["workspace_id"].is_number_unsigned())
        ? j["workspace_id"].get<uint64_t>() : 0;
    is_focused = j.value("is_focused", false);
    is_floating = j.value("is_floating", false);

    if (j.contains("layout") && j["layout"].is_object()) {
        updateLayoutFromJson(j["layout"]);
    }
    if (j.contains("focus_timestamp") && j["focus_timestamp"].is_object()) {
        const auto& ts = j["focus_timestamp"];
        uint64_t secs = ts.value("secs", uint64_t{0});
        uint64_t nanos = ts.value("nanos", uint64_t{0});
        focus_timestamp_ns = secs * 1000000000ULL + nanos;
    } else {
        focus_timestamp_ns = 0;
    }
}

// Переводит реальную ширину окна (tile_w или window_w) в ширину карточки на миникарте.
// Если размер неизвестен — берёт половину ширины монитора.
int WindowCard::computeCardWidth(int monitor_width, double scale_k, int min_width) const {
    int raw_w = tile_w > 0 ? tile_w : (window_w > 0 ? window_w : monitor_width / 2);
    return std::max(static_cast<int>(std::lround(raw_w * scale_k)), min_width);
}

// Превращает технический app_id (например, "org.gnome.Nautilus") в короткое читаемое имя ("Files").
std::string WindowCard::displayAppName() const {
    if (app_id.empty()) return "app";
    std::string s = toLower(app_id);
    if (s.find("code") != std::string::npos) return "VS Code";
    if (s.find("chrome") != std::string::npos) return "Chrome";
    if (s.find("foot") != std::string::npos) return "Foot";
    if (s.find("kitty") != std::string::npos) return "Kitty";
    if (s.find("nautilus") != std::string::npos) return "Files";
    if (s.find("steam") != std::string::npos) return "Steam";
    if (s.find("telegram") != std::string::npos) return "Telegram";

    size_t dot = app_id.rfind('.');
    return (dot != std::string::npos && dot + 1 < app_id.size()) ? app_id.substr(dot + 1) : app_id;
}

// Режет заголовок окна по разделителям (" - ", " | ", " — " и т.д.) на строки.
// Последняя часть (обычно дубль названия приложения) отбрасывается.
std::vector<std::string> WindowCard::splitTitleLines(size_t max_lines) const {
    std::string t = stripLeadingUnsavedMarker(title);
    if (t.empty()) return {"\xE2\x80\x94"};

    std::vector<std::string> parts;
    size_t start = 0;
    for (size_t i = 0; i < t.size();) {
        size_t sep_len = matchSeparator(t, i);
        if (sep_len > 0) {
            std::string part = trim(t.substr(start, i - start));
            if (!part.empty()) parts.push_back(std::move(part));
            i += sep_len;
            start = i;
        } else {
            ++i;
        }
    }
    std::string last = trim(t.substr(start));
    if (!last.empty()) parts.push_back(std::move(last));

    if (parts.size() > 1) parts.pop_back();
    if (parts.empty()) return {t};
    if (parts.size() > max_lines) parts.resize(max_lines);
    return parts;
}

// Составляет упорядоченный список имён файлов иконок, которые стоит искать в темах системы.
std::vector<std::string> WindowCard::iconCandidates() const {
    std::vector<std::string> out;
    if (app_id.empty()) {
        out.push_back("application-x-executable");
        return out;
    }

    std::string s = toLower(app_id);
    if (s.find("code") != std::string::npos) {
        out.push_back("vscode");
        out.push_back("code");
        out.push_back("com.visualstudio.code");
    } else if (s.find("chrome") != std::string::npos) {
        out.push_back("google-chrome");
        out.push_back("chromium");
        out.push_back("google-chrome-stable");
    } else if (s.find("foot") != std::string::npos) {
        out.push_back("foot");
    } else if (s.find("kitty") != std::string::npos) {
        out.push_back("kitty");
    } else if (s.find("nautilus") != std::string::npos || s.find("files") != std::string::npos) {
        out.push_back("org.gnome.Nautilus");
        out.push_back("system-file-manager");
    } else if (s.find("steam") != std::string::npos) {
        out.push_back("steam");
    } else if (s.find("telegram") != std::string::npos) {
        out.push_back("telegram");
        out.push_back("org.telegram.desktop");
    }

    out.push_back(app_id);
    out.push_back(s);
    size_t dot = app_id.rfind('.');
    if (dot != std::string::npos && dot + 1 < app_id.size()) {
        std::string base = app_id.substr(dot + 1);
        out.push_back(base);
        out.push_back(toLower(base));
    }
    out.push_back("application-x-executable");
    return out;
}

} // namespace tabmgr
