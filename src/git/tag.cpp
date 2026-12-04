#include "git/tag.h"
#include "git/git.h"
#include <stdio.h>
#include <string.h>

static bool tag_bad_arg(const char* what, const char* s, GitOpResult* out, Err* err) {
    err_set(err, "invalid %s: '%s'", what, s ? s : "");
    if (out) *out = { GF_ERROR, GO_DONE };
    return false;
}

static bool tag_run(const GitRun* g, GitOpResult* out, Err* err) {
    ProcResult r;
    if (!git_run(g, &r)) {
        git_op_fail(&r, out, err);
        proc_result_free(&r);
        return false;
    }
    proc_result_free(&r);
    if (out) *out = { GF_NONE, GO_DONE };
    return true;
}

bool git_tag_create(const char* repo, const GitTagOpts* o, GitOpResult* out, Err* err) {
    if (!git_arg_ok(o->name)) return tag_bad_arg("tag name", o->name, out, err);
    if (o->rev && !git_arg_ok(o->rev)) return tag_bad_arg("revision", o->rev, out, err);
    const bool annotated = o->message && o->message[0];
    const char* args[10];
    u32 n = 0;
    args[n++] = "tag";
    if (o->force) args[n++] = "-f";
    if (annotated) {
        args[n++] = "-a";
        args[n++] = "-F";
        args[n++] = "-";
        args[n++] = "--cleanup=whitespace";
    }
    args[n++] = "--";
    args[n++] = o->name;
    if (o->rev) args[n++] = o->rev;
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = n;
    if (annotated) {
        g.stdin_data = (const u8*)o->message;
        g.stdin_size = strlen(o->message);
    }
    return tag_run(&g, out, err);
}

bool git_tag_delete(const char* repo, const char* name, GitOpResult* out, Err* err) {
    if (!git_arg_ok(name)) return tag_bad_arg("tag name", name, out, err);
    const char* args[] = { "tag", "-d", "--", name };
    GitRun g = {};
    g.cwd = repo;
    g.args = args;
    g.arg_count = ARRAY_COUNT(args);
    return tag_run(&g, out, err);
}

bool git_tag_push(const char* repo, const char* remote, const char* name, const GitNetOpts* net, GitOpResult* out,
                  Err* err) {
    if (!git_arg_ok(name)) return tag_bad_arg("tag name", name, out, err);
    char spec[1100];
    const int sn = snprintf(spec, sizeof(spec), "refs/tags/%s:refs/tags/%s", name, name);
    if (sn <= 0 || (u32)sn >= sizeof(spec)) return tag_bad_arg("tag name", name, out, err);    // never a cut name
    const char* specs[] = { spec };
    return git_push_refspecs(repo, remote, specs, 1, net, out, err);
}

bool git_tag_delete_remote(const char* repo, const char* remote, const char* name, const GitNetOpts* net,
                           GitOpResult* out, Err* err) {
    if (!git_arg_ok(name)) return tag_bad_arg("tag name", name, out, err);
    char spec[600];
    const int sn = snprintf(spec, sizeof(spec), ":refs/tags/%s", name);
    if (sn <= 0 || (u32)sn >= sizeof(spec)) return tag_bad_arg("tag name", name, out, err);
    const char* specs[] = { spec };
    return git_push_refspecs(repo, remote, specs, 1, net, out, err);
}
