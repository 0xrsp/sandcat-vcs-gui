#include "app/toolbar_logic.h"
#include "zc/str.h"
#include "git/commit.h"
#include "git/config.h"
#include "git/index.h"
#include "git/repo.h"
#include "git/worktree.h"
#include <windows.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

// ---- sync button ----------------------------------------------------------------------------------------------------

TbSync tb_sync_state(const TbSyncInput* in) {
    TbSync s = {};
    if (!in) return s;
    if (!in->remote_count) {
        s.kind = TBS_PUBLISH_REPO;
        return s;
    }
    if (in->detached || in->initial) {
        s.kind = TBS_FETCH;
        return s;
    }
    if (!in->has_upstream || in->upstream_gone) {
        s.kind = TBS_PUBLISH_BRANCH;
        return s;
    }
    const u32 ahead = in->has_ab ? in->ahead : 0, behind = in->has_ab ? in->behind : 0;
    s.diverged = ahead && behind;
    s.kind = behind ? TBS_PULL : ahead ? TBS_PUSH : TBS_FETCH;
    return s;
}

// ---- names ------------------------------------------------------------------------------------------------------

static bool ref_char_bad(unsigned char c) {
    return c < 0x20 || c == 0x7f || c == ' ' || c == '~' || c == '^' || c == ':' || c == '?' || c == '*' || c == '[' || c == '\\';
}

bool tb_branch_name_valid(const char* name) {
    if (!name || !name[0] || name[0] == '-' || !strcmp(name, "@") || !strcmp(name, "HEAD")) return false;
    const size_t n = strlen(name);
    if (n > 250 || name[0] == '/' || name[n - 1] == '/' || name[n - 1] == '.') return false;
    if (strstr(name, "..") || strstr(name, "//") || strstr(name, "@{")) return false;
    for (size_t i = 0; i < n; ++i)
        if (ref_char_bad((unsigned char)name[i])) return false;
    // Per component: no leading '.', no ".lock" suffix.
    for (const char* c = name; *c;) {
        const char* e = strchr(c, '/');
        const size_t len = e ? (size_t)(e - c) : strlen(c);
        if (!len || c[0] == '.') return false;
        if (len >= 5 && !_strnicmp(c + len - 5, ".lock", 5)) return false;
        if (!e) break;
        c = e + 1;
    }
    return true;
}

const char* tb_branch_name_sanitize(const char* in, char* out, u32 cap) {
    if (!cap) return out;
    u32 n = 0;
    for (const char* p = in ? in : ""; *p && n + 1 < cap; ++p) {
        char c = *p;
        if (ref_char_bad((unsigned char)c)) c = '-';
        if (c == '.' && n && out[n - 1] == '.') { out[n - 1] = '-'; c = '-'; }       // ".." -> "--" then collapsed
        if (c == '{' && n && out[n - 1] == '@') c = '-';
        if (c == '/' && n && out[n - 1] == '/') continue;
        if (c == '.' && (n == 0 || out[n - 1] == '/')) c = '-';                       // no component starts with '.'
        if (c == '-' && n && out[n - 1] == '-') continue;
        out[n++] = c;
    }
    out[n] = 0;
    // Leading '-' / '/' and trailing '.' / '/' / '-' / ".lock".
    u32 s = 0;
    while (out[s] == '-' || out[s] == '/') ++s;
    if (s) memmove(out, out + s, n - s + 1), n -= s;
    for (;;) {
        if (n && (out[n - 1] == '.' || out[n - 1] == '/' || out[n - 1] == '-')) out[--n] = 0;
        else if (n >= 5 && !_stricmp(out + n - 5, ".lock")) out[n -= 5] = 0;
        else break;
    }
    // ".lock" at the end of an inner component.
    for (char* p = out; (p = strstr(p, ".lock/")) != nullptr;) p[0] = '-';
    return out;
}

bool tb_folder_name_valid(const char* name) {
    if (!name || !name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return false;
    const size_t n = strlen(name);
    if (n > 200 || name[n - 1] == '.' || name[n - 1] == ' ') return false;
    for (const char* p = name; *p; ++p) {
        const unsigned char c = (unsigned char)*p;
        if (c < 0x20 || strchr("<>:\"/\\|?*", c)) return false;
    }
    static const char* const reserved[] = { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
                                            "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9" };
    const char* dot = strchr(name, '.');
    const size_t base = dot ? (size_t)(dot - name) : n;
    for (const char* r : reserved)
        if (strlen(r) == base && !_strnicmp(name, r, base)) return false;
    return true;
}

static bool owner_name_shape(const char* s) {
    // exactly "owner/name" of GitHub characters
    const char* slash = strchr(s, '/');
    if (!slash || strchr(slash + 1, '/') || slash == s || !slash[1]) return false;
    for (const char* p = s; *p; ++p) {
        const char c = *p;
        if (c != '/' && !isalnum((unsigned char)c) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

bool tb_clone_input(const char* input, const char* host, char* url, u32 url_cap, char* name, u32 name_cap) {
    if (url_cap) url[0] = 0;
    if (name_cap) name[0] = 0;
    if (!input) return false;
    while (*input == ' ' || *input == '\t') ++input;
    char in[2048];
    snprintf(in, sizeof(in), "%s", input);
    size_t n = strlen(in);
    while (n && (in[n - 1] == ' ' || in[n - 1] == '\t' || in[n - 1] == '\r' || in[n - 1] == '\n')) in[--n] = 0;
    if (!n || in[0] == '-') return false;
    for (const char* p = in; *p; ++p)
        if ((unsigned char)*p < 0x20) return false;
    if (owner_name_shape(in) && !strstr(in, "..")) {
        char nm[256];
        snprintf(nm, sizeof(nm), "%s", strchr(in, '/') + 1);
        const size_t l = strlen(nm);
        if (l > 4 && !_stricmp(nm + l - 4, ".git")) nm[l - 4] = 0;
        if (snprintf(url, url_cap, "https://%s/%.*s/%s.git", host && host[0] ? host : "github.com", (int)(strchr(in, '/') - in), in, nm) >= (int)url_cap)
            return false;
    } else if (snprintf(url, url_cap, "%s", in) >= (int)url_cap) {
        return false;
    }
    // Name: last segment of the path part (after ':' for scp-like URLs), without ".git".
    char tmp[2048];
    snprintf(tmp, sizeof(tmp), "%s", url);
    for (size_t l = strlen(tmp); l && (tmp[l - 1] == '/' || tmp[l - 1] == '\\');) tmp[--l] = 0;
    const char* seg = tmp;
    for (const char* p = tmp; *p; ++p)
        if (*p == '/' || *p == '\\' || (*p == ':' && p - tmp > 1)) seg = p + 1;
    snprintf(name, name_cap, "%s", seg);
    const size_t l = strlen(name);
    if (l > 4 && !_stricmp(name + l - 4, ".git")) name[l - 4] = 0;
    if (!tb_folder_name_valid(name)) name[0] = 0;
    return url[0] != 0;
}

char* tb_path_native(char* p) {
    for (char* c = p; *c; ++c)
        if (*c == '/') *c = '\\';
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '\\' && !(n == 3 && p[1] == ':')) p[--n] = 0;
    return p;
}

bool tb_path_join(const char* dir, const char* name, char* out, u32 cap) {
    const size_t n = strlen(dir);
    const bool sep = n && (dir[n - 1] == '\\' || dir[n - 1] == '/');
    return snprintf(out, cap, "%s%s%s", dir, sep || !n ? "" : "\\", name) < (int)cap;
}

const char* tb_path_leaf(const char* path, char* out, u32 cap) {
    const char* e = path + strlen(path);
    while (e > path && (e[-1] == '\\' || e[-1] == '/')) --e;
    const char* s = e;
    while (s > path && s[-1] != '\\' && s[-1] != '/') --s;
    snprintf(out, cap, "%.*s", (int)(e - s), s);
    return out;
}

// ---- repository list ------------------------------------------------------------------------------------------

static int key_cmp(const TbRepoKey& a, const TbRepoKey& b) {
    const char* ao = a.owner ? a.owner : "";
    const char* bo = b.owner ? b.owner : "";
    if (!ao[0] != !bo[0]) return ao[0] ? -1 : 1;        // "Other" last
    const int o = _stricmp(ao, bo);
    if (o) return o;
    return _stricmp(a.name ? a.name : "", b.name ? b.name : "");
}

u32 tb_repo_order(const TbRepoKey* keys, u32 n, u32* order, u8* section, const char** names, u32 section_cap) {
    for (u32 i = 0; i < n; ++i) order[i] = i;
    // Insertion sort: the list is short (REPOS_MAX) and sorted once per change.
    for (u32 i = 1; i < n; ++i) {
        const u32 v = order[i];
        u32 j = i;
        while (j && key_cmp(keys[order[j - 1]], keys[v]) > 0) {
            order[j] = order[j - 1];
            --j;
        }
        order[j] = v;
    }
    u32 sections = 0;
    const char* cur = nullptr;
    for (u32 i = 0; i < n; ++i) {
        const char* o = keys[order[i]].owner && keys[order[i]].owner[0] ? keys[order[i]].owner : "";
        if (!i || _stricmp(o, cur) != 0) {
            cur = o;
            if (sections < section_cap) names[sections++] = o[0] ? o : "Other";
        }
        section[i] = (u8)(sections ? sections - 1 : 0);
    }
    return sections;
}

// The listed main worktree (not linked, same common dir) of linked entry j, or ~0u.
static u32 main_of(const char* const* common, const bool* linked, u32 n, u32 j) {
    for (u32 m = 0; m < n; ++m)
        if (!linked[m] && common[m][0] && git_wt_path_same(common[m], common[j])) return m;
    return ~0u;
}

void tb_repo_group_worktrees(const char* const* common, const bool* linked, const u32* in, u32 n, u32* out, u8* depth) {
    u32 k = 0;
    for (u32 r = 0; r < n; ++r) {
        const u32 i = in[r];
        if (linked[i] && common[i][0] && main_of(common, linked, n, i) != ~0u) continue;     // goes under its main one
        out[k] = i;
        depth[k++] = 0;
        if (linked[i] || !common[i][0]) continue;
        for (u32 r2 = 0; r2 < n; ++r2) {
            const u32 j = in[r2];
            if (linked[j] && common[j][0] && main_of(common, linked, n, j) == i) {
                out[k] = j;
                depth[k++] = 1;
            }
        }
    }
}

// The first line of a small file, trimmed; false when it can't be read or is empty.
static bool first_line(const char* path, char* out, u32 cap) {
    Vec<char> buf = {};
    const bool ok = git_read_file(path, 4096, &buf) && buf.count;
    u32 n = 0;
    if (ok)
        while (n < buf.count && buf.data[n] != '\r' && buf.data[n] != '\n' && buf.data[n]) ++n;
    while (n && buf.data[n - 1] == ' ') --n;
    const bool fits = ok && n && n < cap;
    if (fits) {
        memcpy(out, buf.data, n);
        out[n] = 0;
    }
    vec_free(&buf);
    return fits;
}

// `rel` against `base` (when relative), ".." resolved: GetFullPathNameW, UTF-8 out.
static bool full_path(const char* base, const char* rel, char* out, u32 cap) {
    char joined[2100];
    if (path_is_absolute(rel)) snprintf(joined, sizeof(joined), "%s", rel);
    else if (!tb_path_join(base, rel, joined, sizeof(joined))) return false;
    wchar_t w[2100], full[2100];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), joined)) return false;
    const DWORD n = GetFullPathNameW(w, ARRAY_COUNT(full), full, nullptr);
    return n && n < ARRAY_COUNT(full) && utf8_from_wide(out, cap, full);
}

bool tb_repo_common_dir(const char* path, char* out, u32 cap, bool* linked) {
    *linked = false;
    if (cap) out[0] = 0;
    char dotgit[1100];
    if (!tb_path_join(path, ".git", dotgit, sizeof(dotgit))) return false;
    wchar_t w[1100];
    const DWORD a = wide_from_utf8(w, ARRAY_COUNT(w), dotgit) ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    if (a == INVALID_FILE_ATTRIBUTES) return false;
    if (a & FILE_ATTRIBUTE_DIRECTORY) return full_path("", dotgit, out, cap);
    char line[1100], gitdir[1100], commondir[1100], file[2300];
    if (!first_line(dotgit, line, sizeof(line)) || strncmp(line, "gitdir:", 7)) return false;
    const char* g = line + 7;
    while (*g == ' ') ++g;
    if (!*g || !full_path(path, g, gitdir, sizeof(gitdir))) return false;
    if (!tb_path_join(gitdir, "commondir", file, sizeof(file)) || !first_line(file, commondir, sizeof(commondir)))
        return snprintf(out, cap, "%s", gitdir) < (int)cap;        // a submodule / separate git dir: no shared one
    *linked = true;
    return full_path(gitdir, commondir, out, cap);
}

// ---- credentials ----------------------------------------------------------------------------------------------------

void tb_net_opts(const TbNet* net, GitRemoteAuth* auth, GitNetOpts* opts, ProgressFn fn, void* user, std::atomic<bool>* cancel) {
    *auth = {};
    *opts = {};
    if (net && net->cred_host[0] && net->cred_helper[0]) {
        auth->cred_host = net->cred_host;
        auth->cred_helper = net->cred_helper;
        opts->auth = auth;
    }
    opts->progress = fn;
    opts->user = user;
    opts->cancel = cancel;
}

// ---- sync operations --------------------------------------------------------------------------------------------

bool tb_sync_run(const TbSyncReq* r, std::atomic<bool>* cancel, ProgressFn fn, void* user, GitOpResult* out, Err* err) {
    GitRemoteAuth auth;
    GitNetOpts net;
    tb_net_opts(&r->net, &auth, &net, fn, user, cancel);
    *out = {};
    switch (r->op) {
        case TBO_FETCH: {
            GitFetchOpts o = {};
            o.remote = r->remote[0] ? r->remote : nullptr;
            o.prune = true;
            if (!git_fetch(r->repo, &o, &net, out, err)) return false;
            if (r->fetch_upstream_too && strcmp(r->remote, "upstream") != 0) {
                GitRemotes rm = {};
                const bool has = git_remotes(r->repo, &rm, nullptr) && git_remotes_find(&rm, "upstream") != ~0u;
                git_remotes_free(&rm);
                if (has) {
                    o.remote = "upstream";
                    return git_fetch(r->repo, &o, &net, out, err);
                }
            }
            return true;
        }
        case TBO_PULL: {
            GitPullOpts o = {};
            o.mode = r->pull_mode;
            return git_pull(r->repo, &o, &net, out, err);
        }
        case TBO_PUSH:
        case TBO_PUBLISH_BRANCH:
        case TBO_FORCE_PUSH: {
            GitPushOpts o = {};
            o.remote = r->remote;
            o.branch = r->branch[0] ? r->branch : nullptr;
            o.remote_branch = r->remote_branch[0] ? r->remote_branch : nullptr;
            o.set_upstream = r->op == TBO_PUBLISH_BRANCH;
            o.force_with_lease = r->op == TBO_FORCE_PUSH;
            o.lease_sha = r->op == TBO_FORCE_PUSH && r->lease_sha[0] ? r->lease_sha : nullptr;
            o.follow_tags = r->op == TBO_PUSH;
            return git_push(r->repo, &o, &net, out, err);
        }
        default: err_set(err, "Unknown sync operation."); return false;
    }
}

// ---- files ------------------------------------------------------------------------------------------------------

static bool mkdirs(const char* path8) {
    wchar_t w[1100];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path8)) return false;
    for (wchar_t* p = w; *p; ++p)
        if (*p == L'/') *p = L'\\';
    for (wchar_t* p = w + 3; *p; ++p) {
        if (*p != L'\\') continue;
        *p = 0;
        CreateDirectoryW(w, nullptr);
        *p = L'\\';
    }
    return CreateDirectoryW(w, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

static bool file_exists(const char* path8) {
    wchar_t w[1100];
    return wide_from_utf8(w, ARRAY_COUNT(w), path8) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

// Creates a new file (callers check file_exists first): CREATE_NEW never replaces anything, and with
// FILE_FLAG_OPEN_REPARSE_POINT a (dangling) link of that name is never followed to create its target.
static bool write_file(const char* path8, const char* data, u32 len, Err* err) {
    wchar_t w[1100];
    if (!wide_from_utf8(w, ARRAY_COUNT(w), path8)) {
        err_set(err, "Path too long: %s", path8);
        return false;
    }
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err_set(err, "Could not write %s (error %lu).", path8, GetLastError());
        return false;
    }
    DWORD done = 0;
    const bool ok = !len || (WriteFile(h, data, len, &done, nullptr) && done == len);
    CloseHandle(h);
    if (!ok) err_set(err, "Could not write %s.", path8);
    return ok;
}

// ---- add / create / clone -------------------------------------------------------------------------------------------

bool tb_add_check(const char* path, TbAddCheck* out, Err* err) {
    *out = {};
    GitRepoInfo info = {};
    u8 kind = GIT_PATH_MISSING;
    const bool ok = git_repo_check(path, &kind, &info, err);
    out->kind = kind;
    if (ok && (kind == GIT_PATH_REPO_ROOT || kind == GIT_PATH_REPO_SUBDIR)) {
        snprintf(out->toplevel, sizeof(out->toplevel), "%s", git_repo_str(&info, info.toplevel));
        tb_path_native(out->toplevel);
    }
    git_repo_info_free(&info);
    return ok;
}

namespace {
struct TbIgnoreTemplate {
    const char* name;
    const char* text;
};
}  // namespace

static const TbIgnoreTemplate s_ignores[] = {
    { "None", "" },
    { "C++", "# Build output\nbuild/\nout/\n*.o\n*.obj\n*.exe\n*.dll\n*.lib\n*.a\n*.so\n*.pdb\n*.ilk\n\n# Editors\n.vs/\n.vscode/\n*.user\n" },
    { "VisualStudio", "bin/\nobj/\n.vs/\n*.user\n*.suo\n*.userosscache\n*.sln.docstates\n[Dd]ebug/\n[Rr]elease/\nx64/\nx86/\n*.pdb\n*.ilk\n" },
    { "Node", "node_modules/\nnpm-debug.log*\nyarn-debug.log*\nyarn-error.log*\n.npm\n.env\ndist/\ncoverage/\n" },
    { "Python", "__pycache__/\n*.py[cod]\n*.egg-info/\n.eggs/\nbuild/\ndist/\n.venv/\nvenv/\n.env\n.pytest_cache/\n.mypy_cache/\n" },
    { "Rust", "/target/\n**/*.rs.bk\n*.pdb\n" },
    { "Go", "*.exe\n*.test\n*.out\nvendor/\ngo.work\n" },
    { "Java", "*.class\n*.jar\n*.war\ntarget/\nbuild/\n.gradle/\n.idea/\n*.iml\n" },
};

u32 tb_gitignore_count() { return ARRAY_COUNT(s_ignores); }
const char* tb_gitignore_name(u32 i) { return i < ARRAY_COUNT(s_ignores) ? s_ignores[i].name : ""; }
const char* tb_gitignore_text(u32 i) { return i < ARRAY_COUNT(s_ignores) ? s_ignores[i].text : ""; }

static bool git_args(const char* repo, const char* const* args, u32 count, Err* err) {
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = count;
    ProcResult pr = {};
    const bool ok = git_run(&g, &pr);
    if (!ok) git_err(err, &pr);
    proc_result_free(&pr);
    return ok;
}

bool tb_create_repo(const TbCreateReq* r, char* dir, u32 dir_cap, bool* created, Err* err) {
    *created = false;
    if (!tb_folder_name_valid(r->name)) {
        err_set(err, "\"%s\" can't be used as a folder name.", r->name);
        return false;
    }
    if (!r->parent[0] || !tb_path_join(r->parent, r->name, dir, dir_cap)) {
        err_set(err, "Choose the folder to create the repository in.");
        return false;
    }
    tb_path_native(dir);
    TbAddCheck chk;
    Err e = {};
    if (tb_add_check(dir, &chk, &e) && (chk.kind == GIT_PATH_REPO_ROOT || chk.kind == GIT_PATH_REPO_SUBDIR || chk.kind == GIT_PATH_BARE)) {
        err_set(err, "%s is already inside a git repository (%s).", dir, chk.toplevel[0] ? chk.toplevel : dir);
        return false;
    }
    if (chk.kind == GIT_PATH_NOT_DIR) {
        err_set(err, "%s is a file.", dir);
        return false;
    }
    if (!mkdirs(dir)) {
        err_set(err, "Could not create the folder %s.", dir);
        return false;
    }
    if (!git_init(dir, "main", err)) return false;
    *created = true;
    const char* adds[4];
    u32 n = 0;
    char path[1200];
    if (r->readme && tb_path_join(dir, "README.md", path, sizeof(path)) && !file_exists(path)) {
        char text[1024];
        const int len = snprintf(text, sizeof(text), "# %s\n%s%s%s", r->name, r->description[0] ? "\n" : "", r->description,
                                 r->description[0] ? "\n" : "");
        if (!write_file(path, text, (u32)(len < (int)sizeof(text) ? len : (int)sizeof(text) - 1), err)) return false;
        adds[n++] = "README.md";
    }
    if (r->gitignore > 0 && r->gitignore < ARRAY_COUNT(s_ignores) && tb_path_join(dir, ".gitignore", path, sizeof(path)) && !file_exists(path)) {
        const char* t = s_ignores[r->gitignore].text;
        if (!write_file(path, t, (u32)strlen(t), err)) return false;
        adds[n++] = ".gitignore";
    }
    if (!n) return true;
    const char* args[8] = { "add", "--" };
    for (u32 i = 0; i < n; ++i) args[2 + i] = adds[i];
    if (!git_args(dir, args, 2 + n, err)) return false;
    GitCommitOpts co = {};
    co.message = "Initial commit";
    GitCommitResult cr;
    return git_commit_create(dir, &co, &cr, err);
}

bool tb_clone(const TbCloneReq* r, std::atomic<bool>* cancel, ProgressFn fn, void* user, GitOpResult* out, Err* err) {
    GitRemoteAuth auth;
    GitNetOpts net;
    tb_net_opts(&r->net, &auth, &net, fn, user, cancel);
    char parent[1024];
    snprintf(parent, sizeof(parent), "%s", r->dir);
    tb_path_native(parent);
    if (char* s = strrchr(parent, '\\')) {
        *s = 0;
        if (parent[0] && !(strlen(parent) == 2 && parent[1] == ':')) mkdirs(parent);     // the clone folder's parent
    }
    GitCloneOpts o = {};
    o.url = r->url;
    o.dir = r->dir;
    return git_clone(&o, &net, out, err);
}

bool tb_fork_add_upstream(const char* repo, const char* url, bool fetch, const GitNetOpts* net, Err* err) {
    GitRemotes rm = {};
    if (!git_remotes(repo, &rm, err)) return false;
    const u32 i = git_remotes_find(&rm, "upstream");
    bool ok = true;
    if (i != ~0u) {
        const char* have = git_remotes_str(&rm, rm.remotes.data[i].fetch_url);
        if (_stricmp(have, url) != 0) {
            err_set(err, "A remote named \"upstream\" already exists and points to %s.", have);
            ok = false;
        }
    } else {
        GitOpResult res;
        ok = git_remote_add(repo, "upstream", url, &res, err);
    }
    git_remotes_free(&rm);
    if (!ok || !fetch) return ok;
    GitFetchOpts fo = {};
    fo.remote = "upstream";
    GitOpResult res;
    return git_fetch(repo, &fo, net, &res, err);
}

u8 tb_fork_behavior_parse(const char* s) {
    if (!s) return TBF_UNSET;
    if (!_stricmp(s, "parent")) return TBF_PARENT;
    if (!_stricmp(s, "self")) return TBF_SELF;
    return TBF_UNSET;
}

bool tb_fork_behavior_get(const char* repo, u8* out, Err* err) {
    char v[64];
    bool found = false;
    *out = TBF_UNSET;
    if (!git_config_get(repo, GIT_CONFIG_LOCAL, "lwgh.forkBehavior", v, sizeof(v), &found, err)) return false;
    if (found) *out = tb_fork_behavior_parse(v);
    return true;
}

bool tb_fork_behavior_set(const char* repo, u8 behavior, Err* err) {
    if (behavior == TBF_UNSET) return git_config_unset(repo, GIT_CONFIG_LOCAL, "lwgh.forkBehavior", err);
    return git_config_set(repo, GIT_CONFIG_LOCAL, "lwgh.forkBehavior", behavior == TBF_PARENT ? "parent" : "self", err);
}

void tb_read_origin_urls(const char (*paths)[1024], u32 count, char (*urls)[512], std::atomic<bool>* cancel) {
    for (u32 i = 0; i < count; ++i) {
        urls[i][0] = 0;
        if (cancel && cancel->load(std::memory_order_relaxed)) continue;
        bool found = false;
        wchar_t w[1100];
        if (!wide_from_utf8(w, ARRAY_COUNT(w), paths[i]) || GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES) continue;
        if (!git_config_get(paths[i], GIT_CONFIG_LOCAL, "remote.origin.url", urls[i], 512, &found, nullptr) || !found) urls[i][0] = 0;
    }
}

// ---- publish --------------------------------------------------------------------------------------------------------

static bool remote_url(const char* repo, const char* name, bool* exists, char* url, u32 cap, Err* err) {
    GitRemotes rm = {};
    if (!git_remotes(repo, &rm, err)) return false;
    const u32 i = git_remotes_find(&rm, name);
    *exists = i != ~0u;
    if (url && cap) snprintf(url, cap, "%s", *exists ? git_remotes_str(&rm, rm.remotes.data[i].fetch_url) : "");
    git_remotes_free(&rm);
    return true;
}

bool tb_publish_precheck(const char* repo, bool replace_origin, Err* err) {
    bool exists = false;
    char url[1024];
    if (!remote_url(repo, "origin", &exists, url, sizeof(url), err)) return false;
    if (exists && !replace_origin) {
        err_set(err, "This repository already has a remote named \"origin\" (%s).", url);
        return false;
    }
    return true;
}

bool tb_publish_remote(const char* repo, const char* url, bool replace_origin, const char* branch, const GitNetOpts* net,
                       GitOpResult* out, Err* err) {
    *out = {};
    bool exists = false;
    if (!remote_url(repo, "origin", &exists, nullptr, 0, err)) return false;
    if (exists && !replace_origin) {
        err_set(err, "This repository already has a remote named \"origin\".");
        out->fail = GF_EXISTS;
        return false;
    }
    if (exists ? !git_remote_set_url(repo, "origin", url, false, out, err) : !git_remote_add(repo, "origin", url, out, err)) return false;
    if (!branch || !branch[0]) return true;
    GitPushOpts o = {};
    o.remote = "origin";
    o.branch = branch;
    o.set_upstream = true;
    return git_push(repo, &o, net, out, err);
}

// ---- branch operations ------------------------------------------------------------------------------------------------

static bool squash_commit(const TbBranchReq* r, Err* err) {
    char path[1200];
    Vec<char> msg = {};
    snprintf(path, sizeof(path), "%s/SQUASH_MSG", r->git_dir);
    const bool have = r->git_dir[0] && git_read_file(path, 256 * 1024, &msg) && msg.count;
    char fallback[400];
    snprintf(fallback, sizeof(fallback), "Squashed commit of %s", r->name);
    GitCommitOpts co = {};
    co.message = have ? msg.data : fallback;
    GitCommitResult cr;
    const bool ok = git_commit_create(r->repo, &co, &cr, err);
    vec_free(&msg);
    return ok;
}

bool tb_branch_run(const TbBranchReq* r, std::atomic<bool>* cancel, GitOpResult* out, Err* err) {
    *out = {};
    GitRemoteAuth auth;
    GitNetOpts net;
    tb_net_opts(&r->net, &auth, &net, nullptr, nullptr, cancel);
    switch (r->op) {
        case TBB_NEW: {
            if (!tb_branch_name_valid(r->name)) {
                err_set(err, "\"%s\" is not a valid branch name.", r->name);
                return false;
            }
            if (!git_branch_create(r->repo, r->name, r->start[0] ? r->start : nullptr, false, out, err)) return false;
            GitSwitchOpts so = {};
            so.target = r->name;
            so.kind = GSW_BRANCH;
            so.dirty = r->dirty;
            return git_switch(r->repo, &so, out, err);
        }
        case TBB_RENAME:
            if (!tb_branch_name_valid(r->name)) {
                err_set(err, "\"%s\" is not a valid branch name.", r->name);
                return false;
            }
            return git_branch_rename(r->repo, r->old_name, r->name, out, err);
        case TBB_DELETE: {
            if (r->switch_first[0]) {
                GitSwitchOpts so = {};
                so.target = r->switch_first;
                so.kind = GSW_BRANCH;
                so.dirty = GDM_BRING;
                if (!git_switch(r->repo, &so, out, err)) return false;
            }
            if (!git_branch_delete(r->repo, r->name, r->force, out, err)) return false;
            if (!r->delete_remote || !r->remote[0]) return true;
            return git_branch_delete_remote(r->repo, r->remote, r->remote_branch[0] ? r->remote_branch : r->name, &net, out, err);
        }
        case TBB_SWITCH: {
            GitSwitchOpts so = {};
            so.target = r->name;
            so.kind = r->switch_kind;
            so.dirty = r->dirty;
            return git_switch(r->repo, &so, out, err);
        }
        case TBB_MERGE: return git_merge(r->repo, r->name, out, err);
        case TBB_SQUASH:
            if (!git_merge_squash(r->repo, r->name, out, err)) return false;
            if (out->outcome != GO_MERGED) return true;
            if (!squash_commit(r, err)) {
                out->fail = GF_ERROR;
                return false;
            }
            return true;
        case TBB_REBASE: return git_rebase(r->repo, r->name, out, err);
        case TBB_UPDATE_DEFAULT: {
            if (r->fetch_first && r->remote[0]) {
                GitFetchOpts fo = {};
                fo.remote = r->remote;
                if (!git_fetch(r->repo, &fo, &net, out, err)) return false;
            }
            if (!r->remote[0]) return git_merge(r->repo, r->remote_branch, out, err);
            return git_merge_update_from_default(r->repo, r->remote, r->remote_branch, out, err);
        }
        default: err_set(err, "Unknown branch operation."); return false;
    }
}

// ---- repository settings ----------------------------------------------------------------------------------------

bool tb_settings_load(const char* repo, TbRepoSettings* out, Err* err) {
    tb_settings_free(out);
    *out = {};
    if (!remote_url(repo, "origin", &out->has_origin, out->origin_url, sizeof(out->origin_url), err)) return false;
    if (!remote_url(repo, "upstream", &out->has_upstream, out->upstream_url, sizeof(out->upstream_url), err)) return false;
    if (!tb_fork_behavior_get(repo, &out->fork_behavior, err)) return false;
    bool found = false;
    if (!git_config_get(repo, GIT_CONFIG_LOCAL, "user.name", out->name, sizeof(out->name), &found, err)) return false;
    if (!found) out->name[0] = 0;
    if (!git_config_get(repo, GIT_CONFIG_LOCAL, "user.email", out->email, sizeof(out->email), &found, err)) return false;
    if (!found) out->email[0] = 0;
    // Never through a link (git/index.h git_worktree_read): a checked-out symlink could point at \\host\share or a
    // user file. A link is shown as such and left alone.
    const u8 res = git_worktree_read(repo, ".gitignore", 1024 * 1024, &out->gitignore, nullptr, err);
    if (res == GWO_ERROR) return false;
    err_clear(err);
    if (res == GWO_NOT_FILE) out->gitignore_link = true;
    if (res != GWO_OK) out->gitignore.count = 0;
    return true;
}

static const char* text_of(const Vec<char>* v) { return v->data && v->count ? v->data : ""; }

static bool set_or_unset(const char* repo, const char* key, const char* was, const char* want, Err* err) {
    if (!strcmp(was, want)) return true;
    return want[0] ? git_config_set(repo, GIT_CONFIG_LOCAL, key, want, err) : git_config_unset(repo, GIT_CONFIG_LOCAL, key, err);
}

static bool apply_remote(const char* repo, const char* name, bool had, const char* was, const char* want, Err* err) {
    GitOpResult res;
    if (!strcmp(was, want) && had == (want[0] != 0)) return true;
    if (!want[0]) return !had || git_remote_remove(repo, name, &res, err);
    if (!had) return git_remote_add(repo, name, want, &res, err);
    return git_remote_set_url(repo, name, want, false, &res, err);
}

bool tb_settings_apply(const char* repo, const TbRepoSettings* was, const TbRepoSettings* want, Err* err) {
    if (!apply_remote(repo, "origin", was->has_origin, was->origin_url, want->origin_url, err)) return false;
    if (!apply_remote(repo, "upstream", was->has_upstream, was->upstream_url, want->upstream_url, err)) return false;
    if (was->fork_behavior != want->fork_behavior && !tb_fork_behavior_set(repo, want->fork_behavior, err)) return false;
    if (!set_or_unset(repo, "user.name", was->name, want->name, err)) return false;
    if (!set_or_unset(repo, "user.email", was->email, want->email, err)) return false;
    const char* a = text_of(&was->gitignore);
    const char* b = text_of(&want->gitignore);
    if (strcmp(a, b) != 0) {
        if (was->gitignore_link) {
            err_set(err, ".gitignore is a link: edit it in your editor.");
            return false;
        }
        if (!git_worktree_write(repo, ".gitignore", b, (u32)strlen(b), err)) return false;     // never through a link
    }
    return true;
}

void tb_settings_free(TbRepoSettings* s) { vec_free(&s->gitignore); }
