#include "platform.h"

#import <AppKit/AppKit.h>
#include <mach-o/dyld.h>
#include <unistd.h>

#include "include/ports/SkFontMgr_mac_ct.h"
#include "include/ports/SkTypeface_mac.h"

namespace platform {

sk_sp<SkFontMgr> makeFontMgr() { return SkFontMgr_New_CoreText(nullptr); }

sk_sp<SkTypeface> typeface(Face face, const sk_sp<SkFontMgr>& mgr) {
    @autoreleasepool {
        NSFont* font = nil;
        switch (face) {
            case Face::Black: font = [NSFont systemFontOfSize:16 weight:NSFontWeightBlack]; break;
            case Face::Medium: font = [NSFont systemFontOfSize:16 weight:NSFontWeightMedium]; break;
            case Face::Regular: font = [NSFont systemFontOfSize:16 weight:NSFontWeightRegular]; break;
            case Face::Bold: font = [NSFont systemFontOfSize:16 weight:NSFontWeightBold]; break;
            case Face::UiMonoBold: font = [NSFont monospacedSystemFontOfSize:16 weight:NSFontWeightBold]; break;
            case Face::Courier: {
                auto tf = mgr->matchFamilyStyle("Courier New", SkFontStyle::Normal());
                if (tf) return tf;
                font = [NSFont fontWithName:@"Courier" size:16];
                break;
            }
            case Face::Mono: {
                // Chrome's default fixed-width font on macOS.
                auto tf = mgr->matchFamilyStyle("Menlo", SkFontStyle::Normal());
                if (tf) return tf;
                font = [NSFont monospacedSystemFontOfSize:16 weight:NSFontWeightRegular];
                break;
            }
        }
        if (!font) font = [NSFont systemFontOfSize:16];
        return SkMakeTypefaceFromCTFont((__bridge CTFontRef)font);
    }
}

void relaunch() {
    @autoreleasepool {
        NSString* path = [[NSBundle mainBundle] bundlePath];
        if ([path hasSuffix:@".app"]) {
            NSTask* task = [[NSTask alloc] init];
            task.launchPath = @"/usr/bin/open";
            task.arguments = @[ @"-n", path ];
            [task launch];
            return;
        }
        char exe[4096];
        uint32_t size = sizeof exe;
        if (_NSGetExecutablePath(exe, &size) == 0 && fork() == 0) {
            execl(exe, exe, (char*)nullptr);
            _exit(1);
        }
    }
}

bool confirm(const std::string& message) {
    @autoreleasepool {
        NSAlert* alert = [[NSAlert alloc] init];
        alert.messageText = [NSString stringWithUTF8String:message.c_str()];
        [alert addButtonWithTitle:@"OK"];
        [alert addButtonWithTitle:@"Cancel"];
        return [alert runModal] == NSAlertFirstButtonReturn;
    }
}

void alert(const std::string& message) {
    @autoreleasepool {
        NSAlert* alert = [[NSAlert alloc] init];
        alert.messageText = [NSString stringWithUTF8String:message.c_str()];
        [alert addButtonWithTitle:@"OK"];
        [alert runModal];
    }
}

} // namespace platform
