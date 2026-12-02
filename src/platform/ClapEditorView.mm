// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#import <AppKit/AppKit.h>
#include "ClapEditorView.h"

// Flipped, so a plug-in view placed at (0, 0) sits at the top left as the window grows
@interface ElsewhereClapEditorView : NSView
@end

@implementation ElsewhereClapEditorView
- (BOOL) isFlipped   { return YES; }
@end

namespace elsewhere
{
void* createClapEditorView (int width, int height)
{
    return [[ElsewhereClapEditorView alloc] initWithFrame: NSMakeRect (0, 0, width, height)];
}

void releaseClapEditorView (void* view)
{
    [(NSView*) view release];
}
}
