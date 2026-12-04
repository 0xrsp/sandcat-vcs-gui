#pragma once
// Pure parts of the repository session (app/repo.*), unit-tested without ImGui (tests/test_repo_session.cpp):
// refresh coalescing, debouncing of file-system events, and which changed paths matter.
#include "core/types.h"

// At most one refresh in flight plus one pending: a trigger while one runs only marks it pending, and when it ends
// the pending one starts (so the snapshot always ends up newer than the last trigger, never two at once).
struct RepoRefreshGate {
    bool in_flight;
    bool pending;
};
bool repo_gate_request(RepoRefreshGate* g);     // true: start a refresh now
bool repo_gate_done(RepoRefreshGate* g);        // the running one ended; true: start the pending one now
void repo_gate_reset(RepoRefreshGate* g);       // another repository: forget both

// File-system events fire a refresh after `quiet` seconds without another event.
struct RepoDebounce {
    f64 last_event;
    bool armed;
};
void repo_debounce_event(RepoDebounce* d, f64 now);
bool repo_debounce_fire(RepoDebounce* d, f64 now, f64 quiet);     // true once per burst, when quiet enough
f64 repo_debounce_wait(const RepoDebounce* d, f64 now, f64 quiet);  // seconds until it may fire (< 0: not armed)

// Whether a change at `rel` (relative to the working tree root, '/' or '\\') can change the snapshot: any working
// file, but inside .git/ only HEAD, index, packed-refs, refs/, FETCH_HEAD, MERGE_HEAD, CHERRY_PICK_HEAD, REVERT_HEAD
// and the rebase / sequencer state; never *.lock files or nested repositories' .git internals.
bool repo_watch_relevant(const char* rel);
