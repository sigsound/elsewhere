// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "../SongTransport.h"

// Included from Common.h (through Playback.h), so it can't include it back
namespace tracktion::inline engine { class Edit; }

namespace elsewhere::engine
{
    /** A song's transport (engine/SongTransport.h), made the first time it's asked for and
        kept for as long as the song is. What it tells to play the song is Tracktion's
        transport, until the engine plays the song from its own callback. Main thread. */
    SongTransport& transportOf (tracktion::Edit&);

    /** The song's transport if it has one and the song isn't going, without making one. */
    SongTransport* existingTransportOf (tracktion::Edit&);
}
