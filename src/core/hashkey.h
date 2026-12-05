#pragma once
// Hash map keys for names / shas / paths a hostile repository chooses (zc/hashmap.h). The library's slot function is
// fixed, so keys from plain hash64 could be precomputed to pile into one probe run (quadratic inserts); these mix
// hash64 with a per-process seed first. Not a secret, just unknown to whoever prepared the data offline.
// Never HM_EMPTY. Use them for every HashMap key derived from untrusted text.
#include "zc/hashmap.h"

u64 key64(const void* data, u64 len);
u64 key64_str(const char* s);
