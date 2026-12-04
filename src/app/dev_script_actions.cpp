// Named dev actions for scripts (act:<name>[:<arg>], dev_script.h): what can't be reached by clicking a labelled item
// (rows of virtual lists, diff lines) or is tedious to (commands by name). They call the views' own entry points.
//
//   tab:<changes|history>             switch the sidebar tab
//   cmd:<menu text>                   run a command of the hotkey table by its menu text ("Stash all changes")
//   changes.select:<path>             select a changed file (waits until it is listed)
//   changes.include:<path>            include a whole file in the commit ("" = every file)
//   changes.exclude:<path>            exclude a whole file ("" = every file)
//   changes.line-on:<text>            include the +/- lines of the selected file containing <text> (waits for its diff)
//   changes.line-off:<text>           exclude them
//   changes.hunk:<n>                  toggle hunk n of the selected file
//   changes.discard-lines             "Discard selected lines" of the selected file (asks first, as the menu does)
//   changes.discard-file:<path>       "Discard changes" of one file (asks first)
//   changes.partial / changes.multi   screenshot setups: a partial selection / the first rows multi-selected
//   changes.dialog:<name>             discard, discard-lines, identity, stash, overwrite, abort
//   commit.summary:<text>             fill the summary; commit.coauthors: show the co-authors box with one entry
//   commit                            Ctrl+Enter of the commit box
//   stash.view                        show "Stashed changes"
//   branch.switch:<name>              switch to a local branch (asks about uncommitted changes as the navigation does)
//   branch.merge:<name>               the merge dialog with <name> preselected
//   nav.activate:<section>/<key>      double-click a navigation row (branches/main: switch; remotes/origin/x: check out)
//   nav.click:<section>/<key>         click a row (repos/<path>: open; stashes/<sha> or stashes/#0: show in the right pane)
//   nav.menu:<section>/<key>          open a row's context menu (then click:<menu item>)
//                                     sections: repos, branches, remotes, tags, stashes; key "#N" = the N-th row
#include "app/app.h"
#include "app/changes_ui.h"
#include "app/dev_script.h"
#include "app/hotkeys.h"
#include "app/image_view.h"
#include "app/nav.h"
#include "app/toolbar_logic.h"
#include "app/toolbar_ui.h"
#include "app/views.h"
#include <stdlib.h>
#include <string.h>

DEV_ACTION(act_tab, "tab") {
    if (!strcmp(arg, "changes")) g_app.tab = TAB_CHANGES;
    else if (!strcmp(arg, "history")) g_app.tab = TAB_HISTORY;
    else return dev_fail("tab: expected changes or history, got \"%s\"", arg);
    return DEV_DONE;
}

DEV_ACTION(act_cmd, "cmd") {
    for (u8 c = 0; c < CMD_COUNT; ++c) {
        const char* name = g_cmds[c].name;
        u32 n = (u32)strlen(name);
        while (n && name[n - 1] == '.') --n;        // "Options..." = "Options"
        if (strlen(arg) == n && !_strnicmp(name, arg, n)) {
            if (!cmd_enabled(c)) return DEV_PENDING;
            cmd_run(c);
            return DEV_DONE;
        }
    }
    return dev_fail("no command \"%s\"", arg);
}

// ---- Changes --------------------------------------------------------------------------------------------------------------

static ChgSet* store() {
    changes_sync();
    return changes_set();
}

DEV_ACTION(act_select, "changes.select") {
    ChgSet* set = store();
    if (!set) return DEV_PENDING;
    const i32 i = chg_find(set, arg);
    if (i < 0) return DEV_PENDING;
    changes_select_path(arg);
    return changes_selected() == i ? DEV_DONE : DEV_PENDING;
}

static u8 include(const char* path, bool on) {
    ChgSet* set = store();
    if (!set) return DEV_PENDING;
    if (!path[0]) {
        chg_set_all(set, on);
        return DEV_DONE;
    }
    const i32 i = chg_find(set, path);
    if (i < 0) return DEV_PENDING;
    chg_set_included(set, (u32)i, on);
    return DEV_DONE;
}
DEV_ACTION(act_include, "changes.include") { return include(arg, true); }
DEV_ACTION(act_exclude, "changes.exclude") { return include(arg, false); }

// The selected file's diff, loaded for the current snapshot (null while loading).
static const DiffFile* selected_diff(ChgSet* set, i32* index) {
    const i32 i = set ? changes_selected() : -1;
    *index = i;
    if (i < 0) return nullptr;
    const ChgFile& f = set->files.data[i];
    const RepoSnap* s = repo_snap();
    return f.diff && s && f.gen == s->gen ? f.diff : nullptr;
}

static bool line_has(const DiffFile* d, const DiffLine& l, const char* text) {
    const char* p = diff_str(d, l.text);
    const u32 n = (u32)strlen(text);
    if (!n) return true;
    for (u32 k = 0; k + n <= l.len; ++k)
        if (!memcmp(p + k, text, n)) return true;
    return false;
}

static u8 set_lines(const char* text, bool on) {
    ChgSet* set = store();
    i32 i = -1;
    const DiffFile* d = selected_diff(set, &i);
    if (i < 0 && set && set->files.count) return dev_fail("no file selected");
    if (!d) return DEV_PENDING;
    u32 hits = 0;
    for (u32 l = 0; l < d->lines.count; ++l) {
        const DiffLine& dl = d->lines.data[l];
        if ((dl.kind != DL_ADD && dl.kind != DL_DEL) || !line_has(d, dl, text)) continue;
        chg_set_line(set, (u32)i, l, on);
        ++hits;
    }
    return hits ? DEV_DONE : dev_fail("no changed line contains \"%s\"", text);
}
DEV_ACTION(act_line_on, "changes.line-on") { return set_lines(arg, true); }
DEV_ACTION(act_line_off, "changes.line-off") { return set_lines(arg, false); }

DEV_ACTION(act_hunk, "changes.hunk") {
    ChgSet* set = store();
    i32 i = -1;
    const DiffFile* d = selected_diff(set, &i);
    if (!d) return DEV_PENDING;
    const u32 h = (u32)atoi(arg);
    if (h >= d->hunks.count) return dev_fail("the diff has %u hunks", d->hunks.count);
    chg_toggle_hunk(set, (u32)i, h);
    return DEV_DONE;
}

DEV_ACTION(act_discard_lines, "changes.discard-lines") {
    ChgSet* set = store();
    i32 i = -1;
    if (!selected_diff(set, &i)) return DEV_PENDING;
    discard_lines_ask((u32)i, &set->files.data[i].sel, "the selected lines");
    return DEV_DONE;
}

DEV_ACTION(act_discard_file, "changes.discard-file") {
    ChgSet* set = store();
    const i32 i = set ? chg_find(set, arg) : -1;
    if (i < 0) return DEV_PENDING;
    const u32 row = (u32)i;
    discard_files_ask(&row, 1);
    return DEV_DONE;
}

// Screenshot setup: the first hunk and two added lines of the selected file left out.
DEV_ACTION(act_partial, "changes.partial") {
    ChgSet* set = store();
    i32 i = -1;
    const DiffFile* d = selected_diff(set, &i);
    if (!d) return DEV_PENDING;
    if (d->hunks.count > 1) chg_toggle_hunk(set, (u32)i, 0);
    for (u32 l = 0, n = 0; l < d->lines.count && n < 2; ++l)
        if (d->lines.data[l].kind == DL_ADD) {
            chg_set_line(set, (u32)i, l, false);
            ++n;
        }
    return DEV_DONE;
}

DEV_ACTION(act_multi, "changes.multi") {
    ChgSet* set = store();
    if (!set || !set->files.count) return DEV_PENDING;
    const u32 last = set->files.count > 3 ? 2 : set->files.count - 1;
    for (u32 k = 0; k < set->files.count; ++k) set->files.data[k].marked = k <= last;
    return DEV_DONE;
}

DEV_ACTION(act_dialog, "changes.dialog") {
    ChgSet* set = store();
    if (!set) return DEV_PENDING;
    i32 i = -1;
    if (!strcmp(arg, "discard")) {
        i = changes_selected();
        if (i < 0) return DEV_PENDING;
        const u32 row = (u32)i;
        discard_files_ask(&row, 1);
    } else if (!strcmp(arg, "discard-lines")) {
        if (!selected_diff(set, &i)) return DEV_PENDING;
        discard_lines_ask((u32)i, &set->files.data[i].sel, "the selected lines");
    } else if (!strcmp(arg, "identity")) {
        identity_prompt_open(true);
    } else if (!strcmp(arg, "stash")) {
        stash_view_set(true);
    } else if (!strcmp(arg, "overwrite")) {
        stash_all();
    } else if (!strcmp(arg, "abort")) {
        conflicts_abort_ask();
    } else if (!strcmp(arg, "recycle-refused")) {
        i = changes_selected();
        if (i < 0) return DEV_PENDING;
        discard_refused_dev((u32)i);
    } else {
        return dev_fail("changes.dialog: unknown dialog \"%s\"", arg);
    }
    return DEV_DONE;
}

// image.mode:<2up|swipe|onion> - the image diff's display mode.
DEV_ACTION(act_image_mode, "image.mode") {
    if (!strcmp(arg, "2up")) image_diff_set_mode(0);
    else if (!strcmp(arg, "swipe")) image_diff_set_mode(1);
    else if (!strcmp(arg, "onion")) image_diff_set_mode(2);
    else return dev_fail("image.mode: unknown mode \"%s\"", arg);
    return DEV_DONE;
}

DEV_ACTION(act_summary, "commit.summary") {
    commit_box_dev(false, arg);
    return DEV_DONE;
}

DEV_ACTION(act_coauthors, "commit.coauthors") {
    commit_box_dev(true, nullptr);
    return DEV_DONE;
}

DEV_ACTION(act_commit, "commit") {
    if (!store()) return DEV_PENDING;
    cmd_commit();
    return DEV_DONE;
}

DEV_ACTION(act_stash_view, "stash.view") {
    const RepoSnap* s = repo_snap();
    if (!s || s->our_stash < 0) return DEV_PENDING;
    g_app.tab = TAB_CHANGES;
    stash_view_set(true);
    return DEV_DONE;
}

// ---- branches -------------------------------------------------------------------------------------------------------------

DEV_ACTION(act_switch, "branch.switch") {
    const RepoSnap* s = repo_snap();
    if (!s) return DEV_PENDING;
    if (git_refs_find(&s->refs, arg, false) == ~0u) return dev_fail("no local branch \"%s\"", arg);
    branch_switch(arg, false);
    return DEV_DONE;
}

DEV_ACTION(act_merge, "branch.merge") {
    if (!repo_snap()) return DEV_PENDING;
    branch_merge_open(TBB_MERGE, arg);
    return DEV_DONE;
}

// ---- navigation pane ------------------------------------------------------------------------------------------------------
// The row may not be listed yet (snapshot loading): pending until it is (the script timeout ends the wait).

DEV_ACTION(act_nav_activate, "nav.activate") { return nav_dev_activate(arg) ? DEV_DONE : DEV_PENDING; }
DEV_ACTION(act_nav_click, "nav.click") { return nav_dev_click(arg) ? DEV_DONE : DEV_PENDING; }
DEV_ACTION(act_nav_menu, "nav.menu") { return nav_dev_menu(arg) ? DEV_DONE : DEV_PENDING; }
