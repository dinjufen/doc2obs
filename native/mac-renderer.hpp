#pragma once
#import <Cocoa/Cocoa.h>
#include "include/cef_application_mac.h"
#include "include/cef_sandbox_mac.h"
#include "include/wrapper/cef_helpers.h"
#include "include/wrapper/cef_library_loader.h"
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

// CEF and its helpers have no visible window. Keep macOS from coalescing
// their media timers during an active off-screen session. Allow system sleep.
class PlaybackActivity
{
    id token;
  public:
    PlaybackActivity()
    {
        @autoreleasepool {
            token = [[NSProcessInfo processInfo]
                beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
                                  reason:@"Rendering a live document"];
        }
    }
    ~PlaybackActivity()
    {
        @autoreleasepool { [[NSProcessInfo processInfo] endActivity:token]; }
    }
};

@interface DocumentApplication : NSApplication <CefAppProtocol>
@property(nonatomic, assign, getter=isHandlingSendEvent) BOOL handlingSendEvent;
@end

@implementation DocumentApplication
- (void)sendEvent:(NSEvent *)event
{
    CefScopedSendingEvent scope;
    [super sendEvent:event];
}
@end
