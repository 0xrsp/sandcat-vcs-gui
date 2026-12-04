#include "core/text.h"
#include "core/file.h"
#include <windows.h>
#include <string.h>

u32 text_add(Vec<char>* text, const char* s, u32 len) {
    if (text->count == 0) {
        if (!vec_reserve(text, 256)) return 0;
        text->data[text->count++] = 0;
    }
    if (!len || !s) return 0;
    if (text->count > 0xFFFFFFFEu - len) return 0;
    if (!vec_reserve(text, text->count + len + 1)) return 0;
    const u32 off = text->count;
    memcpy(text->data + off, s, len);
    text->data[off + len] = 0;
    text->count += len + 1;
    return off;
}

u32 text_add_str(Vec<char>* text, const char* s) { return text_add(text, s, s ? (u32)strlen(s) : 0); }

bool str_list_add(StrList* l, const char* s, u32 len) {
    const u32 off = text_add(&l->text, s, len);
    return (off || !len) && vec_push(&l->items, off);
}

u32 text_list_find(const Vec<u32>* items, const Vec<char>* text, const char* s) {
    for (u32 i = 0; i < items->count; ++i)
        if (!strcmp(text_get(text, items->data[i]), s)) return i;
    return ~0u;
}

void str_list_free(StrList* l) {
    vec_free(&l->items);
    vec_free(&l->text);
}

bool text_append(Vec<char>* out, const char* s, u32 len) {
    if (out->count > 0xFFFFFFFEu - len || !vec_reserve(out, out->count + len + 1)) return false;
    if (len) memcpy(out->data + out->count, s, len);
    out->count += len;
    out->data[out->count] = 0;
    return true;
}

bool text_append_str(Vec<char>* out, const char* s) { return text_append(out, s, s ? (u32)strlen(s) : 0); }

void text_terminate(Vec<char>* out) {
    if (vec_reserve(out, out->count + 1)) out->data[out->count] = 0;
}

void text_copy(char* dst, u32 cap, const char* src, u32 len) {
    if (!cap) return;
    if (!src) len = 0;
    if (len >= cap) {
        len = cap - 1;
        while (len && ((u8)src[len] & 0xC0) == 0x80) --len;     // don't split a UTF-8 sequence
    }
    if (len) memcpy(dst, src, len);
    dst[len] = 0;
}

void text_copy_str(char* dst, u32 cap, const char* src) {
    if (!cap) return;
    text_copy(dst, cap, src, src ? (u32)strnlen(src, cap) : 0);
}

bool text_read_file(const char* path, u32 max_bytes, Vec<char>* out, bool* truncated) {
    out->count = 0;
    if (truncated) *truncated = false;
    const u32 wcap = (u32)strlen(path) + 1;
    wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * wcap);
    if (!w) return false;
    const bool conv = wide_from_utf8(w, wcap, path) > 0;
    HANDLE h = conv ? CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)
                    : INVALID_HANDLE_VALUE;
    free(w);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = vec_reserve(out, 1);
    while (ok) {
        if (out->count >= max_bytes) {
            char probe;
            DWORD got = 0;
            if (truncated && ReadFile(h, &probe, 1, &got, nullptr) && got) *truncated = true;
            break;
        }
        u32 want = max_bytes - out->count;
        if (want > 1u << 20) want = 1u << 20;
        if (!vec_reserve(out, out->count + want + 1)) {
            ok = false;
            break;
        }
        DWORD got = 0;
        if (!ReadFile(h, out->data + out->count, want, &got, nullptr)) {
            ok = false;
            break;
        }
        if (!got) break;
        out->count += got;
    }
    CloseHandle(h);
    if (ok) out->data[out->count] = 0;
    else out->count = 0;
    return ok;
}
