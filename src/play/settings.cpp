#include "settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

#include "font8x8_basic.h"
#include "ntr/runtime.hpp"

namespace play {

namespace {

constexpr int kW = 960, kH = 544;
enum Row { kMap, kOpacity, kScreens, kWide, kCamera, kFine, kFps, kAim, kSave, kLoad, kClose, kRows };
constexpr int kRowTop = 64, kRowHigh = 36;  // in the window
constexpr int kValueX = 250;                // where the values begin, in it

constexpr int kArrow = 60;                  // how far an arrow's touch goes

constexpr uint32_t kBack = 0xFF2A2014, kEdge = 0xFF40C0F0, kPicked = 0xFF5A4020, kText = 0xFFF0F0F0, kDim = 0xFFA0A0A0, kOff = 0xFF605850;

Rect row_rect(int row) { return {kWindow.x + 8, kWindow.y + kRowTop + row * kRowHigh, kWindow.w - 16, kRowHigh - 4}; }
bool in(const Rect& r, int x, int y, int more = 0) {
    return x >= r.x - more && x < r.x + r.w + more && y >= r.y - more && y < r.y + r.h + more;
}
// (a row that does nothing now)
bool idle(const MenuView& v, int row) {
    return (row == kOpacity && !v.now.map) || (row == kWide && !v.can_wide) ||
           (row == kSave && !v.can_save) || (row == kLoad && v.slots[v.slot].empty()) ||
           (row == kFine && !kLayout[v.now.layout].large) || (v.now.layout != 0 && row < kFine && row != kScreens);
}

struct Canvas {
    uint32_t* to;
    void fill(const Rect& r, uint32_t c) const {
        for (int y = std::max(r.y, 0); y < std::min(r.y + r.h, kH); y++)
            for (int x = std::max(r.x, 0); x < std::min(r.x + r.w, kW); x++) to[y * kW + x] = c;
    }
    void box(const Rect& r, uint32_t edge, uint32_t inside) const {
        fill(r, edge);
        fill({r.x + 2, r.y + 2, r.w - 4, r.h - 4}, inside);
    }
    // UTF-8, of which the Spanish letters: the font's own with the mark over them. Returns where it ends.
    int text(int x, int y, int scale, uint32_t c, const char* s) const {
        for (; *s; s++, x += 8 * scale) {
            unsigned char ch = static_cast<unsigned char>(*s);
            int mark = 0;  // 1 an acute accent, 2 a tilde
            if (ch == 0xC3 && s[1]) {
                const unsigned char of = static_cast<unsigned char>(*++s);
                ch = of == 0xA1 ? 'a' : of == 0xA9 ? 'e' : of == 0xAD ? 'i' : of == 0xB3 ? 'o' : of == 0xBA ? 'u' : of == 0xB1 ? 'n' : '?';
                mark = of == 0xB1 ? 2 : 1;
            }
            for (int row = 0; row < 8; row++) {
                unsigned bits = static_cast<unsigned char>(font8x8_basic[ch & 0x7F][row]);
                if (mark && row < 2) bits = mark == 1 ? (row ? 0x08 : 0x10) : (row ? 0 : 0x1E);
                for (int col = 0; col < 8; col++)
                    if ((bits >> col) & 1) fill({x + col * scale, y + row * scale, scale, scale}, c);
            }
        }
        return x;
    }
};
int width(const char* s, int scale) {
    int n = 0;
    for (; *s; s++) n += (static_cast<unsigned char>(*s) & 0xC0) != 0x80;
    return n * 8 * scale;
}

}  // namespace

void Settings::load(const std::string& path) {
    std::ifstream f(path);
    for (std::string l; std::getline(f, l);) {
        char name[32];
        int v = 0;
        if (std::sscanf(l.c_str(), "%31[a-z_]=%d", name, &v) != 2) continue;
        const std::string k = name;
        if (k == "map") map = v != 0;
        else if (k == "map_opacity" && v >= 10 && v <= 100) map_opacity = v / 10 * 10;
        else if (k == "layout" && v >= 0 && v < kLayouts) layout = v;
        else if (k == "wide") wide = v != 0;
        else if (k == "fine") fine = v != 0;
        else if (k == "one_camera") one_camera = v != 0;
        else if (k == "fps") fps = v != 0;
        else if (k == "aim" && v >= 1 && v <= kAimSteps) aim = v;
    }
}

bool Settings::save(const std::string& path) const {
    if (path.empty()) return true;
    const std::string next = path + ".new";  // (a battery that dies while it writes leaves the old one)
    std::FILE* f = std::fopen(next.c_str(), "w");
    if (!f) return false;
    const bool ok = std::fprintf(f, "map=%d\nmap_opacity=%d\nlayout=%d\nwide=%d\none_camera=%d\nfine=%d\nfps=%d\naim=%d\n", map, map_opacity, layout, wide,
                                one_camera, fine, fps, aim) > 0;
    if (std::fclose(f) != 0 || !ok) return false;
    std::remove(path.c_str());
    return std::rename(next.c_str(), path.c_str()) == 0;
}

Rect menu_button(int layout) {
    if (layout == kTwoScreens) return {776, 24, 176, 48};       // above the two
    if (!kLayout[layout].over) return {736, 324, 216, 48};      // between the text and the list of controls
    return {8, 8, 152, 48};  // at the top left, where neither the pause nor the main menu has anything to touch
}

void draw_menu(uint32_t* picture, const MenuView& v, int layout) {
    const Canvas c{picture};
    const bool es = v.spanish;
    if (v.button) {
        const Rect b = menu_button(layout);
        const char* const name = es ? "Opciones" : "Options";
        c.box(b, kEdge, v.open ? kPicked : kBack);
        c.text(b.x + (b.w - width(name, 2)) / 2, b.y + 9, 2, kText, name);
        c.text(b.x + (b.w - width("Select", 1)) / 2, b.y + 32, 1, kDim, "Select");
    }
    if (!v.open) return;
    c.box(kWindow, kEdge, kBack);
    const char* const title = es ? "Opciones de la Vita" : "Vita options";
    c.text(kWindow.x + (kWindow.w - width(title, 2)) / 2, kWindow.y + 18, 2, kEdge, title);
    const char* const help = es ? "Cruceta: elegir y cambiar   X: cerrar   O toca la pantalla" : "D-pad: choose and change   Cross: close   Or touch";
    c.text(kWindow.x + (kWindow.w - width(help, 1)) / 2, kWindow.y + 46, 1, kDim, help);
    static const char* const kNames[2][kRows] = {{"Map", "Map opacity", "Screens", "Picture", "Two-screen", "Resolution", "FPS counter", "Aim speed", "Save state", "Load state", "Close"},
                                                 {"Mapa", "Opacidad", "Pantallas", "Imagen", "Doble pant.", "Resolución", "Ver los FPS", "Puntería", "Guardar est.", "Cargar est.", "Cerrar"}};
    static const char* const kScreenNames[2][kLayouts] = {{"Game + map", "Game large", "Two equal", "Map large"},
                                                          {"Juego + mapa", "Juego grande", "Dos iguales", "Mapa grande"}};
    for (int i = 0; i < kRows; i++) {
        const Rect r = row_rect(i);
        const bool off = idle(v, i);
        if (i == v.row) c.fill(r, kPicked);
        const int y = r.y + (r.h - 16) / 2;
        if (i == kClose) {
            c.text(r.x + (r.w - width(kNames[es][i], 2)) / 2, y, 2, kText, kNames[es][i]);
            continue;
        }
        c.text(r.x + 12, y, 2, off ? kOff : kText, kNames[es][i]);
        char buf[16];
        const char* value = buf;
        std::snprintf(buf, sizeof buf, "%d%%", v.now.map_opacity);
        if (i == kMap) value = v.now.map ? (es ? "Visible" : "Shown") : (es ? "Oculto" : "Hidden");
        if (i == kScreens) value = kScreenNames[es][v.now.layout];
        if (i == kWide) value = v.now.wide && v.can_wide ? (es ? "Panorámica" : "Wide") : (es ? "Estirada" : "Stretched");
        if (i == kCamera) value = v.now.one_camera ? (es ? "Una cámara" : "One camera") : (es ? "Las dos" : "Both shown");
        if (i == kFine) value = v.now.fine ? "x2" : "x1";
        if (i == kFps) value = v.now.fps ? (es ? "Sí" : "Yes") : "No";
        if (i == kSave || i == kLoad) {
            std::snprintf(buf, sizeof buf, es ? "Ranura %d" : "Slot %d", v.slot + 1);
            if (v.sure && i == v.row) value = es ? "Seguro?" : "Sure?";
        }
        const int left = kWindow.x + kValueX, right = r.x + r.w - 20;
        c.text(left, y, 2, off ? kOff : kEdge, "<");
        c.text(right, y, 2, off ? kOff : kEdge, ">");
        if (i == kAim) {  // (a bar: a block a step)
            const int from = left + 24, across = right - 8 - from, each = across / kAimSteps;
            for (int k = 0; k < kAimSteps; k++)
                c.fill({from + k * each, y + 2, each - 3, 12}, k < v.now.aim ? kEdge : kOff);
            continue;
        }
        c.text(left + 16 + (right - left - 16 - width(value, 2)) / 2, y, 2, off ? kOff : kText, value);
    }
    // What the slot holds, or what is asked; the time played.
    const std::string& in = v.slots[v.slot];
    std::string line = (es ? "Ranura " : "Slot ") + std::to_string(v.slot + 1) + ": " + (in.empty() ? (es ? "vacía" : "empty") : in);
    if (v.sure && v.row == kSave) line = es ? "Pierdes lo que hay en la ranura. Otra vez para guardar" : "What the slot holds is lost. Once more to save";
    if (v.sure && v.row == kLoad) line = es ? "Pierdes lo jugado desde que guardaste. Otra vez para cargar" : "What you played since your last save is lost. Once more to load";
    const int under = row_rect(kRows).y + 2;
    c.text(kWindow.x + (kWindow.w - width(line.c_str(), 1)) / 2, under, 1, v.sure ? kEdge : kDim, line.c_str());
    if (!v.played.empty()) c.text(kWindow.x + (kWindow.w - width(v.played.c_str(), 2)) / 2, under + 19, 2, kText, v.played.c_str());
}

void Menu::change(int row, int by) {
    Settings& s = view_.now;
    if (row == kSave || row == kLoad) view_.slot = (view_.slot + by + kSlots) % kSlots;  // (an empty one can be gone past)
    if (idle(view_, row)) return;
    if (row == kMap) s.map = !s.map;
    if (row == kOpacity) s.map_opacity = (s.map_opacity / 10 - 1 + by + 10) % 10 * 10 + 10;
    if (row == kScreens) s.layout = (s.layout + by + kLayouts) % kLayouts;
    if (row == kWide) s.wide = !s.wide;
    if (row == kCamera) s.one_camera = !s.one_camera;
    if (row == kFine) s.fine = !s.fine;
    if (row == kFps) s.fps = !s.fps;
    if (row == kAim) s.aim = std::clamp(s.aim + by, 1, kAimSteps);
}

// Circle, or a touch on the row.
void Menu::press(int row) {
    const bool sure = std::exchange(view_.sure, false);
    if (row == kClose) return close();
    if (row == kAim) return void(view_.now.aim = view_.now.aim % kAimSteps + 1);
    if (row != kSave && row != kLoad) return change(row, 1);
    if (idle(view_, row)) return;
    if (!sure && (row == kLoad || !view_.slots[view_.slot].empty())) return void(view_.sure = true);
    asked_ = row == kSave ? 1 : 2;
    close();
}

void Menu::close() {
    view_.open = view_.sure = false;
    if (!view_.now.save(path_)) std::fprintf(stderr, "play: the options could not be kept (%s)\n", path_.c_str());
}

bool Menu::step(bool offered, int layout, Pad& p) {
    const MenuView before = view_;
    const uint32_t pressed = p.buttons & ~held_;
    held_ = p.buttons;
    const bool down = p.finger && !finger_;
    finger_ = p.finger;
    if (!p.finger) ours_ = false;
    taken_ &= p.buttons;
    if (view_.open) {
        taken_ |= p.buttons;
        if (p.finger) ours_ = true;
        // (the stick as the D-pad, once a push)
        const int way = std::hypot(p.lx, p.ly) < (stick_ ? 0.4f : 0.7f) ? 0 : std::fabs(p.ly) > std::fabs(p.lx) ? (p.ly < 0 ? 1 : 2) : (p.lx < 0 ? 3 : 4);
        const int go = way != stick_ ? way : 0;
        stick_ = way;
        if (go || (pressed & ~ntr::KeyA)) view_.sure = false;
        if ((pressed & ntr::KeyUp) || go == 1) view_.row = (view_.row + kRows - 1) % kRows;
        if ((pressed & ntr::KeyDown) || go == 2) view_.row = (view_.row + 1) % kRows;
        if (((pressed & ntr::KeyLeft) || go == 3) && view_.row != kClose) change(view_.row, -1);
        if (((pressed & ntr::KeyRight) || go == 4) && view_.row != kClose) change(view_.row, 1);
        if (pressed & ntr::KeyA) press(view_.row);
        if (down) {
            for (int i = 0; i < kRows; i++)
                if (in(row_rect(i), p.fx, p.fy)) {
                    if (i != view_.row) view_.sure = false;
                    view_.row = i;
                    const int left = kWindow.x + kValueX - 12, right = kWindow.x + kWindow.w - 8;
                    const int reach = i == kAim ? 28 : kArrow;  // (the bar lies between)
                    const int by = p.fx >= left && p.fx < left + 12 + reach ? -1 : p.fx >= right - reach ? 1 : 0;
                    if (by && i != kClose) view_.sure = false, change(i, by);
                    else if (i == kAim) {  // (where the bar is touched)
                        const int from = kWindow.x + kValueX + 24, across = right - kArrow / 2 - from;
                        view_.now.aim = std::clamp((p.fx - from) * kAimSteps / std::max(1, across) + 1, 1, kAimSteps);
                    }
                    else press(i);
                    break;
                }
            if (view_.open && (!in(kWindow, p.fx, p.fy))) close();
        }
        if (view_.open && (pressed & (ntr::KeyB | ntr::KeyStart | ntr::KeySelect))) close();
        p.lx = p.ly = p.rx = p.ry = 0;
    } else if (offered && (((pressed & ntr::KeySelect) && !(p.buttons & ntr::KeyStart)) || (down && in(menu_button(layout), p.fx, p.fy, 8)))) {
        view_.open = true, view_.row = 0, stick_ = 0;
        taken_ |= p.buttons;
        ours_ = p.finger;
        p.lx = p.ly = p.rx = p.ry = 0;
    }
    view_.button = offered || view_.open;
    p.buttons &= ~taken_;
    if (ours_) p.touching = false;
    return !(before == view_);
}

}  // namespace play
