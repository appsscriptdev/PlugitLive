#import <AppKit/AppKit.h>

extern "C" void plugitSetProhibitedActivationPolicy() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    }
}
