// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

namespace elsewhere
{
    /** An empty, top-left-origin NSView for a plug-in to put its editor in. Returned retained:
        call releasePluginEditorView once whoever shows it has taken its own reference. */
    void* createPluginEditorView (int width, int height);
    void releasePluginEditorView (void* view);
}
