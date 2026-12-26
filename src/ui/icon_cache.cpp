#include "ui/icon_cache.hpp"
#include "core/paths.hpp"
#include "core/string_util.hpp"

#include <filesystem>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>

namespace fs = std::filesystem;

namespace tabmgr {

namespace {

// Проверяет, заканчивается ли строка заданным суффиксом (например, ".svg").
bool endsWith(const std::string& s, const char* suffix) {
    std::string_view sv(suffix);
    return s.size() >= sv.size() && s.compare(s.size() - sv.size(), sv.size(), sv) == 0;
}

} // namespace

IconCache::IconCache() {
    rebuildSearchDirs();
}

IconCache::~IconCache() {
    clearCache();
}

void IconCache::clearCache() {
    for (auto& [key, surf] : cache_) {
        if (surf) cairo_surface_destroy(surf);
    }
    cache_.clear();
}

void IconCache::setIconPack(const std::string& pack) {
    if (icon_pack_ == pack) return;
    icon_pack_ = pack;
    clearCache();
    rebuildSearchDirs();
}

void IconCache::rebuildSearchDirs() {
    search_dirs_.clear();

    std::vector<std::string> data_dirs = paths::xdgDataDirs();

    std::vector<std::string> theme_subdirs;
    // Безопасно добавляем выбранный пользователем icon_pack в начало списка поиска.
    if (!icon_pack_.empty() && icon_pack_.find('/') == std::string::npos &&
        icon_pack_.find('\\') == std::string::npos && icon_pack_.find("..") == std::string::npos) {
        theme_subdirs.push_back("icons/" + icon_pack_ + "/scalable/apps");
        theme_subdirs.push_back("icons/" + icon_pack_ + "/128x128/apps");
        theme_subdirs.push_back("icons/" + icon_pack_ + "/64x64/apps");
        theme_subdirs.push_back("icons/" + icon_pack_ + "/48x48/apps");
    }

    static const char* kDefaultSubdirs[] = {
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
    for (const char* sub : kDefaultSubdirs) theme_subdirs.push_back(sub);

    // Пользовательский icon_pack имеет приоритет во всех XDG-каталогах перед fallback-темами.
    for (const auto& sub : theme_subdirs) {
        for (const auto& base : data_dirs) {
            std::string full = base + "/" + sub;
            std::error_code ec;
            if (fs::is_directory(full, ec)) {
                search_dirs_.push_back(std::move(full));
            }
        }
    }
}

// Ищет первый подходящий файл .svg или .png по списку имён-кандидатов в каталогах тем иконок.
std::string IconCache::findIconFile(const std::vector<std::string>& candidates) const {
    static const char* kExts[] = {".svg", ".png"};
    std::error_code ec;
    for (const auto& name : candidates) {
        if (name.empty()) continue;
        // Поддержка абсолютного пути из .desktop Icon=/... без path traversal.
        if (name[0] == '/' && name.find("..") == std::string::npos) {
            if ((endsWith(name, ".svg") || endsWith(name, ".png")) && fs::is_regular_file(name, ec)) {
                return name;
            }
            continue;
        }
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
    constexpr uintmax_t kMaxIconBytes = 4 * 1024 * 1024;
    std::error_code ec;
    auto fsize = fs::file_size(path, ec);
    if (ec || fsize == 0 || fsize > kMaxIconBytes) return nullptr;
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
    std::string key = strutil::appKey(card.app_id);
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
