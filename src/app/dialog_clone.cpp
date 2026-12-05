// Clone dialog: "GitHub.com" (the signed-in user's repositories through gh, filterable, grouped by owner; a host
// selector when gh is also signed in to GitHub Enterprise hosts) or "URL"
// (any URL / path, or owner/name), the destination folder, progress with cancel. A clone of a GitHub fork gets an
// "upstream" remote for its parent and asks how the fork will be used.
#include "app/app.h"
#include "app/filter_list.h"
#include "app/github_logic.h"
#include "app/modal.h"
#include "app/settings.h"
#include "app/shell_quote.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/widgets.h"
#include "core/file.h"
#include "gh/gh.h"
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool s_open;
static u8 s_tab;
static char s_url[2048];                // URL tab input
static char s_dest[1024];
static bool s_dest_edited;              // the user typed / chose a destination: don't follow the URL anymore
static char s_dest_for[2048];           // the URL the default destination was made for
static FilterListState s_fl;

// GitHub list (loaded once per dialog open and host; kept until reopened). s_host: github.com or an Enterprise host gh
// is signed in to (the host selector only shows with more than one).
static char s_host[256] = "github.com";
static char s_list_host[256];           // host of s_list / the load in flight
static GhRepoList s_list;
static bool s_list_loaded, s_list_loading;
static char s_list_error[512];
static i32 s_pick = -1;                 // index into s_list.repos
static Vec<u32> s_order;                // rows: repo indices sorted by owner (the user first) then name
static Vec<u8> s_section_of;
static const char* s_sections[64];
static u32 s_section_count;

static u32 s_task;
static char s_task_dest[1024];
static bool s_dev_autostart;            // --open clone-run:<url>: press Clone as soon as the form is valid

// ---- GitHub list -------------------------------------------------------------------------------------------------------

namespace {
struct CloneListReq {
    char host[256];
    GhRepoList list;
};
struct CloneTask {
    TbCloneReq req;
    GhlCloneFork fork;
    GitOpResult res;
};
}  // namespace

static const char* signed_in_login(const char* host) {
    const GhAuthStatus* a = repo_gh_auth();
    const GhAccount* acc = a ? gh_auth_active(a, host) : nullptr;
    return acc ? gh_auth_str(a, acc->login) : nullptr;
}

static void list_work(TaskCtx* t) {
    CloneListReq* r = (CloneListReq*)t->user;
    t->ok = gh_repos_list(r->host, 0, &t->cancel, &r->list, &t->err);
}

static void build_order() {
    const char* me = signed_in_login(s_list_host);
    s_order.count = 0;
    s_section_of.count = 0;
    for (u32 i = 0; i < s_list.repos.count; ++i) vec_push(&s_order, i);
    auto owner = [](u32 i) { return gh_repo_str(&s_list, s_list.repos.data[i].owner); };
    auto less = [&](u32 a, u32 b) {
        const char *oa = owner(a), *ob = owner(b);
        const bool ma = me && !_stricmp(oa, me), mb = me && !_stricmp(ob, me);
        if (ma != mb) return ma;
        const int c = _stricmp(oa, ob);
        if (c) return c < 0;
        return _stricmp(gh_repo_str(&s_list, s_list.repos.data[a].name), gh_repo_str(&s_list, s_list.repos.data[b].name)) < 0;
    };
    for (u32 i = 1; i < s_order.count; ++i) {
        const u32 v = s_order.data[i];
        u32 j = i;
        while (j && less(v, s_order.data[j - 1])) {
            s_order.data[j] = s_order.data[j - 1];
            --j;
        }
        s_order.data[j] = v;
    }
    s_section_count = 0;
    const char* cur = nullptr;
    for (u32 r = 0; r < s_order.count; ++r) {
        const char* o = owner(s_order.data[r]);
        if (!cur || _stricmp(cur, o)) {
            cur = o;
            if (s_section_count < ARRAY_COUNT(s_sections)) s_sections[s_section_count++] = o;
        }
        vec_push(&s_section_of, (u8)(s_section_count - 1));
    }
}

static void list_done(TaskCtx* t) {
    CloneListReq* r = (CloneListReq*)t->user;
    s_list_loading = false;
    if (_stricmp(r->host, s_host) != 0) {       // the host changed meanwhile: load the new one's list
        gh_repo_list_free(&r->list);
        free(r);
        return;
    }
    if (t->ok) {
        gh_repo_list_free(&s_list);
        s_list = r->list;
        r->list = {};
        s_list_loaded = true;
        s_list_error[0] = 0;
        build_order();
    } else if (!task_was_cancelled(t)) {
        snprintf(s_list_error, sizeof(s_list_error), "%s", t->err.msg);
    }
    gh_repo_list_free(&r->list);
    free(r);
}

static void list_load() {
    if (s_list_loading || !g_gh.ok) return;
    CloneListReq* r = (CloneListReq*)calloc(1, sizeof(CloneListReq));
    if (!r) return;
    snprintf(r->host, sizeof(r->host), "%s", s_host);
    snprintf(s_list_host, sizeof(s_list_host), "%s", s_host);
    const TaskDesc d = { "Loading your GitHub repositories", "", TASK_READ, list_work, list_done, r };
    if (task_start(&d)) s_list_loading = true;
    else free(r);
}

static void list_item(void*, u32 row, FilterListItem* out) {
    const GhRepo& r = s_list.repos.data[s_order.data[row]];
    static char detail[64];
    detail[0] = 0;
    u32 n = 0;
    if (r.is_private) n += (u32)snprintf(detail + n, sizeof(detail) - n, "private");
    if (r.fork) n += (u32)snprintf(detail + n, sizeof(detail) - n, "%sfork", n ? " \xC2\xB7 " : "");
    if (r.archived) n += (u32)snprintf(detail + n, sizeof(detail) - n, "%sarchived", n ? " \xC2\xB7 " : "");
    out->label = gh_repo_str(&s_list, r.name);
    out->detail = detail;
    out->section = s_section_of.data[row];
    out->icon = ICON_REPO;
    out->current = (i32)s_order.data[row] == s_pick;
}

// ---- destination -------------------------------------------------------------------------------------------------------

// "" when the destination is usable (missing, or an empty folder), else why not.
static const char* dest_problem(const char* dest) {
    static char cached_for[1024], why[200];
    if (!strcmp(cached_for, dest)) return why;
    snprintf(cached_for, sizeof(cached_for), "%s", dest);
    why[0] = 0;
    wchar_t w[1100];
    if (!dest[0] || !wide_from_utf8(w, ARRAY_COUNT(w) - 3, dest)) {
        snprintf(why, sizeof(why), "Choose where to put the repository.");
        return why;
    }
    const DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES) return why;
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) {
        snprintf(why, sizeof(why), "A file with this name already exists.");
        return why;
    }
    wcscat_s(w, L"\\*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    if (h == INVALID_HANDLE_VALUE) return why;
    bool empty = true;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) empty = false;
    } while (empty && FindNextFileW(h, &fd));
    FindClose(h);
    if (!empty) snprintf(why, sizeof(why), "This folder already exists and isn't empty.");
    return why;
}

static void dest_follow(const char* url) {
    if (s_dest_edited || !strcmp(s_dest_for, url)) return;
    snprintf(s_dest_for, sizeof(s_dest_for), "%s", url);
    char u[2048], name[256];
    if (tb_clone_input(url, nullptr, u, sizeof(u), name, sizeof(name)) && name[0]) tb_path_join(g_settings.clone_dir, name, s_dest, sizeof(s_dest));
}

static void dest_picked(void*, const char* path) {
    if (!path) return;
    // A chosen parent folder gets the repository's name appended (as Desktop does).
    char u[2048], name[256];
    const char* url = s_tab == CLONE_TAB_URL ? s_url : s_pick >= 0 ? gh_repo_str(&s_list, s_list.repos.data[s_pick].clone_url) : "";
    if (tb_clone_input(url, nullptr, u, sizeof(u), name, sizeof(name)) && name[0]) tb_path_join(path, name, s_dest, sizeof(s_dest));
    else snprintf(s_dest, sizeof(s_dest), "%s", path);
    s_dest_edited = true;
}

// ---- clone task ----------------------------------------------------------------------------------------------------------

static void clone_work(TaskCtx* t) {
    CloneTask* c = (CloneTask*)t->user;
    t->ok = tb_clone(&c->req, &t->cancel, task_progress_fn, t, &c->res, &t->err);
    if (t->ok && !task_was_cancelled(t)) {
        task_progress(t, -1.0f, "Checking whether it is a fork");
        ghl_after_clone(c->req.dir, c->req.url, &c->req.net, &t->cancel, &c->fork);
    }
}

static void clone_done(TaskCtx* t) {
    CloneTask* c = (CloneTask*)t->user;
    if (s_task == t->id) s_task = 0;
    if (t->ok) {
        s_open = false;
        repo_select_path(c->req.dir);
        if (c->fork.fork) {
            fork_dialog_open(c->req.dir);      // repo_select_path stored the same (native) path: it opens before the next draw
            if (!c->fork.upstream_added && c->fork.error[0])
                ui_error_show("The \"upstream\" remote couldn't be added", c->fork.error, nullptr);
        }
    } else if (!task_was_cancelled(t) && c->res.fail != GF_CANCELLED) {
        char cmd[1536], url[1500];
        sh_quote_arg(c->req.url, url, sizeof(url));
        const bool has_cmd = url[0] && snprintf(cmd, sizeof(cmd), "git clone %s", url) < (int)sizeof(cmd);
        tbui_show_failure("Clone failed", c->res.fail, t->err.msg, c->req.url, has_cmd ? cmd : nullptr);
    }
    free(c);
}

static void clone_start(const char* url) {
    CloneTask* c = (CloneTask*)calloc(1, sizeof(CloneTask));
    if (!c) return;
    char name[256];
    tb_clone_input(url, nullptr, c->req.url, sizeof(c->req.url), name, sizeof(name));
    snprintf(c->req.dir, sizeof(c->req.dir), "%s", s_dest);
    tb_path_native(c->req.dir);
    tbui_net_for_url(c->req.url, &c->req.net);
    snprintf(s_task_dest, sizeof(s_task_dest), "%s", c->req.dir);
    char label[96];
    snprintf(label, sizeof(label), "Cloning %s", name);
    const TaskDesc d = { label, c->req.dir, TASK_WRITE, clone_work, clone_done, c };
    s_task = task_start(&d);
    if (!s_task) free(c);
}

// ---- dialog ---------------------------------------------------------------------------------------------------------------

void clone_dialog_open(u8 tab, const char* url) {
    s_open = true;
    s_tab = tab;
    snprintf(s_url, sizeof(s_url), "%s", url ? url : "");
    s_dest_edited = false;
    s_dest_for[0] = 1;      // force a default destination
    s_dest_for[1] = 0;
    s_dest[0] = 0;
    s_pick = -1;
    filter_list_reset(&s_fl);
    if (url && url[0]) s_tab = CLONE_TAB_URL;
}

static void github_tab(f32 list_h) {
    if (!g_gh.ok) {
        ui_form_note(BANNER_WARN, "The GitHub CLI (gh) isn't installed, so your GitHub repositories can't be listed. Use the URL tab, or "
                                  "install it from cli.github.com.");
        if (ImGui::Button("Download GitHub CLI")) app_open_url("https://cli.github.com/");
        return;
    }
    if (!repo_gh_auth()) {
        ui_spinner(ImGui::GetTextLineHeight());
        ImGui::SameLine();
        ImGui::TextUnformatted("Checking your GitHub sign-in...");
        ImGui::Dummy(ImVec2(0.0f, list_h - ImGui::GetFrameHeight()));
        return;
    }
    // Enterprise accounts: which host's repositories to list (only drawn with more than one host).
    const f32 y0 = ImGui::GetCursorPosY();
    if (github_host_combo("##clone_host", nullptr, s_host, sizeof(s_host))) clone_dialog_host(s_host);
    if (ImGui::GetCursorPosY() > y0) {
        list_h = fmaxf(list_h - (ImGui::GetCursorPosY() - y0), ui_px(80));
        ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
    }
    if (!signed_in_login(s_host)) {
        char text[400], button[300];
        snprintf(text, sizeof(text), "Sign in to %s with the GitHub CLI to see your repositories here. You can always clone by URL.", s_host);
        snprintf(button, sizeof(button), "Sign in to %s", s_host);
        ui_form_note(BANNER_INFO, text);
        ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
        if (ImGui::Button(button)) github_sign_in_open(s_host);
        return;
    }
    if (!s_list_loaded && !s_list_loading && !s_list_error[0]) list_load();
    if (s_list_error[0] && !s_list_loaded) {
        ui_form_note(BANNER_ERROR, s_list_error);
        if (ImGui::Button("Try again")) {
            s_list_error[0] = 0;
            list_load();
        }
        return;
    }
    if (!s_list_loaded) {
        ui_spinner(ImGui::GetTextLineHeight());
        ImGui::SameLine();
        ImGui::TextUnformatted("Loading your repositories...");
        ImGui::Dummy(ImVec2(0.0f, list_h - ImGui::GetFrameHeight()));
        return;
    }
    const f32 w = ImGui::GetContentRegionAvail().x;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const f32 rw = ImGui::GetFrameHeight();
    FilterListDesc d = { s_order.count, list_item, nullptr, s_sections, s_section_count, "Filter your repositories",
                         "No repositories match.", list_h - ImGui::GetFrameHeight() - ui_px(4) };
    d.filter_width = w - rw - ui_px(4);
    const i32 row = filter_list_draw("##gh_repos", &s_fl, &d, w);
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(a.x + w - rw, a.y));
    if (ImGui::InvisibleButton("##reload", ImVec2(rw, rw)) && !s_list_loading) list_load();
    const bool hov = ImGui::IsItemHovered();
    if (hov) theme_tooltip("Reload the list");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ui_col(hov ? g_pal.on_surface_variant : g_pal.outline), ImGui::GetStyle().FrameRounding);
    ui_icon(dl, ICON_SYNC, ImVec2(floorf(a.x + w - rw * 0.5f), floorf(a.y + rw * 0.5f)), ui_px(12), ui_col(g_pal.on_surface_variant));
    ImGui::SetCursorScreenPos(after);
    if (row >= 0 && (u32)row < s_order.count) {
        s_pick = (i32)s_order.data[row];
        dest_follow(gh_repo_str(&s_list, s_list.repos.data[s_pick].clone_url));
    }
}

void clone_dialog_draw() {
    if (!ui_modal_begin("##clone", "Clone a repository", &s_open, ui_px(560))) return;
    const bool running = s_task != 0;
    const char* const tabs[] = { _stricmp(s_host, "github.com") ? "GitHub Enterprise" : "GitHub.com", "URL" };
    u8 tab = s_tab;
    if (running) ImGui::BeginDisabled();
    if (ui_tabs("##clone_tabs", tabs, nullptr, 2, &tab)) s_tab = tab;
    ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
    // The list takes what the window leaves (the dialog's other rows need ~260 px at 100 %).
    const f32 list_h = fmaxf(ui_px(140), fminf(ui_px(280), ImGui::GetMainViewport()->WorkSize.y * 0.9f - ui_px(260)));
    const char* url = "";
    if (s_tab == CLONE_TAB_GITHUB) {
        github_tab(list_h);
        if (s_pick >= 0 && (u32)s_pick < s_list.repos.count) url = gh_repo_str(&s_list, s_list.repos.data[s_pick].clone_url);
    } else {
        ui_form_label("Repository URL or GitHub owner/name");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##url", "https://github.com/owner/name.git  or  owner/name", s_url, sizeof(s_url));
        ui_form_hint("Any URL git can clone from: https, ssh (git@host:owner/name.git) or a local path.");
        url = s_url;
    }
    char resolved[2048], name[256];
    const bool url_ok = url[0] && tb_clone_input(url, nullptr, resolved, sizeof(resolved), name, sizeof(name));
    if (url_ok) dest_follow(url);
    ui_form_gap();
    ui_form_label("Local path");
    char before[1024];
    snprintf(before, sizeof(before), "%s", s_dest);
    if (ui_path_field("##dest", "Folder for the clone", s_dest, sizeof(s_dest)))
        app_pick_folder("Clone into", g_settings.clone_dir, dest_picked, nullptr);
    if (strcmp(before, s_dest)) s_dest_edited = true;
    if (running) ImGui::EndDisabled();
    const char* problem = dest_problem(s_dest);
    if (!running && s_dest[0] && problem[0]) ui_form_note(BANNER_ERROR, problem);
    else if (url_ok && s_tab == CLONE_TAB_URL && strcmp(resolved, url)) {
        char line[2200];
        snprintf(line, sizeof(line), "Clones %s", resolved);
        ui_form_hint(line);
    }
    if (running) {
        ImGui::Dummy(ImVec2(0.0f, ui_px(3)));
        TaskInfo info = {};
        task_info(s_task, &info);
        const u8 r = ui_progress_button("##clone_progress", "Cloning", ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight() + ui_px(2)), true,
                                        info.fraction, info.text[0] ? info.text : info.label);
        if (r == PROGBTN_CANCEL) task_cancel(s_task);
    }
    const bool can = !running && url_ok && s_dest[0] && !problem[0];
    static const char* const buttons[] = { "Cancel", "Clone" };
    const i32 b = ui_modal_buttons(buttons, 2, 1, 0, can, false, 1u << 1);
    if (b == 0 && running) task_cancel(s_task);
    if ((b == 1 || s_dev_autostart) && can) {
        s_dev_autostart = false;
        clone_start(url);
    }
    ui_modal_end();
}

void clone_dialog_host(const char* host) {
    char h[256];
    snprintf(h, sizeof(h), "%s", host && host[0] ? host : "github.com");     // host may be s_host itself
    snprintf(s_host, sizeof(s_host), "%s", h);
    if (!_stricmp(h, s_list_host) && (s_list_loaded || s_list_loading)) return;
    gh_repo_list_free(&s_list);
    s_list_loaded = false;
    s_list_error[0] = 0;
    s_pick = -1;
    s_order.count = 0;
    s_section_of.count = 0;
    s_section_count = 0;
    filter_list_reset(&s_fl);
}

void clone_dev_run(const char* url) {
    clone_dialog_open(CLONE_TAB_URL, url);
    s_dev_autostart = true;
}
