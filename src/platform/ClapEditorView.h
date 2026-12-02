// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

namespace elsewhere
{
    /** An empty, top-left-origin NSView for a CLAP plug-in to put its editor in. Returned retained:
        call releaseClapEditorView once whoever shows it has taken its own reference. */
    void* createClapEditorView (int width, int height);
    void releaseClapEditorView (void* view);
}
