// The Vita's buttons, sticks and front touch screen (src/play/pad.hpp).
#include <psp2/apputil.h>
#include <psp2/ctrl.h>
#include <psp2/system_param.h>
#include <psp2/touch.h>

#include "ntr/runtime.hpp"
#include "pad.hpp"

namespace play {

void pad_start() {
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
}

int system_language() {
    SceAppUtilInitParam init{};
    SceAppUtilBootParam boot{};
    sceAppUtilInit(&init, &boot);
    int lang = -1;
    sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_LANG, &lang);
    switch (lang) {
    case SCE_SYSTEM_PARAM_LANG_FRENCH: return 2;
    case SCE_SYSTEM_PARAM_LANG_SPANISH: return 5;
    default: return 1;  // (the USA release has these three)
    }
}

Pad pad_read(int layout) {
    Pad p;
    SceCtrlData c{};
    if (sceCtrlPeekBufferPositive(0, &c, 1) > 0) {
        // (by where they are, as the DS's: A on the right)
        static constexpr struct { unsigned vita; uint32_t ds; } kButtons[] = {
            {SCE_CTRL_CIRCLE, ntr::KeyA}, {SCE_CTRL_CROSS, ntr::KeyB}, {SCE_CTRL_TRIANGLE, ntr::KeyX},
            {SCE_CTRL_SQUARE, ntr::KeyY}, {SCE_CTRL_LTRIGGER, ntr::KeyL}, {SCE_CTRL_RTRIGGER, ntr::KeyR},
            {SCE_CTRL_START, ntr::KeyStart}, {SCE_CTRL_SELECT, ntr::KeySelect}, {SCE_CTRL_UP, ntr::KeyUp},
            {SCE_CTRL_DOWN, ntr::KeyDown}, {SCE_CTRL_LEFT, ntr::KeyLeft}, {SCE_CTRL_RIGHT, ntr::KeyRight}};
        for (const auto& b : kButtons)
            if (c.buttons & b.vita) p.buttons |= b.ds;
        const auto axis = [](unsigned char v) { return (float(v) - 127.5f) / 127.5f; };
        p.lx = axis(c.lx), p.ly = axis(c.ly), p.rx = axis(c.rx), p.ry = axis(c.ry);
    }
    // One finger, the one that went down on the bottom screen, until it is lifted.
    static int finger = -1;
    static int last_layout = -1;
    if (layout != last_layout) finger = -1, last_layout = layout;
    SceTouchData t{};
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &t, 1) > 0) {
        if (t.reportNum > 0) p.finger = true, p.fx = t.report[0].x / 2, p.fy = t.report[0].y / 2;
        const Rect& r = kLayout[layout].bottom;
        int now = -1;
        for (unsigned i = 0; i < t.reportNum && now < 0; i++)
            if (t.report[i].id == finger) now = int(i);
        const bool held = now >= 0;
        for (unsigned i = 0; i < t.reportNum && now < 0; i++)
            if (to_ds(r, t.report[i].x / 2, t.report[i].y / 2, false, p.tx, p.ty)) now = int(i);
        finger = now < 0 ? -1 : t.report[now].id;
        if (now >= 0) p.touching = to_ds(r, t.report[now].x / 2, t.report[now].y / 2, held, p.tx, p.ty);
    }
    return p;
}

}  // namespace play
