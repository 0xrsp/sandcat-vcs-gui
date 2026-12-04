#include "git/config.h"
#include <stdio.h>
#include <string.h>

bool git_config_key_valid(const char* key) {
    if (!key || !key[0] || key[0] == '-' || key[0] == '.') return false;
    const char* dot = strchr(key, '.');
    if (!dot || !dot[1]) return false;
    const char* last = strrchr(key, '.');
    if (!last[1]) return false;
    for (const char* p = key; *p; ++p)
        if ((u8)*p < 0x20 || *p == 0x7f) return false;
    return true;
}

static const char* scope_flag(u8 scope) {
    switch (scope) {
    case GIT_CONFIG_LOCAL: return "--local";
    case GIT_CONFIG_GLOBAL: return "--global";
    default: return nullptr;
    }
}

bool git_config_get(const char* repo, u8 scope, const char* key, char* out, u32 cap, bool* found, Err* err) {
    *found = false;
    if (cap) out[0] = 0;
    if (!git_config_key_valid(key)) {
        err_set(err, "invalid config key '%s'", key ? key : "");
        return false;
    }
    const char* args[5] = { "config" };
    u32 n = 1;
    if (const char* f = scope_flag(scope)) args[n++] = f;
    args[n++] = "-z";
    args[n++] = "--get";
    args[n++] = key;
    ProcResult r;
    if (!git_simple(repo, args, n, &r)) {
        const bool unset = r.started && r.exit_code == 1 && !r.cancelled;
        if (!unset) git_err(err, &r);
        proc_result_free(&r);
        return unset;
    }
    u32 len = 0;
    while (len < r.out.count && r.out.data[len]) ++len;
    if (len >= cap) {
        err_set(err, "value of %s is too long (%u bytes)", key, len);
        proc_result_free(&r);
        return false;
    }
    memcpy(out, r.out.data, len);
    out[len] = 0;
    *found = true;
    proc_result_free(&r);
    return true;
}

bool git_config_set(const char* repo, u8 scope, const char* key, const char* value, Err* err) {
    if (!git_config_key_valid(key)) {
        err_set(err, "invalid config key '%s'", key ? key : "");
        return false;
    }
    if (scope == GIT_CONFIG_EFFECTIVE) scope = GIT_CONFIG_LOCAL;
    const char* args[] = { "config", scope_flag(scope), key, value ? value : "" };
    ProcResult r;
    const bool ok = git_simple(repo, args, ARRAY_COUNT(args), &r);
    if (!ok) git_err(err, &r);
    proc_result_free(&r);
    return ok;
}

bool git_config_unset(const char* repo, u8 scope, const char* key, Err* err) {
    if (!git_config_key_valid(key)) {
        err_set(err, "invalid config key '%s'", key ? key : "");
        return false;
    }
    if (scope == GIT_CONFIG_EFFECTIVE) scope = GIT_CONFIG_LOCAL;
    const char* args[] = { "config", scope_flag(scope), "--unset-all", key };
    ProcResult r;
    bool ok = git_simple(repo, args, ARRAY_COUNT(args), &r);
    if (!ok && r.started && r.exit_code == 5 && !r.cancelled) ok = true;    // was not set
    if (!ok) git_err(err, &r);
    proc_result_free(&r);
    return ok;
}

void git_identity_parse(const char* data, u32 len, GitIdentity* out) {
    *out = {};
    u32 i = 0;
    while (i < len) {
        const u32 b = i;
        while (i < len && data[i]) ++i;
        const char* rec = data + b;
        const u32 rl = i - b;
        ++i;
        u32 nl = 0;
        while (nl < rl && rec[nl] != '\n') ++nl;
        char* dst = nullptr;
        if (nl == 9 && !memcmp(rec, "user.name", 9)) dst = out->name;
        else if (nl == 10 && !memcmp(rec, "user.email", 10)) dst = out->email;
        if (!dst) continue;
        const u32 vl = nl < rl ? rl - nl - 1 : 0;
        const u32 take = vl < sizeof(out->name) - 1 ? vl : (u32)sizeof(out->name) - 1;
        memcpy(dst, rec + nl + 1, take);
        dst[take] = 0;
    }
}

bool git_identity(const char* repo, GitIdentity* out, Err* err) {
    *out = {};
    const char* args[] = { "config", "-z", "--get-regexp", "^user\\.(name|email)$" };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        const bool unset = r.started && r.exit_code == 1 && !r.cancelled;
        if (!unset) git_err(err, &r);
        proc_result_free(&r);
        return unset;
    }
    git_identity_parse(r.out.data, r.out.count, out);
    proc_result_free(&r);
    return true;
}

// ---- remotes ----

u32 git_remotes_find(const GitRemotes* r, const char* name) {
    for (u32 i = 0; i < r->remotes.count; ++i)
        if (!strcmp(git_remotes_str(r, r->remotes.data[i].name), name)) return i;
    return ~0u;
}

bool git_remotes_parse(const char* data, u32 len, GitRemotes* out, Err* err) {
    git_text_add(&out->text, "", 0);
    u32 bad = 0, i = 0;
    while (i < len) {
        const u32 b = i;
        while (i < len && data[i] != '\n') ++i;
        const char* line = data + b;
        u32 ll = i - b;
        ++i;
        if (ll && line[ll - 1] == '\r') --ll;
        if (!ll) continue;
        u32 tab = 0;
        while (tab < ll && line[tab] != '\t') ++tab;
        if (!tab || tab >= ll) { ++bad; continue; }
        // url is followed by " (fetch)" / " (push)", possibly then " [filter]" (partial clones)
        const char* url = line + tab + 1;
        const u32 rest = ll - tab - 1;
        u32 kind_at = ~0u;
        bool push = false;
        for (u32 k = 0; k + 7 <= rest; ++k) {
            if (k + 8 <= rest && !memcmp(url + k, " (fetch)", 8)) { kind_at = k; push = false; }
            else if (!memcmp(url + k, " (push)", 7)) { kind_at = k; push = true; }
        }
        if (kind_at == ~0u || !kind_at) { ++bad; continue; }
        char name[512];
        if (tab >= sizeof(name)) { ++bad; continue; }
        memcpy(name, line, tab);
        name[tab] = 0;
        u32 idx = git_remotes_find(out, name);
        if (idx == ~0u) {
            GitRemote rem = {};
            rem.name = git_text_add(&out->text, name, tab);
            if (!vec_push(&out->remotes, rem)) {
                err_set(err, "out of memory");
                return false;
            }
            idx = out->remotes.count - 1;
        }
        GitRemote* rem = &out->remotes.data[idx];
        u32* slot = push ? &rem->push_url : &rem->fetch_url;
        if (!*slot) *slot = git_text_add(&out->text, url, kind_at);
    }
    for (u32 k = 0; k < out->remotes.count; ++k) {
        GitRemote* rem = &out->remotes.data[k];
        if (!rem->push_url) rem->push_url = rem->fetch_url;
        if (!rem->fetch_url) rem->fetch_url = rem->push_url;
    }
    if (bad) {
        err_set(err, "git remote -v: %u malformed line%s", bad, bad == 1 ? "" : "s");
        return false;
    }
    return true;
}

bool git_remotes(const char* repo, GitRemotes* out, Err* err) {
    *out = {};
    const char* args[] = { "remote", "-v" };
    ProcResult r;
    if (!git_simple(repo, args, ARRAY_COUNT(args), &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    const bool ok = git_remotes_parse(r.out.data, r.out.count, out, err);
    proc_result_free(&r);
    return ok;
}

void git_remotes_free(GitRemotes* r) {
    vec_free(&r->remotes);
    vec_free(&r->text);
}
