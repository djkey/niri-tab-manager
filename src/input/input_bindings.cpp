#include "input/input_bindings.hpp"
#include "core/string_util.hpp"

#include <linux/input-event-codes.h>

namespace tabmgr {

namespace {

// Переводит строковое имя клавиши (a..z, 0..9, f1..f12) в Linux evdev scancode.
uint32_t keyNameToScancode(const std::string& name) {
    if (name.size() == 1) {
        switch (name[0]) {
        case 'a': return KEY_A; case 'b': return KEY_B; case 'c': return KEY_C;
        case 'd': return KEY_D; case 'e': return KEY_E; case 'f': return KEY_F;
        case 'g': return KEY_G; case 'h': return KEY_H; case 'i': return KEY_I;
        case 'j': return KEY_J; case 'k': return KEY_K; case 'l': return KEY_L;
        case 'm': return KEY_M; case 'n': return KEY_N; case 'o': return KEY_O;
        case 'p': return KEY_P; case 'q': return KEY_Q; case 'r': return KEY_R;
        case 's': return KEY_S; case 't': return KEY_T; case 'u': return KEY_U;
        case 'v': return KEY_V; case 'w': return KEY_W; case 'x': return KEY_X;
        case 'y': return KEY_Y; case 'z': return KEY_Z;
        case '0': return KEY_0; case '1': return KEY_1; case '2': return KEY_2;
        case '3': return KEY_3; case '4': return KEY_4; case '5': return KEY_5;
        case '6': return KEY_6; case '7': return KEY_7; case '8': return KEY_8;
        case '9': return KEY_9;
        default:  return 0;
        }
    }
    if (name == "f1") return KEY_F1;
    if (name == "f2") return KEY_F2;
    if (name == "f3") return KEY_F3;
    if (name == "f4") return KEY_F4;
    if (name == "f5") return KEY_F5;
    if (name == "f6") return KEY_F6;
    if (name == "f7") return KEY_F7;
    if (name == "f8") return KEY_F8;
    if (name == "f9") return KEY_F9;
    if (name == "f10") return KEY_F10;
    if (name == "f11") return KEY_F11;
    if (name == "f12") return KEY_F12;
    return 0;
}

} // namespace

InputBindings::BindingSlot InputBindings::parseBind(const std::string& raw) {
    std::string b = strutil::canonicalBindName(strutil::toLower(strutil::trim(raw)));
    if (b.empty()) return {};
    if (b == "shift") return {SourceKind::XkbShift, 0};
    if (b == "ctrl") return {SourceKind::XkbCtrl, 0};
    if (b == "alt") return {SourceKind::XkbAlt, 0};
    if (b == "super") return {SourceKind::XkbSuper, 0};
    if (b == "mouse4") return {SourceKind::PointerButton, BTN_SIDE};
    if (b == "mouse5") return {SourceKind::PointerButton, BTN_EXTRA};
    if (uint32_t sc = keyNameToScancode(b); sc != 0) {
        return {SourceKind::KeyScancode, sc};
    }
    return {};
}

void InputBindings::configure(const BindsConfig& binds) {
    app_select_ = parseBind(binds.app_select);
    row_select_ = parseBind(binds.row_select);
    multi_select_ = parseBind(binds.multi_select);
    held_scancodes_.clear();
    held_buttons_.clear();
}

void InputBindings::setXkbMods(bool shift, bool ctrl, bool alt, bool super) {
    mod_shift_ = shift;
    mod_ctrl_ = ctrl;
    mod_alt_ = alt;
    mod_super_ = super;
}

bool InputBindings::matchesScancode(uint32_t sc) const {
    if (sc == 0) return false;
    return (app_select_.kind == SourceKind::KeyScancode && app_select_.code == sc) ||
           (row_select_.kind == SourceKind::KeyScancode && row_select_.code == sc) ||
           (multi_select_.kind == SourceKind::KeyScancode && multi_select_.code == sc);
}

bool InputBindings::matchesButton(uint32_t btn) const {
    if (btn == 0) return false;
    return (app_select_.kind == SourceKind::PointerButton && app_select_.code == btn) ||
           (row_select_.kind == SourceKind::PointerButton && row_select_.code == btn) ||
           (multi_select_.kind == SourceKind::PointerButton && multi_select_.code == btn);
}

bool InputBindings::onKey(uint32_t scancode, bool pressed) {
    if (!matchesScancode(scancode)) return false;
    if (pressed) held_scancodes_.insert(scancode);
    else held_scancodes_.erase(scancode);
    return true;
}

bool InputBindings::onPointerButton(uint32_t button, bool pressed) {
    if (!matchesButton(button)) return false;
    if (pressed) held_buttons_.insert(button);
    else held_buttons_.erase(button);
    return true;
}

void InputBindings::clearButtons() {
    held_buttons_.clear();
}

void InputBindings::clear() {
    mod_shift_ = false;
    mod_ctrl_ = false;
    mod_alt_ = false;
    mod_super_ = false;
    held_scancodes_.clear();
    held_buttons_.clear();
}

bool InputBindings::isSlotActive(const BindingSlot& slot) const {
    switch (slot.kind) {
    case SourceKind::XkbShift:      return mod_shift_;
    case SourceKind::XkbCtrl:       return mod_ctrl_;
    case SourceKind::XkbAlt:        return mod_alt_;
    case SourceKind::XkbSuper:      return mod_super_;
    case SourceKind::KeyScancode:   return held_scancodes_.count(slot.code) > 0;
    case SourceKind::PointerButton: return held_buttons_.count(slot.code) > 0;
    case SourceKind::None:          return false;
    }
    return false;
}

Modifiers InputBindings::resolve() const {
    return Modifiers{
        isSlotActive(app_select_),
        isSlotActive(row_select_),
        isSlotActive(multi_select_),
    };
}

} // namespace tabmgr
