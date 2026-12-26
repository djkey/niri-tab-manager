#pragma once

#include "core/config.hpp"

#include <cstdint>
#include <string>
#include <unordered_set>

namespace tabmgr {

// Логические действия выбора, не привязанные к конкретной физической клавише или устройству.
struct Modifiers {
    bool app_select = false;   // Выделить все окна программы
    bool row_select = false;   // Выделить всю строку
    bool multi_select = false; // Произвольный мультивыбор
};

// Адаптер источников ввода: переводит сырые события разных типов (XKB-модификаторы,
// клавиши a..z / 0..9 / f1..f12, кнопки мыши mouse4/mouse5; в будущем — геймпад)
// в семантическое состояние Modifiers согласно [binds].
class InputBindings {
public:
    void configure(const BindsConfig& binds);

    // Обновляет состояние системных XKB-модификаторов.
    void setXkbMods(bool shift, bool ctrl, bool alt, bool super);
    bool shiftHeld() const { return mod_shift_; }

    // Обрабатывает нажатие/отпускание физической клавиши. Возвращает true, если клавиша занята биндом.
    bool onKey(uint32_t scancode, bool pressed);
    // Обрабатывает нажатие/отпускание кнопки мыши. Возвращает true, если кнопка занята биндом.
    bool onPointerButton(uint32_t button, bool pressed);
    // Сбрасывает только удерживаемые кнопки мыши (например, при уходе курсора с оверлея).
    void clearButtons();
    // Сбрасывает все удерживаемые клавиши, кнопки и XKB-модификаторы.
    void clear();

    // Возвращает текущее нормализованное состояние действий выбора.
    Modifiers resolve() const;

private:
    enum class SourceKind { None, XkbShift, XkbCtrl, XkbAlt, XkbSuper, KeyScancode, PointerButton };
    struct BindingSlot {
        SourceKind kind = SourceKind::None;
        uint32_t code = 0;
    };

    static BindingSlot parseBind(const std::string& bind);
    bool isSlotActive(const BindingSlot& slot) const;
    bool matchesScancode(uint32_t scancode) const;
    bool matchesButton(uint32_t button) const;

    BindingSlot app_select_;
    BindingSlot row_select_;
    BindingSlot multi_select_;

    bool mod_shift_ = false;
    bool mod_ctrl_ = false;
    bool mod_alt_ = false;
    bool mod_super_ = false;
    std::unordered_set<uint32_t> held_scancodes_;
    std::unordered_set<uint32_t> held_buttons_;
};

} // namespace tabmgr
