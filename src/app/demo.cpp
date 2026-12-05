#include "app/demo.h"
#include "app/app.h"
#include "app/chrome.h"
#include "app/diff_view.h"
#include "app/file_list.h"
#include "app/github_logic.h"
#include "app/hotkeys.h"
#include "app/icons.h"
#include "app/modal.h"
#include "app/nav.h"
#include "app/settings.h"
#include "app/views.h"
#include "app/widgets.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// ---- sample data ---------------------------------------------------------------------------------------------

namespace {
enum DemoDiffKind : u8 { DEMO_SAMPLE, DEMO_BINARY, DEMO_LARGE, DEMO_HUGE };
struct DemoFile {
    const char* path;
    const char* old_path;
    u8 badge;
    u8 check;
    u8 diff;            // DemoDiffKind
};
struct DemoRepo {
    const char* name;
    const char* detail;
    u8 section;
};
}  // namespace

static DemoFile s_files[] = {
    { "README.md", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
    { "docs/DESIGN.md", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
    { "src/app/diff_view.cpp", nullptr, BADGE_MODIFIED, CHECK_MIXED, DEMO_SAMPLE },
    { "src/app/diff_view.h", nullptr, BADGE_ADDED, CHECK_ON, DEMO_SAMPLE },
    { "src/app/file_list.cpp", nullptr, BADGE_ADDED, CHECK_ON, DEMO_SAMPLE },
    { "src/app/file_list.h", nullptr, BADGE_ADDED, CHECK_ON, DEMO_SAMPLE },
    { "src/app/listing_view.cpp", nullptr, BADGE_DELETED, CHECK_ON, DEMO_SAMPLE },
    { "src/app/layout.cpp", "src/app/frame.cpp", BADGE_RENAMED, CHECK_ON, DEMO_SAMPLE },
    { "src/app/theme.cpp", nullptr, BADGE_MODIFIED, CHECK_OFF, DEMO_SAMPLE },
    { "src/app/ui.cpp", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
    { "src/app/widgets.cpp", nullptr, BADGE_UNTRACKED, CHECK_ON, DEMO_SAMPLE },
    { "src/core/proc.cpp", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
    { "src/core/proc.h", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
    { "src/git/merge.cpp", nullptr, BADGE_CONFLICTED, CHECK_OFF, DEMO_SAMPLE },
    { "src/git/status.cpp", nullptr, BADGE_MODIFIED, CHECK_MIXED, DEMO_SAMPLE },
    { "src/gh/checks.cpp", nullptr, BADGE_COPIED, CHECK_ON, DEMO_SAMPLE },
    { "scripts/build.ps1", nullptr, BADGE_TYPECHANGE, CHECK_ON, DEMO_SAMPLE },
    { "assets/logo.png", nullptr, BADGE_ADDED, CHECK_ON, DEMO_BINARY },
    { "data/huge-fixture.json", nullptr, BADGE_MODIFIED, CHECK_OFF, DEMO_LARGE },
    { "data/generated/lines-100k.txt", nullptr, BADGE_ADDED, CHECK_ON, DEMO_HUGE },
    { "tests/test_diff.cpp", nullptr, BADGE_ADDED, CHECK_ON, DEMO_SAMPLE },
    { "tests/test_patch.cpp", nullptr, BADGE_ADDED, CHECK_ON, DEMO_SAMPLE },
    { "tests/test_tasks.cpp", nullptr, BADGE_UNTRACKED, CHECK_OFF, DEMO_SAMPLE },
    { "third_party/README.md", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
    { "very/deeply/nested/directory/structure/that/goes/on/and/on/config.toml", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
    { ".gitignore", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
    { "CMakeLists.txt", nullptr, BADGE_MODIFIED, CHECK_MIXED, DEMO_SAMPLE },
    { "cmake/tests_app.cmake", nullptr, BADGE_ADDED, CHECK_ON, DEMO_SAMPLE },
    { "build/cache.bin", nullptr, BADGE_IGNORED, CHECK_OFF, DEMO_BINARY },
    { "LICENSE", nullptr, BADGE_MODIFIED, CHECK_ON, DEMO_SAMPLE },
};
static const u32 SAMPLE_ROW = 2;

static const DemoRepo s_repos[] = {
    { "sandcat", "octo-org", 0 },
    { "peregrine-decomp", "octo-org", 0 },
    { "ez-pc-bench", "octo-org", 1 },
    { "design-system", "octo-org", 1 },
    { "dotfiles", "example", 2 },
    { "imgui", "example (fork)", 2 },
    { "website", "example", 2 },
};
static DiffFile s_sample, s_binary, s_large, s_huge;
static Vec<u8> s_sel_sample, s_sel_huge;
static DiffViewState s_dv;
static FileListState s_list = { (i32)SAMPLE_ROW, true, false, -1 };
static CommitMsg s_msg;
static bool s_confirm_open, s_no_repo, s_banner_closed;

// ---- DiffFile builder ---------------------------------------------------------------------------------------

namespace {
struct DiffBuilder {
    DiffFile* f;
    u32 old_no, new_no;
    i32 hunk;           // open hunk, -1 = none
};
}  // namespace

static u32 put_text(DiffFile* f, const char* s, u32 n) {
    if (!f->text.count) vec_push(&f->text, '\0');
    const u32 off = f->text.count;
    if (!vec_reserve(&f->text, f->text.count + n + 1)) return 0;
    memcpy(f->text.data + f->text.count, s, n);
    f->text.count += n;
    f->text.data[f->text.count++] = 0;
    return off;
}

static void close_hunk(DiffBuilder* b) {
    if (b->hunk < 0) return;
    DiffHunk& h = b->f->hunks.data[b->hunk];
    h.line_count = b->f->lines.count - h.first_line;
    h.old_count = b->old_no - h.old_start;
    h.new_count = b->new_no - h.new_start;
    // The header text with the final counts.
    DiffLine& hl = b->f->lines.data[h.first_line];
    char head[256];
    const char* section = diff_str(b->f, hl.text);
    const int n = snprintf(head, sizeof(head), "@@ -%u,%u +%u,%u @@%s%s", h.old_start, h.old_count, h.new_start, h.new_count,
                           section[0] ? " " : "", section);
    hl.text = put_text(b->f, head, (u32)n);
    hl.len = (u32)n;
    b->hunk = -1;
}

static void hunk(DiffBuilder* b, u32 old_start, u32 new_start, const char* section) {
    close_hunk(b);
    DiffHunk* h = vec_push(&b->f->hunks);
    h->old_start = old_start;
    h->new_start = new_start;
    h->first_line = b->f->lines.count;
    b->hunk = (i32)(b->f->hunks.count - 1);
    b->old_no = old_start;
    b->new_no = new_start;
    DiffLine* l = vec_push(&b->f->lines);
    l->kind = DL_HUNK;
    l->text = put_text(b->f, section, (u32)strlen(section));     // replaced by close_hunk
}

static void line(DiffBuilder* b, u8 kind, const char* text) {
    DiffLine* l = vec_push(&b->f->lines);
    l->kind = kind;
    l->len = (u32)strlen(text);
    l->text = put_text(b->f, text, l->len);
    if (kind == DL_CONTEXT) { l->old_no = b->old_no++; l->new_no = b->new_no++; }
    if (kind == DL_DEL) { l->old_no = b->old_no++; ++b->f->removed; }
    if (kind == DL_ADD) { l->new_no = b->new_no++; ++b->f->added; }
}

static void build_sample() {
    DiffFile* f = &s_sample;
    *f = {};
    DiffBuilder b = { f, 0, 0, -1 };
    f->path = put_text(f, "src/app/diff_view.cpp", 21);
    f->old_path = f->path;
    f->status = DFS_MODIFIED;
    hunk(&b, 12, 12, "static void build(DiffViewState* st, const DiffFile* f, bool split)");
    line(&b, DL_CONTEXT, "static void build(DiffViewState* st, const DiffFile* f, bool split) {");
    line(&b, DL_CONTEXT, "\tconst u32 n = f->lines.count;");
    line(&b, DL_CONTEXT, "\tst->rows.count = 0;");
    line(&b, DL_DEL, "\tfor (u32 i = 0; i < n; ++i) push_row(st, i, i);");
    line(&b, DL_ADD, "\tfor (u32 i = 0; i < n; ++i) push_row(st, i, kind_of(f, i));");
    line(&b, DL_ADD, "\t// Rows pair removed and added lines side by side; context rows show the same line on both sides.");
    line(&b, DL_ADD, "\tstatic const char* const NAMES[] = { \"alpha\", \"bravo\", \"charlie\", \"delta\", \"echo\", \"foxtrot\", \"golf\", "
                     "\"hotel\", \"india\", \"juliett\", \"kilo\", \"lima\", \"mike\", \"november\", \"oscar\", \"papa\", \"quebec\", \"romeo\", "
                     "\"sierra\", \"tango\", \"uniform\", \"victor\", \"whiskey\", \"x-ray\", \"yankee\", \"zulu\" };");
    line(&b, DL_CONTEXT, "\tvec_free(&dels);");
    line(&b, DL_DEL, "\tst->max_cols = max_cols;");
    line(&b, DL_ADD, "\tst->max_cols = max_cols + 3;");
    line(&b, DL_CONTEXT, "}");
    line(&b, DL_CONTEXT, "");
    line(&b, DL_CONTEXT, "static void clear_interaction(DiffViewState* st) {");
    hunk(&b, 48, 51, "[core]");
    line(&b, DL_CONTEXT, "[core]\r");
    line(&b, DL_CONTEXT, "\tautocrlf = true\r");
    line(&b, DL_DEL, "\teol = lf\r");
    line(&b, DL_ADD, "\teol = crlf\r");
    line(&b, DL_ADD, "\tsafecrlf = warn\r");
    line(&b, DL_CONTEXT, "[diff]\r");
    line(&b, DL_CONTEXT, "\ttool = vscode\r");
    hunk(&b, 120, 124, "void diff_view_free(DiffViewState* st)");
    line(&b, DL_CONTEXT, "void diff_view_free(DiffViewState* st) {");
    line(&b, DL_CONTEXT, "\tvec_free(&st->rows);");
    line(&b, DL_DEL, "\tvec_free(&st->partner);");
    line(&b, DL_ADD, "\tvec_free(&st->partner);\t// per-line pairs");
    line(&b, DL_ADD, "\t*st = {};");
    line(&b, DL_DEL, "}");
    line(&b, DL_NO_NEWLINE, "\\ No newline at end of file");
    line(&b, DL_ADD, "}");
    close_hunk(&b);

    // Partial selection: everything except the long line, "safecrlf" and the old max_cols line.
    s_sel_sample.count = 0;
    vec_reserve(&s_sel_sample, f->lines.count);
    for (u32 i = 0; i < f->lines.count; ++i) {
        const DiffLine& l = f->lines.data[i];
        const char* t = diff_str(f, l.text);
        const bool off = strstr(t, "NAMES[]") || strstr(t, "safecrlf") || !strcmp(t, "\tst->max_cols = max_cols;");
        vec_push(&s_sel_sample, (u8)((l.kind == DL_ADD || l.kind == DL_DEL) && !off));
    }
}

static void build_huge() {
    DiffFile* f = &s_huge;
    *f = {};
    DiffBuilder b = { f, 0, 0, -1 };
    f->path = put_text(f, "data/generated/lines-100k.txt", 29);
    f->old_path = f->path;
    f->status = DFS_MODIFIED;
    char text[160];
    for (u32 h = 0; h < 1000; ++h) {
        hunk(&b, 1 + h * 100, 1 + h * 100, "");
        for (u32 i = 0; i < 99; ++i) {
            const u32 n = h * 100 + i;
            snprintf(text, sizeof(text), "line %u: the quick brown fox jumps over the lazy dog %u times", n, n % 7);
            line(&b, i % 9 == 4 ? DL_DEL : i % 9 == 5 ? DL_ADD : DL_CONTEXT, text);
        }
    }
    close_hunk(&b);
    vec_reserve(&s_sel_huge, f->lines.count);
    for (u32 i = 0; i < f->lines.count; ++i) vec_push(&s_sel_huge, (u8)1);
}

// ---- selection callbacks -------------------------------------------------------------------------------------

static bool sel_is(void* user, u32 line) {
    const Vec<u8>* v = (const Vec<u8>*)user;
    return line < v->count && v->data[line];
}
static void sel_set(void* user, u32 line, bool on) {
    Vec<u8>* v = (Vec<u8>*)user;
    if (line < v->count) v->data[line] = on;
}
static const DiffFile* file_of_sel(const Vec<u8>* v) { return v == &s_sel_huge ? &s_huge : &s_sample; }
static void sel_hunk(void* user, u32 hunk_index) {
    Vec<u8>* v = (Vec<u8>*)user;
    const DiffFile* f = file_of_sel(v);
    if (hunk_index >= f->hunks.count) return;
    const DiffHunk& h = f->hunks.data[hunk_index];
    bool all = true;
    for (u32 l = h.first_line; l < h.first_line + h.line_count && l < v->count; ++l)
        if ((f->lines.data[l].kind == DL_ADD || f->lines.data[l].kind == DL_DEL) && !v->data[l]) all = false;
    for (u32 l = h.first_line; l < h.first_line + h.line_count && l < v->count; ++l)
        if (f->lines.data[l].kind == DL_ADD || f->lines.data[l].kind == DL_DEL) v->data[l] = !all;
}
static u8 sel_state(const DiffFile* f, const Vec<u8>* v) {
    u32 on = 0, total = 0;
    for (u32 l = 0; l < f->lines.count && l < v->count; ++l)
        if (f->lines.data[l].kind == DL_ADD || f->lines.data[l].kind == DL_DEL) { ++total; on += v->data[l]; }
    return on == 0 ? CHECK_OFF : on == total ? CHECK_ON : CHECK_MIXED;
}
static void sel_all(const DiffFile* f, Vec<u8>* v, bool on) {
    for (u32 l = 0; l < f->lines.count && l < v->count; ++l)
        v->data[l] = on && (f->lines.data[l].kind == DL_ADD || f->lines.data[l].kind == DL_DEL);
}

// ---- views ------------------------------------------------------------------------------------------------------

// ---- toolbar row, status bar, navigation ---------------------------------------------------------------------------

// Sample CI checks through the real parser (a check-runs page as GitHub sends it).
static GhChecks s_checks;
static bool s_checks_open;          // --demo-dialog checks
static const GhChecks* demo_checks() {
    if (s_checks.checks.count) return &s_checks;
    static const char json[] =
        R"J({"total_count":16,"check_runs":[)J"
        R"J({"name":"lint","status":"completed","conclusion":"failure","details_url":"https://ci.example.com/run/1",)J"
        R"J("started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:00:41Z","output":{"title":"3 warnings treated as errors"}},)J"
        R"J({"name":"tests (windows-latest)","status":"in_progress","details_url":"https://ci.example.com/run/2"},)J"
        R"J({"name":"tests (windows-2022)","status":"queued","details_url":"https://ci.example.com/run/3"},)J"
        R"J({"name":"build (release)","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:03:12Z","details_url":"https://ci.example.com/run/4"},)J"
        R"J({"name":"build (debug)","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:04:05Z","details_url":"https://ci.example.com/run/5"},)J"
        R"J({"name":"build (arm64)","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:05:30Z","details_url":"https://ci.example.com/run/6"},)J"
        R"J({"name":"clang-tidy","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:01:50Z","output":{"title":"No findings"}},)J"
        R"J({"name":"format","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:00:09Z"},)J"
        R"J({"name":"docs","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:00:35Z"},)J"
        R"J({"name":"package","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:02:14Z"},)J"
        R"J({"name":"security scan","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:06:02Z","output":{"title":"0 alerts"}},)J"
        R"J({"name":"license check","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:00:12Z"},)J"
        R"J({"name":"perf (bigtree)","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:09:44Z"},)J"
        R"J({"name":"e2e (scripted GUI)","status":"completed","conclusion":"success","started_at":"2026-12-04T09:00:00Z","completed_at":"2026-12-04T09:07:20Z"},)J"
        R"J({"name":"spell check","status":"completed","conclusion":"skipped"},)J"
        R"J({"name":"deploy preview","status":"completed","conclusion":"neutral","output":{"title":"Only on main"}})J"
        R"J(]})J";
    Err err = {};
    gh_checks_parse_runs(json, (u32)strlen(json), &s_checks, &err);
    gh_checks_finish(&s_checks);
    return &s_checks;
}

static f32 demo_chips(f32 h, bool measure) {
    char checks[128];
    ghl_checks_summary(demo_checks(), checks, sizeof(checks));
    const char* account = "octocat";
    const f32 gap = ui_px(11), total = chrome_chip_width(checks) + gap + chrome_chip_width(account);
    if (measure || s_no_repo) return s_no_repo ? chrome_chip_width(account) : total;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool open = ImGui::IsPopupOpen("##checks_pop");
    if (chrome_chip("##checks", ICON_CI, ui_col(g_pal.error), checks, ui_col(g_pal.on_surface_variant), h, open) || s_checks_open) {
        s_checks_open = false;
        ImGui::OpenPopup("##checks_pop");
    }
    github_checks_popover(ImVec2(p.x + chrome_chip_width(checks), p.y + h + ui_px(4)), demo_checks(), "", false);
    ImGui::SetCursorScreenPos(ImVec2(p.x + chrome_chip_width(checks) + floorf(gap * 0.5f), p.y));
    chrome_chip_divider(h);
    ImGui::SetCursorScreenPos(ImVec2(p.x + chrome_chip_width(checks) + gap, p.y));
    chrome_chip("##account", ICONX_USER, ui_col(g_pal.on_surface_variant), account, ui_col(g_pal.on_surface_variant), h, false);
    return total;
}

static void demo_actionbar(ImVec2 size) {
    AbState st = {};
    st.remote = "origin";
    st.chips = demo_chips;
    if (!s_no_repo) {
        st.ahead = 3;
        for (u32 i = 0; i < AB_COUNT; ++i) st.enabled[i] = true;
        st.enabled[AB_PULL] = st.enabled[AB_FORCE_PUSH] = st.enabled[AB_CANCEL] = false;
    }
    if (actionbar_draw(&st, size) != AB_NONE) app_todo("Toolbar commands in the demo");
}

static void demo_statusbar(ImVec2 size) {
    SbState st = {};
    st.path = demo_repo_path();
    st.branch = "feature/diff-view";
    st.upstream = "origin/feature/diff-view";
    st.has_ab = true;
    st.ahead = 3;
    st.fetched = "fetched 5 minutes ago";
    st.op = "";
    st.task = "Fetching upstream: Receiving objects 63% (630/1000)";
    st.task_fraction = 0.63f;
    st.task_more = 1;
    st.git = "git 2.56.1";
    st.gh = "gh: octocat@github.com";
    statusbar_draw(&st, size);
}

namespace {
struct DemoRow {
    const char* label;
    const char* detail;
    const char* badge;
    u8 depth;
    bool current, group, dim, warn;
};
}  // namespace

static const DemoRow s_nav_branches[] = {
    { "main", "2h", nullptr, 0, false, false, false, false },
    { "feature/diff-view", "now", "\xE2\x86\x91" "3", 0, true, false, false, false },
    { "fix/crlf-markers", "3h", nullptr, 0, false, false, false, false },
    { "experiment/word-diff", "2d", "local", 0, false, false, false, false },
    { "release/0.1", "3w", "gone", 0, false, false, false, true },
    { "docs/readme-shots", "4d", "worktree", 0, false, false, false, false },
};
static const DemoRow s_nav_remotes[] = {
    { "origin", "github.com", nullptr, 0, false, true, false, false },
    { "main", "2h", nullptr, 1, false, false, true, false },
    { "feature/diff-view", "1d", nullptr, 1, false, false, true, false },
    { "fix/crlf-markers", "3h", nullptr, 1, false, false, true, false },
    { "dependabot/imgui-1.93", "5d", nullptr, 1, false, false, false, false },
    { "upstream", "github.com", nullptr, 0, false, true, false, false },
    { "main", "1h", nullptr, 1, false, false, false, false },
    { "next", "6d", nullptr, 1, false, false, false, false },
};
static const DemoRow s_nav_tags[] = {
    { "v0.3.0", "1w", nullptr, 0, false, false, false, false },
    { "v0.2.1", "3w", nullptr, 0, false, false, false, false },
    { "v0.2.0", "2mo", nullptr, 0, false, false, false, false },
    { "v0.1.0", "5mo", nullptr, 0, false, false, false, false },
};
static const DemoRow s_nav_stashes[] = {
    { "Changes left on main", "2h", nullptr, 0, false, false, false, false },
    { "WIP on fix/crlf-markers: normalize endings", "1d", nullptr, 0, false, false, false, false },
    { "spike: image diff zoom", "3w", nullptr, 0, false, false, false, false },
};
static const DemoRow s_nav_worktrees[] = {
    { "lw-gh-gui", "feature/diff-view", "main", 0, true, false, false, false },
    { "lw-gh-gui-docs-readme-shots", "docs/readme-shots", nullptr, 0, false, false, false, false },
    { "lw-gh-gui-spike", "detached 3f2a9c1", "missing", 0, false, false, true, true },
};
static i32 s_demo_stash = -1;

static void demo_row(const DemoRow* rows, u32 i, u8 icon, NavItem* o) {
    const DemoRow& r = rows[i];
    o->label = r.label, o->detail = r.detail, o->badge = r.badge, o->depth = r.depth;
    o->current = r.current, o->group = r.group, o->dim = r.dim;
    const bool dim_badge = r.badge && (!strcmp(r.badge, "local") || !strcmp(r.badge, "worktree") || !strcmp(r.badge, "main"));
    o->tone = r.warn ? NAV_TONE_WARN : dim_badge ? NAV_TONE_DIM : NAV_TONE_ACCENT;
    o->icon = r.group ? ICONX_REMOTE : icon;
    static char key[64];
    if (rows == s_nav_remotes && r.depth) {            // "origin/main": the group above
        u32 g = i;
        while (g && rows[g].depth) --g;
        snprintf(key, sizeof(key), "%s/%s", rows[g].label, r.label);
        o->key = key;
    }
}
static void demo_repo_item(u32 i, NavItem* o, bool) {
    o->label = s_repos[i].name;
    o->detail = s_repos[i].detail;
    o->icon = ICON_REPO;
    o->current = i == 0 && !s_no_repo;
}
static void demo_branch_item(u32 i, NavItem* o, bool) { demo_row(s_nav_branches, i, ICON_BRANCH, o); }
static void demo_remote_item(u32 i, NavItem* o, bool) { demo_row(s_nav_remotes, i, ICON_BRANCH, o); }
static void demo_tag_item(u32 i, NavItem* o, bool) { demo_row(s_nav_tags, i, ICONX_TAG, o); }
static void demo_stash_item(u32 i, NavItem* o, bool) { demo_row(s_nav_stashes, i, ICONX_STASH, o); }
static void demo_worktree_item(u32 i, NavItem* o, bool) { demo_row(s_nav_worktrees, i, ICON_FOLDER, o); }
static void demo_stash_click(u32 i) { s_demo_stash = (i32)i; }
static void demo_todo(u32) { app_todo("This action in the demo"); }
// The real menus' items (nothing runs in the demo).
static void demo_menu_items(const char* title, const char* const* items, u32 n) {
    ImGui::TextDisabled("%s", title);
    ImGui::Separator();
    for (u32 i = 0; i < n; ++i) {
        if (!items[i][0]) ImGui::Separator();
        else if (ImGui::MenuItem(items[i])) app_todo("This action in the demo");
    }
}
static void demo_branch_menu(u32 i) {
    static const char* const items[] = { "Switch to this branch", "New branch from here...", "", "Merge into feature/diff-view...",
                                         "Squash and merge into feature/diff-view...", "Rebase feature/diff-view onto this...",
                                         "Compare with feature/diff-view", "", "Push", "Rename...", "Delete...", "", "Copy branch name" };
    demo_menu_items(s_nav_branches[i].label, items, ARRAY_COUNT(items));
}
static void demo_menu(u32) {
    static const char* const items[] = { "Show", "Apply", "Pop (apply and drop)", "Drop...", "", "Copy" };
    demo_menu_items("Demo", items, ARRAY_COUNT(items));
}
static void demo_add() { app_todo("Adding in the demo"); }

static NavSectionDesc s_demo_nav[NAV_SECTION_COUNT] = {
    { "REPOSITORIES", ARRAY_COUNT(s_repos), demo_repo_item, nullptr, demo_todo, demo_menu, "Add a repository", demo_add, nullptr, false, -1 },
    { "BRANCHES", ARRAY_COUNT(s_nav_branches), demo_branch_item, nullptr, demo_todo, demo_branch_menu, "New branch", demo_add, nullptr, false, -1 },
    { "REMOTES", ARRAY_COUNT(s_nav_remotes), demo_remote_item, nullptr, demo_todo, demo_menu, "Edit remotes", demo_add, nullptr, false, -1 },
    { "TAGS", ARRAY_COUNT(s_nav_tags), demo_tag_item, nullptr, nullptr, demo_menu, nullptr, nullptr, nullptr, false, -1 },
    { "STASHES", ARRAY_COUNT(s_nav_stashes), demo_stash_item, demo_stash_click, demo_stash_click, demo_menu, "Stash all changes", demo_add, nullptr,
      false, -1 },
    { "WORKTREES", ARRAY_COUNT(s_nav_worktrees), demo_worktree_item, nullptr, demo_todo, demo_menu, "New worktree", demo_add, nullptr, false, -1 },
};

static void demo_nav() {
    s_demo_nav[NAV_STASHES].selected = s_demo_stash;
    nav_draw("##demo_nav", s_demo_nav, s_no_repo ? 1 : NAV_SECTION_COUNT);
}

static void demo_banners() {
    if (s_no_repo || s_banner_closed) return;
    static const char* const actions[] = { "Restore", "Discard" };
    const i32 r = ui_banner("##stash", BANNER_INFO, "You have stashed changes on feature/diff-view from 2 hours ago.", actions, 2, true);
    if (r == BANNER_CLOSE) s_banner_closed = true;
}

static void file_get(void*, u32 i, FileListItem* out) {
    const DemoFile& f = s_files[i];
    out->path = f.path;
    out->old_path = f.old_path;
    out->badge = f.badge;
    out->check = i == SAMPLE_ROW ? sel_state(&s_sample, &s_sel_sample) : f.check;
}

static void file_menu(void*, u32 i) {
    ImGui::TextDisabled("%s", s_files[i].path);
    ImGui::Separator();
    ImGui::MenuItem("Discard changes...");
    ImGui::MenuItem("Ignore file (add to .gitignore)");
    ImGui::Separator();
    ImGui::MenuItem("Copy file path");
    ImGui::MenuItem("Show in Explorer");
    ImGui::MenuItem("Open in editor");
}

static u8 header_check() {
    u32 on = 0, any = 0;
    for (u32 i = 0; i < ARRAY_COUNT(s_files); ++i) {
        FileListItem it;
        file_get(nullptr, i, &it);
        on += it.check == CHECK_ON;
        any += it.check != CHECK_OFF;
    }
    return any == 0 ? CHECK_OFF : on == ARRAY_COUNT(s_files) ? CHECK_ON : CHECK_MIXED;
}

static void set_check(u32 i, bool on) {
    if (i == SAMPLE_ROW) sel_all(&s_sample, &s_sel_sample, on);
    else s_files[i].check = on ? CHECK_ON : CHECK_OFF;
}

static u32 demo_changes_count() { return ARRAY_COUNT(s_files); }

static void demo_changes_sidebar() {
    const FileListDesc d = { ARRAY_COUNT(s_files), file_get, file_menu, nullptr, true, true, header_check(), "No local changes" };
    const FileListResult r = file_list_draw("##demo_changes", &d, &s_list, ImGui::GetContentRegionAvail());
    if (r.toggled >= 0) {
        FileListItem it;
        file_get(nullptr, (u32)r.toggled, &it);
        set_check((u32)r.toggled, it.check != CHECK_ON);
    }
    if (r.header_toggled) {
        const bool on = header_check() != CHECK_ON;
        for (u32 i = 0; i < ARRAY_COUNT(s_files); ++i) set_check(i, on);
    }
    if (r.selection_changed) diff_view_reset(&s_dv);
}

static f32 demo_commit_box_height() { return ui_commit_message_height(); }

static void demo_commit_box() {
    u32 n = 0;
    for (u32 i = 0; i < ARRAY_COUNT(s_files); ++i) {
        FileListItem it;
        file_get(nullptr, i, &it);
        n += it.check != CHECK_OFF;
    }
    CommitMsgOpts o = {};
    o.branch = "feature/diff-view";
    o.file_count = n;
    o.can_commit = n > 0;
    o.focus_summary = g_app.focus_summary;
    g_app.focus_summary = false;
    if (ui_commit_message(&s_msg, &o)) app_todo("Committing in the demo");
}

static void show_anyway(void*) { app_todo("Showing a too-large diff"); }

static void demo_changes_content() {
    if (s_list.selected < 0) {
        ui_empty_state(ICON_FILE, "No file selected", nullptr, nullptr, 0);
        return;
    }
    const DemoFile& df = s_files[s_list.selected];
    const DiffFile* f = &s_sample;
    Vec<u8>* sel = &s_sel_sample;
    if (df.diff == DEMO_BINARY) f = &s_binary;
    else if (df.diff == DEMO_LARGE) f = &s_large;
    else if (df.diff == DEMO_HUGE) {
        if (!s_huge.lines.count) build_huge();
        f = &s_huge;
        sel = &s_sel_huge;
    }
    diff_view_header(df.path, df.old_path, df.badge, f->added, f->removed);
    DiffViewOpts o = {};
    o.file = f;
    o.split = g_settings.diff_split;
    o.selectable = df.badge != BADGE_IGNORED;
    o.sel = { sel_is, sel_set, sel_hunk, sel };
    o.show_anyway = show_anyway;
    diff_view_draw("##demo_diff", &o, &s_dv, ImGui::GetContentRegionAvail());
}

static void confirm_body(void*) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted("Are you sure you want to discard all changes to src/app/diff_view.cpp?");
    ImGui::Dummy(ImVec2(0.0f, ui_px(4)));
    ImGui::TextColored(g_pal.on_surface_variant, "Changes can be restored from the Recycle Bin.");
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, ui_px(6)));
    static bool dont_ask;
    ImGui::Checkbox("Do not show this message again", &dont_ask);
}

static void demo_dialogs() {
    static const char* const buttons[] = { "Cancel", "Discard changes" };
    UiModal m = { "Confirm discard changes", 480.0f, confirm_body, nullptr, buttons, 2, 1, 0, true, true };
    ui_modal("##confirm", &s_confirm_open, &m);
}

static bool demo_false() { return false; }
static void demo_nothing() {}

const ViewTable g_demo_views = {
    demo_actionbar, demo_nav, demo_statusbar, demo_banners, repo_welcome_view, demo_false, demo_nothing, demo_changes_count,
    demo_changes_sidebar, demo_commit_box_height, demo_commit_box, demo_false, demo_nothing, demo_changes_content, demo_false,
    demo_nothing, demo_nothing, history_sidebar, history_content, demo_false, demo_nothing, demo_nothing, demo_dialogs,
};

// ---- setup ----------------------------------------------------------------------------------------------------

void demo_init(const char* dialog) {
    build_sample();
    s_binary = {};
    s_binary.path = put_text(&s_binary, "assets/logo.png", 15);
    s_binary.status = DFS_ADDED;
    s_binary.binary = true;
    s_large = {};
    s_large.path = put_text(&s_large, "data/huge-fixture.json", 22);
    s_large.too_large = true;
    snprintf(s_msg.summary, sizeof(s_msg.summary), "Add the split diff view with line selection");
    snprintf(s_msg.description, sizeof(s_msg.description), "Unified and side-by-side modes share one row table.\nCRLF and no-newline markers.");
    if (!dialog || !dialog[0]) return;
    if (!strcmp(dialog, "options")) options_open();
    else if (!strcmp(dialog, "error"))
        ui_error_show("Push failed",
                      "To https://github.com/octo-org/sandcat.git\n"
                      " ! [rejected]        feature/diff-view -> feature/diff-view (non-fast-forward)\n"
                      "error: failed to push some refs to 'https://github.com/octo-org/sandcat.git'\n"
                      "hint: Updates were rejected because the tip of your current branch is behind\n"
                      "hint: its remote counterpart. If you want to integrate the remote changes,\n"
                      "hint: use 'git pull' before pushing again.\n"
                      "hint: See the 'Note about fast-forwards' in 'git push --help' for details.",
                      "git push origin feature/diff-view");
    else if (!strcmp(dialog, "confirm")) s_confirm_open = true;
    else if (!strcmp(dialog, "todo")) app_todo("Cloning a repository");
    else if (!strcmp(dialog, "shortcuts")) g_app.show_shortcuts = true;
    else if (!strcmp(dialog, "about")) g_app.show_about = true;
    else if (!strcmp(dialog, "repo-list")) nav_focus(NAV_REPOS);
    else if (!strcmp(dialog, "branch-list")) nav_focus(NAV_BRANCHES);
    else if (!strcmp(dialog, "history")) g_app.tab = TAB_HISTORY;
    else if (!strcmp(dialog, "welcome")) s_no_repo = true;
    else if (!strcmp(dialog, "checks")) s_checks_open = true;
    else if (!strcmp(dialog, "huge")) { s_list.selected = 19; s_list.scroll_to_selected = true; }
    else if (!strcmp(dialog, "binary")) { s_list.selected = 17; s_list.scroll_to_selected = true; }
    else if (!strcmp(dialog, "large")) { s_list.selected = 18; s_list.scroll_to_selected = true; }
}

void demo_free() {
    vec_free(&s_sample.hunks); vec_free(&s_sample.lines); vec_free(&s_sample.text);
    vec_free(&s_huge.hunks); vec_free(&s_huge.lines); vec_free(&s_huge.text);
    vec_free(&s_binary.text);
    vec_free(&s_large.text);
    vec_free(&s_sel_sample);
    vec_free(&s_sel_huge);
    gh_checks_free(&s_checks);
    diff_view_free(&s_dv);
}

bool demo_command(u8 cmd) {
    switch (cmd) {
        case CMD_REPO_LIST: nav_focus(NAV_REPOS); return true;
        case CMD_BRANCH_LIST: nav_focus(NAV_BRANCHES); return true;
        default: return false;
    }
}

const char* demo_repo_name() { return s_no_repo ? nullptr : "sandcat"; }
const char* demo_repo_path() { return s_no_repo ? nullptr : "C:\\demo\\sandcat"; }
