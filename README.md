<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/logo-on-dark.png">
    <img src="docs/images/logo-on-light.png" alt="Elsewhere" width="480">
  </picture>
</h1>

*Join us in the Extended Present, in Elsewhere.*

Elsewhere is a free, open-source DAW, built for playing and producing music with other people remotely: 
share a project through Dropbox or iCloud Drive and work on it together, or play live with each other in real time.

Built on [Tracktion Engine](https://github.com/Tracktion/tracktion_engine) (audio engine, clip launching,
rendering) and [JUCE](https://juce.com) (UI). Audio and MIDI devices are Elsewhere's own (`src/io`: CoreAudio and
CoreMIDI on a Mac, WASAPI and Windows MIDI on Windows), and so are its plug-in hosts (`src/host`): VST3 on the
[VST3 SDK](https://github.com/steinbergmedia/vst3sdk)'s interfaces, Audio Units on Apple's AudioToolbox, and CLAP
on the [CLAP SDK](https://github.com/free-audio/clap). It runs on macOS 10.15 Catalina
or newer as a universal binary (Intel + Apple Silicon), and on 64-bit Windows with an installer or a portable zip
(built by `.github/workflows/windows.yml`).

**Download** the latest version from [the website](https://elsewhere.audio/) or from
[GitHub Releases](https://github.com/sigsound/elsewhere/releases/latest). After that, Elsewhere updates itself:
it looks for a new version once a day (**Options → Check for Updates Automatically**) or when you choose
**Check for Updates…** (in the Elsewhere menu on a Mac, Help on Windows), and installs it when you say so.

**Somewhere**, the companion sampler for iPhone and Android, sends what you record straight into Elsewhere
and links with it over Wi-Fi. It's [sold separately](https://somewhere.audio/); the protocol it speaks is documented in
`src/SomewhereLink.h`.

**Community:** share what you make, get help and suggest features on [Discord](https://discord.gg/B6ZrShSqSd).

## A look around

<picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/screenshots/arrangement-dark.webp"><img src="docs/images/screenshots/arrangement-light.webp" alt="The arrangement: a vocal, a guitar group, keys, bass and a drum track in sections, with comments on the clips and a collaborator in the project"></picture>

*The arrangement, with a collaborator in the project (top right), their comments on the clips, and the piano roll below.*

<table>
<tr>
<td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/screenshots/devices-dark.webp"><img src="docs/images/screenshots/devices-light.webp" alt="Elsewhere Poly in the device chain"></picture><br><b>Devices.</b> Elsewhere's own instruments and effects, each with its full panel in the chain.</td>
<td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/screenshots/drums-dark.webp"><img src="docs/images/screenshots/drums-light.webp" alt="The drum designer for a Chorus section"></picture><br><b>Drum tracks.</b> Drag out sections, then pick a style and a feel; the pattern follows.</td>
</tr>
<tr>
<td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/screenshots/comments-dark.webp"><img src="docs/images/screenshots/comments-light.webp" alt="Comments on a project, read like a book"></picture><br><b>Comments.</b> Notes on a stretch of a track, in song order, from everyone on the project.</td>
<td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/screenshots/session-dark.webp"><img src="docs/images/screenshots/session-light.webp" alt="The session grid with clips in four scenes"></picture><br><b>Session view.</b> Launch clips and scenes, and record the performance into the arrangement.</td>
</tr>
<tr>
<td width="50%"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/screenshots/mixer-dark.webp"><img src="docs/images/screenshots/mixer-light.webp" alt="The mixer"></picture><br><b>Mixer.</b> Faders, pans, sends and inserts, with groups as one strip.</td>
<td width="50%"></td>
</tr>
</table>

Screenshots show "Night Drive", a demo song built by `scripts/make-screenshots.py`. They follow your GitHub theme, light or dark.

## Build

Requirements: Xcode (command-line tools), CMake 3.22+, Ninja.

```bash
git submodule update --init
# libdatachannel (live sessions) has dependencies of its own
git -C libs/libdatachannel submodule update --init --recursive
# Tracktion's JUCE submodule uses an SSH URL; fetch it over HTTPS instead
git -C libs/tracktion_engine config submodule.modules/juce.url https://github.com/juce-framework/JUCE.git
git -C libs/tracktion_engine submodule update --init modules/juce
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target Elsewhere
open build/Elsewhere_artefacts/Release/Elsewhere.app
```

To work in Xcode (debugger, Instruments), generate the project with its two schemes. Don't edit the Xcode project by hand; re-run this after adding files:

```bash
scripts/xcode.sh --open
```

Pick **Elsewhere (Debug)** to track down problems (it stops on failed sanity checks), or **Elsewhere (Release)** for full-speed playing and recording. Xcode builds target macOS 12+ because Xcode 27 won't go lower; release builds made from the command line support macOS 10.15 Catalina.

### App icon

The icon is four of Somewhere's Orbit marks sharing one dot, for collaboration: two opposed pairs, the second turned 75 degrees, in violet. Where the pairs cross, the colour deepens. On a Mac it comes from `resources/AppIcon.icon`, an Icon Composer file with a separate picture for light, dark and tinted (macOS 26 and later follow the system appearance; older versions show the light one). Windows and the About window use `resources/AppIcon.png`, which `scripts/make-icon.py` makes from `resources/Logo.png` (needs Pillow). Rebuild after changing either.

The wordmark in the About window is a picture of the letters in the same violet: `resources/WordmarkLight.png` for light themes and `WordmarkDark.png`, a lighter violet, for dark. Both are the same size, and `src/Wordmark.h` records where the letters sit in them, so keep that in step if you replace them. Rebuild afterwards.

`resources/Mark.svg` and `resources/Wordmark.svg` are the mark and wordmark as vectors. The transport bar draws the mark from the same shapes (`src/Mark.h`), so keep the two in step. `docs/images/logo-on-light.png` and `logo-on-dark.png` are the mark and wordmark side by side, for the README.

### Signing

Builds from source are signed locally, which is all you need to run them. Official releases are signed and
notarized by Fuzz LLC: see [docs/RELEASING.md](docs/RELEASING.md). If you distribute your own build, give it
your own bundle ID (`-DELSEWHERE_BUNDLE_ID=`) and name (see [TRADEMARKS.md](TRADEMARKS.md)).

Dev flags:
- `--no-audio` skips opening the audio device.
- `--snapshot <dir>` renders the main views to PNGs and then quits.
- `--showcase <dir>` builds a demo song and saves each main view, dark and light, for the README (`scripts/make-screenshots.py` runs it).
  Add `--collab-shots` for pictures of editing together (pointers, a ping, talking, Follow, someone who can't connect) for release notes.
  Add `--together-shots` for pictures of a pointer over the top bar, someone recording, and the update prompt.
- `--collab-test <A|B|C> <dir>` runs a scripted collaboration session (used by `scripts/tests/collab-sync.sh`).
- `--net-test <A|B> <dir>` runs a scripted session of editing together over the live connection (used by `scripts/tests/collab-network.sh`).
- `--update-test <dir>` finds the latest release and downloads and checks it as an update would; on a Mac it also unpacks the new app into `<dir>` and swaps it in for a stand-in, without touching the running app.
- `--device-test <dir>` checks Elsewhere's built-in devices, drum patterns and modulators; `--plugin-test <dir>` checks installed test plug-ins (Surge XT, Valhalla Supermassive, Sitala); `--clap-test <dir>`, `--vst3-test <dir>` and `--au-test <dir>` check hosting that format with Surge XT and Surge XT Effects (scanning, playing, automation, saving and reopening, the editor, and a broken plug-in failing cleanly; for VST3 and AU, also that the ids, parameter order and saved state match JUCE's hosts, so existing projects open unchanged).
- `--juce-plugins` (or `ELSEWHERE_JUCE_PLUGINS` set, or a build with `-DELSEWHERE_OWN_PLUGIN_HOSTS=OFF`) hosts VST3 and Audio Units with JUCE's hosts instead of Elsewhere's own. Projects and the plug-in list are the same either way.

## Features

- **Session view**: clip-launcher grid with scenes, launch quantisation, per-track mixer strips (arm/solo/mute, fader, pan, meters), and drag-and-drop of audio loops (warped to tempo) and MIDI files into slots.
- **Arrangement view**: timeline with bars/beats grid and snapping, clips you can move, trim, fade, split, duplicate, loop, reverse, normalize, and move between tracks, waveform display, a loop brace (drag either end's dot to resize it), follow-playhead, zoom (Cmd+scroll or pinch), and resizable tracks.
- **Normalize**: bring a clip to a set level. Right-click a clip (or several) → Normalize…, a track's menu → Normalize Track…, or the clip editor. Choose **Peak** (the loudest sample, in dBFS) or **Loudness** (BS.1770, in LUFS, which brings up quiet takes with a few loud spikes), a target, and, for several clips, whether they move individually, per track or all together. The dialog shows the gain change before you apply it. It sets the clip's gain rather than rewriting the audio, so it can be undone or adjusted in the clip's Gain knob.
- **Clip editor**: drag across an audio clip's waveform to select part of it (it starts with all of it selected), then right-click to normalize, reverse, delete (or press Delete), trim to it, split at it, or comment on it. Edits split the clip at the selection's edges and leave the rest alone.
- **Solo**: solos add up (solo a guitar, then its return, to hear both); Cmd-click a solo button to solo just that track.
- **Piano roll**: draw, move, resize (drag either end of a note) and delete notes, transpose (arrow keys), quantise (Q), and audition notes. Shift-select several MIDI clips in the arrangement to edit their notes together, each in its track's colour, with new notes going into the clip selected first. **Other Tracks** shows the notes of other tracks faintly behind the clip you're editing, lined up in song time, and lets you pick which tracks show; click one of those notes to edit its clip, or Shift-click to open it alongside.
- **Devices**: a device chain with Elsewhere's own devices, each with its full panel in the chain:
  - Instruments: **Mono** (Seventy, Acid and Sync Lead models), **Poly** (Prism, Quad, Velvet and Nova models, unison, chords, chorus; Nova is a two-channel flagship poly with velocity and aftertouch on every note), **Modular** (patch-cable modular synth, oversampled: VCOs, ladder filter, wavefolder, low-pass gate, ring mod, quantizer, slew, clock divider, random, sequencer, delay and more; live scopes on the jacks), **Haze** (nostalgic tape and VHS synth: wow and flutter, age, tracking glitches, chroma, hiss, slowed-down speed. It wears in as you play it: every key has a strip of tape of its own that sheds, stretches, creases and sticks, unpredictably, the more it's played live, so no two Haze instruments end up sounding alike. Keys drift out of tune as their strips stretch, never more than 35 cents; Tune brings them back to pitch, as by hand, and leaves the rest of the wear. Wear sets how fast, from held to twice as fast; Fresh Tape starts again on a new tape. The wear is saved with the instrument, and clips playing back and exports never change it. A Haze from a song sent from Somewhere and the phone's own are one instrument: their wear travels both ways over Somewhere Link), **Organic** (recorded strings, winds, harp, mallets and textures reshaped by grain clouds, a resonant body and deep expression) and **Drums** (13 synthesised and recorded kits, drop in samples).
  - Sound packs: extra sounds download once into the user's library (`~/Library/Application Support/Elsewhere/Sounds`) instead of shipping in the app. Organic offers its pack (Organic Sounds, 123 MB, from VSCO 2 Community Edition, CC0) the first time it opens, or installs it from a zip; built-in sources play until then. `scripts/build-organic-pack.py` builds the pack.
  - MIDI effects: **Arpeggiator** and **Step Sequencer** (up to eight named rows of 32 steps to draw on, one for each note or drum; every step has its own velocity, length, chance, repeats, nudge, pitch and "every Nth time"; rows that go round at their own length; scales; forwards, backwards, bounce or random), both tempo-synced.
  - Audio effects: **EQ** (8 bands, analyzer), **Compressor** (6 character models), **Reverb**, **Tape Echo** (a tape loop with three playback heads, wow and flutter, and wear that makes every repeat decay differently), **Chorus** (one to three drifting voices across the stereo field), **Phaser** (slow, deep sweeps from a short delay or a chain of all-pass filters, with a hold to sweep it by hand), **Filter** (low, high or band pass, 12 to 48 dB an octave, with resonance and drive), **Pitch** (up or down by up to two octaves without changing length), **Amp** (5 amp models, impulse-response cabinets or your own IR files), **Master** (mastering chain with an assistant that sets loudness and tone) and **Somewhere Control** (filter, delay, stutter, tape stop, bitcrush, wash and lo-fi, played from an XY pad: with the mouse, or from Somewhere's FX screen with the track picked there, which adds the device if the track has none, or with every track that has it at once; moves are written as automation when AUTO is on).
  - Modulators: an **LFO** that can move any knob on its track, including plug-in parameters.
  - Plus a volume and pan utility, and **VST3, AU and CLAP plug-ins** with their own editor windows, which stay in front of the project while Elsewhere is the app in use.
- **Drum tracks (Drum Designer)**: Create → Insert Drum Track (⇧⌘D). Drag across bars on the drum track to create sections (Intro, Verse, Chorus...), each with its own style (Rock, Pop, Funk, Hip-Hop, Trap, House, Drum & Bass, Half-time), Simple/Complex × Soft/Loud feel pad, per-part variation, fills and swing. The pattern updates as you change settings or resize the section; Convert to MIDI turns it into ordinary notes. Elsewhere Drums shows a drum-kit view where you can drop samples on each drum (or a whole folder). Sections can drive drum plug-ins too: Kit Notes picks General MIDI, pads from C1, or a custom layout.
- **Session → Arrangement recording**: press Record while launching clips and scenes, and the performance is written onto the timeline.
- **Import stems**: File → Import Audio/Stems (⌘I), or drop several files at once. Each file becomes its own track, lined up at bar 1, and is copied into the project. Stems play exactly as exported, with no warping.
- **Beats from Somewhere**: send a song from the phone over Somewhere Link, drop a beat's folder (from its Beats folder) on the arrangement, or import the files in it. A sent song is saved in the project and arrives at bar 1; sending it again replaces the tracks the last send made, in one undo step. The drums arrive on a drum track as MIDI, each pad playing the same sound as on the phone (kit sounds included) in Elsewhere Drums, and the keys on a MIDI track (a track per sound when they play several); keys played by Haze, Poly, Organic, Mono or Modular arrive on that device, on the same patch with the settings changed on the phone, so the beat can be edited note by note. Keys played on a sample pad play from their stem, with their notes on a muted track to edit: sampling stays in Somewhere. Each stem arrives on a track too, muted while the MIDI plays it. If a beat arrives without a sound it needs, that part plays from its stems instead. An empty song takes the beat's tempo. Defined in `src/SomewhereBeat.h`.
- **Somewhere as a remote**: over Somewhere Link the phone picks a track (Elsewhere selects it too), sets its volume and pan, mutes, solos and arms it, turns any of its devices on or off, turns their knobs, and steps through patches and kits. It also plays, stops, loops and records. Recording from the phone writes the knob moves as automation. The phone is also a MIDI input named "Somewhere", so notes played on it play and record on the selected instrument track.
- **Export**: the mix, stems or both, as WAV, AIFF, FLAC, MP3 or Ogg Vorbis, for the song or the loop, with optional loudness targets, dither and reverb tails.
  - **AI training**: with **Reserve rights** (the default), every exported file says in its own metadata that it isn't licensed for AI training: a copyright line and a notice people see in their players, plus a machine-readable reservation from text and data mining (Article 4(3) of EU Directive 2019/790) as XMP (the PLUS DataMining property and TDMRep's `tdm:reservation`) or as a `TDM_RESERVATION` tag. Only the metadata changes: the audio is exactly what was rendered. It's a statement of your rights that software can find, not a technical lock, so it can't stop anyone who ignores it.
- **Mixing**:
  - Return tracks (⌥⌘T) with post-fader sends on every track.
  - Group tracks (⌘G) as sub-mixes you can collapse. Drag a track's header onto a group to add it, or between tracks to reorder. A group has one colour, chosen on the group, and its tracks show tones of it. A collapsed group shows everything it plays as one combined waveform, and is one strip in the Mixer.
  - Automation lanes (press **A**) for volume, pan, sends or any plug-in parameter. The **AUTO** button records knob and fader moves while playing.
- **Browser preview**: click an audio file to hear it.
- **Plug-ins**: VST3, Audio Units (on a Mac) and CLAP instruments and effects play, automate, save with the project and open their own editors. VST3s come from the standard VST3 folders, Audio Units from the system's list, and CLAPs from `/Library/Audio/Plug-Ins/CLAP` and `~/Library/Audio/Plug-Ins/CLAP` (on Windows, `Common Files\CLAP` and `%LOCALAPPDATA%\Programs\Common\CLAP`; plus any folders in `CLAP_PATH`). All three hosts are Elsewhere's own code (`src/host`), on the MIT-licensed VST3 and CLAP SDKs and Apple's AudioToolbox.
- **Crash-safe plug-in scanning**: each plug-in is scanned in a separate helper process, so a bad plug-in can't crash Elsewhere.
- **Recording**: audio from any interface input (each input shows up as mono, plus stereo pairs), and MIDI from any keyboard. Selecting an instrument track routes every MIDI input to it, armed (auto-arm), and selecting another moves them there; a track armed with its own arm button keeps them too.
- **Capture MIDI** (⇧⌘C): Elsewhere keeps the last 30 seconds played on every MIDI input, recording or not. Capture MIDI turns it into a clip, widened to whole bars.
- **Match Level**: any device can play at the level it's given, so turning it on and off compares the sound, not the loudness.
- **Reference**: choose a finished song (View → Compare with Reference…) and press **R** to switch between it and the mix, at the same loudness. It skips the master chain and never goes into an export.
- **Transport**: tempo (drag or tap), time signature, metronome, loop, and a CPU meter.
- **Look (Orbit)**: the same design as Somewhere, in light and dark (following macOS, or set in Appearance): flat greys, ink for whatever is selected or on, red only for recording, and round keys, knobs and fader thumbs. Tracks are the only things with colours (twelve, in `src/Theme.h`): a clip is a wash of its track's colour with its waveform or notes in the full colour. The designs are on the "Elsewhere · Orbit" page of the Elsewhere Design System Penpot file.
- **Projects**: each project is a self-contained folder with relative paths. Imported audio is copied in, and every save is kept, compressed, in one hidden history file beside the project (`.My Song.history`). **File → Version History…** goes back to any of them, or opens one as a separate copy.
- **Export**: the mix, stems or both, as WAV, AIFF, FLAC, MP3 or Ogg Vorbis, at a chosen loudness. **File → Export Several Projects…** exports a batch with the same settings, each into its own project's Exports folder.
- **Mastering projects**: **File → New Mastering Project…** makes a project that holds the songs of an EP or album, each one an ordinary Elsewhere project. Drag song projects in (or **Add Song…**) and they play one after another on one timeline, each a render of its mix, with a gap you set before each one (below zero, it starts under the end of the one before) and fades on its edges. Drag a song to change the gap before it, or past another song to reorder. Each song has its own mastering chain (Elsewhere Master to start with), and the album's chain comes after them all (**Album Chain**). **Measure** shows each mastered song's loudness (LUFS) and true peak, in a list and side by side; **Match Loudness** sets every song's chain to reach the album's target. Double-click a song to open its project; **File → Back to** the album (⇧⌘↑) when you're done, and the song is rendered again in the background if it changed. **Export Album…** writes each song as its own numbered file and the whole album as one, into the album's Exports folder. Songs are found beside the album when the folders move together, or where they were; a missing song shows clearly and can be found again from its menu.
- **Sessions from other DAWs**: **File → Import Session…** makes an Elsewhere project from a Pro Tools session, an Ableton Live Set, a Cubase project, AAF, or a DAWproject file. **File → Export DAWproject…** saves the arrangement as a `.dawproject` to open in Bitwig, Studio One or Cubase.
- **Sharing via Dropbox/iCloud/OneDrive**: Elsewhere warns you when your collaborator has the project open. Each computer keeps its own small, hidden lock file, so the sync service never has two versions of one to copy. If it ever keeps a copy of the project file anyway (because you both saved at once), Elsewhere moves the copy into **Version History** and says so, so the folder holds just the one project file.

## Keyboard shortcuts

| Key | Action |
|---|---|
| Space | Play / stop |
| Tab | Switch Session / Arrangement |
| Shift+Tab | Switch Clip / Device panel |
| Cmd+T / Cmd+Shift+T | New audio / MIDI track |
| Cmd+Alt+T | New return track |
| Cmd+G | Group selected tracks |
| Cmd+I | Import audio / stems |
| A | Show / hide automation lane |
| P | Point here (in a shared project: a ring where your pointer is, on everyone's screen) |
| T | Talk to everyone in a shared project (on / off) |
| Cmd+J | Go live (play together over the internet) |
| Cmd+M | MIDI Map mode (click a control, then move a knob on your controller) |
| Cmd+D, Cmd+E, Delete | Duplicate, split, delete |
| Cmd+L, Cmd+Shift+M | Loop, metronome |
| F9 | Record |
| Cmd+Z / Cmd+Shift+Z | Undo / redo |
| Cmd+, | Audio / MIDI settings |
| Up / Down | Select the track above / below |
| Alt+M, Alt+S, Alt+R | Mute, solo, arm the selected track |
| F6 / Shift+F6 | Move to the controls in the next / previous part of the window |

The transport, tracks, mixer and devices can be used from the keyboard and with a screen reader
(VoiceOver; Narrator and NVDA on Windows), and Elsewhere follows the system's Increase Contrast and
Reduce Motion settings. See [Accessibility](docs/ACCESSIBILITY.md) for what works and what doesn't yet.

## Roadmap

**Phase 1: parity basics ✅**
- Stems import, return tracks and sends, group tracks (in both views), automation lanes, browser preview, crash-safe plug-in scanning.
- Recording into Session clip slots, freezing tracks, and bouncing a track to a new audio track.
- Sample editor with warp markers.
- MIDI controller mapping (⌘M).
- Project templates (including a default template), and device presets.
- Recording a Session performance into the Arrangement (added later).

**Phase 2: working together on a shared project ✅**

Put the project folder in Dropbox (or iCloud Drive / Google Drive), turn on **File → Share Project…**, and share the folder with your collaborator. You can both have it open at the same time:
- **Syncing:** every change you make is appended to your own change log in `Collab/ops/`, and Elsewhere applies your collaborator's changes as they sync in, usually within a few seconds.
- **No conflicted copies:** each person only ever writes their own files, and only one computer writes the project file itself while you both have it open. The bookkeeping (`Collab/`, the lock files, the history) is hidden, so the folder shows the project file and its audio. Copies a sync service made anyway go into Version History.
- **Merging:** simultaneous edits are merged automatically. For the same setting, the latest change wins; simultaneously added items keep a consistent order on both machines.
- **Editing together, live:** while you both have the project open, your computers connect directly (the same connection as playing along, below), and every change reaches the other person in a few hundredths of a second instead of waiting for the cloud to sync. The change logs still sync through the folder as well, so nothing is lost if the connection drops, and whoever opens the project later catches up from them. Some networks never allow a direct connection: if Elsewhere still can't reach someone after 20 seconds, their chip shows a dashed edge and says so (edits keep syncing through the folder, more slowly; pointers, Follow and Talk wait for the connection), and it keeps trying.
- **Presence:** collaborators appear as coloured chips in the top bar, with a dot on the track they're working on. Their mouse pointers show anywhere in the window, in their colour with their name: over the tracks and the piano roll they're placed by song position, so they point at the same beat whatever your zoom, and elsewhere (the transport bar, the mixer, the browser) by the part of the window they're over.
- **Undo is yours:** undo and redo take back only your own changes. If someone has changed the same thing since you did, their change stays.
- **Follow:** click someone's chip and choose Follow to see what they see and hear what they hear: their scroll, zoom, view and the clip they have open, and their playback, which starts and stops yours from where they are. Scrolling, zooming or clicking yourself stops following. **File → Bring Everyone Here** has everyone follow you, which is handy for showing someone around.
- **Point Here (P):** a ring appears where your pointer is, on everyone's screen, with your name.
- **Talk (T):** the **talk** button by the chips puts your microphone through to everyone in the project, and their voices come straight to your speakers. It's outside the song, so it's never recorded or exported. Wear headphones, or the others will hear themselves back.
- **Comments:** notes about a stretch of a track. Click **Add Comment** in the Comments tab and drag across a track to mark what it's about (or right-click a clip → Add Comment…, or comment on a selection in the clip editor). The Comments tab reads like a book: the contents list every note in song order, the open one shows as a page, and turning pages moves the playhead to it (while playing, it turns to the note under the playhead). Notes show as numbered marks along their tracks; click one to open it. Comments sync like everything else.
- **Version History:** File → Version History… opens any earlier save as a separate copy (in a shared project it doesn't wind everyone back).
- **Audio files:** imported audio is named by content, so two people importing different files with the same name never clash. Recordings are tagged with who made them. While you're connected, a new recording goes straight to the others over the connection, a few seconds after you stop, rather than waiting for the cloud to sync it; it's kept beside the project (not in its folder) until the sync service delivers the project's own copy. Either way, a clip plays as soon as its whole file is there.
- **The loop** syncs like everything else; where your playhead is and whether you're playing is your own (unless you Follow).
- **Tested:** `scripts/tests/collab-sync.sh <project folder>` runs two instances editing at once through a simulated, laggy cloud sync and checks that they end up identical. `scripts/tests/collab-network.sh <project folder>` syncs only the connection handshake, so everything else has to go over the connection: an edit (timed), undo that leaves the other person's later change alone, pointers, a ping, Follow, Bring Everyone Here, talking, both editing at once, a recording, the loop, Follow playback, and recording together in a live session.

**Phase 3: live jamming, the Extended Present ✅**

Open a shared project, press **LIVE** (⌘J) and press play. When your collaborator does the same, you connect automatically. You both play to the project's tempo and hear each other exactly one interval late (1–16 bars, 4 by default), so it's always in time musically, whatever the internet delay.

- **Low-latency mode** (Live tab → Mode): instead of intervals, you hear each other almost immediately. Audio streams in 5 ms Opus packets (about 128 kb/s) over an unordered, never-retransmitted channel, and Opus conceals lost packets. Each player's jitter buffer adapts: it starts at about 20 ms, grows if packets arrive unevenly, and shrinks back when the connection is steady. The Live tab shows each person's estimated delay. It feels natural under about 30 ms, which usually means the same region, wired internet, and a 128-sample audio buffer. The mode is stored in the project, so everyone switches together.
- **Direct connection, no Elsewhere server:** computers connect peer-to-peer over WebRTC, encrypted, through home routers via ICE. The connection handshake travels through the shared folder (`Collab/live/`). The only outside service is Google's free public STUN server, which tells each computer its public address.
- **What gets sent:** your master output, compressed to Ogg Vorbis (about 128 kb/s), one interval at a time. Collaborators' audio is mixed in on your master bus, with a volume and mute control per person in the **Live** tab.
- **Tested:** `scripts/tests/live-session.sh <project folder>` runs two instances that connect through a simulated cloud folder and exchange intervals.

- **Shared Session view:** launching a clip or scene (or stopping) does the same for everyone, each on their own next bar. Toggle it with "Share clip launches" in the Live tab.
- **Recording together:** press Record while live, and everyone else who's live starts recording too, each on their own computer, onto the tracks they've armed (a red dot on your chip shows them you're recording); press Stop and everyone stops. Each person's takes come to the others like any edit, with the audio straight after. (With someone on a version from before 0.26, you instead get a "Name (live)" track of their part as you heard it.)
- **Clock-drift correction:** in low-latency mode, each player's audio is resampled by a few parts per million so the jitter buffer stays put, however different the two audio clocks are.

**Next**
- **Relay fallback:** a small relay for home networks that block direct connections (roughly 10–20% of networks). Needs a hosted server.

## Contributing

Contributions are welcome: see [CONTRIBUTING.md](CONTRIBUTING.md) for how to build, run the tests and send a
pull request. Everyone taking part follows the [Code of Conduct](CODE_OF_CONDUCT.md). To report a security
problem privately, see [SECURITY.md](SECURITY.md).

## License

Elsewhere is free software under the [GNU Affero General Public License v3.0 or later](LICENSE), copyright
Fuzz LLC. It uses JUCE under the AGPLv3 and Tracktion Engine under the GPLv3; the other third-party
components and their licences are listed in [resources/ThirdPartyNotices.txt](resources/ThirdPartyNotices.txt)
and explained in [docs/LICENSING.md](docs/LICENSING.md).

## Trademark

"Elsewhere", "Somewhere" and their logos are trademarks of Fuzz LLC. The licence covers the code, not the
names: forks are welcome, under a different name. See [TRADEMARKS.md](TRADEMARKS.md).
