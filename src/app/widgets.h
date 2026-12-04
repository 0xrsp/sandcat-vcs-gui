#pragma once
// Small custom widgets shared by the views (docs/DESIGN.md §6.6). Everything is drawn with the theme palette and
// sized with ui_px (DPI scale * zoom), so every theme and DPI looks the same. Larger widgets have their own files:
// file_list.h, diff_view.h, filter_list.h, modal.h.
#include "app/theme.h"

f32 ui_scale();                             // DPI * zoom: layout sizes are given in 100 % pixels
f32 ui_px(f32 v);                           // v * ui_scale(), rounded to whole pixels
ImU32 ui_col(ImVec4 c);                     // ImGui::ColorConvertFloat4ToU32

// ---- icons -----------------------------------------------------------------------------------------
enum UiIcon : u8 {
    ICON_REPO, ICON_BRANCH, ICON_SYNC, ICON_PUSH, ICON_PULL, ICON_PUBLISH, ICON_CHEVRON_DOWN, ICON_CHEVRON_RIGHT,
    ICON_CHECK, ICON_X, ICON_DOT, ICON_INFO, ICON_WARN, ICON_ERROR, ICON_FOLDER, ICON_PLUS, ICON_CLONE, ICON_FILE,
    ICON_SEARCH, ICON_COMMIT, ICON_CI, ICON_COUNT
};
// Vector icon centered on `c`, `size` tall (stroke scales with it).
void ui_icon(ImDrawList* dl, u8 icon, ImVec2 c, f32 size, ImU32 col);

// ---- checkboxes, badges, paths ------------------------------------------------------------------------
enum CheckState : u8 { CHECK_OFF, CHECK_ON, CHECK_MIXED };
void ui_draw_check(ImDrawList* dl, ImVec2 min, f32 size, u8 state, bool hovered);
// A tri-state checkbox item at the cursor (`size` 0 = default). True when clicked.
bool ui_checkbox_tri(const char* id, u8 state, f32 size = 0.0f);

// Status badge: a small rounded square with the status glyph (BadgeKind), at `min`, `size` square.
void ui_status_badge(ImDrawList* dl, ImVec2 min, f32 size, u8 badge);
const char* ui_badge_name(u8 badge);        // "Modified", "Added", ...
// A repository-relative path as dim directory + bright file name, cut from the left ("…/dir/name") to fit `max_w`.
// Returns the width drawn.
f32 ui_path_text(ImDrawList* dl, ImVec2 pos, f32 max_w, const char* path, ImU32 dir_col, ImU32 name_col);
// Text cut at the right with "…" to fit max_w (single line). Returns the width drawn.
f32 ui_text_ellipsis(ImDrawList* dl, ImVec2 pos, f32 max_w, const char* text, ImU32 col);

// A user / repository string (branch, tag, remote, file name) for use inside an ImGui label (MenuItem, Selectable,
// Button, RadioButton, Checkbox): "##" there would hide the rest of the label and change its ID, so a zero-width
// space (U+200B, in Inter) goes between consecutive '#'. Display is unchanged. Returns buf.
const char* ui_label_esc(const char* s, char* buf, u32 cap);

// "just now", "5 minutes ago", "3 days ago", "on 2026-01-31" (unix seconds; 0 = "never").
const char* ui_time_ago(i64 unix_seconds, char* buf, u32 cap);
// Compact relative time for dense rows: "now", "5m", "3h", "2d", "3w", "4mo", "2y" (0 = "-").
const char* ui_time_short(i64 unix_seconds, char* buf, u32 cap);

// ---- toolbar, tabs, splitter -----------------------------------------------------------------------------
struct UiToolbarButton {
    const char* id;
    const char* title;          // small dim line ("Current repository")
    const char* value;          // main line ("owner/name")
    u8 icon;                    // UiIcon
    bool dropdown;              // chevron at the right
    bool open;                  // its popup is open: drawn pressed
    bool disabled;
    f32 progress;               // >= 0: a progress bar along the bottom (sync button while running)
};
bool ui_toolbar_button(const UiToolbarButton* b, ImVec2 size);
// Equal-width tabs across the available width with an underline under the selected one; `counts` (optional) shows
// a pill after a label when non-zero. True when *sel changed.
bool ui_tabs(const char* id, const char* const* labels, const u32* counts, u32 count, u8* sel);
// Vertical splitter grab between two panes at the cursor, `height` tall. Drags *width (in 100 % pixels, clamped).
// True while dragging.
bool ui_splitter(const char* id, f32* width, f32 min_w, f32 max_w, f32 height);

// ---- banners, empty states, buttons --------------------------------------------------------------------
enum BannerKind : u8 { BANNER_INFO, BANNER_SUCCESS, BANNER_WARN, BANNER_ERROR };
constexpr i32 BANNER_CLOSE = -2;
// Full-width one-line strip (theme_banner_height): icon, text cut with "…" (the full text in a tooltip), up to 3 small
// action buttons, optional close. Returns the clicked action index, BANNER_CLOSE, or -1.
i32 ui_banner(const char* id, u8 kind, const char* text, const char* const* actions, u32 action_count, bool closable);
// Centered empty state in the available region: icon, title, wrapped text, then a column of wide action buttons
// (label + optional hotkey text). Returns the clicked button or -1.
struct UiEmptyAction {
    const char* label;
    const char* detail;         // dim second line, may be null
    const char* keys;           // hotkey text at the right, may be null
    u8 icon;
};
i32 ui_empty_state(u8 icon, const char* title, const char* text, const UiEmptyAction* actions, u32 action_count);

// ---- dialog forms ----------------------------------------------------------------------------------------------
void ui_form_label(const char* text);       // field label (medium weight), a little space above when not first
void ui_form_hint(const char* text);        // dim wrapped text
void ui_form_gap();                         // vertical space between field groups
// Icon (BannerKind colour) + wrapped text, e.g. validation results under a field.
void ui_form_note(u8 kind, const char* text);
// Full-width text field with a "Choose..." button at its right. True when the button was pressed.
bool ui_path_field(const char* id, const char* hint, char* buf, u32 cap);
// A small round spinner (indeterminate work) at the cursor, `size` tall; keeps frames coming via tasks_busy.
void ui_spinner(f32 size);

enum ProgressButtonResult : u8 { PROGBTN_NONE, PROGBTN_CLICKED, PROGBTN_CANCEL };
// A button that turns into a progress bar while `busy` (fraction < 0 = indeterminate) with a cancel x at the right.
u8 ui_progress_button(const char* id, const char* label, ImVec2 size, bool busy, f32 fraction, const char* busy_text);

// ---- commit message ----------------------------------------------------------------------------------------
struct CommitMsg {
    char summary[512];
    char description[16384];
};
struct CommitMsgOpts {
    const char* branch;         // "Commit to <branch>"
    u32 file_count;             // selected files (0 = "Commit to ..." without a count)
    bool can_commit;            // something selected, no operation running
    bool busy;                  // a commit is running
    bool amend;                 // "Amend last commit"
    bool focus_summary;         // put the keyboard focus into the summary this frame
};
// Commit summary field `width` wide with the soft-limit counter (50 / 72) inside its frame at the right.
bool ui_summary_input(const char* id, const char* hint, char* buf, u32 cap, f32 width);
f32 ui_commit_message_height();
// Summary (soft limits 50 / 72 shown as a counter), description, primary commit button. True when the user asked to
// commit (button, or Ctrl+Enter inside the box) and the summary is not empty.
bool ui_commit_message(CommitMsg* m, const CommitMsgOpts* o);
