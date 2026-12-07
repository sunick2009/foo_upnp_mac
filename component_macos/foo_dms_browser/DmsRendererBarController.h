#pragma once

#import <Cocoa/Cocoa.h>

#include <vector>

#include "upnp/UpnpObject.hpp"

// Renderer control bar (ADR-018, issue #28): picks a MediaRenderer
// (SSDP-discovered or entered by URL), shows its transport state and
// position from a 1s poll, offers transport / seek / volume controls,
// and plays DMS items on it through a control-point queue.
//
// Hosted as a child view controller by DmsBrowserViewController.
@interface DmsRendererBarController : NSViewController

// Display name of the selected renderer, or nil when none is selected.
@property(nonatomic, readonly, copy) NSString* rendererName;

// Changes whenever the selected renderer changes. Capture it before an
// asynchronous step and compare afterwards, so playback does not go to
// a renderer the user picked in the meantime.
@property(nonatomic, readonly) NSInteger rendererGeneration;

// Replaces the renderer queue with the playable items among `objects`
// and starts playing `startIndex` (an index into `objects`). The
// completion text (added / skipped / error) is passed to `report` on
// the main thread.
- (void)playObjects:(std::vector<upnp::UpnpObject>)objects
         startIndex:(size_t)startIndex
             report:(void (^)(NSString* text))report;

@end
