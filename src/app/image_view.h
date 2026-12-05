#pragma once
// Image diffs (diff_view.h shows them instead of the "binary file" placeholder): the old and new version of a PNG /
// JPEG / GIF / BMP / ICO / TIFF file side by side ("2-up"), as a swipe (drag the divider) or as an onion skin
// (fade between them), with dimensions and file sizes, over a checkerboard for transparency.
//
// Bytes come from git (git_blob_bytes) or the working tree (git_worktree_bytes) on a read task, decoded with WIC on the
// worker (files up to 50 MB, at most 16384 px per side; anything over 4096 px is scaled down for display), then
// uploaded as D3D11 textures on the UI thread. One image pair is cached: the one on screen.
// Repository bytes are untrusted: each file goes only to the Windows built-in decoder of the format its extension
// names (no format sniffing, no installed third-party / Store codecs such as WebP, HEIF or camera RAW).
#include "core/types.h"
#include "imgui.h"

// Where the two versions come from. Strings are copied by image_diff_draw when they change.
struct ImageDiffSrc {
    const char* repo;
    const char* old_rev;            // revision of the old version ("HEAD", "<sha>^", "<stash>^1"); null = none
    const char* old_path;           // null / "" = path (renames: the old name)
    const char* new_rev;            // revision of the new version; null = the working-tree file
    const char* path;
    u32 gen;                        // the caller's generation: a different value reloads (working-tree files change)
};

bool image_is_image_path(const char* path);         // by extension, case-insensitive
// Draws the image diff into `size` at the cursor. `status` (DiffFileStatus) leaves out the missing side: added /
// untracked files have no old version, deleted ones no new version.
void image_diff_draw(const char* id, const ImageDiffSrc* src, u8 status, ImVec2 size);
// Releases the cached textures (shutdown).
void image_diff_free();
void image_diff_set_mode(u32 mode);     // 0 = 2-up, 1 = swipe, 2 = onion skin (dev / scripts)

// main_gui.cpp: the D3D11 device (ID3D11Device*) textures are created on; null before the window exists.
void* gui_d3d_device();
