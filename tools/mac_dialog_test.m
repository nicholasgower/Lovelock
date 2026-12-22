/*
 * mac_dialog_test.m - checks the macOS file panels in src/recomp/host/mac_app.m.
 *
 *   mac_dialog_test DIR          panel settings only; shows nothing
 *   mac_dialog_test DIR --modal  also opens the panels and answers them from a
 *                                timer (they flash up on the desktop)
 *
 * DIR must be an existing empty directory.  Built by tools/macos_app_test.py.
 */
#include "../src/recomp/host/mac_app.m"

#include <stdlib.h>
#include <sys/stat.h>

static int g_checks, g_failures;

static void check(const char *what, int ok)
{
    g_checks++;
    if (ok) return;
    g_failures++;
    printf("FAIL %s\n", what);
}
#define CHECK(c) check(#c, (c) != 0)

static int same_dir(NSURL *url, const char *dir)
{
    struct stat a, b;
    return url && stat(url.fileSystemRepresentation, &a) == 0 &&
           stat(dir, &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

static FileDialogRequest request(int is_save, const char *path, const char *dir)
{
    FileDialogRequest r;
    memset(&r, 0, sizeof r);
    r.is_save = is_save;
    r.title = is_save ? "Save Planet" : "Load Planet";
    r.default_path = path;
    r.initial_dir = dir;
    return r;
}

static void test_settings(const char *dir)
{
    char path[1100];
    snprintf(path, sizeof path, "%s/Test World.pla", dir);
    FileDialogRequest r = request(1, path, NULL);
    NSSavePanel *p = mac_make_panel(&r);
    CHECK(![p isKindOfClass:NSOpenPanel.class]);
    CHECK([p.title isEqualToString:@"Save Planet"]);
    CHECK([p.message isEqualToString:@"Save Planet"]);
    CHECK([p.nameFieldStringValue hasPrefix:@"Test World"]);
    CHECK(same_dir(p.directoryURL, dir));
    CHECK(p.allowedContentTypes.count == 1);
    CHECK([p.allowedContentTypes.firstObject.preferredFilenameExtension
              isEqualToString:@"pla"]);
    CHECK(p.allowsOtherFileTypes);

    r = request(1, "Mars.pla", NULL);
    p = mac_make_panel(&r);
    CHECK([p.nameFieldStringValue hasPrefix:@"Mars"]);

    r = request(0, NULL, dir);
    p = mac_make_panel(&r);
    CHECK([p isKindOfClass:NSOpenPanel.class]);
    CHECK([p.message isEqualToString:@"Load Planet"]);
    CHECK(same_dir(p.directoryURL, dir));
    CHECK(((NSOpenPanel *)p).canChooseFiles);
    CHECK(!((NSOpenPanel *)p).canChooseDirectories);
    CHECK(!((NSOpenPanel *)p).allowsMultipleSelection);

    CHECK(mac_string(NULL) == nil && mac_string("") == nil);
    CHECK([mac_string("Caf\xC3\xA9") isEqualToString:@"Caf\u00E9"]);  /* UTF-8 */
    CHECK([mac_string("Caf\x82") isEqualToString:@"Caf\u00E9"]);      /* CP437 */
    CHECK(mac_directory_url(@"/no/such/dir") == nil);
}

/* Runs the provider and answers its panel once it is on screen. */
static FileDialogResult answer(const FileDialogRequest *r, NSModalResponse code,
                               char *out, size_t outsz)
{
    NSTimer *t = [NSTimer timerWithTimeInterval:1.0 repeats:NO block:^(NSTimer *x) {
        (void)x;
        [NSApp stopModalWithCode:code];
    }];
    [NSRunLoop.currentRunLoop addTimer:t forMode:NSRunLoopCommonModes];
    [NSRunLoop.currentRunLoop addTimer:t forMode:NSModalPanelRunLoopMode];
    out[0] = 0;
    FileDialogResult res = mac_file_dialog_provider(NULL, r, out, outsz);
    [t invalidate];
    return res;
}

static void test_modal(const char *dir)
{
    char path[1100], out[2048];
    snprintf(path, sizeof path, "%s/Test World.pla", dir);
    [NSApplication.sharedApplication
        setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [NSApp finishLaunching];

    FileDialogRequest r = request(1, path, NULL);
    CHECK(answer(&r, NSModalResponseCancel, out, sizeof out) ==
          FILE_DIALOG_RESULT_CANCELLED);
    FileDialogResult res = answer(&r, NSModalResponseOK, out, sizeof out);
    printf("save panel: result %d path '%s'\n", (int)res, out);
    CHECK(res == FILE_DIALOG_RESULT_CHOSEN);
    const char *slash = strrchr(out, '/');
    CHECK(slash && !strcmp(slash, "/Test World.pla"));
    CHECK(answer(&r, NSModalResponseOK, out, 8) == FILE_DIALOG_RESULT_ERROR);

    r = request(0, NULL, dir);
    CHECK(answer(&r, NSModalResponseCancel, out, sizeof out) ==
          FILE_DIALOG_RESULT_CANCELLED);
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    alarm(60);  /* a panel nobody answers must not hang the test */
    @autoreleasepool {
        test_settings(argv[1]);
        if (argc > 2 && !strcmp(argv[2], "--modal")) test_modal(argv[1]);
    }
    printf("mac_dialog_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
