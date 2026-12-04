#include "test.h"
#include "core/text.h"
#include <string.h>

TEST(test_text_table, "text: string table, list, builder") {
    Vec<char> t = {};
    CHECK(text_add(&t, "", 0) == 0 && t.count == 1 && t.data[0] == 0);     // seeds offset 0 = ""
    const u32 a = text_add(&t, "abc", 3);
    const u32 b = text_add_str(&t, "de");
    CHECK(a == 1 && b == 5 && !strcmp(text_get(&t, a), "abc") && !strcmp(text_get(&t, b), "de"));
    CHECK(text_add_str(&t, nullptr) == 0 && text_add(&t, nullptr, 3) == 0);
    CHECK(!strcmp(text_get(&t, 0), "") && !strcmp(text_get(&t, 999), ""));     // out of range reads as ""
    vec_free(&t);

    StrList l = {};
    CHECK(str_list_add(&l, "x", 1) && str_list_add(&l, "yy", 2) && str_list_add(&l, "", 0));
    CHECK(l.items.count == 3 && !strcmp(str_list_get(&l, 1), "yy") && !strcmp(str_list_get(&l, 2), "") &&
          !strcmp(str_list_get(&l, 7), ""));
    CHECK(str_list_contains(&l, "x") && !str_list_contains(&l, "y") && text_list_find(&l.items, &l.text, "yy") == 1);
    str_list_free(&l);

    Vec<char> o = {};
    text_terminate(&o);
    CHECK(o.count == 0 && o.data && o.data[0] == 0);
    CHECK(text_append(&o, "ab", 2) && text_append_str(&o, "c") && text_append(&o, "zz", 0));
    CHECK(o.count == 3 && !strcmp(o.data, "abc"));
    vec_free(&o);
}

TEST(test_text_copy, "text: bounded copies keep UTF-8 whole") {
    char buf[5];
    text_copy_str(buf, sizeof(buf), "abcdefg");
    CHECK(!strcmp(buf, "abcd"));
    text_copy_str(buf, sizeof(buf), "ab\xC3\xA4\xC3\xB6");     // "abäö": "ab" + 2-byte ä fits, ö doesn't
    CHECK(!strcmp(buf, "ab\xC3\xA4"));
    text_copy_str(buf, sizeof(buf), "abc\xE2\x82\xAC");       // a 3-byte character never split
    CHECK(!strcmp(buf, "abc"));
    text_copy_str(buf, sizeof(buf), nullptr);
    CHECK(buf[0] == 0);
    text_copy(buf, sizeof(buf), "xyz", 2);
    CHECK(!strcmp(buf, "xy"));
    text_copy(buf, 1, "xyz", 3);
    CHECK(buf[0] == 0);
}
