#include "app/icons.h"
#include <math.h>

void icon_draw(ImDrawList* dl, u8 icon, ImVec2 c, f32 s, ImU32 col) {
    if (icon < ICON_COUNT) {
        ui_icon(dl, icon, c, s, col);
        return;
    }
    const f32 t = fmaxf(1.0f, floorf(s * 0.09f + 0.5f));
    auto P = [&](f32 x, f32 y) { return ImVec2(floorf(c.x + x * s) + 0.5f, floorf(c.y + y * s) + 0.5f); };
    auto line = [&](f32 x0, f32 y0, f32 x1, f32 y1) { dl->AddLine(P(x0, y0), P(x1, y1), col, t); };
    auto poly = [&](const f32* xy, u32 n, bool closed) {
        for (u32 i = 0; i < n; ++i) dl->PathLineTo(P(xy[i * 2], xy[i * 2 + 1]));
        dl->PathStroke(col, t, closed ? ImDrawFlags_Closed : 0);
    };
    auto head = [&](f32 x, f32 y, f32 dx, f32 dy) {     // small filled arrow head at (x, y) pointing (dx, dy)
        const f32 len = s * 0.20f;
        const ImVec2 tip = P(x, y), n(-dy, dx);
        const ImVec2 base(tip.x - dx * len, tip.y - dy * len);
        dl->AddTriangleFilled(tip, ImVec2(base.x + n.x * len * 0.7f, base.y + n.y * len * 0.7f), ImVec2(base.x - n.x * len * 0.7f, base.y - n.y * len * 0.7f), col);
    };
    const f32 r = 0.11f * s;
    switch (icon) {
        case ICONX_TAG: {
            const f32 xy[] = { -0.42f, -0.42f, 0.02f, -0.42f, 0.44f, 0.0f, 0.02f, 0.42f, -0.42f, 0.42f };
            poly(xy, 5, true);
            dl->AddCircleFilled(P(-0.18f, -0.18f), t * 1.1f, col, 8);
            break;
        }
        case ICONX_REMOTE:      // a globe
            dl->AddCircle(c, s * 0.42f, col, 24, t);
            dl->AddEllipse(c, ImVec2(s * 0.18f, s * 0.42f), col, 0.0f, 20, t);
            line(-0.42f, 0.0f, 0.42f, 0.0f);
            break;
        case ICONX_STASH:       // a tray with an arrow into it
        case ICONX_POP: {
            const f32 xy[] = { -0.42f, 0.0f, -0.42f, 0.40f, 0.42f, 0.40f, 0.42f, 0.0f };
            poly(xy, 4, false);
            if (icon == ICONX_STASH) {
                line(0.0f, -0.46f, 0.0f, 0.02f);
                head(0.0f, 0.20f, 0.0f, 1.0f);
            } else {
                line(0.0f, 0.22f, 0.0f, -0.26f);
                head(0.0f, -0.46f, 0.0f, -1.0f);
            }
            break;
        }
        case ICONX_TERMINAL: {
            dl->AddRect(P(-0.46f, -0.38f), P(0.46f, 0.38f), col, s * 0.06f, t);
            const f32 xy[] = { -0.26f, -0.14f, -0.08f, 0.02f, -0.26f, 0.18f };
            poly(xy, 3, false);
            line(0.02f, 0.20f, 0.26f, 0.20f);
            break;
        }
        case ICONX_EDITOR: {    // a pencil
            const f32 xy[] = { -0.40f, 0.40f, -0.36f, 0.16f, 0.20f, -0.40f, 0.40f, -0.20f, -0.16f, 0.36f };
            poly(xy, 5, true);
            line(0.08f, -0.28f, 0.28f, -0.08f);
            break;
        }
        case ICONX_MERGE:       // two lines joining
            dl->AddCircle(P(-0.22f, -0.32f), r, col, 12, t);
            dl->AddCircle(P(-0.22f, 0.32f), r, col, 12, t);
            dl->AddCircle(P(0.24f, 0.10f), r, col, 12, t);
            line(-0.22f, -0.20f, -0.22f, 0.20f);
            dl->AddBezierCubic(P(-0.22f, -0.18f), P(-0.22f, 0.10f), P(0.0f, 0.10f), P(0.13f, 0.10f), col, t);
            break;
        case ICONX_REBASE:      // commits moved onto another line
            dl->AddCircle(P(-0.24f, 0.30f), r, col, 12, t);
            dl->AddCircle(P(-0.24f, -0.30f), r, col, 12, t);
            dl->AddCircle(P(0.24f, -0.06f), r, col, 12, t);
            line(-0.24f, 0.18f, -0.24f, -0.18f);
            line(0.0f, 0.30f, 0.24f, 0.30f);
            line(0.24f, 0.30f, 0.24f, 0.06f);
            head(0.24f, 0.04f, 0.0f, -1.0f);
            break;
        case ICONX_PR:          // pull request
            dl->AddCircle(P(-0.24f, -0.32f), r, col, 12, t);
            dl->AddCircle(P(-0.24f, 0.32f), r, col, 12, t);
            dl->AddCircle(P(0.24f, 0.32f), r, col, 12, t);
            line(-0.24f, -0.20f, -0.24f, 0.20f);
            line(0.24f, 0.20f, 0.24f, -0.20f);
            line(0.24f, -0.20f, 0.04f, -0.20f);
            head(-0.06f, -0.20f, -1.0f, 0.0f);
            break;
        case ICONX_USER:
            dl->AddCircle(P(0.0f, -0.16f), s * 0.18f, col, 16, t);
            dl->PathArcTo(P(0.0f, 0.44f), s * 0.34f, 3.14159265f * 1.05f, 3.14159265f * 1.95f, 14);
            dl->PathStroke(col, t);
            break;
        case ICONX_FETCH:       // an arrow down into a line (fetch = download refs)
            line(0.0f, -0.44f, 0.0f, 0.06f);
            head(0.0f, 0.24f, 0.0f, 1.0f);
            line(-0.30f, 0.42f, 0.30f, 0.42f);
            break;
        case ICONX_CANCEL:
            line(-0.22f, -0.22f, 0.22f, 0.22f);
            line(-0.22f, 0.22f, 0.22f, -0.22f);
            break;
        default: break;
    }
}
