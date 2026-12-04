#pragma once
// Filterable, grouped list for picker popups (repositories, branches): a text filter on top, section headers
// ("Recent", "Other branches"), keyboard Up / Down / PageUp / PageDown, Enter picks, Esc closes the popup. Draw it
// inside an open popup (BeginPopup); items come from a callback and must be ordered by section.
#include "core/vec.h"
#include "imgui.h"

struct FilterListItem {
    const char* label;          // matched against the filter (case-insensitive substring)
    const char* detail;         // dim text at the right (may be null)
    u8 section;                 // index into FilterListDesc.sections
    u8 icon;                    // UiIcon (widgets.h)
    bool current;               // the current repository / branch: check mark
};

typedef void (*FilterListGetFn)(void* user, u32 index, FilterListItem* out);

struct FilterListDesc {
    u32 count;
    FilterListGetFn get;
    void* user;
    const char* const* sections;    // section titles (null / "" = no header)
    u32 section_count;
    const char* hint;               // filter placeholder ("Filter")
    const char* empty_text;         // nothing matches
    f32 list_height;                // 0 = 14 rows
    // Optional (zero = off; existing positional initializers stay valid):
    void (*menu)(void* user, u32 index);    // right-click on an item: draw its context menu items (inside BeginPopup)
    f32 filter_width;               // filter field width (0 = the list width): room for a button at its right
};

struct FilterListState {            // caller-owned, one per picker
    char filter[256];
    i32 cursor;                     // index into `rows`
    bool focus_filter;              // set by filter_list_reset: focus the filter next frame
    Vec<u32> rows;                  // visible rows: item index, or FILTER_LIST_SECTION | section
    i32 menu_item;                  // item whose context menu is open (-1 none)
};
constexpr u32 FILTER_LIST_SECTION = 0x80000000u;

// The picker popup under a toolbar button (`pos` = its bottom-left): BeginPopup with the pickers' padding / style.
// When true, draw filter_list_draw (+ extras) and call filter_list_end_popup.
bool filter_list_begin_popup(const char* id, ImVec2 pos);
void filter_list_end_popup();
void filter_list_reset(FilterListState* st);    // when the popup opens: clear the filter, focus it
void filter_list_free(FilterListState* st);
// Returns the chosen item index (click / Enter) or -1. Esc closes the current popup.
i32 filter_list_draw(const char* id, FilterListState* st, const FilterListDesc* d, f32 width);
