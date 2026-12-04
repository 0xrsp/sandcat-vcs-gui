#pragma once
// Error convention of every git / gh layer function (docs/DESIGN.md §5):
//     bool git_something(const char* repo, ..., Result* out, Err* err);
// returns false on failure with a user-facing message in err->msg (err may be null when the caller doesn't care).
// The message is what the GUI shows in its error dialog: git's / gh's own words, not a paraphrase.
#include "core/types.h"

struct Err {
    char msg[1024];
};

void err_set(Err* e, const char* fmt, ...) PRINTF_FMT(2, 3);     // no-op when e is null
inline void err_clear(Err* e) {
    if (e) e->msg[0] = 0;
}

// Progress of a long operation (clone, fetch, push, ...): called from a worker thread, often; keep it cheap.
// fraction 0..1 (negative = indeterminate), text = one line such as "Receiving objects 45% (450/1000)".
typedef void (*ProgressFn)(void* user, f32 fraction, const char* text);
