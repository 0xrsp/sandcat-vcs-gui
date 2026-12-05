#include "git/index.h"
#include "core/file.h"
#include "core/pathsafe.h"
#include "git/git.h"
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "shell32.lib")

namespace {

// Runs git with `paths` NUL-separated on stdin (for --pathspec-from-file=- --pathspec-file-nul), pathspecs literal.
bool run_with_paths(const char* repo, const char* const* args, u32 argc, const char* const* paths, u32 count,
                    ProcResult* r) {
    Vec<char> in = {};
    for (u32 i = 0; i < count; ++i) {
        const u32 n = (u32)strlen(paths[i]);
        if (!vec_reserve(&in, in.count + n + 1)) {
            vec_free(&in);
            *r = {};
            snprintf(r->error, sizeof(r->error), "out of memory");
            return false;
        }
        memcpy(in.data + in.count, paths[i], n + 1);
        in.count += n + 1;
    }
    static const char* env[] = { "GIT_LITERAL_PATHSPECS=1" };
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = argc;
    g.stdin_data = (const u8*)in.data;
    g.stdin_size = in.count;
    g.env = env;
    g.env_count = 1;
    const bool ok = git_run(&g, r);
    vec_free(&in);
    return ok;
}

bool paths_valid(const char* const* paths, u32 count, Err* err) {
    for (u32 i = 0; i < count; ++i)
        if (!diff_path_ok(paths[i])) {
            err_set(err, "invalid path: %s", paths[i] ? paths[i] : "(null)");
            return false;
        }
    return true;
}

bool simple_paths(const char* repo, const char* const* args, u32 argc, const char* const* paths, u32 count, Err* err) {
    ProcResult r;
    if (!run_with_paths(repo, args, argc, paths, count, &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    return true;
}

bool rm_cached(const char* repo, const char* const* paths, u32 count, Err* err) {
    if (!count) return true;
    const char* args[] = { "rm", "--cached", "-r", "-q", "--ignore-unmatch", "--pathspec-from-file=-", "--pathspec-file-nul" };
    return simple_paths(repo, args, ARRAY_COUNT(args), paths, count, err);
}

bool apply_patch(const char* repo, const char* const* args, u32 argc, const char* patch, u32 size, Err* err) {
    if (!size) return true;
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = argc;
    g.stdin_data = (const u8*)patch;
    g.stdin_size = size;
    ProcResult r;
    if (!git_run(&g, &r)) {
        git_err(err, &r);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    return true;
}

// A reparse point that names another file system entry (symlink, junction, WSL symlink, ...). Other tags (OneDrive
// placeholders, WOF compression, deduplication) are ordinary files and folders served by their filter.
bool tag_is_link(DWORD tag) { return IsReparseTagNameSurrogate(tag) != 0; }

// Whether the entry at path (a reparse point by its attributes) is a link; true when it can't be told. FindFirstFileW
// on a name without wildcards describes the entry itself (dwReserved0 = its reparse tag) and never follows it.
bool path_is_link(const wchar_t* path) {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(path, &fd);
    if (f == INVALID_HANDLE_VALUE) return true;
    FindClose(f);
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && tag_is_link(fd.dwReserved0);
}

}  // namespace

bool git_worktree_path_w(const char* repo, const char* rel, wchar_t* out, u32 cap, Err* err) {
    if (cap) out[0] = 0;
    if (!repo || !repo[0] || !path_rel_safe(rel)) {
        err_set(err, "refusing the path \"%s\": it does not name a file inside the working tree", rel ? rel : "");
        return false;
    }
    char full[4096];
    const int n = snprintf(full, sizeof(full), "%s\\%s", repo, rel);
    if (n <= 0 || (u32)n >= sizeof(full) || !wide_from_utf8(out, cap, full)) {
        if (cap) out[0] = 0;
        err_set(err, "path too long: %s", rel);
        return false;
    }
    for (wchar_t* c = out; *c; ++c)
        if (*c == L'/') *c = L'\\';
    u32 len = (u32)wcslen(out);
    while (len && out[len - 1] == L'\\') out[--len] = 0;       // "dir/" entries
    // Every folder between the repository and the entry must be a real folder: through a junction / symlink inside
    // the tree, "a/b.txt" would name a file somewhere else. The entry itself may be a link (it is removed, not
    // followed).
    const int wrepo = MultiByteToWideChar(CP_UTF8, 0, repo, -1, nullptr, 0);     // UTF-16 length + 1
    const u32 repo_len = wrepo > 0 ? (u32)wrepo - 1 : len;
    for (u32 i = repo_len + 1; i < len; ++i) {
        if (out[i] != L'\\') continue;
        out[i] = 0;
        const DWORD a = GetFileAttributesW(out);
        const bool link = a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) && path_is_link(out);
        out[i] = L'\\';
        if (a == INVALID_FILE_ATTRIBUTES) break;        // nothing deeper exists
        if (link || !(a & FILE_ATTRIBUTE_DIRECTORY)) {
            err_set(err, "refusing the path \"%s\": a folder on the way is a link", rel);
            out[0] = 0;
            return false;
        }
    }
    return true;
}

u8 git_worktree_open(const char* repo, const char* rel, bool write, void** handle, Err* err) {
    *handle = nullptr;
    wchar_t w[4096];
    if (!git_worktree_path_w(repo, rel, w, ARRAY_COUNT(w), err)) return GWO_ERROR;
    const DWORD access = write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ;
    const DWORD share = write ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    // FILE_FLAG_OPEN_REPARSE_POINT: a link is opened itself, never its target. Without FILE_FLAG_BACKUP_SEMANTICS a
    // folder (or a junction / folder symlink) doesn't open at all.
    HANDLE h = CreateFileW(w, access, share, nullptr, write ? OPEN_ALWAYS : OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        const DWORD a = GetFileAttributesW(w);         // the entry itself, not followed
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) {
            err_set(err, "%s is a folder or a link: not opened", rel);
            return GWO_NOT_FILE;
        }
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) {
            err_set(err, "%s does not exist", rel);
            return GWO_MISSING;
        }
        err_set(err, "cannot open %s (error %lu)", rel, e);
        return GWO_ERROR;
    }
    FILE_ATTRIBUTE_TAG_INFO tag = {};
    if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof(tag))) {
        err_set(err, "cannot open %s (error %lu)", rel, GetLastError());
        CloseHandle(h);
        return GWO_ERROR;
    }
    if ((tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        ((tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && tag_is_link(tag.ReparseTag))) {
        CloseHandle(h);
        err_set(err, "%s is a link or a folder: not followed", rel);
        return GWO_NOT_FILE;
    }
    if (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        // Not a link (OneDrive placeholder, compressed file): open it normally so its filter serves the content.
        CloseHandle(h);
        h = CreateFileW(w, access, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            err_set(err, "cannot open %s (error %lu)", rel, GetLastError());
            return GWO_ERROR;
        }
    }
    *handle = h;
    return GWO_OK;
}

u8 git_worktree_read(const char* repo, const char* rel, u32 max_bytes, Vec<char>* out, bool* truncated, Err* err) {
    out->count = 0;
    if (truncated) *truncated = false;
    void* hv = nullptr;
    const u8 res = git_worktree_open(repo, rel, false, &hv, err);
    if (res != GWO_OK) return res;
    HANDLE h = (HANDLE)hv;
    bool ok = vec_reserve(out, 1);
    while (ok) {
        if (out->count >= max_bytes) {
            char probe;
            DWORD got = 0;
            if (truncated && ReadFile(h, &probe, 1, &got, nullptr) && got) *truncated = true;
            break;
        }
        u32 want = max_bytes - out->count;
        if (want > 1u << 20) want = 1u << 20;
        DWORD got = 0;
        if (!vec_reserve(out, out->count + want + 1) || !ReadFile(h, out->data + out->count, want, &got, nullptr)) {
            ok = false;
            break;
        }
        if (!got) break;
        out->count += got;
    }
    CloseHandle(h);
    if (!ok) {
        out->count = 0;
        err_set(err, "cannot read %s", rel);
        return GWO_ERROR;
    }
    out->data[out->count] = 0;
    return GWO_OK;
}

bool git_worktree_write(const char* repo, const char* rel, const char* data, u32 len, Err* err) {
    void* hv = nullptr;
    if (git_worktree_open(repo, rel, true, &hv, err) != GWO_OK) return false;
    HANDLE h = (HANDLE)hv;
    DWORD done = 0;
    const bool ok = SetEndOfFile(h) && (!len || (WriteFile(h, data, len, &done, nullptr) && done == len));
    if (!ok) err_set(err, "cannot write %s (error %lu)", rel, GetLastError());
    CloseHandle(h);
    return ok;
}

bool git_stage_paths(const char* repo, const char* const* paths, u32 count, Err* err) {
    if (!count) return true;        // never `git add -A` without pathspecs (= everything)
    if (!paths_valid(paths, count, err)) return false;
    const char* args[] = { "add", "-A", "--pathspec-from-file=-", "--pathspec-file-nul" };
    return simple_paths(repo, args, ARRAY_COUNT(args), paths, count, err);
}

bool git_unstage_paths(const char* repo, const char* const* paths, u32 count, Err* err) {
    if (!count) return true;
    if (!paths_valid(paths, count, err)) return false;
    const char* args[] = { "reset", "-q", "--pathspec-from-file=-", "--pathspec-file-nul" };
    ProcResult r;
    if (run_with_paths(repo, args, ARRAY_COUNT(args), paths, count, &r)) {
        proc_result_free(&r);
        return true;
    }
    Err first;
    git_err(&first, &r);
    proc_result_free(&r);
    if (!diff_head_unborn(repo)) {
        if (err) *err = first;
        return false;
    }
    return rm_cached(repo, paths, count, err);      // no HEAD yet: unstaging = removing from the index
}

bool git_index_apply_patch(const char* repo, const char* patch, u32 size, Err* err) {
    const char* args[] = { "apply", "--cached", "--recount", "--whitespace=nowarn", "-" };
    return apply_patch(repo, args, ARRAY_COUNT(args), patch, size, err);
}

bool git_worktree_apply_patch(const char* repo, const char* patch, u32 size, bool reverse, Err* err) {
    const char* fwd[] = { "apply", "--recount", "--whitespace=nowarn", "-" };
    const char* rev[] = { "apply", "-R", "--recount", "--whitespace=nowarn", "-" };
    return reverse ? apply_patch(repo, rev, ARRAY_COUNT(rev), patch, size, err)
                   : apply_patch(repo, fwd, ARRAY_COUNT(fwd), patch, size, err);
}

bool git_index_prepare_commit(const char* repo, const GitIndexEntry* files, u32 count, Err* err) {
    Vec<const char*> reset = {}, add = {};
    Vec<char> patch = {}, one = {};
    bool ok = true;
    for (u32 i = 0; ok && i < count; ++i) {
        const GitIndexEntry* e = &files[i];
        const bool has_old = e->old_path && e->old_path[0] && strcmp(e->old_path, e->path);
        vec_push(&reset, e->path);
        if (has_old) vec_push(&reset, e->old_path);
        if (e->state == DSS_ALL) {
            vec_push(&add, e->path);
            if (has_old) vec_push(&add, e->old_path);
        } else if (e->state == DSS_PARTIAL) {
            if (!e->diff || !e->sel) {
                err_set(err, "%s: partial selection without a diff", e->path);
                ok = false;
                break;
            }
            ok = patch_build_stage(e->diff, e->sel, &one, err);
            if (ok && one.count && vec_reserve(&patch, patch.count + one.count + 1)) {
                memcpy(patch.data + patch.count, one.data, one.count);
                patch.count += one.count;
                patch.data[patch.count] = 0;
            }
        }
    }
    if (ok) ok = paths_valid(reset.data, reset.count, err);
    if (ok) ok = git_unstage_paths(repo, reset.data, reset.count, err);
    if (ok) ok = git_stage_paths(repo, add.data, add.count, err);
    if (ok) ok = git_index_apply_patch(repo, patch.data, patch.count, err);
    vec_free(&reset);
    vec_free(&add);
    vec_free(&patch);
    vec_free(&one);
    return ok;
}

bool git_recycle_paths(const char* repo, const char* const* paths, u32 count, Err* err) {
    if (!paths_valid(paths, count, err)) return false;
    Vec<wchar_t> list = {};     // double-NUL-terminated list of full paths
    wchar_t w[4096];
    for (u32 i = 0; i < count; ++i) {
        if (!git_worktree_path_w(repo, paths[i], w, ARRAY_COUNT(w), err)) {
            vec_free(&list);
            return false;
        }
        if (GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES) continue;
        const u32 n = (u32)wcslen(w);
        if (!vec_reserve(&list, list.count + n + 2)) {
            err_set(err, "out of memory");
            vec_free(&list);
            return false;
        }
        memcpy(list.data + list.count, w, (n + 1) * sizeof(wchar_t));
        list.count += n + 1;
    }
    if (!list.count) return true;
    vec_push(&list, L'\0');
    SHFILEOPSTRUCTW op = {};
    op.wFunc = FO_DELETE;
    op.pFrom = list.data;
    // ALLOWUNDO = Recycle Bin. WANTNUKEWARNING: if a file can't be recycled, the shell asks instead of silently
    // deleting it for good.
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT | FOF_WANTNUKEWARNING;
    const int rc = SHFileOperationW(&op);
    vec_free(&list);
    if (rc != 0 || op.fAnyOperationsAborted) {
        err_set(err, "could not move the files to the Recycle Bin (error 0x%x)", (unsigned)rc);
        return false;
    }
    return true;
}

bool git_discard_files(const char* repo, const GitDiscardFile* files, u32 count, Err* err) {
    Vec<const char*> recycle = {}, uncache = {}, restore = {};
    for (u32 i = 0; i < count; ++i) {
        const GitDiscardFile* f = &files[i];
        const bool has_old = f->old_path && f->old_path[0] && strcmp(f->old_path, f->path);
        switch (f->status) {
        case DFS_UNTRACKED:
            vec_push(&recycle, f->path);
            break;
        case DFS_ADDED:
        case DFS_COPIED:
            vec_push(&recycle, f->path);
            vec_push(&uncache, f->path);
            break;
        case DFS_RENAMED:
            vec_push(&recycle, f->path);
            vec_push(&uncache, f->path);
            if (has_old) vec_push(&restore, f->old_path);
            break;
        default:
            vec_push(&restore, f->path);
        }
    }
    bool ok = paths_valid(restore.data, restore.count, err) && paths_valid(uncache.data, uncache.count, err);
    // Recycle first: if that fails nothing else has changed.
    if (ok) ok = git_recycle_paths(repo, recycle.data, recycle.count, err);
    if (ok) ok = rm_cached(repo, uncache.data, uncache.count, err);
    if (ok && restore.count) {
        const char* args[] = { "restore", "--source=HEAD", "--staged", "--worktree", "--pathspec-from-file=-",
                               "--pathspec-file-nul" };
        ok = simple_paths(repo, args, ARRAY_COUNT(args), restore.data, restore.count, err);
    }
    vec_free(&recycle);
    vec_free(&uncache);
    vec_free(&restore);
    return ok;
}

bool git_discard_lines(const char* repo, const DiffFile* f, const DiffSelection* s, Err* err) {
    Vec<char> patch = {};
    bool ok = patch_build_discard(f, s, &patch, err);
    if (ok) ok = git_worktree_apply_patch(repo, patch.data, patch.count, true, err);
    vec_free(&patch);
    return ok;
}

bool git_ignore_pattern_for_path(const char* path, char* out, u32 cap) {
    if (!cap) return false;
    u32 n = 0;
    auto put = [&](char c) {
        if (n + 1 < cap) out[n] = c;
        ++n;
    };
    put('/');
    const u32 len = (u32)strlen(path);
    u32 trail = len;
    while (trail && path[trail - 1] == ' ') --trail;
    for (u32 i = 0; i < len; ++i) {
        const char c = path[i];
        if (c == '*' || c == '?' || c == '[' || c == '\\' || (i >= trail && c == ' ')) put('\\');
        put(c);
    }
    out[n < cap ? n : cap - 1] = 0;
    return n < cap;
}

bool git_ignore_append(const char* repo, const char* const* patterns, u32 count, Err* err) {
    // A .gitignore checked out as a symlink (core.symlinks) could point anywhere: git_worktree_open refuses links, so
    // appending never writes to a file outside the repository.
    void* hv = nullptr;
    if (git_worktree_open(repo, ".gitignore", true, &hv, err) != GWO_OK) return false;
    HANDLE h = (HANDLE)hv;
    // Existing content: line style, final newline, patterns already there.
    Vec<char> cur = {};
    LARGE_INTEGER sz;
    bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart < 0x10000000;
    if (ok && sz.QuadPart) {
        ok = vec_reserve(&cur, (u32)sz.QuadPart + 1);
        u32 got = 0;
        while (ok && got < (u32)sz.QuadPart) {
            DWORD n = 0;
            if (!ReadFile(h, cur.data + got, (u32)sz.QuadPart - got, &n, nullptr) || !n) break;
            got += n;
        }
        cur.count = got;
    }
    if (!ok) {
        CloseHandle(h);
        vec_free(&cur);
        err_set(err, "cannot read .gitignore");
        return false;
    }
    bool crlf = false;
    for (u32 i = 0; i + 1 < cur.count; ++i)
        if (cur.data[i] == '\r' && cur.data[i + 1] == '\n') {
            crlf = true;
            break;
        }
    const char* nl = crlf ? "\r\n" : "\n";
    auto has_line = [](const Vec<char>& v, const char* pat) {
        const u32 pl = (u32)strlen(pat);
        for (u32 b = 0; b < v.count;) {
            u32 e = b;
            while (e < v.count && v.data[e] != '\n') ++e;
            u32 le = e;
            if (le > b && v.data[le - 1] == '\r') --le;
            if (le - b == pl && memcmp(v.data + b, pat, pl) == 0) return true;
            b = e + 1;
        }
        return false;
    };
    Vec<char> add = {};
    auto put = [&](const char* s) {
        const u32 n = (u32)strlen(s);
        if (vec_reserve(&add, add.count + n + 1)) {
            memcpy(add.data + add.count, s, n);
            add.count += n;
        }
    };
    if (cur.count && cur.data[cur.count - 1] != '\n') put(nl);
    const u32 base = add.count;
    for (u32 i = 0; i < count; ++i) {
        const char* p = patterns[i];
        if (!p || !p[0] || strchr(p, '\n') || strchr(p, '\r') || has_line(cur, p) || has_line(add, p)) continue;
        put(p);
        put(nl);
    }
    if (add.count == base) add.count = 0;      // nothing new: leave the file as it is
    DWORD written = 0;
    LARGE_INTEGER zero = {};
    if (add.count && (!SetFilePointerEx(h, zero, nullptr, FILE_END) ||
                      !WriteFile(h, add.data, add.count, &written, nullptr) || written != add.count)) {
        err_set(err, "cannot write .gitignore (error %lu)", GetLastError());
        ok = false;
    }
    CloseHandle(h);
    vec_free(&cur);
    vec_free(&add);
    return ok;
}
