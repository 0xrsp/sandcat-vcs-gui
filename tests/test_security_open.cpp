// Security regression tests for opening repository files and folders in other programs (docs/SECURITY.md "Opening
// repository files", "Editor / terminal templates"): core/opencheck.h.
#include "test.h"
#include "core/opencheck.h"
#include "core/hashkey.h"
#include <stdio.h>

TEST(test_sec_open_types_more, "security: default-program types with code-running handlers") {
    const char* runs[] = { "C:\\r\\setup.sh", "C:\\r\\a.SH", "C:\\r\\a.bash", "C:\\r\\a.zsh", "C:\\r\\a.csh",
                           "C:\\r\\a.pyzw", "C:\\r\\a.pyo", "C:\\r\\a.ahk", "C:\\r\\a.au3", "C:\\r\\a.wsb",
                           "C:\\r\\a.diagpkg", "C:\\r\\a.diagcfg", "C:\\r\\a.vsto", "C:\\r\\a.vsix", "C:\\r\\a.msix",
                           "C:\\r\\a.doc", "C:\\r\\a.DOT", "C:\\r\\a.xls", "C:\\r\\a.xlsb", "C:\\r\\a.ppt",
                           "C:\\r\\a.pps", "C:\\r\\a.slk", "C:\\r\\a.iqy", "C:\\r\\a.one", "C:\\r\\a.onepkg",
                           "C:\\r\\a.{20D04FE0-3AEA-1069-A2D8-08002B30309D}", "C:\\r\\a.{x" };
    for (const char* p : runs) CHECKF(path_would_run(p), "should refuse %s", p);
    const char* opens[] = { "C:\\r\\a.docx", "C:\\r\\a.xlsx", "C:\\r\\a.txt", "C:\\r\\a.png" };
    for (const char* p : opens) CHECKF(!path_would_run(p), "should open %s", p);
}

TEST(test_sec_plain_document, "security: editor fallback allowlist") {
    const char* plain[] = { "C:\\r\\a.txt", "C:\\r\\README.md", "C:\\r\\a.JSON", "C:\\r\\a.yml", "C:\\r\\a.png",
                            "C:\\r\\photo.JPG", "C:\\r\\a.pdf", "\\\\srv\\share\\a.log" };
    for (const char* p : plain) CHECKF(path_plain_document(p), "should be plain %s", p);
    const char* other[] = { "C:\\r\\setup.sh", "C:\\r\\a.py", "C:\\r\\a.js", "C:\\r\\a.ps1", "C:\\r\\a.exe",
                            "C:\\r\\a.html", "C:\\r\\a.svg", "C:\\r\\a.xml", "C:\\r\\a.csv", "C:\\r\\a.docx",
                            "C:\\r\\a.doc", "C:\\r\\Makefile", "C:\\r\\a.txt.", "C:\\r\\a.{20D04FE0-3AEA-1069-A2D8-08002B30309D}",
                            "C:\\r\\a.md\\", "", "C:\\r\\a.txt:x.exe" };
    for (const char* p : other) CHECKF(!path_plain_document(p), "should not be plain %s", p);
}

TEST(test_sec_template_program, "security: paths for programs that re-parse their command line") {
    const char* reparse[] = { "cmd", "CMD.EXE", "C:\\Windows\\System32\\cmd.exe", "powershell", "pwsh.exe",
                              "wsl", "bash", "sh.exe", "wt", "WT.exe", "C:/x/WindowsTerminal.exe", "git-bash.exe",
                              "conhost", "cmd.exe." };
    const char* bad[] = { "C:\\r\\tool;payload", "C:\\r\\a&calc", "C:\\r\\a|b", "C:\\r\\a%PATH%", "C:\\r\\a!x!",
                          "C:\\r\\a$(calc)", "C:\\r\\a`b", "C:\\r\\a'b", "C:\\r\\a(b)", "C:\\r\\a{b}", "C:\\r\\a,b",
                          "C:\\r\\a@b", "C:\\r\\a#b", "C:\\r\\a^b", "C:\\r\\a\nb", "C:\\r\\a\xE2\x80\x99" "b",
                          "C:\\r\\a\xE2\x80\x9D" "b" };
    for (const char* prog : reparse) {
        CHECKF(path_ok_for_program(prog, "C:\\Users\\J\xC3\xBCrgen\\my repo-1.2_x"), "plain path for %s", prog);
        for (const char* p : bad) CHECKF(!path_ok_for_program(prog, p), "%s should refuse %s", prog, p);
    }
    const char* direct[] = { "code", "C:\\Program Files\\Microsoft VS Code\\Code.exe", "notepad.exe", "cmdx",
                             "xcmd.exe", "vim" };
    for (const char* prog : direct)
        for (const char* p : bad) CHECKF(path_ok_for_program(prog, p), "%s should accept %s", prog, p);
    CHECK(!path_ok_for_program(nullptr, "C:\\r"));
    CHECK(!path_ok_for_program("code", nullptr));
}

TEST(test_sec_hash_keys, "security: hash map keys are seeded per process") {
    CHECK(key64_str("refs/heads/main") == key64_str("refs/heads/main"));
    CHECK(key64("abc", 3) == key64_str("abc"));
    CHECK(key64_str("abc") != hash64_str("abc"));
    CHECK(key64_str(nullptr) == key64_str(""));
    HashMap m = {};
    char name[32];
    for (u32 i = 0; i < 5000; ++i) {
        snprintf(name, sizeof(name), "refs/heads/b%u", i);
        CHECK(key64_str(name) != HM_EMPTY);
        hm_put(&m, key64_str(name), i);
    }
    u32 v = 0;
    CHECK(hm_get(&m, key64_str("refs/heads/b4321"), &v) && v == 4321);
    hm_free(&m);
}
