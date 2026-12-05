// Repository settings: remotes (origin / upstream URL), fork behaviour, ignored files (.gitignore as text), and a
// git identity for this repository only. Loaded and saved on tasks (app/toolbar_logic.h tb_settings_*).
#include "app/app.h"
#include "app/github_logic.h"
#include "app/modal.h"
#include "app/tasks.h"
#include "app/toolbar_ui.h"
#include "app/widgets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool s_open, s_loading, s_saving;
static u8 s_page;
static TbRepoSettings s_was;            // as loaded
static TbRepoSettings s_edit;           // the form (gitignore lives in s_ignore while editing)
static char s_ignore[64 * 1024];
static bool s_ignore_too_long;
static bool s_local_identity;
static char s_error[512];
static u32 s_token;
static UiRepoBind s_repo;               // the repository the form was loaded from

namespace {
struct SettingsLoadReq {
    u32 token;
    char repo[1024];
    TbRepoSettings s;
};
struct SettingsSaveReq {
    char repo[1024];
    TbRepoSettings was, want;
};
}  // namespace

static void load_work(TaskCtx* t) {
    SettingsLoadReq* r = (SettingsLoadReq*)t->user;
    t->ok = tb_settings_load(r->repo, &r->s, &t->err);
}

static void load_done(TaskCtx* t) {
    SettingsLoadReq* r = (SettingsLoadReq*)t->user;
    if (r->token == s_token) {
        s_loading = false;
        if (t->ok) {
            tb_settings_free(&s_was);
            s_was = r->s;
            r->s = {};
            tb_settings_free(&s_edit);
            s_edit = s_was;
            s_edit.gitignore = {};
            const char* ig = s_was.gitignore.count ? s_was.gitignore.data : "";
            s_ignore_too_long = strlen(ig) >= sizeof(s_ignore);
            snprintf(s_ignore, sizeof(s_ignore), "%s", ig);
            s_local_identity = s_was.name[0] || s_was.email[0];
            s_error[0] = 0;
        } else if (!task_was_cancelled(t)) {
            snprintf(s_error, sizeof(s_error), "%s", t->err.msg);
        }
    }
    tb_settings_free(&r->s);
    free(r);
}

void repo_settings_open(u8 page) {
    const char* path = repo_path();
    if (!path || repo_state() != REPO_READY) return;
    s_page = page < RSP_COUNT ? page : RSP_REMOTE;
    ui_repo_bind(&s_repo);
    s_open = true;
    s_loading = true;
    s_error[0] = 0;
    SettingsLoadReq* r = (SettingsLoadReq*)calloc(1, sizeof(SettingsLoadReq));
    if (!r) return;
    r->token = ++s_token;
    snprintf(r->repo, sizeof(r->repo), "%s", path);
    const TaskDesc d = { "Reading repository settings", "", TASK_READ, load_work, load_done, r };
    if (!task_start(&d)) {
        free(r);
        s_loading = false;
    }
}

static void save_work(TaskCtx* t) {
    SettingsSaveReq* r = (SettingsSaveReq*)t->user;
    t->ok = tb_settings_apply(r->repo, &r->was, &r->want, &t->err);
}

static void save_done(TaskCtx* t) {
    SettingsSaveReq* r = (SettingsSaveReq*)t->user;
    s_saving = false;
    if (t->ok) {
        s_open = false;
        if (repo_path() && !_stricmp(repo_path(), r->repo)) repo_set_fork_behavior(r->want.fork_behavior);
        toolbar_repo_meta_reload();
    } else if (!task_was_cancelled(t)) {
        ui_error_show("Saving the repository settings failed", t->err.msg, nullptr);
    }
    tb_settings_free(&r->was);
    tb_settings_free(&r->want);
    free(r);
}

static void copy_vec(Vec<char>* dst, const Vec<char>* src) {
    *dst = {};
    if (!src->count) return;
    vec_reserve(dst, src->count + 1);
    memcpy(dst->data, src->data, src->count + 1);
    dst->count = src->count;
}

static void save() {
    SettingsSaveReq* r = (SettingsSaveReq*)calloc(1, sizeof(SettingsSaveReq));
    if (!r || !repo_path()) {
        free(r);
        return;
    }
    snprintf(r->repo, sizeof(r->repo), "%s", repo_path());
    r->was = s_was;
    copy_vec(&r->was.gitignore, &s_was.gitignore);
    r->want = s_edit;
    r->want.gitignore = {};
    if (!s_local_identity) r->want.name[0] = r->want.email[0] = 0;
    if (s_ignore_too_long || s_was.gitignore_link) {
        copy_vec(&r->want.gitignore, &s_was.gitignore);     // not editable here: kept as it is
    } else {
        const u32 n = (u32)strlen(s_ignore);
        if (n) {
            vec_reserve(&r->want.gitignore, n + 1);
            memcpy(r->want.gitignore.data, s_ignore, n + 1);
            r->want.gitignore.count = n;
        }
    }
    const TaskDesc d = { "Saving repository settings", r->repo, TASK_WRITE, save_work, save_done, r };
    if (task_start(&d)) s_saving = true;
    else {
        tb_settings_free(&r->was);
        tb_settings_free(&r->want);
        free(r);
    }
}

// ---- pages ---------------------------------------------------------------------------------------------------------------

static void page_remote() {
    ui_form_label("Primary remote (origin)");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##origin", "https://github.com/owner/name.git", s_edit.origin_url, sizeof(s_edit.origin_url));
    if (!s_edit.origin_url[0] && s_was.has_origin) ui_form_note(BANNER_WARN, "Saving with an empty URL removes the \"origin\" remote.");
    ui_form_gap();
    ui_form_label("Upstream remote (upstream)");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##upstream", "Forks: the parent repository's URL (empty = none)", s_edit.upstream_url, sizeof(s_edit.upstream_url));
    ui_form_hint("For a fork, \"upstream\" points at the repository it was forked from, so its changes can be fetched and merged.");
    const RepoGitHub* gh = repo_github();
    if (gh->has_info && gh->info.fork && gh->info.has_parent && !s_edit.upstream_url[0]) {
        ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
        char label[400];
        snprintf(label, sizeof(label), "Use %s", gh->info.parent.full_name);
        if (ImGui::Button(label))
            ghl_parent_url(s_edit.origin_url, &gh->info.parent, s_edit.upstream_url, sizeof(s_edit.upstream_url));
    }
}

static void page_fork() {
    const RepoGitHub* gh = repo_github();
    if (gh->has_info && gh->info.fork && gh->info.has_parent) {
        char line[400];
        snprintf(line, sizeof(line), "This repository is a fork of %s. How are you planning to use it?", gh->info.parent.full_name);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(line);
        ImGui::PopTextWrapPos();
    } else {
        ui_form_hint("This only matters for forks of GitHub repositories (this one isn't known to be a fork).");
    }
    ui_form_gap();
    int b = s_edit.fork_behavior == TBF_SELF ? 1 : 0;
    if (ImGui::RadioButton("To contribute to the parent repository", b == 0)) b = 0;
    ImGui::Indent(ui_px(23));
    ui_form_hint("Pull requests and \"update from default branch\" use the parent (upstream).");
    ImGui::Unindent(ui_px(23));
    ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
    if (ImGui::RadioButton("For my own purposes", b == 1)) b = 1;
    ImGui::Indent(ui_px(23));
    ui_form_hint("Pull requests and comparisons use this fork (origin).");
    ImGui::Unindent(ui_px(23));
    s_edit.fork_behavior = b ? TBF_SELF : TBF_PARENT;
    if (s_was.fork_behavior == TBF_UNSET && !(gh->has_info && gh->info.fork)) s_edit.fork_behavior = s_was.fork_behavior;  // don't write it for non-forks
}

static void page_ignore() {
    if (s_was.gitignore_link) {
        // Never followed: a link checked out by the repository could point outside it (or at a network share).
        ui_form_note(BANNER_WARN, ".gitignore is a link (or a folder): edit it in your editor.");
        return;
    }
    if (s_ignore_too_long) {
        ui_form_note(BANNER_WARN, ".gitignore is larger than 64 KB: edit it in your editor.");
        return;
    }
    ui_form_hint("Patterns of files git should not track (.gitignore at the repository root). Already tracked files stay tracked.");
    ImGui::Dummy(ImVec2(0.0f, ui_px(2)));
    ImGui::PushFont(g_fonts.mono, theme_mono_size());
    ImGui::InputTextMultiline("##ignore", s_ignore, sizeof(s_ignore), ImVec2(-FLT_MIN, ImGui::GetContentRegionAvail().y), ImGuiInputTextFlags_AllowTabInput);
    ImGui::PopFont();
}

static void page_identity() {
    const RepoSnap* s = repo_snap();
    ImGui::Checkbox("Use a different name and email for this repository", &s_local_identity);
    ui_form_gap();
    if (!s_local_identity) {
        char line[1200];
        if (s && s->identity.name[0] && s->identity.email[0])
            snprintf(line, sizeof(line), "Commits use your git identity: %s <%s>.", s->identity.name, s->identity.email);
        else
            snprintf(line, sizeof(line), "Git doesn't know your name and email yet: set them here for this repository (or globally with git config --global).");
        ui_form_hint(line);
        return;
    }
    ui_form_label("Name");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##name", "Your Name", s_edit.name, sizeof(s_edit.name));
    ui_form_gap();
    ui_form_label("Email");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##email", "you@example.com", s_edit.email, sizeof(s_edit.email));
    ui_form_hint("Stored in this repository's .git/config (user.name / user.email). GitHub links commits to your account by this email.");
}

void repo_settings_draw() {
    ui_repo_keep(&s_repo, &s_open);
    if (!ui_modal_begin("##repo_settings", "Repository settings", &s_open, ui_px(640))) return;
    static const char* const pages[] = { "Remote", "Fork behavior", "Ignored files", "Git identity" };
    const f32 h = ui_px(270), nav_w = ui_px(130);
    ImGui::BeginChild("##nav", ImVec2(nav_w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 rh = theme_row_height() + ui_px(2);
    for (u32 i = 0; i < ARRAY_COUNT(pages); ++i) {
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::PushID((int)i);
        if (ImGui::InvisibleButton("##page", ImVec2(nav_w - ui_px(6), rh))) s_page = (u8)i;
        const bool hov = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = s_page == i;
        if (on || hov)
            dl->AddRectFilled(a, ImVec2(a.x + nav_w - ui_px(6), a.y + rh), ui_col(on ? g_pal.secondary_container : theme_mix(g_pal.card, g_pal.on_surface, 0.05f)), ui_px(3));
        if (on) dl->AddRectFilled(ImVec2(a.x, a.y + ui_px(4)), ImVec2(a.x + ui_px(2), a.y + rh - ui_px(4)), ui_col(g_pal.primary), ui_px(1));
        ImGui::PushFont(on ? g_fonts.medium : g_fonts.regular, 0.0f);
        dl->AddText(ImVec2(a.x + ui_px(8), floorf(a.y + (rh - ImGui::GetTextLineHeight()) * 0.5f)), ui_col(on ? g_pal.on_surface : g_pal.on_surface_variant), pages[i]);
        ImGui::PopFont();
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, ui_px(10));
    ImGui::BeginChild("##page", ImVec2(0.0f, h));
    if (s_loading) {
        ui_spinner(ImGui::GetTextLineHeight());
        ImGui::SameLine();
        ImGui::TextUnformatted("Loading...");
    } else if (s_error[0]) {
        ui_form_note(BANNER_ERROR, s_error);
    } else {
        if (s_saving) ImGui::BeginDisabled();
        switch (s_page) {
            case RSP_REMOTE: page_remote(); break;
            case RSP_FORK: page_fork(); break;
            case RSP_IGNORE: page_ignore(); break;
            default: page_identity(); break;
        }
        if (s_saving) ImGui::EndDisabled();
    }
    ImGui::EndChild();
    static const char* const buttons[] = { "Cancel", "Save" };
    const bool can = !s_loading && !s_saving && !s_error[0];
    if (ui_modal_buttons(buttons, 2, 1, 0, can, false, 1u << 1) == 1 && can) save();
    ui_modal_end();
}
