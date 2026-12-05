#pragma once
// Self-update via libextupdate (0xrsp/sandcat-vcs-gui releases): startup check, prompt modal, Settings controls.
#include "zc/types.h"

// Called once in wWinMain after settings_init, before window creation. Returns true when an earlier update was applied
// and the new version was launched (caller should exit 0 immediately).
bool update_init();
// Called at the end of ui_init once the window exists: attaches HWND for wake notifications and starts the startup
// check when enabled (skipped in --demo / scripted runs).
void update_ui_init(void* hwnd, bool allow_auto_check);
// Called from ui_shutdown before the window is destroyed: detaches HWND.
void update_ui_shutdown();
// Called as the very last call in wWinMain after Sandcat's own shutdown: applies a scheduled update and relaunches.
void update_shutdown();

// Called in ui_poll(): adopts state / progress notifications from libextupdate's worker thread.
bool update_poll();
// Called in ui_busy(): true only while the visible update modal needs frame updates (spinner / indeterminate bar).
bool update_busy();

// Opens the update modal and starts a check ignoring skip_tag (or shows an in-progress download / ready update).
void update_check_now();
// Sets or clears (null / "") the skipped release tag in settings and libextupdate.
void update_set_skip_tag(const char* tag);
// Draws the update modal dialog when open (ui_draw).
void update_draw_dialog();
// Draws a dismissible banner when this run was launched by an update (updated_to).
void update_banners();
// Short status text for Options > Advanced ("" when nothing notable).
void update_status_summary(char* buf, u32 cap);
