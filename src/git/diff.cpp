#include "git/diff.h"

void diff_file_free(DiffFile* f) {
    vec_free(&f->hunks);
    vec_free(&f->lines);
    vec_free(&f->text);
    *f = {};
}
