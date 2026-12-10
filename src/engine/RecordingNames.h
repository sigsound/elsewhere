// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cctype>
#include <functional>
#include <string>
#include <string_view>

namespace elsewhere::engine
{
//==============================================================================
/**
    What a recorded take's file is called: a pattern (like
    "%projectdir%/Samples/Recorded/%track%_Take_%take%") with the song's folder, the song's
    and track's names, the date and time and the take's number put in, and the first take
    number with no file yet chosen.

    Only what's put in for the song's and track's names, and the pattern's own text, lose the
    characters a file name can't have; the song's folder is kept as it is, so a song in a
    folder whose name has one of them still records there, and a name with a slash in it
    doesn't make a folder of its own. Plain strings, any thread.
*/
namespace recordingNames
{
    struct Facts
    {
        std::string pattern;
        std::string folder;         ///< the song's folder, for %projectdir%
        std::string songName, trackName;
        std::string date, time;     ///< as they're written into names ("9Dec2026", "143005")
    };

    /** The characters a file's name can't have, as names have always lost them. */
    inline constexpr std::string_view notInNames = "\"#@,;:<>*^|?";

    /** A name with the characters it can't have taken out (and slashes too, if it's a part). */
    inline std::string legal (std::string_view s, bool part)
    {
        std::string out;
        out.reserve (s.size());

        for (auto ch : s)
            if (notInNames.find (ch) == std::string_view::npos && ! (part && (ch == '/' || ch == '\\')))
                out += ch;

        return out;
    }

    /** Replaces every `what` in `s`, whatever its case, with `with`. */
    inline std::string replaced (std::string s, std::string_view what, std::string_view with)
    {
        if (what.empty())
            return s;

        auto lower = [] (std::string_view v)
        {
            std::string l (v);
            for (auto& ch : l) ch = (char) std::tolower ((unsigned char) ch);
            return l;
        };

        const auto w = lower (what);
        std::string out;
        size_t from = 0;
        const auto l = lower (s);

        for (auto at = l.find (w); at != std::string::npos; at = l.find (w, from))
        {
            out.append (s, from, at - from);
            out.append (with);
            from = at + w.size();
        }

        out.append (s, from, std::string::npos);
        return out;
    }

    inline bool contains (std::string_view s, std::string_view what)
    {
        return replaced (std::string (s), what, {}) != s;
    }

    inline std::string trimmed (std::string s)
    {
        auto space = [] (char ch) { return std::isspace ((unsigned char) ch) != 0; };

        while (! s.empty() && space (s.back()))     s.pop_back();
        size_t start = 0;
        while (start < s.size() && space (s[start])) ++start;
        return s.substr (start);
    }

    /** The name (without its extension) of a take. */
    inline std::string nameOf (const Facts& f, int take)
    {
        // The song's folder is put in last, untouched: a marker for it meanwhile
        constexpr std::string_view folderMark = "\x01";
        auto s = f.pattern;

        auto putIn = [&s] (std::string_view token, const std::string& value)
        {
            if (value.empty())
                s = replaced (s, std::string (token) + "_", {});

            s = replaced (s, token, legal (value, true));
        };

        putIn ("%edit%", f.songName);
        putIn ("%track%", f.trackName);
        s = replaced (s, "%projectdir%", folderMark);
        s = replaced (s, "%date%", f.date);
        s = replaced (s, "%time%", f.time);

        if (! contains (s, "%take%"))
            s += "_%take%";

        s = replaced (s, "%take%", std::to_string (take));
        s = trimmed (legal (s, false));
        return replaced (s, folderMark, f.folder);
    }

    /** A recorded clip's name: its track's name, "Recording" and the first number (from 1 on)
        no clip on the track already has, case aside. */
    inline std::string clipName (std::string_view trackName, const std::function<bool (const std::string&)>& taken)
    {
        for (int n = 1;; ++n)
        {
            auto name = std::string (trackName) + " Recording " + std::to_string (n);

            if (! taken || ! taken (name))
                return name;
        }
    }

    /** The first take's file (from take 1 on) that doesn't exist yet. */
    inline std::string firstFree (const Facts& f, std::string_view extension, const std::function<bool (const std::string&)>& exists)
    {
        for (int take = 1;; ++take)
        {
            auto file = nameOf (f, take) + std::string (extension);

            if (! exists || ! exists (file))
                return file;
        }
    }
}
}
