// Regression tests of the security review (docs/SECURITY.md): hostile names, paths, URLs, environments and outputs.
#include "test.h"
#include "app/changes_logic.h"
#include "core/file.h"
#include "core/json.h"
#include "core/pathsafe.h"
#include "core/proc.h"
#include "gh/auth.h"
#include "gh/checks.h"
#include "gh/gh.h"
#include "gh/pulls.h"
#include "gh/remote_url.h"
#include "gh/repos.h"
#include "gh/user.h"
#include "git/config.h"
#include "git/diff.h"
#include "git/git.h"
#include "git/index.h"
#include "git/log.h"
#include "git/merge.h"
#include "git/repo.h"
#include "git/progress.h"
#include "git/refs.h"
#include "git/remote.h"
#include "git/status.h"
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

namespace {

// A directory junction link -> target (no privileges needed, unlike symlinks).
bool make_junction(const char* link8, const char* target8) {
    wchar_t link[1024], target[1024], full[1024];
    if (!wide_from_utf8(link, 1024, link8) || !wide_from_utf8(target, 1024, target8)) return false;
    if (!GetFullPathNameW(target, 1024, full, nullptr) || !CreateDirectoryW(link, nullptr)) return false;
    struct MountPoint {
        DWORD tag;
        WORD data_len, reserved;
        WORD sub_off, sub_len, print_off, print_len;
        WCHAR buf[2100];
    } mp = {};
    wchar_t sub[1100];
    swprintf(sub, 1100, L"\\??\\%s", full);
    const WORD sl = (WORD)(wcslen(sub) * 2), pl = (WORD)(wcslen(full) * 2);
    memcpy(mp.buf, sub, sl + 2);
    memcpy((char*)mp.buf + sl + 2, full, pl + 2);
    mp.tag = IO_REPARSE_TAG_MOUNT_POINT;
    mp.sub_off = 0;
    mp.sub_len = sl;
    mp.print_off = (WORD)(sl + 2);
    mp.print_len = pl;
    mp.data_len = (WORD)(8 + sl + 2 + pl + 2);
    HANDLE h = CreateFileW(link, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD ret = 0;
    const BOOL ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, &mp, 8 + mp.data_len, nullptr, 0, &ret, nullptr);
    CloseHandle(h);
    return ok != FALSE;
}

void set_env(const wchar_t* name, const wchar_t* value) { SetEnvironmentVariableW(name, value); }

// Deterministic noise for the parser checks.
u32 g_seed = 12345;
u32 rnd() {
    g_seed = g_seed * 1664525u + 1013904223u;
    return g_seed >> 8;
}

}  // namespace

TEST(test_sec_rel_paths, "security: repository-relative path rules") {
    const char* good[] = { "a.txt", "dir/a.txt", "dir/sub/", "x y/z.md", "\xC3\xA4.txt", "[x].txt", "-rf", "a..b",
                           ".gitignore", ".github/workflows/ci.yml", "console/x", "com10", "nul_file", "lpt" };
    for (const char* p : good) CHECKF(path_rel_safe(p), "should accept %s", p);
    const char* bad[] = { "", "/abs", "..", "../x", "a/../../x", "a/./b", ".", "a//b", "C:/x", "C:x", "a:stream",
                          "file.txt:evil.exe", "a\\b", "..\\x", "con", "CON.txt", "nul", "Nul .txt", "dir/aux.c", "COM1",
                          "lpt9.log", "com\xC2\xB9", "conin$", "CONOUT$", "con.d/x", "a.", "a ", "dir./x", "dir /x", ("a\x01" "b"),
                          "a\tb", "a<b", "a>b", "a\"b", "a|b", "a?b", "a*b", ".git", ".git/config", "sub/.GIT/hooks/x",
                          "GIT~1/config", "x/git~12" };
    for (const char* p : bad) CHECKF(!path_rel_safe(p), "should refuse %s", p);
    CHECK(!path_rel_safe(nullptr));
}

TEST(test_sec_abs_paths, "security: absolute path rules for Explorer / editor") {
    const char* good[] = { "C:\\repo\\a.txt", "c:/repo/dir/", "C:\\", "\\\\server\\share\\repo\\x.txt", "D:\\a b\\c",
                           "C:\\repo\\\\a.txt", "C:\\repo\\.git" };
    for (const char* p : good) CHECKF(path_abs_safe(p), "should accept %s", p);
    const char* bad[] = { "", "a.txt", "repo\\a.txt", "\\repo", "C:repo", "C:\\repo\\..\\..\\Windows\\notepad.exe",
                          "C:\\repo\\.\\x", "C:\\repo\\a:evil.exe", "C:\\repo\\file.txt::$DATA", "\\\\?\\C:\\x",
                          "\\\\.\\PhysicalDrive0", "\\\\.\\pipe\\x", "\\\\\\x", "C:\\repo\\con", "C:\\repo\\nul.txt",
                          "C:\\repo\\a.exe.", "C:\\repo\\a.exe ", ("C:\\repo\\a\x01" "b"), "-r", "C:\\repo\\a|b" };
    for (const char* p : bad) CHECKF(!path_abs_safe(p), "should refuse %s", p);
    CHECK(!path_abs_safe(nullptr));
}

TEST(test_sec_open_types, "security: default-program types that would run") {
    const char* runs[] = { "C:\\r\\a.exe", "C:\\r\\a.EXE", "C:\\r\\a.bat", "C:\\r\\a.cmd", "C:\\r\\a.js", "C:\\r\\a.vbs",
                           "C:\\r\\a.ps1", "C:\\r\\a.lnk", "C:\\r\\a.url", "C:\\r\\a.hta", "C:\\r\\a.msi", "C:\\r\\a.scr",
                           "C:\\r\\a.jar", "C:\\r\\a.py", "C:\\r\\a.reg", "C:\\r\\a.cpl", "C:\\r\\a.library-ms",
                           "C:\\r\\a.settingcontent-ms", "C:\\r\\a.docm", "C:\\r\\a.iso", "C:\\r\\Makefile",
                           "C:\\r\\noext", "C:\\r\\a.txt.", "C:\\r\\a.txt ", "C:\\r\\dir\\", "", "C:\\r\\a.png:x.exe" };
    for (const char* p : runs) CHECKF(path_opens_as_program(p), "should refuse %s", p);
    const char* opens[] = { "C:\\r\\a.txt", "C:\\r\\a.png", "C:\\r\\a.pdf", "C:\\r\\README.md", "C:\\r\\a.tar.gz",
                            "C:\\r\\photo.JPG" };
    for (const char* p : opens) CHECKF(!path_opens_as_program(p), "should open %s", p);
}

TEST(test_sec_urls, "security: URLs handed to the browser") {
    const char* good[] = { "https://github.com/o/r", "http://example.com", "https://github.com/o/r/compare/main...o:a%22b?expand=1",
                           "https://ghe.corp:8443/o/r/pull/1#x", "HTTPS://GitHub.com/o" };
    for (const char* u : good) CHECKF(url_web_safe(u), "should accept %s", u);
    const char* bad[] = { "", "file:///C:/Windows/System32/calc.exe", "javascript:alert(1)", "ms-settings:", "C:\\x.exe",
                          "\\\\server\\share\\x.exe", "https://", "https:///x", "https://a.com/\" --flag", "https://a b.com",
                          "https://a.com/\tx", "https://a.com/\nx", "https://a.com/<x>", "https://a.com/x|y", "https://a.com/`x`",
                          "https://a.com/^x", "https://a.com/{x}", "https://a.com/\\..\\x", "https://a.com/\xC3\xA4",
                          "ftp://a.com/x", "http:/a.com", "https://-flag", "search-ms:query=x", "https://@evil" };
    for (const char* u : bad) CHECKF(!url_web_safe(u), "should refuse %s", u);
    CHECK(!url_web_safe(nullptr));
}

TEST(test_sec_git_args, "security: git URL / argument / credential host checks") {
    CHECK(git_url_ok("https://github.com/o/r.git"));
    CHECK(git_url_ok("git@github.com:o/r.git"));
    CHECK(git_url_ok("C:\\repos\\origin.git"));
    CHECK(git_url_ok("https::https://example.com/r"));
    CHECK(!git_url_ok("ext::sh -c touch% /tmp/pwned"));
    CHECK(!git_url_ok("EXT::cmd /c calc"));
    CHECK(!git_url_ok("fd::7"));
    CHECK(!git_url_ok("--upload-pack=calc"));
    CHECK(!git_url_ok("-u calc"));
    CHECK(!git_url_ok("https://a.com/x\nhost=evil"));
    CHECK(!git_url_ok(""));
    CHECK(!git_url_ok(nullptr));
    CHECK(git_cred_host_ok("github.com"));
    CHECK(git_cred_host_ok("ghe.corp:8443"));
    CHECK(!git_cred_host_ok("evil.com.helper=!calc #"));
    CHECK(!git_cred_host_ok("a b"));
    CHECK(!git_cred_host_ok("-x"));
    CHECK(!git_cred_host_ok("host/path"));
    CHECK(!git_cred_host_ok(""));
}

TEST(test_sec_cred_refused, "security: git_run refuses a bad credential host / helper") {
    const char* args[] = { "--version" };
    GitRun g = {};
    g.args = args;
    g.arg_count = 1;
    g.cred_host = "github.com.helper=!calc #";
    g.cred_helper = "!'C:/gh.exe' auth git-credential";
    ProcResult r;
    CHECK(!git_run(&g, &r));
    CHECK(!r.started && strstr(r.error, "invalid credential"));
    proc_result_free(&r);
    g.cred_host = "github.com";
    g.cred_helper = "!x\nhelper=evil";
    CHECK(!git_run(&g, &r));
    CHECK(!r.started);
    proc_result_free(&r);
    char long_host[600];
    memset(long_host, 'a', sizeof(long_host) - 1);
    long_host[sizeof(long_host) - 1] = 0;
    g.cred_host = long_host;
    g.cred_helper = "!x";
    CHECK(!git_run(&g, &r));
    proc_result_free(&r);
}

TEST(test_sec_cred_helper_quote, "security: gh credential helper is single-quoted for git's sh") {
    char out[1024];
    CHECK(gh_credential_helper_for("C:\\Program Files\\GitHub CLI\\gh.exe", out, sizeof(out)));
    CHECKF(!strcmp(out, "!'C:/Program Files/GitHub CLI/gh.exe' auth git-credential"), "%s", out);
    CHECK(gh_credential_helper_for("C:\\it's $HOME `id` $(x)\\gh.exe", out, sizeof(out)));
    CHECKF(!strcmp(out, "!'C:/it'\\''s $HOME `id` $(x)/gh.exe' auth git-credential"), "%s", out);
    CHECK(!gh_credential_helper_for("C:\\a\nb\\gh.exe", out, sizeof(out)));
    CHECK(!gh_credential_helper_for("C:\\gh.exe", out, 10));

    // End to end through git's sh: a program in a folder whose name has a quote, '$', '`' and spaces runs as itself.
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    wchar_t* slash = wcsrchr(self, L'\\');
    if (!slash) return;
    wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - self), L"lw-gh-cli.exe");
    if (GetFileAttributesW(self) == INVALID_FILE_ATTRIBUTES) return;       // the CLI isn't built next to the tests
    char base[1024], dir[1100], exe8[1200];
    test_dir("sec_quote", base, sizeof(base));
    snprintf(dir, sizeof(dir), "%s\\it's $HOME `x` $(y)", base);
    wchar_t wdir[1200], wexe[1300];
    wide_from_utf8(wdir, 1200, dir);
    CHECK(CreateDirectoryW(wdir, nullptr));
    swprintf(wexe, 1300, L"%s\\cli.exe", wdir);
    CHECK(CopyFileW(self, wexe, FALSE));
    utf8_from_wide(exe8, sizeof(exe8), wexe);
    CHECK(gh_credential_helper_for(exe8, out, sizeof(out)));
    char* tail = strstr(out, " auth git-credential");
    CHECK(tail != nullptr);
    if (!tail) return;
    *tail = 0;
    char alias[1300];
    snprintf(alias, sizeof(alias), "alias.lwq=%s help", out);      // "!'<path>' help": run by sh like a helper
    const char* args[] = { "-c", alias, "lwq" };
    ProcResult r;
    git_simple(base, args, 3, &r);      // `help` exits 1; what matters is that the program in that folder ran
    CHECKF(r.started && strstr(r.out.data, "commands:") && strstr(r.out.data, "status"), "%.300s | %.300s", r.out.data, r.err.data);
    proc_result_free(&r);
}

TEST(test_sec_no_batch, "security: .bat / .cmd are never started") {
    char dir[1024], bat[1200], cmd[1200], found[1024];
    test_dir("sec_batch", dir, sizeof(dir));
    test_write(dir, "evil.bat", "@echo pwned > pwned.txt\r\n");
    test_write(dir, "evil.cmd", "@echo pwned > pwned.txt\r\n");
    snprintf(bat, sizeof(bat), "%s\\evil.bat", dir);
    snprintf(cmd, sizeof(cmd), "%s\\evil.cmd", dir);
    CHECK(!proc_find_exe(bat, found, sizeof(found)));
    CHECK(!proc_find_exe(cmd, found, sizeof(found)));
    CHECK(!proc_find_exe("evil.bat", found, sizeof(found)));
    const char* args[] = { "a&echo x" };
    ProcOpts o = {};
    o.exe = bat;
    o.args = args;
    o.arg_count = 1;
    o.cwd = dir;
    ProcResult r;
    CHECK(!proc_run(&o, &r));
    CHECKF(!r.started && strstr(r.error, "batch"), "%s", r.error);
    proc_result_free(&r);
    char e[256];
    o.exe = cmd;
    CHECK(!proc_spawn(&o, e, sizeof(e)));
    CHECK(strstr(e, "batch") != nullptr);
    CHECK(!test_exists(dir, "pwned.txt"));
    CHECK(proc_find_exe("git", found, sizeof(found)));      // programs still resolve
}

TEST(test_sec_stderr_cap, "security: stderr kept bounded (head + latest tail)") {
    Vec<char> b = {};
    bool cut = false;
    char chunk[1000];
    for (u32 i = 0; i < 200; ++i) {
        memset(chunk, 'a' + (char)(i % 26), sizeof(chunk));
        proc_append_capped(&b, &cut, chunk, sizeof(chunk), 4096);
        CHECK(b.count <= 4096 && b.data[b.count] == 0);
    }
    CHECK(cut);
    CHECK(b.data[0] == 'a' && strstr(b.data, "[...]"));
    CHECK(b.data[b.count - 1] == 'a' + (199 % 26));     // the latest output is kept
    vec_free(&b);
    // One chunk larger than the cap.
    cut = false;
    Vec<char> big = {};
    char huge[10000];
    for (u32 i = 0; i < sizeof(huge); ++i) huge[i] = (char)('0' + i % 10);
    proc_append_capped(&big, &cut, huge, sizeof(huge), 1000);
    CHECK(big.count <= 1000 && cut && big.data[0] == '0' && big.data[big.count - 1] == '9');
    vec_free(&big);
    // Small outputs untouched.
    Vec<char> s = {};
    bool c2 = false;
    proc_append_capped(&s, &c2, "fatal: x\n", 9, 4096);
    CHECK(!c2 && s.count == 9 && !strcmp(s.data, "fatal: x\n"));
    vec_free(&s);
}

TEST(test_sec_git_env, "security: inherited GIT_DIR / GIT_INDEX_FILE / pathspec env can't redirect git") {
    char a[1024], b[1024], bgit[1100], bidx[1100];
    test_repo("sec_env_a", true, a, sizeof(a));
    test_repo("sec_env_b", true, b, sizeof(b));
    test_write(a, "only-in-a.txt", "a\n");
    test_write(a, "[x].txt", "x\n");
    test_write(a, "x.txt", "plain\n");
    snprintf(bgit, sizeof(bgit), "%s\\.git", b);
    snprintf(bidx, sizeof(bidx), "%s\\.git\\index", b);
    wchar_t w[1100];
    wide_from_utf8(w, 1100, bgit);
    set_env(L"GIT_DIR", w);
    wide_from_utf8(w, 1100, b);
    set_env(L"GIT_WORK_TREE", w);
    wide_from_utf8(w, 1100, bidx);
    set_env(L"GIT_INDEX_FILE", w);
    set_env(L"GIT_GLOB_PATHSPECS", L"1");
    set_env(L"GIT_EXTERNAL_DIFF", L"calc.exe");

    char top[1024];
    const char* args[] = { "rev-parse", "--show-toplevel" };
    Err err = {};
    CHECK(git_out_line(a, args, 2, top, sizeof(top), &err));
    CHECKF(strstr(top, "sec_env_a") != nullptr, "toplevel %s", top);
    GitStatus st = {};
    CHECK(git_status(a, nullptr, &st, &err));
    bool seen = false;
    for (u32 i = 0; i < st.entries.count; ++i) seen |= !strcmp(git_status_str(&st, st.entries.data[i].path), "only-in-a.txt");
    CHECK(seen);
    git_status_free(&st);
    // Literal pathspecs still work with GIT_GLOB_PATHSPECS=1 inherited (git refuses the combination otherwise), and
    // stage exactly "[x].txt", not x.txt.
    const char* p[] = { "[x].txt" };
    CHECKF(git_stage_paths(a, p, 1, &err), "%s", err.msg);
    Vec<char> out = {};
    test_git_out(a, &out, "diff", "--cached", "--name-only", nullptr);
    CHECKF(out.data && !strcmp(out.data, "[x].txt"), "%s", out.data ? out.data : "");
    vec_free(&out);
    // Repository b untouched.
    Vec<char> bout = {};
    set_env(L"GIT_DIR", nullptr);
    set_env(L"GIT_WORK_TREE", nullptr);
    set_env(L"GIT_INDEX_FILE", nullptr);
    set_env(L"GIT_GLOB_PATHSPECS", nullptr);
    set_env(L"GIT_EXTERNAL_DIFF", nullptr);
    test_git_out(b, &bout, "status", "--porcelain", nullptr);
    CHECK(bout.count == 0);
    vec_free(&bout);

    // Duplicate env entries: the caller's (last) one wins, once.
    const char* var[] = { "var", "GIT_AUTHOR_IDENT" };
    const char* env[] = { "GIT_AUTHOR_NAME=first", "GIT_AUTHOR_NAME=second" };
    GitRun g = {};
    g.cwd = a;
    g.args = var;
    g.arg_count = 2;
    g.env = env;
    g.env_count = 2;
    ProcResult r;
    CHECK(git_run(&g, &r));
    CHECKF(r.out.data && !strncmp(r.out.data, "second <", 8), "%s", r.out.data);
    proc_result_free(&r);
}

TEST(test_sec_worktree_paths, "security: deletes / recycles stay inside the working tree") {
    char repo[1024], outside[1024], link[1200];
    test_repo("sec_wt", true, repo, sizeof(repo));
    test_dir("sec_outside", outside, sizeof(outside));
    test_write(outside, "secret.txt", "keep me\n");
    test_write(repo, "dir/ok.txt", "x\n");
    wchar_t w[4096];
    Err err = {};
    CHECK(git_worktree_path_w(repo, "dir/ok.txt", w, 4096, &err));
    CHECK(wcsstr(w, L"\\dir\\ok.txt") != nullptr);
    const char* bad[] = { "../sec_outside/secret.txt", "dir/../../x", "C:/Windows/win.ini", "a:b", ".git/config", "con",
                          "dir\\..\\..\\x", "" };
    for (const char* p : bad) CHECKF(!git_worktree_path_w(repo, p, w, 4096, &err), "accepted %s", p);

    snprintf(link, sizeof(link), "%s\\link", repo);
    if (!make_junction(link, outside)) {
        CHECKF(false, "could not create a junction (error %lu)", GetLastError());
        return;
    }
    CHECK(test_exists(repo, "link/secret.txt"));        // the junction works
    CHECK(!git_worktree_path_w(repo, "link/secret.txt", w, 4096, &err));
    const char* through[] = { "link/secret.txt" };
    CHECK(!git_recycle_paths(repo, through, 1, &err));
    const char* dotdot[] = { "../sec_outside/secret.txt" };
    CHECK(!git_recycle_paths(repo, dotdot, 1, &err));
    // The permanent delete of the Changes view (drives without a Recycle Bin).
    ChgDiscardReq* req = chg_discard_req(repo);
    chg_discard_add(req, "link/secret.txt", nullptr, DFS_UNTRACKED);
    req->permanent = true;
    CHECK(!chg_discard_run(req, &err));
    chg_discard_req_free(req);
    CHECK(test_exists(outside, "secret.txt"));
    // Discarding a path that names a file outside through "..": refused before anything runs.
    GitDiscardFile f = { "../sec_outside/secret.txt", nullptr, DFS_UNTRACKED };
    CHECK(!git_discard_files(repo, &f, 1, &err));
    CHECK(test_exists(outside, "secret.txt"));
}

TEST(test_sec_gitignore_link, "security: .gitignore that is a link is never written through") {
    char repo[1024], outside[1024], link[1200];
    test_repo("sec_ign", true, repo, sizeof(repo));
    test_dir("sec_ign_out", outside, sizeof(outside));
    snprintf(link, sizeof(link), "%s\\.gitignore", repo);
    CHECK(make_junction(link, outside));
    const char* pats[] = { "/build" };
    Err err = {};
    CHECK(!git_ignore_append(repo, pats, 1, &err));
    // A file symlink when the system allows unprivileged ones (Developer Mode); skipped otherwise.
    char repo2[1024], target[1200];
    test_repo("sec_ign2", true, repo2, sizeof(repo2));
    test_write(outside, "victim.txt", "original\n");
    snprintf(target, sizeof(target), "%s\\victim.txt", outside);
    wchar_t wl[1200], wt[1200];
    char l2[1200];
    snprintf(l2, sizeof(l2), "%s\\.gitignore", repo2);
    wide_from_utf8(wl, 1200, l2);
    wide_from_utf8(wt, 1200, target);
    if (CreateSymbolicLinkW(wl, wt, SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        CHECK(!git_ignore_append(repo2, pats, 1, &err));
        Vec<char> v = {};
        CHECK(test_read(outside, "victim.txt", &v) && !strcmp(v.data, "original\n"));
        vec_free(&v);
    }
    // A plain .gitignore still works.
    char repo3[1024];
    test_repo("sec_ign3", true, repo3, sizeof(repo3));
    CHECKF(git_ignore_append(repo3, pats, 1, &err), "%s", err.msg);
    CHECK(test_exists(repo3, ".gitignore"));
}

TEST(test_sec_clone_urls, "security: clone / remote refuse command transports and options") {
    char dir[1024], dest[1200], repo[1024];
    test_dir("sec_clone", dir, sizeof(dir));
    snprintf(dest, sizeof(dest), "%s\\dest", dir);
    const char* urls[] = { "ext::sh -c touch% pwned", "fd::3", "--upload-pack=touch pwned", "-x" };
    for (const char* u : urls) {
        GitCloneOpts o = {};
        o.url = u;
        o.dir = dest;
        GitOpResult res = {};
        Err err = {};
        CHECKF(!git_clone(&o, nullptr, &res, &err), "clone %s", u);
        CHECK(res.fail == GF_ERROR && strstr(err.msg, "invalid URL"));
    }
    CHECK(!test_exists(dir, "dest"));
    test_repo("sec_remote", true, repo, sizeof(repo));
    GitOpResult res = {};
    Err err = {};
    CHECK(!git_remote_add(repo, "x", "ext::calc", &res, &err));
    CHECK(!git_remote_set_url(repo, "origin", "ext::calc", false, &res, &err));
    // A clone that fails on a destination it didn't create leaves it alone (the existing file stays).
    test_write(dir, "existing/keep.txt", "keep\n");
    char existing[1200];
    snprintf(existing, sizeof(existing), "%s\\existing", dir);
    GitCloneOpts o = {};
    o.url = "C:\\does-not-exist\\nothing.git";
    o.dir = existing;
    CHECK(!git_clone(&o, nullptr, &res, &err));
    CHECK(test_exists(dir, "existing/keep.txt"));
}

TEST(test_sec_gh_api_args, "security: gh api refuses option-like paths / bad hosts / methods") {
    struct Case { const char* host; const char* method; const char* path; };
    const Case cases[] = {
        { nullptr, nullptr, "--hostname=evil.com" },
        { nullptr, nullptr, "" },
        { nullptr, nullptr, "repos/o/r\nX" },
        { "evil.com --flag", nullptr, "user" },
        { "-x", nullptr, "user" },
        { nullptr, "GET --paginate", "user" },
        { nullptr, "post", "user" },
    };
    for (const Case& c : cases) {
        GhApiCall call = {};
        call.host = c.host;
        call.method = c.method;
        call.path = c.path;
        ProcResult r;
        u32 status = 0;
        CHECK(!gh_api(&call, &r, &status));
        CHECKF(!r.started && strstr(r.error, "invalid"), "%s", r.error);
        proc_result_free(&r);
    }
}

TEST(test_sec_parsers_hostile, "security: parsers survive hostile output") {
    // Deep JSON nesting is an error, not a stack overflow.
    Vec<char> deep = {};
    for (u32 i = 0; i < 100000; ++i) vec_push(&deep, '[');
    JsonDoc d = {};
    CHECK(!json_parse(&d, deep.data, deep.count));
    json_free(&d);
    vec_free(&deep);
    // Integer overflows in a hunk header / progress line.
    DiffFile f = {};
    Err err = {};
    const char* hunk = "diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -99999999999,1 +1,4294967296 @@\n-a\n+b\n";
    CHECK(!diff_parse(hunk, strlen(hunk), nullptr, &f, &err));
    diff_file_free(&f);
    const char* hunk2 = "diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1,4294967295 +1,4294967295 @@\n a\n";
    CHECK(!diff_parse(hunk2, strlen(hunk2), nullptr, &f, &err));      // ends inside the hunk
    diff_file_free(&f);
    GitProgressLine pl;
    const char* prog = "Receiving objects: 99999999999999999999999% (18446744073709551617/1), done.";
    CHECK(git_progress_parse_line(prog, (u32)strlen(prog), &pl));
    CHECK(pl.percent <= 100);

    // Random bytes plus fragments of real formats through every parser: no crash, no hang.
    static const char* frags[] = {
        "\x1e", "\0", "\n", "\r", "\"", "\\", "{", "}", "[", "]", ":", ",", "1 .M N... 100644 100644 100644 ",
        "2 R. N... 100644 100644 100644 a b R100 ", "u UU N... ", "? ", "# branch.ab +1 -2", "# branch.head ",
        "diff --git a/", " b/", "@@ -1,2 +1,2 @@", "+", "-", " ", "\\ No newline", "rename from ", "Binary files ",
        "refs/heads/", "refs/remotes/", "HEAD -> ", "tag: ", ", ", "origin\t", " (fetch)", " (push)",
        ":100644 100644 ", "R100", "\"login\":", "\"name\":", "\"hosts\":", "\"check_runs\":", "\"statuses\":",
        "\"state\":", "null", "true", "123456789012345678901234567890", "\\u0000", "\\ud800", "remote: ", "%",
        "Logged in to ", "\xff\xfe", "\xC3", "a/\303\244", "\"a\\303\\244\"", "\t",
    };
    for (u32 round = 0; round < 300; ++round) {
        Vec<char> buf = {};
        const u32 parts = 1 + rnd() % 200;
        for (u32 i = 0; i < parts; ++i) {
            if (rnd() % 3 == 0) {
                const char c = (char)(rnd() & 0xFF);
                vec_push(&buf, c);
            } else {
                const char* s = frags[rnd() % ARRAY_COUNT(frags)];
                const u32 n = s[0] ? (u32)strlen(s) : 1;
                for (u32 k = 0; k < n; ++k) vec_push(&buf, s[k]);
            }
        }
        vec_push(&buf, '\0');
        const char* t = buf.data;
        const u32 n = buf.count - 1;
        Err e = {};
        GitStatus st = {};
        git_status_parse(t, n, &st, &e);
        git_status_free(&st);
        GitLog lg = {};
        git_log_parse(t, n, (round & 1) != 0, &lg, &e);
        git_log_free(&lg);
        GitRefs rf = {};
        git_branches_parse(t, n, &rf, &e);
        git_refs_free(&rf);
        GitTags tg = {};
        git_tags_parse(t, n, &tg, &e);
        git_tags_free(&tg);
        GitRemotes rm = {};
        git_remotes_parse(t, n, &rm, &e);
        git_remotes_free(&rm);
        GitIdentity id;
        git_identity_parse(t, n, &id);
        Vec<GitCommitFile> files = {};
        Vec<char> text = {};
        git_diff_tree_parse(t, n, &files, &text, &e);
        vec_free(&files);
        vec_free(&text);
        DiffSet ds = {};
        diff_parse_all(t, n, nullptr, &ds, &e);
        diff_set_free(&ds);
        git_progress_parse_line(t, n, &pl);
        GhRepoList rl = {};
        gh_repos_parse(t, n, &rl, &e);
        gh_repo_list_free(&rl);
        GhRepoInfo ri = {};
        gh_repo_info_parse(t, n, &ri, &e);
        GhOrgList ol = {};
        gh_orgs_parse(t, n, &ol, &e);
        gh_org_list_free(&ol);
        GhUser us = {};
        gh_user_parse(t, n, &us, &e);
        GhPull pr = {};
        gh_pulls_parse(t, n, &pr, &e);
        GhChecks ck = {};
        gh_checks_parse_runs(t, n, &ck, &e);
        gh_checks_free(&ck);
        GhChecks cs = {};
        gh_checks_parse_status(t, n, &cs, &e);
        gh_checks_free(&cs);
        GhAuthStatus as = {};
        gh_auth_parse_json(t, n, &as, &e);
        gh_auth_free(&as);
        GhAuthStatus at = {};
        gh_auth_parse_text(t, n, &at, &e);
        gh_auth_free(&at);
        GhRemoteUrl url;
        gh_remote_url_parse(t, &url);
        for (u32 pos = 0, s0, e0; gh_json_next_value(t, n, &pos, &s0, &e0);) CHECK(e0 <= n && s0 <= e0);
        vec_free(&buf);
    }
}

TEST(test_sec_tag_shadows_branch, "security: a fetched tag named like a branch never replaces it") {
    char dir[1024];
    test_repo("sec_tagshadow", true, dir, sizeof(dir));
    test_write(dir, "b.txt", "branch\n");
    test_git(dir, "switch", "-q", "-c", "feat", nullptr);
    test_git(dir, "add", "--", "b.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "branch work", nullptr);
    test_git(dir, "switch", "-q", "main", nullptr);
    test_git(dir, "switch", "-q", "-c", "evil", nullptr);
    test_write(dir, "evil.txt", "evil\n");
    test_git(dir, "add", "--", "evil.txt", nullptr);
    test_git(dir, "commit", "-q", "-m", "evil", nullptr);
    test_git(dir, "tag", "feat", nullptr);                  // "feat" also names this commit
    test_git(dir, "switch", "-q", "main", nullptr);
    char full[600];
    CHECK(!strcmp(git_branch_ref(dir, "feat", full, sizeof(full)), "refs/heads/feat"));
    CHECK(!strcmp(git_branch_ref(dir, "evil", full, sizeof(full)), "evil"));     // not shadowed: short (merge messages)
    CHECK(!strcmp(git_branch_ref(dir, "refs/tags/feat", full, sizeof(full)), "refs/tags/feat"));
    CHECK(!strcmp(git_branch_ref(dir, "nope", full, sizeof(full)), "nope"));
    u32 ahead = 0, behind = 0;
    Err err = {};
    CHECKF(git_ahead_behind(dir, "main", "feat", &ahead, &behind, &err) && ahead == 0 && behind == 1, "%u %u %s", ahead, behind, err.msg);
    GitOpResult res;
    CHECKF(git_merge(dir, "feat", &res, &err), "merge: %s", err.msg);
    CHECK(test_exists(dir, "b.txt") && !test_exists(dir, "evil.txt"));
    char head[256];
    CHECK(git_head_branch(dir, head, sizeof(head)) && !strcmp(head, "main"));
    test_git(dir, "tag", "main", "evil", nullptr);           // symbolic-ref --short would now say "heads/main"
    CHECK(git_head_branch(dir, head, sizeof(head)) && !strcmp(head, "main"));
}
