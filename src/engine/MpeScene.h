#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

namespace elsewhere::engine::mpe
{

/** The member channels notes with expression of their own play on (the lower zone's). */
constexpr int firstChannel = 2, endChannel = 17;

/** A short message, and how many of its bytes it has. */
struct Message
{
    std::array<uint8_t, 3> bytes {};
    uint32_t size = 3;
};

/**
    What brings back the notes held at a time in MIDI played with expression of each note's own
    (MPE), for playing it from there: for each member channel with a note held, the expression
    it started with (timbre, pressure and pitch bend, centred where it has none), the note-on,
    then the timbre, pressure and pitch bend it had got to, so an instrument hears the note
    start just as it did and then find where it is now.

    `get (i)` gives the i-th message (in time order) as { data, size, time }. Only messages
    before `time` count, so a note starting at it starts as it plays.

    Threads: any; allocates only as `out` grows.
*/
template <typename Get>
void sceneAt (size_t count, Get&& get, double time, std::vector<Message>& out)
{
    struct Seen { int timbre = -1, pressure = -1, wheel = -1; };

    auto shortOn = [] (const uint8_t* d, uint32_t size, int channel, int kind)
    {
        return size >= 2 && size <= 3 && (d[0] & 0xf0) == kind && (d[0] & 0x0f) + 1 == channel;
    };

    auto isOn = [&] (const uint8_t* d, uint32_t size, int channel)
    {
        return size == 3 && shortOn (d, size, channel, 0x90) && d[2] != 0;
    };

    auto isOff = [&] (const uint8_t* d, uint32_t size, int channel)
    {
        return size == 3 && (shortOn (d, size, channel, 0x80) || (shortOn (d, size, channel, 0x90) && d[2] == 0));
    };

    // Looking back from (not including) index `from` until a note-on (or note-off) on the channel
    auto lookBack = [&] (size_t from, int channel, bool toNoteOff)
    {
        Seen s;

        for (size_t i = from; i-- > 0;)
        {
            const auto [d, size, t] = get (i);
            (void) t;

            if (toNoteOff ? isOff (d, size, channel) : isOn (d, size, channel))
                break;

            if (s.timbre >= 0 && s.pressure >= 0 && s.wheel >= 0)
                break;

            if (size == 3 && shortOn (d, size, channel, 0xb0) && d[1] == 74 && s.timbre < 0)
                s.timbre = d[2];
            else if (shortOn (d, size, channel, 0xd0) && s.pressure < 0)
                s.pressure = d[1];
            else if (size == 3 && shortOn (d, size, channel, 0xe0) && s.wheel < 0)
                s.wheel = (int) d[1] | ((int) d[2] << 7);
        }

        return s;
    };

    size_t trim = 0;

    while (trim < count && std::get<2> (get (trim)) < time)
        ++trim;

    for (int channel = firstChannel; channel < endChannel; ++channel)
    {
        const auto status = (uint8_t) (channel - 1);
        size_t noteOn = 0;
        bool held = false;

        for (size_t i = trim; i-- > 0;)
        {
            const auto [d, size, t] = get (i);
            (void) t;

            if (isOn (d, size, channel))     { noteOn = i; held = true; break; }
            if (isOff (d, size, channel))    break;
        }

        if (! held)
            continue;

        const auto [onData, onSize, onTime] = get (noteOn);
        (void) onSize; (void) onTime;
        const auto initial = lookBack (noteOn, channel, true);
        const auto recent = lookBack (trim, channel, false);
        const auto wheel = initial.wheel >= 0 ? initial.wheel : 8192;

        out.push_back ({ { (uint8_t) (0xb0 | status), 74, (uint8_t) (initial.timbre >= 0 ? initial.timbre : 64) }, 3 });
        out.push_back ({ { (uint8_t) (0xd0 | status), (uint8_t) (initial.pressure >= 0 ? initial.pressure : 0), 0 }, 2 });
        out.push_back ({ { (uint8_t) (0xe0 | status), (uint8_t) (wheel & 127), (uint8_t) ((wheel >> 7) & 127) }, 3 });
        out.push_back ({ { onData[0], onData[1], onData[2] }, 3 });

        if (recent.timbre >= 0)
            out.push_back ({ { (uint8_t) (0xb0 | status), 74, (uint8_t) recent.timbre }, 3 });

        if (recent.pressure >= 0)
            out.push_back ({ { (uint8_t) (0xd0 | status), (uint8_t) recent.pressure, 0 }, 2 });

        if (recent.wheel >= 0)
            out.push_back ({ { (uint8_t) (0xe0 | status), (uint8_t) (recent.wheel & 127), (uint8_t) ((recent.wheel >> 7) & 127) }, 3 });
    }
}

} // namespace elsewhere::engine::mpe
