#include "cli/cli.h"
#include "cli/diff_cli.h"
#include "git/git.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool git_ok(const char* repo, const char* const* args, u32 n) {
    ProcResult r;
    const bool ok = git_simple(repo, args, n, &r);
    proc_result_free(&r);
    return ok;
}

bool cli_in_head(const char* repo, const char* path) {
    char spec[2048];
    snprintf(spec, sizeof(spec), "HEAD:%s", path);
    const char* args[] = { "cat-file", "-e", spec };
    return git_ok(repo, args, ARRAY_COUNT(args));
}

bool cli_in_index(const char* repo, const char* path) {
    const char* args[] = { "--literal-pathspecs", "ls-files", "--error-unmatch", "--", path };
    return git_ok(repo, args, ARRAY_COUNT(args));
}

bool cli_worktree_diff(const char* repo, const char* path, const char* old_path, const DiffOpts* o, DiffFile* out,
                       Err* err) {
    if (!old_path && !cli_in_head(repo, path) && !cli_in_index(repo, path)) return git_diff_untracked(repo, path, o, out, err);
    return git_diff_worktree(repo, path, old_path, o, out, err);
}

bool cli_select_spec(DiffSelection* s, const DiffFile* f, const char* spec, bool by_numbers) {
    const char* p = spec;
    while (*p) {
        char* e;
        const unsigned long a = strtoul(p, &e, 10);
        if (e == p) return false;
        unsigned long b = a;
        p = e;
        if (*p == '-') {
            b = strtoul(p + 1, &e, 10);
            if (e == p + 1) return false;
            p = e;
        }
        if (*p == ',') ++p;
        else if (*p) return false;
        if (b < a) return false;
        for (u32 i = 0; i < f->lines.count; ++i) {
            const DiffLine* l = &f->lines.data[i];
            u32 key = i;
            if (by_numbers) key = l->kind == DL_ADD ? l->new_no : l->kind == DL_DEL ? l->old_no : 0;
            if ((!by_numbers || key) && key >= a && key <= b) diff_sel_set(s, f, i, true);
        }
    }
    return true;
}

static const char* status_name(u8 s) {
    static const char* names[] = { "modified", "added", "deleted", "renamed", "copied", "typechange", "untracked", "conflicted" };
    return s < ARRAY_COUNT(names) ? names[s] : "?";
}

static void print_text(const char* s, u32 n) {
    for (u32 i = 0; i < n; ++i) {
        const u8 c = (u8)s[i];
        if (c == '\r') fputs("\\r", stdout);
        else if (c < 0x20 && c != '\t') printf("\\x%02x", c);
        else fputc(c, stdout);
    }
}

void cli_print_diff(const DiffFile* f) {
    printf("%s %s", status_name(f->status), diff_str(f, f->path));
    if (f->old_path != f->path) printf(" (from %s)", diff_str(f, f->old_path));
    printf("  +%u -%u", f->added, f->removed);
    if (f->old_mode || f->new_mode) printf("  mode %o -> %o", f->old_mode, f->new_mode);
    if (f->binary) printf("  [binary]");
    if (f->too_large) printf("  [too large]");
    if (f->submodule) printf("  [submodule]");
    printf("\n");
    for (u32 i = 0; i < f->lines.count; ++i) {
        const DiffLine* l = &f->lines.data[i];
        static const char kind[] = { ' ', '+', '-', '@', '\\' };
        printf("%5u ", i);
        if (l->kind == DL_HUNK || l->kind == DL_NO_NEWLINE) {
            printf("            ");
        } else {
            if (l->old_no) printf("%5u ", l->old_no);
            else printf("      ");
            if (l->new_no) printf("%5u ", l->new_no);
            else printf("      ");
        }
        if (l->kind != DL_HUNK && l->kind != DL_NO_NEWLINE) printf("%c", l->kind < sizeof(kind) ? kind[l->kind] : '?');
        print_text(diff_str(f, l->text), l->len);
        printf("\n");
    }
}

static const char* k_diff_valued[] = { "--rev", "--rev2", "--old", "-U", "--max-lines", "--max-bytes", nullptr };

CLI_CMD(cmd_diff, "diff", "<repo> <path> [--rev X [--rev2 Y]] [--old P] [-w] [-U n] [--max-lines n] [--max-bytes n]",
        "Parsed diff of one file: working tree vs HEAD (untracked: vs nothing), commit X vs its parent, or X vs Y") {
    const char* repo = cli_positional(argc, argv, 0, k_diff_valued);
    const char* path = cli_positional(argc, argv, 1, k_diff_valued);
    if (!repo || !path) return cli_fail("usage: diff <repo> <path> [--rev X] [-w]");
    if (!cli_need_tools(false)) return 1;
    DiffOpts o = {};
    o.context = -1;
    o.ignore_whitespace = cli_flag(argc, argv, "-w");
    if (const char* u = cli_value(argc, argv, "-U")) o.context = atoi(u);
    if (const char* m = cli_value(argc, argv, "--max-lines")) o.max_lines = (u32)strtoul(m, nullptr, 10);
    if (const char* m = cli_value(argc, argv, "--max-bytes")) o.max_bytes = strtoull(m, nullptr, 10);
    const char* rev = cli_value(argc, argv, "--rev");
    const char* rev2 = cli_value(argc, argv, "--rev2");
    const char* old_path = cli_value(argc, argv, "--old");
    DiffFile f;
    Err err = {};
    bool ok;
    if (rev && rev2) ok = git_diff_revs(repo, rev, rev2, path, old_path, &o, &f, &err);
    else if (rev) ok = git_diff_commit(repo, rev, path, old_path, &o, &f, &err);
    else ok = cli_worktree_diff(repo, path, old_path, &o, &f, &err);
    cli_print_diff(&f);
    diff_file_free(&f);
    if (!ok) return cli_fail("%s", err.msg);
    return 0;
}
