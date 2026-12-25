#include "icon_cache.hpp"
#include "string_util.hpp"

#include <cstdlib>
#include <filesystem>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>
#include <sstream>

namespace fs = std::filesystem;

namespace tabmgr {

namespace {

// Разбивает переменную окружения с разделителем ':' (например, XDG_DATA_DIRS) в список путей.
std::vector<std::string> splitColon(const char* env_val) {
    std::vector<std::string> out;
    if (!env_val || !*env_val) return out;
    std::stringstream ss(env_val);
    std::string item;
    while (std::getline(ss, item, ':')) {
        if (!item.empty()) out.push_back(std::move(item));
    }
    return out;
}

// Проверяет, заканчивается ли строка заданным суффиксом (например, ".svg").
bool endsWith(const std::string& s, const char* suffix) {
    std::string_view sv(suffix);
    return s.size() >= sv.size() && s.compare(s.size() - sv.size(), sv.size(), sv) == 0;
}

} // namespace

IconCache::IconCache() {
    std::vector<std::string> data_dirs;
    if (const char* xdg_home = std::getenv("XDG_DATA_HOME"); xdg_home && *xdg_home) {
        data_dirs.push_back(xdg_home);
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        data_dirs.push_back(std::string(home) + "/.local/share");
    }

    auto xdg_dirs = splitColon(std::getenv("XDG_DATA_DIRS"));
    if (xdg_dirs.empty()) {
        data_dirs.push_back("/run/current-system/sw/share");
        data_dirs.push_back("/usr/local/share");
        data_dirs.push_back("/usr/share");
    } else {
        for (auto& d : xdg_dirs) data_dirs.push_back(std::move(d));
    }

    static const char* kThemeSubdirs[] = {
        "icons/hicolor/scalable/apps",
        "icons/hicolor/128x128/apps",
        "icons/hicolor/64x64/apps",
        "icons/hicolor/48x48/apps",
        "icons/Papirus/64x64/apps",
        "icons/Papirus/48x48/apps",
        "icons/Adwaita/scalable/apps",
        "icons/Adwaita/64x64/apps",
        "icons/Adwaita/48x48/apps",
        "pixmaps",
    };

    for (const auto& base : data_dirs) {
        for (const char* sub : kThemeSubdirs) {
            std::string full = base + "/" + sub;
            std::error_code ec;
            if (fs::is_directory(full, ec)) {
                search_dirs_.push_back(std::move(full));
            }
        }
    }
}

IconCache::~IconCache() {
    for (auto& [key, surf] : cache_) {
        if (surf) cairo_surface_destroy(surf);
    }
    cache_.clear();
}

// Ищет первый подходящий файл .svg или .png по списку имён-кандидатов в каталогах тем иконок.
std::string IconCache::findIconFile(const std::vector<std::string>& candidates) const {
    static const char* kExts[] = {".svg", ".png"};
    std::error_code ec;
    for (const auto& name : candidates) {
        if (name.empty()) continue;
        // Защита от path traversal в app_id / имени иконки.
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
            name.find("..") != std::string::npos) {
            continue;
        }
        for (const auto& dir : search_dirs_) {
            for (const char* ext : kExts) {
                std::string p = dir + "/" + name + ext;
                if (fs::is_regular_file(p, ec)) return p;
            }
        }
    }
    return "";
}

// Загружает SVG (через librsvg) или PNG (через gdk-pixbuf) в поверхность Cairo нужного размера.
cairo_surface_t* IconCache::loadIconSurface(const std::string& path, int target_size) const {
    if (target_size <= 0) return nullptr;
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, target_size, target_size);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return nullptr;
    }
    cairo_t* cr = cairo_create(surf);

    bool ok = false;
    if (endsWith(path, ".svg")) {
        GError* err = nullptr;
        RsvgHandle* handle = rsvg_handle_new_from_file(path.c_str(), &err);
        if (handle) {
            RsvgRectangle viewport{0.0, 0.0, static_cast<double>(target_size), static_cast<double>(target_size)};
            ok = rsvg_handle_render_document(handle, cr, &viewport, &err);
            g_object_unref(handle);
        }
        if (err) g_error_free(err);
    } else {
        GError* err = nullptr;
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(path.c_str(), target_size, target_size, TRUE, &err);
        if (pb) {
            int w = gdk_pixbuf_get_width(pb);
            int h = gdk_pixbuf_get_height(pb);
            int rowstride = gdk_pixbuf_get_rowstride(pb);
            int n_channels = gdk_pixbuf_get_n_channels(pb);
            const guchar* pixels = gdk_pixbuf_get_pixels(pb);

            cairo_surface_t* img = (w > 0 && h > 0 && n_channels >= 1 && pixels)
                ? cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h)
                : nullptr;
            if (img && cairo_surface_status(img) == CAIRO_STATUS_SUCCESS) {
                unsigned char* dst = cairo_image_surface_get_data(img);
                int dst_stride = cairo_image_surface_get_stride(img);

                for (int y = 0; y < h; ++y) {
                    const guchar* srow = pixels + y * rowstride;
                    uint32_t* drow = reinterpret_cast<uint32_t*>(dst + y * dst_stride);
                    for (int x = 0; x < w; ++x) {
                        const guchar* p = srow + x * n_channels;
                        guchar r = 0, g = 0, b = 0, a = 255;
                        if (n_channels >= 3) {
                            r = p[0]; g = p[1]; b = p[2];
                            a = (n_channels >= 4) ? p[3] : 255;
                        } else {
                            // 1 канал (grayscale) или 2 канала (grayscale + alpha)
                            r = g = b = p[0];
                            a = (n_channels == 2) ? p[1] : 255;
                        }
                        // Premultiplied ARGB
                        uint32_t pr = (r * a) / 255;
                        uint32_t pg = (g * a) / 255;
                        uint32_t pb_v = (b * a) / 255;
                        drow[x] = (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb_v;
                    }
                }
                cairo_surface_mark_dirty(img);
                cairo_set_source_surface(cr, img, (target_size - w) / 2.0, (target_size - h) / 2.0);
                cairo_paint(cr);
                ok = true;
            }
            if (img) cairo_surface_destroy(img);
            g_object_unref(pb);
        }
        if (err) g_error_free(err);
    }

    cairo_destroy(cr);
    if (!ok) {
        cairo_surface_destroy(surf);
        return nullptr;
    }
    return surf;
}

// Возвращает иконку из кэша по app_id; если её ещё нет — один раз загружает с диска и запоминает.
cairo_surface_t* IconCache::get(const WindowCard& card, int target_size) {
    std::string key = card.app_id.empty() ? strutil::kUnknownAppKey : card.app_id;
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second;

    std::string path = findIconFile(card.iconCandidates());
    cairo_surface_t* surf = path.empty() ? nullptr : loadIconSurface(path, target_size);
    cache_[key] = surf;
    return surf;
}

// Прогревает кэш иконок (и внутреннюю инициализацию librsvg) для всех текущих окон при старте.
void IconCache::warmup(const std::vector<WindowCard>& windows, int target_size) {
    for (const auto& card : windows) {
        (void)get(card, target_size);
    }
}

} // namespace tabmgr
