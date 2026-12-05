#include "app/github_logic.h"
#include "gh/gh.h"
#include "git/config.h"
#include <stdio.h>
#include <string.h>

// ---- pull requests -------------------------------------------------------------------------------------------------

bool ghl_pr_target(const GhRemoteUrl* origin, const GhRepoInfo* info, u8 fork_behavior, GhlPrTarget* out) {
    *out = {};
    if (!origin || !origin->owner[0] || !origin->name[0]) return false;
    snprintf(out->host, sizeof(out->host), "%s", origin->host[0] ? origin->host : "github.com");
    snprintf(out->head_owner, sizeof(out->head_owner), "%s", info && info->repo.owner[0] ? info->repo.owner : origin->owner);
    if (info && info->fork && info->has_parent && fork_behavior == TBF_PARENT && info->parent.owner[0] && info->parent.name[0]) {
        out->to_parent = true;
        snprintf(out->base_owner, sizeof(out->base_owner), "%s", info->parent.owner);
        snprintf(out->name, sizeof(out->name), "%s", info->parent.name);
        snprintf(out->base_branch, sizeof(out->base_branch), "%s", info->parent.default_branch);
        return true;
    }
    snprintf(out->base_owner, sizeof(out->base_owner), "%s", info && info->repo.owner[0] ? info->repo.owner : origin->owner);
    snprintf(out->name, sizeof(out->name), "%s", info && info->repo.name[0] ? info->repo.name : origin->name);
    snprintf(out->base_branch, sizeof(out->base_branch), "%s", info ? info->repo.default_branch : "");
    return true;
}

bool ghl_pr_compare_url(const GhlPrTarget* t, const char* branch, char* out, u32 cap) {
    if (!branch || !branch[0]) return false;
    return gh_url_compare(t->host, t->base_owner, t->name, t->base_branch[0] ? t->base_branch : "main", t->head_owner, branch, out, cap);
}

// ---- publish ----------------------------------------------------------------------------------------------------------------

u32 ghl_hosts(const GhAuthStatus* s, char (*out)[256], u32 cap) {
    if (!cap) return 0;
    u32 n = 0;
    snprintf(out[n++], 256, "github.com");
    for (u32 i = 0; s && i < s->accounts.count && n < cap; ++i) {
        const char* h = gh_auth_str(s, s->accounts.data[i].host);
        if (!h[0] || strlen(h) >= 256) continue;
        bool seen = false;
        for (u32 k = 0; k < n && !seen; ++k) seen = !_stricmp(out[k], h);
        if (!seen) snprintf(out[n++], 256, "%s", h);
    }
    return n;
}

const char* ghl_repo_name_sanitize(const char* in, char* out, u32 cap) {
    if (!cap) return out;
    u32 n = 0;
    for (const char* p = in ? in : ""; *p && n + 1 < cap && n < 100; ++p) {
        const char c = *p;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (ok) out[n++] = c;
        else if (!n || out[n - 1] != '-') out[n++] = '-';
        if (!ok) while (p[1] && (unsigned char)p[1] >= 0x80 && (unsigned char)p[1] < 0xC0) ++p;    // one '-' per UTF-8 character
    }
    out[n] = 0;
    if (!strcmp(out, ".") || !strcmp(out, "..")) out[0] = 0;
    return out;
}

// ---- forks ----------------------------------------------------------------------------------------------------------------

const char* ghl_parent_url(const char* origin_url, const GhRepoRef* parent, char* out, u32 cap) {
    if (!cap) return "";
    out[0] = 0;
    GhRemoteUrl u;
    if (!gh_remote_url_parse(origin_url, &u)) return out;
    const bool ssh = u.kind == GH_URL_SSH || u.kind == GH_URL_SCP;
    const bool ok = ssh ? gh_url_ssh_clone(u.host, parent->owner, parent->name, out, cap)
                        : gh_url_https_clone(u.host, parent->owner, parent->name, out, cap);
    if (!ok) out[0] = 0;
    return out;
}

// ---- checks ---------------------------------------------------------------------------------------------------------------

bool ghl_checks_due(bool have_for_sha, u8 aggregate, bool loading, bool window_active, f64 now, f64 last, f64 interval) {
    if (loading) return false;
    if (!have_for_sha) return true;
    return aggregate == GH_OUT_PENDING && window_active && now - last >= interval;
}

const char* ghl_checks_summary(const GhChecks* c, char* buf, u32 cap) {
    const u32 total = c->checks.count;
    auto s = [](u32 n) { return n == 1 ? "" : "s"; };
    if (!total) snprintf(buf, cap, "No checks");
    else if (c->n_failure) snprintf(buf, cap, "%u of %u check%s failed", c->n_failure, total, s(total));
    else if (c->n_pending) snprintf(buf, cap, "%u of %u check%s running", c->n_pending, total, s(total));
    else if (c->n_success + c->n_neutral == total && c->n_success == total) snprintf(buf, cap, "All %u check%s passed", total, s(total));
    else snprintf(buf, cap, "%u of %u check%s passed", c->n_success, total, s(total));
    return buf;
}

const char* ghl_check_duration(const char* started_iso, const char* completed_iso, i64 now_unix, char* buf, u32 cap) {
    if (cap) buf[0] = 0;
    const i64 a = gh_parse_time(started_iso);
    if (!a) return buf;
    i64 b = gh_parse_time(completed_iso);
    if (!b) b = now_unix;
    i64 d = b - a;
    if (d < 0) d = 0;
    if (d < 60) snprintf(buf, cap, "%llds", (long long)d);
    else if (d < 3600) snprintf(buf, cap, "%lldm %llds", (long long)(d / 60), (long long)(d % 60));
    else snprintf(buf, cap, "%lldh %lldm", (long long)(d / 3600), (long long)(d % 3600 / 60));
    return buf;
}

const char* ghl_check_state_text(const GhCheck* c) {
    switch (c->conclusion) {
        case GH_CC_SUCCESS: return "Successful";
        case GH_CC_FAILURE: return "Failed";
        case GH_CC_NEUTRAL: return "Neutral";
        case GH_CC_CANCELLED: return "Cancelled";
        case GH_CC_SKIPPED: return "Skipped";
        case GH_CC_TIMED_OUT: return "Timed out";
        case GH_CC_ACTION_REQUIRED: return "Action required";
        case GH_CC_STALE: return "Stale";
        case GH_CC_STARTUP_FAILURE: return "Startup failure";
        case GH_CC_ERROR: return "Error";
        default: break;
    }
    switch (c->status) {
        case GH_CS_QUEUED: return "Queued";
        case GH_CS_IN_PROGRESS: return "In progress";
        case GH_CS_PENDING: return "Pending";
        case GH_CS_COMPLETED: return "Completed";
        default: return "Unknown";
    }
}

// ---- avatars ----------------------------------------------------------------------------------------------------------------

bool ghl_avatar_url(const char* login, u32 px, char* out, u32 cap) {
    if (cap) out[0] = 0;
    const u64 n = login ? strlen(login) : 0;
    if (!n || n > 39) return false;
    for (u64 i = 0; i < n; ++i) {
        const char ch = login[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-')) return false;
    }
    const int w = snprintf(out, cap, "https://avatars.githubusercontent.com/%s?s=%u", login, px);
    if (w < 0 || (u32)w >= cap) {
        if (cap) out[0] = 0;
        return false;
    }
    return true;
}

u8 ghl_image_kind(const u8* p, u64 n) {
    if (n >= 8 && !memcmp(p, "\x89PNG\r\n\x1A\n", 8)) return GHL_IMG_PNG;
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) return GHL_IMG_JPEG;
    if (n >= 6 && (!memcmp(p, "GIF87a", 6) || !memcmp(p, "GIF89a", 6))) return GHL_IMG_GIF;
    return GHL_IMG_NONE;
}

// ---- task bodies ----------------------------------------------------------------------------------------------------------

void ghl_after_clone(const char* dir, const char* url, const TbNet* net, std::atomic<bool>* cancel, GhlCloneFork* out) {
    *out = {};
    GhRemoteUrl u;
    if (!g_gh.ok || !gh_remote_url_parse(url, &u)) return;
    if (strcmp(u.host, "github.com")) {     // never query (or take an upstream URL from) a host gh doesn't know
        GhAuthStatus st = {};
        const bool known = gh_auth_status(u.host, cancel, &st, nullptr) && gh_auth_knows_host(&st, u.host);
        gh_auth_free(&st);
        if (!known) return;
    }
    GhRepoInfo info = {};
    Err e = {};
    if (!gh_repo_info(u.host, u.owner, u.name, cancel, &info, &e)) {
        snprintf(out->error, sizeof(out->error), "%s", e.msg);
        return;
    }
    out->checked = true;
    out->fork = info.fork && info.has_parent;
    if (!out->fork) return;
    snprintf(out->parent_full_name, sizeof(out->parent_full_name), "%s", info.parent.full_name);
    GitRemoteAuth auth;
    GitNetOpts opts;
    tb_net_opts(net, &auth, &opts, nullptr, nullptr, cancel);
    char purl[600];
    if (!ghl_parent_url(url, &info.parent, purl, sizeof(purl))[0]) {
        snprintf(out->error, sizeof(out->error), "GitHub didn't say where the parent repository is.");
        return;
    }
    out->upstream_added = tb_fork_add_upstream(dir, purl, true, &opts, &e);
    if (!out->upstream_added) snprintf(out->error, sizeof(out->error), "%s", e.msg);
}

bool ghl_publish(const GhlPublishReq* r, std::atomic<bool>* cancel, ProgressFn fn, void* user, GhRepoInfo* created,
                 GitOpResult* out, Err* err) {
    *out = {};
    if (!tb_publish_precheck(r->repo, r->replace_origin, err)) {
        out->fail = GF_EXISTS;
        return false;
    }
    if (fn) fn(user, -1.0f, "Creating the repository on GitHub");
    if (!gh_repo_create(r->host, r->org[0] ? r->org : nullptr, r->name, r->description, r->is_private, cancel, created, err)) {
        out->fail = GF_ERROR;
        return false;
    }
    GitRemoteAuth auth;
    GitNetOpts net;
    tb_net_opts(&r->net, &auth, &net, fn, user, cancel);
    const char* url = created->repo.clone_url[0] ? created->repo.clone_url : created->repo.ssh_url;
    if (!url[0]) {
        err_set(err, "GitHub created the repository but didn't return its URL.");
        out->fail = GF_ERROR;
        return false;
    }
    return tb_publish_remote(r->repo, url, r->replace_origin, r->branch, &net, out, err);
}
