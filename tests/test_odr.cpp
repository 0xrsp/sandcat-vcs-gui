// ODR guard: every struct / union / class / enum defined at namespace scope (outside anonymous namespaces) must have
// a unique name across src/ and tests/. Same-named types in different files (header / header, header / .cpp,
// .cpp / .cpp) are an ODR violation: inline functions and templates instantiated for them (Vec<Rec>, vec_push<Tok>)
// get merged by the linker and one file silently runs the other's code. Fix: wrap file-local types in
// `namespace { }`, prefix header types by area.
#include "test.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LW_SOURCE_DIR
#define LW_SOURCE_DIR "."
#endif

namespace {

struct OdrTypeDef {
    char name[64];
    char file[160];
    u32 line;
};

bool ident_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

// Copy of `src` with comments, string / character literals and preprocessor lines blanked (newlines kept).
char* strip(const char* src, u64 n) {
    char* out = (char*)malloc(n + 1);
    if (!out) return nullptr;
    u64 i = 0;
    while (i < n) {
        const char c = src[i];
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            while (i < n && src[i] != '\n') out[i++] = ' ';
        } else if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            out[i++] = ' ';
            out[i++] = ' ';
            while (i < n && !(src[i] == '*' && i + 1 < n && src[i + 1] == '/')) {
                out[i] = src[i] == '\n' ? '\n' : ' ';
                ++i;
            }
            for (u32 k = 0; k < 2 && i < n; ++k) out[i++] = ' ';
        } else if (c == '"' || c == '\'') {
            out[i++] = ' ';
            while (i < n && src[i] != c && src[i] != '\n') {
                if (src[i] == '\\' && i + 1 < n) out[i++] = ' ';
                out[i++] = ' ';
            }
            if (i < n) out[i++] = ' ';
        } else if (c == '#') {
            while (i < n && src[i] != '\n') {
                if (src[i] == '\\' && i + 1 < n && src[i + 1] == '\n') {
                    out[i++] = ' ';
                    out[i++] = '\n';
                    continue;
                }
                out[i++] = ' ';
            }
        } else {
            out[i++] = c;
        }
    }
    out[n] = 0;
    return out;
}

enum OdrScope : u8 { SC_NAMESPACE, SC_ANON, SC_OTHER };

void scan_text(const char* s, u64 n, const char* rel, Vec<OdrTypeDef>* defs) {
    u8 stack[256];
    u32 depth = 0;
    u8 pending = SC_OTHER;      // scope kind the next '{' opens
    bool pending_set = false;
    u32 line = 1;
    auto at_ns_scope = [&]() {
        for (u32 k = 0; k < depth && k < ARRAY_COUNT(stack); ++k)
            if (stack[k] != SC_NAMESPACE) return false;
        return true;
    };
    for (u64 i = 0; i < n; ++i) {
        const char c = s[i];
        if (c == '\n') {
            ++line;
            continue;
        }
        if (c == '{') {
            if (depth < ARRAY_COUNT(stack)) stack[depth] = pending_set ? pending : SC_OTHER;
            ++depth;
            pending_set = false;
            continue;
        }
        if (c == '}') {
            if (depth) --depth;
            pending_set = false;
            continue;
        }
        if (c == ';') {
            pending_set = false;
            continue;
        }
        if (!ident_char(c) || (i && ident_char(s[i - 1]))) continue;
        u64 e = i;
        while (e < n && ident_char(s[e])) ++e;
        const u64 len = e - i;
        auto word = [&](const char* w) { return strlen(w) == len && !strncmp(s + i, w, (size_t)len); };
        auto skip_ws = [&](u64 j) {
            while (j < n && (s[j] == ' ' || s[j] == '\t' || s[j] == '\n' || s[j] == '\r')) ++j;
            return j;
        };
        if (word("namespace")) {
            const u64 j = skip_ws(e);
            pending = j < n && s[j] == '{' ? SC_ANON : SC_NAMESPACE;
            pending_set = true;
        } else if (word("extern")) {
            // extern "C" { ... }: the string was blanked, the brace is namespace scope
            const u64 j = skip_ws(e);
            if (j < n && s[j] == '{') {
                pending = SC_NAMESPACE;
                pending_set = true;
            }
        } else if ((word("struct") || word("union") || word("class") || word("enum")) && at_ns_scope() && !pending_set) {
            u64 j = skip_ws(e);
            if (word("enum") && j + 6 < n) {
                const u32 kw = !strncmp(s + j, "class", 5) && !ident_char(s[j + 5])    ? 5
                               : !strncmp(s + j, "struct", 6) && !ident_char(s[j + 6]) ? 6
                                                                                       : 0;
                if (kw) j = skip_ws(j + kw);
            }
            if (j >= n || !ident_char(s[j])) {
                i = e - 1;
                continue;
            }
            const u64 ns = j;
            while (j < n && ident_char(s[j])) ++j;
            const u64 nl = j - ns;
            // definition: NAME [final] [: base / underlying type] {
            while (j < n && s[j] != '{' && s[j] != ';' && s[j] != '(' && s[j] != ')' && s[j] != '=' && s[j] != ',' &&
                   s[j] != '>')
                ++j;
            if (j < n && s[j] == '{' && nl < 63) {
                if (OdrTypeDef* d = vec_push(defs)) {
                    memcpy(d->name, s + ns, (size_t)nl);
                    d->name[nl] = 0;
                    snprintf(d->file, sizeof(d->file), "%s", rel);
                    d->line = line;
                }
                pending = SC_OTHER;
                pending_set = true;     // the type's own body
            }
        }
        i = e - 1;
    }
}

void scan_file(const char* path, const char* rel, Vec<OdrTypeDef>* defs) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return;
    fseek(fp, 0, SEEK_END);
    const long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char* raw = n > 0 ? (char*)malloc((size_t)n + 1) : nullptr;
    const bool got = raw && fread(raw, 1, (size_t)n, fp) == (size_t)n;
    fclose(fp);
    char* s = got ? strip(raw, (u64)n) : nullptr;
    free(raw);
    if (!s) return;
    scan_text(s, (u64)n, rel, defs);
    free(s);
}

void scan_dir(const char* root, const char* rel, Vec<OdrTypeDef>* defs) {
    char pattern[512];
    snprintf(pattern, sizeof(pattern), "%s/%s/*", root, rel);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == '.') continue;
        char sub[256];
        snprintf(sub, sizeof(sub), "%s/%s", rel, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            scan_dir(root, sub, defs);
            continue;
        }
        const char* ext = strrchr(fd.cFileName, '.');
        if (!ext || (strcmp(ext, ".cpp") && strcmp(ext, ".h") && strcmp(ext, ".c"))) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", root, sub);
        scan_file(full, sub, defs);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

// Index of defs sorted by name (insertion sort: a few hundred entries).
u32* sorted_by_name(const Vec<OdrTypeDef>* defs) {
    u32* idx = (u32*)malloc(sizeof(u32) * (defs->count + 1));
    if (!idx) return nullptr;
    for (u32 i = 0; i < defs->count; ++i) {
        u32 j = i;
        while (j && strcmp(defs->data[idx[j - 1]].name, defs->data[i].name) > 0) {
            idx[j] = idx[j - 1];
            --j;
        }
        idx[j] = i;
    }
    return idx;
}

}  // namespace

TEST(test_odr_scanner, "odr: scanner finds namespace-scope types only") {
    const char* src =
        "struct A { int x; };\n"
        "namespace { struct B { int y; }; }\n"
        "namespace lw { enum class C : u8 { X }; }\n"
        "static void f() { struct D { int z; }; }\n"
        "struct E;\n"
        "// struct F { };\n"
        "const char* s = \"struct G { }\";\n"
        "template <class T> struct H { T t; };\n"
        "struct I : A { };\n";
    char* s = strip(src, strlen(src));
    Vec<OdrTypeDef> defs = {};
    scan_text(s, strlen(src), "x.cpp", &defs);
    free(s);
    char names[64] = {};
    for (u32 i = 0; i < defs.count; ++i) strcat_s(names, defs.data[i].name);
    CHECKF(!strcmp(names, "ACHI"), "found '%s'", names);
    vec_free(&defs);
}

TEST(test_odr_unique_types, "odr: unique type names") {
    Vec<OdrTypeDef> defs = {};
    static const char* const dirs[] = { "src", "tests" };
    for (const char* d : dirs) scan_dir(LW_SOURCE_DIR, d, &defs);
    CHECKF(defs.count > 50, "scanned only %u type definitions under %s", defs.count, LW_SOURCE_DIR);
    u32* idx = sorted_by_name(&defs);
    for (u32 i = 0; idx && i + 1 < defs.count; ++i) {
        const OdrTypeDef& a = defs.data[idx[i]];
        const OdrTypeDef& b = defs.data[idx[i + 1]];
        if (strcmp(a.name, b.name) || !strcmp(a.file, b.file)) continue;
        CHECKF(false, "type %s defined in %s:%u and %s:%u", a.name, a.file, a.line, b.file, b.line);
    }
    free(idx);
    vec_free(&defs);
}
