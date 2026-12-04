// ui_label_esc (widgets.h): no ImGui here, so the tests link it (cmake/tests_polish.cmake).
#include "core/types.h"
#include <string.h>

const char* ui_label_esc(const char* s, char* buf, u32 cap) {
    if (!cap) return buf;
    u32 n = 0;
    for (const char* p = s ? s : ""; *p && n + 1 < cap; ++p) {
        if (*p == '#' && p[1] == '#') {
            if (n + 4 >= cap) break;                // "#" + U+200B must fit, or stop before the pair
            buf[n++] = '#';
            memcpy(buf + n, "\xE2\x80\x8B", 3);     // U+200B ZERO WIDTH SPACE (a zero-width glyph in Inter)
            n += 3;
            continue;
        }
        buf[n++] = *p;
    }
    buf[n] = 0;
    return buf;
}
