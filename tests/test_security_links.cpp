// Security regression tests: working-tree links (junctions, symlinks checked out with core.symlinks) are never
// followed when the app reads or writes a working file (docs/SECURITY.md). File symlinks need Developer Mode
// (unprivileged symlinks); without it those cases are skipped and only the junction cases run.
#include "test.h"
#include "app/toolbar_logic.h"
#include "core/file.h"
#include "git/diff.h"
#include "git/index.h"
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

// dir\rel as a file symlink -> target; false when the system doesn't allow unprivileged symlinks (no Developer Mode).
bool make_file_symlink(const char* dir, const char* rel, const char* target8) {
    char link8[1200];
    wchar_t l[1200], t[1200];
    snprintf(link8, sizeof(link8), "%s\\%s", dir, rel);
    if (!wide_from_utf8(l, 1200, link8) || !wide_from_utf8(t, 1200, target8)) return false;
    return CreateSymbolicLinkW(l, t, SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
}

bool file_is(const char* dir, const char* rel, const char* text) {
    Vec<char> v = {};
    const bool ok = test_read(dir, rel, &v) && v.data && !strcmp(v.data, text);
    vec_free(&v);
    return ok;
}

void set_text(Vec<char>* v, const char* s) {
    const u32 n = (u32)strlen(s);
    v->count = 0;
    if (!vec_reserve(v, n + 1)) return;
    memcpy(v->data, s, n + 1);
    v->count = n;
}

const char* k_markers = "a\n<<<<<<< ours\nx\n=======\ny\n>>>>>>> theirs\n";

}  // namespace

TEST(test_secl_worktree_rw, "security: working-tree read / write helpers never follow links") {
    char repo[1024], outside[1024], link[1200];
    test_repo("secl_rw", true, repo, sizeof(repo));
    test_dir("secl_rw_out", outside, sizeof(outside));
    test_write(outside, "victim.txt", "original\n");
    Err err = {};
    Vec<char> v = {};
    // Plain files: missing, created, replaced, read back.
    CHECK(git_worktree_read(repo, "new.txt", 1024, &v, nullptr, &err) == GWO_MISSING);
    CHECKF(git_worktree_write(repo, "new.txt", "one\ntwo\n", 8, &err), "%s", err.msg);
    CHECKF(git_worktree_write(repo, "new.txt", "3\n", 2, &err), "%s", err.msg);
    CHECK(file_is(repo, "new.txt", "3\n"));
    bool trunc = false;
    CHECK(git_worktree_read(repo, "new.txt", 1, &v, &trunc, &err) == GWO_OK && v.count == 1 && trunc);
    CHECK(git_worktree_read(repo, "new.txt", 1024, &v, &trunc, &err) == GWO_OK && !strcmp(v.data, "3\n") && !trunc);
    CHECK(git_worktree_read(repo, "../secl_rw_out/victim.txt", 1024, &v, nullptr, &err) == GWO_ERROR);
    // A junction on the way: refused, nothing written outside.
    snprintf(link, sizeof(link), "%s\\lnk", repo);
    CHECK(make_junction(link, outside));
    CHECK(test_exists(repo, "lnk/victim.txt"));         // the junction works
    CHECK(git_worktree_read(repo, "lnk/victim.txt", 1024, &v, nullptr, &err) == GWO_ERROR);
    CHECK(!git_worktree_write(repo, "lnk/victim.txt", "evil\n", 5, &err));
    CHECK(!git_worktree_write(repo, "lnk/new.txt", "evil\n", 5, &err));
    CHECK(!test_exists(outside, "new.txt"));
    // The junction itself: a link / folder, not a file.
    CHECK(git_worktree_read(repo, "lnk", 1024, &v, nullptr, &err) == GWO_NOT_FILE);
    CHECK(!git_worktree_write(repo, "lnk", "evil\n", 5, &err));
    // A file symlink (Developer Mode): neither read nor written through.
    char target[1200];
    snprintf(target, sizeof(target), "%s\\victim.txt", outside);
    if (make_file_symlink(repo, "sym.txt", target)) {
        CHECK(git_worktree_read(repo, "sym.txt", 1024, &v, nullptr, &err) == GWO_NOT_FILE && !v.count);
        CHECK(!git_worktree_write(repo, "sym.txt", "evil\n", 5, &err));
    }
    CHECK(file_is(outside, "victim.txt", "original\n"));
    vec_free(&v);
}

TEST(test_secl_settings_gitignore, "security: repository settings never read / write a .gitignore link") {
    char repo[1024], outside[1024], link[1200];
    test_repo("secl_set", true, repo, sizeof(repo));
    test_dir("secl_set_out", outside, sizeof(outside));
    test_write(outside, "victim.txt", "original\n");
    Err err = {};
    // .gitignore as a junction: loads (other settings still work), flagged as a link, never written.
    snprintf(link, sizeof(link), "%s\\.gitignore", repo);
    CHECK(make_junction(link, outside));
    TbRepoSettings was = {}, want = {};
    CHECKF(tb_settings_load(repo, &was, &err), "%s", err.msg);
    CHECK(was.gitignore_link && !was.gitignore.count);
    CHECK(tb_settings_load(repo, &want, &err));
    set_text(&want.gitignore, "evil\n");
    CHECK(!tb_settings_apply(repo, &was, &want, &err));
    was.gitignore_link = false;         // even if the caller lost the flag, the write itself refuses the link
    CHECK(!tb_settings_apply(repo, &was, &want, &err));
    CHECK(file_is(outside, "victim.txt", "original\n"));
    // .gitignore as a file symlink to a user file (Developer Mode): its content is never shown, never replaced.
    char repo2[1024], target[1200];
    test_repo("secl_set2", true, repo2, sizeof(repo2));
    snprintf(target, sizeof(target), "%s\\victim.txt", outside);
    if (make_file_symlink(repo2, ".gitignore", target)) {
        TbRepoSettings w2 = {}, x2 = {};
        CHECKF(tb_settings_load(repo2, &w2, &err), "%s", err.msg);
        CHECK(w2.gitignore_link && !w2.gitignore.count);
        CHECK(tb_settings_load(repo2, &x2, &err));
        set_text(&x2.gitignore, "evil\n");
        CHECK(!tb_settings_apply(repo2, &w2, &x2, &err));
        w2.gitignore_link = false;
        CHECK(!tb_settings_apply(repo2, &w2, &x2, &err));
        const char* pats[] = { "/build" };
        CHECK(!git_ignore_append(repo2, pats, 1, &err));
        CHECK(file_is(outside, "victim.txt", "original\n"));
        tb_settings_free(&w2);
        tb_settings_free(&x2);
    }
    // A plain .gitignore still loads and saves.
    char repo3[1024];
    test_repo("secl_set3", true, repo3, sizeof(repo3));
    test_write(repo3, ".gitignore", "a/\n");
    TbRepoSettings p = {}, q = {};
    CHECKF(tb_settings_load(repo3, &p, &err), "%s", err.msg);
    CHECK(!p.gitignore_link && p.gitignore.count && !strcmp(p.gitignore.data, "a/\n"));
    CHECK(tb_settings_load(repo3, &q, &err));
    set_text(&q.gitignore, "b/\n");
    CHECKF(tb_settings_apply(repo3, &p, &q, &err), "%s", err.msg);
    CHECK(file_is(repo3, ".gitignore", "b/\n"));
    tb_settings_free(&was);
    tb_settings_free(&want);
    tb_settings_free(&p);
    tb_settings_free(&q);
}

TEST(test_secl_read_working_files, "security: conflict markers / image bytes never read through a link") {
    char repo[1024], outside[1024], link[1200];
    test_repo("secl_read", true, repo, sizeof(repo));
    test_dir("secl_read_out", outside, sizeof(outside));
    test_write(outside, "m.txt", k_markers);
    test_write(repo, "plain.txt", k_markers);
    Err err = {};
    u32 markers = 0;
    Vec<u8> bytes = {};
    // Plain files still work.
    CHECKF(git_conflict_markers(repo, "plain.txt", 0, &markers, &err) && markers == 1, "%s", err.msg);
    CHECKF(git_worktree_bytes(repo, "plain.txt", 0, &bytes, &err) && bytes.count == strlen(k_markers), "%s", err.msg);
    vec_free(&bytes);
    // A junction on the way: refused.
    snprintf(link, sizeof(link), "%s\\lnk", repo);
    CHECK(make_junction(link, outside));
    CHECK(test_exists(repo, "lnk/m.txt"));
    markers = 7;
    CHECK(!git_conflict_markers(repo, "lnk/m.txt", 0, &markers, &err) && markers == 0);
    CHECK(!git_worktree_bytes(repo, "lnk/m.txt", 0, &bytes, &err) && !bytes.count);
    // The entry itself a junction: no markers to count, no bytes.
    CHECK(git_conflict_markers(repo, "lnk", 0, &markers, &err) && markers == 0);
    CHECK(!git_worktree_bytes(repo, "lnk", 0, &bytes, &err));
    // A conflicted file checked out as a symlink (Developer Mode): never opened through.
    char target[1200];
    snprintf(target, sizeof(target), "%s\\m.txt", outside);
    if (make_file_symlink(repo, "sym.txt", target)) {
        markers = 7;
        CHECKF(git_conflict_markers(repo, "sym.txt", 0, &markers, &err) && markers == 0, "%s", err.msg);
        CHECK(!git_worktree_bytes(repo, "sym.txt", 0, &bytes, &err) && !bytes.count);
    }
    // Missing files still fail as before.
    CHECK(!git_conflict_markers(repo, "missing.txt", 0, &markers, &err));
    CHECK(!git_worktree_bytes(repo, "missing.txt", 0, &bytes, &err));
    vec_free(&bytes);
}
