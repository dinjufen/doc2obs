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
