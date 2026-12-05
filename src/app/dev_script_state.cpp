// The dev script's view of the app (state:<file> JSON, until: / expect: conditions): one flat table of keys built
// from the repository snapshot, the Changes store and what the last frame drew. List keys (banners, dialogs, files,
// errors, items) have one entry per element plus "<key>.count".
#include "app/app.h"
#include "app/changes_ui.h"
#include "app/dev_script.h"
#include "app/dev_script_internal.h"
#include "app/modal.h"
#include "app/nav.h"
#include "app/tasks.h"
#include "app/views.h"
#include "zc/str.h"
#include "zc/json.h"
#include <stdio.h>
#include <string.h>

namespace {
enum DevValKind : u8 { DVK_STR, DVK_NUM, DVK_BOOL };
struct DevStateEntry {
    u32 key, val;               // offsets into DevState.text
    u8 kind;                    // DevValKind
    bool list;                  // an element of a list key
};
struct DevState {
    Vec<DevStateEntry> e;
    Vec<char> text;
};
}  // namespace

static u32 st_text(DevState* s, const char* str) {
    const u32 off = s->text.count, n = (u32)strlen(str);
    if (!vec_reserve(&s->text, s->text.count + n + 1)) return 0;
    memcpy(s->text.data + off, str, n + 1);
    s->text.count += n + 1;
    return off;
}

static void put(DevState* s, const char* key, const char* val, u8 kind, bool list = false) {
    DevStateEntry e = {};
    e.key = st_text(s, key);
    e.val = st_text(s, val ? val : "");
    e.kind = kind;
    e.list = list;
    vec_push(&s->e, e);
}
static void put_s(DevState* s, const char* key, const char* val) { put(s, key, val, DVK_STR); }
static void put_u(DevState* s, const char* key, u64 v) {
    char b[32];
    snprintf(b, sizeof(b), "%llu", (unsigned long long)v);
    put(s, key, b, DVK_NUM);
}
static void put_b(DevState* s, const char* key, bool v) { put(s, key, v ? "true" : "false", DVK_BOOL); }
static void put_count(DevState* s, const char* list, u32 n) {
    char k[64];
    snprintf(k, sizeof(k), "%s.count", list);
    put_u(s, k, n);
}

static const char* key_of(const DevState* s, const DevStateEntry& e) { return s->text.data + e.key; }
static const char* val_of(const DevState* s, const DevStateEntry& e) { return s->text.data + e.val; }

static const char* repo_state_name(u8 st) {
    switch (st) {
        case REPO_OPENING: return "opening";
        case REPO_READY: return "ready";
        case REPO_MISSING: return "missing";
        case REPO_ERROR: return "error";
        default: return "none";
    }
}

static const char* op_name(u8 op) {
    switch (op) {
        case GIT_OP_MERGE: return "merge";
        case GIT_OP_REBASE: return "rebase";
        case GIT_OP_AM: return "am";
        case GIT_OP_CHERRY_PICK: return "cherry-pick";
        case GIT_OP_REVERT: return "revert";
        default: return "none";
    }
}

static const char* file_state_name(const ChgFile& f) {
    if (f.conflicted) return "conflicted";
    return f.state == DSS_ALL ? "all" : f.state == DSS_PARTIAL ? "partial" : "none";
}

static const char* file_status_name(u8 status) {
    static const char* const names[] = { "modified", "added", "deleted", "renamed", "copied", "typechange", "untracked", "conflicted" };
    return status < ARRAY_COUNT(names) ? names[status] : "other";
}

static void collect(DevState* s) {
    put_u(s, "step", dev_step_index() + 1);
    const RepoSnap* snap = g_app.demo ? nullptr : repo_snap();
    put_s(s, "repo", app_repo_path() ? app_repo_path() : "");
    put_s(s, "repo_state", repo_state_name(g_app.demo ? (u8)REPO_NONE : repo_state()));
    put_s(s, "repo_error", g_app.demo ? "" : repo_error());
    put_s(s, "tab", g_app.tab == TAB_HISTORY ? "history" : "changes");
    put_b(s, "busy", tasks_busy());
    if (snap) {
        const GitStatus& st = snap->status;
        put_s(s, "branch", repo_branch_name(snap));
        put_s(s, "head", git_status_str(&st, st.branch_oid));
        put_b(s, "detached", st.detached);
        put_b(s, "unborn", st.initial);
        put_s(s, "upstream", git_status_str(&st, st.upstream));
        put_u(s, "ahead", st.has_ab ? st.ahead : 0);
        put_u(s, "behind", st.has_ab ? st.behind : 0);
        put_s(s, "op", op_name(snap->state.op));
        put_u(s, "conflicted", st.conflicted);
        put_u(s, "changes", st.entries.count);
        put_u(s, "stashes", snap->stashes.entries.count);
        put_b(s, "our_stash", snap->our_stash >= 0);
        put_u(s, "remotes", snap->remotes.remotes.count);
        put_u(s, "branches", snap->refs.branches.count);
        put_u(s, "worktrees", snap->worktrees.items.count);
    }
    put_s(s, "last_commit", commit_last_sha());
    put_b(s, "stash_view", stash_view_active());
    char nav_stash[16];                 // stash@{n} shown in the right pane by the navigation, -1 none
    snprintf(nav_stash, sizeof(nav_stash), "%d", g_app.demo ? -1 : (int)nav_stash_shown());
    put(s, "nav_stash", nav_stash, DVK_NUM);
    put_s(s, "nav_filter", nav_filter());              // the panel focused last
    put_s(s, "nav_repo_filter", nav_panel_filter(NAV_PANEL_REPOS));
    put_s(s, "nav_ref_filter", nav_panel_filter(NAV_PANEL_REFS));
    put_b(s, "conflicts_view", !g_app.demo && conflicts_active());
    ChgSet* set = snap ? changes_set() : nullptr;
    const i32 sel = set ? changes_selected() : -1;
    put_s(s, "selected_file", sel >= 0 ? chg_path(set, (u32)sel) : "");
    const u32 nfiles = set ? set->files.count : 0;
    put_count(s, "files", nfiles);
    for (u32 i = 0; i < nfiles; ++i) {
        const ChgFile& f = set->files.data[i];
        put(s, "files", chg_str(set, f.path), DVK_STR, true);
        char k[1100];
        snprintf(k, sizeof(k), "file:%s", chg_str(set, f.path));
        put_s(s, k, file_state_name(f));
    }
    put_count(s, "banners", dev_banner_count());
    for (u32 i = 0; i < dev_banner_count(); ++i) put(s, "banners", dev_banner(i), DVK_STR, true);
    put_count(s, "dialogs", dev_dialog_count());
    put_s(s, "dialog", dev_dialog_count() ? dev_dialog(dev_dialog_count() - 1) : "");
    for (u32 i = 0; i < dev_dialog_count(); ++i) put(s, "dialogs", dev_dialog(i), DVK_STR, true);
    put_b(s, "error_open", ui_errors_pending());
    put_s(s, "error", dev_error_count() ? dev_error(dev_error_count() - 1) : "");
    put_count(s, "errors", dev_error_count());
    for (u32 i = 0; i < dev_error_count(); ++i) put(s, "errors", dev_error(i), DVK_STR, true);
    u32 labeled = 0;
    for (u32 i = 0; i < dev_item_count(); ++i) {
        const char* l = dev_item_label_at(i);
        if (!l || !l[0]) continue;
        put(s, "items", l, DVK_STR, true);
        ++labeled;
    }
    put_count(s, "items", labeled);
}

static void state_free(DevState* s) {
    vec_free(&s->e);
    vec_free(&s->text);
}

// ---- conditions --------------------------------------------------------------------------------------------------------

u8 dev_state_check(const char* cond, char* msg, u32 cap) {
    // The first operator: "!=", "!~", "=", "~".
    const char* op = nullptr;
    u32 op_len = 0;
    for (const char* p = cond; *p && !op; ++p) {
        if (p[0] == '!' && (p[1] == '=' || p[1] == '~')) op = p, op_len = 2;
        else if (p[0] == '=' || p[0] == '~') op = p, op_len = 1;
    }
    if (!op || op == cond) {
        snprintf(msg, cap, "condition \"%s\": expected key=value, key!=value, key~part or key!~part", cond);
        return DEV_STATE_BAD;
    }
    char key[256];
    snprintf(key, sizeof(key), "%.*s", (int)(op - cond), cond);
    for (u32 n = (u32)strlen(key); n && key[n - 1] == ' '; --n) key[n - 1] = 0;
    const char* want = op + op_len;
    while (*want == ' ') ++want;
    const bool negate = op[0] == '!', contains = op[op_len - 1] == '~';

    DevState s = {};
    collect(&s);
    bool known = false, hit = false;
    char count_key[300];
    snprintf(count_key, sizeof(count_key), "%s.count", key);
    u32 used = 0;
    msg[0] = 0;
    for (u32 i = 0; i < s.e.count; ++i) {
        const char* k = key_of(&s, s.e.data[i]);
        if (!strcmp(k, count_key)) known = true;
        if (strcmp(k, key)) continue;
        known = true;
        const char* v = val_of(&s, s.e.data[i]);
        if (contains ? strstr(v, want) != nullptr : !strcmp(v, want)) hit = true;
        if (used < cap) used += (u32)snprintf(msg + used, cap - used, "%s\"%s\"", used ? ", " : "", v);
    }
    // file:<path> of a file that isn't listed: "" (so file:x= / file:x!=all work for vanished files).
    if (!known && !strncmp(key, "file:", 5)) {
        known = true;
        hit = !want[0];
    }
    state_free(&s);
    if (!known) {
        snprintf(msg, cap, "unknown state key \"%s\"", key);
        return DEV_STATE_BAD;
    }
    char actual[1024];
    snprintf(actual, sizeof(actual), "%s", msg[0] ? msg : "(none)");
    snprintf(msg, cap, "%s is %s", key, actual);
    return hit != negate ? DEV_STATE_TRUE : DEV_STATE_FALSE;
}

// ---- JSON ------------------------------------------------------------------------------------------------------------------

static void write_json(Vec<char>* out) {
    DevState s = {};
    collect(&s);
    JsonWriter w;
    jw_init(&w, out);
    jw_obj_begin(&w);
    for (u32 i = 0; i < s.e.count; ++i) {
        const DevStateEntry& e = s.e.data[i];
        const char* k = key_of(&s, e);
        if (e.list || !strncmp(k, "file:", 5)) continue;
        jw_key(&w, k);
        if (e.kind == DVK_NUM) jw_raw(&w, val_of(&s, e), (u32)strlen(val_of(&s, e)));
        else if (e.kind == DVK_BOOL) jw_bool(&w, val_of(&s, e)[0] == 't');
        else jw_str(&w, val_of(&s, e));
    }
    // Lists: arrays of strings, files as objects.
    static const char* const lists[] = { "banners", "dialogs", "errors", "items" };
    for (u32 l = 0; l < ARRAY_COUNT(lists); ++l) {
        jw_key(&w, lists[l]);
        jw_arr_begin(&w);
        for (u32 i = 0; i < s.e.count; ++i)
            if (s.e.data[i].list && !strcmp(key_of(&s, s.e.data[i]), lists[l])) jw_str(&w, val_of(&s, s.e.data[i]));
        jw_arr_end(&w);
    }
    jw_key(&w, "files");
    jw_arr_begin(&w);
    if (ChgSet* set = repo_snap() && !g_app.demo ? changes_set() : nullptr) {
        for (u32 i = 0; i < set->files.count; ++i) {
            const ChgFile& f = set->files.data[i];
            jw_obj_begin(&w);
            jw_key(&w, "path");
            jw_str(&w, chg_str(set, f.path));
            jw_key(&w, "status");
            jw_str(&w, file_status_name(f.status));
            jw_key(&w, "state");
            jw_str(&w, file_state_name(f));
            jw_key(&w, "marked");
            jw_bool(&w, f.marked);
            jw_obj_end(&w);
        }
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    buf_append(out, "\n", 1);
    state_free(&s);
}

bool dev_state_write(const char* path, char* err, u32 cap) {
    Vec<char> out = {};
    write_json(&out);
    wchar_t w[1024];
    FILE* f = wide_from_utf8(w, ARRAY_COUNT(w), path) ? _wfopen(w, L"wb") : nullptr;
    if (!f) {
        snprintf(err, cap, "cannot write %s", path);
        vec_free(&out);
        return false;
    }
    const bool ok = fwrite(out.data, 1, out.count, f) == out.count;
    fclose(f);
    vec_free(&out);
    if (!ok) snprintf(err, cap, "cannot write %s", path);
    return ok;
}

void dev_state_log() {
    Vec<char> out = {};
    write_json(&out);
    vec_push(&out, '\0');
    dev_script_log("[script] state: %s", out.data);
    vec_free(&out);
}
