// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Common.h"
#include "engine/SongEdits.h"

namespace elsewhere
{
//==============================================================================
/** A colour theme. The names match the "App Key" labels on the Color Theme boards in the
    Elsewhere Design System Penpot file, so a theme designed there can be copied in here. */
struct Palette
{
    const char* id;
    bool isLight;

    juce::uint32 background, panel, panelLight, panelDark, display, outline, gridLine, gridBar,
                 text, textDim, textInverse,
                 accent, playhead, record, solo, mute, modulation,
                 meterGreen, meterYellow, meterRed,
                 sendPost, sendPre, deviceAmp, deviceCymbal;

    std::array<juce::uint32, 12> clips;   // track / clip palette; drum sections use entries of it
};

namespace Themes
{
    /** Orbit, as on Somewhere: flat greys, ink (the text colour) for whatever is selected or on,
        and red only for recording. Track colours are the only other colour: twelve pigments, the
        same hues in both themes (deepened here, lifted at night), in the order of the stored
        palette (EngineHelpers::trackColourFor). Entries that share a value in one theme share it in
        the other too, so switching theme can remap colours already set on components.

        Contrast (WCAG 2.1 AA): textDim reads at 4.5:1 or more on every surface, and the light
        theme's red carries its inverse-ink label at 4.5:1. Check with Theme::contrast after a change. */
    inline const Palette light {
        "light", true,
        0xffededea, 0xffe2e2de, 0xffd5d5d0, 0xffe6e6e2, 0xffededea, 0xffd5d5d0, 0xffe6e6e2, 0xffc2c2bc,
        0xff111112, 0xff5c5c58, 0xffededea,
        0xff111112, 0xff111112, 0xffc13c32, 0xff111112, 0xff111112, 0xff5c5c58,
        0xff5c5c58, 0xff111112, 0xffc13c32,
        0xff111112, 0xff5c5c58, 0xff957260, 0xffb08a2f,
        { 0xffc26b3d, 0xffb08a2f, 0xff73903f, 0xff3f8f70, 0xff4a84b8, 0xff7c69c2,
          0xffa562a7, 0xffb9667c, 0xff957260, 0xff3a8f96, 0xff7c7e78, 0xff5a6cc4 } };

    inline const Palette dark {
        "dark", false,
        0xff0b0b0c, 0xff141416, 0xff1f1f22, 0xff101012, 0xff0b0b0c, 0xff1f1f22, 0xff101012, 0xff2e2e33,
        0xfff1f1ee, 0xff8a8a90, 0xff0b0b0c,
        0xfff1f1ee, 0xfff1f1ee, 0xffe5483c, 0xfff1f1ee, 0xfff1f1ee, 0xff8a8a90,
        0xff8a8a90, 0xfff1f1ee, 0xffe5483c,
        0xfff1f1ee, 0xff8a8a90, 0xffb5937d, 0xffcfaa55,
        { 0xffd9875a, 0xffcfaa55, 0xff97ae66, 0xff5fae90, 0xff6aa3d3, 0xff9d8bda,
          0xffc385c4, 0xffd58a9e, 0xffb5937d, 0xff5bafb5, 0xff9a9c96, 0xff7d8edb } };

    /** Increase Contrast (or a Windows high contrast theme): the same theme with its dim ink
        deepened by day or lifted at night (7:1 or more on every surface), and the grid colour,
        which control outlines and tracks are drawn in, strong enough to read at 3:1. Colours map
        by value, so entries that share a value in one theme still share one here. */
    inline Palette withMoreContrast (const Palette& p, juce::uint32 dim, juce::uint32 grid)
    {
        auto q = p;
        auto swap = [&] (juce::uint32& v) { v = v == p.textDim ? dim : v == p.gridBar ? grid : v; };

        for (auto* v : { &q.background, &q.panel, &q.panelLight, &q.panelDark, &q.display, &q.outline, &q.gridLine, &q.gridBar,
                         &q.text, &q.textDim, &q.textInverse, &q.accent, &q.playhead, &q.record, &q.solo, &q.mute, &q.modulation,
                         &q.meterGreen, &q.meterYellow, &q.meterRed, &q.sendPost, &q.sendPre, &q.deviceAmp, &q.deviceCymbal })
            swap (*v);

        return q;
    }

    inline const Palette lightMoreContrast = withMoreContrast (light, 0xff3a3a37, 0xff74746f);
    inline const Palette darkMoreContrast  = withMoreContrast (dark,  0xffb9b9be, 0xff6e6e75);

    /** The pigments' names, in palette order, for the colour menus. */
    inline const char* const colourNames[12] { "Ember", "Ochre", "Moss", "Jade", "Sky", "Iris",
                                               "Orchid", "Rose", "Clay", "Teal", "Stone", "Cobalt" };
}

/** The current theme's colours. They change when the theme does (see Theme::apply), so read
    them when painting rather than caching them. */
namespace Colours
{
    inline juce::Colour background, panel, panelLight, panelDark, display, outline, gridLine, gridBar,
                        text, textDim,
                        textInverse,   // text on accent / clip colours
                        accent,        // play / selection
                        playhead, record, solo, mute, modulation,
                        meterGreen, meterYellow, meterRed,
                        sendPost, sendPre, deviceAmp, deviceCymbal,
                        sectionIntro, sectionVerse, sectionChorus, sectionBridge, sectionOutro, sectionBreak;

    inline std::array<juce::Colour, 12> clips;
}

namespace Theme
{
    inline const Palette* current = nullptr;

    inline bool isLight()   { return current != nullptr && current->isLight; }

    /** True while the Increase Contrast version of the theme is showing (see Themes::withMoreContrast). */
    inline bool moreContrast()   { return current == &Themes::lightMoreContrast || current == &Themes::darkMoreContrast; }

    /** Every palette colour, for remapping colours already set on components when the theme changes. */
    inline std::vector<juce::Colour*> allColours()
    {
        using namespace Colours;
        std::vector<juce::Colour*> v { &background, &panel, &panelLight, &panelDark, &display, &outline, &gridLine, &gridBar,
                                       &text, &textDim, &textInverse, &accent, &playhead, &record, &solo, &mute, &modulation,
                                       &meterGreen, &meterYellow, &meterRed, &sendPost, &sendPre, &deviceAmp, &deviceCymbal };
        for (auto& c : clips)
            v.push_back (&c);
        return v;
    }

    inline void apply (const Palette& p)
    {
        using namespace Colours;
        current = &p;
        background = juce::Colour (p.background);   panel = juce::Colour (p.panel);
        panelLight = juce::Colour (p.panelLight);   panelDark = juce::Colour (p.panelDark);
        display = juce::Colour (p.display);         outline = juce::Colour (p.outline);
        gridLine = juce::Colour (p.gridLine);       gridBar = juce::Colour (p.gridBar);
        text = juce::Colour (p.text);               textDim = juce::Colour (p.textDim);
        textInverse = juce::Colour (p.textInverse);
        accent = juce::Colour (p.accent);           playhead = juce::Colour (p.playhead);
        record = juce::Colour (p.record);           solo = juce::Colour (p.solo);
        mute = juce::Colour (p.mute);               modulation = juce::Colour (p.modulation);
        meterGreen = juce::Colour (p.meterGreen);   meterYellow = juce::Colour (p.meterYellow);
        meterRed = juce::Colour (p.meterRed);
        sendPost = juce::Colour (p.sendPost);       sendPre = juce::Colour (p.sendPre);
        deviceAmp = juce::Colour (p.deviceAmp);     deviceCymbal = juce::Colour (p.deviceCymbal);

        for (size_t i = 0; i < clips.size(); ++i)
            clips[i] = juce::Colour (p.clips[i]);

        sectionIntro = clips[4];  sectionVerse = clips[2];  sectionChorus = clips[0];
        sectionBridge = clips[5]; sectionOutro = clips[3];  sectionBreak = clips[6];
    }

    /** Track and clip colours are saved in the project as the original (classic) palette values,
        so collaborators on other themes see the same choice. This shows them in the current theme. */
    inline juce::Colour forTrack (juce::Colour stored)
    {
        for (int i = 0; i < 12; ++i)
            if (stored.getARGB() == EngineHelpers::trackColourFor (i).getARGB())
                return Colours::clips[(size_t) i];

        return stored;
    }

    /** A highlight: lighter on dark themes, a little darker on light ones. */
    inline juce::Colour lift (juce::Colour c, float amount)
    {
        return isLight() ? c.darker (amount * 0.6f) : c.brighter (amount);
    }

    /** The selected track's (or focused strip's) panel. Lighter than the knobs and keys on it
        (panelLight), so they still show: paler than the page in the light theme, lifted at night. */
    inline juce::Colour raisedSurface()
    {
        return isLight() ? Colours::panel.interpolatedWith (juce::Colours::white, 0.7f)
                         : Colours::panelLight.interpolatedWith (Colours::text, 0.07f);
    }

    /** Waveforms and notes drawn on top of a clip colour. */
    inline juce::Colour contentOn (juce::Colour clipColour)
    {
        return isLight() ? clipColour.darker (0.9f) : clipColour.brighter (0.4f);
    }

    //==============================================================================
    // Orbit's "tint": a clip is a quiet wash of its track's colour, and what's in it (the
    // waveform, notes or hits) carries the full colour.

    /** A clip's body: the track colour washed over the background. */
    inline juce::Colour tint (juce::Colour c)           { return c.withAlpha (isLight() ? 0.24f : 0.17f); }

    /** A clip's name, in its track colour but readable on the tint. */
    inline juce::Colour tintLabel (juce::Colour c)      { return isLight() ? c.interpolatedWith (juce::Colours::black, 0.3f) : c.interpolatedWith (juce::Colours::white, 0.15f); }

    /** A step of a group's colour for one of its tracks: k from -1 to 1. Lighter or deeper, in the
        direction that keeps it readable on this theme. */
    inline juce::Colour tone (juce::Colour c, float k)
    {
        if (k == 0.0f)
            return c;

        if (isLight())
            return k > 0.0f ? c.interpolatedWith (juce::Colours::black, 0.3f * k) : c.interpolatedWith (Colours::background, -0.3f * k);

        return k > 0.0f ? c.interpolatedWith (juce::Colours::white, 0.28f * k) : c.interpolatedWith (Colours::background, -0.32f * k);
    }

    /** The colour a track shows in. A group has one colour, chosen for the whole group, and its
        tracks show tones of it from the first (one way) to the last (the other), so they read as
        one family and still tell apart. Other tracks show their own colour. */
    inline juce::Colour ofTrack (const engine::Node& t)
    {
        if (t.hasType ("MASTERTRACK"))
            return Colours::textDim;

        if (auto* group = t.parent(); group != nullptr && group->hasType ("FOLDERTRACK"))
        {
            int n = 0, i = -1;

            for (size_t c = 0; c < group->numChildren(); ++c)
                if (auto& m = group->child (c); m.hasType ("TRACK") || m.hasType ("FOLDERTRACK"))
                {
                    if (&m == &t)
                        i = n;

                    ++n;
                }

            const auto k = n > 1 && i >= 0 ? 0.6f - 1.2f * (float) i / (float) (n - 1) : 0.0f;
            return tone (ofTrack (*group), k);
        }

        auto c = juce::Colour ((juce::uint32) engine::song::colourOf (t));
        return c.isTransparent() ? Colours::textDim : forTrack (c);
    }

    inline juce::Colour ofTrack (const te::Track& t)
    {
        if (t.isMasterTrack())
            return Colours::textDim;

        if (auto group = t.getParentFolderTrack())
        {
            juce::Array<te::Track*> members;
            for (auto m : group->getAllSubTracks (false))
                if (m->isAudioTrack() || m->isFolderTrack())
                    members.add (m);

            const auto n = members.size(), i = members.indexOf (const_cast<te::Track*> (&t));
            const auto k = n > 1 && i >= 0 ? 0.6f - 1.2f * (float) i / (float) (n - 1) : 0.0f;
            return tone (ofTrack (*group), k);
        }

        auto c = t.getColour();
        return c.isTransparent() ? Colours::textDim : forTrack (c);
    }

    //==============================================================================
    // Accessibility: WCAG 2.1 contrast. Text needs 4.5:1 and the graphics that carry meaning
    // (value arcs, fader levels, meters, hash marks, control outlines) 3:1, against every
    // surface they sit on, so colours are checked against the theme's least contrasting one.

    inline float relativeLuminance (juce::Colour c)
    {
        auto channel = [] (juce::uint8 v)
        {
            const float x = (float) v / 255.0f;
            return x <= 0.03928f ? x / 12.92f : std::pow ((x + 0.055f) / 1.055f, 2.4f);
        };
        return 0.2126f * channel (c.getRed()) + 0.7152f * channel (c.getGreen()) + 0.0722f * channel (c.getBlue());
    }

    inline float contrast (juce::Colour a, juce::Colour b)
    {
        const float la = relativeLuminance (a), lb = relativeLuminance (b);
        return (juce::jmax (la, lb) + 0.05f) / (juce::jmin (la, lb) + 0.05f);
    }

    /** The colour, darkened (light theme) or lifted (dark theme) just enough to reach the ratio. */
    inline juce::Colour ensureContrast (juce::Colour c, juce::Colour against, float ratio)
    {
        for (int i = 0; i < 60 && contrast (c, against) < ratio; ++i)
            c = isLight() ? c.darker (0.05f) : c.brighter (0.05f);
        return c;
    }

    /** The surface controls sit on that gives the least contrast in this theme. */
    inline juce::Colour hardestSurface()                { return isLight() ? Colours::panelDark : Colours::panelLight; }

    /** A colour carrying meaning as a mark or level (3:1, or 4.5:1 with Increase Contrast). */
    inline juce::Colour indicator (juce::Colour c)      { return ensureContrast (c, hardestSurface(), moreContrast() ? 4.5f : 3.0f); }

    /** A colour used for text (4.5:1, or 7:1 with Increase Contrast). */
    inline juce::Colour readable (juce::Colour c)       { return ensureContrast (c, hardestSurface(), moreContrast() ? 7.0f : 4.5f); }

    /** Hash marks, control tracks and outlines: the grid colour, made visible enough to read. */
    inline juce::Colour control()                       { return indicator (Colours::gridBar); }

    /** A text field's fill: set off from the panels and dialogs it sits in (paler by day, deeper
        at night). Its outline (fieldOutline()) is what makes it findable. */
    inline juce::Colour field()                         { return isLight() ? Colours::panel.interpolatedWith (juce::Colours::white, 0.8f) : Colours::background; }

    /** A text field's outline: 3:1 against any surface a field sits on, including panelLight
        (the darkest by day, the lightest at night). */
    inline juce::Colour fieldOutline()                  { return ensureContrast (Colours::gridBar, Colours::panelLight, 3.0f); }

    /** Text or a glyph on a filled colour (a disc, a chip): whichever of black or white reads better. */
    inline juce::Colour inkOn (juce::Colour fill)
    {
        return contrast (juce::Colours::white, fill) >= contrast (juce::Colour (0xff111112), fill) ? juce::Colours::white : juce::Colour (0xff111112);
    }

    inline const bool initialised = [] { apply (Themes::dark); return true; }();

    /** Adds a text field to a dialog, inset so its text clears the field's rounded ends.
        Use instead of AlertWindow::addTextEditor. */
    inline juce::TextEditor* addTextField (juce::AlertWindow& aw, const juce::String& name, const juce::String& text,
                                           const juce::String& label = {})
    {
        aw.addTextEditor (name, text, label);
        auto* ed = aw.getTextEditor (name);
        ed->setIndents (10, ed->getTopIndent());
        return ed;
    }

    /** A dialog with see-through corners, so its rounded panel shows: JUCE makes windows opaque. */
    inline juce::AlertWindow* newAlertWindow (const juce::String& title, const juce::String& message)
    {
        auto* aw = new juce::AlertWindow (title, message, juce::MessageBoxIconType::NoIcon);
        aw->setOpaque (false);
        return aw;
    }
}

//==============================================================================
/** The LED screens on Elsewhere's devices (the synths' displays, the EQ's graph, a channel's EQ
    curve in the mixer): mint light on black, a dark screen in both themes, like hardware. */
namespace Led
{
    inline juce::Colour screen()    { return juce::Colour (0xff060908); }
    inline juce::Colour ink()       { return juce::Colour (0xff8ef5cb); }
    inline juce::Colour dim()       { return ink().withAlpha (0.45f); }
    inline juce::Colour faint()     { return ink().withAlpha (0.12f); }
    inline juce::Colour grid()      { return ink().withAlpha (0.07f); }
}

//==============================================================================
class ElsewhereLookAndFeel : public juce::LookAndFeel_V4
{
public:
    ElsewhereLookAndFeel()     { refreshColours(); }

    /** Re-reads the current theme's colours. */
    void refreshColours()
    {
        auto scheme = juce::LookAndFeel_V4::ColourScheme {
            Colours::background,   // windowBackground
            Colours::panel,        // widgetBackground
            Colours::panelDark,    // menuBackground
            Colours::outline,      // outline
            Colours::text,         // defaultText
            Colours::panelLight,   // defaultFill
            Colours::textInverse,  // highlightedText
            Colours::accent,       // highlightedFill
            Colours::text          // menuText
        };
        setColourScheme (scheme);

        setColour (juce::ResizableWindow::backgroundColourId, Colours::background);
        setColour (juce::TextButton::buttonColourId, Colours::panelLight);
        setColour (juce::TextButton::buttonOnColourId, Colours::accent);
        setColour (juce::TextButton::textColourOffId, Colours::text);
        setColour (juce::TextButton::textColourOnId, Colours::textInverse);
        setColour (juce::Slider::thumbColourId, Colours::text);
        setColour (juce::Slider::trackColourId, Colours::accent);
        setColour (juce::Slider::backgroundColourId, Colours::panelDark);
        setColour (juce::Slider::rotarySliderFillColourId, Colours::accent);
        setColour (juce::Slider::rotarySliderOutlineColourId, Colours::gridBar);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Label::textColourId, Colours::text);
        setColour (juce::ComboBox::backgroundColourId, Colours::panelLight);
        setColour (juce::PopupMenu::backgroundColourId, Colours::panel.withAlpha (0.99f));  // so its window can have round corners
        setColour (juce::PopupMenu::highlightedBackgroundColourId, Colours::accent);
        setColour (juce::PopupMenu::highlightedTextColourId, Colours::textInverse);
        setColour (juce::PopupMenu::textColourId, Colours::text);
        setColour (juce::ComboBox::textColourId, Colours::text);
        setColour (juce::ComboBox::arrowColourId, Colours::textDim);
        setColour (juce::TextEditor::textColourId, Colours::text);
        setColour (juce::TextEditor::highlightColourId, Colours::accent.withAlpha (0.35f));
        setColour (juce::ToggleButton::textColourId, Colours::text);
        setColour (juce::ToggleButton::tickColourId, Colours::accent);
        setColour (juce::ToggleButton::tickDisabledColourId, Colours::textDim);
        setColour (juce::Slider::textBoxTextColourId, Colours::text);
        setColour (juce::AlertWindow::backgroundColourId, Colours::panel);
        setColour (juce::AlertWindow::textColourId, Colours::text);
        setColour (juce::AlertWindow::outlineColourId, Colours::outline);
        setColour (juce::TooltipWindow::backgroundColourId, juce::Colours::transparentBlack);  // drawTooltip fills a rounded panelLight
        setColour (juce::TooltipWindow::textColourId, Colours::text);
        setColour (juce::TooltipWindow::outlineColourId, juce::Colours::transparentBlack);
        setColour (juce::TreeView::linesColourId, Colours::textDim);
        setColour (juce::ScrollBar::thumbColourId, Colours::gridBar);
        setColour (juce::TreeView::backgroundColourId, Colours::panel);
        setColour (juce::TreeView::selectedItemBackgroundColourId, Colours::accent.withAlpha (0.35f));
        setColour (juce::DirectoryContentsDisplayComponent::highlightColourId, Colours::accent.withAlpha (0.35f));
        setColour (juce::DirectoryContentsDisplayComponent::textColourId, Colours::text);
        // Text fields: a fill set off from the surface, an outline at 3:1 so the field can be
        // found, and a heavier ink outline once it has focus
        setColour (juce::TextEditor::backgroundColourId, Theme::field());
        setColour (juce::TextEditor::outlineColourId, Theme::fieldOutline());
        setColour (juce::TextEditor::focusedOutlineColourId, Colours::accent);
        // AlertWindow::addTextEditor gives its fields the ComboBox outline colour (our combo
        // boxes draw none), so this is the outline of every text field in a dialog
        setColour (juce::ComboBox::outlineColourId, Theme::fieldOutline());
        setColour (juce::ListBox::backgroundColourId, Colours::panel);
        setColour (juce::TabbedButtonBar::tabOutlineColourId, Colours::outline);
        setColour (juce::CaretComponent::caretColourId, Colours::accent);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override
    {
        return juce::FontOptions (juce::jmin (13.0f, (float) buttonHeight * 0.6f));
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& backgroundColour,
                               bool isMouseOver, bool isButtonDown) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        auto c = backgroundColour;

        auto shade = [] (juce::Colour col, float amount) { return Theme::isLight() ? col.darker (amount * 0.6f) : col.brighter (amount); };

        if (isButtonDown)       c = shade (c, 0.15f);
        else if (isMouseOver)   c = shade (c, 0.07f);

        // Orbit: flat, no outline, fully rounded, so a square key is a disc and a wide one a capsule
        g.setColour (c);
        g.fillRoundedRectangle (r, juce::jmin (r.getWidth(), r.getHeight()) * 0.5f);

        // With Increase Contrast, a key whose fill barely shows on the panel gets an outline
        if (Theme::moreContrast() && Theme::contrast (Colours::panel.overlaidWith (c), Colours::panel) < 3.0f)
        {
            g.setColour (Theme::control());
            g.drawRoundedRectangle (r.reduced (0.5f), juce::jmin (r.getWidth(), r.getHeight()) * 0.5f - 0.5f, 1.0f);
        }
    }

    /** The ink for a button's label: its text colour, unless that's too faint on the button's own
        fill (a dark accent capsule with dark text, say), when it becomes white or near-black,
        whichever reads better. The fill is judged over the panel it sits on. */
    static juce::Colour buttonInk (juce::TextButton& b)
    {
        const bool on = b.getToggleState();
        auto ink  = b.findColour (on ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId);
        auto fill = Colours::panel.overlaidWith (b.findColour (on ? juce::TextButton::buttonOnColourId : juce::TextButton::buttonColourId));

        if (Theme::contrast (ink, fill) < 4.5f)
            ink = Theme::inkOn (fill);

        return ink.withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.5f);
    }

    /** Keys small enough to be discs (m, s, a number) show their text centred, without the usual
        side indents that would cut it short. Wider buttons inset it as JUCE does. */
    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        auto font = getTextButtonFont (b, b.getHeight());
        g.setFont (font);
        g.setColour (buttonInk (b));

        if (b.getWidth() <= b.getHeight() * 3 / 2)
        {
            g.drawText (b.getButtonText(), b.getLocalBounds(), juce::Justification::centred, false);
            return;
        }

        const int yIndent = juce::jmin (4, b.proportionOfHeight (0.3f));
        const int cornerSize = juce::jmin (b.getHeight(), b.getWidth()) / 2;
        const int fontHeight = juce::roundToInt (font.getHeight() * 0.6f);
        const int leftIndent  = juce::jmin (fontHeight, 2 + cornerSize / (b.isConnectedOnLeft()  ? 4 : 2));
        const int rightIndent = juce::jmin (fontHeight, 2 + cornerSize / (b.isConnectedOnRight() ? 4 : 2));
        const int textWidth = b.getWidth() - leftIndent - rightIndent;

        if (textWidth > 0)
        {
            // One line: a name too long to fit ends in "..." (hovering shows all of it, see Tooltips)
            g.drawText (b.getButtonText(), leftIndent, yIndent, textWidth, b.getHeight() - yIndent * 2,
                        juce::Justification::centred, true);

            // Something switched off (a bypassed insert) is struck through, so its fainter ink isn't the only sign
            if (b.getProperties()["struckThrough"])
            {
                const auto w = juce::jmin ((float) textWidth, juce::GlyphArrangement::getStringWidth (font, b.getButtonText()));
                g.fillRect (juce::Rectangle<float> (w, 1.0f).withCentre ({ (float) b.getWidth() * 0.5f, (float) b.getHeight() * 0.5f + 0.5f }));
            }
        }
    }

    /** True when a button's text is cut short with "...", so hovering it should show all of it. */
    bool isTextCut (juce::TextButton& b)
    {
        const auto font = getTextButtonFont (b, b.getHeight());
        const auto w = juce::GlyphArrangement::getStringWidth (font, b.getButtonText());

        if (b.getWidth() <= b.getHeight() * 3 / 2)
            return w > (float) b.getWidth();

        const int cornerSize = juce::jmin (b.getHeight(), b.getWidth()) / 2;
        const int fontHeight = juce::roundToInt (font.getHeight() * 0.6f);
        const int indents = juce::jmin (fontHeight, 2 + cornerSize / (b.isConnectedOnLeft()  ? 4 : 2))
                          + juce::jmin (fontHeight, 2 + cornerSize / (b.isConnectedOnRight() ? 4 : 2));
        return w > (float) (b.getWidth() - indents);
    }

    /** Labels one line high keep to one line: text that doesn't fit ends in "..." rather than
        being squeezed or wrapped (hovering shows all of it). Taller labels wrap as before. */
    static bool isSingleLine (juce::Label& l, const juce::Font& font, juce::Rectangle<int> area)
    {
        return ! l.getText().containsChar ('\n') && (float) area.getHeight() < font.getHeight() * 2.0f;
    }

    void drawLabel (juce::Graphics& g, juce::Label& l) override
    {
        const auto font = getLabelFont (l);
        const auto area = getLabelBorderSize (l).subtractedFrom (l.getLocalBounds());

        if (l.isBeingEdited() || ! isSingleLine (l, font, area))
            return juce::LookAndFeel_V4::drawLabel (g, l);

        g.fillAll (l.findColour (juce::Label::backgroundColourId));
        g.setColour (l.findColour (juce::Label::textColourId).withMultipliedAlpha (l.isEnabled() ? 1.0f : 0.5f));
        g.setFont (font);
        g.drawText (l.getText(), area, l.getJustificationType(), true);
        g.setColour (l.findColour (juce::Label::outlineColourId));
        g.drawRect (l.getLocalBounds());
    }

    bool isTextCut (juce::Label& l)
    {
        const auto font = getLabelFont (l);
        const auto area = getLabelBorderSize (l).subtractedFrom (l.getLocalBounds());
        return ! l.isBeingEdited() && isSingleLine (l, font, area)
            && juce::GlyphArrangement::getStringWidth (font, l.getText()) > (float) area.getWidth();
    }

    /** Knob body and dot, as on Somewhere's Orbit design: a raised disc with an ink dot. */
    static juce::Colour knobBody()      { return Colours::panelLight; }
    static juce::Colour knobPointer()   { return Colours::text; }

    /** Where a knob's lit marks start: the centre for a knob that goes both ways (pan, a gain
        from -24 to +24 dB), the bottom of its travel otherwise. A slider can set its own with the
        "origin" property (a proportion of its travel). */
    static float knobOrigin (juce::Slider& s)
    {
        if (s.getProperties().contains ("origin"))
            return (float) s.getProperties()["origin"];

        const auto lo = s.getMinimum(), hi = s.getMaximum();

        if (lo < 0.0 && hi > 0.0 && std::abs (lo + hi) < (hi - lo) * 1.0e-3)
            return (float) s.valueToProportionOfLength (0.0);

        return 0.0f;
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float pos,
                           float startAngle, float endAngle, juce::Slider& s) override
    {
        // A ring of marks round a disc with a pointer line. The marks light up from the knob's
        // origin to its value, so they are the value bar too. While the knob is being turned, the
        // disc shows the value instead.
        auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat().reduced (0.5f);
        const auto size = juce::jmin (bounds.getWidth(), bounds.getHeight());
        const auto centre = bounds.getCentre();
        const auto markLen = juce::jlimit (2.5f, 6.0f, size * 0.1f);
        const auto gap = juce::jlimit (2.0f, 3.5f, size * 0.06f);
        const auto radius = size * 0.5f - markLen - gap;
        const int marks = size >= 48.0f ? 21 : size >= 30.0f ? 15 : 11;
        const auto markWidth = size >= 30.0f ? 1.75f : 1.5f;

        const auto lit = s.isColourSpecified (juce::Slider::rotarySliderFillColourId)
                       ? Theme::indicator (s.findColour (juce::Slider::rotarySliderFillColourId))
                       : Colours::text;
        const auto unlit = Theme::moreContrast() ? Theme::control() : Colours::gridBar;
        const auto origin = knobOrigin (s);
        const bool bipolar = origin > 0.0f;
        const auto lo = juce::jmin (origin, pos), hi = juce::jmax (origin, pos);
        const auto half = 0.5f / (float) (marks - 1);

        for (int i = 0; i < marks; ++i)
        {
            const auto p = (float) i / (float) (marks - 1);
            const auto a = startAngle + p * (endAngle - startAngle);
            const auto dir = juce::Point<float> (std::sin (a), -std::cos (a));
            const bool on = s.isEnabled() && (bipolar ? (p >= lo - half && p <= hi + half)
                                                      : (pos > 0.001f && p <= pos + half));
            g.setColour (on ? lit : unlit);
            g.drawLine (juce::Line<float> (centre + dir * (radius + gap), centre + dir * (radius + gap + markLen)), markWidth);
        }

        const auto disc = juce::Rectangle<float> (radius * 2.0f, radius * 2.0f).withCentre (centre);
        const bool turning = s.isMouseButtonDown() && s.isEnabled() && radius * 2.0f >= 24.0f;

        g.setColour (turning ? Colours::text : knobBody());
        g.fillEllipse (disc);

        if (Theme::moreContrast() && ! turning)
        {
            g.setColour (Theme::control());
            g.drawEllipse (disc.reduced (0.5f), 1.0f);
        }

        if (turning)
        {
            g.setColour (Colours::textInverse);
            g.setFont (juce::FontOptions (juce::jlimit (8.5f, 12.0f, radius * 0.55f), juce::Font::bold));
            g.drawFittedText (s.getTextFromValue (s.getValue()), disc.reduced (radius * 0.16f, 0.0f).toNearestInt(),
                              juce::Justification::centred, 1, 0.7f);
            return;
        }

        const auto angle = startAngle + pos * (endAngle - startAngle);
        const auto dir = juce::Point<float> (std::sin (angle), -std::cos (angle));
        g.setColour (s.isEnabled() ? knobPointer() : Colours::textDim);
        g.drawLine (juce::Line<float> (centre + dir * radius * 0.3f, centre + dir * (radius - juce::jmax (2.5f, radius * 0.18f))),
                    juce::jlimit (1.5f, 2.5f, size * 0.05f));
    }

    //==============================================================================
    /** Vertical faders: a thin track washed in the track's colour and filled up to the level, and
        a cap pinched in at its waist, with a line across its middle to read the level against
        the scale beside it. Without a colour of its own (the mixer's faders), it's all ink. */
    static constexpr float faderWidth = 4.0f, capWidth = 30.0f, capHeight = 40.0f;

    /** The cap's outline, centred on (cx, cy). */
    static juce::Path faderCap (float cx, float cy, float w, float h)
    {
        const float l = cx - w * 0.5f, r = cx + w * 0.5f, t = cy - h * 0.5f, b = cy + h * 0.5f;
        const float k = w * 0.085f, rr = 4.0f;
        juce::Path p;
        p.startNewSubPath (l + rr, t);
        p.lineTo (r - rr, t);
        p.quadraticTo (r, t, r, t + rr);
        p.quadraticTo (r - k, cy, r, b - rr);
        p.quadraticTo (r, b, r - rr, b);
        p.lineTo (l + rr, b);
        p.quadraticTo (l, b, l, b - rr);
        p.quadraticTo (l + k, cy, l, t + rr);
        p.quadraticTo (l, t, l + rr, t);
        p.closeSubPath();
        return p;
    }

    int getSliderThumbRadius (juce::Slider& s) override
    {
        if (s.getSliderStyle() == juce::Slider::LinearVertical)
            return (int) (capHeight * 0.5f);
        if (isThinFader (s))
            return 5;
        return juce::LookAndFeel_V4::getSliderThumbRadius (s);
    }

    /** Horizontal faders without a text box (e.g. a track header's volume): a thin line and a dot. */
    static bool isThinFader (juce::Slider& s)
    {
        const auto style = s.getSliderStyle();
        return (style == juce::Slider::LinearBar || style == juce::Slider::LinearHorizontal) && s.getTextBoxPosition() == juce::Slider::NoTextBox;
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos, float minPos, float maxPos,
                           juce::Slider::SliderStyle style, juce::Slider& s) override
    {
        juce::ignoreUnused (minPos, maxPos);
        auto r = juce::Rectangle<int> (x, y, width, height).toFloat();
        const bool coloured = s.isColourSpecified (juce::Slider::trackColourId);
        const auto colour = s.findColour (juce::Slider::trackColourId);

        if (style == juce::Slider::LinearVertical)
        {
            // The cap's centre travels from top to bottom; the track runs a little past both ends
            const float w = juce::jmin (faderWidth, r.getWidth()), cx = r.getCentreX();
            auto track = juce::Rectangle<float> (cx - w * 0.5f, r.getY() - w * 0.5f, w, r.getHeight() + w);
            g.setColour (coloured ? Theme::tint (colour) : Colours::gridBar);
            g.fillRoundedRectangle (track, w * 0.5f);
            // Below the cap, a quieter ink: the cap, the marks and the numbers carry the level
            g.setColour (coloured ? colour : Colours::textDim);
            g.fillRoundedRectangle (track.withTop (juce::jmin (sliderPos, track.getBottom() - w)), w * 0.5f);

            const float cw = juce::jmin (capWidth, r.getWidth()), ch = juce::jmin (capHeight, cw * 1.4f);
            auto cap = faderCap (cx, sliderPos, cw, ch);
            juce::DropShadow (juce::Colours::black.withAlpha (Theme::isLight() ? 0.18f : 0.5f), 8, { 0, 2 }).drawForPath (g, cap);
            g.setColour (Colours::text);
            g.fillPath (cap);

            // The line to read the level by, in the track's colour
            g.setColour (coloured ? colour : Colours::textInverse.withAlpha (0.8f));
            g.fillRect (juce::Rectangle<float> (cw - 3.0f, 1.0f).withCentre ({ cx, sliderPos }));
            return;
        }

        if (isThinFader (s))
        {
            const float cy = r.getCentreY();
            auto line = juce::Rectangle<float> (r.getX(), cy - 2.0f, r.getWidth(), 4.0f);
            g.setColour (Colours::gridBar);
            g.fillRoundedRectangle (line, 2.0f);
            g.setColour (Colours::textDim);
            g.fillRoundedRectangle (line.withRight (sliderPos), 2.0f);
            g.setColour (Colours::text);
            g.fillEllipse (juce::Rectangle<float> (10.0f, 10.0f).withCentre ({ juce::jlimit (r.getX() + 5.0f, r.getRight() - 5.0f, sliderPos), cy }));
            return;
        }

        if (style == juce::Slider::LinearBar)
        {
            // A capsule filled up to the value, with its text on top
            g.setColour (Colours::panelLight);
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            g.setColour (coloured ? colour.withAlpha (0.55f) : Colours::gridBar);
            g.fillRoundedRectangle (r.withRight (juce::jmax (r.getX() + r.getHeight(), sliderPos)), r.getHeight() * 0.5f);
            return;
        }

        juce::LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, minPos, maxPos, style, s);
    }

    void drawComboBox (juce::Graphics& g, int width, int height, bool, int, int, int, int, juce::ComboBox& box) override
    {
        auto r = juce::Rectangle<int> (width, height).toFloat();
        g.setColour (box.findColour (juce::ComboBox::backgroundColourId));
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);

        if (Theme::moreContrast())
        {
            g.setColour (Theme::control());
            g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f - 0.5f, 1.0f);
        }

        // A small chevron
        const float cx = r.getRight() - r.getHeight() * 0.55f, cy = r.getCentreY();
        juce::Path p;
        p.startNewSubPath (cx - 3.5f, cy - 1.75f);
        p.lineTo (cx, cy + 1.75f);
        p.lineTo (cx + 3.5f, cy - 1.75f);
        g.setColour (box.findColour (juce::ComboBox::arrowColourId));
        g.strokePath (p, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void positionComboBoxText (juce::ComboBox& box, juce::Label& label) override
    {
        label.setBounds (juce::jmax (8, box.getHeight() / 3), 1, box.getWidth() - box.getHeight() - 4, box.getHeight() - 2);
        label.setFont (getComboBoxFont (box));
    }

    //==============================================================================
    // Menus, dialogs, tooltips and text fields are rounded like everything else. Menus and dialogs
    // are windows of their own, which JUCE makes opaque; theirs are made see-through (a menu's
    // background colour is a hair off opaque, a dialog is set so) and the shadow follows the shape.
    static constexpr float windowCorner = 12.0f;

    void drawPopupMenuBackground (juce::Graphics& g, int width, int height) override
    {
        g.setColour (Colours::panel);
        g.fillRoundedRectangle (juce::Rectangle<int> (width, height).toFloat(), windowCorner);
    }

    int getPopupMenuBorderSize() override      { return 6; }

    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
                            bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
                            const juce::String& shortcutKeyText, const juce::Drawable* icon, const juce::Colour* textColour) override
    {
        // The highlight is a rounded bar inside the menu's padding, not a block across it
        if (isHighlighted && isActive && ! isSeparator)
        {
            g.setColour (findColour (juce::PopupMenu::highlightedBackgroundColourId));
            g.fillRoundedRectangle (area.toFloat(), 7.0f);

            auto ink = findColour (juce::PopupMenu::highlightedTextColourId);
            return juce::LookAndFeel_V4::drawPopupMenuItem (g, area, false, true, false, isTicked, hasSubMenu, text, shortcutKeyText, icon, &ink);
        }

        juce::LookAndFeel_V4::drawPopupMenuItem (g, area, isSeparator, isActive, isHighlighted, isTicked, hasSubMenu, text, shortcutKeyText, icon, textColour);
    }

    juce::AlertWindow* createAlertWindow (const juce::String& title, const juce::String& message, const juce::String& button1,
                                          const juce::String& button2, const juce::String& button3, juce::MessageBoxIconType iconType,
                                          int numButtons, juce::Component* associatedComponent) override
    {
        auto* aw = juce::LookAndFeel_V4::createAlertWindow (title, message, button1, button2, button3, iconType, numButtons, associatedComponent);
        aw->setOpaque (false);
        return aw;
    }

    /** A rounded panel with the title and message; no icon, the title says what it is. */
    void drawAlertBox (juce::Graphics& g, juce::AlertWindow& alert, const juce::Rectangle<int>& textArea, juce::TextLayout& textLayout) override
    {
        g.setColour (alert.findColour (juce::AlertWindow::backgroundColourId));
        g.fillRoundedRectangle (alert.getLocalBounds().toFloat(), windowCorner);
        textLayout.draw (g, textArea.toFloat());
    }

    void drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height) override
    {
        g.setColour (Colours::panelLight);
        g.fillRoundedRectangle (juce::Rectangle<int> (width, height).toFloat(), juce::jmin (8.0f, (float) height * 0.5f));
        juce::LookAndFeel_V4::drawTooltip (g, text, width, height);
    }

    void fillTextEditorBackground (juce::Graphics& g, int width, int height, juce::TextEditor& ed) override
    {
        g.setColour (ed.findColour (juce::TextEditor::backgroundColourId));
        g.fillRoundedRectangle (juce::Rectangle<int> (width, height).toFloat(), textEditorCorner (ed, height));
    }

    /** Fields are rounded like buttons; one opened over a knob (InlineField's "round") is a capsule. */
    static float textEditorCorner (juce::TextEditor& ed, int height)
    {
        return ed.getProperties()["round"] ? (float) height * 0.5f : juce::jmin (8.0f, (float) height * 0.5f);
    }

    void drawTextEditorOutline (juce::Graphics& g, int width, int height, juce::TextEditor& ed) override
    {
        if (! ed.isEnabled())
            return;

        auto focused = ed.hasKeyboardFocus (true) && ! ed.isReadOnly();
        auto c = ed.findColour (focused ? juce::TextEditor::focusedOutlineColourId : juce::TextEditor::outlineColourId);

        if (c.isTransparent())
            return;

        const float thickness = focused ? 2.0f : 1.0f;
        g.setColour (c);
        g.drawRoundedRectangle (juce::Rectangle<int> (width, height).toFloat().reduced (thickness * 0.5f),
                                textEditorCorner (ed, height) - thickness * 0.5f, thickness);
    }

    void drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height,
                        bool isVertical, int thumbStart, int thumbSize, bool isMouseOver, bool isDown) override
    {
        auto thumb = isVertical ? juce::Rectangle<int> (x, thumbStart, width, thumbSize)
                                : juce::Rectangle<int> (thumbStart, y, thumbSize, height);
        auto thumbColour = Theme::isLight() ? Colours::gridBar.darker (isDown ? 0.3f : isMouseOver ? 0.15f : 0.0f)
                                            : Colours::gridBar.brighter (isDown ? 0.5f : isMouseOver ? 0.3f : 0.15f);
        g.setColour (thumbColour);
        g.fillRoundedRectangle (thumb.reduced (2).toFloat(), 3.0f);
    }
};

} // namespace elsewhere
