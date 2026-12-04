#pragma once
// CI status of one commit: check runs (`GET repos/{o}/{r}/commits/{sha}/check-runs?per_page=100`, --paginate, latest
// run per name) and legacy commit statuses (`GET repos/{o}/{r}/commits/{sha}/status`, latest per context) merged
// into one list with an aggregate. An unknown / unpushed sha (HTTP 404 / 422) is "no checks", not an error.
#include "core/err.h"
#include "core/vec.h"
#include <atomic>

enum GhCheckSource : u8 { GH_CHECK_RUN, GH_CHECK_STATUS };
// Raw GitHub status: check run status, or a legacy status' state when it's pending.
enum GhCheckStatus : u8 { GH_CS_QUEUED, GH_CS_IN_PROGRESS, GH_CS_COMPLETED, GH_CS_PENDING, GH_CS_OTHER };
// Raw conclusion of a completed run / final state of a legacy status.
enum GhConclusion : u8 {
    GH_CC_NONE, GH_CC_SUCCESS, GH_CC_FAILURE, GH_CC_NEUTRAL, GH_CC_CANCELLED, GH_CC_SKIPPED, GH_CC_TIMED_OUT,
    GH_CC_ACTION_REQUIRED, GH_CC_STALE, GH_CC_STARTUP_FAILURE, GH_CC_ERROR, GH_CC_OTHER,
};
// What the UI shows (one check and the whole commit).
enum GhOutcome : u8 { GH_OUT_NONE, GH_OUT_PENDING, GH_OUT_SUCCESS, GH_OUT_FAILURE, GH_OUT_NEUTRAL };

struct GhCheck {
    u32 name;               // check run name / status context (offsets into GhChecks.text)
    u32 app;                // check run app name / status creator login
    u32 description;        // check run output title / status description
    u32 url;                // details_url (else html_url) / target_url
    u32 started_at;         // ISO 8601 ("" if not started); statuses: created_at
    u32 completed_at;       // statuses: updated_at
    u8 source;              // GhCheckSource
    u8 status;              // GhCheckStatus
    u8 conclusion;          // GhConclusion
    u8 outcome;             // GhOutcome
};

struct GhChecks {
    Vec<GhCheck> checks;    // failures first, then pending, success, neutral; by name within each
    Vec<char> text;         // offset 0 = ""
    u8 aggregate;           // GhOutcome: none (no checks) / failure if any / pending if any / success if any / neutral
    u32 n_pending, n_success, n_failure, n_neutral;
};

inline const char* gh_checks_str(const GhChecks* c, u32 off) { return off && off < c->text.count ? c->text.data + off : ""; }
void gh_checks_free(GhChecks* c);
const char* gh_outcome_name(u8 outcome);        // "none" / "pending" / "success" / "failure" / "neutral"

// sha: 4..64 hex digits.
bool gh_checks_get(const char* host, const char* owner, const char* name, const char* sha, std::atomic<bool>* cancel,
                   GhChecks* out, Err* err);
// Parsers (exposed for tests): append to *out; call gh_checks_finish once after the last.
bool gh_checks_parse_runs(const char* json, u32 len, GhChecks* out, Err* err);     // check-runs pages
bool gh_checks_parse_status(const char* json, u32 len, GhChecks* out, Err* err);   // combined status object
void gh_checks_finish(GhChecks* out);       // sort + counts + aggregate
