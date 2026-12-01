#include "MacPlatform.h"
#import <Cocoa/Cocoa.h>

namespace MipsyncEngine::MacPlatform {

std::string OpenFileDialog() {
    @autoreleasepool {
        NSWindow* owner = [NSApp keyWindow];
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        std::string result;
        if ([panel runModal] == NSModalResponseOK) {
            NSString* path = panel.URL.path;
            if (NSString* executable = [NSBundle bundleWithURL:panel.URL].executablePath)
                path = executable;
            result = path.fileSystemRepresentation;
        }
        [owner makeKeyAndOrderFront:nil];
        return result;
    }
}

void SetDockIcon(const std::filesystem::path& image) {
    @autoreleasepool {
        NSString* path = [NSString stringWithUTF8String:image.c_str()];
        if (NSImage* icon = [[NSImage alloc] initWithContentsOfFile:path]) {
            [NSApp setApplicationIconImage:icon];
            [icon release];
        }
    }
}

} // namespace MipsyncEngine::MacPlatform
