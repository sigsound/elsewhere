// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "FoldDown.h"

#include <algorithm>

namespace elsewhere::engine
{
std::vector<Fold> foldToStereo (const std::vector<Speaker>& speakers)
{
    constexpr float minus3dB = 0.70710678f;
    std::vector<Fold> folds;
    folds.reserve (speakers.size());
    bool nextUnknownLeft = true;

    for (auto s : speakers)
    {
        switch (s)
        {
            case Speaker::left:             folds.push_back ({ 1.0f, 0.0f }); break;
            case Speaker::right:            folds.push_back ({ 0.0f, 1.0f }); break;
            case Speaker::centre:           folds.push_back ({ minus3dB, minus3dB }); break;
            case Speaker::lfe:              folds.push_back ({ 0.0f, 0.0f }); break;
            case Speaker::leftBack:
            case Speaker::leftHigh:         folds.push_back ({ minus3dB, 0.0f }); break;
            case Speaker::rightBack:
            case Speaker::rightHigh:        folds.push_back ({ 0.0f, minus3dB }); break;
            case Speaker::centreBack:
            case Speaker::centreHigh:       folds.push_back ({ 0.5f, 0.5f }); break;
            case Speaker::ambisonicW:       folds.push_back ({ 0.5f, 0.5f }); break;
            case Speaker::ambisonicY:       folds.push_back ({ 0.5f, -0.5f }); break;
            case Speaker::ambisonicOther:   folds.push_back ({ 0.0f, 0.0f }); break;

            case Speaker::unknown:
            default:
                folds.push_back (nextUnknownLeft ? Fold { 1.0f, 0.0f } : Fold { 0.0f, 1.0f });
                nextUnknownLeft = ! nextUnknownLeft;
                break;
        }
    }

    return folds;
}

FoldedReader::FoldedReader (std::shared_ptr<AudioReader> f, std::vector<int> channels, std::vector<Speaker> speakers)
    : file (std::move (f)), sourceChannels (std::move (channels)), folds (foldToStereo (speakers))
{
    folds.resize (sourceChannels.size());
    scratch.assign (sourceChannels.size(), std::vector<float> ((size_t) pieceSize));
    scratchChannels.assign (sourceChannels.size(), nullptr);

    for (size_t c = 0; c < scratch.size(); ++c)
        scratchChannels[c] = scratch[c].data();
}

bool FoldedReader::read (const int* channels, float* const* dest, int numChannels, int64_t start, int numSamples)
{
    for (int d = 0; d < numChannels; ++d)
        std::fill (dest[d], dest[d] + numSamples, 0.0f);

    bool ok = true;

    for (int done = 0; done < numSamples;)
    {
        const auto n = std::min (pieceSize, numSamples - done);

        if (! file->read (sourceChannels.data(), scratchChannels.data(), (int) sourceChannels.size(), start + done, n))
            ok = false;

        for (int d = 0; d < numChannels; ++d)
        {
            const auto side = channels[d];

            if (side != 0 && side != 1)
                continue;

            auto* out = dest[d] + done;

            for (size_t c = 0; c < sourceChannels.size(); ++c)
            {
                const auto gain = side == 0 ? folds[c].left : folds[c].right;

                if (gain == 0.0f)
                    continue;

                const auto* in = scratchChannels[c];

                for (int i = 0; i < n; ++i)
                    out[i] += in[i] * gain;
            }
        }

        done += n;
    }

    if (! ok)
        for (int d = 0; d < numChannels; ++d)
            std::fill (dest[d], dest[d] + numSamples, 0.0f);

    return ok;
}

Speaker speakerNamed (std::string_view n) noexcept
{
    struct Named { std::string_view name; Speaker speaker; };

    static constexpr Named named[] = {
        { "L", Speaker::left }, { "Lc", Speaker::left }, { "Wl", Speaker::left },
        { "R", Speaker::right }, { "Rc", Speaker::right }, { "Wr", Speaker::right },
        { "C", Speaker::centre },
        { "Lfe", Speaker::lfe }, { "Lfe2", Speaker::lfe },
        { "Ls", Speaker::leftBack }, { "Lss", Speaker::leftBack }, { "Lrs", Speaker::leftBack },
        { "Rs", Speaker::rightBack }, { "Rss", Speaker::rightBack }, { "Rrs", Speaker::rightBack },
        { "Cs", Speaker::centreBack },
        { "Tfl", Speaker::leftHigh }, { "Trl", Speaker::leftHigh }, { "Tsl", Speaker::leftHigh },
        { "Tfr", Speaker::rightHigh }, { "Trr", Speaker::rightHigh }, { "Tsr", Speaker::rightHigh },
        { "Tm", Speaker::centreHigh }, { "Tfc", Speaker::centreHigh }, { "Trc", Speaker::centreHigh },
        { "ACN0", Speaker::ambisonicW }, { "ACN1", Speaker::ambisonicY },
    };

    for (auto& x : named)
        if (x.name == n)
            return x.speaker;

    // Ambisonic channels past the first order, up to the fifth
    if (n.size() > 3 && n.substr (0, 3) == "ACN")
    {
        int number = 0;

        for (auto ch : n.substr (3))
        {
            if (ch < '0' || ch > '9')
                return Speaker::unknown;

            number = number * 10 + (ch - '0');

            if (number > 1000)
                return Speaker::unknown;
        }

        if (number >= 2 && number <= 35)
            return Speaker::ambisonicOther;
    }

    return Speaker::unknown;
}

} // namespace elsewhere::engine
