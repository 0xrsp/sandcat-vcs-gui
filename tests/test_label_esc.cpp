// ui_label_esc: user strings inside ImGui labels keep their "##" visible (a zero-width space splits '#' runs).
#include "test.h"
#include "core/types.h"
#include <string.h>

const char* ui_label_esc(const char* s, char* buf, u32 cap);      // app/widgets.cpp (compiled into the tests)

TEST(test_ui_label_esc, "labels: '##' in names is split by a zero-width space") {
    char b[64];
    CHECK(!strcmp(ui_label_esc("main", b, sizeof(b)), "main"));
    CHECK(!strcmp(ui_label_esc("a#b", b, sizeof(b)), "a#b"));
    CHECK(!strcmp(ui_label_esc("fix##2", b, sizeof(b)), "fix#\xE2\x80\x8B#2"));
    CHECK(!strcmp(ui_label_esc("###", b, sizeof(b)), "#\xE2\x80\x8B#\xE2\x80\x8B#"));
    CHECK(!strstr(ui_label_esc("x####y", b, sizeof(b)), "##"));
    CHECK(!strcmp(ui_label_esc(nullptr, b, sizeof(b)), ""));
    char small[6];
    ui_label_esc("ab##cd", small, sizeof(small));       // truncated, never a dangling "##"
    CHECK(strlen(small) < sizeof(small) && !strstr(small, "##"));
}
