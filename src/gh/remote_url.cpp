#include "gh/remote_url.h"
#include <stdio.h>
#include <string.h>

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

static bool name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
}

static bool valid_segment(const char* s, u32 len, bool is_name) {
    if (len == 0 || len > 100) return false;
    for (u32 i = 0; i < len; ++i)
        if (!name_char(s[i])) return false;
    if (s[0] == '.' && (len == 1 || (len == 2 && s[1] == '.'))) return false;
    if (!is_name && s[0] == '-') return false;
    return true;
}

bool gh_valid_owner(const char* s) { return s && valid_segment(s, (u32)strnlen(s, 128), false); }
bool gh_valid_name(const char* s) { return s && valid_segment(s, (u32)strnlen(s, 128), true); }

static bool valid_host_n(const char* s, u32 len) {
    if (len == 0 || len > 253 || s[0] == '.' || s[0] == '-' || s[len - 1] == '.') return false;
    for (u32 i = 0; i < len; ++i) {
        const char c = lower(s[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) return false;
        if (c == '.' && i + 1 < len && s[i + 1] == '.') return false;
    }
    return true;
}

static bool parse_port(const char* s, u32 len, u16* out) {
    if (len == 0 || len > 5) return false;
    u32 v = 0;
    for (u32 i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (u32)(s[i] - '0');
    }
    if (v == 0 || v > 65535) return false;
    *out = (u16)v;
    return true;
}

bool gh_valid_host(const char* s) {
    if (!s) return false;
    const u32 len = (u32)strnlen(s, 300);
    const char* colon = (const char*)memchr(s, ':', len);
    if (!colon) return valid_host_n(s, len);
    u16 port;
    return valid_host_n(s, (u32)(colon - s)) && parse_port(colon + 1, (u32)(s + len - colon - 1), &port);
}

static bool starts_with_ci(const char* s, const char* prefix) {
    for (; *prefix; ++s, ++prefix)
        if (lower(*s) != *prefix) return false;
    return true;
}

// "owner/name[.git][/]" -> out->owner / name.
static bool parse_path(const char* p, u32 len, GhRemoteUrl* out) {
    if (len && p[len - 1] == '/') --len;
    const char* slash = (const char*)memchr(p, '/', len);
    if (!slash) return false;
    const u32 olen = (u32)(slash - p);
    const char* n = slash + 1;
    u32 nlen = (u32)(p + len - n);
    if (memchr(n, '/', nlen)) return false;     // extra segments: /tree/main, /pulls, ...
    if (nlen >= 4 && starts_with_ci(n + nlen - 4, ".git")) nlen -= 4;     // "owner/.git" -> empty name: rejected
    if (!valid_segment(p, olen, false) || !valid_segment(n, nlen, true)) return false;
    if (olen >= sizeof(out->owner) || nlen >= sizeof(out->name)) return false;
    memcpy(out->owner, p, olen);
    out->owner[olen] = 0;
    memcpy(out->name, n, nlen);
    out->name[nlen] = 0;
    return true;
}

static bool set_host(const char* h, u32 len, GhRemoteUrl* out) {
    if (!valid_host_n(h, len) || len >= sizeof(out->host)) return false;
    for (u32 i = 0; i < len; ++i) out->host[i] = lower(h[i]);
    out->host[len] = 0;
    return true;
}

bool gh_remote_url_parse(const char* url, GhRemoteUrl* out) {
    *out = {};
    if (!url) return false;
    u32 len = (u32)strnlen(url, 4096);
    if (len >= 4096) return false;
    while (len && (url[0] == ' ' || url[0] == '\t')) ++url, --len;
    while (len && (url[len - 1] == ' ' || url[len - 1] == '\t' || url[len - 1] == '\r' || url[len - 1] == '\n')) --len;
    for (u32 i = 0; i < len; ++i)
        if ((u8)url[i] <= 0x20 || url[i] == '\\') return false;

    bool ok = false;
    const char* sep = len >= 3 ? strstr(url, "://") : nullptr;
    if (sep && (u32)(sep - url) + 3 <= len) {
        const char* rest = sep + 3;
        if (starts_with_ci(url, "https://")) out->kind = GH_URL_HTTPS;
        else if (starts_with_ci(url, "http://")) out->kind = GH_URL_HTTP;
        else if (starts_with_ci(url, "ssh://") || starts_with_ci(url, "git+ssh://") || starts_with_ci(url, "ssh+git://")) out->kind = GH_URL_SSH;
        else if (starts_with_ci(url, "git://")) out->kind = GH_URL_GIT;
        else return false;
        const char* end = url + len;
        // The authority ends at the first '/', '?' or '#' (as git / curl read it): "https://evil#@github.com/o/r"
        // goes to evil, so it must not parse as github.com.
        const char* path = rest;
        while (path < end && *path != '/' && *path != '?' && *path != '#') ++path;
        if (path == end || *path != '/') return false;
        // userinfo: everything up to the last '@' of the authority (passwords are dropped here, never kept).
        const char* host = rest;
        for (const char* a = rest; a < path; ++a)
            if (*a == '@') host = a + 1;
        const char* colon = (const char*)memchr(host, ':', (size_t)(path - host));
        const char* host_end = colon ? colon : path;
        if (colon && !parse_port(colon + 1, (u32)(path - colon - 1), &out->port)) { *out = {}; return false; }
        if (!set_host(host, (u32)(host_end - host), out)) { *out = {}; return false; }
        ++path;
        u32 plen = (u32)(end - path);
        if (out->kind == GH_URL_HTTPS || out->kind == GH_URL_HTTP) {
            for (u32 i = 0; i < plen; ++i)
                if (path[i] == '?' || path[i] == '#') { plen = i; break; }
        }
        ok = parse_path(path, plen, out);
    } else {
        // scp-like: [user@]host:path, no '/' before the ':'.
        const char* colon = (const char*)memchr(url, ':', len);
        if (!colon) return false;
        const char* host = url;
        for (const char* a = url; a < colon; ++a) {
            if (*a == '/') return false;
            if (*a == '@') host = a + 1;
        }
        const u32 hlen = (u32)(colon - host);
        if (hlen < 2) return false;     // "C:/repo" is a Windows path
        out->kind = GH_URL_SCP;
        if (!set_host(host, hlen, out)) { *out = {}; return false; }
        const char* path = colon + 1;
        u32 plen = (u32)(url + len - path);
        if (plen && path[0] == '/') ++path, --plen;
        ok = parse_path(path, plen, out);
    }
    if (!ok) {
        *out = {};
        return false;
    }
    if ((out->kind == GH_URL_SSH || out->kind == GH_URL_SCP) && !strcmp(out->host, "ssh.github.com")) {
        strcpy_s(out->host, "github.com");
        out->port = 0;
    }
    return true;
}

bool gh_url_encode(const char* s, bool keep_slash, char* out, u32 cap) {
    static const char hex[] = "0123456789ABCDEF";
    u32 n = 0;
    for (; s && *s; ++s) {
        const u8 c = (u8)*s;
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                           c == '.' || c == '_' || c == '~' || (keep_slash && c == '/');
        if (plain) {
            if (n + 1 >= cap) return false;
            out[n++] = (char)c;
        } else {
            if (n + 3 >= cap) return false;
            out[n++] = '%';
            out[n++] = hex[c >> 4];
            out[n++] = hex[c & 15];
        }
    }
    if (n >= cap) return false;
    out[n] = 0;
    return true;
}

static const char* host_or_default(const char* host) { return host && host[0] ? host : "github.com"; }

static bool fmt_ok(int n, u32 cap) { return n > 0 && (u32)n < cap; }

static bool repo_args_ok(const char* host, const char* owner, const char* name) {
    return gh_valid_host(host) && gh_valid_owner(owner) && gh_valid_name(name);
}

bool gh_url_https_clone(const char* host, const char* owner, const char* name, char* out, u32 cap) {
    host = host_or_default(host);
    if (!cap || !repo_args_ok(host, owner, name)) return false;
    return fmt_ok(snprintf(out, cap, "https://%s/%s/%s.git", host, owner, name), cap);
}

bool gh_url_ssh_clone(const char* host, const char* owner, const char* name, char* out, u32 cap) {
    host = host_or_default(host);
    if (!cap || !repo_args_ok(host, owner, name) || strchr(host, ':')) return false;
    return fmt_ok(snprintf(out, cap, "git@%s:%s/%s.git", host, owner, name), cap);
}

bool gh_url_html(const char* host, const char* owner, const char* name, char* out, u32 cap) {
    host = host_or_default(host);
    if (!cap || !repo_args_ok(host, owner, name)) return false;
    return fmt_ok(snprintf(out, cap, "https://%s/%s/%s", host, owner, name), cap);
}

bool gh_url_compare(const char* host, const char* base_owner, const char* name, const char* base,
                    const char* head_owner, const char* branch, char* out, u32 cap) {
    host = host_or_default(host);
    if (!cap || !repo_args_ok(host, base_owner, name) || !gh_valid_owner(head_owner) || !base || !base[0] ||
        !branch || !branch[0])
        return false;
    char ebase[1024], ebranch[1024];
    if (!gh_url_encode(base, true, ebase, sizeof(ebase)) || !gh_url_encode(branch, true, ebranch, sizeof(ebranch)))
        return false;
    return fmt_ok(snprintf(out, cap, "https://%s/%s/%s/compare/%s...%s:%s?expand=1", host, base_owner, name, ebase,
                           head_owner, ebranch),
                  cap);
}
