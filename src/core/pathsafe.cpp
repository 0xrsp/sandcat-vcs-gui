#include "core/pathsafe.h"
#include "core/file.h"
#include <windows.h>
#include <shlwapi.h>
#include <string.h>

#pragma comment(lib, "shlwapi.lib")

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

bool eq_ci(const char* s, u32 n, const char* lit) {
    const u32 ln = (u32)strlen(lit);
    if (n != ln) return false;
    for (u32 i = 0; i < n; ++i)
        if (lower(s[i]) != lit[i]) return false;
    return true;
}

// CON, PRN, AUX, NUL, COM0-9, LPT0-9 (also with superscript 1-3), CONIN$, CONOUT$: before the first '.', trailing
// spaces ignored ("nul .txt" is NUL too).
bool is_device_name(const char* s, u32 n) {
    u32 base = 0;
    while (base < n && s[base] != '.') ++base;
    while (base && s[base - 1] == ' ') --base;
    if (eq_ci(s, base, "con") || eq_ci(s, base, "prn") || eq_ci(s, base, "aux") || eq_ci(s, base, "nul") ||
        eq_ci(s, base, "conin$") || eq_ci(s, base, "conout$"))
        return true;
    if (base >= 4 && (eq_ci(s, 3, "com") || eq_ci(s, 3, "lpt"))) {
        if (base == 4 && s[3] >= '0' && s[3] <= '9') return true;
        // superscript one / two / three: C2 B9, C2 B2, C2 B3
        if (base == 5 && (u8)s[3] == 0xC2 && ((u8)s[4] == 0xB9 || (u8)s[4] == 0xB2 || (u8)s[4] == 0xB3)) return true;
    }
    return false;
}

// ".git", and its 8.3 short name "git~1" (git's own protectNTFS rules).
bool is_git_dir_name(const char* s, u32 n) {
    if (eq_ci(s, n, ".git")) return true;
    if (n >= 5 && eq_ci(s, 4, "git~")) {
        for (u32 i = 4; i < n; ++i)
            if (s[i] < '0' || s[i] > '9') return false;
        return true;
    }
    return false;
}

bool component_ok(const char* s, u32 n) {
    if (!n) return false;
    if ((n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.')) return false;
    for (u32 i = 0; i < n; ++i) {
        const u8 c = (u8)s[i];
        if (c < 0x20 || c == 0x7F || c == ':' || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*')
            return false;
    }
    if (s[n - 1] == '.' || s[n - 1] == ' ') return false;
    return !is_device_name(s, n);
}

}  // namespace

bool path_rel_safe(const char* rel) {
    if (!rel || !rel[0] || rel[0] == '/') return false;
    if (strchr(rel, '\\')) return false;
    for (const char* p = rel;;) {
        const char* e = strchr(p, '/');
        const u32 n = e ? (u32)(e - p) : (u32)strlen(p);
        if (!component_ok(p, n) || is_git_dir_name(p, n)) return false;
        if (!e) return true;
        p = e + 1;
        if (!*p) return true;       // "dir/": a directory entry (untracked folders)
    }
}

bool path_abs_safe(const char* path) {
    if (!path) return false;
    const char* p;
    const auto sep = [](char c) { return c == '\\' || c == '/'; };
    if (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':' && sep(path[2])) {
        p = path + 3;
    } else if (sep(path[0]) && sep(path[1])) {
        if (path[2] == '?' || path[2] == '.' || sep(path[2]) || !path[2]) return false;     // \\?\, \\.\ device paths
        p = path + 2;
    } else {
        return false;
    }
    while (*p) {
        const char* e = p;
        while (*e && !sep(*e)) ++e;
        const u32 n = (u32)(e - p);
        if (n && !component_ok(p, n)) return false;
        p = *e ? e + 1 : e;
    }
    return true;
}

bool path_opens_as_program(const char* path) {
    if (!path || !path[0]) return true;
    const u32 len = (u32)strlen(path);
    if (path[len - 1] == '.' || path[len - 1] == ' ' || path[len - 1] == '\\' || path[len - 1] == '/') return true;
    const char* name = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/' || *p == ':') name = p + 1;
    const char* dot = strrchr(name, '.');
    if (!dot || !dot[1]) return true;
    static const char* const k_runs[] = {
        "exe", "com", "bat", "cmd", "ps1", "psm1", "psd1", "ps1xml", "vbs", "vbe", "js", "jse", "wsf", "wsh", "ws",
        "msc", "msi", "msp", "mst", "scr", "pif", "lnk", "url", "hta", "cpl", "jar", "reg", "application", "appref-ms",
        "gadget", "library-ms", "search-ms", "searchconnector-ms", "settingcontent-ms", "diagcab", "chm", "inf", "scf",
        "website", "xll", "py", "pyw", "pyz", "pyc", "rb", "pl", "appx", "msix", "appxbundle", "msixbundle",
        "appinstaller", "iso", "img", "vhd", "vhdx", "docm", "dotm", "xlsm", "xltm", "xlam", "pptm", "potm", "ppam",
        "ppsm", "sldm", "accde", "mde", "sys", "dll", "ocx", "drv", "shb", "shs", "xbap", "mcl", "theme", "themepack",
        "desktopthemepack", "msh", "msh1", "msh2", "mshxml", "msh1xml", "msh2xml", "plg", "printerexport", "pssc",
        "rdp", "cer", "crt", "der", "partial", "ins", "isp", "its", "jnlp", "ade", "adp", "ksh", "sct", "wcx", "wpc",
    };
    const char* ext = dot + 1;
    const u32 el = (u32)strlen(ext);
    for (const char* r : k_runs)
        if (eq_ci(ext, el, r)) return true;
    wchar_t w[64];
    if (el + 2 >= ARRAY_COUNT(w) || !wide_from_utf8(w, ARRAY_COUNT(w), dot)) return true;
    return AssocIsDangerous(w) != FALSE;
}

bool url_web_safe(const char* url) {
    if (!url) return false;
    const char* host;
    if (!_strnicmp(url, "https://", 8)) host = url + 8;
    else if (!_strnicmp(url, "http://", 7)) host = url + 7;
    else return false;
    if (!host[0] || host[0] == '/' || host[0] == '.' || host[0] == '-' || host[0] == '@' || host[0] == ':') return false;
    for (const char* p = url; *p; ++p) {
        const u8 c = (u8)*p;
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '<' || c == '>' || c == '\\' || c == '^' || c == '`' ||
            c == '{' || c == '|' || c == '}')
            return false;
    }
    return strlen(url) < 8192;
}
