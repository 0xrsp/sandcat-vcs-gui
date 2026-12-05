#include "core/opencheck.h"
#include <string.h>

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

bool eq_ci(const char* s, u32 n, const char* lit) {
    const u32 ln = (u32)strlen(lit);
    if (n != ln) return false;
    for (u32 i = 0; i < n; ++i)
        if (lower(s[i]) != lit[i]) return false;
    return true;
}

// The '.' starting the extension of the last component of `path` (null: none, or nothing after the '.').
const char* ext_dot(const char* path) {
    const char* name = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/' || *p == ':') name = p + 1;
    const char* dot = strrchr(name, '.');
    return dot && dot[1] ? dot : nullptr;
}

}  // namespace

bool path_would_run(const char* path) {
    if (path_opens_as_program(path)) return true;       // also: null / empty, no extension, trailing '.' / ' '
    const char* dot = ext_dot(path);
    if (!dot) return true;
    const char* ext = dot + 1;
    if (ext[0] == '{') return true;     // "name.{CLSID}": the shell resolves the class id, not a file type
    static const char* const k_runs[] = {
        "diagpkg", "diagcfg", "pyzw", "pyo", "sh", "bash", "zsh", "ksh", "csh", "ahk", "au3", "wsb", "vsto", "vsix",
        "doc", "dot", "xls", "xlt", "xla", "xlw", "xlsb", "ppt", "pot", "pps", "ppa", "slk", "iqy", "dqy", "rqy", "one",
        "onepkg",
    };
    const u32 el = (u32)strlen(ext);
    for (const char* r : k_runs)
        if (eq_ci(ext, el, r)) return true;
    return false;
}

bool path_plain_document(const char* path) {
    if (path_would_run(path)) return false;
    static const char* const k_plain[] = {
        "txt", "text", "md", "markdown", "json", "jsonc", "yaml", "yml", "toml", "ini", "cfg", "conf", "log",
        "png", "jpg", "jpeg", "gif", "bmp", "webp", "ico", "tif", "tiff", "pdf",
    };
    const char* ext = ext_dot(path) + 1;
    const u32 el = (u32)strlen(ext);
    for (const char* r : k_plain)
        if (eq_ci(ext, el, r)) return true;
    return false;
}

bool path_ok_for_program(const char* program, const char* path) {
    if (!program || !path) return false;
    const char* base = program;
    for (const char* p = program; *p; ++p)
        if (*p == '\\' || *p == '/' || *p == ':') base = p + 1;
    u32 n = (u32)strlen(base);
    while (n && (base[n - 1] == '.' || base[n - 1] == ' ')) --n;
    if (n > 4 && eq_ci(base + n - 4, 4, ".exe")) n -= 4;
    static const char* const k_reparse[] = {
        "cmd", "powershell", "powershell_ise", "pwsh", "wsl", "bash", "sh", "zsh", "git-bash", "wt",
        "windowsterminal", "conhost",
    };
    bool reparses = false;
    for (const char* r : k_reparse)
        if (eq_ci(base, n, r)) reparses = true;
    if (!reparses) return true;
    for (const u8* p = (const u8*)path; *p; ++p) {
        if (*p < 0x20 || *p == 0x7F || strchr("&|<>^%!;$`'\"(){},@#", *p)) return false;
        // U+2018..U+201F: PowerShell treats the curly single / double quotes like ' and "
        if (p[0] == 0xE2 && p[1] == 0x80 && p[2] >= 0x98 && p[2] <= 0x9F) return false;
    }
    return true;
}
