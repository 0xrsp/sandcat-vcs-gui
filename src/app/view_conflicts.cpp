// Conflicts view: shown instead of the diff while a merge / rebase / cherry-pick has conflicted files
// (Phase 2 F owns this file).
#include "app/views.h"
#include "app/widgets.h"

bool conflicts_active() { return false; }

void conflicts_content() {
    ui_empty_state(ICON_WARN, "Resolve conflicts", "Conflicted files will be listed here.", nullptr, 0);
}
