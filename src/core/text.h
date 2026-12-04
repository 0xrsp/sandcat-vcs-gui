#pragma once
// Text helpers shared by the git / gh results (docs/DESIGN.md §5):
//  - string tables: strings appended to one Vec<char>, referenced by u32 offsets; offset 0 is "" (the first add
//    seeds a leading NUL), so a zeroed record reads as empty strings;
//  - string lists: a string table plus the offsets of its items;
//  - byte builders: append to a Vec<char> that stays NUL-terminated (count excludes the NUL);
//  - bounded copies into fixed buffers that never cut a UTF-8 sequence, and a bounded file read.
#include "core/vec.h"

// ---- string tables ----

// Appends s[0..len) + NUL (seeding offset 0 = "" first). Returns the offset; 0 for an empty string or out of memory.
u32 text_add(Vec<char>* text, const char* s, u32 len);
// Same for a NUL-terminated string (null -> 0).
u32 text_add_str(Vec<char>* text, const char* s);
inline const char* text_get(const Vec<char>* text, u32 off) { return off < text->count ? text->data + off : ""; }

// ---- string lists ----

struct StrList {
    Vec<u32> items;         // offsets into text
    Vec<char> text;
};
// Adds a copy of s[0..len); false when out of memory.
bool str_list_add(StrList* l, const char* s, u32 len);
inline const char* str_list_get(const StrList* l, u32 i) { return i < l->items.count ? text_get(&l->text, l->items.data[i]) : ""; }
// Index of the first item equal to s (linear scan), ~0u when absent. Works on any (items, text) pair.
u32 text_list_find(const Vec<u32>* items, const Vec<char>* text, const char* s);
inline bool str_list_contains(const StrList* l, const char* s) { return text_list_find(&l->items, &l->text, s) != ~0u; }
void str_list_free(StrList* l);

// ---- byte builders ----

// Appends s[0..len) and keeps the buffer NUL-terminated; false when out of memory (the buffer is unchanged).
bool text_append(Vec<char>* out, const char* s, u32 len);
bool text_append_str(Vec<char>* out, const char* s);
// Makes sure data[count] is a NUL (an empty buffer gets one too).
void text_terminate(Vec<char>* out);

// ---- fixed buffers ----

// Copies src[0..len) into dst[cap], truncated at a UTF-8 character boundary; always NUL-terminated (cap > 0).
void text_copy(char* dst, u32 cap, const char* src, u32 len);
// Same for a NUL-terminated string (null -> "").
void text_copy_str(char* dst, u32 cap, const char* src);

// ---- files ----

// Reads up to max_bytes of a file (UTF-8 path) into out (NUL-terminated, count excludes the NUL). False when it can't
// be opened or read. *truncated (optional) tells whether the file was longer.
bool text_read_file(const char* path, u32 max_bytes, Vec<char>* out, bool* truncated = nullptr);
