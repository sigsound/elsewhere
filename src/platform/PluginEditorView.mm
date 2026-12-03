// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#import <AppKit/AppKit.h>
#include "PluginEditorView.h"

// Flipped, so a plug-in view placed at (0, 0) sits at the top left as the window grows
@interface ElsewherePluginEditorView : NSView
@end

@implementation ElsewherePluginEditorView
- (BOOL) isFlipped   { return YES; }
@end

namespace elsewhere
{
void* createPluginEditorView (int width, int height)
{
    return [[ElsewherePluginEditorView alloc] initWithFrame: NSMakeRect (0, 0, width, height)];
}

void releasePluginEditorView (void* view)
{
    [(NSView*) view release];
}
}
