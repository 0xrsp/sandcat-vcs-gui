#include "core/hashkey.h"
#include <windows.h>
#include <string.h>

static u64 mix64(u64 x) {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static u64 make_seed() {
    LARGE_INTEGER t = {};
    QueryPerformanceCounter(&t);
    u64 local = 0;
    return mix64((u64)t.QuadPart ^ ((u64)GetCurrentProcessId() << 32) ^ (u64)(uintptr_t)&local ^ GetTickCount64());
}

static u64 seeded(u64 h) {
    static const u64 seed = make_seed();    // function-local: also right for maps used by static initializers
    const u64 k = mix64(h ^ seed);
    return k == HM_EMPTY ? k - 1 : k;
}

u64 key64(const void* data, u64 len) { return seeded(hash64(data, len)); }
u64 key64_str(const char* s) { return seeded(hash64_str(s ? s : "")); }
