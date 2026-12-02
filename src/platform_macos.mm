// Native macOS integration: the file picker and the appearance query.
// Only compiled on APPLE (see CMakeLists.txt), so the rest of the code base
// stays free of Objective-C.

#import <Cocoa/Cocoa.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace saturn {

std::optional<std::filesystem::path> open_file_dialog_macos(
    const std::string& title, const std::string& filter_name,
    const std::vector<std::string>& extensions) {
    (void)filter_name;

    @autoreleasepool {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.allowsOtherFileTypes = YES;

        NSString* caption = [NSString stringWithUTF8String:title.c_str()];
        panel.title = caption;
        panel.message = caption;

        NSMutableArray<NSString*>* types = [NSMutableArray array];
        for (const std::string& extension : extensions) {
            NSString* type = [NSString stringWithUTF8String:extension.c_str()];
            if (type != nil) {
                [types addObject:type];
            }
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        // allowedContentTypes would pull in UniformTypeIdentifiers; the
        // extension list is deprecated but keeps this file framework-free.
        panel.allowedFileTypes = types.count > 0 ? types : nil;
#pragma clang diagnostic pop

        [NSApp activateIgnoringOtherApps:YES];
        if ([panel runModal] != NSModalResponseOK) {
            return std::nullopt;
        }

        NSURL* url = panel.URLs.firstObject;
        if (url == nil || url.path == nil) {
            return std::nullopt;
        }
        return std::filesystem::path(url.path.UTF8String);
    }
}

bool system_prefers_dark_macos() {
    @autoreleasepool {
        NSApplication* app = NSApp;
        if (app == nil) {
            return true;
        }
        NSAppearanceName name = [app.effectiveAppearance
            bestMatchFromAppearancesWithNames:@[
                NSAppearanceNameAqua, NSAppearanceNameDarkAqua
            ]];
        return [name isEqualToString:NSAppearanceNameDarkAqua];
    }
}

}  // namespace saturn
