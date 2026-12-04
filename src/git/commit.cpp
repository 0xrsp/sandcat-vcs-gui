#include "git/commit.h"
#include "core/file.h"
#include "git/diff.h"
#include "git/git.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

static const char k_identity_msg[] = "Git identity missing: set your name and email (user.name / user.email) before committing";

namespace {

void vput(Vec<char>* o, const char* s, u32 n) {
    if (!vec_reserve(o, o->count + n + 1)) return;
    if (n) memcpy(o->data + o->count, s, n);
    o->count += n;
    o->data[o->count] = 0;
}

void vputs(Vec<char>* o, const char* s) { vput(o, s, (u32)strlen(s)); }

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// "Token: value" with a token of letters, digits and '-'.
bool is_trailer_line(const char* b, const char* e) {
    const char* p = b;
    while (p < e && ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-')) ++p;
    return p > b && p + 1 < e && p[0] == ':' && p[1] == ' ';
}

bool has_line(const char* msg, u32 len, const char* line) {
    const u32 ll = (u32)strlen(line);
    for (u32 b = 0; b < len;) {
        u32 e = b;
        while (e < len && msg[e] != '\n') ++e;
        u32 le = e;
        while (le > b && is_space(msg[le - 1])) --le;
        if (le - b == ll && memcmp(msg + b, line, ll) == 0) return true;
        b = e + 1;
    }
    return false;
}

// stdout of a successful git run, trailing newlines trimmed, into out (cap bytes).
bool git_line(const char* repo, const char* const* args, u32 argc, char* out, u32 cap, Err* err) {
    ProcResult r;
    if (!git_simple(repo, args, argc, &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    u32 n = r.out.count;
    while (n && is_space(r.out.data[n - 1])) --n;
    if (n >= cap) n = cap - 1;
    memcpy(out, r.out.data, n);
    out[n] = 0;
    proc_result_free(&r);
    return true;
}

void env_utf8(const wchar_t* name, char* out, u32 cap) {
    wchar_t w[512];
    const DWORD n = GetEnvironmentVariableW(name, w, ARRAY_COUNT(w));
    out[0] = 0;
    if (n && n < ARRAY_COUNT(w)) utf8_from_wide(out, cap, w);
}

bool looks_like_identity_error(const char* msg) {
    return strstr(msg, "Please tell me who you are") || strstr(msg, "Author identity unknown") ||
           strstr(msg, "Committer identity unknown") || strstr(msg, "unable to auto-detect email address") ||
           strstr(msg, "empty ident name");
}

}  // namespace

bool git_identity_missing(const Err* err) {
    return err && (strstr(err->msg, k_identity_msg) || looks_like_identity_error(err->msg));
}

bool git_identity_check(const char* repo, GitIdentity* out, Err* err) {
    *out = {};
    char user_name[256] = {}, user_email[256] = {}, author_name[256] = {}, author_email[256] = {};
    const char* args[] = { "config", "-z", "--get-regexp", "^(user|author)\\.(name|email)$" };
    ProcResult r;
    git_simple(repo, args, ARRAY_COUNT(args), &r);     // exit 1 = no such keys
    if (!r.started || r.exit_code > 1) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    // -z: "key\nvalue\0" records
    for (u32 b = 0; r.out.data && b < r.out.count;) {
        const char* rec = r.out.data + b;
        const u32 len = (u32)strnlen(rec, r.out.count - b);
        const char* nl = (const char*)memchr(rec, '\n', len);
        if (nl) {
            const u32 kl = (u32)(nl - rec);
            const char* v = nl + 1;
            char* dst = nullptr;
            if (kl == 9 && !memcmp(rec, "user.name", 9)) dst = user_name;
            else if (kl == 10 && !memcmp(rec, "user.email", 10)) dst = user_email;
            else if (kl == 11 && !memcmp(rec, "author.name", 11)) dst = author_name;
            else if (kl == 12 && !memcmp(rec, "author.email", 12)) dst = author_email;
            if (dst) snprintf(dst, 256, "%.*s", (int)(len - kl - 1), v);   // last value wins
        }
        b += len + 1;
    }
    proc_result_free(&r);
    char env_name[256], env_email[256], env_mail[256];
    env_utf8(L"GIT_AUTHOR_NAME", env_name, sizeof(env_name));
    env_utf8(L"GIT_AUTHOR_EMAIL", env_email, sizeof(env_email));
    env_utf8(L"EMAIL", env_mail, sizeof(env_mail));
    const char* name = env_name[0] ? env_name : author_name[0] ? author_name : user_name;
    const char* email = env_email[0] ? env_email : author_email[0] ? author_email : user_email[0] ? user_email : env_mail;
    snprintf(out->name, sizeof(out->name), "%s", name);
    snprintf(out->email, sizeof(out->email), "%s", email);
    if (!out->name[0] || !out->email[0]) {
        err_set(err, "%s", k_identity_msg);
        return false;
    }
    return true;
}

void git_commit_message_build(const char* message, const char* const* coauthors, u32 count, Vec<char>* out) {
    out->count = 0;
    vput(out, "", 0);
    const char* msg = message ? message : "";
    u32 len = (u32)strlen(msg);
    while (len && is_space(msg[len - 1])) --len;
    vput(out, msg, len);
    bool any = false;
    for (u32 i = 0; i < count; ++i) {
        if (!coauthors[i] || !coauthors[i][0] || strchr(coauthors[i], '\n')) continue;
        char line[600];
        snprintf(line, sizeof(line), "Co-authored-by: %s", coauthors[i]);
        if (has_line(out->data, out->count, line)) continue;
        if (!any) {
            // Join an existing trailer block (last paragraph, not the summary) or start one after a blank line.
            u32 para = 0;
            bool found = false;
            for (u32 k = len; k >= 2 && !found; --k)
                if (msg[k - 1] == '\n' && msg[k - 2] == '\n') para = k, found = true;
            bool trailers = found;
            for (u32 b = para; found && b < len;) {
                u32 e = b;
                while (e < len && msg[e] != '\n') ++e;
                if (!is_trailer_line(msg + b, msg + e)) trailers = false;
                b = e + 1;
            }
            vputs(out, len == 0 ? "" : trailers ? "\n" : "\n\n");
            any = true;
        } else {
            vputs(out, "\n");
        }
        vputs(out, line);
    }
    vputs(out, "\n");
}

bool git_commit_create(const char* repo, const GitCommitOpts* o, GitCommitResult* out, Err* err) {
    *out = {};
    GitIdentity id;
    if (!git_identity_check(repo, &id, err)) return false;
    Vec<char> msg = {};
    git_commit_message_build(o->message, o->coauthors, o->coauthor_count, &msg);
    const char* args[8];
    u32 n = 0;
    args[n++] = "commit";
    args[n++] = "-q";
    args[n++] = "-F";
    args[n++] = "-";
    args[n++] = "--cleanup=whitespace";
    if (o->amend) args[n++] = "--amend";
    if (o->allow_empty) args[n++] = "--allow-empty";
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = n;
    g.stdin_data = (const u8*)msg.data;
    g.stdin_size = msg.count;
    ProcResult r;
    const bool ok = git_run(&g, &r);
    vec_free(&msg);
    if (!ok) {
        char text[900];
        git_error_text(&r, text, sizeof(text));
        if (looks_like_identity_error(text)) err_set(err, "%s\n%s", k_identity_msg, text);
        else err_set(err, "%s", text);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    const char* rp[] = { "rev-parse", "--verify", "HEAD" };
    return git_line(repo, rp, ARRAY_COUNT(rp), out->sha, sizeof(out->sha), err);
}

void git_commit_undo_free(GitCommitUndo* u) {
    vec_free(&u->message);
    *u = {};
}

bool git_commit_undo(const char* repo, GitCommitUndo* out, Err* err) {
    *out = {};
    char line[512];
    const char* rl[] = { "rev-list", "--parents", "-n", "1", "HEAD", "--" };
    if (!git_line(repo, rl, ARRAY_COUNT(rl), line, sizeof(line), err)) {
        if (diff_head_unborn(repo)) err_set(err, "there is no commit to undo");
        return false;
    }
    char parent[72] = {};
    {
        const char* sp = strchr(line, ' ');
        const u32 sl = sp ? (u32)(sp - line) : (u32)strlen(line);
        if (sl < 40 || sl >= sizeof(out->sha)) {
            err_set(err, "unexpected rev-list output");
            return false;
        }
        memcpy(out->sha, line, sl);
        out->sha[sl] = 0;
        if (sp) snprintf(parent, sizeof(parent), "%.*s", (int)strcspn(sp + 1, " "), sp + 1);
    }
    // The message first: once HEAD moved it is only reachable through the reflog.
    const char* lg[] = { "log", "-1", "--format=%B", out->sha, "--" };
    ProcResult r;
    if (!git_simple(repo, lg, ARRAY_COUNT(lg), &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    u32 n = r.out.count;
    while (n && is_space(r.out.data[n - 1])) --n;
    vput(&out->message, r.out.data ? r.out.data : "", n);
    proc_result_free(&r);

    if (parent[0]) {
        const char* rs[] = { "reset", "-q", "--soft", parent };
        if (!git_simple(repo, rs, ARRAY_COUNT(rs), &r)) {
            git_err(err, &r);
            proc_result_free(&r);
            return false;
        }
        proc_result_free(&r);
        return true;
    }
    // Root commit: delete the branch ref; HEAD keeps pointing at it (unborn), the index stays.
    char ref[512];
    const char* sr[] = { "symbolic-ref", "-q", "HEAD" };
    Err tmp;
    if (!git_line(repo, sr, ARRAY_COUNT(sr), ref, sizeof(ref), &tmp) || strncmp(ref, "refs/", 5) != 0) {
        err_set(err, "cannot undo the first commit on a detached HEAD");
        return false;
    }
    const char* ur[] = { "update-ref", "-d", ref, out->sha };
    if (!git_simple(repo, ur, ARRAY_COUNT(ur), &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    out->was_root = true;
    return true;
}
