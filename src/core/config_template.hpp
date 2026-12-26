#pragma once

#include "core/config.hpp"

#include <ostream>

namespace tabmgr {

// Записывает шаблон дефолтного config.ini с комментариями ко всем разделам и параметрам.
inline void writeConfigTemplate(std::ostream& out, const Config& cfg) {
    const auto& general = cfg.general;
    const auto& layout = cfg.layout;
    const auto& theme = cfg.theme;
    const auto& binds = cfg.binds;

    const char* kb_mode = "on_demand";
    if (general.keyboard_mode == KeyboardMode::None) kb_mode = "none";
    else if (general.keyboard_mode == KeyboardMode::Exclusive) kb_mode = "exclusive";
    const char* menu_mode = (general.context_menu == ContextMenuMode::List) ? "list" : "radial";

    out << "# Конфигурация nirimap\n"
        << "# Если удалить или закомментировать (#) любую строку — подставится встроенный дефолт.\n"
        << "# Применить изменения без перезапуска: nirimapctl reload\n\n"

        << "[general]\n"
        << "# Общее поведение программы: ввод, контекстное меню и работа со слоем.\n\n"
        << "# Режим перехвата клавиатуры, пока карта открыта:\n"
        << "# - none      : не перехватывать фокус (удобно, если нужно печатать в фоне)\n"
        << "# - on_demand : перехватывать только когда фокус на карте\n"
        << "# - exclusive : жёстко забирать все клавиши, чтобы бинды на буквы не печатали под картой\n"
        << "keyboard_mode = " << kb_mode << "\n\n"
        << "# Тип контекстного меню на ПКМ:\n"
        << "# - radial : круговое меню, работает пока зажата ПКМ\n"
        << "# - list   : классическое выпадающее меню с подменю по клику ПКМ\n"
        << "context_menu = " << menu_mode << "\n\n"
        << "# Пропускать ли клики мыши через верхнюю прозрачную область карты:\n"
        << "# (при true также отключается закрытие карты кликом по пустому месту)\n"
        << "# - true / false\n"
        << "pass_through_top = " << (general.pass_through_top ? "true" : "false") << "\n\n"
        << "# Предпочитаемая тема иконок (например, Papirus, Papirus-Dark, Adwaita).\n"
        << "# Ищется первой; далее всегда используются hicolor, Papirus, Adwaita, pixmaps как fallback.\n";
    if (general.icon_pack.empty()) {
        out << "# icon_pack = Papirus\n\n";
    } else {
        out << "icon_pack = " << general.icon_pack << "\n\n";
    }
    out

        << "[layout]\n"
        << "# Размеры, масштаб, количество видимых окон и отступы на миникарте.\n\n"
        << "# Общий масштаб миникарты (0.1 = 100% базовых размеров).\n"
        << "# Пропорционально уменьшает или увеличивает ширину, высоту, зазоры и рамки.\n"
        << "scale_k = " << layout.scale_k << "\n\n"
        << "# Минимальная ширина карточки при базовом масштабе 0.1 (px).\n"
        << "min_card_width = " << layout.min_card_width << "\n\n"
        << "# Сколько строк рабочих столов видно целиком до начала тумана (peek).\n"
        << "visible_rows = " << layout.visible_rows << "\n\n"
        << "# Сколько окон видно слева и справа от центра до начала тумана (peek).\n"
        << "visible_side_cards = " << layout.visible_side_cards << "\n\n"
        << "# Высота одной строки рабочего стола при базе 0.1 (px).\n"
        << "row_height = " << layout.row_height << "\n\n"
        << "# Вертикальный зазор между строками (px).\n"
        << "row_gap = " << layout.row_gap << "\n\n"
        << "# Горизонтальный зазор между карточками в строке (px).\n"
        << "card_gap = " << layout.card_gap << "\n\n"
        << "# Высота приглушённой области сверху и снизу (peek) для соседних столов (px).\n"
        << "peek_height = " << layout.peek_height << "\n\n"
        << "# Отступ рамки вьюпорта камеры от краёв карточек (px).\n"
        << "viewport_padding = " << layout.viewport_padding << "\n\n"
        << "# Дополнительный вертикальный отступ затемнения (scrim) вокруг области строк (px).\n"
        << "scrim_extra_padding = " << layout.scrim_extra_padding << "\n\n"
        << "# Минимальное смещение мыши с зажатой ЛКМ до начала drag-and-drop (px).\n"
        << "drag_threshold_px = " << layout.drag_threshold_px << "\n\n"
        << "# Внутренние горизонтальные и вертикальные отступы текста внутри карточки (px).\n"
        << "card_padding_x = " << layout.card_padding_x << "\n"
        << "card_padding_y = " << layout.card_padding_y << "\n\n"
        << "# Радиус скругления углов карточки (px).\n"
        << "card_radius = " << layout.card_radius << "\n\n"
        << "# Толщина рамки карточки и вьюпорта (px).\n"
        << "border_width = " << layout.border_width << "\n\n"
        << "# Ширина вертикальной полоски — индикатора места вставки при drag-and-drop (px).\n"
        << "drop_indicator_width = " << layout.drop_indicator_width << "\n\n"

        << "[theme]\n"
        << "# Шрифты, цветовая схема (HEX #RRGGBB/#RRGGBBAA, можно без #) и прозрачности.\n\n"
        << "# Список семейств шрифтов через запятую (Pango использует первый доступный).\n"
        << "font_family = " << theme.font_family << "\n\n"
        << "# Размер шрифта имени приложения, первой строки заголовка и остальных строк (px).\n"
        << "app_font_size = " << theme.app_font_size << "\n"
        << "title_main_font_size = " << theme.title_main_font_size << "\n"
        << "title_sub_font_size = " << theme.title_sub_font_size << "\n\n"

        << "# Вертикальный градиент затемнения (scrim): верх области, 25% высоты scrim и низ экрана.\n"
        << "scrim_top = " << theme.scrim_top.toHex() << "\n"
        << "scrim_mid = " << theme.scrim_mid.toHex() << "\n"
        << "scrim_bottom = " << theme.scrim_bottom.toHex() << "\n\n"

        << "# Рамка и заливка вьюпорта камеры (обычное состояние и при горизонтальном скролле).\n"
        << "viewport_fill = " << theme.viewport_fill.toHex() << "\n"
        << "viewport_border = " << theme.viewport_border.toHex() << "\n"
        << "viewport_shifted_fill = " << theme.viewport_shifted_fill.toHex() << "\n"
        << "viewport_shifted_border = " << theme.viewport_shifted_border.toHex() << "\n\n"

        << "# Цвета обычной карточки (фон, рамка, hover и текст).\n"
        << "card_bg = " << theme.card_bg.toHex() << "\n"
        << "card_border = " << theme.card_border.toHex() << "\n"
        << "card_hover_bg = " << theme.card_hover_bg.toHex() << "\n"
        << "card_hover_border = " << theme.card_hover_border.toHex() << "\n"
        << "card_text_app = " << theme.card_text_app.toHex() << "\n"
        << "card_text_main = " << theme.card_text_main.toHex() << "\n"
        << "card_text_sub = " << theme.card_text_sub.toHex() << "\n\n"

        << "# Цвета активной карточки (текущее фокусное окно в Niri).\n"
        << "active_bg = " << theme.active_bg.toHex() << "\n"
        << "active_border = " << theme.active_border.toHex() << "\n"
        << "active_text_app = " << theme.active_text_app.toHex() << "\n"
        << "active_text_main = " << theme.active_text_main.toHex() << "\n"
        << "active_text_sub = " << theme.active_text_sub.toHex() << "\n\n"

        << "# Цвета якорной карточки (активное окно на неактивном рабочем столе).\n"
        << "anchor_bg = " << theme.anchor_bg.toHex() << "\n"
        << "anchor_border = " << theme.anchor_border.toHex() << "\n"
        << "anchor_text_app = " << theme.anchor_text_app.toHex() << "\n"
        << "anchor_text_main = " << theme.anchor_text_main.toHex() << "\n"
        << "anchor_text_sub = " << theme.anchor_text_sub.toHex() << "\n\n"

        << "# Цвета призрака под курсором, пустого контура и полоски вставки при drag-and-drop.\n"
        << "ghost_bg = " << theme.ghost_bg.toHex() << "\n"
        << "ghost_border = " << theme.ghost_border.toHex() << "\n"
        << "placeholder_border = " << theme.placeholder_border.toHex() << "\n"
        << "drop_indicator = " << theme.drop_indicator.toHex() << "\n\n"

        << "# Цвета нижней карточки \"+ New\" (обычное состояние и при наведении).\n"
        << "new_ws_bg = " << theme.new_ws_bg.toHex() << "\n"
        << "new_ws_border = " << theme.new_ws_border.toHex() << "\n"
        << "new_ws_text = " << theme.new_ws_text.toHex() << "\n"
        << "new_ws_hover_bg = " << theme.new_ws_hover_bg.toHex() << "\n"
        << "new_ws_hover_border = " << theme.new_ws_hover_border.toHex() << "\n"
        << "new_ws_hover_text = " << theme.new_ws_hover_text.toHex() << "\n\n"

        << "# Прозрачность фоновой иконки приложения (от 0.0 до 1.0).\n"
        << "icon_opacity_normal = " << theme.icon_opacity_normal << "\n"
        << "icon_opacity_anchor = " << theme.icon_opacity_anchor << "\n"
        << "icon_opacity_active = " << theme.icon_opacity_active << "\n"
        << "icon_opacity_peek = " << theme.icon_opacity_peek << "\n"
        << "# Прибавка прозрачности иконки при наведении курсора и общий максимум.\n"
        << "icon_hover_boost = " << theme.icon_hover_boost << "\n"
        << "icon_opacity_max = " << theme.icon_opacity_max << "\n\n"

        << "# Прозрачность приглушённых карточек и строк в зоне тумана (от 0.0 до 1.0).\n"
        << "peek_card_opacity = " << theme.peek_card_opacity << "\n"
        << "peek_card_hover_opacity = " << theme.peek_card_hover_opacity << "\n"
        << "peek_row_opacity = " << theme.peek_row_opacity << "\n\n"

        << "[binds]\n"
        << "# Назначение модификаторов для групповых действий (ЛКМ, СКМ, ПКМ).\n"
        << "# Допустимые значения: shift | ctrl | control | alt | super | mod | meta | a..z | 0..9 | f1..f12 | mouse4 | mouse5\n"
        << "# Если одна клавиша указана дважды, применяется первая по приоритету:\n"
        << "# app_select -> row_select -> multi_select (вторая отбрасывается).\n\n"
        << "# Выделить все окна этой же программы (AppInfo) по всем рабочим столам.\n"
        << "app_select = " << binds.app_select << "\n\n"
        << "# Выделить всю строку (все окна текущего рабочего стола).\n"
        << "row_select = " << binds.row_select << "\n\n"
        << "# Произвольный мультивыбор окон кликами ЛКМ (работает, пока клавиша зажата).\n"
        << "multi_select = " << binds.multi_select << "\n\n"
        << "# Запланированные модификаторы (v3 — пока не подключены, оставлены для ориентира):\n"
        << "# Перетащить окно внутрь другой колонки (вертикальный стек).\n"
        << "# column = \n\n"
        << "# Поменять перетаскиваемое окно местами с целевым без сдвига остальных.\n"
        << "# swap = \n\n"

        << "[menu]\n"
        << "# Порядок и состав пунктов контекстного меню (через запятую).\n"
        << "# Если закомментировать (#) — подставится базовый набор.\n"
        << "# Неизвестные id игнорируются; контекстные пункты показываются только на подходящих окнах.\n"
        << "# Доступные команды:\n"
        << "# - freeze    : заморозить / разморозить процесс (SIGSTOP/SIGCONT)\n"
        << "# - color     : цвет карточки (подменю)\n"
        << "# - size      : ширина колонки / fullscreen (для float — 8 позиций + центр)\n"
        << "# - float     : переключить плавающий режим окна\n"
        << "# - hard_kill : жёсткое завершение процесса (SIGKILL)\n";
    if (cfg.menu.items.empty()) {
        out << "# items = freeze, color, size, float, hard_kill\n\n";
    } else {
        out << "items = ";
        for (size_t i = 0; i < cfg.menu.items.size(); ++i) {
            if (i > 0) out << ", ";
            out << cfg.menu.items[i];
        }
        out << "\n\n";
    }
    const char* tr_mode = "click";
    if (cfg.trigger.mode == TriggerMode::None) tr_mode = "none";
    else if (cfg.trigger.mode == TriggerMode::Hover) tr_mode = "hover";
    const char* tr_pos = "bottom";
    switch (cfg.trigger.position) {
    case TriggerPosition::Top: tr_pos = "top"; break;
    case TriggerPosition::Left: tr_pos = "left"; break;
    case TriggerPosition::Right: tr_pos = "right"; break;
    case TriggerPosition::BottomLeft: tr_pos = "bottom_left"; break;
    case TriggerPosition::BottomRight: tr_pos = "bottom_right"; break;
    case TriggerPosition::TopLeft: tr_pos = "top_left"; break;
    case TriggerPosition::TopRight: tr_pos = "top_right"; break;
    case TriggerPosition::Bottom:
    default: tr_pos = "bottom"; break;
    }

    out << "[trigger]\n"
        << "# Экранный триггер открытия карты (помимо хоткея / nirimapctl).\n"
        << "# mode: none (выключить) | click (по клику) | hover (по наведению)\n"
        << "mode = " << tr_mode << "\n"
        << "# position: bottom | top | left | right | bottom_left | bottom_right | top_left | top_right\n"
        << "position = " << tr_pos << "\n"
        << "# Толщина полоски или размер стороны угла (px)\n"
        << "size = " << cfg.trigger.size << "\n"
        << "# Задержка перед открытием в режиме hover (мс)\n"
        << "hover_delay_ms = " << cfg.trigger.hover_delay_ms << "\n\n"
        << "[apps]\n"
        << "# Пользовательские отображаемые имена программ (приоритет выше, чем Name= из .desktop).\n"
        << "# Формат: app_id = Отображаемое имя\n"
        << "# Примеры:\n"
        << "# code = VS Code\n"
        << "# org.gnome.Nautilus = Files\n";
}

} // namespace tabmgr
