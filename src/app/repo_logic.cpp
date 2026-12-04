#include "app/repo_logic.h"
#include <ctype.h>
#include <string.h>

bool repo_gate_request(RepoRefreshGate* g) {
    if (g->in_flight) {
        g->pending = true;
        return false;
    }
    g->in_flight = true;
    return true;
}

bool repo_gate_done(RepoRefreshGate* g) {
    g->in_flight = false;
    if (!g->pending) return false;
    g->pending = false;
    g->in_flight = true;
    return true;
}

void repo_gate_reset(RepoRefreshGate* g) { *g = {}; }

void repo_debounce_event(RepoDebounce* d, f64 now) {
    d->last_event = now;
    d->armed = true;
}

bool repo_debounce_fire(RepoDebounce* d, f64 now, f64 quiet) {
    if (!d->armed || now - d->last_event < quiet) return false;
    d->armed = false;
    return true;
}

f64 repo_debounce_wait(const RepoDebounce* d, f64 now, f64 quiet) {
    if (!d->armed) return -1.0;
    const f64 w = d->last_event + quiet - now;
    return w > 0.0 ? w : 0.0;
}

// Case-insensitive compare of `s` (up to its end or a separator) with `word`.
static bool seg_is(const char* s, const char* word) {
    u32 i = 0;
    for (; word[i]; ++i)
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)word[i])) return false;
    return s[i] == 0 || s[i] == '/' || s[i] == '\\';
}

bool repo_watch_relevant(const char* rel) {
    if (!rel || !rel[0]) return false;
    const size_t n = strlen(rel);
    if (n >= 5 && !_stricmp(rel + n - 5, ".lock")) return false;
    // Nested repositories / submodules: their .git internals never matter (their working files do).
    for (const char* p = rel; *p; ++p) {
        const bool start = p == rel || p[-1] == '/' || p[-1] == '\\';
        if (!start || !seg_is(p, ".git")) continue;
        if (p != rel) return false;
        const char* r = p[4] ? p + 5 : p + 4;      // after ".git/"
        if (!r[0]) return false;                    // the .git directory itself
        static const char* const files[] = { "HEAD", "index", "packed-refs", "FETCH_HEAD", "MERGE_HEAD", "CHERRY_PICK_HEAD",
                                             "REVERT_HEAD", "REBASE_HEAD" };
        for (const char* f : files)
            if (!_stricmp(r, f)) return true;
        static const char* const dirs[] = { "refs", "rebase-merge", "rebase-apply", "sequencer" };
        for (const char* d : dirs)
            if (seg_is(r, d)) return true;
        return false;
    }
    return true;
}
