/*
 * host_dirs_test.c - creating folders below roots and shares (issue #21).
 *
 * host-test-sources: src/recomp/host/host_dirs.c
 */
#include "host_test.h"
#include "recomp/host/host_dirs.h"

static void test_root(void)
{
    static const struct { const char *path; size_t len; } c[] = {
        { "", 0 }, { "a/b", 0 }, { "/", 1 }, { "/a", 1 },
#ifdef _WIN32
        { "E:\\", 3 }, { "E:\\a", 3 }, { "E:/a", 3 }, { "E:a", 2 }, { "\\a", 1 },
        { "\\\\server\\share", 14 }, { "\\\\server\\share\\", 15 },
        { "\\\\server\\share\\x\\y", 15 }, { "//server/share/x", 15 },
        { "\\\\server", 8 }, { "\\\\?\\E:\\a", 7 },
        { "\\\\?\\UNC\\server\\share\\x", 21 },
#endif
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++)
        CHECKF(host_dir_root_len(c[i].path) == c[i].len, "root of '%s' is %u long",
               c[i].path, (unsigned)host_dir_root_len(c[i].path));
}

static void test_mkdir(void)
{
    char longest[1100];
#ifdef _WIN32
    CHECK(host_mkdir_p("C:\\") == 0 && host_mkdir_p("C:\\Windows\\") == 0);
#endif
    CHECK(host_mkdir_p("/") == 0 && host_mkdir_p("") == 0 && host_mkdir_p(".") == 0);
    CHECK(host_mkdir_p("one/two/three/") == 0 && host_is_dir("one/two/three"));
    CHECK(host_mkdir_p("one/two/three") == 0);
    FILE *f = fopen("one/file", "wb");
    if (!f) exit(2);
    fclose(f);
    CHECK(!host_is_dir("one/file"));
    CHECK(host_mkdir_p("one/file") == -1);          /* a file is not a folder */
    CHECK(host_mkdir_p("one/file/deeper") == -1);
    memset(longest, 'x', sizeof longest - 1);
    longest[sizeof longest - 1] = '\0';
    CHECK(host_mkdir_p(longest) == -1);
}

int main(void)
{
    test_root();
    test_mkdir();
    return ht_finish("host_dirs_test");
}
