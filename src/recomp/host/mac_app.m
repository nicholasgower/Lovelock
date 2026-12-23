/* mac_app.m - see mac_app.h. */
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "mac_app.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

int mac_app_enter_data_dir(void)
{
    char cwd[4];
    if (!getcwd(cwd, sizeof cwd) || strcmp(cwd, "/") != 0) return 0;
    @autoreleasepool {
        NSString *base = NSSearchPathForDirectoriesInDomains(
            NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
        NSString *dir = [base stringByAppendingPathComponent:@"Lovelock"];
        if (!dir ||
            ![NSFileManager.defaultManager createDirectoryAtPath:dir
                                     withIntermediateDirectories:YES
                                                      attributes:nil
                                                           error:nil])
            return 0;
        return chdir(dir.fileSystemRepresentation) == 0;
    }
}

/* Host paths are UTF-8; names that come from the guest are CP437. */
static NSString *mac_string(const char *s)
{
    if (!s || !*s) return nil;
    NSString *str = [NSString stringWithUTF8String:s];
    if (str) return str;
    return [NSString stringWithCString:s
                              encoding:CFStringConvertEncodingToNSStringEncoding(
                                           kCFStringEncodingDOSLatinUS)];
}

static NSURL *mac_directory_url(NSString *dir)
{
    BOOL is_dir = NO;
    if (!dir.length ||
        ![NSFileManager.defaultManager fileExistsAtPath:dir isDirectory:&is_dir] ||
        !is_dir)
        return nil;
    return [NSURL fileURLWithPath:dir isDirectory:YES];
}

static NSSavePanel *mac_make_panel(const FileDialogRequest *req)
{
    NSString *title = mac_string(req->title);
    NSString *path = mac_string(req->default_path);
    NSURL *dir = mac_directory_url(mac_string(req->initial_dir));
    NSSavePanel *panel;
    if (req->is_save) {
        panel = [NSSavePanel savePanel];
        UTType *pla = [UTType typeWithFilenameExtension:
                          mac_string(req->ext ? req->ext + 1 : "pla")];
        if (pla) panel.allowedContentTypes = @[ pla ];
        panel.allowsOtherFileTypes = YES;
        panel.extensionHidden = NO;
        panel.canCreateDirectories = YES;
        if (path) {
            panel.nameFieldStringValue = path.lastPathComponent;
            NSURL *parent = mac_directory_url(path.stringByDeletingLastPathComponent);
            if (parent) dir = parent;
        }
    } else {
        /* No type filter: DOS saves often have another extension, and the game
         * reports files it cannot read. */
        NSOpenPanel *open = [NSOpenPanel openPanel];
        open.canChooseFiles = !req->folder;
        open.canChooseDirectories = req->folder != 0;
        open.allowsMultipleSelection = NO;
        panel = open;
    }
    if (title) {
        panel.title = title;
        panel.message = title;  /* current macOS does not show panel titles */
    }
    if (dir) panel.directoryURL = dir;
    return panel;
}

FileDialogResult mac_file_dialog_provider(void *user,
                                          const FileDialogRequest *req,
                                          char *out, size_t outsz)
{
    (void)user;
    if (!NSThread.isMainThread) return FILE_DIALOG_RESULT_UNAVAILABLE;
    @autoreleasepool {
        /* NULL without a desktop session, for example over SSH. */
        CFDictionaryRef session = CGSessionCopyCurrentDictionary();
        if (!session) return FILE_DIALOG_RESULT_UNAVAILABLE;
        CFRelease(session);

        NSApplication *app = NSApplication.sharedApplication;
        NSWindow *game = app.keyWindow;
        NSSavePanel *panel = mac_make_panel(req);
        [NSCursor.arrowCursor set];  /* the game window hides the pointer */
        NSModalResponse answer = [panel runModal];
        NSURL *url = answer == NSModalResponseOK ? panel.URL : nil;
        [panel orderOut:nil];
        [game makeKeyAndOrderFront:nil];
        if (answer != NSModalResponseOK) return FILE_DIALOG_RESULT_CANCELLED;
        if (!url.isFileURL ||
            ![url getFileSystemRepresentation:out maxLength:outsz])
            return FILE_DIALOG_RESULT_ERROR;
        return FILE_DIALOG_RESULT_CHOSEN;
    }
}

SaveTrashResult mac_move_to_trash(const char *path, char *err, size_t err_n)
{
    @autoreleasepool {
        NSFileManager *files = NSFileManager.defaultManager;
        NSString *name = [files stringWithFileSystemRepresentation:path
                                                            length:strlen(path)];
        NSError *why = nil;
        if ([files trashItemAtURL:[NSURL fileURLWithPath:name]
                 resultingItemURL:nil
                            error:&why]) return SAVE_TRASH_DONE;
        /* Some volumes have no Trash. */
        if (why.code == NSFeatureUnsupportedError) return SAVE_TRASH_NONE;
        snprintf(err, err_n, "%s", why.localizedDescription.UTF8String);
        return SAVE_TRASH_FAILED;
    }
}