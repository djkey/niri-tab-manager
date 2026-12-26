#pragma once

#include "model/window_card.hpp"

#include <cairo/cairo.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace tabmgr {

// Лёгкий кэш иконок приложений без GTK: загружает SVG/PNG один раз на app_id и хранит в cairo_surface_t*.
class IconCache {
public:
    IconCache();
    ~IconCache();

    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    // Задаёт предпочитаемую тему иконок; пересобирает каталоги и сбрасывает кэш только при изменении.
    void setIconPack(const std::string& pack);
    // Возвращает закэшированную поверхность (или nullptr, если иконка не найдена).
    cairo_surface_t* get(const WindowCard& card, int target_size = 64);
    // Прогревает кэш иконок для всех уже открытых окон при старте демона.
    void warmup(const std::vector<WindowCard>& windows, int target_size = 64);

private:
    void rebuildSearchDirs();
    void clearCache();
    std::string findIconFile(const std::vector<std::string>& candidates) const;
    cairo_surface_t* loadIconSurface(const std::string& path, int target_size) const;

    std::string icon_pack_;
    std::vector<std::string> search_dirs_;
    std::unordered_map<std::string, cairo_surface_t*> cache_;
};

} // namespace tabmgr
