// Commit message box at the bottom of the Changes sidebar (Phase 2 F owns this file).
#include "app/app.h"
#include "app/views.h"
#include "app/widgets.h"

static CommitMsg s_msg;

f32 commit_box_height() { return ui_commit_message_height(); }

void commit_box() {
    CommitMsgOpts o = {};
    o.branch = "HEAD";
    o.focus_summary = g_app.focus_summary;
    g_app.focus_summary = false;
    if (ui_commit_message(&s_msg, &o)) cmd_commit();
}

void cmd_commit() { app_todo("Commit"); }
