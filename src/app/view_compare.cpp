// Compare-to-branch mode of the History tab (Phase 2 G owns this file).
#include "app/app.h"
#include "app/views.h"

bool compare_active() { return false; }
void compare_sidebar() {}
void compare_content() {}
void cmd_compare_branch() { app_todo("Compare to branch"); }
