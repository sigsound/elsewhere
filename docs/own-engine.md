# Elsewhere's own engine

Step 3 of building Elsewhere on its own code. Steps 1 and 2 are done: audio and MIDI devices (`src/io`) and
plug-in hosting (`src/host`, `src/clap`, `src/vst3`, `src/au`). This step replaces what Tracktion Engine does
today: the song and everything in it, playing it, recording into it, rendering it and saving it. Step 4, the
interface, follows on the same branch (`own-engine`).

This began as a plan for review. Steps 1 to 4 of the order of work below are built; `src/engine/README.md`
says what's there.

## Where Tracktion is today

Tracktion isn't one seam the way the device layer was. It's the app's data model as well as its audio
engine, and about 120 source files use it directly, the views included.

**The song.** A project file (`.elsewhere`, or `.tandem` from before the rename) is a Tracktion edit written
as XML, with Elsewhere's own properties and nodes inside it: `elsewhereBus`, `elsewhereReturnBus`,
`elsewhereHidden`, the drum-section properties (`td*`), mastering and live-session properties,
`ELSEWHERE_TAKES` on tracks, `ELSEWHERE_COMMENTS` on the root, and the devices' own state on their `PLUGIN`
nodes. The app builds tracks and clips through `te::Edit` calls (`insertNewAudioTrack`, `insertMIDIClip`,
`te::duplicateClip` and so on), but several important features work on the raw tree and rely on the engine
creating and deleting its objects as the tree changes:

- collaboration (`Collab.h`) records and replays raw tree operations, addressed by path, with no undo;
- track duplication, takes, comments, `ProjectAudio` (which rewrites clip sources) and the Tandem-name
  upgrade (`LegacyNames.h`) all edit the tree directly;
- each collaborator gets their own range of item ids (`patches/tracktion_engine-item-id-range.patch`).

Undo is the engine's `juce::UndoManager` (about 120 transactions). Selection is `te::SelectionManager`.
View state (`EditViewState`) is keyed by `te::EditItemID`.

**Time.** The interface treats a song as one tempo and one time signature; the DAWproject importer and
exporter read and write full tempo and time-signature maps. Beats and seconds convert through
`te::TempoSequence`. Loop, punch, count-in and click are the engine's; pre-roll is Elsewhere's own.

**Transport.** `te::TransportControl`, reached only through `Playback` (`Playback.h`) from the transport
bar, the arrangement ruler, presence sync, the phone link and the rest; the engine's Mackie Control surface
drives it directly. The views poll
`getPosition()` on a timer.

**Playing.** Tracktion builds and runs the playback graph; Elsewhere never touches it. What the app relies
on: audio clips with gain, pan, fades (automatic edge fades on), reverse, pitch, loop ranges, warp markers,
follow-tempo stretching (Signalsmith Stretch; SoundTouch is off) and stretched proxy files; MIDI clips
including MPE; plug-in chains; volume and pan, meters, sends and returns, folder submixes, sidechains and the
master chain; latency compensation; automation curves and LFO modifiers on any parameter; "Match Level"
(`patches/tracktion_engine-gain-match.patch`).

**Plug-ins.** Elsewhere's 17 devices subclass `te::Plugin` through `ElsewhereDevice`
(`src/devices/DeviceBase.h`), with parameters as `te::ParameterWithStateValue`. Their DSP cores (`PolyEngine.h`,
`HazeEngine.h`, `Dsp.h` and the rest) already use no JUCE or Tracktion types. External plug-ins come through
`te::ExternalPlugin` and `src/HostedFormat.cpp`. The app also uses Tracktion's own effects: volume and pan,
level meter, aux send and return, reverb and delay (added to new return tracks), equaliser, compressor,
chorus, phaser, low pass, pitch shift and sampler (in the plug-in menu), and 4OSC (still opens in old
projects). There are no racks.

**Clip launching.** `ClipSlot`, scenes, `LaunchHandle`, launch quantisation and the playback context's sync
point (`SessionView.h`), with `SessionRecorder.h` writing what was played into the arrangement.

**Recording.** Wave and MIDI input devices, the phone's virtual MIDI input, automatic monitoring, arming by
target track, punch and loop recording, takes (`Takes.h`, built on the engine's loop takes), retrospective
MIDI capture, and the engine's recording file pattern (`Samples/Recorded/%track%_Take_%take%`).

**Rendering.** Export, stems, export batches and mastering are planned as `te::RenderSpecification`s
and run by `engine::RenderQueue` (Tracktion's `te::RenderQueue` until step 7c) (WAV, AIFF, FLAC, Ogg, MP3 through a `lame` binary; normalise, LUFS, true-peak
limit, tails). Bounce uses `te::Renderer::renderToFile`; freeze is `Track::individualFreeze`; imports
measure headroom with `te::Renderer::measureStatistics`.

**Audio files.** `te::AudioFile`, `te::SmartThumbnail` for waveforms, the warp time manager's transient
detection.

**The patches** (`patches/tracktion_engine-*.patch`): `device-provider` (own device layer),
`plugin-formats` (own plug-in hosts), `item-id-range` (collaboration), `gain-match` (Match Level),
`modifier-negative-time` (LFOs during count-in), `no-soundtouch` (builds without SoundTouch),
`proxy-stretch-latency` and `warp-render-source-info` (warped clips line up and render),
`render-job-lifetime` (an exit crash), `volume-factory` (the engine's volume and pan in place of
Tracktion's), `host-plays-tracks`, `host-keeps-time`, `host-records`, `host-launches`, `host-takes-midi-in` and
`host-sends-midi-out` (the engine plays songs live, keeps their time, records their inputs, keeps
clips' launch handles, takes in what MIDI inputs bring in and puts what they record in the song,
and sends what goes out of MIDI outputs),
`session-clips-timing` (three timing bugs in how Tracktion plays Session clips, fixed the same way
in the engine, so the two can be compared). Each one goes away with the piece of Tracktion it
patches.

## The engine's shape

The same pattern as `src/io` and `src/host`: plain C++20 cores with no JUCE or Tracktion types, in
`namespace elsewhere::engine`, and thin adapters at the edges in `src/engine/adapters`, which are the only
place framework types meet the engine.

```
src/engine/
  Tree.h          the song as a tree of typed nodes, read and written as today's XML
  Song.h          typed views over the tree: tracks, clips, notes, plug-ins, curves
  History.h       undo and redo as tree operations; collaboration replays the same operations
  TempoMap.h      tempo and time-signature maps; beats, seconds and samples
  Processor.h     one thing that makes or changes sound: a device, a hosted plug-in, a mixer stage
  Graph.h         the render graph: nodes, summing, latency compensation, worker threads, and its
                  compiled plans, swapped into the audio thread
  SongGraph.h     turns a song into a graph (on the main thread)
  Transport.h     play, stop, record, loop, punch, count-in, click, pre-roll, launch sync
  Sources.h       audio-file playback: reading, streaming from disk, stretching, warp
  Recorder.h      capturing inputs to disk and into the song
  Launcher.h      clip slots, scenes and quantised launching
  Render.h        offline rendering: export, stems, bounce, freeze, measuring
  adapters/       the bridges to JUCE and Tracktion while they're still here
```

How the pieces fit:

- **The song is a tree.** `engine::Tree` holds nodes with a type, properties and children, the same
  structure the project file already has. Every change is an operation (set a property, add, remove or
  move a child), which is what undo, collaboration and change notifications all work from. `engine::Song`
  gives typed access (a `Track`, a `Clip`, a `TempoMap`) over the tree, the way the app's code wants it,
  without hiding the tree from the features that rightly work on it directly.
- **Playing a song is a plan.** On the main thread, a change to the song rebuilds the parts of a render
  plan it affects: which files and notes play when, through which processors, summed where, with how
  much delay to line up latencies. The plan is immutable once built and reaches the audio thread through
  a lock-free swap, so the audio thread never waits on the main thread and never sees a half-made change.
- **Everything that sounds is a `Processor`.** One interface for Elsewhere's devices, hosted plug-ins
  (`host::Plugin` fits behind it as it is), and the mixer's own stages: prepare, process a block of audio
  and timed MIDI with the transport's position, parameters, state, latency and tail. `host::Transport`
  and `host::MidiMessage` become the engine's types, so the hosts don't change.
- **Real time and offline are the same graph.** The device layer's callback drives it in real time; a
  render thread drives it as fast as it can for export, bounce and freeze. That's what lets each piece be
  checked by rendering the same song both ways.
- **Threads** follow the hosts' rules: the main thread owns the song and builds plans; the audio thread
  (and graph workers) only process; disk reading and writing have their own threads with lock-free
  queues either side. Nothing on the audio thread allocates, locks or touches the tree.

What stays outside the engine: `src/io` (devices), `src/host` and the format hosts (plug-ins), and the
device DSP cores. The engine uses them; it doesn't wrap them in anything new.

## Running on either engine

As with `--juce-devices` and `--juce-plugins`, every piece the engine takes over can be switched back to
Tracktion:

- launch with `--tracktion-engine`, or set `ELSEWHERE_TRACKTION_ENGINE`;
- or build with `-DELSEWHERE_OWN_ENGINE=OFF`.

Hosted plug-ins alone can be made as Tracktion's device type again, with the engine still on:
launch with `--tracktion-hosted-type`, or set `ELSEWHERE_TRACKTION_HOSTED_TYPE`.

`engine::isOwn()` answers it, in the same way as `DeviceLayer::isOwn()` and `PluginFormats::ownHosts()`.
Whatever the engine doesn't do yet always runs on Tracktion, so the switch only ever covers finished pieces.
Both engines read and write the same project files throughout, so a project saved on one opens on the
other. The fallback stays until the last PR, which removes Tracktion.

## Order of work

Each step is one PR into `own-engine` (a few may be two), and the app works fully after every one. The
first steps build the foundations behind Tracktion without changing what anyone hears; rendering comes
before real-time playback because it's the easiest to check; the song model is replaced last, once
nothing that plays sound depends on Tracktion's objects.

1. **Tree and file format.** `engine::Tree`, its operations, and an XML reader and writer that read every
   project as it is and write it back unchanged. An adapter mirrors a `juce::ValueTree` into an
   `engine::Tree` and keeps it up to date from the edit's changes (the same operations collaboration
   already records). Nothing uses the mirror yet. Test: every project the test modes make, plus any
   folder of projects given on the command line, reads and writes back identical.
2. **Tempo map.** `engine::TempoMap` from the song tree: tempo and time-signature changes, curves, bars
   and beats, seconds and samples. Test: conversions match `te::TempoSequence` over many points on
   generated tempo maps and the DAWproject test files.
3. **Processors.** `engine::Processor`. `ElsewhereDevice` moves onto it, with a small adapter that
   presents any processor to Tracktion as a `te::Plugin`, so devices no longer depend on Tracktion's
   render context, parameters or MIDI buffer. Parameter ids, order and saved state don't change. Test:
   `--device-test` renders are sample-identical before and after. A device can move over on its own: one
   still written on Tracktion's interface keeps working, so devices being built elsewhere at the same time
   (the Amp, and Chorus, Phaser, Filter and Pitch) move over once they land.
4. **The mixer's processors.** Elsewhere's own volume and pan (`engine::VolumeAndPan`): every track's
   fader, the song's output, clips' volume effects and Utility (Vol/Pan) in the plug-in menu. It's saved
   under the same plug-in type and parameter ids, so projects open as they are, and it is still a
   `te::VolumeAndPanPlugin` to the rest of the app (`adapters/VolumeAndPanPlugin.h`), so its settings,
   automation and a folder working as a VCA carry over untouched. Tracktion makes it in place of its own
   through `patches/tracktion_engine-volume-factory.patch`. This is the first piece behind
   `--tracktion-engine`. Test: `--engine-test` plays Tracktion's and the engine's side by side through
   random settings, channel counts, folder levels and MIDI, and they match bit for bit; the export,
   mastering, device and routing test modes render the same on both engines.

   The rest of the mixer moves with the pieces that make its sound. Aux send and return, and Match Level,
   are done by Tracktion's graph nodes rather than by the plug-ins, so they move in step 6. The level
   meter feeds the mixer's meters, which move in step 9.
5. **The other effects become Elsewhere's devices.** Tracktion's effects in the plug-in menu (Simple EQ,
   Simple Compressor, Simple Reverb, Delay, Chorus, Phaser, Low/High Pass, Pitch Shift) leave the menu,
   and a project that uses one opens with Elsewhere's device in its place, its settings and automation
   translated:

   | In projects today | Opens as |
   |---|---|
   | Simple EQ (4 band) (`4bandEq`) | EQ (`elsewhereEQ`) |
   | Simple Compressor (`compressor`) | Compressor (`elsewhereCompressor`) |
   | Simple Reverb (`reverb`) | Reverb (`elsewhereReverb`) |
   | Delay (`delay`) | Tape Echo (`elsewhereEcho`) |
   | Chorus (`chorus`) | Chorus (new) |
   | Phaser (`phaser`) | Phaser (new) |
   | Low/High Pass (`lowpass`) | Filter (new) |
   | Pitch Shift (`pitchShifter`) | Pitch (new) |

   4OSC (`4osc`) opens as Poly (`elsewherePoly`). The Sampler (`sampler`) is dropped (see the decisions
   below). New return tracks get Elsewhere's Reverb or Tape Echo, fully wet. Chorus, Phaser, Filter and Pitch are
   new devices, built and shipped on their own first, so this step only adds the translation. It works
   like the Tandem-name upgrade: it happens as the project is read, and the project saves with the new
   devices, which both engines play. Old projects will sound a little different; that's intended. Test:
   each old effect's settings land on the matching device's controls, automation follows them, and a
   project using every one of them opens, plays and saves on both engines.

   Done (`src/OldEffects.h`). The EQ, compressor, reverb, delay and 4OSC translation, dropping the
   Sampler and the return tracks came first; Chorus, Phaser, Low/High Pass and Pitch Shift came with
   their devices. Utility (Vol/Pan) is the one engine plug-in left in the menu, and it's Elsewhere's
   own since step 4. How each control carries over:

   - **EQ**: the low shelf, the two bells and the high shelf land on the Low, Mid, Upper Mid and High
     bands with the same frequencies, gains and Qs. Its phase invert has nowhere to go.
   - **Compressor**: threshold, ratio, attack, release, and its output gain as make-up, with a hard knee
     and no automatic gain. Its sidechain trigger and sidechain gain have nowhere to go.
   - **Reverb**: room size sets the decay (0.4 s to 10 s) and size, damping sets the high-frequency
     damping, and its wet and dry levels become one dry/wet balance. No predelay, motion or cuts.
   - **Delay**: one clean tape head at its length (40 to 600 ms), its feedback as intensity and its mix
     as the echo level beside the dry signal.
   - **4OSC**: Poly's Quad model: its first two sounding oscillators (a random wave becomes noise), its
     filter as Quad's low- or high-pass with its envelope and key tracking, both envelopes, mono and
     legato as mono with glide, its level, velocity, distortion as overdrive and its chorus. Its third
     and fourth oscillators, LFOs, mod envelopes, reverb and delay have nowhere to go.
   - **Chorus**: depth, rate and mix, with one voice a side reading 20 ms back and its width as the
     stereo spread.
   - **Phaser**: Phase mode with four stages, its sweep range and rate, and feedback as colour.
   - **Low/High Pass**: Filter's low or high pass at 12 dB an octave, at the same frequency.
   - **Pitch Shift**: semitones and fine as Semitones and cents; its stretch mode becomes Tight or
     Smooth character. Options specific to those modes have nowhere to go.

   Automation and modulation stay on the control they were on, with their values translated; on a
   control with nowhere to go they're removed with it.
6. **The graph.** `engine::Graph`: nodes, summing, latency compensation, sidechain inputs, worker
   threads, and the lock-free plan swap, with aux sends and returns and Match Level as its own nodes. Standalone, with no song yet. Test: synthetic graphs (delays,
   sends, feedback refused, latency lined up to the sample), and a stress run that swaps plans while
   rendering.

   Done (`src/engine/Graph.h`). A graph is nodes and connections; a send is a connection with a level
   (`SendLevel::gain` works it out as before: the send's fader as a gain, inverted with its phase,
   nothing while the track isn't heard), and a return is the node they arrive at. Match Level is a
   node setting, the same sums as `patches/tracktion_engine-gain-match.patch`. A node sums its inputs in
   the order they were connected, so the output doesn't depend on which thread did what. Two things are
   kept as Tracktion does them so step 7's renders can be compared: a send's level changes at the start
   of a block rather than gliding (Tracktion sets up a glide, but it never runs), and a delay line keeps
   what's in it when a new plan replaces the old. Whether the order of sums matches Tracktion's to the
   bit is settled in step 7, where both render the same songs. Real-time priority for the worker threads
   comes with step 9.
7. **Offline rendering.** A graph from the song tree (`SongGraph.h`): audio clips (gain, pan, fades, reverse,
   pitch, loop ranges, warp and follow-tempo through Signalsmith Stretch, which is MIT and moves out of
   Tracktion's tree into `libs`), MIDI clips with MPE, plug-in chains, folders, sends, returns,
   sidechains, the master chain, automation curves and LFO modifiers. `engine::Render` does export,
   stems, batches, mastering renders, bounce and headroom measuring, with the same formats and options.
   Audio files are read through an `engine::AudioReader` interface, with JUCE's readers behind it for
   now. Probably two PRs: clips and mixing first, then automation, modifiers and warp. Test: each test
   project rendered by both engines and compared (below).

   In parts: 7a MIDI clips and mixing, 7b audio clips, 7c rendering to files and exports switching
   over, 7d automation and modifiers, 7e warp.

   7a is done. `Clips` (then `MidiClips`) plays a track's MIDI clips; `SongGraph` wires a `Song` (tracks, folders and
   submixes, tracks sent to tracks, devices, sends and returns, mute, solo and solo-isolate, the song's
   own chain and fader) into a `Graph`; `Render` plays it offline the way an export always has (a
   run-up before the start, the output's lateness cut from the front, a tail that stops once it's quiet,
   blocks cut where the tempo changes). While Tracktion still holds songs, `adapters/SongFromEdit.h`
   describes an edit as a `Song`, sharing its devices; a device still on Tracktion's interface is played
   through it. Songs with anything 7a doesn't cover are refused with the reason. To come out the same
   to the bit, the engine keeps several of Tracktion's habits: sums are taken in the order Tracktion's
   graph ends up with after it flattens and lines up its nodes (inputs that are late moved to the end),
   MIDI from several inputs is sorted with the same (unstable) sort, MIDI in a track keeps choc's stable
   sort, and a block that jumps tells every device to let go of its notes. Nothing plays through it yet:
   exports switch over in 7c. One known difference: the engine prepares devices with the render's start
   as where the song is, Tracktion with 0; no device uses it.

   7b is done. `Clips` plays audio clips too: each reads its file through an `AudioReader` (JUCE's
   readers behind it in the adapter, the cache's ints-to-floats conversion kept), from where the clip
   starts in it, at its speed, round its loop, resampled to the song's rate with `Lagrange` (the same
   five-point curve, to the bit), at its gain and pan, with its fades on their curves and a 40-sample
   fade wherever playback jumps or stops. A track's sound has as many channels as its widest clip; a
   device that wants stereo gets a mono track widened first. Habit kept: a mono clip on a track with
   stereo clips comes out at twice its level on both sides, as Tracktion's widening adds the channel to
   itself. Refused for now (with the reason): audio clips that follow the tempo (warp, 7e), clips
   edited in a plug-in, clip plug-ins, speed-ramp fades, files with more than two channels, and files
   whose sound isn't ready.

   7c is done. Exports, stems, export batches and mastering's renders run through
   `adapters/RenderQueue.h`, which plays each job through the engine when it can and through Tracktion
   when it can't, logging why. `Render::Session` prepares a song on the main thread and plays it on a
   render thread. A render of some tracks gets only those (a track in a submix picked on its own plays
   without the submix), and the muted tracks feeding a stem keep playing up to their own output, so a
   return's stem still gets their sends. Writing the file is unchanged for now: the same writers, dither,
   peak and loudness normalising (Tracktion's loudness meter) and BWAV start, in the adapter, so files
   come out the same to the byte. Still on Tracktion: MIDI files, real-time renders, renders of some
   clips only, trimming silence, normalising by RMS, wrapped tails, mono and surround renders, and songs
   with anything the engine doesn't play yet (sidechains, among others). Bounce, the command line's
   export and imports' headroom measuring still call Tracktion's renderer directly. The habit of losing
   a block's last few samples where the output's lateness is cut stays until the engine writes files
   itself.

   7d is done. Songs with automation and modulators play on the engine. A device whose controls are
   automated is played in pieces of 128 samples (256 at 88.2 and 96 kHz), each told its own place in
   the song (earlier by however late the device's output is), with the MIDI due in each piece timed
   from its start; only the first piece is told to let go of its notes. That's how Tracktion plays
   them, and its habit of leaving each piece's MIDI out at the piece's own times is kept. A track's
   modulators (LFOs, envelope followers and the rest) play in its chain before or after its devices,
   and the song's output's around its own chain; all of them move along once a block through
   `Song::beforeEachBlock`. The curves themselves and the modulators' sums are still Tracktion's:
   its parameters are moved to each piece's time (for Elsewhere's own devices by the adapter, which
   they follow), and its modulators are played through the adapter. They move into the engine with
   the song model. Still refused: automation on sends and returns.

   7e is done. A clip that follows the tempo, is warped by markers, or is transposed or slowed with its
   pitch kept has always played from a file of its stretched sound, made in the background. The engine
   now makes those files itself (`Stretch.h`): each segment of the clip is read from the file (round its
   loop or on into the rest), stretched through Signalsmith Stretch, which has moved out of Tracktion's
   tree into `libs/signalsmith` (Tracktion builds from the same copy), lined up by dropping the
   stretcher's lateness, and crossfaded into its neighbours, block by block, as before. The files come
   out the same to the bit as Tracktion's. Tracktion still works out the segments (from the tempo, the
   clip's loop and its warp markers) and when a file needs making again; with the engine switched off it
   makes them itself (`patches/tracktion_engine-stretch-renderer.patch` lets the app take this over).
   One small difference: a stretch of more than double randomises its phases, from a fixed seed in the
   engine where Tracktion's changed every time, so the engine's files are now the same from one run to
   the next. Still refused: clips stretched as they play, with their stretched file switched off (the
   app never does this).
8. **Transport.** One place in the app that every transport call goes through (`Playback`), first backed
   by `te::TransportControl` with no change in behaviour. This is mostly moving calls out of
   `EngineHelpers`, the transport bar, the ruler, presence sync and the phone link.

   8 is done. `Playback` (`src/Playback.h`) is the only way the app reaches the transport: playing,
   stopping, recording, the playhead, the loop and punch (with the rule that one turns the other off),
   pre-roll, the record button's run-up to a punch-in or the top of a loop, getting a song ready to
   play through the devices and letting go of them, and the beat clip launches sync to. `Playback::Watch`
   replaces the change listeners on the transport (the main window, the transport bar) and the take
   recorder's listener for finished recordings. Each is a straight call through to `te::TransportControl`,
   so nothing behaves differently. Still reaching into Tracktion directly: the engine's own adapters,
   Mackie Control (inside Tracktion), retrospective MIDI capture and the record test feeding the
   playback context itself, all of which belong to steps 9 and 10.
9. **Real-time playback.** The device layer's callback drives the engine's graph; `engine::Transport`
   does play, stop, loop, punch, count-in, click and pre-roll; meters (the level meter becomes the
   engine's) and the playhead read from it.
   Hosted plug-ins get the transport from the engine instead of `juce::AudioPlayHead`. Test: a real-time
   run on a test device matches an offline render of the same song; the record test's block sizes and
   rates; `--perf-test` on both engines.

   In parts: 9a the engine plays songs live under Tracktion's play head, 9b hosted plug-ins on the
   engine (live and in renders), 9c inputs (playing an instrument live, monitoring) and the click and
   count-in, 9d `engine::Transport` keeps time (play, stop, loop, punch, pre-roll, the play head and
   launch sync, which `Playback` then reads) and hosted plug-ins get it in place of
   `juce::AudioPlayHead`, worker threads at real-time priority, and `--perf-test` on both engines.
   9d itself comes in three parts: 9d-1 the engine keeps time, 9d-2 hosted plug-ins get the engine's
   play head, 9d-3 worker threads at real-time priority and `--perf-test` on both engines.

   9a is done. When Tracktion builds its graph for a song playing live, it asks the engine first
   (`patches/tracktion_engine-host-plays-tracks.patch`); if the engine can play the song, a single
   node in Tracktion's graph plays every track and the song's own chain and fader through the
   engine's graph (`adapters/LivePlayback.h`), in place of Tracktion's. Tracktion still keeps time
   (until 9d-1: the play head, looping and jumps, which the node is given each block), runs the devices, and plays
   the click, the master level meter and the master fade. The tracks' level meters play in the
   engine's graph, so they move as before. One player per song lasts across Tracktion's rebuilds,
   so a new graph takes over from the last without stopping, with its devices as they were.
   Muting, soloing and switching tracks or devices on and off build a new graph straight away (Tracktion's
   own reads those as it plays). If a change means the engine can't play the song any more,
   Tracktion's next graph is its own. Tracktion still plays: songs with a track playing an input
   (until 9c), a track sent to another output, or anything `songFromEdit()` refuses
   (clips in slots until step 11). Test: every song from step 7's comparison, played live through a
   pretend interface (`te::HostedAudioDeviceInterface`), comes out the same to the bit on the engine
   as on Tracktion, and the engine is checked to have played every block; muting and unmuting as it
   plays, and handing over to Tracktion and back partway through.

   9b is done. Songs with hosted plug-ins (CLAP, VST3, Audio Unit) play on the engine, live and in
   exports: each plays in the engine's graph through Tracktion's plug-in interface, as Tracktion
   plays it, given the play head each block. For an export they're set up as Tracktion sets them up
   for its own (`HostedPluginsRendering` in `adapters/SongFromEdit.h`): told they're not playing in
   real time, from before they're prepared until the export's over, and cleared and played silence
   once prepared, so nothing from before sounds in it. Test: in each format, Surge XT Effects after a
   device on a track and on the song's output, with the tempo changing, comes out the same to the
   bit on the engine as on Tracktion, rendered and played live. Surge XT itself doesn't play the
   same twice, not even on Tracktion, so playing notes it's checked to sound as loud as on
   Tracktion and to start at the same time.

   9c is done. Songs with tracks playing inputs play on the engine: monitoring an audio input through
   a track's devices, playing an instrument from a MIDI input (and so the MIDI input the app gives the
   focused track, which is most songs in the app), and recording. Tracktion still reads the inputs:
   it builds a node for each input playing into a track (the same patch), and the engine's node
   hands what each brought in that block to the engine's graph, where it's added to the track after
   its clips, one input at a time, as Tracktion sums them. While an input records over a track's
   clips in place of them, the clips fade out over a block and stay silent until it stops
   (`Song::Track::clipsGate`), as on Tracktion. The click and the count-in are the engine's
   (`engine::Click`): a sound on every beat, the bigger one on the first beat of each bar if bars are
   emphasised, on when it's switched on, only while recording if it's set to, and through the
   count-in, played after the song's output on the click's own output, the same sounds as before.
   Tracktion still plays songs with a track playing another track. Test: through the pretend
   interface, with a sine wave on its inputs and notes on its MIDI input, an input monitored through
   an effect beside the track's clips, an instrument played live, the click with bars emphasised and
   the tempo changing, and recording notes over a track's clips with a bar's count-in, each the same
   to the bit on the engine as on Tracktion; each checked to change with what comes in (so the
   inputs really play), the click checked to play on the engine, and the clips checked silent while
   they're recorded over, on both.

   9d-1 is done. The engine keeps every song's time as it plays (`engine::Transport` in
   `Transport.h`): where in the song each block the audio device asks for falls, from the count of
   samples it has played; playing and stopping; looping, and rolling into a loop from before it for a
   count-in; jumps; and, while the play head is dragged, the same short stretch played over and over.
   Tracktion's play head is now the engine's whenever the engine is switched on
   (`patches/tracktion_engine-host-keeps-time.patch` lets the app make it), so everything that
   plays a song live goes by the engine's time: the engine's graph and click, and what Tracktion
   still plays itself (inputs, recording, clips launched in slots). Tracktion's transport still
   tells it what to do, and `Playback` reads it through Tracktion's transport. The engine's clips
   now go round a loop the way Tracktion's do: at the start of each pass a MIDI clip sets the scene
   again and an audio clip carries on without fading; at the end of each pass, note-ons on the
   loop's last sample wait for the next pass, and held notes and pedals are let go. Test: the
   engine's transport and Tracktion's play head, told the same things at random (playing, stopping,
   jumping, looping, rolling into loops, dragging) between 50000 blocks of random sizes, keep the
   same time to the sample, block by block; live, going round a loop with the click, and recording
   round a loop after a bar's count-in, come out the same to the bit on the engine as on Tracktion,
   with the engine checked to keep time for every block (and not to when it's switched off).

   9d-2 is done. Plug-ins hosted by Elsewhere (CLAP, and VST3 and Audio Units through Elsewhere's
   own hosts) are told where the song is by the engine as it plays them, in place of the
   `juce::AudioPlayHead` Tracktion's plug-in wrapper gives: whether it's playing or recording,
   the time in seconds and samples, the tempo and time signature, the position and the start of
   the bar in quarter notes, and the loop, if it's on. The engine works these out from its own
   time and tempo map (`TempoMap::toQuarterNotes()` and `quarterNotesOfBarStart()`), and the
   graph hands each processor what the transport is set to do (`TransportState`, live and in
   exports). With `--juce-plugins`, JUCE's own hosts still read the play head. Test: every block a
   hosted plug-in plays on the engine through the engine tests, rendered and live (Surge XT
   Effects with the tempo changing, and going round a loop), is checked against what Tracktion
   would have told it, field by field: 9650 blocks, none different.

   9d-3 is done, and with it step 9. A song played live by the engine has worker threads helping
   the audio thread, as many as Tracktion would use (none for a preview), run as real-time audio
   work (`makeThisThreadRealtime()` in `RealtimeThread.h`: a time-constraint thread on macOS,
   woken every block) and in the audio device's workgroup, which they rejoin when the device
   changes. While the engine plays a song, Tracktion's own thread pool has no threads (the few
   things left in its graph play on the audio thread), so the two don't compete for the cores
   (`numThreadsFor` in `patches/tracktion_engine-host-keeps-time.patch`). `--perf-test` now plays
   each run on Tracktion and then on the engine (`--tracktion-engine` or `--own-engine` for one),
   and with `generated:<tracks>` makes a song to measure with, the same every time (tracks of
   chords into the polysynth and an echo). Test: every live case in the engine tests now plays
   with 7 workers helping, all running as real-time audio work, and still comes out the same to
   the bit as on Tracktion. First numbers, a generated 48-track song at a 256-sample buffer on an
   8-core Mac: the engine matches Tracktion with one to four cores (at four, 99% of blocks within
   3.2 ms against Tracktion's 4.6), but with all eight its mean is 2.5 ms against Tracktion's 1.7:
   the engine shares work across many workers less well yet, which step 16's benchmarks pick up.
10. **Recording.** `engine::Recorder`: audio and MIDI inputs to disk on a writer thread, monitoring,
    arming, punch and loop takes, retrospective MIDI capture, the phone's MIDI input, the same recording
    file names. Takes and comping keep their `ELSEWHERE_TAKES` data. Test: `--record-test` and
    `--takes-test` pass on both engines.

    In parts: 10a the engine records audio inputs (keeping what comes in and writing it to disk),
    10b MIDI inputs (the phone's too, and retrospective capture), 10c the engine turns what's
    recorded into clips and takes (punch, loop takes, merging, the file names), in place of
    Tracktion.

    10a is done. When the engine is on, it records every audio input (`engine::Recorder` in
    `Recorder.h`): Tracktion's input device hands each block that comes in to the engine's take
    (`patches/tracktion_engine-host-records.patch`), which keeps the samples that belong in it,
    as Tracktion did (from the punch-in, later by the input's delay and the song's latency, with
    silence first if the first block comes late, from the first block over the trigger level if
    there is one, and up to where it's told to stop), and tells the track when to silence its
    clips. On the audio thread it never waits on the disk or takes a lock: each take has a buffer of
    its own, ten seconds long, and the engine's writer thread writes it to the take's file (a
    thread that runs while anything records). Tracktion still opens the file, decides when takes
    start and stop, and turns them into clips. In two places the engine keeps what Tracktion lost:
    when the first block comes after the punch-in (recording started as the song plays), Tracktion
    put silence in for the gap but then dropped the block itself, so everything after landed a
    block early; and a take waiting for the trigger level started its file with silence for the
    time it waited, though its clip starts where the level was reached. Test: `engine::Recorder`
    on its own (`CoreTests.cpp`): the input's delay, a late first block, the trigger level,
    stopping, silencing the track's clips, takes at once, and a writer that falls behind. Through
    the pretend interface, an audio input recorded after a count-in, between punch markers over
    a clip, and round a loop (a take for each pass) makes the same files to the sample as
    Tracktion, and the same clips, with the engine checked to have recorded them (and not to
    when it's switched off);
    `--record-test`, which now plays and records on the engine as the app does, and
    `--takes-test` pass on both engines.

    10b is done. When the engine is on, it keeps what's played on MIDI inputs, the phone's
    included (it's a virtual MIDI input): each take, as it records, in an `engine::MidiTake`
    (every message, stamped with where in the song it was played, in the order it came), and
    what each input played lately, recording or not, in an `engine::MidiHistory`, to be captured
    (`MidiRecorder.h`; the same patch). Tracktion still stamps what comes in, decides when takes
    start and stop, and turns what the engine kept into clips and takes, the same as before.
    Test: the two on their own (`CoreTests.cpp`); through the pretend interface, notes recorded
    after a count-in and round a loop come out the same notes as Tracktion's, to the beat;
    notes played on a virtual MIDI input, as the phone's, recorded, and captured after they were
    played, come out the same notes (stamped by the computer's clock, which the test runs faster
    than, so they're compared note for note but not in time, and give or take a note at the
    start of a capture),
    with the engine checked to have kept them (and not to when it's switched off).
    An audio take whose writer falls the whole ten seconds behind (a disk that stalls, or the
    tests recording far faster than real time) no longer drops what comes after: that waits in
    memory, in order, until the writer catches up, and only then does the audio thread allocate.
    `--record-test` on the engine, at forty times real time, now finishes all sixteen files.

    10c is done. When the engine is on, it decides where each recording goes once recording
    stops (`engine::TakeLayout` in `TakeLayout.h`; the same patch): for an audio take, where its
    clip sits and where in its file it starts playing (only what's between punch markers is
    heard), what it clears first if the input replaces what's there, and, round a loop, the
    file cut into a take for each pass, which the engine writes itself; for a MIDI take, which
    notes land in the clip (notes held over the start begin with it, notes still held at the
    end stop there, a note played again before it's let go is let go first), and round a loop
    each pass folded back onto the loop as a take of its own, merged in, or replacing what's
    there. Tracktion still names and opens the recording's file, and puts the clips where the
    engine says, into the song it holds until step 13. One thing the engine does differently:
    Tracktion listed a loop recording's own file twice among its takes, and the engine lists
    each pass once. Test: the layouts on their own (`CoreTests.cpp`); through the pretend
    interface, MIDI recorded between punch markers, and round a loop merged in or replacing
    what's there, and audio recorded between punch markers replacing the clip there, and round
    a loop from partway round, all make the same clips, offsets, take files (to the sample) and
    notes (to the beat) as Tracktion, besides the cases from 10a and 10b, with the engine
    checked to have placed them (and not to when it's switched off). Recording is now the
    engine's from the input to the clip.
11. **Clip launching.** `engine::Launcher`: slots, scenes, launch quantisation and the sync point, and the
    session recorder. Test: launch timing against the bar in an offline render; `--live-test`.

    In parts: 11a the engine keeps each clip's launch handle (what's launched and stopped, and
    when it starts and stops playing, block by block) and works out launch quantisation; 11b
    the engine plays Session clips live itself (each track's switch between its Session clips
    and the Arrangement, the clips looping from where they launched, fades where they start
    and stop, follow actions); 11c the session recorder on the engine's handles. 11b comes in
    parts too: 11b-1 Session MIDI clips; 11b-2 Session audio clips, stretched to the tempo as
    they play; 11b-3 clips in the Arrangement that play in beats rather than from a file made
    for them (only clips moved there from slots): audio stretched as it plays, and MIDI.

    11a is done. When the engine is on, every clip's launch handle is the engine's
    (`engine::Launcher::LaunchHandle` in `Launcher.h`, through
    `patches/tracktion_engine-host-launches.patch`): launches and stops queued now or for a
    beat, each block split where a clip starts or stops, repeat looping and nudging, and what
    each clip played, for the session recorder. Where a launch lands is the engine's too: the
    next quantised beat on the song's own tempo map (`nextLaunchBeat`), and the wait for it,
    going round the loop (`launchOffset`, which the Session view now uses). Tracktion still
    plays Session clips, moving the engine's handles on as it goes. One thing the engine does
    differently: a clip launched in time with another one already playing starts playing in
    that block, from where the other started; Tracktion kept it silent for that block and lost
    where to play from. Test: the handles on their own (`CoreTests.cpp`); the engine's against
    Tracktion's, given the same 120,000 blocks of random launches, stops, loops, nudges and
    play head jumps, block for block; the next launch point against Tracktion's for every
    quantisation on random tempo maps; and live, a Session clip launched and stopped between
    beats sounds the same to the bit with the engine's handles as with Tracktion's.

    11b-1 is done. Live, the engine plays Session MIDI clips itself (`Session.h`): each audio
    track plays through a `Session::Switch`, which plays its Arrangement clips and a
    `Session::Slot` for each clip in its slots, moved on by the clip's launch handle. A slot plays
    its clip (`Session::LoopingMidi`) in beats from where it was launched, round its loop,
    quantised, with what sets the scene (controllers, program, pitch bend and held notes) where
    it starts afresh and note-offs wherever it leaves notes held; it stops after the clip's length
    or its follow action's beats, telling the follow action. The track plays its Arrangement until
    a clip starts and then only its slots, until the Arrangement is brought back, with short fades
    where either stops. What a clip holds (its notes, where it was launched, the faders) carries
    over from one graph to the next (`Session::Memory`), so editing a song as it plays doesn't
    cut off what's playing. Renders refused a song with clips playing from slots (until 15a-14), and the
    engine refuses MPE clips, clips with a groove and clips Tracktion launched itself, which
    Tracktion then plays (and, until 11b-2, Session audio clips).

    Three timing bugs in how Tracktion plays Session clips turned up, fixed in the engine and in
    Tracktion the same way (`patches/tracktion_engine-session-clips-timing.patch`) so the two can
    be compared to the bit: a clip launched partway through a block played its notes from the
    block's start, and a clip launched again as it played lost the notes of the part before; a
    track's switch looked at its clips' state one block ahead; and a fade where a clip stopped
    was cut short when it began partway through a block.

    Test: `LoopingMidi` and `Slot` on their own (round a loop, launched later, quantised,
    muted, launched partway through a block and stopped after two beats, `CoreTests.cpp`); and
    live, on the engine, the same to the bit as Tracktion: a clip launched and stopped between
    beats; one launched again as it plays, with notes and controllers held over its loop's end;
    clips on two tracks launched over the Arrangement, which plays until they start; and a
    quantised, offset clip that cuts off the Arrangement.

    11b-2 is done. Live, the engine plays Session audio clips itself too: a slot holding one plays
    it with `BeatAudio` (`BeatAudio.h`), which plays the clip in beats, stretching the file's
    sound to the song's tempo as it goes. Each part of a block is a stretch of the song's beats;
    the clip plays the same stretch of the file's own beats (from its offset, round its loop),
    worked out to the file's seconds by the file's tempo, resampled to the song's rate (the same
    Lagrange curve as other clips) at the clip's level and pan, then stretched to fit with
    Signalsmith Stretch. The stretcher is primed with the sound from just before wherever it
    starts reading, so it's in step from its first sample; it's primed afresh wherever it jumps,
    as at the loop's end. What it's playing carries on from one graph to the next while the clip
    hasn't changed. The engine refuses Session audio clips that are warped, transposed as they
    play, slowed by their fades, resampled another way, stretched by a method other than
    Signalsmith's, or that don't follow the tempo, which Tracktion then plays.

    One difference from Tracktion: Tracktion reads files through its cache without waiting
    while it plays, so a clip whose file it hasn't read yet is primed with silence and comes in
    late and quiet until its loop goes round. The engine reads the file itself and is in step
    from the start. The live tests read each file into Tracktion's cache first, so they compare
    like with like.

    Test: `BeatAudio` on its own (its beats land on the song's at the file's own tempo and at
    half of it, each pass round a loop the same, launched later and silent until then, its
    level and pan, `CoreTests.cpp`); and live, on the engine, the same to the bit as Tracktion:
    a stereo clip launched and stopped between beats, stretched from 100 to 120 BPM; a mono
    44.1 kHz clip launched again as it plays round part of itself, stretched from 132 to 96 BPM;
    and one launched over the Arrangement, quieter and panned.

    11b-3 is done. Clips in the Arrangement whose stretched files are switched off (as a clip
    moved there from a slot has) play in beats on the engine, live and in renders, rather than
    falling back to Tracktion: an audio clip through `BeatAudio`, given where it sits in the
    song's beats, stretched to the tempo as it plays, with its fades; a MIDI clip through
    `Session::LoopingMidi`, its notes in beats round its loop, quantised. Both sit among a
    track's other clips (`Clips::Audio::inBeats`, `Clips::Midi::inBeats`). A render doesn't fade
    a clip in where it starts partway, as playing live does. The engine still refuses an audio
    clip stretched as it plays that doesn't follow the tempo, which Tracktion then plays.

    Test: `BeatAudio` among a track's clips, silent outside where it sits with its beats on the
    song's inside it (`CoreTests.cpp`); rendered and played live, the same to the bit as
    Tracktion: stretched
    audio looped and faded, a mono clip beside a stereo one, and a looped, quantised MIDI clip,
    with the tempo changing; and live, the same to the bit as Tracktion: an audio clip stretched,
    offset, faded, quieter and panned; a mono clip round part of itself beside a stereo one, the
    tempo changing; MIDI clips looped, offset and quantised, the tempo changing; and audio and
    MIDI clips with the transport going round a loop.

    11c is done. The session recorder (what's played from the Session while the song records,
    written into the Arrangement as takes) works from the engine's handles. Each handle keeps
    every time its clip played as it plays (`LaunchHandle::getRuns`): numbered, with the song
    beats it played for, ended by a stop, a launch again or a start again as it loops. What
    turns runs into takes is the engine's (`SessionRecording.h`): every run that plays while
    the song records becomes a take, one already playing when recording starts included (cut
    at the record point as it's written), and one whose clip goes while it plays keeps what it
    played. The app's `SessionRecorder` looks 30 times a second and writes the takes. Before,
    it only saw what each clip was playing when it looked, so a clip launched and stopped (or
    launched again) between two looks was lost; now none is, however quick. Handles Tracktion
    keeps (made while the engine's off) are still looked at the old way.

    Test: runs kept as a handle stops partway through a block, is launched again and starts
    again as it loops; takes from quick launches between two looks, none from before
    recording, a clip playing since before it records and one gone as it plays
    (`CoreTests.cpp`); and, played block by block, the same launches recorded with the engine's
    handles and with Tracktion's make the same takes, and launches quicker than the recorder
    looks are each kept (`--device-test`).
12. **Media.** Thumbnails, stretched proxy files, freeze, transient detection and the audio-file cache,
    all on the engine's own reading and rendering.

    In parts: 12a transient detection; 12b waveform thumbnails (the views' waveforms drawn from
    the engine's summaries of files); 12c freeze and bounce rendered by the engine, and frozen
    tracks played by it; 12d what's left: measuring a mix's level, and working out when a
    stretched clip's file needs making again.

    12a is done. Where the hits are in an audio file (for Tab to transient, and the marks
    under a clip's waveform in its editor) is found by the engine (`Transients.h`): its first
    channel followed for where its level jumps, as it always has been, in the background the
    first time a file is asked about, and kept while the file's the same. The app asks
    through `engine::transientsOf`, which goes to Tracktion's warp time manager with the
    engine off. Test: bursts found where they start, the earlier of two too close together
    dropped, and stopping when told (`CoreTests.cpp`); and for files of hits at three rates,
    in 16-bit, 24-bit and floating point, mono and stereo, one across where a chunk ends, and
    a tone, the same hits as Tracktion finds, to the sample: straight, in the background, and
    asked for by a clip (`EngineTests.cpp`).

    12b is done. The views' waveforms (a clip in the Arrangement and its editor, the
    audio editor, takes and mastering, and a group's combined waveform) are drawn
    from the engine's summary of each file (`Summary.h`): each channel's range in every 256
    samples, made in the background a block at a time and drawn while it's made, kept for
    as long as something shows the file, and made again when the file changes. Zoomed in
    closer than that, a column of pixels is read from the file itself. Views draw through
    `engine::Waveform`, which uses Tracktion's thumbnail with the engine off, and still asks
    Tracktion whether a clip's stretched file is being made (Tracktion runs those jobs until
    the song model moves, in step 13). Summaries are only
    kept in memory, so a file is read again the first time it's shown each run; the
    waveform drawn while a take records is still Tracktion's. Test: points, the part-point
    at the end, ranges, columns both ways and making in the background (`CoreTests.cpp`);
    and for five files (16-bit, 24-bit and floating point, mono and stereo, one not a whole
    number of points long and one shorter than a point), drawn the same as Tracktion's
    thumbnail to the pixel in eleven ways (zoomed out, in and between, past the end, louder,
    one channel, one that isn't there, drawn into part of the image), the same levels
    between times, nothing before the file's start (where Tracktion's shows whatever it
    last drew in those columns), and a file that changes shown as it is now
    (`EngineTests.cpp`).

    12c is done. A track's bounce and freeze, and Tracktion's other renders straight to a
    file, are rendered by the engine (`RenderQueue::renderToFile`, through a hook a patch
    adds to Tracktion's `Renderer`), behind the same progress bar, written as before; one
    the engine can't play yet is left to Tracktion, with the reason logged. Played live, a
    frozen track plays its freeze file (from the start, for as long as the track and
    what's routed into it last) and the devices after its freeze point, and what's routed
    into it doesn't play; rendered, it plays everything it's made of, as it always has. A
    track frozen with others into a folder is still Tracktion's to play. A render of some
    tracks now leaves out one routed into a track that isn't rendered (it had gone straight
    to the output). Test: a bounce and a freeze of a track with another routed into it,
    the same to the bit as Tracktion's and done by the engine only when it's on; and two
    frozen tracks (an instrument with a track routed into it, its fader and an effect after
    the freeze point, and a mono clip) rendered and played live the same to the bit as
    Tracktion, each freezing on whichever plays it (`EngineTests.cpp`).

    12d is done. Checking a mix's level (as importing a session does, to give it headroom) is
    played by the engine (`RenderQueue::measure`): the loudest sample, the average level and
    how long it sounds, measured as Tracktion measured them; Tracktion measures when the
    engine's off or can't play the mix. A stretched clip's file is named by the engine
    (`Stretch::keyOf`, through a hook a patch adds to Tracktion's clips) from everything that
    goes into it, to the bit, and the file it's made from as it is now. So it's made again
    whenever any of that changes, and not otherwise. Tracktion's name left some of it out
    (where each segment plays in the clip, and its crossfades) and rounded some (ratios and
    transpositions), so a change to just those could leave a clip playing a file stretched
    for how it was. Working out the
    segments, and running the jobs that make the files, are still Tracktion's until the song
    model moves. Test: a key the same for the same job and different for each thing in it
    changed as little as it can be (`CoreTests.cpp`); a mix's level the same as Tracktion
    measures it, by the engine only when it's on; and a clip's file made again by the engine
    when the tempo moves by a twentieth of a beat a minute, not when the clip only moves, and
    the first file again when the tempo goes back (`EngineTests.cpp`).
13. **The song model.** `engine::Song` and `engine::History` become the source of truth. The adapter from
    step 1 turns round: the engine's tree is the song, and Tracktion's edit becomes a mirror kept up to
    date from it, for the code not moved yet and for `--tracktion-engine`. Collaboration moves onto the
    engine's operations; item-id ranges become the engine's. Then the app moves off `te::` types one area
    at a time (import and export, mixing and routing, takes, drums, devices' tempo positions, then the
    views), several PRs.

    In parts: 13a undo and redo kept by the engine, as operations on its tree of the song; 13b
    collaboration on the engine's operations, and its ranges of item ids; 13c `engine::Song`,
    typed views over the tree, and the engine playing from its own tree rather than from
    Tracktion's objects; 13d onwards, the turn round, one area at a time: each writes to the
    engine's song, which Tracktion's edit then mirrors. The views move last, as they are (see
    Decisions).

    13a is done. Undo and redo are the engine's (`History.h`): each change the app makes through
    the edit's UndoManager is kept as an operation on the engine's tree of the song, with the
    one that undoes it, in transactions that open, merge, keep what can be redone and drop the
    oldest just as the UndoManager's did. Changes it doesn't keep (Tracktion's own
    bookkeeping, a collaborator's) move what it keeps along with them, carried back through
    each transaction to the tree as it'll be when that one's undone, so undoing never lands
    on the wrong node; a kept change whose node has since gone is skipped. That holds partway
    through undoing or redoing too, as listeners react to each step put back. A change made in
    something new added earlier in the same transaction (Tracktion filling in a clip it's just
    heard of) becomes part of what was added, so it's taken back and put back whole, in the
    order the UndoManager kept them; in something put back that a step took out (a track moved
    into a group), it stays a step of its own, since undoing puts back the very one. Whoever asks (the
    app, Tracktion, a control surface) undoes through the engine (`EditHistory.h`), which
    makes the changes to the edit's tree as undoing always has: a clip or track put back is
    the very one taken out, so what Tracktion holds for it is found again. A patch to JUCE
    (`patches/juce-tree-changes.patch`) tells the engine which changes are the UndoManager's
    (and not ones listeners make as they hear of them) and hands it the history; it also lets
    the mirror of the song hear of every change before anything else does, so changes made as
    others are heard of come in the order they're made, and has the UndoManager make a change
    asked of it while it undoes, as the engine takes it for someone else's, where JUCE's own
    would drop it. A child Tracktion makes on demand and holds on to (a track's clip slots, the
    edit's scenes) isn't a change that's undone, so what holds it is never left holding a
    child taken out of the song. With the engine off, the UndoManager
    keeps the history as it always has. Test: rebasing case by case, transactions as the app's
    undo has them, and 300 songs of 12 transactions each with others' changes made between
    them, between undoing them and as each step is put back, undone and redone exactly (`CoreTests.cpp`); and an edit
    (tracks, clips, notes, a move, a rename, an effect, audio, a clip and a track deleted, a
    track moved) undone and redone step by step to the song as it was, the same song as
    Tracktion's undo gives, named the same, with the clip and track put back the ones taken
    out and the scenes Tracktion made still in the song (`EngineTests.cpp`); and tracks moved
    into and out of groups undone with their sends (`RoutingTests.cpp`).

    13b is done. Collaboration names the song's parts through the engine (`Collaboration.h`):
    each node by a path of steps (an item by its id, Elsewhere's own by its cid, anything else
    by its place among its parent's children of that type), each property by its node's path
    and name for last-writer-wins, worked out on the engine's tree of the song (the history's,
    or a mirror of its own with the engine off) and found again there. The names are the ones
    collaboration has always used, so copies from before and after share a folder. What isn't
    shared (inputs, the transport but its loop, a live tap, drum sections' notes, saved-by
    stamps) is the engine's to say too. New items' ids are the engine's (`EditItemIds.h`): it
    hands them out from its tree, one past the highest or from a collaborator's own range once
    they've claimed it, placed by the same hash of their user id as before, through a hook in
    Tracktion's edit (`patches/tracktion_engine-item-id-range.patch`). With the engine off,
    the edit counts for itself from where the engine says the range is up to. What stays at
    the edge until the song moves (13c onwards): hearing changes and writing their values,
    since collaboration's messages carry each value's type (a double, a whole number, a
    switch) and the engine's tree holds text. Test: names, keys, removed children, what isn't
    shared, ids and ranges case by case (`CoreTests.cpp`); every node of an edit named as before
    and found again either way, users' ids hashed as JUCE hashes them, and ids the same as the
    edit would have given, from the range once claimed (`EngineTests.cpp`); and two people
    editing at once through a laggy synced folder, and over the live connection, end up with
    the same song, with the engine on and off (`scripts/tests/collab-sync.sh`,
    `scripts/tests/collab-network.sh`).

    13c is in parts. 13c-1 is done: typed views over the engine's tree of the song (`Song.h`,
    `engine::song`: tracks in the song's order, their clips, a MIDI clip's channel and notes),
    and MIDI clips played from that tree rather than from Tracktion's clips. What a MIDI clip
    plays is worked out as songs have always played one: looped round its loop, quantised
    where it lies in the song, each note ending a tenth of a millisecond early and by the
    clip's end, cut short by the next of the same pitch, and starting with the first of each
    kind of controller before it, controllers and system exclusive in a looped clip coming
    that much earlier than its notes, as they always have. A comped clip, or one played with
    a groove (the grooves are the machine's, not the song's), is still read from Tracktion's
    clip. The engine reads each value as the song keeps it, as text, as a saved song is
    opened; a value set in memory more finely than its text (a beat a third of the way along)
    can play up to a picosecond away from where Tracktion would put it until it's saved. Test:
    tracks, clips, channels, notes and what a clip plays, looped and quantised, case by case
    (`CoreTests.cpp`); and nine clips (looped, offset, quantised, across a tempo ramp and in
    6/8, with controllers, program changes and system exclusive) playing the same as
    Tracktion's, message for message and in the same order (`EngineTests.cpp`).

    13c-2 is done: Arrangement audio clips are placed from the engine's tree too (`Song.h`'s
    `AudioClip`): where each starts and ends, where in its file it starts, its speed, the part
    of its file it loops round (in seconds, or in beats at the tempo where it starts for a clip
    that follows the tempo), its fades (sharing the clip in proportion when together they're
    longer) and their shapes. Still Tracktion's until their own parts of 13: which file a clip
    plays (its own, or one made for it), its channels, whether it's stretched, a fade worked
    out from the clips either side of it, and its level as it changes while the song plays.
    Test: loops and fades case by case (`CoreTests.cpp`); and six clips (offset, faded, fades
    longer than the clip, looped in seconds and in beats, sped up, across a tempo ramp and in
    7/8) read from the tree exactly as Tracktion's clips say (`EngineTests.cpp`).

    13c-3 is done: which tracks are heard and where each one's sound goes come from the
    engine's tree (`Song.h`'s `Routing`), worked out as songs have always been played: a track
    set to "track N" goes to the Nth that plays clips (not to itself, nor round a circle), a
    folder with a device of its own is a submix and goes where the first track in it goes,
    mutes reach down through folders and back from what a track goes to, solos and isolates
    reach through folders, up from what's in them and back from what a track goes to, a track
    something soloed goes into is heard, and switching a folder off switches off what's in
    it. A circle of tracks set to go to each other (which the app doesn't make) is broken all
    the way round, where Tracktion would keep whichever was set first. Test: outputs by
    number, circles, submixes, muting, soloing and switching off case by case
    (`CoreTests.cpp`); and 400 rounds of muting, soloing, isolating and switching off tracks
    and folders (a submix in a folder, a track sent out of it, tracks sent to a bus and
    through another) worked out exactly as Tracktion works them out (`EngineTests.cpp`).

    13c-4 is done: MIDI clips played in beats (Session clips, and Arrangement clips that don't
    play from a file made for them) are read from the engine's tree too: everything a clip
    has, each at its own beat, a note cut short by the next of the same pitch, with its
    channel, its loop, how far into it it starts (in quarter notes at the tempo where it
    starts) and its quantising, which the player applies as it plays. Comped clips and clips
    played with a groove are still read from Tracktion's clips. Test: a clip played in beats
    case by case (`CoreTests.cpp`); and the same nine clips as 13c-1 played in beats exactly as
    Tracktion's are, with their loops, offsets and quantising (`EngineTests.cpp`).

    13d is in parts, one area of the app at a time. 13d-1 is done: the app writes to the song
    through the engine (`SongEdits.h`). What the song should be is worked out from the
    engine's tree, and each change goes as an operation to whoever holds the song: while
    that's still Tracktion's edit, an adapter (`EditSongWriter.h`) makes it to the edit's tree
    through its UndoManager, so the engine's history keeps it and the engine's tree hears of
    it as any other change, and Tracktion's objects follow. A change that has never been a
    step that undoes is made without the UndoManager, so the history only moves what it keeps
    along with it. With the engine off the adapter reads a mirror of its own. The first area
    is muting, soloing and isolating tracks, and clicks on solo (which add up, or, with
    Command, solo just one), from the track headers, the mixer, the Session view, the
    keyboard, an import, a bounce and what Somewhere sends: each leaves the song
    exactly as Tracktion's calls did, the same properties set to the same text in the same
    order, and none of them undoes, as it never has. Test: mutes, solos and solo clicks case by
    case (`CoreTests.cpp`); and 300 random mutes, solos, isolates and solo clicks, each beside a
    rename that undoes, made through the engine with its history and with the engine off,
    leaving the edit as Tracktion's own calls do at every step, and undone and redone step by
    step the same (`EngineTests.cpp`).

    13d-2 is done: tracks move through the engine. Which tracks of a drag can move (tracks and
    folders, not returns or the master, not one whose folder is going too), whether they can
    go where they're dropped (not into themselves, not among the returns, though just before
    the first is fine), and where each lands (just after the one it follows, as tracks have
    always moved, or into a folder after what's there) are worked out from the engine's tree;
    each move goes through the writer, which takes the very track out of the edit and puts it
    in its new place, so Tracktion keeps what it holds for it. Dragging tracks in the track
    list and headers, grouping and ungrouping, and putting a song in order for mastering all
    move tracks this way; a track's sends, which are devices, are still put right by the app
    as each one lands. Test: what can move, where, and moves within and between folders case by
    case (`CoreTests.cpp`); and 400 random drags and moves, through the engine with its history
    and with the engine off, giving the same answers and leaving the edit, sends and all, as
    Tracktion's moves did at every step, undone back to the start and redone step by step the
    same (`EngineTests.cpp`).

    13d-3 is done: sends are made and taken off through the engine. Every track heard on its
    own (not a return, and not inside a submix, which sends for it) has a send for each
    return bus, made silent and put after its fader, before its meter; the engine works out
    which are missing and makes each as a send has always been made (a new item id from the
    edit, so a collaborator's come from their own range, and whatever the app puts on every
    new device), takes a track's sends off as it joins a submix, and switches a send before
    or after the fader. What Tracktion still holds for a device going (its window, lanes
    showing its controls) is let go as it always has been, before the engine takes it out.
    Making a return track is still Tracktion's (it's a new track with devices in it, which
    comes with making tracks), but its sends are the engine's. One difference, from 13a:
    undoing the first return, Tracktion's own undo took away the list of bus names it made on
    demand, while still holding it; the engine's leaves it in the song. Test: sends made,
    switched and taken off case by case (`CoreTests.cpp`); and 160 random steps (returns
    made, sends made and taken off, sends switched, tracks moved into and out of submixes)
    through the engine with its history and with the engine off, leaving the edit as
    Tracktion's calls did at every step, and undone and redone step by step the same
    (`EngineTests.cpp`).

    13d-4 is done: tracks are made through the engine. A new track goes into its folder (or
    the top of the song) just after the track it follows, or first when that isn't one of the
    folder's own, made with a new item id and nothing else, as Tracktion made it, then given
    the devices every track starts with: a fader and a meter, or a VCA for a folder that isn't
    a submix, each marked to follow tempo changes when the app asks for that. The adapter keeps
    the edit's limit on tracks and tells the app of each new track as Tracktion did. New
    tracks, return tracks, groups (the folder, then the tracks moved into it), a song put in
    order for mastering, imports and what Somewhere sends now all make tracks this way;
    duplicating a track is still Tracktion's. Making it turned up a bug in the engine's
    history from 13a: a track moved into a folder made in the same step was folded into the
    folder going in, so undoing and redoing put back a copy of the track rather than the very
    one; a move into something new is now a step of its own. Tracktion's own undo history ends
    sooner than the engine's, as a device it makes records its first settings as steps. Test:
    tracks made in and out of folders, with and without devices, case by case, and the history
    case (`CoreTests.cpp`); and 120 random steps (tracks, folders, returns and groups made,
    tracks moved) through the engine with its history and with the engine off, leaving the edit
    as Tracktion's calls did at every step, then undone as far as Tracktion's undo goes and
    redone step by step the same (`EngineTests.cpp`).

    13d-5 is done: tracks are duplicated and deleted through the engine. A duplicate is a copy
    put just after the track, with everything in it given a new item id in the order they
    come; whatever in the copy points to one of those (a device's automation, a comp's
    section, a hidden clip) points to its new one, what points outside the copy still does,
    and lists of ids keep only those in the copy, as Tracktion's remapping did. Deleting takes
    the track (and whatever's in it) out of the song, never the master, markers, tempo or
    chords; other tracks stop showing it as a ghost, without an undo step, and a ghost list
    left empty goes altogether, as Tracktion's track did when told its list had emptied.
    What Tracktion still holds for a track going (its selection, inputs recording into it,
    device windows, modifiers) lets go first, as it always has. Deleting from the track
    headers, the keyboard, the mixer, mastering, imports and the showcase goes this way, and
    duplicating from the keyboard. Test: duplicates (ids, references, lists) and deletes
    (ghosts, folders, what can't go) case by case (`CoreTests.cpp`); and 200 random steps
    (tracks duplicated, deleted and made, clips added, ghosts switched) through the engine
    with its history and with the engine off, leaving the edit as Tracktion's calls did at
    every step, then undone as far as Tracktion's undo goes and redone step by step the same
    (`EngineTests.cpp`).

    13d-6 is done: tracks are renamed and coloured through the engine. A name keeps its first
    64 characters (whole characters, not bytes); a colour is written as hex as it always has
    been ("ff8b8e94"). Each is a step that undoes, and nothing is written when it's already
    that name or colour (a colour written another way, in capitals say, counts as the same);
    a track with no colour takes any, even none, as Tracktion's did. Renaming from the track
    list, headers, mixer and Session view, the colour menu, and every place that makes a track
    and names or colours it (new tracks, returns, groups, imports, mastering, bounces, what
    Somewhere sends) goes this way; clips and markers are still renamed by Tracktion. Test:
    names cut short, colours written and nothing written for the same, case by case
    (`CoreTests.cpp`); and 300 random renames and colours through the engine with its history
    and with the engine off, leaving the edit as Tracktion's calls did at every step, and
    undone and redone step by step the same (`EngineTests.cpp`).

    13d-7 is done: clips are moved, stretched and taken out through the engine. It starts with
    writing numbers: the engine now writes a number as text exactly as projects always have
    (`Values::fromDouble`: "3.0", "0.25", "1.5e7", up to 16 or 17 significant digits), checked
    against JUCE's own writing over 60,000 numbers. A clip's place (its start and length in
    the song, and how far into its content it starts) is worked out as Tracktion's setters did,
    to the same arithmetic: moved whole or by its front or end, keeping what's in it where it
    was or moving it along, kept within the song and its 48 hours, never ending before it
    starts or starting before its content does, each of start, length and offset a step that
    undoes only if it changes. Taking a clip out lets its automation go first, as it always
    has. Dragging, trimming, spotting, shuffling, duplicates placed after
    their originals, mastering's order, captured MIDI, Somewhere's patterns, markers and drum
    sections all place clips this way, and every clip deleted goes through the engine.
    One difference, by design: Tracktion kept a clip's place in memory to more digits than it
    wrote, and the engine works from what's written, as a reopened project always has, so a
    place can differ in its 16th or 17th significant digit from what Tracktion would have
    reached in the same session (a hundred-trillionth of a second). Making this, two things
    turned up in the engine's history from 13a. Something made in a step and given properties
    in the same step, then put back by redo as the very one, came back holding whatever had
    been set in it since without being a step (an audio clip's fades cut short while it was
    very short, say), where Tracktion's redo set those properties again; the history now
    sets them again too. And making an audio clip, Tracktion set its source as a step and
    other properties after it that aren't, so its own undo and redo moved the source after
    them; the engine puts the clip back as it was made, so after undoing and redoing the
    source can sit earlier among its properties. Test: numbers written (`CoreTests.cpp`, and
    against JUCE in `EngineTests.cpp`); clips moved, stretched, offset, kept in bounds and
    taken out case by case, and the history case; and 400 random steps (clips made, moved,
    stretched, offset and taken out, at times on a grid, from a tempo and anywhere) through
    the engine with its history and with the engine off, leaving the edit as Tracktion's
    calls did at every step (places to their 15th digit), then undone and redone step by
    step the same (`EngineTests.cpp`).

    13d-8 is done: clips are made through the engine. The engine makes a new clip's state
    with its name, place and an id of its own (`song::newClip`, or `song::setClipState` for a
    copy, which keeps where each property was), ending no later than the longest a song can
    be and none starting there; fills in what the clip doesn't say of the app's settings for
    new clips (whether it keeps to bars and beats as the tempo changes, with a stretched loop
    going by its own setting, and whether audio crossfades: `ClipDefaults`, which the writer
    supplies); and puts it on the end of its track's clips, or into a clip slot in place of
    the clip there, as one step that undoes (`song::insertClip`). The adapter
    (`edits::insertMIDIClip`, `insertWaveClip`, `insertClipWithState`) does what Tracktion
    still holds, as it always has: no more clips than a track's limit, a track frozen with
    its group unfrozen, an audio clip's file read for its loop (its beats and key, whether
    it's stretched to the tempo, its length in the song's beats) and its path written as
    Tracktion would choose; and once the clip is in, its colour from its track, its edge
    fades, proxy and resampling, an ARA plug-in its file names, the app told of it, and a
    clip slot's clip made ready to launch. An audio clip is made, as Tracktion made it, with
    an id that's then passed over for another. Every place the app makes a MIDI or audio
    clip goes this way (new MIDI clips in the arrangement, Session view and drums, dropped
    and imported audio, takes, bounces, mastering, what Somewhere sends, the showcase, and a
    Session clip copied to the arrangement), except the two that clear the region under the
    clip first (Session recording into the arrangement, and audio dropped on a clip slot),
    which wait for clearing regions in 13d-9. Test: new clips' properties and their order,
    the end of the longest song, the settings filled in and what a clip says kept, a clip
    slot's clip replaced and a copy renamed and placed, case by case (`CoreTests.cpp`); and
    300 random steps (MIDI and audio clips, from a plain take, a loop that says its beats
    and key, and no file, on tracks and in clip slots, new and copied, beside moves and
    clips taken out, now and then at the end of the longest song) through the engine with
    its history and with the engine off, leaving the edit as Tracktion's calls did at every
    step, then undone and redone step by step the same (`EngineTests.cpp`). As with places,
    what a clip works out from its place (a launcher clip's loop, its length before it was
    stretched) may differ from Tracktion's past its 15th digit, as Tracktion worked it out
    from the place it held in memory and the engine from the place written.

    13d-9 is done: clips are split, duplicated and cleared from regions through the engine.
    A split's second half is a copy of the clip with an id of its own, and its automation
    curves' modifiers given ids of their own too (`song::splitCopy`); it goes in as a copy
    keeping what the clip had, its front is moved to the split, what's in it staying put,
    and the first half's end moved back to it, with the fades kept at the outer ends, a
    marker's second half numbered as the next marker, and a looped clip's second half
    starting within its loop. A duplicate is the clip with everything in it given ids of
    its own (`song::giveNewIds`), on the clip's track. Clearing a region of a track
    (`song::covered`, `song::trimAway`) takes out the clips it covers, splits one it falls
    in the middle of and leaves the gap, and trims back one it overlaps at an end; clips
    put in over what's there (Session recording into the arrangement, audio dropped on a
    clip slot) clear their region first. Splitting at the playhead and from a clip's menu,
    the audio editor's splits, duplicating (the menu, Alt-drag, a clip dragged from the
    clip list), comping takes and the two inserts above go this way. One change from
    Tracktion: a clip slot's clip isn't split, as a slot holds one clip; Tracktion put the
    second half in the same slot, which took the first out, and went on changing the clip
    it had taken out, which could crash. Test: a split's ids, how a region covers a clip
    (touching isn't overlapping) and trimming, case by case (`CoreTests.cpp`); and 300
    random steps (clips made, looped and faded, split, duplicated, regions cleared, audio
    and copies put in over what's there, on tracks and in clip slots, and a clip slot's
    clip left unsplit) through the engine with its history and with the engine off,
    leaving the edit as Tracktion's calls did at every step, then undone and redone step by
    step the same (`EngineTests.cpp`).

    13d-10 is done: clips' gain, fades and loops are set through the engine. A clip's gain
    (`song::setClipGain`) is an audio clip's "gain" (-100 to +24 dB) or a MIDI clip's
    volume (-100 to 0), kept as a float as it always has been. An audio clip's fades
    (`song::setFadeIn`, `setFadeOut`) are no longer than the clip, and when the two would
    overlap both are scaled back to fit. A MIDI clip's loop in beats (`song::setMidiLoop`)
    starts no earlier than 0, plays the clip at its own speed, and a clip starting to loop
    keeps its length in beats; an audio clip's (`song::setAudioLoop`) is kept within its
    loop's beats (up to twice them for its length) and stretched to the tempo, Tracktion
    still following the change of stretching as it always has. Turning a loop off
    (`edits::disableLooping`) leaves the clip playing what its loop played the once, as
    Tracktion did: the adapter works out the place from the tempo and the loop as kept,
    and the engine writes the loop and the place. Every place the app sets these goes this
    way (the clip panel, the arrangement's fade and loop handles and menu, Session clips,
    drums, normalizing and the audio editor's gain, mastering's fades, imports, dropped and
    Somewhere audio, and a split's fades), and an Alt-dragged copy is placed through the
    engine too. Test: gains and their limits, fades scaled together, MIDI and audio loops,
    case by case (`CoreTests.cpp`); and 400 random steps (MIDI and audio clips, from a
    plain take and a loop, given gains past their limits, fades past their lengths, loops
    from before 0 to past their beats, loops turned off, places and moves) through the
    engine with its history and with the engine off, leaving the edit as Tracktion's calls
    did at every step, then undone and redone step by step the same (`EngineTests.cpp`).

    13d-11 is done: takes are kept through the engine. A track's takes were the app's own
    writes straight to its tree; now the engine adds a take (`song::addTake`: the track's
    list of takes made the first time, numbered on from the last, with its file and where
    it was recorded) and takes one off (`song::removeTake`), so recording into takes, the
    take lanes' menu and deleting unused takes go through the engine like everything else.
    Comping was already clips made and regions cleared through the engine. Test: the list
    made, numbers never used again and only takes removed, case by case (`CoreTests.cpp`);
    and 200 random takes added and removed through the engine with its history and with
    the engine off, leaving the edit as the app's own writes did at every step, then undone
    and redone step by step the same (`EngineTests.cpp`).

    13d-12 is done: drums go through the engine. A drum section's notes were written through
    Tracktion's MIDI list, and its settings (style, feel, parts, variation, fills, swing) and a
    drum track's kit notes straight to the tree; now the engine replaces a sequence's notes
    (`song::replaceNotes`: everything in it taken out, last first, and each note added on the
    end as the app always wrote them) and sets or removes any one setting as its text in the
    project file, only when it differs (`song::setProperty`, `song::removeProperty`). Making
    a section, regenerating it as its settings, place or the tempo change, the section editor
    and turning a section into an ordinary MIDI clip all go through them. Undo now weighs each
    step as the app's undo always has (a setting 72, something added or taken out 32,
    something moved 24, within 30,000), rather than counting steps, so with steps that add
    many notes it still goes back as far. Test: settings set only when they differ, removed
    only if there, and a sequence cleared and filled, case by case (`CoreTests.cpp`); and six
    sections made with settings and notes that don't undo, then 200 random steps (notes
    regenerated, settings changed, set as they were and removed, a track's kit notes)
    through the engine with its history and with the engine off, leaving the edit as the
    app's own writes did at every step, then undone and redone step by step the same
    (`EngineTests.cpp`).

    13d-13 is done: devices are put on, moved, deleted and turned on and off through the
    engine. `song::insertDevice` puts a new device on a list (a track's, a clip's or the
    master's) as its nth, where `song::deviceSlot` says it goes among whatever else the list
    holds: before the nth device there now, or just after the last. `song::moveDevice` moves
    one already in the song, working out where before it's taken out, as devices have always
    moved, and `song::setDeviceEnabled` turns one on or off. The writer puts a new device's
    very tree in (an operation can carry what it came from), so Tracktion keeps the device it
    made for it and whoever made it goes on using it. The adapter still refuses what Tracktion
    refuses, and deleting a device still hides its parameters and window first. Every menu,
    drag, mixer and detail-view action, the Somewhere link, mastering and the templates now
    go through it. Test: where devices go, moved onto the same list and another, and turned
    on and off, case by case (`CoreTests.cpp`); and 200 random steps on three tracks and the
    master (devices put on at any index, taken out and put back, moved, deleted, turned on
    and off) through the engine with its history and with the engine off, leaving the edit
    as Tracktion's calls did at every step, each device put on the very one made for it, then
    undone and redone step by step the same (`EngineTests.cpp`).

    13d-14 is done: the app's own settings on the song go through the engine. Mastering
    (target loudness, each song's file, gap, render and measurements), the live mode's
    settings, track flags (armed by hand, hidden, drum track, return bus, bus), comments,
    presets on built-in effects, the Somewhere beat, collaboration's clock and the project's
    "saved by" were written straight to the edit's tree; now each is `edits::setProperty` or
    `edits::removeProperty` (song::setProperty), and adding comments' list or taking a
    device's sidechain wires out is `edits::appendChild` or `edits::removeChild`, the very
    tree put in as the engine puts in a device. Anything not yet part of the song is still
    written as it always was. What's left writing straight to the tree is the devices' own
    settings, from inside each device. Test: 200 random steps on the edit and three tracks
    (settings set, set without undo, removed, and things added and taken out) through the
    engine with its history and with the engine off, leaving the edit as the app's own
    writes did at every step, then undone and redone step by step the same
    (`EngineTests.cpp`).

    13d-15 is done: devices change their own settings through the engine. `ElsewhereDevice`
    has `setSetting`, `removeSetting`, `addPart`, `removePart`, `removeAllParts`,
    `partNamed`, `copyPart` and `settingAsValue` (for a control bound to a setting), each
    going through `engine::edits` (a part put in is the very tree, as a device is). Steps'
    rows, Modular's patch, modules, cables and knobs, Drums' kit and samples, the Amp's
    presets, impulse and capture, the EQ's spectrum and presets, Haze's wear, Organic's
    sources, the Reference file and every device's patch number go through them. A device
    putting its own new state in order as it's made (its defaults, an older project brought
    up to date, a row or module built before it's added) still writes it directly, and the
    devices' parameters are still Tracktion's: both move when devices leave Tracktion.
    Test: 200 random steps on parts inside a Steps and a Modular device (settings set and
    removed, parts added anywhere, taken out, emptied, made by name, copied, and settings
    set through bound values) through the devices, with the engine's history and with the
    engine off, leaving the edit as JUCE's own calls did at every step, then undone and
    redone step by step the same (`EngineTests.cpp`).

    13d-16 is done: clips' names, following the tempo, reversing, pitch, stretching, speed
    and moves to another track go through the engine. `song::moveClip` moves a clip onto
    the end of another track as the very one; the adapter's `setClipName`, `setAutoTempo`,
    `setReversed`, `setPitchChange` (-48 to 48), `setTimeStretchMode` (a loop that can't
    loop that way turned off) and `setSpeedRatio` (0.01 to 20, the loop scaled with it, for
    a clip not following the tempo) set each as Tracktion did, and `moveClip` refuses what
    it refused (a frozen track, a full one, a clip that can't go there). Renaming a clip's
    files with it, when the app's set to, is still Tracktion's project manager's. The
    detail view, the clip menus, dragging a clip to another track, markers, the clip list,
    MIDI capture, importing and mastering use them, and the test harness names tracks
    through `edits::setName`. Test: 200 random steps on nine clips over three tracks
    through the engine with its history and with the engine off, leaving the edit as
    Tracktion's calls did at every step, then undone and redone step by step the same
    (`EngineTests.cpp`).

    13d-17 is done: tempo and time signatures go through the engine. `song::setTempo` sets a
    tempo's beats per minute (20 to 300) and curve (-1 to 1, kept as a float), writing
    nothing if neither changes; `song::insertTempo` puts a new one just after the tempo in
    force on its beat; `song::insertTimeSignature` puts a copy of the time signature in
    force on the nearest whole beat just after it (nothing where one already starts, a 4/4
    from the start if there are none); `song::setTimeSignature` sets its numerator and
    denominator. The adapter's `setTempo`, `setBpm` and `setCurve` keep clips, automation,
    the loop and the start position on their bars and beats with Tracktion's remapper,
    around the engine's write; moving them through the engine waits for step 15, with the
    rest of Tracktion's clips. A tempo or beat is written as text, to the 15 figures a saved
    song keeps, so one with more comes back a hair different from the number it was given,
    as it always has after saving and opening a song. The transport bar, importing,
    Somewhere's beats and link, and the showcase use them. Test: 160 random steps (tempos'
    bpm and curves, new tempos, new time signatures and time signatures) on an edit with
    MIDI clips and audio clips, some following the tempo, and a loop range, through the
    engine with its history and with the engine off, leaving the edit as Tracktion's calls
    did at every step, then undone and redone step by step the same (`EngineTests.cpp`).

    13d-18 is done: parameters, volume, pan and automation points go through the engine.
    The adapter's `setParameter` works out the value a parameter keeps, as Tracktion did
    (within its range and steps, with what modulates it added), and has the engine write
    the setting it's kept in, only if it changes; then Tracktion's parameter takes it up,
    tells its listeners, and moves a single automation point with it or records it while
    automation is being written, as it always has. Which setting holds a parameter is known
    for our devices (each says, through `StoredParameters`), the volume and pan, and a
    modulator's settings and its on switch; a hosted plugin's parameters, which keep their
    values in the plugin, are still set by Tracktion. `setNormalisedParameter`,
    `setVolumeDb`, `setSliderPos` and `setPan` (within half a percent of the middle taken as
    the middle) go through it. `song::addPoint`, `removePoint` and `movePoint` change a
    curve's points (in order of time; a point moved kept between its neighbours and, if
    asked, the points it passes over taken out); a curve with no points isn't in the song,
    so the adapter puts it in, the very one, with its first point and takes it out with its
    last. Every device, the mixer, the modulators, presets, plugin windows, mastering,
    Somewhere's link and beats, importing and the automation lanes use them. Test: 400
    random steps (devices' parameters, set and normalised, volume, pan, a modulator's
    settings, and points put in, taken out and moved) through the engine with its history
    and with the engine off, leaving the edit as Tracktion's calls did at every step, then
    undone and redone step by step the same, with each parameter holding the value
    Tracktion's does (`EngineTests.cpp`).

    13d-19 is done: where tracks' sound goes, sidechains, modulators, freezing, the loop and
    inputs go through the engine. `song::setTrackOutput` and `setOutputToTrack` set a
    track's output ("track N" for the Nth track that plays clips, a device, the default or
    none), making its OUTPUTDEVICES and DEVICE if they're not there;
    `song::setSidechainSource` and `addSidechainWires` set a device's sidechain and wire it as
    it was always guessed from the device's inputs; `song::insertModulator` puts a
    modulator on a track's list (the adapter gives it an id of its own first, so Tracktion's
    modulator is made for the very tree); `song::setInputTarget`, `removeInputTarget` and
    `setInputArmed` send an input to its targets and arm it; `song::setLoopRange`,
    `setLooping` and `setPunching` set the loop (kept within the song and three quarters of
    the longest a song can be past it, the song's length still Tracktion's for now) and
    turn looping and punching on and off, each turning the other off. Freezing a track on
    its own writes its setting, refused for a track whose sound goes to another as Tracktion
    refused; the freeze file is still Tracktion's to render, as is a track's own input (one
    track recording another). The track menus, routing, the mixer's sidechains, the
    modulators, the arrangement's loop brace, the transport, Session recording, arming and
    Somewhere's link use them. Test: 240 random steps (outputs to tracks, devices, the
    default and none, sidechains, modulators, the loop, looping and punching) through the
    engine with its history and with the engine off, leaving the edit as Tracktion's calls
    did at every step, then undone and redone step by step the same, every modulator
    Tracktion's for its tree (`EngineTests.cpp`); inputs and freezing are checked by the
    recording and device suites.
14. **What's left of Tracktion.** MIDI learn and parameter mappings, Mackie Control (the surface protocol,
    which the engine handles today), MIDI input and output straight through `src/io`.

    14a is done: MIDI learn and parameter mappings go through the engine.
    `midi::ControlParser` reads which control a message moved, numbered as songs have always
    kept them (0x10000 and up for controllers, 0x20000 for NRPN, 0x30000 for RPN, 0x40000
    for channel pressure), one for each MIDI input. `midi::mappingsOf` reads a song's
    mappings (EDIT's CONTROLLERMAPPINGS), `isFor` matches one to a parameter by its full name
    and what it belongs to (the master volume and pan by name alone), and
    `midi::edits::addMapping` and `removeMapping` change them, not undone, as they never were:
    a parameter mapped already moves to the new control, and the list goes with its last
    mapping. `engine::midiLearn` (`adapters/MidiLearn.h`) listens to every MIDI input that
    isn't driving a control surface, and on the message thread maps the control moved to the
    parameter picked last in MIDI Map mode (a click on one in the app, or a turn of one in a
    plug-in's own window), or otherwise moves what's mapped to it in the song in front.
    Tracktion's own reading of controls is turned off on each input, without being saved,
    and its list of mappings is kept in step with the song's for as long as it writes them
    out as the song's saved. MIDI Map mode, the knobs and sliders, and Remove MIDI Mapping
    use it. Test: 300 random steps (controls learnt, moved, moved in MIDI Map mode with
    nothing picked, and mappings taken out) through the engine with its history and with the
    engine off, leaving the song as Tracktion's own mappings did once written out, and what
    the engine keeps is what Tracktion saves (`EngineTests.cpp`); the parser and the
    mappings in `CoreTests.cpp`.
    14b-1 is done: the Mackie Control protocol is the engine's. `mackie::Surface`
    (`engine/Mackie.h`) reads what a surface sends (faders, V-Pots, buttons, the jog wheel)
    as actions for the app, and shows the app's state on it: motor faders, V-Pot rings,
    button lights, the displays, the timecode and the meters, in each assignment mode (pan,
    sends, a device's parameters, markers), flipped or not. Whoever holds it sends its bytes,
    runs its timers and does what it asks (a `mackie::Host`). The adapter
    (`adapters/MackieSurface.h`) makes it the control surface the surface manager drives,
    under the name it's always had, so the ports chosen for it are kept, and does what it
    asks through the surface manager as before; Tracktion's own surface is used only with
    its engine. Extenders aren't offered (the app never set them up). Test: 800 random
    steps, each either the app's state shown or a message from the surface, given to the
    engine's surface and Tracktion's side by side, each sending to an output of its own (a
    test output of the device layer), what they send the same byte for byte
    (`EngineTests.cpp`); the protocol's details in `CoreTests.cpp`; and the control surface
    suite on both engines.
    14b-2 is done: the surface manager is the engine's. `mackie::Desk`
    (`engine/MackieDesk.h`) puts the surface's eight faders on a bank of the song's channels
    (the tracks the mixer shows, in order), and shows the master fader, the transport's
    lights, the timecode, the markers and the parameters of the device picked last: it reads
    them from the app (a `mackie::Mixer`) every 40 ms and sends only what changed, shows the
    levels 50 times a second and flashes the flashing lights. The banks of channels,
    parameters, markers and sends are its own, and what the surface asks for reaches the app
    with a channel as the song's, a parameter as the device's and a marker as the song's.
    The adapter (`adapters/MackieSurface.h`, `mackie::EngineSurface`) opens the surface's
    ports itself through the device layer, which keeps a port the app has opened out of the
    tracks' inputs and outputs while it's open (`DeviceLayer::openOwnMidiInput`); the ports
    chosen are kept under the same settings as before. It reads the song from the edit and
    does what's asked as the app does: volume, pan, mute and solo through `engine::edits`,
    the transport and the app's commands as before. Tracktion's surface manager is used only
    with its engine or JUCE's devices. Following every 40 ms also fixes four things
    Tracktion's didn't do: the timecode follows the play position, a track's record light
    follows its arming, a surface switched on shows the song at once, and so does one
    pointed at a song after it was switched on. Test: random steps, each the same change to
    twin songs or the same message from both surfaces, with Tracktion's surface manager
    following one song and the engine's the other, each on test ports of its own (a test
    input and output of the device layer); after each, what each surface shows (its lights,
    faders, V-Pot rings, displays and settings, read from what it was sent) is the same,
    leaving out the timecode and the lights that flash (`EngineTests.cpp`); the banking,
    names and following in `CoreTests.cpp`; and the control surface suite on both engines,
    the engine's surface on a test port taken off the tracks' inputs while it has it.
    14c brings the MIDI inputs to the engine in three parts. 14c-1 plays what a MIDI input
    brings in live through the engine; 14c-2 makes the inputs themselves the engine's, on the
    device layer: messages stamped as they come in, filtered and handed to the tracks they
    feed, arming and recording, with the phone's virtual input among them; 14c-3 does the
    same for MIDI going out (the app never sends clock, timecode or the click to a MIDI
    output, and a track sent to one is played by Tracktion until step 15).
    14c-1 is done: a MIDI input (one on the computer, or a virtual one like the phone's)
    plays live into a track through the engine. `LiveMidiInput` (`engine/LiveMidiInput.h`)
    keeps what comes in for the next block and plays it from the block's start as far apart
    as it came, drops what waited through a pause, moves it to the input's channel and sends
    its program each time the song jumps, and recording round a loop plays what was played
    back on the passes after, unless the recording keeps takes or replaces. A new graph's
    node carries on with the last one's, and only the node playing it takes messages. The
    adapter (`adapters/LiveMidiInputNode.h`) is the node in the engine's live graph in place
    of Tracktion's, taking messages from Tracktion's input as Tracktion's node did; a track
    playing another track and the pretend interface's input still play through Tracktion's.
    Test: 600 blocks of random messages handed to the engine's node and Tracktion's side by
    side, with the song jumping and looping, the input's channel and program changing,
    pauses and the graph rebuilt, what each plays the same block by block
    (`EngineTests.cpp`); the queue, channels, programs and looping in `CoreTests.cpp`; and
    the live input cases (the phone's virtual input among them) on both engines.
    14c-2 comes in parts: 14c-2a takes in what each input brings in, 14c-2b puts what a
    recording made into the song, and what's left (sending what's taken in to the tracks
    an input feeds, and the recordings' starting and stopping) goes with step 15, where
    Tracktion's transport goes.
    14c-2a is done: the engine takes in what MIDI inputs bring in. `MidiIntake`
    (`engine/MidiIntake.h`) tidies an input on the computer's notes (a note played again
    while held is let go of first, one let go of that wasn't held is ignored, and one let go
    of sooner than the input's shortest note waits until it's been held that long), then for
    every input drops active sensing, channels it isn't to take and notes outside its range,
    stamps each message with when it came in, and plays every note at full velocity if the
    input says to. The adapter (`adapters/MidiIntakeHost.h`) is each input's intake through
    a new patch, `tracktion_engine-host-takes-midi-in.patch`, which asks the host for one as
    an input first brings something in, and sends what it takes in on as before. Test: two
    test inputs of the device layer, one left to Tracktion's intake, sent the same bursts of
    messages with pauses between and their settings changed alike now and then; what each
    hands to the song is the same, in time to within a few milliseconds (`EngineTests.cpp`);
    the tidying, holding on, filtering and stamping in `CoreTests.cpp`.
    14c-2b is done: the engine puts what a MIDI recording made into the song.
    `engine/RecordedMidi.h` merges a recording into the MIDI clip it overlaps (bringing the
    clip's start back and its end on a tenth of a second past it, what's there staying
    where it was), adds it to a clip as a new take that becomes the current one, and puts
    its notes (as long as they were held), controllers, aftertouch, pitch bend, programs,
    channel pressure and system exclusive messages into a clip at beats from the song's
    tempo, on the clip's channel (a clip on no channel taking in channel 1, as its stored
    channel reads back); then the clip's channel and program as the input says.
    The adapter (`adapters/RecordedMidiPlacement.h`) does what Tracktion's input device did
    with each clip the engine lays out (`TakeLayout`), through a second hook in
    `tracktion_engine-host-takes-midi-in.patch`: merged, a new clip named as recordings
    always have been (replacing what was there if the input says to), or another take.
    Recordings into a Session clip slot, to note expression or quantised are still
    Tracktion's. Test: 150 random recordings (notes, some never let go of, controllers,
    pitch bend, aftertouch, programs, channel pressure, system exclusive) put in twin songs
    with a tempo ramp, by Tracktion and by the engine with its history and with it off,
    merged or not, replacing or not, and as takes, with the input's channel and program;
    the songs are the same after each (beats worked out from the ramp apart at most in their
    last digit), and undone and redone the same as far back as every song's history goes
    (`EngineTests.cpp`); merging, takes,
    channels and programs in `CoreTests.cpp`.
    14c-3 is done: the engine sends what goes out of MIDI outputs. `engine/MidiSending.h` keeps
    what the song plays to an output waiting until it's due (in the order it was handed over,
    dropping what's more than a quarter of a second ahead, left from before the song jumped),
    keeps the song's clock between blocks, and keeps track of the notes and sustain pedal an
    output leaves on so it can let go of them as playback stops (a note-off for each note on
    each channel used, the pedal let go of and put back, all notes off and, if set, all
    controllers off). The adapter (`adapters/MidiSendingHost.h`) does the timing on a 1 ms timer
    in place of Tracktion's dispatcher, and the sending for each output in place of Tracktion's
    output device, through a new patch, `tracktion_engine-host-sends-midi-out.patch`. One fix:
    a block that lets go of everything does so once, where Tracktion's dispatcher kept the flag
    and went on letting go of notes as they were played. The app never sends clock or timecode,
    and a track sent to a MIDI output is still played by Tracktion's graph (with the engine's
    timing and sending) until step 15. Test: two test outputs of the device layer, one left to
    Tracktion, each fed by a dispatcher of its own (one left to Tracktion's timing) with the
    same 400 blocks of random messages, some far enough ahead to be dropped, some sent straight
    away and everything let go of now and then; what each sends is the same byte for byte and
    in time to within a few milliseconds (`EngineTests.cpp`); the queue, letting go and the
    clock in `CoreTests.cpp`.
15. **Removing Tracktion.** The fallback, the mirror, the patches and the submodule go. The About window's
    credit and `docs/LICENSING.md` are updated.
    With 14 done, Tracktion still holds the song (its edit's tree, which the engine mirrors and
    writes back to), drives the transport and the audio callback the engine plays inside, owns the
    devices' list and the inputs' arming and monitoring, makes plug-ins (every device is a
    `te::Plugin`, hosted ones through `te::ExternalPlugin`) and works out their automation and
    modulators, plans renders, and plays the songs the engine hands back to it. The app reads all
    of it as `te::` objects. Step 15 takes these away in turn, each part keeping the fallback and
    the comparisons with Tracktion until the last:
    - **15a, every song played by the engine.** The cases still handed to Tracktion that the app
      can make: warped and transposed clips stretched as they play, MPE clips (done), sidechains,
      automation on sends and returns, frozen tracks, tracks sent to other outputs or to MIDI
      outputs, and tracks playing other tracks. What the app can't make (racks, inserts, clip
      effects, container clips and the rest in `src/ImportedFeatures.h`) is converted as a
      project opens, with a note where it sounds different, as the old effects are.
    - **15b, automation and modulators.** Curves, their evaluation and the modulators (LFOs,
      envelope followers) as the engine's, read from the song, in place of
      `te::AutomatableParameter`.
    - **15c, plug-ins.** The engine's own list of devices on a track, their parameters and state,
      and hosted plug-ins driven through `src/host` directly, with their windows and the plug-in
      list; Elsewhere's devices become plain processors.
    - **15d, devices and the transport.** The engine's own audio callback on the device layer,
      its transport (play, stop, record, loop, position) behind `Playback`, inputs and their
      targets, arming and monitoring, what each MIDI input takes in routed to the tracks it feeds,
      recordings started and stopped, files named and clips put in by the engine, and Session
      slots and scenes as the engine's.
    - **15e, rendering.** Render jobs, formats and the stretch segments planned by the engine,
      and the audio file cache, in place of `te::RenderSpecification`, `te::RenderFormat` and
      `te::AudioFile`. In four parts:
      - **15e-1, renders planned.** What a render's asked to make, its formats, and the jobs
        checked and planned by the engine, for the export and mastering views.
      - **15e-2, every render played by the engine.** What's still handed to Tracktion's
        renderer, in two parts: 15e-2a, how a render's written (in real time, silence
        trimmed, normalised by RMS, a tail wrapped round to the start, mono and wider than
        stereo); 15e-2b, what it plays (a MIDI file, some clips only, without devices), with
        the track bounce and the command line's export asked of the engine directly rather
        than through Tracktion's renderer. Freezing a track is still started by Tracktion,
        which hands the render to the engine, until 15f takes freezing over.
      - **15e-3, the files written.** Dither, loudness and true-peak normalising, and the
        writers with their tags, as the engine's, in place of `te::Ditherer`,
        `te::LoudnessMeter` and `te::AudioFileWriter` for renders. (Recorded takes and
        stretched clips still write through Tracktion's writer until 15e-4.)
      - **15e-4, audio files and stretching.** In three parts:
        - **15e-4a, one WAV writer, and every take written by the engine.** The engine's
          WAV file for recorded takes and rendered files alike, and takes in other formats
          (AIFF, FLAC) and the takes cut from a loop recording written by the engine's
          writers, in place of `te::AudioFileWriter`.
        - **15e-4b, audio file information and cache.** What the engine knows of a file (its
          length, rate, channels, and the tempo and loop it carries), read and kept by the
          engine and refreshed when the file changes, in place of `te::AudioFile` and
          Tracktion's audio file manager.
        - **15e-4c, stretching planned.** The stretch segments worked out by the engine, and
          a stretched clip's file written by its writers, in place of Tracktion's segment list
          and proxy writer.
    - **15f, the song.** The engine's tree owns the song: projects opened and saved through
      `TreeXml`, the selection and the views' state, and the app's views, importers, exporters
      and collaboration reading the song through the engine (`engine::song`) and writing it
      through `song::Writer`, in place of `te::Edit`, tracks and clips. Done a view at a time,
      with the edit as the mirror while it lasts.
    - **15g, the rest.** Settings, timers, file operations and time values as the engine's or
      plain JUCE, and the `te::Engine` itself.
    - **15g-2, crashes and checks that fail now and then.** A crash on quit during macOS's
      window-closing animation (seen in the device suite); the live "input monitored … same to
      the bit" check; the network collaboration check "recording didn't come over the
      connection"; the project-audio check that beats line up with the stems; and a block
      dropped now and then in a live run in real time; and the live "with workers helping, all
      run as real-time audio work" check, seen once at 0 of 7; and the live "a hosted effect on a
      track and the song's output (VST3) … the same to the bit" check, seen once differing from
      a block in. Each found and fixed, before Tracktion
      goes, so the reference tests that replace the comparisons start out passing every time.
    - **15h, Tracktion gone.** The fallback (`--tracktion-engine`, `ELSEWHERE_TRACKTION_ENGINE`,
      `ELSEWHERE_OWN_ENGINE`, `--tracktion-hosted-type`, `ELSEWHERE_TRACKTION_HOSTED_TYPE`), the mirror, the `tracktion_engine-*` patches and the submodule go;
      the comparison tests become the engine's own reference tests, the About window's credit and
      `docs/LICENSING.md` are updated.
    15a-1 is done: a track sent to another audio output plays through the engine. The engine's
    graph has taps (`Graph::addTap`, `Player::Tap`): other outputs, each as late as what's on it,
    handed out as a block plays. A song's track sent to another output (`Song::Track::otherOutput`)
    is summed there with the others sent there, in the song's order, and kept out of the song's
    output and its chain; played live each output is a tap, played by the engine where Tracktion
    plays that output (a new hook in `tracktion_engine-host-plays-tracks.patch`); a track sent
    to an output that's switched off doesn't play. A render takes every track through the
    song's output and its chain, wherever it's sent, as Tracktion renders them. Test: a pretend
    interface with two pairs of outputs, a late track on the main output through the song's
    chain and two tracks on the other, played live by each; every output the same to the bit
    (`EngineTests.cpp`); the taps and their lateness in `SongTests.cpp`; and a render of that
    song the same to the bit as Tracktion's.
    15a-2 is done: a track sent to a MIDI output plays through the engine. A MIDI output is one of
    the song's other outputs too (numbered from 1001), and its tap carries the MIDI sent there as
    well as sound: played live, the engine hands that MIDI to the output where Tracktion would,
    so it goes out as Tracktion sends it. Test: a track sent to the pretend interface's MIDI output
    while another plays on the main output; the main output the same to the bit and the same MIDI
    at the same samples as Tracktion's (`EngineTests.cpp`).
    15a-3 is done: a track played into another plays through the engine. One of a track's live
    inputs can be another track (`Song::Track::LiveInput::fromTrack`): that track's sound and MIDI
    as they leave it, after its devices and its muting, wherever else they go, joining in the
    order Tracktion lists the inputs; silent there, in as many channels, while it isn't
    monitored. The graph wires it as a send and a return of its own, so it lines up as a
    return does. A track recorded on another stays with Tracktion. (A track played into another
    while something on it is late was refused here; it lines up from 15a-7.) Test: a synth's sound into a track with its own notes and devices, notes
    into a track with only an instrument, and a track played in unmonitored; the same to the bit
    as Tracktion (`EngineTests.cpp`); the wiring, monitoring, muting and lateness in
    `SongTests.cpp`.
    15a-4 is done: automation on sends and returns plays through the engine. A send's level can
    move with the song (`Graph::Connection::moveTo`): just before its level is read each block,
    it's moved to where the sound it carries belongs, the block's start less however late that
    sound is, as Tracktion moves an automated send; a return's controls change nothing it plays.
    Test: two automated sends, one after a late device, into a return, rendered and played live,
    each the same to the bit as Tracktion (`EngineTests.cpp`); the timing in `SongTests.cpp`.
    15a-5 is done: sidechains play through the engine. A device can be keyed by a track
    (`Song::Device::keyFrom`): that track's sound and MIDI as they leave its devices, before it's
    muted, join what comes into the device, the sound in its sidechain channels after its own
    (and the MIDI with its own, as Tracktion sums them). A key later than what it joins was refused
    here; it lines up from 15a-7. A track keying a device keeps playing while it's muted, as Tracktion
    keeps it. Wired any way but Elsewhere's own (the track to the device's first two channels,
    the key to the next two) a sidechain stays with Tracktion. Test: compressors keyed by a track
    and by a muted one, rendered and played live, the same to the bit as Tracktion
    (`EngineTests.cpp`); the key's channels, a muted key and lining up in `SongTests.cpp`.
    15a-6 is done: an audio clip stretched as it plays can be transposed (`BeatAudio::Clip::semitones`),
    its pitch set on the stretcher just before each read. A clip that follows the song's key as
    it plays still goes to Tracktion. Test: two clips in beats transposed up and down while the
    tempo changes, rendered and played live, the same to the bit as Tracktion (`EngineTests.cpp`).
    15a-7 is done: whatever is late in a song lines up, wherever it's routed. Tracktion works out
    how late each sum is once, as its devices are set up, before returns, tracks played into
    others and sidechain keys are wired, so something late arriving there plays early; until
    now the engine refused those songs. The graph now works out lateness afresh each time its
    wiring changes, so a late send into a return (even one inside a submix folder), a late track
    played into another and a key later than what it joins all line up to the sample. Songs
    where nothing like that happens play exactly as before, the same to the bit as Tracktion;
    the ones that change now play in time, where Tracktion would put them out of time, so
    they're tested against the right answer instead (`SongTests.cpp`).
    15a-8 is done: a send's level glides. Tracktion steps a send to each new level at the start
    of a block (it sets up a glide that never runs), so a moving send clicks; the engine now
    glides each new level in over 15 ms, as a fader does, the same on every channel, and a new
    send starts at the first level it reads. A song whose sends don't move is unchanged, the
    same to the bit as Tracktion. One whose sends move is checked for the glide itself (it
    starts where it should, never jumps, settles on the new level and goes silent at nothing,
    in `GraphTests.cpp`), and against Tracktion only for being close (`EngineTests.cpp`).
    Along the way the engine tests' renders were found to be the engine's own on both sides:
    Tracktion's renderer hands a render to the engine whenever the engine's on, so the
    comparisons are now made with it switched off for Tracktion's side. Every other render
    still came out the same to the bit.
    15a-9 is done: an automated device's MIDI lands where it makes it. A device whose controls
    move is played in pieces of about 3 ms; Tracktion keeps the times of the MIDI it makes
    measured from the start of its piece, so a note an automated arpeggiator plays late in a
    block reaches the instrument after it early, by up to a block. The engine times it from
    the block's start again. (Only the first piece is told to let go of its notes, which is
    right: a jump comes at the start of a block.) Test: an Arp whose curve holds its gate still,
    so it's played in pieces, plays an instrument exactly as it does played whole
    (`EngineTests.cpp`, which fails with the old timing); the timing in `GraphTests.cpp`.
    15a-10 is done: audio stretched as it plays lands on the beat, and can be warped. The
    stretcher has to be fed ahead of where it reads by its input latency plus its output
    latency at the speed it's going; Tracktion feeds it as if it always played at the file's
    own speed, so a clip slowed to half speed came out about 90 ms early and one sped up came
    out late, by however much each tempo, loop and launch had it. The engine now feeds it
    exactly that far ahead at every speed, and starts it afresh with Signalsmith's own seek, so
    its beats land on the song's. An audio clip stretched as it plays can be warped
    (`BeatAudio::Clip::warp`): where a read crosses a marker it's split there, each piece the
    file's own seconds stretched to fit, so the stretch changes on the sample the marker lands
    (Tracktion stacks a second stretcher under the first and changes its speed once a block).
    Tests: a stretched clip's beats land on the song's, and a warped one's where its markers
    put them, markers that move nothing playing as no warp at all (`CoreTests.cpp`); a clip
    stretched as it plays, slowed and sped up, lands where its stretched file does
    (`EngineTests.cpp`). Against Tracktion, every song with audio stretched as it plays is
    checked for being as loud, its likeness and how far Tracktion's is off noted.
    15a-11 is done: what the app can't make is converted as a project opens
    (`src/ImportedFeatures.h`), after the old effects are, so a project saved by another app
    plays on the engine and everything in it can be seen and changed. Decisions, made for
    musicians: a rack that's a plain chain (its input into one device, that into the next, the
    last into its output, fully wet with no gain of its own) becomes its devices in its place,
    keeping their ids the first time it's used and getting new ones after; any other rack, and
    any insert, is removed. Effects on a clip and clips holding other clips are removed; a fade
    that slowed a clip down fades its level; audio resampled or stretched another way uses
    Elsewhere's resampling and stretching; fades on the song's output are removed; tracks frozen
    together into another play live (sounding the same); comped tracks each play on their own.
    An audio clip that follows the song's key only ever followed the key where it starts, so it
    becomes that transpose, fixed, sounding exactly the same. What sounds different is listed for
    the musician as the project opens; what sounds the same isn't. Grooves aren't converted: a
    Session clip with one now plays on the engine with it, applied after quantising as in the
    Arrangement. MPE clips aren't converted either, since the app makes them from MPE MIDI files;
    15a-12 plays them. The engine's refusals for what's converted stay as guards for
    edits made some other way (tests build edits directly) until 15h. Tests: a project with two
    uses of a chain rack, a rack wired in parallel, an insert, clip effects, a clip of clips, a
    key-following clip, a slowing fade, other resampling and stretching, fades on the output, a
    comp group and a group freeze, opened, checked piece by piece, the notes checked, played on
    the engine, and opened again with nothing more to change; a swung, quantised Session clip the
    same to the bit as Tracktion (`EngineTests.cpp`).
    15a-12 is done: MPE clips play on the engine, in the Arrangement and in the Session. The
    song reader (`song::MidiClip`) gives each note a member channel of its own (2 to 16, given
    as they always have been: a free one that last played the note, else the next free one
    round, else the one playing the nearest other note), sends what it starts with (pitch bend
    over 48 semitones, pressure, timbre as CC 74) just before its note-on, how it changes as it
    plays (none past its end), then its note-off with its release velocity. Where Tracktion is
    wrong it's fixed, and tested against the right result: a note played from partway through
    (a jump, a loop's start, a launch) is started again with the expression it started with,
    then brought to where its expression has got to, on every member channel (Tracktion stopped
    at 14 and, played in beats, read the same message over and over looking back); an MPE clip
    played in beats is timed in beats (Tracktion timed its notes in seconds there, so a Session
    MPE clip drifted from the beat at any tempo but 60); a quantised or grooved MPE note takes
    its expression with it, its starting values still before its note-on; a note cut by a loop's
    start starts with the expression it had reached, the rest kept in place (Tracktion slid it
    all earlier by the cut); a muted note takes no channel; and a bend past 48 semitones is held
    at the end of the range rather than wrapping round. Tests: each of those in `CoreTests.cpp`;
    an MPE clip from its start and from partway through two held notes, the same to the bit as
    Tracktion, and one played in beats landing where it does in seconds at 93 BPM
    (`EngineTests.cpp`). Along the way: the engine now treats numbers too small to be normal as 0
    while it processes a block and on its workers (`NoDenormals.h`), so a sound dying away gets
    to silence rather than to a crawl of tiny numbers that are slow to work with; until now only
    exports did. The MPE song, whose notes end early, was the first to show it: its tail had five
    such numbers where Tracktion's had 0. Flushed, a sample can come out as -0 where Tracktion's
    is 0 (which depends on whether it was summed into silence or copied), so the comparisons now
    take samples as the same when their values are, as they are in any file and to the ear. The
    MPE songs are read from the engine's own copy of the song, as in the app; the same song read
    by Tracktion and played on the engine's players is checked too.
    15a-13 is done: an audio clip with "Follow tempo" switched off plays on the engine wherever
    it's played in beats: in the Session, and in the Arrangement once it's come from a slot.
    It plays its file at its own speed from wherever it starts (where it sits, or where it's
    launched), however the song's tempo goes, round its loop in the file's seconds; resampled
    plainly, not stretched, unless it plays at another speed with its pitch kept
    (`BeatAudio::Clip::followsTempo`). Tracktion gets the Session clip wrong: it times it from
    where the song started rather than where it was launched, and in the test it played nothing
    at all. So that case is checked against what it should play (the file, from its loop's start
    where it's launched, sample for sample, at the track's level, with the 10-sample declick it
    gets for starting partway into its file) rather than against Tracktion. Tests: launched a
    beat in at 90 BPM, the file plays sample for sample from there, and at twice its speed its
    beats come twice as often (`CoreTests.cpp`); in the Arrangement, looped, at another rate,
    the tempo changing, the same to the bit as Tracktion rendered and live; the Session clip
    live, what it should play to the bit (`EngineTests.cpp`).
    15a-14 is done: a song rendered while a track plays its Session clips renders on the engine.
    A render plays the song's Arrangement, the same every time, whatever's playing or about to
    in the Session as it renders; what's played in the Session is a performance, kept by
    recording it into the Arrangement. (Tracktion rendered whatever happened to be launched, so
    an export or a freeze came out differently depending on what was playing.) And a track in a
    submix folder that goes to another track, bounced on its own, renders on the engine as its
    own sound, as any track that goes to another is bounced. Tests: a track playing its Session
    clips, one launched and one about to, rendered, the same to the bit as its Arrangement
    rendered by Tracktion; the track in a submix bounced, the same to the bit as the same track
    on its own rendered by Tracktion (`EngineTests.cpp`).
    15a-15 is done: audio files with more than two channels play on the engine, heard in stereo
    (`FoldDown.h`). Tracktion played only a file's first two channels, so a 5.1 file lost its
    centre and surrounds. The engine folds every channel the clip plays into stereo by where the
    file says it goes: left and right as they are; the centre into both at -3 dB; each surround
    and height channel into its own side at -3 dB (one in the middle into both at -6 dB); the
    low-frequency channel left out, as the standard fold-down does. Ambisonic files are heard as
    by two cardioid microphones facing left and right. Channels that don't say where they go
    take turns, left then right. A clip set to play only some of a file's channels plays those,
    folded the same way when there are more than two. Tests: 5.1 read across the reader's pieces,
    one side on its own, a sound from the left in ambisonics, and channels that don't say
    (`CoreTests.cpp`); a 5.1 file in the Arrangement and played in beats, looped, the same to the
    bit as a stereo file folded down by the test and played by Tracktion (`EngineTests.cpp`).
    15a-16 is done: a clip edited inside a plug-in (ARA) in a project from another app plays as
    recorded once the project opens, with a note for the musician; Elsewhere doesn't host those
    edits. With that, 15a is done: every song the app can make, or open, plays and renders on
    the engine. The adapter's remaining refusals are guards for edits made some other way
    (tests build edits directly), each converted as a project opens, until 15h. Test: the
    imported project's clip edited inside a plug-in plays as recorded, its plug-in's state gone,
    noted, and the project plays on the engine (`EngineTests.cpp`).
    15b-1 is done: the engine moves the controls of Elsewhere's devices by their automation
    itself (`Automation.h`), where Tracktion's parameters did. A control's points (in seconds
    or beats) are read at the start of each block, or each piece of one for a device whose
    timing is fine, shaped as they always have been (straight, bent, or held at one end for
    part of the way; the shapes shared with tempo changes in `Bezier.h`), and kept within the
    control's range. The control takes that value in place of its own
    (`Parameter::setAutomated`). Automation edited as the song plays is handed to the audio
    thread without locks (`LiveAutomation`: the audio thread says which it's reading, and the
    main thread lets go of the old ones once they're not), picked up as Tracktion picked it up,
    shortly after; a control given automation it didn't have gets a new graph. Tracktion's
    side of each control follows its automation for the views. Where Tracktion was wrong it's
    fixed: a control with a single point played its own value, though it showed the point's;
    it now plays at the point's value. Still moved by Tracktion, for now: a control a modulator
    or macro moves (15b-2, below), every control while automation is being written, and the controls
    of the faders, sends and hosted plug-ins (15b-3, 15c). Tests: straight, bent and held
    curves, before the first point and after the last, a single point, a jump read forward and
    back, a curve in beats, automation changed while it's read, and a control taking its
    automation's value (`CoreTests.cpp`); the existing curves on effects, the same to the bit
    as Tracktion rendered and live; a control held by a single point, the same to the bit as
    the control set to that value; automation changed as the song plays live, a point moved
    and one added partway through, the same to the bit as Tracktion (`EngineTests.cpp`).
    15b-2 is done: the engine plays the modulators (`Modulation.h`), where Tracktion's did. An
    LFO (every wave; in hertz or a length of the bar; running freely, following the song, or
    started again by a note) moves on once a block, before anything in the block plays
    (`Graph::beforeEachBlock`; a render moves it once for each whole block, though it plays a
    block cut where the tempo changes as two), and a note reaching it in the track's chain
    starts it again for whatever plays after it. An envelope follower follows the sound
    reaching it in the chain, with its gain, attack, hold and release. Each control a
    modulator moves is moved from where it's set (or automated) along its travel by each
    modulator's output scaled to its amount, bent and offset, and kept within its range; on a
    device whose sound is late, by the output as it was where that sound belongs, from the
    last three seconds of it (`ModulatorHistory`). A
    modulator's own controls are read from their automation where they have some. How far a
    modulator moves a control can change as the song plays and is heard straight away; each
    modulator carries on where it was when the song gets a new graph; the knobs and the LFO's
    display show what the engine plays (`LivePlayback::shownValue`, `shownModulator`). Where
    Tracktion was wrong it's fixed: the random waves were different every time the song
    played, so a render never matched what was heard; they're now the same every time from
    the same place. An envelope follower's filters were applied to the sound's level rather
    than the sound, so a low-pass smoothed the level instead of having it follow the bass;
    each channel is now filtered before its level is taken. Still played by Tracktion, for
    now: a modulator moving a fader, a send or a hosted plug-in's control (15b-3, 15c-1), and the
    kinds the app can't make (step, random and breakpoint modulators, the MIDI tracker,
    macros), which only come in imported projects; any control one of those moves is moved by
    Tracktion as before. Tests: a control's travel straight and skewed, there and back; how
    far an output moves a control, bent, offset and both ways; a control kept within its
    range; an LFO in hertz, following the song, in lengths of the bar, started again by a note,
    its depth and offset both ways from the middle; random waves the same every time; a
    modulator's output a moment ago, straight between blocks; an
    envelope follower rising and falling, its filter keeping out what it shouldn't hear
    (`CoreTests.cpp`); every wave and way of keeping time, on automated controls and not, at
    two tempos, from the start and from partway in, and the existing LFOs and envelope
    follower, the same to the bit as Tracktion rendered and live (live with the LFOs that run
    freely kept to the song's time instead: one running freely is wherever it has got to when
    play starts, which is never the same twice); how far a modulator moves a control changed
    as the song plays live, the same to the bit as Tracktion (`EngineTests.cpp`).

    15b-3 is done: the engine moves the faders and the sends by their automation and their
    modulators. A track's fader, the song's output fader and a clip's volume effect are played
    straight by the engine (`VolumeAndPanPlugin::getPlayedByEngine`), their volume and pan
    read from their curves, the knob's value or the value being written and moved by
    modulators, as a device's controls are; a send's level is read the same way once a block,
    for the place in the song its sound belongs, and glides to it. The knobs on the faders show
    what the engine plays. Still on Tracktion: a folder working as a VCA, whose level each
    fader under it reads from Tracktion's folder track as it plays, and the controls of hosted
    plug-ins (15c). Tests: a track's volume automated and its pan jumped about by a square
    LFO, a send's level automated with an LFO on top, a send moved by an LFO alone, and the
    song's output fader moved by an LFO, rendered and live, the same as Tracktion but for the
    sends gliding where Tracktion's jump (`EngineTests.cpp`).

    15c, plug-ins, goes in steps: 15c-1, the engine moves hosted plug-ins' controls; 15c-2,
    it plays their sound through `host::Plugin` directly (their MIDI, channels, dry and wet
    levels and where the song is), in place of Tracktion's plug-in; then the engine's own list
    of devices on a track with their parameters and state, the plug-in windows and the plug-in
    list, and Elsewhere's devices as plain processors.

    15c-1 is done: the engine moves a hosted plug-in's automated and modulated controls by
    their curves and its modulators, as it does Elsewhere's devices', handing the plug-in a
    new value only when it changes, as Tracktion did; the plug-in's sound still goes through
    Tracktion's plug-in for now (15c-2). Tracktion still moves all of a plug-in's controls
    while its dry or wet level is automated or modulated, or a modulator the engine doesn't
    play moves one of them. The knobs show where the plug-in has a control the engine moves.
    Tests: Surge XT Effects with one control on a curve, one moved by an LFO and one by both,
    at two tempos, the same to the bit as Tracktion rendered and live, in each format
    (CLAP, VST3, Audio Unit), and different when the engine leaves them where they're set
    (`EngineTests.cpp`).

    15c-2 is done: the engine plays a plug-in hosted by Elsewhere's own hosts straight through
    `host::Plugin` (`HostedSound` in `SongFromEdit.cpp`), where Tracktion's plug-in did: the
    notes it's given (a panic asked for, the notes still sounding let go at a jump, a note
    started twice passed on once), its channels made to fit (stereo going into a mono input
    is averaged, mono into a stereo one is doubled, and a mono output fills both sides), its
    dry and wet levels, where the
    song is, and the notes it makes, passed on. Tracktion's plug-in still brings it up and
    puts it away, and still plays one hosted by JUCE (`--juce-plugins`), one that takes MPE,
    and one whose dry or wet level is automated or modulated. Better than Tracktion: the audio
    thread never waits for the plug-in while it's being changed; the plug-in is silent for
    that block instead. Tests: Surge XT Effects after a device and on the song's output, with
    its controls moved, and with its dry and wet levels set, the same to the bit as Tracktion
    rendered and live, and Surge XT playing notes from the start and from partway in, as loud
    and in time with Tracktion's, in each format; and different when the engine's path is
    switched off (`EngineTests.cpp`).

    15c-3 is the engine owning hosted plug-ins, in two parts. 15c-3a moves how the engine plays
    one into a core without JUCE or Tracktion types; 15c-3b makes hosted plug-ins one of
    Elsewhere's own device types in place of Tracktion's (its loading, saved state, parameters
    and their ids kept as projects have them), so `te::ExternalPlugin` and JUCE's plug-in
    instance wrapper drop out of playing them. The windows and the plug-in list follow (15c-4,
    15c-5), then Elsewhere's devices as plain processors (15c-6).

    15c-3a is done: `engine/HostedDevice.h` plays a `host::Plugin` over the engine's blocks
    (its notes, channels, and dry and wet levels, as 15c-2 describes), plain C++ with no JUCE
    or Tracktion types; the adapter (`HostedSound`) only takes the plug-in's lock, finds it,
    and keeps its play head where the block is. One difference from Tracktion: on Intel Macs,
    Tracktion cleaned up very small values after a plug-in played when the processor flagged
    them; the engine plays every plug-in with them flushed to zero (`NoDenormals`), so there's
    nothing to clean. Tests: a stand-in plug-in in `CoreTests.cpp` (a panic, notes in time
    order and rounded to the nearest sample, a note started twice passed on once, what's
    sounding let go of at a jump playing and stopped, mono and stereo plug-ins on stereo and
    mono tracks, an instrument, the dry and wet levels, what it plays out, silence while it
    can't be played), and every hosted case in `EngineTests.cpp` still the same to the bit as
    Tracktion.

    15c-3b goes in three parts, since Tracktion keeps the song (and so its list of devices) until
    15f. 15c-3b-1, a hosted plug-in's saved form as a core; 15c-3b-2, Elsewhere's own device type
    for hosted plug-ins built on it and on `HostedDevice`, made for a project's `type="vst"`
    devices in place of Tracktion's, with Tracktion's kept behind the fallback; 15c-3b-3, the
    app's plug-in window, presets, device view, control surface and plug-in menu moved onto it.

    15c-3b-1 is done: `engine/HostedPluginState.h` is a hosted plug-in as a project keeps it, in
    plain C++: the text its state and changed values are kept as (`toBase64`, the byte count, a
    dot, then six bits a character, not RFC 4648), the hash and hex of its file and ids, how a
    project's device is found again in the plug-in list (its file and either id, its id and file,
    its older id, its file, its name in its file's format and with " (64 bit)" after it, its name
    in any format, then a file named after it, the first in the list's order each time), and its
    controls' ids and names (the parameter's number as its id, a name used again numbered, one
    with no name called "Unnamed" and its number). Tests: in `CoreTests.cpp`, each of those on
    known values; in `EngineTests.cpp`, against JUCE and Tracktion: every length of state up to
    300 bytes and odd text both ways, hashes of files with accents and other scripts, 2,000 ids
    in hex, 200 sets of changed values (read back cut short too), 400 projects' plug-ins found in
    a list of near misses (the same name in other formats, ids shared between files) the same as
    Tracktion finds them, and Surge XT's and Surge XT Effects' controls (774 and 13 or 14) with
    the same ids and names as Tracktion's in CLAP, VST3 and Audio Unit. One difference: a byte
    count that's negative reads as no bytes, where JUCE runs out of memory trying to make room
    for it.

    15c-3b-2 is done: `adapters/HostedPlugin.h` is Elsewhere's own device type for hosted
    plug-ins. It opens a project's `type="vst"` device by finding it in the plug-in list through
    15c-3b-1 and creating it through Elsewhere's own hosts, keeps the dry and wet levels and every
    control with Tracktion's ids, and saves exactly what Tracktion's type saves, so a project goes
    back and forth between the two unchanged. The engine plays it as one of its own devices,
    through `HostedDevice`, with its controls moved by automation and modulators on the engine's
    side. It was made in place of Tracktion's only when asked for until 15c-3b-3 moved the app
    onto it; `patches/tracktion_engine-vst-type-made-by-app.patch` lets the
    app make `type="vst"` devices. One difference: before a render Tracktion plays its hosted
    plug-ins silence until they're quiet, up to 20 seconds, which starts the render somewhere
    else for one whose controls leave it sounding from silence; the own type clears what was left
    sounding instead. Tests: in `EngineTests.cpp`, every hosted case played again with the own
    type, rendered and live, the same to the bit as Tracktion's type (instruments as loud and as
    timely), and for Surge XT and Surge XT Effects in each format the same controls, ids and
    values, the same saved attributes, each type opening what the other saved with its controls
    where Tracktion's has them and saving it again the same, and a missing plug-in kept as the
    project has it.

    15c-3b-3 is done: hosted plug-ins are made as Elsewhere's own type whenever the engine and
    Elsewhere's own hosts are on, with Tracktion's type behind `--tracktion-hosted-type` or
    `ELSEWHERE_TRACKTION_HOSTED_TYPE` until 15h. What the app asks of a hosted plug-in (whether
    it's loaded and why not, the plug-in list's entry, its state, a control as the plug-in has
    it, its editor) goes through `Hosted.h`, whichever type it is: the plug-in window, presets,
    the device view, closing windows when a track goes, and the host tests. The plug-in's editor
    is `HostedEditorView`, the native view taken out of the JUCE wrapper, which follows the
    plug-in's size and offers it the window's. A song the engine doesn't take yet plays it
    through Tracktion's playback, by the same code the engine plays it with. Tests: the CLAP,
    VST3 and Audio Unit host tests on the own type (it's made as the own type, loads, plays,
    follows automation, saves and reopens with its state the same, and its editor opens and
    runs in a window) and on Tracktion's with the fallback; in `EngineTests.cpp`, every own-type
    live case also played by Tracktion's playback, the same to the bit as Tracktion's type.

    15c-4 is done: devices' windows are Elsewhere's own (`PluginWindows.h`), no longer kept by
    Tracktion's window state. One window per device, opened where it was left (the project's
    `windowX` and `windowY`, as before), else beside the window in front, else a fifth of the
    way into the main display, placed by `engine/WindowPlacement.h` in plain C++. Better than
    Tracktion: a window always opens where it can be grabbed (one left on a display that's
    since gone, or off an edge, is brought back onto the nearest as little as it takes, where
    Tracktion worked out the displays and then didn't use them); moving a window is no longer a
    step to undo, and is written once it's settled rather than on saving; and a window closes
    as its device is taken off its track or goes, before any of the device goes. Tracktion
    opening a window itself (a clip effect's) opens Elsewhere's. Tests: in `CoreTests.cpp`,
    where windows open across one and two displays, brought back from above, below, beside and
    off every display, and positions read and written as projects have them; in the CLAP, VST3
    and Audio Unit host tests, Surge XT's window opened once however often it's asked for,
    moved and kept as `windowX` and `windowY` with nothing to undo, opened again there, brought
    back from where there's no display, and closed as its device is taken off its track and
    as it goes, on Elsewhere's type and Tracktion's.

    15c-5 is done: the plug-in list is Elsewhere's own. `engine/PluginList.h` is the list in
    plain C++: each plug-in found and what its scan said, the ones whose scan failed, what a
    scan needs to do (new and changed plug-ins scanned, the rest left, the failed skipped
    unless they're tried again, those no longer there taken out), and the add-device menu's
    grouping. It's kept in the app's settings in the form it has always had there, so the
    plug-ins already found carry over. `KnownPlugins.h` keeps it in the app; scanning
    (`PluginScanner.h`) goes through Elsewhere's own hosts in a helper for each plug-in, as
    before, now planned and recorded by the list; and the plug-in manager
    (`PluginManagerView.h`) is Elsewhere's own in place of JUCE's: the plug-ins found,
    searched and sorted, scanning for new and changed ones or all of them again, each
    format's folders (kept where they always were), taking one out, and the failed ones to try
    again or forget. Tracktion's list is kept the same until 15h, for its type of hosted
    plug-in. Better than JUCE: its list turned round every time it was opened (it puts each
    one it reads first), so when a project's plug-in could be more than one in the list,
    which it was found as could change from one launch to the next; Elsewhere's keeps its
    order. The menu sorts makers case aside and names as they're read ("Synth 2" before
    "Synth 10"). Tests: in `CoreTests.cpp`, adding, updating in place, removing, the failed,
    the saved form's attributes and their order, reading it leniently as it always was read,
    planning scans and the menu's order; in `EngineTests.cpp`, 300 plug-ins (other scripts,
    negative ids, odd times) each read by JUCE from what Elsewhere saved and by Elsewhere
    from what JUCE saved, the same element for element, and the order kept where JUCE's turns
    round; in the CLAP and VST3 host tests, a whole scan of a folder holding Surge XT Effects
    and a broken plug-in: what's found added and the broken one failed, nothing scanned again
    when nothing changed, all scanned again when asked, the list saved as it is, one no
    longer there taken out, and the failed one tried again.

    15c-6 is Elsewhere's devices as plain processors, in two parts. 15c-6a moves the last
    devices still made on Tracktion's interface onto the engine's; 15c-6b takes devices off
    `te::Plugin` altogether: a device is an `engine::Processor` with its own description,
    controls and settings, and one adapter shows any of them to Tracktion while it lasts.

    15c-6a is done: the Amp, Chorus, Filter, Phaser and Pitch make their sound through the
    engine's interface (`prepare`, `process`, `reset`), as every other device does, so the
    engine plays them directly rather than through Tracktion, and `playsOnEngine` and the
    devices' own `dspLock` are gone. Better than Tracktion: Pitch moving the notes played into
    it (`engine/NoteTranspose.h`) sends each note-off where its note went, so changing the
    amount while a note is held no longer leaves it sounding, and a note pushed off the
    keyboard is left out with its note-off, where it used to come round at the other end.
    Moving them over brought out a fault in 15b-2: while automation was being written, the
    engine read an LFO's automated controls (its rate, say) as they were set rather than as
    Tracktion moves them, which no test reached until the Filter's LFOs, the only ones with an
    automated rate, were played by the engine. Tracktion now moves a modulator's automated
    controls then, as it does a device's, and a new song checks the same with automation not
    being written, where the engine reads them itself. Tests: every device's fingerprint (`deviceFingerprints`, 700 blocks of odd sizes with
    controls moved, notes, stops and a new block size) the same as before for all twenty, the
    Pitch's only once its transpose is put back as Tracktion's; the transpose in
    `CoreTests.cpp`; the Pitch device through Tracktion's interface in `EngineTests.cpp`; and
    the songs with these devices, played by the engine and by Tracktion, the same to the bit.

    15c-6b is in four parts, each checked against every device's fingerprint and against
    Tracktion. 15c-6b-1: what a device is (its type, name, whether it's an instrument or a
    MIDI effect, whether it sounds with nothing coming in, rings on or takes a key) and, as
    it's set, its tail, latency and notes' names, as plain data the device gives, in place of a
    dozen of Tracktion's plug-in calls. 15c-6b-2: its settings and parts changed through a
    small host the device is given, rather than the edit and its state directly. 15c-6b-3: its
    controls its own, as the engine's parameters, with Tracktion's made to match them at the
    edge. 15c-6b-4: the device no longer a `te::Plugin`; one adapter shows any device to
    Tracktion, and the app finds a device through it.

    15c-6b-1 is done: `engine/DeviceProcessor.h` is a device as the engine plays it, a
    Processor that gives its `DeviceKind` (type, name, what it plays, whether it sounds with
    nothing coming in, rings on, or takes a key) and, as it's set, its tail, its latency (in
    seconds, a part of a sample for the synths) and a note's name. Each device gives those in
    place of its own overrides of Tracktion's plug-in calls, which `ElsewhereDevice` now
    answers, once, from them. Tests: every device's fingerprint the same as before; each
    device's kind the same as the list the menu and projects make it from, and as Tracktion is
    told (`EngineTests.cpp`).

    15c-6b-2 is done: a device changes its settings and parts, starts undo steps, finds the
    files it uses, finds the project's file and asks whether it's on a drum track through a
    `DeviceHost` it's given (`devices/DeviceHost.h`), in place of reaching into Tracktion's
    edit; whether a change can be undone is an `Undo`, not the edit's UndoManager handed
    round. While the song is Tracktion's edit the host is `EditDeviceHost`, which changes it
    through the engine's song as before. Tests: every device's fingerprint the same as before;
    the devices' settings changed every way against changing the tree directly, and undone and
    redone step by step the same; the host finding files where the project has them, the
    project's file, a drum track, and a change in its own undo step (`EngineTests.cpp`).

    15c-6b-3 is done: a device's controls are its own (`engine::Parameter`, made from its id,
    name, default, range and how a value reads), and Tracktion's parameters are made to match
    them at the edge (`engine/adapters/TracktionControls.h`), keeping each value in the
    device's state under its id as projects have it, with the control following it.
    Automation, the views, undo and collaboration still go through Tracktion's until the song
    is the engine's. Tests: every device's fingerprint the same as before; each of the 537
    controls with Tracktion's matching it (id, name, default, range, text), its value kept in
    the device's state, and the control following a change (`EngineTests.cpp`).

    15c-6b-4 is done: Elsewhere's devices are no longer Tracktion's plug-ins. `ElsewhereDevice`
    is a plain `engine::DeviceProcessor` with the tree it keeps its settings in, its host and its
    own controls. One adapter, `engine/adapters/DevicePlugin.h`, shows any of them to Tracktion:
    it makes the device (the registry gives each type's maker), answers Tracktion from the
    device's kind, plays it through `ProcessorPlugin`, gives it a host over the edit and makes
    Tracktion's parameters to match its controls. A device restores what it keeps beyond its
    controls in `restoreFrom` and writes it back in `saveState`. The app finds a device in one of
    Tracktion's plug-ins with `deviceOf<Type>` (or `findDevice<Type>` in a track's list) and
    reaches the plug-in from a device with `plugin()`, in place of casting one to the other.
    Tests: every device's fingerprint the same as before; every device found in its plug-in as
    its own type and leading back to it, by type in a track's list, and none in another plug-in
    (`EngineTests.cpp`); the device, routing and other suites through the adapter.

    15d is in six parts. Today a block goes from the device layer through JUCE's device
    manager (which measures the load and mixes every audio callback: Tracktion's, the
    browser's preview, Somewhere's monitor, the talk mic) into Tracktion's device manager (the
    overload mute, input channels and meters, MIDI clock) and its playback context (the play
    head, sync point and recording), whose graph the engine's plays inside. Each part moves
    one piece to the engine, keeping the rest on Tracktion and the comparisons with it:

    - 15d-1, the engine's outer callback and a pretend device. A pretend audio device on the
      device layer (`src/io`), running in real time on its own thread with a known input and
      its output kept, so tests play through the real path; and the engine's own callback
      between the device layer and everything else, which mixes every audio callback (JUCE's
      device manager, with Tracktion inside it, among them) and measures the load.
    - 15d-2, the transport behind `Playback`: play, stop, position, loop and punch, pre-roll
      and count-in, dragging and scrubbing, where it started, the sync point and the changes
      `Playback::Watch` hears, from `engine::Transport`, with Tracktion's transport told by
      the engine rather than the other way round.
    - 15d-3, inputs as the engine's, in three parts (Tracktion's input instances go on
      taking the device's sound and MIDI for recording, the meters and the clips muted while
      they're recorded over, until 15d-4):
      - 15d-3a, the input channels read by the engine's graph: the device's channels for each
        block handed to the engine, and each input's channels, with its gain, read into the
        tracks it feeds, in place of Tracktion's nodes for them.
      - 15d-3b, targets, arming and monitoring read from the song, and monitor mode, gain and
        adjustment as settings.
      - 15d-3c, each MIDI input played by the engine into the tracks it feeds.
    - 15d-4, recording started, stopped and put in by the engine: punch, mute and the latency
      adjustment worked out by the engine, files named and opened, audio clips put in through
      the song, and what's recorded told to the app by the engine. In five parts, each merged
      on its own with Tracktion's way kept behind `--tracktion-engine`:
      - 15d-4a, inputs' settings (monitoring, gain, adjustment, trigger, merge mode) kept by
        the engine, and changed by the app through it;
      - 15d-4b, each take's plan (punch, mute, where it's kept, the adjustment and latency,
        when it stops) worked out by the engine, and what's recorded over muted as it says;
      - 15d-4c, recorded files named (4c-1) and opened and written (4c-2) by the engine, the
        same names as now, apart from where they were wrong;
      - 15d-4d, audio recording started, stopped and put in the song by the engine, from the
        inputs it reads, into tracks and slots, with Tracktion's input instances no longer
        recording:
        what's recorded read from the engine's own reading of the inputs (4d-1); takes stopped
        by the engine, at the punch out or where playing stops (4d-2); recorded clips put in
        the song, and told to the app, by the engine (4d-3); recording started by the engine
        for the inputs armed, into tracks and slots, Tracktion's input instances no longer
        recording (4d-4);
      - 15d-4e, MIDI recording (quantised takes too) and capture by the engine, and
        what's recorded told to the app by the engine alone.
    - 15d-5, Session slots and scenes as the engine's, in two parts:
      - 15d-5a, launching through the engine: clips launched and stopped, scenes, back to the
        Arrangement and what's playing or queued, all on the engine's own handles, timed from
        the engine's tempo map;
      - 15d-5b, recording into a slot by the engine, without moving an input's target: the
        take, placed by the engine (MIDI's too), rounded to whole bars and launched.
    - 15d-6, Tracktion's playback context out of the live path: the engine's graph played
      straight from the outer callback, with the overload mute, the outputs' channels, other
      outputs, the click, MIDI clock and MIDI out, and the last of the app's direct uses of
      Tracktion's transport and device manager gone; and the change to an input's settings
      rebuilding the engine's graph alone (moved here from 15d-4d: until then the engine's
      graph is built as Tracktion builds its own, which is where it learns the inputs).
      In parts:
      - 15d-6a, the song's beat clock the engine's: where each block starts and ends in the
        song, and the count of beats since it started playing, which launches, the Session and
        MIDI out go by;
      - 15d-6b, the whole block played by the engine in place of Tracktion's graph (the song,
        the master levels, the click, the main output's channels, and what the song sends to
        other outputs, audio and MIDI), wherever the graph has nothing else in it;
      - 15d-6c, the song played through a device by the engine's own guest of its callback, in
        place of JUCE's device manager: the inputs read by the engine straight from the device,
        and the engine's rule for a block that runs late;
      - 15d-6d, an input's settings rebuilding the engine's graph alone, and the app's last
        direct uses of Tracktion's transport and device manager gone.
    - 15d-7, an MPE controller recorded with each note's expression kept (moved here from
      15d-4e). Until now a recording puts every note on one channel, as Tracktion did, unless
      it records to note expression, which the app never asks for; keeping what each note
      played is something new for musicians rather than a move off Tracktion, so it comes
      once the engine runs the live path itself.

    15d-1 is done. `engine/LiveCallback.h` is the engine's own callback from an audio device:
    everything that plays through the device goes through it, as its guests (the song's
    playing, which is JUCE's device manager with Tracktion inside it, and the app's preview,
    Somewhere's monitor and the talk mic), each told when the device starts and stops, given
    the device's inputs and added together into its outputs, coming and going while it runs;
    and it measures the load, which the transport bar and the control surfaces show. The
    device layer's devices (`io/adapters/DeviceLayer.cpp`) hand their blocks to it, one for
    each device. `io/PretendAudio.h` is a pretend audio device on the device layer, for
    tests: it runs in real time on its own thread, its inputs made up by a function and its
    outputs kept. Tests: the callback's guests, mixing, longer blocks, guests coming and going
    on another thread, and the load (`CoreTests.cpp`, under the address and undefined-behaviour
    sanitizers); a song played live through the pretend device, the whole of the real path,
    the same to the bit as through Tracktion's hosted interface, on the engine and on
    Tracktion; and something else added and taken away while the device runs, heard added to
    the rest and told it's starting and stopping, with the load measured (`EngineTests.cpp`).

    15d-2 is done. `engine/SongTransport.h` is a song's transport as the app works it, and
    `Playback` is now in front of it: playing, stopping, recording, where the play head is,
    and the rules that go with them (recording runs up to a punch-in from a pre-roll of bars
    or from the play head, or starts at the top of the loop; playing in a loop starts at its
    top; stop when stopped goes back to the start; where playing last started; where
    recording actually begins, for the countdown, kept for each song rather than one for
    the whole app). It tells whoever watches it when the song starts, stops, records or
    jumps. What it tells to play the song is still Tracktion's transport, through
    `engine/adapters/EditTransport.cpp`, which keeps one for each song for as long as the
    song is; when Tracktion's starts or stops on its own (the song reaching its end) it
    catches up. The control surfaces' play, record, stop and marker buttons go through it too, so
    their record button runs up to a punch-in or from the loop's top as the app's does. The sync
    point, the count-in and scrubbing still come from Tracktion's playback context, and go
    with it in 15d-6. Tests: the
    rules against a pretend player (`CoreTests.cpp`, under the sanitizers); and against
    Tracktion's own transport through the pretend device, where playing and recording start
    and whether it's playing and recording, the same in every case, and catching up when
    Tracktion's starts and stops on its own (`EngineTests.cpp`).

    15d-3a is done. `engine/LiveInputs.h` is the audio device's inputs as the engine reads them
    live: Tracktion's device manager hands it the device's input channels for each block (a
    small patch, `patches/tracktion_engine-host-reads-inputs.patch`, until the engine's own
    callback takes them in 15d-6), and it keeps a copy, as a device may hand its inputs over
    in the buffers its outputs go in, which are cleared before the song plays into them (as
    Tracktion's hosted interface does). Each of a track's inputs from the device is read by the
    engine's graph, its channels at its gain, a track with more channels than it has hearing
    its last one again, in place of Tracktion's node for it; a song played a block in pieces
    (round a loop) reads each piece on from where the last left off. Tracktion's node threw
    away the block it was handed when it hadn't played for a while, which it never has when
    playing starts, so the first moment of a monitored input was lost every time; the engine
    hears it. Tests: reading, gain, channels, pieces, and a device that hands its inputs over
    in its output buffers (`CoreTests.cpp`, under the sanitizers); every live input case the
    same to the bit as Tracktion's, from the second block of input (`EngineTests.cpp`); and an
    input monitored through the device layer and the pretend device, the whole real path,
    heard every block in order and at its gain (`EngineTests.cpp`).

    15d-3b is done. `engine/InputRouting.h` reads where the song's inputs go from the song (each
    INPUTDEVICE's destinations, found by the input's id or, for songs saved before inputs had
    ids, its name, and whether each is armed), and an input's settings (how it's monitored,
    its gain, how far its recordings are moved to line up, whether it's switched on) as their
    own, apart from the song. Whether a track hears one of the device's inputs is the engine's
    to say from those: the track takes input, the input's on and goes to it, and it's
    monitored always or, automatically, while it's armed there. The settings are still kept
    where Tracktion keeps them (by input, in the app's settings) and read from there, and a
    change to them or to where an input goes still has Tracktion build a new graph, which the
    engine's is built with; both go to the engine with Tracktion's input instances in 15d-4.
    Tests: finding inputs, where they go, arming and being heard in every mode
    (`CoreTests.cpp`, under the sanitizers); every live input case still the same to the bit as
    Tracktion's; and an input through the device layer and the pretend device heard, or not,
    in each mode, armed and not (`EngineTests.cpp`).

    15d-3c is done. A MIDI input playing live into a track is in two halves
    (`engine/adapters/LiveMidiInputNode.cpp`): a receiver in Tracktion's graph, which takes the
    messages Tracktion's input hands its listeners (Tracktion's input instances take them first,
    for recording, until 15d-4) and keeps up with the input's settings; and a player in the
    engine's graph, which plays them into the track at the engine's own time for the block,
    in place of Tracktion's node and the slot it was handed over in. The song keeps each
    input's state from one graph to the next, so a new graph carries on with what's waiting and
    what's been overdubbed. Whether a track hears a MIDI input is the engine's to say, from the
    song and the input's settings, as for the device's audio inputs. Tracktion's hosted MIDI
    inputs (a plug-in host's) and other tracks played into a track keep the way they're played
    now. Tests: every live input case still the same to the bit as Tracktion's, and the
    virtual MIDI input's (as the phone's) played by the engine's own player (`EngineTests.cpp`).

    15d-4a is done. Every input's settings are the engine's (`engine/InputRouting.h`'s
    `inputs::Store`, adapter `engine/adapters/InputSettings.cpp`): each starts from what was
    saved for it, and the app, the control surfaces and the tests change them through the
    engine, which writes each change on to Tracktion's input too, as that saves them and records
    until 15d-4d. What plays an input reads its settings from the engine: the gain on the audio
    thread, from the store's entry for it, and the monitoring and adjustment when the graph's
    built. Whether an input's on is still Tracktion's to say, as devices come and go. Tests: the
    store (`CoreTests.cpp`, under the sanitizers); settings changed through the engine read
    back from it and from Tracktion's input, an input's gain heard as the engine has it, and
    every live input case still the same to the bit as Tracktion's (`EngineTests.cpp`).

    15d-4b is done. Each recording's plan is the engine's (`engine/TakePlan.h`): what part of the
    song it keeps (from where it starts, or the loop's start, or just before a punch in, to the
    punch out or the song's end), and for each take, what's muted under it, what it keeps of
    what comes in, how far that's moved to line up (the input's adjustment, the device's, and
    the song's latency for an input from the audio device), and whether it waits for a trigger.
    Tracktion asks the engine for them (`patches/tracktion_engine-host-plans-punch.patch`, and
    `hostPlansTake` in `tracktion_engine-host-records.patch`) and records with them. Its own
    are still worked out, to compare: any difference is noted, and they're what it records with
    on its fallback. The plan keeps Tracktion's rules for now (half a second's run-up to a
    punch, 0.8 s kept past its out); what to do better there comes with the engine starting
    and stopping takes itself in 15d-4d. Tests: the plan in each case (`CoreTests.cpp`, under
    the sanitizers); every take in the live recording cases and the record suite planned the
    same as Tracktion's (`EngineTests.cpp`, `RecordTests.cpp`).

    15d-4c-1 is done. What a recording's file is called is the engine's
    (`engine/RecordingNames.h`): the input's pattern with the song's folder, the song's and
    track's names, the date and time and the take's number put in, the first number with no
    file yet. Tracktion hands over its own choice (`hostNamesRecording` in
    `tracktion_engine-host-records.patch`) and records to the engine's. Two things are better:
    only the names put in (and the pattern's own text) lose the characters a file's name can't
    have, where Tracktion took them out of the whole path, so a song in a folder named with a
    `#` or a comma recorded somewhere that didn't exist; and a track's name loses slashes, which
    made a folder of their own. Tests: names in each case (`CoreTests.cpp`, under the
    sanitizers); every take in the live recording cases and the record suite named as Tracktion
    names it, where its name was right, and the two cases it got wrong done right
    (`EngineTests.cpp`, `RecordTests.cpp`).

    15d-4c-2 is done. Takes are written by the engine's own WAV file (`engine/WavFile.h`):
    16- or 24-bit, or 32-bit floating point, with the broadcast extension saying where in the
    song it starts, which speakers a layout's channels are, a header with room to become RF64
    past 4 GB, brought up to date every six seconds so a recording cut off is still a file, and
    samples rounded as they always were. So are the files a loop recording's passes are cut
    into, written as the recording was. Tracktion opens its writer and the engine takes its
    place (Tracktion's is closed; what it was opened with is handed over in
    `tracktion_engine-host-records.patch`); other formats keep Tracktion's writer. Two things
    are different: the extension names Elsewhere as what wrote it, and there's no sampler chunk,
    which Tracktion's writer put in every take, saying for no reason that it was a sample of
    middle C. Tests: rounding, the extension, padding, a file that can't be opened
    (`CoreTests.cpp`, under the sanitizers); takes in each format, odd lengths and past a header
    update, written byte for byte as Tracktion's writer writes them, without its sampler chunk;
    every live recording case's files the same byte for byte, but for who wrote them and when
    (`EngineTests.cpp`); every take in the record suite written by the engine
    (`RecordTests.cpp`).

    15d-4d-1 is done. What a take records is read from the engine's own reading of the inputs
    (`engine/LiveInputs.h`, the same as it plays them from): Tracktion's input still says when a
    block belongs to a take and where it is in the song, and the take reads that block's
    channels, with the gain the engine has for the input, itself
    (`addBlockFromHost` in `tracktion_engine-host-records.patch`). Tests: every live recording
    case's takes read from the engine's reading, and their files the same byte for byte as
    before (`EngineTests.cpp`); every take in the record suite too (`RecordTests.cpp`).

    15d-4d-2 is done. A take knows when it's complete: once it's been handed the block reaching
    where it records to (`Recorder::Take::isComplete`). Recording stopped while playing on no
    longer stops the engine's takes at once: each records on until it has what was played up to
    the stop, and its clip is put in then (`letHostTakesFinish` in
    `tracktion_engine-host-stops-takes.patch`; the polling that waits for it is in
    `tracktion_engine-host-records.patch`). Only recording stopped while the song plays on works
    this way: stopping the song stops its takes at once, as before, since no more blocks will
    come (the transport says whether it plays on). A take whose playing stops first is finished
    then.
    This is a fix as well as a move: Tracktion stopped such a take straight away, so the
    input's delay and the block on the way were lost from its end, and its clip ended that
    much early (1472 samples with a 20 ms delay at 48 kHz in the test). The engine's clip ends
    where recording stopped. Its file may run on to the end of the block it stopped in, as
    files always have at a punch-out, so that files stay the same byte for byte. Stopping
    recording by stopping playback, and punching out, were right already and are unchanged.
    Tests: a take's completeness, and completeness after it's stopped partway (`CoreTests.cpp`);
    recording stopped while playing on, on both engines, with the engine's take stopped once it
    said it was complete (`EngineTests.cpp`).

    15d-4d-3 is done. The engine puts each audio take it lays out into the song itself, through
    its own edits (`edits::deleteRegion` and `edits::insertWaveClip`), and tells the app
    (`Recording::watchFinished`, which `Playback::Watch` now listens to). Tracktion's input
    tells its listeners nothing more of those takes (`hostPutsInTake` in
    `tracktion_engine-host-records.patch`); the engine passes on Tracktion's telling of the
    rest, MIDI's, until 15d-4e. Where it could do better, it does:
    - **Clip names.** A recorded clip is named after its track, "Recording" and the first free
      number (`recordingNames::clipName`). The names on the track's Session slots count too, so
      a recording no longer takes the name of a clip in a slot.
    - **Start times.** Where each take's file starts in the song is written by walking the
      file's chunks to its broadcast extension (`WavFile::setTimeReference`). Tracktion took the
      last place the four letters "bext" turned up in the file's first 2 KB, which a
      description, or the sound itself, could put there; it then wrote eight bytes over
      whatever was there.
    - **Messages.** When nothing's kept, the app is told why in plain words: the input never
      got as loud as its trigger level, playing stopped before the punch-in, or the recording
      was too short.

    Tests: start times set and nothing else changed, even with "bext" in the description, and
    files without the extension left alone; clip names (`CoreTests.cpp`). Every live recording
    case's audio takes put in by the engine, with the same clips as before, and the app told of
    the same recordings with the same clips; a clip named past one in a Session slot
    (`EngineTests.cpp`).

    15d-4d-4 is done. With the engine on, an audio input's recordings are the engine's: each
    of Tracktion's input instances hands everything about recording to the engine
    (`EngineInputRecording` in `Recording.cpp`, through `hostRecordsInput` in
    `tracktion_engine-host-records.patch`). That covers getting takes ready for the inputs
    armed, into tracks and clip slots (each file named and opened, its plan worked out),
    starting them, and keeping them as blocks come in. It covers stopping them, at once or
    once they've all they'll keep, and putting their clips in. It also covers what's asked of
    an input while it records: whether it's recording, its file, and whether its track's
    clips are silent under it. Tracktion's instance keeps no recordings of its own, so the
    parts of the patch that fed, finished and placed Tracktion's takes for the engine are
    gone, about 240 lines of it. What's left is the naming and planning Tracktion's fallback
    still compares with the engine's, and the hand-over. Tracktion's input still hands over
    each block that comes in while playing, with where it is in the song, until the engine's
    own callback takes over (15d-6). Tests: every live recording case, recording stopped
    while playing on, and the record suite, all on the engine's own recording; the tests now
    set an input's merge mode through the engine's settings, as the app does, rather than on
    Tracktion's device.

    15d-4e is done. With the engine on, a MIDI input's recordings are the engine's too: each of
    Tracktion's MIDI input instances hands everything about recording to the engine
    (`EngineMidiRecording` in `Recording.cpp`, through `hostRecordsMidiInput` in
    `tracktion_engine-host-records.patch`). The engine keeps each take of what's played,
    moves it by the input's adjustment (from the engine's settings) less what the graph
    delays, lays it out, puts its clips in, lets what's playing the input go of it and
    tells the app. What's asked of a MIDI input while it records (whether it is, the notes
    drawn as they come, where it punched in, whether its track's clips are silent under it)
    is answered by the engine. Takes the engine records, audio and MIDI, count as recording
    for the click that plays only while recording, as Tracktion's did. A quantised input's
    takes are quantised by the engine as they're put in (`quantiseRecorded` in
    `engine/MidiRecorder.h`), rather than left to Tracktion: each note starts on the nearest
    grid line, a tie going later as clips quantise when they play, and its end is rounded up
    or keeps the length played. Where Tracktion moved a note whose end would land on its
    start by a 512th of a beat taken as seconds and from the wrong place, the engine ends it
    on the next grid line after its start. The hooks that had Tracktion keep and lay out
    takes for the engine are gone from the patch. Recordings into clip slots, and to note
    expression, are still placed by Tracktion: slots go with 15d-5, and note expression,
    which the app never asks for, with 15d-7. Tests: quantising recordings, all the way and
    part of the way, ends and lengths, a note that would be lost, and what's left alone
    (`CoreTests.cpp`, under the sanitizers); every live MIDI recording case on the engine's
    own recording, and a recording quantised to 16ths, the same notes and sound as
    Tracktion's (`EngineTests.cpp`).

    15d-5a is done. The app launches Session clips through the engine
    (`engine/adapters/Launching.h`): launching a clip (stopping the track's others and
    starting the song if it's stopped), stopping one, a track or all of them, a scene, going
    back to the Arrangement, and whether a clip's playing or queued and how far it's got, for
    the Session view, the clip's detail and the shared launching of a live session. While the
    engine's on, these act on its own handles (`engine::Launcher::LaunchHandle`), not
    Tracktion's: Tracktion's handle for a clip is only where the engine's is kept, until the
    clips are the engine's. Where a launch lands is the engine's to work out too: the next
    launch point of the clip's quantisation, or the song's, from the engine's tempo map
    (`Launcher::nextLaunchBeat`), going round the loop if it loops. Tests: clips launched and
    stopped as the app does, one on the song's half bars and one on its own quarter-note
    triplets, then a scene, each landing where Tracktion would have it, through the engine's
    handles on the engine and Tracktion's on Tracktion, and the same to the bit as Tracktion's
    (`EngineTests.cpp`).

    15d-5b is done. With the engine on, recording into a Session clip slot is the engine's
    (`recordIntoSlot` and `stopSlotRecording` in `engine/adapters/Recording.h`), and the
    input's target and arming are left as they are. Before, the app moved the input off its
    track onto the slot, disarming the track, and moved it back after. Now the engine asks the
    track's input for a take into the slot itself, and while it records, recording the song
    leaves that input's track to the slot, so it isn't recorded twice. The song still goes into
    record as it did (from the top of the bar if it's stopped), so Session launches and
    automation are written into the Arrangement as they're played. Stopping puts the take in
    the slot, MIDI's now placed by the engine too, named after the track's clips in its slots
    as well as its Arrangement. It loops in whole bars, by the time signature where it began
    (`Launcher::slotLoopBeats`), and is launched. An audio take is given its length in beats at
    the tempo it was recorded against, so it follows the tempo and loops in beats. Before, a
    new recording's file had no beats, so its loop came out empty: an audio take into a slot
    never looped. Tests: the loop's length in bars (`CoreTests.cpp`); and through the pretend
    interface in real time, an audio input and then a virtual MIDI input, each armed on its
    track, recorded into a slot. The take is the engine's and lands in the slot with what was
    played, looping in whole bars and launched. The input stays the track's and armed, and the
    track records nothing (`EngineTests.cpp`).

    15d-6a is done. With the engine on, each song's beat clock is the engine's
    (`engine/BeatClock.h`). Each piece of a block played moves it on, from where the engine's
    play head puts the song and the engine's tempo map. It says where the block started and
    ended in time and beats, and counts the beats since the song started playing, on through
    jumps and round loops and standing still while stopped. Launch quantisation, the Session
    clips and MIDI clock all go by that count. Tracktion still works its own out each block, but
    the engine's is the one kept (`tracktion_engine-host-tells-time.patch`, which hands each
    piece to a clock the host makes). When the engine takes over a song already playing, its
    clock carries on from Tracktion's count, so nothing queued jumps. Tests: the clock through
    blocks, a jump, a stop and a speeding-up tempo map (`CoreTests.cpp`); and every live case
    through the pretend interface, where the engine's clock keeps every block and its count
    matches Tracktion's to a millionth of a beat, block by block. With the engine off,
    Tracktion keeps its own (`EngineTests.cpp`).

    15d-6b is done. With the engine on, the engine plays a song's whole block itself, in place of
    Tracktion's graph (`tracktion_engine-hosted-blocks.patch`, which offers each block to a
    player the host makes before the graph plays it). It splits the block round the end of the
    loop and at tempo changes, as Tracktion does, and keeps the song's clock with each piece.
    The song plays into the main output's channels. The master levels are measured. The click is
    played after them, late by the song's latency so it's heard with it. What the song sends to
    another audio output goes into that output's channels, lined up with the main output as
    Tracktion's graph lines them up; what it sends to a MIDI output is handed to that output as
    it's played, as Tracktion hands it over. The audible time the views show is kept up. A MIDI input's settings are now read by the engine's half of it each
    block, rather than by its receiver in Tracktion's graph. The engine plays the whole block
    when the graph last built for the song has nothing else in it: no input Tracktion plays, no
    MIDI clock or timecode, no master fade, rack or insert, and the click, if it's anywhere, on
    the main output. The app never sets a master fade, MIDI clock or timecode, so those are left
    to Tracktion's graph rather than built again. Otherwise Tracktion's graph plays the block, with the song
    in it, carrying on from the same song. A test rig's own MIDI input is the only one Tracktion
    still plays; the app's MIDI inputs are the engine's. Tests: every live case through the
    pretend interface plays the same to the bit as before, and the engine plays every block whole
    except where the rig's MIDI input keeps the graph. Tracks sent to another audio output, and
    to a MIDI output, are played whole by the engine, each output the same to the bit as
    Tracktion's and the MIDI at the same samples. As it plays, a song's master levels move.
    With the engine off, Tracktion plays its own blocks (`EngineTests.cpp`).

    15d-6c is done. On the device layer, with the engine on, the song is played through the
    device by the engine's own guest of its callback (`EngineSongGuest` in
    `engine/adapters/LivePlayback.cpp`), in place of JUCE's device manager. The device layer asks
    the engine for it (`DeviceLayer::setSongGuestMaker`). The guest hands each block to
    Tracktion's device manager itself (`tracktion_engine-hosted-callback.patch` exposes its
    callback), in pieces no longer than the device's own blocks. For each piece it sets the
    engine's reading of the inputs straight from the device, rather than having Tracktion's
    device manager pass them on. A block that runs late is the engine's call too. Before,
    Tracktion muted a block whenever JUCE's measure of the load went over 98%, smoothed over
    blocks. Now the next block goes silent when the one before took longer than it lasts, so the
    device catches up. While recording, every block is played whatever it takes, so nothing's
    lost (`LivePlayback::muteWhenLate`, set by `Playback` as recording starts and stops). With the
    engine off, JUCE's device manager plays the song as before. Tests: a song through the pretend
    device on the device layer, played by the engine's guest and the same to the bit as through
    Tracktion's hosted interface (and by JUCE's device manager with the engine off). Blocks on
    time are all played. Blocks made to run late each have the next go silent, and none do while
    every sample's kept. Inputs through the device layer are heard every block, in order, at
    their gain, monitored as set. A recording stopped while playing on is kept to where it
    stopped (`EngineTests.cpp`).

    15d-6d is done. As an input's monitoring changes, the engine builds each song's graph anew
    with the inputs now heard (`rebuildInputsAlone` in `engine/adapters/LivePlayback.cpp`).
    Before, Tracktion restarted every song's transport and built every graph again, which broke
    off what was playing. `tracktion_engine-hosted-monitoring.patch` asks the engine first, and
    Tracktion restarts the transports only if the engine can't do it itself. It can't when a
    song isn't the engine's, or when one of its inputs is a node Tracktion made. It also can't
    when the MIDI inputs a track plays would change, since each MIDI input's receiver is still
    in Tracktion's graph. An input's gain was already read as it plays, and its other settings
    only matter for recording. Arming and disarming an input for a track rebuilds the
    engine's graph the same way, since it decides whether an input monitored automatically is
    heard. Tracktion builds a new graph as an input's armed but not as one's disarmed, so an
    input monitored automatically went on being heard after its track was disarmed, until
    something else rebuilt the graph. The app's last direct uses of Tracktion's device manager are
    gone: it asks the engine instead (`engine/adapters/AudioDevices.h`). That covers the
    device's rate, block size and latency, how often it's run late, the load, the inputs and
    outputs, a virtual MIDI input, other callbacks to play beside the song, the late-block
    rule, and JUCE's device manager for choosing the device. The transport was already reached
    only through `Playback`. Tests: an input's monitoring switched on and off as the song plays
    through the pretend device. It's heard from when it's switched on to when it's switched
    off. The engine builds its graph anew each time, and Tracktion builds none
    (`EngineTests.cpp`).

    15d-7 is done. A recording from an MPE controller keeps each note's expression. Before, the
    engine (and Tracktion before it) moved every message of a take onto one channel. Each note's
    pitch bend, pressure and timbre on its own channel ran together into the clip's controllers
    then, and played back as one bend for every note. Now a take played with expression of each
    note's own is kept as an MPE clip (`song::playedWithExpression` and
    `song::importRecordedWithExpression` in `engine/RecordedMidi.cpp`). That's a take with notes
    on two or more member channels and none on channel 1, where some member channel's bend,
    pressure or timbre moves while a note's held. Each note keeps what it started with, how it
    changed while held (timed in beats from its start) and how fast it was let go of. A bend's
    kept over 48 semitones, as such notes are played, so every wheel position plays back as it
    was played. What came on channel 1, such as the sustain pedal, stays the clip's, played on
    channel 1. Merging into a clip or adding a take does the same, and the clip becomes MPE.
    A keyboard played on one channel, or an input given a channel of its own, records as before.
    The format is the song's own for note expression, so Tracktion's engine plays these clips
    too. Tests: what counts as played with expression; a performance recorded and played back
    byte for byte as it was played; all 16,384 wheel positions played back as they were played
    (`CoreTests.cpp`, under the sanitizers); and an MPE performance on a virtual input armed on
    a track, recorded through the pretend interface in real time, kept with each note's
    expression, beside a keyboard on one channel recorded as before (`EngineTests.cpp`).

    15e-1 is done: renders are planned by the engine. What a render's asked to make is the
    engine's (`RenderPlan::Spec` in `engine/RenderPlan.h`): its tracks, what's kept playing
    muted to feed them, its time and tail, the file's format, rate, depth and channels,
    normalising and tags, and formats by name, with their extensions. A spec is checked
    against the song and planned there (`RenderPlan::check`, `RenderPlan::plan`), from what the
    song holds as far as a render needs it (a `RenderPlan::Scene`, read from the song by
    `adapters/RenderPlanning.cpp`): what a stem needs played to sound as it does (what keys
    its devices, what sends to its returns, a rack's other instances, and in turn what those
    need), how far a tail may run (up to ten seconds, not into the next clip, not past a clip
    that plays on), and how wide the file is. The export and mastering views ask for renders
    this way; the queue still carries Tracktion's render parameters, made from the engine's
    plan, for the renders it leaves to Tracktion (15e-2). One thing's fixed: a tail wrapped
    round to the start counted only the devices on the tracks named, so a folder's tracks'
    and the song's own chain's tails were cut short; now it counts every device it plays
    through. A render that's refused says why in words a musician can act on ("FLAC can't be
    written in 32-bit, only in 16 or 24-bit"). Tests: the planning, stems, tails and checks
    under the sanitizers (`CoreTests.cpp`); and 36 renders on a song with folders, a submix, a
    keyed compressor, sends and returns and a rack on two tracks, planned as Tracktion plans
    them field by field, 10 refused as Tracktion refuses them, and the wrapped tail as it
    should be (`EngineTests.cpp`).

    15e-2a is done: the engine writes every kind of render file. A render in real time, one
    with its silence trimmed, normalised by RMS, with its tail wrapped round to the start, in
    mono, or wider than stereo (5.1, 7.1, or as wide as the outputs the song plays to) is
    played by the engine now, not handed to Tracktion. A file wider than stereo has the song's
    left and right where its layout puts them and silence in the rest. Trimming, normalising
    and wrapping are done in one pass over the float file the render's written to first,
    measuring the loudness of what's kept. In real time, each block's written no sooner than
    it would have played, timed from the start rather than block by block, so it doesn't
    drift; hosted plug-ins are left working in real time for it. Two things are fixed:
    trimming the silence dropped the last sample of sound, and now keeps it; and a mono file
    was the left channel alone, losing whatever was panned right (and its tail stopped once
    the left had gone quiet), and is now the two sides averaged, as long as the stereo file.
    Test: a song with a track panned left and one right with a reverb, rendered by the engine
    and by Tracktion in each of these ways: 5.1, 7.1, as wide as the outputs, normalised by
    RMS, a wrapped tail (and one normalised by loudness), in real time (taking as long as it
    plays) and stereo, the same to the bit; silence trimmed, the same but for the last sample;
    mono, the stereo file's two sides averaged, where Tracktion's is its left
    (`EngineTests.cpp`).

    15e-2b is done: every render is played by the engine. A render of some clips only plays
    just those clips. One without devices plays the tracks' clips as they are, with no
    instruments, effects, faders or sends, so a part that's MIDI alone is silence the length
    asked for, where Tracktion refused it. A MIDI file is written by the engine
    (`MidiFile.h`): each track's clips are played over the time asked for, looped and at
    their levels, and what they send is written before any device, so an instrument or a MIDI
    effect on the track doesn't change the parts. It's a type 1 file at 960 ticks a quarter
    note, a first track with its name and the song's time signatures and tempos (a ramp as
    the steps it plays in), then a track for each part with anything in the time, named
    after its track; time's counted from where the render starts, and a note still held at
    its end is let go there. One with no notes in it writes nothing and says so. The track
    bounce and the command line's export ask the engine directly (`RenderQueue::renderNow`),
    planned as the export view's renders are, with the tracks rendered heard as they
    sound whatever else is soloed. The bounce now plays its tail out, so a reverb or
    an echo isn't cut off at the end of the song, and leaves out the song's own output
    devices, which Tracktion put in: the bounced track plays through them again, so they
    were heard twice. Test: core, a MIDI file read back byte by byte, with a tempo and time
    signature change, a ramp, controllers, system exclusive, a held note and a part with
    nothing in the time (`CoreTests.cpp`); app, some clips only, without devices and an
    audio clip alone without devices the same to the bit as Tracktion's, a render now (as
    the bounce is) the same to the bit and played by the engine, and a MIDI file with
    devices on and off holding the notes Tracktion's holds, a track for each part
    (`EngineTests.cpp`).

    15e-3 is done: a render's file is written by the engine. WAV and AIFF are the engine's
    own writers (`AudioWriter.h`); FLAC, Ogg Vorbis and MP3 are still encoded by JUCE's
    codecs, behind `FileWriting.h`, with a FLAC's samples rounded and dithered by the engine
    first and Ogg and MP3 given the float samples. Three things are fixed. Samples were
    rounded down to the step below (JUCE takes a float to 32 bits and drops the bits it
    doesn't need), so an undithered file sat half a step low; they're rounded to the nearest
    now. Tracktion's dither added half a step to make up for that, from the process-wide
    `rand()`, with noise shaping that made it louder than it needs to be; the engine's is plain
    triangular dither a step either side, with no offset, from a generator of its own for each
    channel, so the same render makes the same file. And a render that's normalised, trimmed
    or wrapped was dithered twice, into its float file and again into the file asked for; it's
    dithered once now, as the file asked for is written (the float file is a float WAV,
    undithered). The loudness is measured by the engine (`Loudness.h`): BS.1770-4 and EBU
    R128 with every block kept, so the gates are exact rather than to the nearest 0.1 LU; the
    loudness range as EBU Tech 3342 has it; the true peak four times oversampled; and each
    channel counted by its speaker, the surrounds 1.41 and the LFE not at all (Tracktion took
    a quad file's rear channels as fronts). A WAV's broadcast chunk is version 2, with the
    file's loudness, range and true peak measured as it's written, and says it was made by
    Elsewhere on the day it was (Tracktion's said "tracktion" and no time). Its tags are in a
    LIST INFO chunk, the genre and track number under the keys most readers know (IGNR, ITRK).
    An AIFF has its title, artist and comment as NAME, AUTH and ANNO chunks, and can be 32-bit
    float (an AIFF-C), which Tracktion couldn't write. A WAV past 4 GB becomes RF64. Test:
    core, rounding and its range, the dither's noise and offset measured over 400,000
    samples, the same dither every time and different on each channel, a 16-bit, 8-bit, float
    5.1 WAV and a 24-bit and float AIFF read back byte by byte with their tags, and the
    loudness of EBU's test tones (-23 LUFS, a range of 10 LU, gating, surround weights, a true
    peak between samples) (`CoreTests.cpp`); app, a render normalised by loudness the same as
    Tracktion's but for a gain within 0.05 dB and at the loudness asked for by Tracktion's
    meter, one held under its true-peak ceiling, 16-bit files rounded to the nearest step
    where Tracktion's sat half a step low, dither with the noise of one triangular dither and
    the same file every time where Tracktion's double dither had five times the noise, AIFF
    and FLAC at 16 and 24 bits rounded the same way, a float AIFF, Ogg and MP3 much as
    Tracktion's, a WAV's tags and broadcast chunk read back by JUCE, and a 24-bit bounce as
    Tracktion's but a step higher wherever Tracktion's was rounded down (`EngineTests.cpp`).

    15e-4a is done: there's one WAV writer, and every take's written by the engine. The WAV
    file recorded takes were written with (`WavFile.h`) is now the one rendered files are
    written with too, and has what each had: the header kept up to date as it's written and
    RF64 past 4 GB, 8-bit files, dither, the tags in a LIST INFO chunk and the loudness in
    version 2 of the broadcast extension. A take in another format (AIFF, FLAC), and the takes
    cut from a loop recording, are written by the engine's writers (`FileWriting.h`) in place
    of Tracktion's. One thing's fixed: a take's samples were rounded down to the step below,
    as renders' were before 15e-3, copied from how Tracktion wrote them; they're rounded to the
    nearest step now (halves to even), so a recording sits where it was played rather than
    half a step low. Test: core, rounding halves to even (`CoreTests.cpp`); app, takes in every
    layout and depth the same as Tracktion's byte for byte in their headers, each sample the
    same or a step above where Tracktion's was rounded down (none for float), live recordings
    the same way, and AIFF and FLAC takes read back each the nearest 24-bit step
    (`EngineTests.cpp`).

    15e-4b is done: what's known of an audio file is the engine's. Its length, rate, channels,
    depth and metadata are read once with the formats' readers and kept by the engine
    (`AudioFiles.h`) until the file changes on disk or the app says it's rewritten it, and
    whoever's listening hears. A loop's beats, time signature, key and tempo are read by the
    engine from what the file carries: a WAV's ACID chunk (or the loop info an earlier version
    saved in it), an AIFF's loop chunk, the tags of a file the system decodes, or else a tempo
    named in a cue or the file's name, when it makes whole bars. The app's imports, takes,
    recordings, collaboration and project exchange ask the engine (`FileInfo.h`) in place of
    `te::AudioFile`, and a file written, moved or deleted is said to have changed through it;
    Tracktion's own cache is still told, for its waveforms and stretched files, until 15e-4c
    and 15h. Two things are fixed in reading a decoded file's tags: a time signature of "3/4"
    was read as four beats of a third, and a tempo from a beat count was divided by 60 where it
    should have been multiplied. One isn't: Tracktion meant to take a WAV's sampler chunk's
    unity note as its key where the ACID chunk gives none, and by accident never did; the
    engine doesn't either, on purpose, since writers put middle C there by default and a drum
    hit taken to be in C would be transposed with the song. Test: core, loop info from each
    kind of file and a file's name, and the cache read once, again when the file changes or is
    said to (`CoreTests.cpp`); app, ten files of every format the same as Tracktion's file info
    and loop info, and a rewritten file read afresh (`EngineTests.cpp`).

    15e-4c is done: a stretched clip's file is planned and written by the engine. What of the
    file is stretched over what of the clip is worked out by the engine (`StretchPlan.h`): a
    clip that follows the tempo cut at each of its beats (or the beat points its file
    carries), each stretched over the same beat of the song, looped beat by beat to its end; one
    at its own speed a segment each pass of its loop; one that follows the key transposed the
    nearest way from its own key to the song's, and cut where that changes; neighbours
    crossfading. The file's written with the engine's WAV writer, and one only copied at its
    own speed (from a compressed file) is too, both through a small Tracktion patch
    (`patches/tracktion_engine-stretched-file-written.patch`) in place of its segment list
    and proxy writer. Tracktion's own plan is still made alongside, and checked: every plan the
    engine makes is compared with it, and any difference counted. One thing's fixed: looping
    a clip that follows the tempo, every pass after the first started from the loop's start
    measured from the file's start, not from its in marker; the engine measures it from the
    in marker, as the first pass does. Left with Tracktion until 15h: a clip following a chord
    track (which the app doesn't make), and a warped clip's file, which Tracktion's warp
    render writes (the engine still stretches it). Test: core, a clip at its own speed, looped,
    following a steady and a changing tempo, looped from an in marker, and following a changing
    key (`CoreTests.cpp`); app, twelve kinds of stretched clip (following faster, slower and
    changing tempos, in 6/8, round loops, offset, from its file's beat points, following the
    key as it changes, transposed, slower and faster with their pitch kept) planned the same as
    Tracktion's, every stretched file made the same to the bit as Tracktion's, and made
    stretched files written by the engine (`EngineTests.cpp`).
    15f is done in parts, an area of the app at a time, each reading the song through the
    engine and changing it through `song::Writer`, Tracktion's edit following as its mirror:
    15f-1 markers; 15f-2 the tempo and time signature track; 15f-3 the clip list and clip
    names; 15f-4 the track headers and mixer; 15f-5 the Arrangement's clips; 15f-6 the
    detail views (MIDI and audio editors); 15f-7 automation lanes; 15f-8 importers, exporters
    and collaboration; 15f-9 projects opened and saved through `TreeXml`, the selection and
    the views' state, and the edit no longer held by the app.
    15f-1 is done: markers are the engine's. The song's markers are read, found and changed by
    the engine (`SongEdits.h`: `markersOf`, `markerNumbered`, `markerAfter`, `markerBefore`,
    `nextMarkerNumber`, `addMarker`, `barFrom`), and the marker strip, the marker commands and
    the clip list's markers use them in place of Tracktion's marker manager; the strip holds
    the marker it's dragging by its id. Two things are fixed: a new marker lasts the bar it
    starts, worked out from the song's tempo, where Tracktion's lasted as many beats as the
    time signature before its tempo setting had, at that setting's tempo (four beats in 3/4
    after a change to it, and the wrong length over a change of tempo); and markers at the
    same time are always in the song's order, where Tracktion's were in whatever order its
    sort left them, so which was next could change. Test: core, markers read, found, numbered
    and added (`CoreTests.cpp`); app, 200 random steps adding, moving, renaming and taking out
    markers through the engine leave the edit as Tracktion's calls did, with the engine's
    history and with it off, and after each step the next, the previous, each by its number,
    the next number free and all of them found as Tracktion's marker manager finds them; a
    marker in 3/4 and one over a change of tempo a bar long (`EngineTests.cpp`).
    15f-2 is done: the song's tempo is read through the engine. Each song's tempo map
    (`TempoMap::fromSong`, from its tempo and key sequences) is kept and handed out by
    `engine::tempoOf` (`adapters/SongTempo.h`), made again only when one of those sequences
    changes, so the views turn times into beats and bars as often as they paint without
    reading the song each time. The Arrangement, the bar and beat readouts and spot entry, the
    Session view, the live panel, the transport bar, MIDI capture, Session recording, comments,
    export's loop range, Somewhere's link and beats, and the showcase all read it in place of
    Tracktion's tempo sequence; the song's tempo and time signature are set through the
    engine's tempo edits (`setSongBpm`, `setSongTimeSignature`). The song's tempo is its first
    tempo, where a ramp from it starts. Importers and exporters that write tempo changes move in
    15f-8. Test: 150 random steps setting the song's tempo, a tempo and its curve, new tempos
    and time signatures, time signatures, undone and redone, with tracks renamed between: the
    kept tempo's beats, times, bars and beats, the song's tempo and time signature the same as
    Tracktion's tempo sequence at 20 places each step, and the same as the song read afresh; made
    again at most once after a change of tempo however often it's read, and never after another
    change (`EngineTests.cpp`).
    15f-3 is done: the clip list reads the song through the engine. Its clips (those on tracks
    that play them, not markers, chords or the arranger's), their names, places and lengths,
    each track's colour (a folder's tracks in tones of its colour, `Theme::ofTrack` from the
    song's nodes), and its markers are read from the engine's song, and each row holds its clip
    or marker by id, not Tracktion's clip. A clip is renamed by its id through the engine
    (`edits::setClipName`, `song::clipWithId`); with the app set to rename a clip's files as
    well, Tracktion still does that. The marker strip and the clip list hear of changes from
    the song's tree, and the go-to-marker commands name markers from the engine, so Tracktion's
    marker manager isn't used by the app any more. What's selected is still Tracktion's clip
    until 15f-9. Test: core, a clip found by id on a track and in a slot (`CoreTests.cpp`);
    app, in the layout run, with a folder of four coloured tracks and their clips (one unnamed,
    some over a minute) added, every clip read through the engine with the same id, name, place
    and length as Tracktion's, every track's colour, a folder's tones included, the same read
    from the song as from Tracktion's tracks, and a clip renamed by id and undone (`Main.cpp`).
    15f-4 is done: the track headers, mixer and Session strips read how tracks are heard through
    the engine. `adapters/SongState.h` keeps the song as the engine holds it for the views: its
    tree (the history's, or with the engine off one mirror kept for the song, where every
    `EditSongWriter` used to make one of its own), a track's node, and `song::Routing`, made
    again only after the song changes. Mute and solo buttons, the muted and soloed words read
    out, the Arrangement's muted tracks, submix membership, return buses, the stems export
    takes, Somewhere's track states, the mixer menus and hiding muted tracks all read it in
    place of Tracktion's tracks. The devices on a track (faders, meters, sends' levels) stay
    with Tracktion until the devices move. Two things are fixed:
    - A track's output names another by its number ("track 3"). Adding, taking out or moving a
      track through the engine now rewrites those numbers in the same step, so the song keeps
      saying where each track's sound goes; one whose destination is taken out goes to the
      song's output, so it's still heard. Before, the engine would have played it into
      whichever track now had that number, and the saved song said so until Tracktion wrote it
      again.
    - Tracktion looked a track's destination up only when its output was set, so after an
      undo that brought a track back or took one away, a track could play into nothing.
      `tracktion_engine-track-outputs-resolved.patch` looks them up again whenever tracks
      come, go or move.
    Test: core, outputs following their track as one's added in front, the destination moved
    and taken out (`CoreTests.cpp`); app, 300 random steps of mutes, solos, isolates, solo
    clicks, outputs set as the app offers them, moves, tracks added and deleted, undone and
    redone, with the engine's history and with it off: every track's mute, solo and isolate (its
    own and as heard), submix membership, where its sound goes, and whether anything's soloed
    the same as Tracktion's tracks; the song mirrored once and kept with the engine off, and how
    it's heard worked out at most once a change however often it's read (`EngineTests.cpp`).
    15f-5 is done: the Arrangement draws its clips from the song. `song::beatsOf` gives where a
    clip lies in beats, how far into what it plays it starts, and its loop (an audio clip that
    doesn't follow the tempo loops in seconds, counted in beats where it starts); the clip's
    name, whether it's muted, a MIDI clip's notes and a drum section's hits are read from the
    song too, and so are a closed group's muted clips. Muting a clip from its menu is an
    engine step (`song::setClipMuted`). Waveforms, fades and dragging stay with Tracktion's
    clips until the media and the drag move. The song holds times as the saved file does, so
    the Arrangement draws a clip as it will look when the song's reopened: on a tempo ramp,
    the last digit of a start can put a clip in the next step of the ramp, and Tracktion, which
    holds more digits until it saves, draws it differently until then.
    Test: core, a MIDI clip's beats, an audio clip looping in seconds and one in beats, a clip
    muted and unmuted (`CoreTests.cpp`); app, 300 random steps of moves, lengths, offsets,
    loops, mutes, following the tempo, tempo changes and ramps, duplicates, removals, undo and
    redo, with the engine's history and with it off: every clip's start, end, offset and loop
    in beats, mute, name and notes the same as Tracktion's clips (an offset on a ramp's step
    as Tracktion reads it once saved) (`EngineTests.cpp`).
    15f-6 is done: the detail views read clips and notes from the song, and the piano roll
    edits notes through the engine. Every note it draws, its pitch, start, length and
    velocity, comes from the song; adding, moving, transposing, resizing, quantising and
    deleting notes are engine steps (`song::setNote`, `song::removeNote`, and `song::addNote`
    as before), each writing only what changes, a note no earlier than its clip's start and at
    least a tick long. The notes of other clips shown behind the one being edited are worked
    out from the song (`song::playedNotes`: where each sounds, cut at its clip's ends and its
    loop's, once a pass), as are the clip's region, where what it plays would start
    (`ClipBeats::contentStart`) and the playhead inside it. The audio clip panel shows its
    clip's name, level, transposition, tempo following, reverse and loop as the song has them.
    Which notes are selected still holds Tracktion's notes until selection moves (15f-9), the
    velocity and controller lanes move with the automation lanes (15f-7), and warp markers
    with the media.
    Test: core, notes moved, transposed, held to their clip's start and a tick, and taken out;
    the notes another clip plays, cut at its ends, in view, and round a loop (`CoreTests.cpp`);
    app, 400 random steps of notes added, moved, transposed, resized and removed, with clips
    moved, offset, looped and unlooped and the tempo changed, undone and redone, made through
    the engine in one song and through Tracktion's notes in another: the notes written the
    same, every note read from the song as Tracktion's has it, and the notes of each clip shown
    behind each other where the piano roll worked them out from Tracktion's clips
    (`EngineTests.cpp`); the piano roll's own checks in the MIDI lanes suite.
    15f-7 is done: the automation lanes and the piano roll's velocity and controller lanes
    read the song and change it through the engine. A track's automation is drawn from the
    song's points with the reader the engine plays it with (`song::automationOf`), and
    clearing it is an engine step (`song::clearPoints`); adding, moving and removing points
    already were. Velocities, and controller changes added, drawn, moved, removed and cleared,
    are engine steps (`song::setVelocity`, `addController`, `setController`,
    `removeController`, `removeControllersBetween`), and the lanes read them from the song
    (`song::controllersOf`, in order of beat, those on one beat as the song holds them). The
    lanes name a note or change by where it is in the take, which a drag doesn't change, in
    place of Tracktion's objects. Which automatable controls a track offers stays with the
    devices.
    Fixed: Tracktion drew a curve bent more than halfway (held at one end for part of the way)
    with twice its bend, so its lane showed a different curve from the one played; the lane
    now draws what's heard.
    Test: core, a controller's changes in order, a velocity held to 127, changes added, moved
    (no earlier than the start), taken out singly and between two beats, a curve's points as
    played and cleared (`CoreTests.cpp`); app, 400 random steps of velocities, controller
    changes added, moved and removed, changes between two beats removed, points added and the
    curve cleared, undone and redone, made through the engine in one song and through
    Tracktion in another: written the same, each controller's changes read from the song as
    Tracktion's lane had them, and the curve drawn from the song where Tracktion plays it, at
    12,560 places (`EngineTests.cpp`); the MIDI lanes suite.
    15f-8 is done: the importers, the exporters and collaboration go through the engine. The
    DAWproject export reads the song for its tempo and time signatures, its tracks (names,
    colours, mute, solo, folders, in the song's order) and its clips (where they sit in beats,
    names, mutes, and a MIDI clip's notes, loops included); a track's devices and an audio
    clip's media (where it plays from in its file, its fades and stretching, its warp markers)
    stay with Tracktion for now. The DAWproject import adds its notes and mutes its clips with
    engine steps (`edits::replaceNotes`, `setClipMuted`), and the session importers place their
    clips with them (`edits::setClipPosition`). Collaboration shares the song's kept copy
    (`mirrorOf`) in place of making its own. Stems take the names their tracks show
    (`song::Track::displayName`: "Track N" for a track without one, as before).
    Changed: a DAWproject export writes a time within a nanobeat of a tick as the tick, so a
    bar line is 32.0, not 31.99999999999999 or 8.000000000000004 as it was, whichever way the
    tempo was worked through; anything else is written as it was.
    Fixed: a file whose name has a run of more than three digits (a date, a take number) and
    no tempo in its metadata crashed the app when it was read; a run that long isn't a tempo.
    Test: core, a long run of digits in a file name, a track's name when it has none
    (`CoreTests.cpp`); app, the DAWproject suite (`--dawproject-test`), with every file it
    exports compared against the exports made before this step: the same, apart from bar
    lines written as whole beats.
    15f-9a is done: projects are opened and saved by the engine (`adapters/SongFile.h`). Saving
    has the edit put what its devices and controls hold into the song, then writes the song as
    the engine holds it with `TreeXml`, through a file beside it that replaces the old one only
    once it's whole; the recovery copy, a new project's first save and a shared project's own
    copy are written the same way, and none is written while something has changed the song
    for a moment. Opening reads the file with `TreeXml` (or Tracktion's binary form), and the
    project history's versions and the files a shared project chooses between are checked the
    same way. A song from a format older than Elsewhere is still brought up to date by
    Tracktion's conversion, kept at this edge until Tracktion goes (it leaves a current song
    as it is). When a save fails, the message says so in Elsewhere's words, with no offer to
    carry on as if it hadn't.
    Changed: reading a song leaves it as the file holds it; Tracktion's reading stamped every
    song with a blank project id, which nothing reads.
    Fixed in the tests: the dual tests from 15c-3b-2 (the own-type hosted saved form) and 15f-1
    to 15f-7 (markers, song tempo, track states, Arrangement clips, detail views, lanes) were
    only run when picked by name; the whole engine run now runs them.
    Test: app, 60 songs made at random (tracks and folders, MIDI and audio clips, devices,
    automation, markers, tempo and time signature changes, names with characters XML must
    escape), half with the engine's history: written by the engine byte for byte as
    Tracktion wrote them, read back by Tracktion the same, read by the engine as Tracktion
    reads them (and with their project id kept), Tracktion's binary form read, saving marking
    the song saved, nothing written while the song's changed for a moment, and damaged, empty
    and other files not read as songs (`EngineTests.cpp`); every suite that saves and opens
    projects.
    15f-9b is done: what's selected is the engine's. `Selection` holds the tracks, clips,
    devices and modulators selected by their ids in the song, in the order they were
    selected, and tells its listeners of each change; `adapters/EditSelection` gives the
    views the calls they made on Tracktion's selection manager, finding Tracktion's objects
    again by id, and drops whatever leaves the song. The edits that select what they add (a
    device, a modulator, a comped take, a region's clips) and clear the selection when a track
    goes select through it, as the control surface does; Tracktion's own surfaces (with
    Tracktion's engine or JUCE's devices) follow a selection of Tracktion's kept the same as
    the engine's, both ways, until they go. A device switched on or off tells what shows the
    selection, as it did. The note selection in the piano roll is still the piano roll's own.
    Held by id, a selection outlives the objects that show the song: something moved away and
    back by an undo stays selected, and something removed and brought back by an undo isn't
    selected again. Gone, as they did nothing in Elsewhere: keeping the selection on screen
    after an edit, and the surface's "select the next thing" key (nothing says what's next
    to what).
    Test: core, a selection in order with each thing once, a change heard once (and no change
    not heard), by kind, taken out, kept to what's in the song, cleared (`CoreTests.cpp`);
    app, 600 random steps picking tracks, clips and devices, adding to and clearing the
    selection, removing clips, deleting tracks, moving and making clips, undoing and redoing,
    on two copies of a song, one followed by Tracktion's selection manager and one by the
    engine's: the same at every step, and never holding anything that's left the song; a clip
    removed leaves the selection and its removal undone doesn't bring it back; a clip moved
    and moved back by an undo stays selected (`EngineTests.cpp`); every suite that selects
    (the surfaces, the MIDI lanes, the devices and the layout run).
    15f-9c, the edit no longer held by the app, is done in parts, the views moving from
    Tracktion's edit, tracks and clips to the song and its ids: 15f-9c-1 the track list,
    with what every view will hold; 15f-9c-2 the track headers and the Mixer; 15f-9c-3 the
    Arrangement; 15f-9c-4 the detail views and lanes; 15f-9c-5 the rest of the app (the
    window, the project, transport and devices), with Tracktion's edit held only by the
    engine's adapters, as the song's mirror, until 15h.
    15f-9c-1 is done: the track list is on the song. `adapters/OpenSong` is the song as a
    view holds it: its tree, its tracks found by id (indexed, and found again after tracks
    come and go), changes made through `song::Writer` as one step that can be undone, the
    selection, and word of each change as the engine's tree makes it; Tracktion's edit and a
    track by id are there for what hasn't moved yet. The view state holds one for the window.
    The track list holds the tracks by id, reads their names, colours, groups, depth and
    whether they're hidden from the song, hides and shows them, renames them and moves them
    (and works out what a drag takes and where it can land) by id, and rebuilds when the
    engine's tree says tracks came, went, moved, or were renamed, recoloured, hidden or
    shown. A group without a name shows as "Folder N" or "Submix N" from the song, as it did
    from Tracktion (and is written so in a DAWproject export, as it was before 15f-8).
    Test: core, unnamed tracks, groups and submixes numbered (`CoreTests.cpp`); app, 500
    random steps hiding and showing tracks, moving them (into and out of groups, before and
    after others), renaming them (to nothing, too), undoing and redoing, and picking tracks
    and working out what dragging one takes, on two copies of a song, one Tracktion's way and
    one by the engine's list: listed the same at every step (names, groups, depth, hidden),
    the same answer to where tracks can go and what a drag takes, and the songs the same
    (`EngineTests.cpp`); the layout run.
    15f-9c-2 is done: the track headers and the Mixer are on the song. A header and a Mixer
    strip hold their track by id. They read its name (an unnamed one numbered as the song
    numbers it), colour, mute and solo, how deep it is in groups and whether it's a return
    from the song. Muting, soloing, renaming, choosing a colour (the top group's, for a
    group's tracks) and dragging tracks onto a header (what a drag carries, by id, and where
    it can land) are song edits. The Mixer lists the song's tracks that are shown, then the
    master, and both listen to the engine's tree. A header refreshes when its track changes,
    the song's inputs change, or tracks come, go or move: an unnamed track's number now
    changes as soon as tracks move, not a moment later. A strip shows its track's mute and
    solo as soon as they change, from wherever. A track's fader, pan, meter, sends, input,
    arming, takes, Session clips and output, and the track menu, are still Tracktion's
    objects, found by id, until 15f-9c-5. The Arrangement still makes the headers from
    Tracktion's tracks until 15f-9c-3. Test: app, 400 random steps of muting and soloing (from
    headers and from strips), renaming in a header's name field, choosing colours, dropping
    dragged tracks onto headers (23 moves), undoing and redoing, hiding tracks and closing
    groups, on two copies of a song, one Tracktion's way and one through the headers and
    the Mixer. At every step every header shows what it showed of Tracktion's track (name,
    mute, solo, indent, return, colour), the Mixer has a strip for each track shown, in order,
    showing the same, then the master's, and the songs are the same (`EngineTests.cpp`); the
    layout run.
    15f-9c-3 is done: the Arrangement is on the song. Its rows are the song's tracks that are
    shown, then the master, each a header and a lane made by id. A lane lists the clips on
    its track from the song, by id, and places each from the song's times. A clip on the
    Arrangement holds its clip by id and reads it from the song. It selects by id, and its
    drags (moving, trimming either end, the loop handle, fades) are song edits; a clip dropped
    on another lane moves there by id. The Arrangement, its lanes and its clips listen to the
    engine's tree. A group's lane redraws when a clip comes or goes on one of its tracks.
    `OpenSong` finds clips by id too, its index kept through edits inside clips (their notes).
    Still Tracktion's objects, found by id: a clip's waveform (from its file), drum sections,
    the clip menu's audio actions (warp, reverse, normalize, split, duplicate), shuffle and
    spot, and a track's recording, Session clips and freezing, until 15f-9c-5; the
    automation and take lanes, the comments and the collaborators' pointers, until 15f-9c-4.
    Test: app, 800 random steps on two copies of a song (MIDI and audio clips on tracks and
    in a group), one changed Tracktion's way and one through the Arrangement. The steps drag
    clips with the Arrangement's own drags (72: moving, trimming, the loop handle, fades),
    move clips to other tracks (35), add and remove clips and tracks, loop clips, hide tracks,
    close the group, undo and redo. At every step the Arrangement shows the rows and clips it
    showed of Tracktion's tracks, each clip where Tracktion's clip lies, and the songs are the
    same (`EngineTests.cpp`); the layout run.
    15f-9c-4, the detail views and lanes, is done in parts too: 15f-9c-4a the piano roll;
    15f-9c-4b the audio clip's editors and the drum section editor; 15f-9c-4c the automation
    and take lanes; 15f-9c-4d the comments and the collaborators' pointers.
    15f-9c-4a is done: the piano roll is on the song. The detail view opens the clip selected
    by id (with the MIDI clips selected with it), keeps showing it when a track's selected,
    and lets go of it when it leaves the song. The piano roll holds its clip and the clips
    opened with it by id, and their notes as the song's: it draws them, and other tracks'
    notes behind them, from the song, and drawing, moving, resizing, deleting, transposing
    and quantising notes are song edits, a drag one step that undoes. The lanes under it
    (velocity and controllers) hold the clip by id and edit the song the same way. The
    piano roll listens to the engine's tree and lets go of selected notes as soon as they
    leave the song. A click on overlapping notes takes the one drawn on top (the last the
    clip keeps), where it took the first in Tracktion's order of start times. Fixed:
    Shift-Up and Shift-Down transpose by an octave; they did nothing, as a key with Shift
    held never matched. Still Tracktion's, found by id, until 15f-9c-5: hearing a note as
    it's drawn (through the track), and where a Session clip has got to as it plays.
    Test: app, 600 random steps on two copies of a song (MIDI clips on three tracks, one
    looped), one edited Tracktion's way and one through the piano roll's own mouse and keys:
    notes drawn (109) and dragged (174: moved, resized from either end, with and without the
    grid), Shift-clicked, double-clicked away, deleted, transposed, all selected and
    quantised, a second clip opened with it and closed, that clip moved, the grid changed,
    undo and redo. At every step the piano roll draws each note where Tracktion's lies,
    selects the same notes, and the songs are the same; the detail view opens the clip
    selected by id with the MIDI clip selected with it and closes it when it's removed
    (`EngineTests.cpp`); the MIDI lanes suite, now on the song; the layout run.
    15f-9c-4b is done: the audio clip's editors are on the song. The panel holds its clip by
    id and shows its gain, transpose, whether it follows the tempo, plays reversed, loops and
    uses warp markers as the song has them, and keeps up with every change to the clip from
    anywhere: an undo, a redo, another view, a collaborator. Before, only the gain caught up
    (on a timer), and a switch undone stayed showing what it was. Its settings are song
    edits, each a step that undoes with its own name: a turn of a knob is one step, where
    each setting used to join whatever step came before it. The sample editor and the
    selection editor hold the clip by id and read where it lies and what it plays from the
    song; the selection editor draws the track's audio clips from the song. Still
    Tracktion's, found by id, until 15f-9c-5: a clip's file and waveform, the warp markers
    and their editing, stopping a loop (which works out the clip's place as Tracktion did),
    the selection's edits (normalize, reverse, delete, trim and split, which split clips
    Tracktion's way, as the clip menu's do), and the drum section editor, with drum sections.
    Test: app, 300 random steps on two copies of a song (audio clips on two tracks), one
    changed Tracktion's way and one through the panel: gain, transpose, following the tempo,
    reversing, looping on and off, warp markers on and off, undo and redo, and the gain
    changed and clips split from elsewhere. At every step the panel shows what it showed of
    Tracktion's clip, the selection editor draws the clips Tracktion's track has there, and
    the songs are the same (`EngineTests.cpp`); the devices suite (the selection editor's
    picture); the layout run.
    15f-9c-4c is done: the automation lane and the take lanes are on the song. The view
    remembers which parameter a track's lane shows by ids (its device's and its own) in place
    of holding Tracktion's parameter, so the choice survives the device being reloaded. The
    lane holds its track by id, reads the curve's points from the song and repaints on every
    change to the song, not only while playing or dragging; adding, dragging, deleting and
    clearing points are song edits, and deleting a point is its own named undo step. The
    take lanes hold their track by id, read the takes from the song and work out which parts
    are in use from the song's clips; deleting takes is a song edit. Still Tracktion's, found
    by id, until 15f-9c-5: the parameters to choose from, their ranges and value text, the
    curve a parameter's first point starts (and that its last point takes away), the files
    of takes and their waveforms, and comping (which clears what's under the comp and puts
    in the take's file as the clip menu's edits do).
    Test: app, 400 random steps on two copies of a song (a track for automation, a track with
    three takes in two lanes), one changed Tracktion's way and one through the lanes: points
    added and dragged with the mouse, deleted with a double-click, cleared; takes used whole,
    comped in part and deleted, unused takes deleted; undo and redo. At every step the lanes
    draw the points and the takes, and the parts in use, Tracktion's way would have, and the
    songs are the same (`EngineTests.cpp`); the takes suite; the layout run.
    15f-9c-4d is done: the comments and the collaborators' pointers are on the song. The
    comments are read from the song's ELSEWHERE_COMMENTS (new song edits add and remove one;
    resolving is a property set), and a comment is held as its values, not as a place in
    Tracktion's tree. What a comment is about is found by id, a track's or a clip's, and its
    bars from the song's tempo. The notes book and the marks along each track follow every
    change to the song, as before, and the book's Resolve and Delete are named steps to undo.
    The arrangement's lanes, which the marks and the pointers are placed by, hold their tracks
    by id. When two comments were written at the same moment, they now keep the order they
    were added in, where before it could change from one look to the next.
    Test: app, 300 random steps on two copies of a song (two tracks, a clip), one changed
    Tracktion's way and one through the arrangement's marks and the notes book: notes marked
    across a track with the mouse and added to a clip, resolved, reopened and deleted from
    the book, its pages turned (moving the playhead), resolved notes shown and hidden,
    tracks renamed elsewhere, undo and redo. At every step the book lists the notes, what
    they're about and their bars, opens the page, and the marks sit where Tracktion's way
    would have them, and the songs are the same (`EngineTests.cpp`); the devices suite (the
    book's own checks and picture); the layout run.
    15f-9c-5, the rest of the app, is done in parts too: 15f-9c-5a the transport and markers
    (playing and the playhead, the loop and punch, the transport bar's settings, the markers
    and the clip list); 15f-9c-5b the devices (their panels and windows, modulators, faders,
    sends and routing); 15f-9c-5c the audio clip work left with Tracktion (comping, warp
    markers, transients, normalizing and the selection editor's edits, drum sections); 15f-9c-5d
    the Session view, recording and freezing; 15f-9c-5e the window and the project (opening and
    saving, the importers and exporters, collaboration, the link to Somewhere and mastering).
    After it, Tracktion's edit is held only by the engine's adapters, as the song's mirror.
    15f-9c-5a is done: the transport and markers are on the song. `Playback` is made from the
    open song, and reads the loop, whether it loops or punches in and out, and the pre-roll
    from the song; the engine's transport is the song's (`OpenSong::transport`). The markers
    are added, renamed, deleted and gone to on the song, the marker strip and the clip list
    hold the song and follow its changes, and the clip list selects a clip and reads its bars
    by the song's tempo. The transport bar reads and sets the click and the launch
    quantisation on the song, and now shows the song's launch quantisation (it showed a bar
    whatever the song had) and follows every change to the song: an undo, a collaborator.
    Choosing a launch quantisation is a step to undo with its name. A place read as bars a hair
    before a sixteenth (a clip that keeps its beats, placed again in seconds after a tempo
    change) now reads as that sixteenth: Tracktion's tempo sequence, and the app, read it as
    the sixteenth before (bar 4.4.4 for a clip on bar 5). Still Tracktion's until 15g: the
    count-in and the setting for whether a new marker keeps to bars, as the engine's settings;
    arming automation to record; renaming a clip's file with it (until 15f-9c-5c).
    Test: app, 400 random steps on two copies of a song (two tracks, a clip on each), one
    changed Tracktion's way and one through the song (`Playback`, the transport bar, the
    markers): looping and punching switched, the brace moved, the pre-roll, click and launch
    quantisation chosen, markers added (59), renamed, deleted and gone to, the tempo changed
    elsewhere, undo and redo. At every step what the song's readers show (the transport, the
    transport bar's settings, the clip list's markers and clips with their bars, the playhead)
    is what Tracktion had, and the songs are the same (`EngineTests.cpp`); the layout run (its
    marker checks).
    15f-9c-5b, the devices, is done in parts as well, as the devices that play are still made
    by Tracktion until 15h: 15f-9c-5b-1 their controls, 15f-9c-5b-2 the device chain and the
    devices' windows, 15f-9c-5b-3 the modulators, 15f-9c-5b-4 the faders, sends and routing.
    15f-9c-5b-1 is done: the devices' panels work their controls on the song. A control is a
    `SongControl` (engine/adapters/SongControl.h): known by its device's id and its own, read
    from the song (where it's set, as the song keeps it) and from the device playing (where it
    is now, with automation and modulation), and changed on the song. Every knob, slider,
    button and menu on the devices' panels (the shared knobs and the synths', the amp's, the
    reverb's) and their drag handles (the EQ's bands, the filter's, the reverb's decay) take
    one; each drag, click or typed value is now a step to undo of its own, named for the
    control ("Change Cutoff"), where it went into whatever step came before; a preset loading
    is still one step. A knob shows what the song has (an undo, a collaborator) from its own
    timer rather than from Tracktion's parameter telling it. Fixed: undoing or redoing a
    control's change put it back in the song but not in the device, which went on sounding
    where it had been moved to (Tracktion's parameters don't take up a change to the value
    they keep, on purpose, as automation and modulators write it too): the engine's history
    has the control follow what it puts back (not one with automation, which plays its
    automation; a value taken away by the undo, the control at its default, stays away, where
    Tracktion would write the default back). Still Tracktion's: MIDI mapping and modulation
    picking (15f-9c-5b-3, 15g), recording automation (15g), a hosted plug-in's own controls
    in its window (15f-9c-5b-2), and the mixer's faders (15f-9c-5b-4, through the same slider).
    Test: app, 300 random steps on two copies of a song with four devices (an EQ, a
    compressor, a synth and a reverb, 537 controls), one changed Tracktion's way and one
    through the panels' sliders and controls: knobs dragged (130), buttons clicked (66),
    presets loaded (35), controls modulated (14), undo and redo (55). At every step every
    control reads from the song as Tracktion has it, each device plays what the song has, and
    the songs are the same (`EngineTests.cpp`); the devices suite; the layout run.
    15f-9c-5b-2 is done: the device chain and the devices' windows work on the song. A device
    is a `SongDevice` (engine/adapters/SongDevice.h): known by its id, read from the song
    (whether it's on, whether it matches its level, where its window was left) and changed on
    it. The chain (`DeviceChainView`) shows the focused track's devices as the song lists them
    (the master's are the song's master devices; not a track's fader, meter, sends and
    returns, which the mixer shows), each panel made from the device's id, and is rebuilt when
    the song's devices on that track come, go or move (an undo, a collaborator). Turning a
    device on or off, matching its level, moving it (dragged or from its menu) and deleting
    it are each a step to undo, named for what it did; turning one on or off, moving one from
    its menu and deleting one had gone into whatever step came before. Fixed: undoing a device
    being turned off left its power button showing off. Windows open and close by the
    device's id, and where one was left is kept on the song (not a change to undo), where
    Tracktion's copy of the device's state had it. Still Tracktion's until 15h: the device
    playing, made from what the song has, which gives the chain its name, its panel, a hosted
    plug-in's own editor and its presets, and adding a device (the device menu); a device's
    key input, until 15f-9c-5b-4; its modulators' panels, until 15f-9c-5b-3.
    Test: app, 300 random steps on two copies of a song with two tracks of devices and the
    master's, one changed Tracktion's way and one through the chain and its devices: turned
    on and off (47), level matched (37), dragged along the chain (11) and moved from the menu
    (21), deleted (8), windows left somewhere (29), the focus moved between the tracks and
    the master, undo and redo. At every step the chain shows the focused track's devices as
    Tracktion has them, in order, on or off, matching or not and with their windows' places,
    and the songs are the same (`EngineTests.cpp`); the devices suite; the layout run.
    15f-9c-5b-3 is done: the modulators work on the song. An LFO is a `SongModulator`
    (engine/adapters/SongModulator.h): known by its id, its own controls worked as
    SongControls, and what it moves read from the song and changed on it. What a modulator
    moves is kept by the device whose control it moves, an assignment each (the song's own
    edits in SongEdits: `assignmentsOf`, `modulate`, `removeModulator`). The LFO's panel is
    made from its id; choosing its wave, rate, sync or turning it on or off, mapping a knob,
    dragging how far it moves one, unmapping one and deleting the LFO are each a step to undo,
    named for what it did, where they had gone into whatever step came before (a drag of the
    amount was a step of its own for every value it passed through). The panel follows the
    song (an undo, a collaborator) instead of counting Tracktion's assignments from a timer.
    An LFO swinging both ways is kept centred as its depth changes from the song's change, in
    the same step, where a timer had done it; a panel made just before the depth moved had
    missed it. What an LFO moves is listed each device's in turn, in the order they were
    mapped (a new one at the bottom of its device's), where Tracktion listed them in the
    device's own order, which put a new one anywhere. Still Tracktion's until 15h: the
    modulator running, made from what the song has (its display), and the knob a mapping
    picks; adding an LFO goes through the device menu as it did.
    Test: app, 300 random steps on two copies of a song with three devices and two LFOs on a
    track and a device on another, one changed Tracktion's way and one through the LFOs'
    panels: waves (30), rates (15), syncs (17), turned on or off (24), knobs mapped (39, and 14
    on the other track refused), amounts dragged (28), unmapped (14), LFOs added (14) and
    deleted (13), depths moved (19), undo and redo (51). At every step each panel shows what
    Tracktion has (wave, rate, sync, on, depth, centre, what it moves and how far), and the
    songs are the same (`EngineTests.cpp`); the devices suite; the layout run.
    15f-9c-5b-4 is done: the mixer's faders, sends and routing work on the song, by id. A
    strip's fader and pan are SongControls on its fader device (found on the song: a track's
    last volume device, the song's master volume), its level read from the song; its inserts
    are its devices by id (SongDevice), bypassed, level matched and removed on the song; its
    sends are knobs on each send's level (now kept on the song as the send's own value, so
    one follows an undo like any control) and switched before or after the fader on it.
    Where a track plays to, what keys a device and whether a route would loop are worked out
    from the song (SongEdits: `inputsOf`, `dependsOn`, `isBus`, `canOutputTo`, `canKeyFrom`,
    `faderOf`), and changed through `SongMixer` (engine/adapters/SongMixer.h): to main, into
    another track, to a hardware output or to nothing, and a device keyed from a track (fresh
    wires each time) or from nothing. Each is a step to undo named for what it did; a bypass
    from the mixer, a hardware output chosen and a send's level had gone into whatever step
    came before. Still Tracktion's: the running devices (15h), making a new bus or return
    track (the track menus, 15f-9c-5e) and a track's input and arming (15f-9c-5d).
    Test: app, 300 random steps on two copies of a song with four tracks (devices on each,
    two keyable compressors), two returns and a bus, one changed Tracktion's way and one
    through the mixer's strips and the device chain's key menu: faders (34), pans (23), sends
    (9) and pre or post (15), outputs (10, and 13 that would loop or go to a return refused),
    keys (20, and 12 refused), bypasses (11), level matching (10), inserts removed (3), undo
    and redo (70). At every step each strip shows what Tracktion has (its output, level, pan,
    sends, inserts and their keys) and the songs are the same (`EngineTests.cpp`); the
    routing suite (output names read from the song); the devices suite; the layout run.
    15f-9c-5c, the audio clip work, is done in parts: 15f-9c-5c-1 normalizing and the clip
    editor's selection; 15f-9c-5c-2 warp markers and transients; 15f-9c-5c-3 comping, drum
    sections and renaming a clip's file.
    15f-9c-5c-1 is done: normalizing and the selection editor work on the song, by id. The
    Normalize dialog is given clips by id (from a clip's menu, the clip editor or a track's
    menu) and puts its changes on each clip's gain on the song, one step to undo. The
    selection editor's edits (`AudioEdits`: split, reverse, delete, close up, trim, normalize)
    find the track's audio clips on the song, split them at the selection's edges by id and
    change what's inside, each a step named for what it did. The audio each part is measured
    from, and the splitting itself, still go through the clips Tracktion plays (15h).
    Test: app, 300 random steps on two copies of a song with five audio clips, one edited
    Tracktion's way and one through the selection editor, made again now and then for
    another clip: splits (45), reverses (34), deletes (31, and 24 closing up), trims (7),
    normalizing (35), undo and redo (59). At every step the editor draws the clips Tracktion's
    track has and the songs are the same (`EngineTests.cpp`); the devices suite's selection
    and normalize checks; the layout run.
    15f-9c-5c-2 is done: warp markers and transients work on the song, by id. A clip's
    markers are read from the song (`song::warpMarkersOf`, `warps`, `warpEndOf`) and changed
    on it: warping turned on (with the file's start and end as its first two markers),
    markers added in warped order, dragged (kept from stretching what's either side of them
    more than 20 times or squeezing it below a tenth) and deleted (an end marker goes back to
    where it is in the file instead), each a step to undo. The engine reads a clip's markers
    from the song too, rather than from Tracktion's warp time, whose list can be left on a
    tree an undo took away. Better than Tracktion: a warped place maps to the file the way
    the engine plays it (between markers stretched, outside them as it is), so a marker added
    or a transient drawn lands where the audio is heard; Tracktion put a place past the last
    marker on a line to the file's end, wherever that marker was. The first marker can't land
    before the clip's start; the last may go past the file's end, stretching it longer. Still
    Tracktion's: the file's waveform, length and transients (read through its clip, 15h), and
    the importers' markers (15f-9c-5e).
    Test: app, 300 random steps on two copies of a song with a six-second clip, one changed
    through Tracktion's warp time and one through the clip panel and its sample editor:
    warping switched (81), markers added (57), dragged (63, each a few moves in one step) and
    deleted (22), undo and redo (77). At every step the editor shows the markers Tracktion's
    clip has and the songs are the same; a warped place maps to the file as the engine plays
    it (`EngineTests.cpp`); the transients, stretched clips and audio editors checks; the
    devices suite; the layout run.
    15f-9c-5c-3 is done: comping, drum sections and renaming a clip work on the song, by id.
    A take lane comps a take onto its track by the track's id (`Takes::comp`, the region
    cleared and the clip made by the engine through the track Tracktion plays until 15h). The
    drum section editor holds its section by id and follows the song: its settings are read
    from it (`DrumTrack::readSettings` for a song node) and each change is a step on it (a
    drag one step), the kit notes are set on the track, and Convert to MIDI is a step; the
    section's notes are written again from its settings by the drum watcher, as before, and
    its preview draws the notes the song has. Renaming a clip renames just the clip: Tracktion
    could rename its file as well (through its own project manager, which the app doesn't
    use, behind a setting it never turns on); a song keeps its files by path, and a
    collaborator's copy goes by it too.
    Test: app, 300 random steps on two copies of a song with a drum section, one changed
    Tracktion's way and one through the editor: styles (25), names (18), the feel dragged
    (27), parts switched (22), variations (14), fills (26) and swing (23) dragged, fills and
    crashes switched (24), new variations (13), kit notes (19), Convert to MIDI (10), undo and
    redo (79). At every step the editor shows what Tracktion's clip has and the songs are the
    same, the regenerated notes included (`EngineTests.cpp`); the take lanes' comping
    checks; the devices suite; the layout run.
    15f-9c-5d is in two parts: 15f-9c-5d-1 the Session view's slots, columns and scenes on
    the song, by id; 15f-9c-5d-2 recording, a track's inputs and arming, and freezing.
    15f-9c-5d-1 is done: the Session view follows the song. Its columns are made from the
    song's tracks (a group before its tracks, as in the Arrangement) and made again when a
    track, slot, scene, send or a slot's clip comes or goes, or a track's name, colour or
    hiding changes. A slot holds its track's and its own ids: its clip is the one the song
    has in it, launched and stopped by id (through the clip Tracktion plays until 15h), and
    making a MIDI clip, copying it to the Arrangement and deleting it are each a step. A
    column's fader, pan and sends are the song's controls on its devices, and mute and solo
    are steps on the song. The scenes are the song's (`song::scenesOf`); adding one is a step
    that gives every track a slot for it (`song::ensureScenes`), and a song with none is given
    eight when the view opens, as before, though now not as part of whatever step came before
    it. Recording into a slot, arming and a track's input stay Tracktion's until 15f-9c-5d-2,
    and a file dropped on a slot is imported Tracktion's way until 15f-9c-5e.
    Test: app, 300 random steps on two copies of a song with three tracks and eight scenes, one
    changed Tracktion's way and one through the Session view: MIDI clips made in slots (66),
    deleted (13), copied to the Arrangement at the playhead (7), scenes added (23), tracks
    muted (36), undo and redo (155). At every step the columns show the clips, mutes and scenes Tracktion's tracks have
    and the songs are the same (`EngineTests.cpp`); the devices suite; the layout run.
    15f-9c-5d-2 is done: a track's input, arming and freezing are read from the song and
    changed on it, by the track's id (`adapters/SongInputs.h`). A track's input is the input
    whose INPUTDEVICE in the song sends to it first; it's armed if that input is armed to
    record onto it. The input menu, the arm buttons in the track headers, the Mixer and the
    Session view, the arm command, the MIDI inputs following the selected track, the
    Arrangement's recording and frozen marks and the Freeze menu all go through it. Which
    inputs the computer has, and their names, are still the device layer's (Tracktion's
    until 15h), as is the recording itself, which the engine's recording adapters start
    through Tracktion's track and slot. Choosing an input or taking it off is a step of its
    own ("Choose input"): Tracktion's way made it part of whatever step came before, so
    undoing that took the input away too. Arming and freezing aren't undone, as before, and an
    input that's recording isn't moved. An input is armed onto a track if any of its
    destinations there is armed (`inputs::isArmed`; it had read only the first, which undo can
    leave apart from the rest), so what's monitored automatically and what's shown agree.
    Test: app, on a pretend interface with a virtual MIDI input, 300 random steps on two
    copies of a song with three tracks, one changed Tracktion's way (its input instances)
    and one by id: inputs chosen (98) and taken off (27), tracks armed from the Session view's
    arm buttons (49), the MIDI inputs following the selection (31), freezing (19), undo and
    redo (76). At every step
    each track shows the input and arming Tracktion's inputs give it and the songs are the
    same (`EngineTests.cpp`); the routing suite's keyboard checks; the devices suite; the
    layout run.
    15f-9c-5e is in six parts: 15f-9c-5e-1 the track menu and the keyboard's track commands;
    15f-9c-5e-2 mastering; 15f-9c-5e-3 the importers and exporters; 15f-9c-5e-4
    collaboration; 15f-9c-5e-5 the link to Somewhere; 15f-9c-5e-6 the window and the project
    (opening and saving, making tracks and returns, and what's left of the main window).
    15f-9c-5e-1 is done: the track menu is shown for one of the song's tracks by id, from the
    track headers, the track list, the Mixer and the Session view. Its colour, freeze and
    normalize items, grouping, moving into and out of a group, ungrouping and deleting work
    by id (`Mixing::groupTracks`, `ungroup` and `deleteTrack` for the song), each a step;
    grouping, ungrouping and deleting go through the engine's adapters, which still tidy
    what Tracktion holds for a track or a send (its windows and lanes) until 15h, and adding
    a device and bouncing through the track Tracktion plays (the plug-in catalogue and the
    render). Deleting a track is a step of its own ("Delete track"), where Tracktion's way
    joined whatever came before. The keyboard's mute, solo and arm commands, Group Tracks and
    the track announced when one's selected from the keyboard (`TrackSpeech::describe` for
    the song) read and change the song.
    Test: app, 300 random steps on two copies of a song with eight tracks, one changed
    Tracktion's way and one by id: tracks grouped (45), ungrouped (29), moved into a group
    (34), deleted (7), coloured (30) and muted (29), undo and redo (126). At every step each
    track is described from the song as from Tracktion's, its group included, and the songs
    are the same (`EngineTests.cpp`); the track list, headers and mixer, Session view and
    inputs checks; the devices suite; the layout run.
    15f-9c-5e-2 is done: the album of a mastering project is read and changed on the song by
    id. Its songs (`Mastering::songsOf`), each one's project, gap, clip, place, length and
    fades, and the album's loudness, are read from the song; setting the loudness or a gap,
    moving a song, pointing it at another project, its fades and taking it out are changes
    to the song, each a step, and the songs are arranged again on the song
    (`Mastering::arrange`). Dragging a song to change its gap or its place in the order is
    one step, as before. Adding a song (which makes its mastering chain), rendering each
    song's mix and measuring and exporting the album stay with Tracktion's edit until 15h,
    when the render and the devices are the engine's.
    Test: app, 300 random steps on two copies of an album of six songs, one changed
    Tracktion's way and one by id: the loudness set, gaps set, songs moved, pointed at
    another project, faded and taken out, undo and redo. At every step each song as the
    album shows it (its name, project, gap, place, length and fades, and where the album
    ends) is the same from the song as from Tracktion's, and the songs are the same to a
    billionth of a second (`EngineTests.cpp`): Tracktion reads a clip's length back as its
    end less its start, which can be a bit off in the last place, where the song reads the
    length it keeps; the mastering suite; the album as the release pictures show it.
    15f-9c-5e-3 is done: a DAWproject export reads each track's level and pan from its fader
    on the song (`song::faderOf`, the master's in MASTERVOLUME), the level and pan the song
    keeps rather than where automation has them at the playhead, and leaves the returns out
    by the song's return bus. Whether a track with no clips is an instrument's still comes
    from its devices, and the importers still build songs through the engine's adapters,
    and audio exports and stems are rendered by Tracktion, until 15h.
    Test: app, the DAWproject suite (its round trip reads each track's level and pan back),
    the export suite.
    15f-9c-5e-4 is done: collaborators' presence holds the song's ids, not Tracktion's: the
    track each one has selected, the track or clip their pointer is over, and the clip their
    view has open, which following selects by id on the song. They're sent as before, so
    either engine talks to the other. Syncing the project between collaborators stays on the
    ValueTree it mirrors, and a clip's audio arriving over the connection is read again by
    Tracktion's clip, until 15h.
    Test: app, collab-network on both engines (pointers, pings, following), collab-sync, the
    collaboration pictures (presence on the tracks, pointers in the Arrangement and the piano
    roll).
    15f-9c-5e-6 is a first part of the window: the Edit menu's Delete, Duplicate and Split
    work on the clips and track picked by id, each a step; a duplicate's copies are picked by
    id, a split cuts only a clip right on a track (not one in a Session slot or inside
    another clip); and the views' comment hooks (`EditViewState::addComment`,
    `getCommentCount`, `getCommentText`) take a track's or clip's id. The clips are still
    copied, cut and taken out through the clips Tracktion plays (the engine's adapters write
    the song as they do), and importing files, making tracks with devices and the window's
    other commands stay on the edit, until 15h.
    Test: app, the layout run's checks: a clip picked by id duplicated (the copy just after
    it, picked), split at the playhead, the two deleted, and undo bringing them back; the
    comments checks.
    15f-9c-5e-7 is done: Shuffle works on the song by id (`EditModes::deleteClips`,
    `shuffleDrop`, `shiftClipsFrom` and `closeGap` for the song). Deleting clips closes up
    the clips after them on their tracks, a clip dropped slots in at the nearest boundary
    and the clips after it make room, and a clip trimmed at either end takes the clips after
    it along: each a change to the song joining the step being made, from the Edit menu,
    the clip's menu, an audio selection taken out, and a clip dragged or trimmed in the
    Arrangement. Deleting from the clip's menu is now a step of its own ("Delete"), where it
    joined whatever came before. A clip taken out still goes through the clip Tracktion plays
    (which drops what Tracktion keeps for it) until 15h.
    Test: app, 300 random steps on two copies of a song of three tracks of twelve clips, one
    changed Tracktion's way and one by id: clips deleted closing up (16) or leaving the gap
    (11), dropped on their track (57) or another (33), trimmed (60), undo and redo (123); the
    songs are the same at every step (`EngineTests.cpp`); the layout run's Shuffle checks, now
    by id; the audio selection, warp markers and track menus checks; the devices suite.
    15f-9c-5e-8 is done: Spot reads the clip's start and name from the song by id and moves
    it there as a step ("Spot clip") on the song; and a clip dragged in the Arrangement keeps
    the track it started on by id (none for a clip in a Session slot), and begins its step on
    the song.
    Test: app, the arrangement checks (clips dragged, trimmed, faded and moved between
    tracks), the shuffle checks, the layout run.
    That finishes 15f: the views, importers, exporters and collaboration read the song and
    write it through `song::Writer`. What they still do through Tracktion is what 15g and 15h
    take: time values (15g), and playing Session clips, meters and devices, renders, media,
    recording and the clips and tracks Tracktion makes (15h).

    15g is in parts: 15g-1 timers, the file types and the settings; 15g-2 the crashes and
    checks that fail now and then (as planned above); later parts the time values and
    `te::Engine` itself.
    15g-1 is done: the app's timers are its own (`LambdaTimer`, a plain `juce::Timer` calling
    a function, in place of Tracktion's), the audio and MIDI file types it opens are its own
    list (`FileTypes`, the same extensions as before), and the app reaches its settings
    through `Settings` rather than through Tracktion's engine. Until 15h that's the one file
    Tracktion keeps its own settings in too (where the plug-ins found and the audio device
    are), so the two never write over each other; recovery files go in the same folder as
    before.
    Test: app, the layout run's check that the app's settings are the file and folder
    Tracktion keeps; the devices suite; the full suites (every view's timers, the file
    browser and drops, and the settings read and written as they ran).
    Code with no app around it (the record tests make their own engine) gets a scratch
    settings file in the temporary folder, never the user's.
    15g-2 starts on the checks that fail now and then, fixing causes rather than loosening
    checks:
    - A song rebuilt as it plays (an edit, a change of input) kept playing the graph it had
      until the new one was handed over, but the engine said it wasn't live while it built
      the new one, so the device's blocks in that time went to Tracktion's graph instead.
      Now it stays live through a rebuild and lets go only if the new graph can't be built.
    - Workers became real-time audio work only when first handed a block, so a short song
      played before a sleeping worker woke left them all ordinary threads. Now each becomes
      real-time as soon as the player has a graph, from its block size and rate (read
      without touching a plan a worker isn't in, which may be on its way out).
    - When the engine plays fewer blocks than it was given, the live checks now say how many
      it turned down and why (the song not live, no graph, or otherwise) and why any graph
      it couldn't play was so, to find the rest.
    - The rest of the short block counts: Tracktion lets the next block go silent once it
      has measured one over the time a block has (its guard against a machine that can't
      keep up). The live test rig plays blocks as fast as it can rather than in real time,
      so on a busy machine a heavy block (LFOs and an envelope follower, say) tripped the
      guard and the next block was never played, which the new message showed (none turned
      down, no graph failed). The rig now turns that guard off for its own engine; the app
      keeps it.
    - The same in real time: the checks through the device layer play on the pretend device
      in real time, so a block run late on a busy machine silenced the next (the engine's
      own guard, as the app has it when not recording) and the input check heard a gap.
      The device rig now keeps every block, as recording does; the check of that guard
      turns it on for itself.
    - Collaboration over the network: a recording still on its way when Bob first looks
      (a busy machine takes longer) is looked for again every half second, for up to 13 s
      after it was made, rather than failed at 8 s.
    Test: app, the live and graph groups, collab-network on the engine; the full suites.
    15g-3 is done: the playhead, the loop and the views' times are in seconds. `Playback`
    gives and takes the playhead, where playing and recording started, and the loop as
    seconds (the loop as the core's `engine::TimeRange`, a start and end in seconds kept in
    order); the view state's conversions between time, beats and x take and give seconds,
    and so do comments, markers, the time formatters, the Arrangement's ruler and drops, and
    collaboration's following. Tracktion's time values stay only where Tracktion's own
    objects are handed one (its clips, recording, renders, takes and the audio editor's
    selection), to go with them in 15h; the adapter's tempo helpers have seconds forms
    beside them.
    The layout run's transient checks now put their own clip of four hits on the track
    (the default project has no drums any more, so they had nothing to find). They still
    fail: the detector, as Tracktion's, only sees a hit whose level jumps within one
    sample, so a low hit (a kick, or these at 180 Hz) is missed. That's 15g-2b.
    Collaboration: a file asked for the moment it's made (a recording just finished: its
    clip reaches the others within two seconds of it) was turned down as maybe still being
    written, and not asked for again for 20 s, so a fresh recording reached the others
    late. Now it's held and sent once it's settled.
    Test: app, the layout run, the devices suite, the comments, markers, arrangement,
    automation and live groups; the full suites. collab-network on the engine three
    times.
    15g-2b is done: transients are found as they should be, not as Tracktion found them.
    Tracktion's way (which the engine had kept) only saw a hit whose level jumps within
    one sample, so a low hit, a kick or a floor tom whose first quarter cycle takes a few
    milliseconds, was missed, and only the first channel was read. Now each sample's level
    is the loudest of its channels, and a hit is wherever the loudest of the last 10 ms is
    at least twice the loudest of the 10 ms before (above -25 dB of the file's loudest),
    placed half a millisecond before the first sample louder than anything before; the 50
    ms hold and the 100 ms trim are as they were. A steady sound, however low, gives none.
    The checks are now of where the hits are, not against Tracktion's times: low hits at
    55, 110 and 180 Hz, a hit on one side of a stereo file, a steady low tone, a hit over a
    tone, and three files of written hits (every one clear of the others found within 2
    ms of its start, nothing found that isn't a hit; Tracktion's count shown beside). The
    layout run's tab-to-transient checks, which had always failed, pass. Markers already
    placed stay where they are; tab-to-transient and the warp view's ticks use the new
    times.
    Test: core and app, the transient checks, the layout run; the full suites.
    15g-4: the clip editor's selection is in seconds. The audio editor's span, selection
    and anchor, its edits (split, isolate, reverse, delete, trim, gain by part) and the
    normalize dialog's parts are engine::TimeRange and doubles; the clip handles it still
    reads audio through stay Tracktion's until 15h.
    Test: app, the devices suite, the audio editors and audio selection groups; the full
    suites.
    15g-5: takes and Spot are in seconds. A take's range is an engine::TimeRange and its
    offset a double; the used ranges, lane packing, comping, the take lanes' swipes and
    drawing work in seconds, Tracktion's types made only where a clip is still put on
    Tracktion's track. Spot's bars and times parse to seconds and its bars are worked
    out through the song's tempo.
    Test: app, the takes suite, the layout run, the automation and take lanes group; the
    full suites.
    15g-6: a clip's transients are seconds: engine::transientsOf for a clip returns a
    vector of doubles (Tracktion's, when the engine's off, converted where they're read),
    and the app's tab-to-transient and the detail view's ticks work in the song's seconds.
    Test: app, the transients in files group, the layout run, the devices suite; the
    full suites.
    15g-7: importing takes seconds: a file dropped on a track, files imported as new
    tracks and a beat from the phone are placed at a time in seconds, Tracktion's types
    made only where a clip is still put on Tracktion's track. The arrangement check of
    drags by id, which once failed in a full run (after an undo the engine's side kept a
    clip just added that Tracktion's way took back) and once crashed looking up a clip
    the song didn't have, now reports a missing clip rather than crashing, and names the
    last eight steps with what each side would undo next; it hasn't failed again in 27
    runs of its own, some with every core busy.
    Test: app, the layout run, the project audio and DAWproject suites, the arrangement
    group; the full suites.
    15g-8: the count-in is the app's setting. engine::CountIn (CountIn.h, plain C++) has
    the five count-ins, their beats (a bar being the song's first) and names; the app keeps
    it in its settings file (Settings::countIn) under the name Tracktion's transport reads
    it by, so both count the same until 15h; the transport bar's menu, its display and the
    beats left are the app's, and recording reads whether it counts in from the same
    setting. The setting for whether a new marker keeps to bars was already the app's
    (15g-1).
    Test: core and app, the count-in checks, the layout run (the app's setting counted the
    same by Tracktion's transport), the record suite on both engines, the devices suite;
    the full suites.
    15g-9: automation is written by the engine. While writing is on and the song plays, a
    control that's moved (dragged in the app, a mapped controller, a hosted plug-in's own
    window) is recorded a pass at a time (AutomationRecorder, AutomationTake.h, plain C++):
    from where it's taken hold of to where it's let go (a gesture's end, or half a second
    with no change for one moved without a gesture), the song stopping, or the song looping
    back, which makes each time round a pass of its own. A pass is written into the song's
    curve (withTake) as part of the step under way, so one undo takes back the move and its
    automation: at its start a point at the curve's own value, the pass thinned to the
    points that change its shape by more than 0.2% of the control's range (a control that
    steps kept as set, each value held to the next), its last value held to where it was
    let go, and a 50 ms glide back to what was there. While a control is held the engine
    plays where it's set rather than its automation, and the views don't move it back to
    its curve. An AutomationWriter is made with each project's edit when the engine plays
    it; the arm button, the menu, the control surface and the phone's recording switch turn
    it on and off. With --tracktion-engine, Tracktion's writing does it as before.
    Product calls, on purpose not as Tracktion wrote it: a control with no automation yet
    returns to where it was set after the pass, rather than staying where it was let go
    for the rest of the song; it glides back over 50 ms rather than jumping (Tracktion's
    glide was 0 unless set); a pass is written when it ends rather than while it's under
    way; and thinning touches only the pass, never the automation around it.
    Two things found on the way: the curve that was there is read from the song, since
    Tracktion's copy of a curve an undo took out keeps its points; and a control the song
    can keep a value for but has none for reads as its default (SongControl::value), where
    it read whatever Tracktion's parameter last had, which after an undo of a move with
    automation was the move.
    Test: core and app, the automation writing checks (core: passes, looping back, thinning,
    writing a pass in, a control with none yet, one that steps; app: a fader dragged as the
    song plays, held then let go, written in and one step to undo; nothing written stopped
    or with writing off; moved without a gesture; looping back), the headers and mixer,
    automation and take lanes, device controls, device chain, modulators, mixer and live
    groups, the devices suite, the layout run; the full suites.

    That finishes 15g's planned parts. What it left: MIDI mapping and modulation picking are
    the app's and the song's already, but name a control by Tracktion's parameter object, and
    `te::Engine` itself still holds the devices, the transport and the edit. Those go with the
    objects they belong to, in 15h.

    15h is in parts. Where things stand: about 6,000 uses of Tracktion remain (1,600 in the
    app's views and importers, 2,050 in the engine's adapters, 2,100 in the comparison tests,
    the rest in devices and other tests), and 31 patches. The engine already plays its own
    `Song` with its own devices (`engine::DeviceProcessor`), transport, sessions, renders,
    recording and inputs; what's left of Tracktion is the object model those are reached
    through: the song is built for playing from Tracktion's objects (`songFromEdit`), written
    by changing Tracktion's tree (`EditSongWriter`), its devices are wrapped in Tracktion's
    plug-ins, and Tracktion's graph still runs, with the engine as a guest in it.
    - **15h-1, the song played from its own tree.** The `Song` the engine plays made from the
      song's tree (tracks, folders, clips, devices, sends, automation, modulators, by id), not
      from Tracktion's objects; built beside `songFromEdit` and checked against it, the same
      to the bit, on every song the comparison tests make.
    - **15h-2, devices held by the engine.** Each device's processor made and kept by the
      engine from the song's tree, by id, its settings read from the song; Tracktion's plug-in
      a wrapper round the engine's while it lasts. Hosted plug-ins the same (`HostedDevice`).
    - **15h-3, controls by id.** Everything that names a control (`SongControl`, MIDI mapping,
      modulation picking, the control surfaces, automation writing, the views) by its device's
      id and its own, not Tracktion's parameter object.
    - **15h-4, playing without Tracktion's graph.** The audio callback from the device layer
      straight to the engine (`LiveCallback`), the transport the engine's (`SongTransport`),
      the click, count-in and meters the engine's; Tracktion's graph and its guest node go.
    - **15h-5, recording, renders and exports the engine's alone**, from its own inputs and
      its own render plan, with nothing done through Tracktion's.
    - **15h-6, the edit goes.** The song's tree is the only one: `OpenSong` owns it,
      `EditSongWriter`'s writes are the song's writer's, projects open and save through
      `TreeXml` alone, the views, importers and exporters lose their last Tracktion types,
      and the ids are the engine's.
    - **15h-7, the comparison tests become reference tests.** Each comparison with Tracktion
      kept as what the engine must do: rendered audio against stored references (written by
      Tracktion before it goes, where that was right, and by hand where the engine is right
      and Tracktion wasn't), edits against their expected trees.
    - **15h-8, Tracktion gone**, as planned above: the fallback, the mirror, the patches and
      the submodule, the About window's credit and `docs/LICENSING.md`. Before it goes, the
      benchmarks against Tracktion (16) are run and kept, so step 16 has its comparison.

    15h-1a: the tracks played from the song's tree. Which tracks the engine plays, in what
    order and how each is numbered, its folder, where its sound goes, whether it's a submix,
    heard, switched on, kept playing for a device keyed by it, comped or frozen: all read
    from the song's tree (playedTracksOf, SongFromTree.h, plain C++), where songFromEdit
    read Tracktion's tracks (or, for an edit with no tree, fell back on Tracktion's own
    answers). An edit a test builds without one gets a tree made for the purpose, so there's
    one way, not two. songFromEdit still takes each track's clips, devices, modulators, live
    inputs and other outputs from Tracktion, found by the track's node; those follow in the
    next parts. Two of Tracktion's checks are left out as they can't fail: every track that
    plays clips has an output, and a track is kept playing only for a device keyed by it
    (Tracktion's setting to keep muted tracks playing is never on in Elsewhere).
    Test: the tracks from the song's tree checks (against Tracktion's own idea of each track,
    on a song with nested folders, a submix, a track sent to another and one keying a
    device, as tracks are muted, soloed, isolated, switched off, comped and frozen); the
    full suites, whose comparisons of what the engine plays with what Tracktion plays now
    go through it.

    15h-1b: MIDI clips read from the song's tree. Where a MIDI clip is, its level, whether
    it's muted, its channel, whether it plays with expression of its own (MPE) and whether
    it's played in beats: all read from the clip's node, where they were read from
    Tracktion's clip. The song's tree is there for every song now (15h-1a), so what was
    read from it "when it can" (what a MIDI clip plays, in seconds and in beats, an audio
    clip's timing and its warp markers) is read from it always, and Tracktion's clip is
    asked only where the tree can't say yet: a clip played with a groove or comped, and an
    audio clip whose fades come from the clips either side of it. A MIDI clip has no head
    or tail, so none is read for it. Still Tracktion's for a MIDI clip: the bank a track
    maps a program change's bank number to.
    Found on the way: the check that hosted plug-ins are told where the song is the same as
    Tracktion would tell them compares with Tracktion's playhead, and Tracktion brings its
    tempo up to date only later, or when something asks it to convert a time. Its old
    export of a MIDI clip's notes did that, so with the notes read from the tree, songs
    built with a tempo change had a reference still at the old tempo (the engine told the
    plug-ins 150 bpm after the change, rightly; Tracktion's playhead still said 120). The
    comparison tests now bring Tracktion's tempo up to date once a song is built. The songs
    with hosted plug-ins can be run alone with that check on (ELSEWHERE_ENGINE_TEST_ONLY=
    "a hosted effect").
    Test: the tracks from the song's tree checks, now with MIDI clips (where they are, a
    level set, muted, on another channel, with MPE, played in beats) against Tracktion's
    own; the renders, arrangement clips, Session view, song tempo, clip edits, modulators
    and live groups; the full suites.

    15h-1c: audio clips read from the song's tree. Whether an audio clip is played in beats
    (stretched as it plays), whether it's edited in a plug-in (not played), whether the file
    it plays is one stretched for it, and which of its file's channels it plays (those it's
    set to, as many as the file has at most, all if none, the first alone when a clip effect
    makes it mono): all read from the clip's node (audioClipPlayingOf, SongFromTree.h, plain
    C++), where they were Tracktion's clip's answers. A head and tail are played only for a
    clip edited in a plug-in, which isn't played, so none is read. Still Tracktion's for an
    audio clip: the file it plays (one stretched or reversed for it is made by Tracktion), its
    level as it changes (as for a MIDI clip), and the channels of a file of more than two,
    named by the speakers the file says they're for.
    Test: the tracks from the song's tree checks, now with audio clips (stereo and mono files,
    the right channel, the left as a list, both of a mono file, made mono, following the
    tempo, transposed, faster with and without a way to stretch, played in beats, reversed)
    against Tracktion's own; the full suites.

    15h-1d: clips' levels the engine's own. A clip's level, pan and whether it's muted, as
    they're heard while the song plays, were read through Tracktion's clip (its live level,
    which follows the clip's properties). The engine now keeps each itself (ClipLevel,
    SongFromTree.h, plain C++): read from the clip's node when the song's made, kept by the
    clip's id from one graph to the next, and set afresh when the level, pan or muting is
    changed as the song plays, so it's heard straight away with no new graph. A render takes
    each as it is. Audio clips, MIDI clips played in the Session and audio clips played in
    beats all take theirs this way.
    Test: the tracks from the song's tree checks (each clip's level, pan and muting against
    Tracktion's, for audio clips and MIDI clips); live changes, now with an audio clip turned
    down, panned, muted and brought back as it plays, each heard within two blocks, with no
    messages handled in between (the group can now be run alone,
    ELSEWHERE_ENGINE_TEST_ONLY="live changes"); the full suites.

    15h-1e: crossfades worked out from the song's tree. An audio clip that fades across the
    clips either side of it took its fades, and with them all its timing, from Tracktion's
    clip. The engine works them out itself (fadesOf, SongFromTree.h, plain C++): among the
    audio clips on its track in the order they start, the one before that ends inside it
    (and doesn't start inside it) sets its fade in, the one after that starts inside it (and
    doesn't end inside it) its fade out; a side with no such clip keeps its own fade, and
    fades together longer than the clip are shortened in proportion. Every audio clip's
    timing is now read from the tree alone.
    Test: the tracks from the song's tree checks, now with nine clips fading into each other
    (overlapping, one wholly inside another, one only touching, its own fades too long, one
    not crossfading, one overlapped either side by more than it lasts) against Tracktion's
    fades; a new song compared with Tracktion's render, the same to the bit: five clips
    crossfading, with S-curve and convex fades. Any one song compared with Tracktion's can
    now be run alone (ELSEWHERE_ENGINE_TEST_ONLY="song: " and part of its name). The full
    suites.

    15h-1f: grooves the engine's own. A MIDI clip played with a groove was played by
    Tracktion's export of its notes in the Arrangement, and took the groove's timing from
    Tracktion's library in the Session. The engine has its own now (Grooves.h, plain C++):
    the 176 grooves songs made elsewhere can name, by name, each as it plays there, and a
    groove a song keeps itself under the clip that names it. A clip's notes start and end
    where its groove moves them, in the Arrangement as in the Session. None plays adjusted
    by the clip's strength, as none ever did there (only grooves saved as playing as they
    are were ever used, and a song's own groove was always played that way). Elsewhere makes
    no grooves; they come with songs brought in, and play as they did.
    Test: each of Tracktion's 176 grooves against the engine's, every lateness and where
    beats land, and a groove a song keeps itself; a core check of where a swung note lands;
    a song compared with Tracktion's render, the same to the bit (a swing, pushed snares and
    a random groove, quantised, MPE, the tempo changing); a Session clip played with a
    pushed swing from partway through, the same to the bit as Tracktion's; the MIDI clips
    against Tracktion checks, where a grooved clip's notes now land within a picosecond of
    Tracktion's (they can now be run alone, ELSEWHERE_ENGINE_TEST_ONLY="MIDI clips against
    Tracktion"); the full suites.

    15h-1g: comped MIDI clips played from the song's tree. A MIDI clip whose take is a comp
    (sections of its other takes) was left to Tracktion. A comp keeps the notes it's made of
    in its own list, the take it's on, written when it's made; Tracktion plays that list as
    it plays any take, and so does the engine now, in the Arrangement and in beats. Making a
    comp is Tracktion's still (Elsewhere makes none of MIDI; they come with songs brought in).
    Test: a core check of a comp's kept notes played; a comp of two takes made by Tracktion
    from three sections, played the same as Tracktion plays it, each message within a
    picosecond; the full suites.

    15h-1h: files of more than two channels without Tracktion. Which speaker each of a
    file's channels is for is read with the file (AudioFileInfo::speakers, by the names the
    file's layout gives them, speakerNamed in FoldDown.h), and which of them a clip plays,
    each with its speaker, is worked out from the clip's node (channelsPlayedOf,
    SongFromTree.h): those it's set to by speaker or as a list of channels and speakers,
    all of them for none, no more than the file has, the first alone if a clip effect makes
    it mono. Tracktion's channel configurations are no longer asked, for clips in seconds
    or in beats; a file of more than two folds into stereo as before (FoldDown.h).
    Test: the tracks from the song's tree checks, now with seventeen clips (a 5.1 file, four
    channels that don't say, three of a 5.1 file picked as a list, six of a four-channel
    file, a 5.1 file made mono) against Tracktion's channels and speakers, with and without
    their effects; every channel JUCE names heard as the same speaker as before; the song
    comparisons with Tracktion's renders (a 5.1 file heard in stereo among them); the full
    suites.

    15h-1i: the file each audio clip plays, named by the engine. Which file a clip plays is
    worked out from its node (ClipFiles.h, plain C++): its own file as it is; or its source,
    made from it reversed, warped or through its clip effects; then, if it may play from a
    copy, a stretched copy of that, or a plain copy of a file that can't be read quickly
    where it is (any but WAV or AIFF). Each copy's name says everything that goes into it
    (sourceKeyOf: the file, its last change and size, and the clip's reversing, warp markers
    and effects as the tree has them), so a copy that's there is the one wanted. Tracktion
    still makes the source and plain copies until renders are the engine's (15h-5); a hook
    (patches/tracktion_engine-source-file-key.patch) has it name them as the engine does,
    so it writes them where the engine looks. A stretched copy's name is still the engine's
    key for a stretch it plans, or Tracktion's for one it doesn't. Tracktion's playback file
    and whether it's being made are no longer asked; a clip that plays another song (an
    edit clip) is left to Tracktion.
    Test: the tracks from the song's tree checks, now with twenty clips (a FLAC file, one
    warped, one through a volume clip effect among the new): each plays the file the engine
    names, once Tracktion's made its copies; the song comparisons, renders, file reading,
    Session view, bounce and freeze, Arrangement and live changes groups; the full suites.

    15h-1j: what to stretch, planned from the song's tree. A clip's stretch is worked out
    from its node (StretchPlan::jobFor, clipOf, keysOf, methodOf; plain C++): where it is
    and its speed, its loop (in beats if it follows the tempo, otherwise in seconds, each
    the other way at the tempo where it starts), what it says of itself (its LOOPINFO: beats,
    markers, beat points and root note, kept with the clip), how it's set to stretch, the
    song's tempo and its keys (PITCHSEQUENCE), and the file it's stretched from (its source,
    as ClipFiles names it, or its own file while that's being made). Tracktion's clip is no
    longer read for it; the stretched copy's name follows from the same plan and source.
    Tracktion still plans alongside, and the two are compared as before.
    Test: the stretch plans checks, now thirteen kinds of clip (a reversed one following the
    tempo among them; a clip's source is waited for before comparing); the stretched clips
    against Tracktion, the same to the bit; the tracks from the song's tree, song
    comparisons, renders, file reading, Session view, bounce and freeze, Arrangement and
    live changes groups; the full suites.

    15h-2a: a device made without its plug-in. One of Elsewhere's devices is made from what
    it keeps and where it is (DeviceMaking, DeviceHost.h: its node's settings, its host, and
    whether it's new), not from Tracktion's plug-in. Each control starts at the value its
    settings keep. The plug-in has its device made, then makes Tracktion's parameters to
    match the device's controls and shows it (ElsewhereDevice::plugin(), only once shown),
    so whatever keeps the device next (the engine, 15h-2b) makes it the same way. Haze kept
    its worn sound under its Wear control's id, so the control always read 0 ("Held") once
    the device was made. The worn sound now has its own place (wornSound), and older
    projects' and presets' worn sound is moved there.
    Test: every device made from the same settings with no plug-in starts at the values
    they keep and plays the same, to the bit, as one made by the plug-in; an older Haze
    keeps its worn sound and its Wear control reads its default; a Haze's Wear keeps its
    value beside its worn sound; the devices suite; the full suites.

    15h-2b: devices kept by the engine. The engine keeps each of Elsewhere's devices for its
    node in the song (SongDevices): made there from the node, with a host from the song alone
    (SongDeviceHost: changes through the engine's song, files as the song finds them, the
    track it's under and whether a track keys it, read from its node), and found again by its
    node or its id. Tracktion's plug-in no longer makes its device or its host: it asks the
    engine for the device and shows it, and the engine keeps the device as long as a plug-in
    shows it, letting go with the last. EditDeviceHost, the host over Tracktion's plug-in, is
    gone. The song the engine plays takes each device from the engine's keeping, not from
    Tracktion's plug-in.
    Test: every device put on a track made and kept by the engine, found by its node and its
    id; each device's host saying from the song where it is (its track, a drum track, keyed by
    another track), as Tracktion's plug-in has it; each let go with its plug-in; the devices
    suite; the full suites.

    15h-2c: hosted plug-ins kept by the engine. A plug-in hosted by Elsewhere's own hosts is
    the engine's (HostedSound): the plug-in once it's loaded, its controls as the engine's
    (the dry and wet levels, then the plug-in's), its activation, latency and tail, its
    saved state read and written as projects keep it, and its sound, played through
    HostedDevice. The engine keeps it for its node, as it keeps Elsewhere's own devices
    (SongDevices), and the song it plays takes it from there. Tracktion's plug-in for it
    (HostedPlugin) is now a wrapper that shows it: it has the engine load it, makes
    Tracktion's controls to match the engine's, and hears the plug-in's own changes and
    asks.
    Test: each Surge XT build (effect and synth; CLAP, VST3 and Audio Unit) kept by the
    engine for its node, found by its node and its id, the one Tracktion's plug-in shows,
    with the same controls; the own-type hosted and hosted effect groups (each block's
    transport the same as Tracktion would have given); the full suites.

    15h-3a: a control known by its device's id and its own. Two SongControls are the same
    control when they're the same device's, in the same song, with the same id, not the same
    Tracktion object. For a device the engine keeps (one of Elsewhere's, or a hosted
    plug-in), what a control is (its name, units, range, default and how its value reads) and
    where it is as it plays come from the engine's control (SongDevices::controlOf); the
    engine's controls now carry their units (engine::Parameter::getLabel), and a hosted
    plug-in's read as the plug-in has them. The mixer's and the modulators' still come from
    Tracktion's parameter, and setting a control still goes through it while Tracktion records
    gestures.
    Test: every control of every device on a track (537), known by id, says what it is and
    where it is from the engine's control the same as Tracktion's parameter (name, units,
    range, default, the text of five values, where it is now and how that reads); the same for
    every control of each Surge XT build (2,374, CLAP, VST3 and Audio Unit); the devices suite;
    the full suites.

    15h-3b: MIDI mapping by control id. MIDI learn picks, asks after and takes out a control
    known by its device's id and its own (SongControl), not Tracktion's parameter. A mapping
    keeps the control's own id ("controlId") beside its full name and its device's id, and is
    found by its device's id and its own wherever it keeps them, however the device or control
    is named since; an older song's, with none, is found by name as before. When a song's
    saved, Tracktion still writes out its list (by name, for the fallback), and each mapping is
    given its control's id again (midiLearn::saveMappings).
    Test: the MIDI learn comparison (300 steps of learning, moving and taking out, the same
    song through the engine as by Tracktion's own calls, each saved as Elsewhere saves it); a
    mapping kept with its control's id, its name changed, still moves its control; the full
    suites.

    15h-3c: modulation picking by control id. In an LFO's Map mode the knob clicked is handed
    over as a control known by its device's id and its own (ModulationMap::pick takes a
    SongControl), and the LFO is set to move it by those ids; nothing of Tracktion's parameter
    is passed. Tracktion's way of finding and choosing an LFO's targets, which only the tests
    still used, moves into them (TracktionModulation.h), kept to compare with until Tracktion
    goes.
    Test: the modulators comparison, each mapping now made by starting Map mode and picking
    the knob by id, as a click does (39 of 39), the song changed just as Tracktion's way
    changed it; the devices suite; the full suites.

    15h-3d: knobs ask the song whether they're modulated. A control is modulated when its
    device (or modulator) keeps an assignment for it in the song (SongControl::isModulated),
    not when Tracktion's parameter has a modulator; where a knob shows it now
    (SongControl::shownValue) is the engine's control for a device the engine keeps, and
    Tracktion's only for what's still Tracktion's (the mixer's, a Tracktion-hosted plug-in's).
    Test: through the modulators comparison's 300 steps, every control asked after each one
    (58,080 asks, 1,804 of them modulated) is modulated as the song has it just when Tracktion
    has it so; the devices suite; the full suites.

    15h-3e: held controls known by id. While automation's written, the writer keeps each
    control it's writing by its device's (or modulator's) id and its own, and is asked
    whether one's held that way (AutomationWriting::isHeld (edit, device, control)); live
    playback is told a control's held or let go by those ids, and stops or starts playing
    its automation. Moves are still heard from Tracktion's parameters, which still keep the
    curves, until the engine keeps controls' values itself (15h-6).
    Test: the automation writing checks, each asking whether the control's held by its ids;
    the full suites.

    15h-3f: the surface's device controls known by id. The Mackie surface keeps the shown
    device's controls as controls known by its id and their own (SongControl), in the order
    Tracktion lists them; what each shows (its name, a hosted plug-in's cut to fit; where
    it's set; how it reads now) is the control's, and a V-Pot sets it as the views do
    (setNormalised). A press does nothing, as before: none of the devices' controls step
    through states.
    Test: the Mackie desk comparison (300 steps against Tracktion's surface, byte for byte,
    with devices on tracks and picked); the full suites.

    15h-3g: the views ask the engine what a device is. SongDevice says from the device the
    engine keeps, by its id, what it is: its name (a hosted plug-in's own, or the device's
    kind), whether it plays notes, and which of Elsewhere's devices it is
    (elsewhereDevice(), is<EqDevice>()); Tracktion's plug-in is asked only for a device the
    engine doesn't keep. The mixer opens a device, and picks the EQ's window, by these; the
    device panel's Delete takes the device out through SongDevice.
    Test: each of the 20 devices says by id what it is from the engine just as Tracktion's
    plug-in does; the devices suite; the full suites.

    15h-3h: the faders' controls are the engine's. A track's or the song's volume and pan,
    known by the fader's id and their own, say what they are (name, range, default, text,
    where they are) from the engine's fader (VolumeAndPan), kept while it plays, as a
    device's controls already did; Tracktion's parameter is still what sets them and keeps
    their automation (until 15h-6). A folder's fader and the sends are still Tracktion's.
    A fader all the way down (at or below -100 dB) reads "-INF dB", as the mixer and the
    surfaces have always shown it; the engine's fader read the number.
    Test: four tracks' and the song's output's volume and pan, each set three ways (30 in
    all), say what they are by id from the engine's just as Tracktion's do; the full suites.

    15h-3i: modulators' controls described by the engine. The engine describes each kind of
    modulator's controls (engine/ControlDescriptions.h: an LFO's and an envelope follower's,
    by the ids, ranges and defaults projects have always saved), and a modulator's control
    known by id says what it is from that description, not from Tracktion's parameter. Two
    things read better than Tracktion's: a setting that steps reads as its name ("Triangle",
    "1/4 T"), where Tracktion's read a number ("1.000"), and the bipolar switch is "Bipolar"
    (Tracktion's misspelt it). Where they're set and moved is still Tracktion's (15h-6).
    Test: each control of an LFO and an envelope follower, set three ways (60 in all), says by
    id what it is from the engine's description as Tracktion's does, those two aside; the
    full suites.

    15h-3j: sends and folders' faders described by the engine. The engine's control
    descriptions (now engine/ControlDescriptions.h, as they're no longer only modulators')
    cover a send's level and a fader the engine doesn't play (a folder's volume and pan, as
    the engine's fader says them), and those controls known by id say what they are from
    them. With that, every control the app shows says what it is from the engine; Tracktion's
    parameters are left only setting them and keeping their automation, until 15h-6.
    Test: four sends' levels and two folders' volume and pan, each set three ways (24 in
    all), say what they are by id from the engine's descriptions as Tracktion's do; the
    full suites.

    15h-3 is done: everything that names a control does it by its device's id and its own,
    and every control the app shows says what it is from the engine.

    15h-4a, undone: it added a play head (`engine/PlayHead.h`), but the engine has had its
    own since 15d (`engine/Transport.h`), which Tracktion's graph already plays from
    (`EnginePlayHead`) and which is already compared with Tracktion's step by step. The
    duplicate's gone; the one thing it did better is now `Transport`'s: a loop, or a scrub, of
    no length leaves the position be, where Tracktion's divides by nothing. Test: that
    (`CoreTests.cpp`); the full suites.

    15h-4 goes on in these steps:
    - 15h-4b, each playing song's timing from block to block the engine's: which of the
      device's samples a block is, and the play, jumps and roll-ins asked for since the last
      block.
    - 15h-4c, the meters the engine's: each track's level meter device and each song's output
      measured by the engine, and read from it by every meter on screen and the control
      surface.
    The click and count-in have been the engine's since step 9. Tracktion's transport and its device manager's callback go after recording is the
    engine's alone (15h-5): stopping is what finishes a take, and the callback is what feeds
    the inputs' meters and the recordings.

    15h-4b is done. With the engine on, each playing song's timing from block to block is the
    engine's (`engine/LiveTiming.h`, on the song's `Transport`), in place of Tracktion's
    playback context: which of the device's samples each block is (a touch longer or shorter
    to follow another clock, or scaled to play the song faster or slower), and what the main
    thread has asked since the last block, done as the block starts: play, a jump now, a
    jump once the song reaches a time (dropped if the loop goes round first), rolling into
    the loop from before it, and lining up with another clock while keeping the song where
    it is. `tracktion_engine-hosted-timing.patch` hands it all to the host when the host
    keeps it. Tests: its rules (`CoreTests.cpp`); every live case through the pretend
    interface, the same to the bit as before, has the engine move the song on every block it
    plays, and none with the engine off (`EngineTests.cpp`); the full suites.

    15h-4c is done. With the engine on, the meters are the engine's (`engine/LevelMeter.h`):
    each track's level meter device is played by the engine, which measures each channel's
    peak and the loudest note played (when it shows notes), and each song's output is
    measured the same way (`engine/adapters/Meters.cpp`). Every meter on screen, the control
    surface's channel meters and the app's own checks read the engine's. Nothing locks: the
    audio thread never waits for a meter (Tracktion's took a lock for every block), and each
    meter reading one gets the loudest since it last looked, on its own. With Tracktion
    playing the song (`--tracktion-engine`), the same meters read Tracktion's. The inputs' meters are still Tracktion's,
    until recording is the engine's (15h-5). Tests: the meter's rules (`CoreTests.cpp`);
    as a song plays live, its track's meter and its output's move with it, read from the
    engine (`EngineTests.cpp`); the full suites.

    15h-5, recording, renders and exports the engine's alone, goes in these steps:
    - 15h-5a, renders asked for and queued in the engine's terms: a job is the engine's
      (`RenderPlan::Job`, with its song), not Tracktion's render parameters.
    - 15h-5b, the engine's render played and written from the engine's job alone, Tracktion's
      parameters made only for Tracktion's renderer (`--tracktion-engine`) and the renders
      Tracktion asks for itself (a track's freeze and bounce, until the edit goes).
    - 15h-5c, the inputs fed by the engine's callback: their meters, the retrospective
      buffer and the takes, with nothing passed through Tracktion's input devices.
    - 15h-5d, stopping, and the takes it finishes, the engine's; then the transport and
      the device callback (15h-4's last pieces).

    15h-5a is done. A render is asked for, planned and queued in the engine's terms
    (`RenderPlan::Job`: what was asked for, how it's planned, and any tracks muted only while
    it renders, with the song it renders in `RenderPlanning::SongRender`). Exports, stems,
    batches, mastering and the tests hand the queue the engine's jobs and read back where
    each was written from them. Tracktion's render parameters are made from a job in one
    place (`RenderPlanning::tracktionJobFor`), for what still takes them. Tests: renders
    planned by the engine as Tracktion plans them, through that one place; every export,
    stem, batch and mastering render as before (`EngineTests.cpp`, `ExportTests.cpp`,
    `MasteringTests.cpp`, `RoutingTests.cpp`); the full suites.

    15h-5b is done. The engine plays and writes a render from settings of its own
    (`RenderQueue::Settings`: what plays, over what time, and how the file's written), made
    from the engine's job alone: the tracks, clips and devices, the time and tail, the rate,
    format and bits, normalising, trimming and wrapping, the channels (their layout worked out
    by the engine, where Tracktion's channel configuration made it) and the tags. Tracktion's
    render parameters are read only for the renders Tracktion asks for itself (a track's
    freeze and bounce, and measuring, until the edit goes), turned into the same settings at
    the edge; and they're still made for Tracktion's renderer while the engine's switched
    off. Tests: every planned render's settings, made from the engine's job, are the same as
    those made from Tracktion's parameters for it (`EngineTests.cpp`); every export, stem,
    batch and mastering render as before; the full suites.

    15h-5c, first part, is done. A song's audio takes are fed by the engine's own timing:
    as each block starts, the engine works out where the song is (as if it hadn't looped)
    from its own transport and hands the block that's come in to every take recording in
    that song (`Recording::TakeFeed`). What Tracktion's input instances hand over while the
    engine keeps the song's timing is let go, so each block is fed once, by the engine. The
    inputs' meters and the retrospective buffer are still fed by Tracktion's input devices,
    from the device callback; they move with the callback itself (15h-5d). Tests: every
    live recording case's takes are fed by the engine's timing (`EngineTests.cpp`), and
    their files are still the same to the sample as Tracktion's; the full suites.

    15h-5c, second part, is done. The inputs' meters are the engine's: each audio input's
    meter is fed from the engine's own reading of the inputs, after the input's gain, for
    every block the device hands over (`Meters::inputOf`, `Meters::feedInputs`). Starting a
    recording with a trigger holds the meter still until something louder than the trigger
    comes in, as Tracktion's gate did. The audio thread never waits for the meters: if
    they're being changed as a block comes in, that block isn't metered. What reads an
    input's level reads the louder of the engine's meter and Tracktion's
    (`Meters::InputTap`), so it still moves with `--tracktion-engine`. Only the
    retrospective buffer is still fed through Tracktion's input devices. Tests: as each live
    recording case records, the input's meter, read from the engine's alone, moves with what
    comes in (`EngineTests.cpp`); the full suites.

    15h-5d goes in these steps:
    - 15h-5d-1, where playing and recording start decided by the engine
      (`engine/TransportPlan.h`), Tracktion's transport only carrying it out.
    - 15h-5d-2, playing, recording and stopping carried out by the engine on its own
      transport and the song's inputs (the `SongTransport` driver the engine's), and what
      reads whether the song's playing or recording reading the engine's.
    - 15h-5d-3, the device callback the engine's: the song played straight from the engine's
      callback (`LiveCallback`), the inputs and MIDI devices read by it, and Tracktion's
      playback context gone.

    15h-5d-1 is done. Where playing and recording start is the engine's decision
    (`TransportPlan::play`, `TransportPlan::record`, plain C++): playing in a loop from its
    top when the play head's outside it; recording in a loop from its top (not in a loop of
    2 seconds or less, nor looping and punching at once), punching from the play head (or a
    second before the punch-in once past the punch-out), otherwise from the play head; and
    a count-in's run-up and the beats its clicks fall on. Tracktion's transport is handed the
    plan (`TransportControl::hostStart`, in `patches/tracktion_engine-host-starts.patch`)
    and only carries it out. Tests: the plan's rules (`CoreTests.cpp`); every live case's
    starts decided by the engine, and none with the engine off, with their recordings, clicks
    and count-ins still the same as Tracktion's (`EngineTests.cpp`); the full suites.

    15h-5d-2a is done. Where the play head moves is the engine's decision too
    (`TransportPlan::moveTo`, `TransportPlan::afterRecording`): moved while playing in a
    loop, it stays in the loop; otherwise it goes anywhere from half a second before a
    count-in's beats before the start to the song's longest; and when recording stops, it
    goes back where it started if what was recorded is thrown away, stays where it is in the
    loop when looping, and otherwise stays where the recording ended. The transport patch
    (now `patches/tracktion_engine-host-transport-plan.patch`, which replaces
    `host-starts`) hands Tracktion's transport these too. Tests: the rules
    (`CoreTests.cpp`); in every live recording case the play head's place after stopping
    is the engine's, and the takes, clips and what plays after are still the same as
    Tracktion's (`EngineTests.cpp`); the full suites.

    15h-5d-3a is done. The engine works out where each piece of a block plays from its own
    transport (`engine/BlockState.h`): the song's samples and seconds, and whether the play
    head jumped before it or it starts or ends a pass round the loop. It's worked out
    alongside Tracktion's process state, which the engine's player still reads, and compared
    with it piece by piece, so the next step can read the engine's alone.
    Tests: in every live case each piece is placed by the engine just as by Tracktion
    (`EngineTests.cpp`); the full suites.

    15h-5d-3b is done. The engine's player reads where each piece plays from the engine
    alone: the song's samples and seconds, whether it's playing or being dragged, jumps and
    the loop's ends for the song's devices; the click's range; the MIDI clock and the MIDI
    sent out; and the audible time. Tracktion's process state is still updated beside it
    (the beat still comes through it from the engine's clock) and still compared with the
    engine's, piece by piece. Where a range is split at a tempo change is still found
    through Tracktion's tempo position, until the engine's tempo map finds it (a first try
    at playing each range whole changed what ten songs with tempo changes played). Tests: every live case as before, each piece placed by the engine
    just as by Tracktion, with what plays the same to the bit (`EngineTests.cpp`); the full
    suites.

    15h-5d-3c is done. Where a range is split at a tempo change is found from the engine's
    own tempo map. Tracktion's graph means to split a block at each tempo change in it, but
    its tempo position only ever finds the song's last section (on any other, the next change
    it looks for is past the block's end): so a block is split only where the song's last
    tempo section starts, if that's inside it and the first piece is at least 128 samples
    (a song with no changes has one section, from the start, so the block over the start is
    split there too). The engine does the same for now, so what plays stays the same to the
    bit; splitting at every change is for when the comparisons become reference tests
    (15h-7). Each range's split is still compared with where Tracktion's would have been.
    Tests: every live case's splits the same as Tracktion's, with what plays the same to the
    bit (`EngineTests.cpp`); the full suites.

    15h-5d-3d is done. The beat clips launch on (`Playback::getSyncPoint`) is read from the
    engine's own clock (`BeatClock`), and waiting for the next block (to launch after moving
    the play head) watches it: Tracktion's playback context is read only while the engine
    isn't keeping the clock. Launching, stopping clips and recording from the Session work
    in the engine's terms (`engine::SyncPoint`). Tracktion's process state is still updated
    with each block, as its context still reads it (the punch-in's beat, and its inputs);
    it goes with the context, when the edit does (15h-6), since the inputs' instances, which
    say which inputs record into which tracks, live in it. Tests: as every live case plays,
    the beat read from the engine's clock is the same as Tracktion's context's
    (`EngineTests.cpp`); the full suites.

    15h-5d-2b is done. Whether the song's playing is read from the engine's transport (playing,
    or about to as the next block starts), and while it plays, where the play head is from the
    time the engine has being heard (`LivePlayback::playHeadOf`): not while it's dragged, nor
    for a fifth of a second after it's moved or let go, as Tracktion's transport has it, but
    fresh with every block rather than 25 times a second. Automation writing, the control
    surface and the controls following their curves read it through the song's transport
    (`Playback`). Whether it's recording, and carrying out playing, recording and stopping,
    are still Tracktion's transport's (15h-5d-2c). Tests: as every live case plays, whether
    it's playing is the same as Tracktion's transport has it, and where it is no further
    than a quarter of a second from it (`EngineTests.cpp`); the song transport's cases still
    the same as Tracktion's; the full suites.

    15h-5d-2c-1 is done. The engine sets its own play head up to start
    (`TransportPlan::setUpToPlay`, `TransportPlan::setUpToRecord`, plain C++), on its own
    transport: playing goes at once over what it plays (round the loop in one) from where
    it was planned to; recording is set over its stretch from the pre-roll (with a count-in,
    looping from the start on first; in a loop, the loop, at least a millisecond long, run
    up into from the pre-roll) and waits for the go. Where it starts is taken as the next
    block starts, so it doesn't start a block on. Tracktion's transport is handed this
    (`TransportControl::hostSetsUpPlayHead`, in the transport patch) in place of setting its
    play head itself; it still keeps whether it's playing and recording, gets the inputs
    ready to record, and gives the go (15h-5d-2c-2). Tests: the set-ups (`CoreTests.cpp`);
    in every live case the engine sets the play head up each time it decides where it
    starts, with what plays and records still the same as Tracktion's (`EngineTests.cpp`);
    the full suites.

    15h-5d-2c-2a is done. Where recording punches in is worked out by the engine
    (`TransportPlan::punchIn`, plain C++): the song's clock where it is as the play head's
    set up, moved on to the punch-in by the samples and beats between them as the song's
    tempo map has them; recording that starts while the song plays punches in where it is.
    The clock's the engine's, or Tracktion's context's while the engine's isn't following
    yet (recording rebuilds the song just before it punches in, and the engine's clock
    follows from the first block the engine plays), until the callback's the engine's
    (15h-5d-3).
    Launched clips are lined up with it, and the takes start from it. The engine keeps
    whether the song's recording, from punching in until recording stops, and the song's
    transport reads it from there (`LivePlayback::recordingOf`). Tracktion's transport is
    handed these (`TransportControl::hostPunchesIn`, `hostRecordingStops`, in the transport
    patch) and works out its own alongside, to compare. It still gets the inputs ready to
    record and gives the go (15h-5d-2c-2b). Tests: the punch-ins (`CoreTests.cpp`); in every
    live recording case each punch-in the same as Tracktion's, and whether it's recording
    the same as Tracktion's transport has it whenever it's read (`EngineTests.cpp`); the
    full suites.

    15h-5d-2c-2b is done. The engine gives the go to record: once the inputs are ready, its
    play head starts from the pre-roll as the next block starts, put there again since a
    block may have gone by as they got ready. Tracktion's transport is handed this
    (`TransportControl::hostGoes`, in the transport patch) in place of moving its play head
    and starting it. Which inputs record, and getting them ready, are still Tracktion's
    context's (15h-5d-2c-3). Tests: in every live recording case the engine gives the go
    each time recording starts from stopped, with what's recorded and played still the same
    as Tracktion's (`EngineTests.cpp`); the full suites.

    15h-5d-2c-3 is done. Which inputs record, and onto what, is the engine's say as recording
    starts (`inputs::recordsOnto`, `inputs::recordsAnywhere`, plain C++): an input records onto
    a track where the song has it armed, if it makes recordings at all (an audio input not set
    to record nothing, a MIDI input switched to record, which the input's settings now keep
    too), and onto each track once. Tracktion's context is handed whether each input records
    (`EditPlaybackContext::hostRecordsFrom`, in
    `patches/tracktion_engine-host-chooses-recording-inputs.patch`), and the engine's takes
    pick their tracks the same way; Tracktion's say is worked out alongside, to compare. A
    track's input, and Tracktion's hosted MIDI inputs, the song doesn't have, so they're still
    Tracktion's say. Getting the inputs ready stays with Tracktion's context's instances, until
    the edit's the engine's (15h-6). Tests: the rules (`CoreTests.cpp`); in every live
    recording case whether each input records, and onto what, the same as Tracktion's, with
    what's recorded still the same (`EngineTests.cpp`); the full suites.

    15h-5d-3e is done. The engine's song guest plays each block of the device itself, in
    pieces no longer than the device's blocks: Tracktion's device callback no longer runs on
    the engine. What's still Tracktion's around the songs' blocks it asks for in order
    (`DeviceManager::hostBlockStarting`, `hostPlaysSongs`, `hostBlockEnded`, in
    `patches/tracktion_engine-songs-played-by-host.patch`): the audio file cache and the
    MIDI inputs told a block's starting and when, the songs' playback contexts told too, its
    audio inputs handed the block (their instances still feed Tracktion's graph, for blocks
    the engine declines, and the takes Tracktion still records), and each song's block. The
    engine keeps what reaches the device to numbers (anything else goes silent), as
    Tracktion did for its outputs. Tracktion's extras on that path, which the app never
    used (its own load figures and muting, a processor over the whole output, clipping and
    test tones), are gone from it. Tests: through the pretend device, every block played by
    the engine's guest itself and none through Tracktion's callback, and the song out of the
    device the same to the bit as through Tracktion's hosted interface (`EngineTests.cpp`);
    the full suites.

    What's left of 15h-5d-3: the songs' blocks played by the engine straight from the guest,
    rather than through each playback context (which still updates Tracktion's process state
    and plays its graph for blocks the engine declines), and the MIDI inputs and audio
    inputs read by the engine alone. Both lean on Tracktion's input instances and process
    state, which live in the playback context, so they go with it, when the edit does
    (15h-6).

    15h-6, the edit goes, in these steps. Today Tracktion's edit holds the song and the
    engine sees it through a mirror (`ValueTreeMirror`); about 5,400 uses of Tracktion's
    types are left, most in the adapters and the tests, the rest in the views, mixing,
    routing, takes, the project, the importers and exporters, the control surfaces and the
    links to collaborators and Somewhere.
    - 15h-6a, the mirror turned round: the engine's tree is the song (`OpenSong` owns it,
      changes and undo the engine's), and Tracktion's edit is kept in step from it for
      what still reads Tracktion's objects; what still writes through Tracktion's objects
      comes back to the song as the engine's changes, so there's one song and one undo.
    - 15h-6b, projects opened and saved through `TreeXml` alone, the edit made from the
      song rather than the song from the edit.
    - 15h-6c, the views (the arrangement, Session, detail, mixer, track headers, the device
      panels and plug-in windows) and the selection with no Tracktion types: ids and the
      song's nodes only.
    - 15h-6d, mixing, routing, takes, comping, freezing and bouncing, and the drum and
      modulator tools, through the engine's edits alone.
    - 15h-6e, playing and recording with no playback context: the engine's song guest plays
      each song straight from the engine, the inputs (audio and MIDI) read by the engine
      alone, the transport and takes with no Tracktion instances; what's left of 15h-5d-3.
    - 15h-6f, hosting plug-ins with no Tracktion plug-in wrapped round the engine's: the
      devices and hosted plug-ins the song's alone.
    - 15h-6g, the importers and exporters, the control surfaces, collaboration and the link
      to Somewhere with no Tracktion types.
    - 15h-6h, no edit made: the tests that still build songs through Tracktion's objects
      build them through the engine's edits (keeping Tracktion's runs only as the
      comparison, until 15h-7), and nothing else makes an edit.

    **What's left, measured (from 17 December 2026).** Until now 15h has moved the work to
    the engine (playing, recording, undo, devices, presets) while Tracktion's edit stayed
    and adapters kept it in step, so the uses of Tracktion's types in Elsewhere's code
    haven't fallen: 3,212 in the app when step 15 began (7 December), 3,526 now, and 2,850
    in the tests. From here every step takes uses away and says how many: each pull request
    gives the count for its area before and after (whole `te::` names in `src`, the tests
    counted apart). An area is done when its count is nought. The areas, in the order
    they're taken, with their counts on 17 December:

    | Area | Uses | Part |
    |---|---|---|
    | Views and app UI (arrangement, Session, detail, mixer, headers, windows, selection) | 420 | 15h-6c |
    | Mixing, routing, takes, comping, mastering, drums, modulators | 349 | 15h-6d |
    | Importers, exporters, control surfaces, the link to Somewhere, collaboration | 278 | 15h-6g |
    | App shell, project and playing (`Main`, `MainComponent`, `Project`, `Playback`) | 248 | 15h-6g |
    | Device and control adapters (the wrapper round each device) | 494 | 15h-6f-7 |
    | Rendering and files | 180 | 15h-6e |
    | Playback and recording (the playback context, inputs, launching) | 784 | 15h-6e |
    | The bridge to Tracktion's edit (`EditSongWriter`, the mirror, `SongFromEdit`, ids) | 773 | 15h-6a, 6b |
    | Tests, which become reference tests | 2,850 | 15h-6h, 15h-7 |

    15h-6c-1: a closed group's overview is drawn from the song (its tracks' clips, mutes,
    notes and levels from their nodes); only which file an audio clip plays is still asked
    of Tracktion, through the waveform's adapter (`waveformOf`, `showsClipAtSongSpeed`).
    Views 420 to 410; the app 3,526 to 3,518. Tests: "group overview from the song".

    15h-6c-2: a clip on the timeline draws its waveform, level and fades from its node, works
    out a drag's times from the song's tempo, and mutes and deletes by id. The waveform's file
    comes through the adapter (`waveformOf`, `followClipFile`). Views 410 to 403; the app
    3,518 to 3,512. Tests: "clip drawn from the song".

    15h-6c-3: a clip's copy is made by the song (`song::duplicateClip`: the clip cloned with
    ids of its own onto its track) for an Alt-drag, the clip menu's Duplicate, and a clip
    dragged in from the clip list, found by its id. Views 403 to 394; the app 3,512 to 3,503.
    Tests: "clip duplicated by the song".

    15h-6c-4: the clip menu's Warp, Reverse and Normalize work from the song by id
    (`song::setAutoTempo`, `song::setReversed`; the clips to normalize are this one and the
    other audio clips selected with it, by the selection's ids). Views 394 to 390; the app
    3,503 to 3,499. Tests: "clip warped by the song".

    15h-6c-5: a track's lane keeps only its id: what kind of track it is, whether it's a drum
    track or playing its Session clips (`song::Track::playsSessionClips`), where the playhead
    goes, and a file dropped on it (handed on by the track's id) come from the song. Making a
    drum section or a MIDI clip on a double-click still goes to Tracktion's track by the id.
    Views 390 to 381; the app 3,499 to 3,489. Tests: "lane by id".

    15h-6c-6: what the views remember of each track (closed groups, automation and take lanes
    open, track heights) is kept by the track's id, and the arrangement's rows are made from
    the song's tracks by id. Views 381 to 362; the app 3,489 to 3,470. Tests: the
    arrangement's, takes' and automation lanes' checks, as they were.

    15h-6c-7: the focused track is kept by its id (none once the track's gone, and back if
    that's undone), and Tracktion's track for it is asked for only where it's still needed;
    the views' selection helpers that handed out Tracktion's tracks and clips are gone.
    Views 362 to 356; the app 3,470 to 3,464. Tests: "focus by id".

    15h-6c-8: the Session view launches, stops and shares by the song's ids: the engine's
    launching takes a clip's or a track's id (`Launching::launch`, `stop`, `stopTrack`,
    `stopAll`, `launchScene`, `statusOf` on the open song), and another player's action is
    applied by its track's id and slot, from the song. Views 356 to 337 (playback 784 to 785,
    for the id calls); the app 3,464 to 3,446. Tests: "launching by id".

    15h-6c-9: the colour menu, how a track is described to screen readers, and what a track
    drag carries are only by id; the clip menu's colour goes by its track's id. The versions
    on Tracktion's tracks are kept only in the tests, as the references those checks compare
    against. Views 337 to 315; the app 3,446 to 3,424 (tests 2,889 to 2,900, for the
    references). Tests: "track list", "headers", "track menus", as they were.

    15h-6c-10: a track's header keeps only its id: what kind of track it is and whether it's
    playing its Session clips come from the song, and "Back to Arrangement" goes by the
    track's id (`Launching::backToArrangement` on the open song). Views 315 to 309; the app
    3,424 to 3,419. Tests: "headers", as they were.

    15h-6c-11: Shuffle and Spot work only on the song: the versions of Shuffle's edits on
    Tracktion's clips are kept only in the tests, as the references the "shuffle" checks
    compare against, and Spot reads and writes bars by the song's tempo map. Views 309 to 283;
    the app 3,419 to 3,393 (tests 2,900 to 2,924, for the references). Tests: "shuffle",
    "audio selection", as they were.

    15h-6c-12: a Session slot makes, copies and deletes its clip by id: the edits adapter takes
    the open song's ids for taking a clip out, making a MIDI clip on a track or in a slot,
    looping a clip over its beats, and copying a clip onto a track (`edits::removeClip`,
    `insertMIDIClip`, `setLoopRangeBeats`, `copyClipOnto`), finding Tracktion's clips inside.
    Shuffle's delete takes clips out the same way. Views 283 to 276; the bridge up by the
    adapter's 12, so the app 3,393 to 3,398. Tests: "session view", as it was.

    15h-6c-13: a double-click on a lane makes its one-bar MIDI clip by the track's id
    (`edits::insertMIDIClip` on the open song) and selects it by id. Tests: "lane by id"
    now makes one, checking where it is, that it's selected and the step's name. Views 276
    to 274; the app 3,398 to 3,396.

    15h-6c-14: the clip menu splits and loops by the clip's id: the edits adapter takes the
    open song's ids for splitting a clip, whether it can loop and does, and looping it over
    what it plays or stopping (`edits::splitClip`, `canLoop`, `isLooping`, `setLooping`).
    Views 274 to 271; the bridge 785 to 788; the app as it was, 3,396. Tests: "clip menu by
    id" (new: 120 steps of splitting, looping and undoing, by id on one song and Tracktion's
    way on its twin, the songs the same each step).

    15h-6c-15: a clip on the timeline keeps only its id: a drum section is drawn from the song
    (its label, its settings, and the note map of its track, from the track's chosen layout
    or its first instrument: `DrumTrack::noteMapFor` on the song's track), and the beats an
    audio clip's file holds come from the adapter (`edits::fileBeats`). Views 271 to 269; the
    bridge 788 to 789; the app 3,396 to 3,395. Tests: "drum map from the song" (new: 9 cases
    of chosen layouts and instruments, the same as from Tracktion's track).

    15h-6c-16: the audio panel and the sample editor go by the clip's id: its own file, that
    file's waveform, length and sample rate (`originalFileOf`, `originalWaveformOf`,
    `originalFileSeconds`, `originalFileSampleRate`), its transients (`transientsOf` on the
    open song), and looping off (`edits::setLooping`). A waveform draws a stretch given in
    seconds. Views 269 to 259; the adapters 8 up (devices) and 1 (files); the app 3,395 to
    3,394. Tests: "audio editors", "warp markers", as they were.

    15h-6c-17: the piano roll auditions a note on its clip's track by id
    (`SongInputs::playIntoTrack`), and the device chain lists a track's LFOs from the song
    (`Modulators::lfosOf`). Views 259 to 253; the adapters 1 up; the app 3,394 to 3,389.
    Tests: "lfos from the song" (new: a track's LFOs, added and undone, as Tracktion's track
    has them, on every track).

    15h-6c-18: an automation lane holds the control it shows (a `SongControl`, by the
    device's id and the control's, from `EditViewState::controlFor`), found again only when
    the choice changes or its device goes or comes back as another (`SongControl::isCurrent`).
    The control gives the span it's drawn over, keeps a value to its steps, and starts or
    ends its curve with its first or last point (`valueRange`, `snap`, `addPoint`,
    `removePoint`); the lane's header names it from the song (the device's name, a send's
    bus). Views 253 to 248; the adapters 2 up; the app 3,389 to 3,386. Tests: "automation
    and take lanes", as they were.

    15h-6c-19: a mixer strip keeps only its track's id: what kind of track it is comes from
    the song, its EQ screen finds the first EQ among the song's devices and keeps the
    engine's device while it shows it (`MixerEqThumb::findEq` on the open song), and the
    device menu adds by the track's id, telling the device's id (`PluginMenu::addToTrack`,
    `showForTrack` on the open song), for the strip, the track header and the device chain.
    Views 248 to 236; the app 3,386 to 3,374. Tests: "eq screen by id" (new); "mixer",
    "headers", "device chain", as they were.

    15h-6c-20: leftovers in the views: a clip dragged to another track moves by the ids
    (`edits::moveClip` on the open song); a clip's waveform is drawn by seconds; the mixer
    and the track menu go by the focused track's id; and `EditViewState` no longer finds
    Tracktion's parameter for a lane or a height by Tracktion's track. Views 236 to 227; the
    adapters 3 up; the app 3,374 to 3,368. Tests: "arrangement", "mixer", as they were.

    15h-6c-21: the audio editor by id: it splits a clip on the open song, reverses one on the
    song, and draws each clip's waveform from the clip on the song (its file followed as it's
    stretched again, its offset, speed and gain from the song). Views 227 to 220; the app
    3,368 to 3,362. Tests: "audio edit", "audio selection", "transient", as they were. With it,
    the arrangement check logs where each of the engine's undo steps begins, to find what
    sometimes starts one with no name as a clip's added (`EditHistory::onTransactionBegun`).

    15h-6c-22: the automation menu and the control a lane starts on, from the song by ids
    (`Automation::addParameterItems` and `defaultChoice` on the open song): a track's fader's
    volume and pan, its sends' levels and each other device's controls, a dot after one that
    has points in the song. Views 220 to 210; the app 3,362 to 3,353. Tests: "automation
    menu from the song" (new: 160 menus, 5,268 items, and the first control, as on
    Tracktion's tracks).

    With it, the engine's history keeps Tracktion's reorder of a track's clips with the step
    it follows. After a step that adds a clip out of order, Tracktion moves it into place
    from a message, through the UndoManager; when Tracktion's timer had already closed the
    step, the moves became an undo step of their own with no name (the arrangement check's
    flake at step 659), and undoing it only put the clips out of order. A step begun with no
    name whose first change is a reorder now goes on in the step before
    (`History::continueLastTransaction`). Tests: "undo reorder" (new; fails without it).

    The views area stops at 210 for now. What's left goes with other parts: hosting
    plug-ins (their windows, menus, presets, scanning: about 90), recording into Session
    slots and capturing MIDI (recording), the README's demo song (Showcase, a tool), and
    Tracktion's track overloads still used by other areas.

    15h-6d-1: the app's own commands by id: Delete, Duplicate and Split on the selection, and
    Up and Down through the shown tracks (from the song, then the master), with new
    `edits::duplicateClip`, `setClipStart`, `deleteTrack` and `duplicateTrack` on the open
    song. (MainComponent is counted with mixing, by its name.) Mixing 348 to 341; the bridge
    up 2; the app 3,353 to 3,348. Tests: "shell edits by id" (new: 30 lists of shown tracks
    through groups, hidden tracks and closed groups, the same as from Tracktion's tracks; a
    clip and a track duplicated, a track taken out).

    15h-6d-2: New MIDI Track and New Audio Track by id (`NewTrack::add`, `src/NewTrack.h`).
    The track goes after the focused one (or the last top-level track that isn't a return),
    from the song: its name and colour by where it is among the tracks that play clips, a
    slot for each scene and a send for each return, as song writes in the same step. The
    instrument goes on through `edits::addDevice` by id; an audio track's free mono input
    through `SongInputs::giveFreeMonoInput`. `MainComponent::addTrack` and
    `getLastNonReturnTrack` return ids, and Auto arm follows the focused track by id (an
    instrument from the song's devices). Mixing 341 to 331; the app 3,348 to 3,340. Tests:
    "new track by id" (new: 40 steps against the Tracktion version kept in the tests, with
    returns and groups, on an engine with the pretend interface's inputs; it fails with the
    input left out).

    15h-6d-3: Insert Return Track by id (`Mixing::createReturnTrack (OpenSong&)`). The
    first free bus's return goes at the end of the tracks, named for its bus, from the
    song: the bus it returns (kept out of the undo, as before), its name and colour, and a
    send to it on every other track. Its return and its Reverb or Tape Echo, set fully wet,
    go on by id; the bus's name is still Tracktion's (`edits::setAuxBusName`), which its
    sends and return show. The Tracktion versions of return tracks, solo and meters, used
    only by the checks now, move to `src/MixingTracktionTests.h`. Mixing 331 to 316; the
    app 3,340 to 3,325. Tests: "return track by id" (new: 30 steps and 12 undos against
    Tracktion's way, with new tracks and groups; it fails with the return left dry).

    15h-6d-4: Group, Ungroup and moving tracks by id. `Mixing::groupTracks`, `ungroup` and
    `moveTracks` on the open song work out from the song which tracks go where (on-screen
    order, the group's place, its name and colour as the first track's) and keep the sends
    right: a track that joins a group sends through it, one that leaves gets its own back.
    The moves and the sends taken off still go through the bridge by id (`edits::moveTrack`,
    `moveTracks`, `removeSends`, `ensureSends`, `insertNewFolder`), which tidies what Tracktion
    holds for a send that goes. Group no longer opens an empty step when it's given only
    returns. The demo song and the dev tools group by id; the Tracktion versions move to the
    checks' `MixingTracktionTests.h`. Mixing 316 to 292; the bridge up 2; views up 1 (the
    demo song's lookup); the app 3,325 to 3,304. Tests: "groups by id" (new: 46 random steps
    of grouping, ungrouping and moving tracks with returns, and 20 undos, against Tracktion's
    way; it fails when grouped tracks keep their sends).

    15h-6d-5: routing by id. New Bus makes its track from the song (`Routing::createBus
    (OpenSong&)`): "Bus", "Bus 2"... after the last top-level track that isn't a return,
    grey, marked a bus (out of the undo, as before), with a send for each return. Export
    finds a bus's stem by whether any track plays into it, from the song (`Routing::isFed`).
    The dev tools key and route by id through `SongMixer`. Routing's Tracktion versions
    (inputs, `dependsOn`, outputs, sidechains), used only by the checks now, move to
    `src/RoutingTracktionTests.h`; `Routing.h` has no Tracktion left. Mixing 292 to 251; the
    app 3,304 to 3,263. Tests: "buses by id" (new: 40 random steps of buses, new tracks,
    groups and outputs, and 15 undos, against Tracktion's way, failing with the bus left
    unmarked; and 1,734 answers of whether a track is fed, the same as Tracktion's feeders).

    15h-6d-6: the rest of `Mixing.h` by id, which has no Tracktion left. The phone's fader
    and pan (shown and moved) are the track's fader by id (`SongMixer::volumeOf`, `panOf`),
    not the master's, as before; its fader gesture is a step on the song. The dev tools turn
    sends up and make one pre-fader by id. Tracks made by import, bounce and Somewhere's
    beats get their sends through the bridge directly, and a return is known by
    `engine::returnBusOf`. The Tracktion versions (sends, pre-fader, the fader found on a
    track) move to `MixingTracktionTests.h`. Mixing 251 to 231; the app shell down 1; the
    app 3,263 to 3,242. Tests: "phone fader by id" (new: 56 tracks, submixes, plain groups,
    returns and the master, the same fader and pan as Tracktion's track found).

    15h-6d-7: takes by id. A take's file is found from the song's "source", and a file's
    "source" written, through the bridge (`edits::fileFromSource`, `sourceForFile`).
    `Takes::addTake` writes the take into the song; a comp clears its stretch and puts the
    take's clip in by id (`edits::deleteRegion`, `insertWaveClip` on the open song). A
    recording just finished is made into takes by its clip's id, from the song: the passes a
    loop recording holds, or its own file. The take lanes draw each take's waveform from its
    file (`engine::waveformOfFile`), in seconds. The dev tools' takes are by id, and
    Tracktion's versions move to the checks' `TakesTracktionTests.h`. Mixing 231 to 197; the
    bridge up 9; the adapters up 1; the app 3,242 to 3,218. Tests: "takes by id" (new: 50
    random steps of takes added, comped, used whole, taken off and made from recordings, in
    two projects, and 20 undos, against Tracktion's way, failing with a comp's offset
    nudged; and 667 answers of which parts of a take are on the track, the same as
    Tracktion's clips say).

    15h-6d-8: songs added to an album by id. `Mastering::addSong` on the open song puts a
    track after the last song (or whatever's at the top of the album), names and colours it,
    points it at its project, gives it its gap and its own mastering chain at the album's
    loudness, and moves it into place, all part of the step being made. The album view's Add
    Songs and the dev tools add by id, and Tracktion's versions of adding, moving, spacing,
    pointing elsewhere and the album's loudness move to the checks'
    `MasteringTracktionTests.h`. Mixing 197 to 181; the app 3,218 to 3,202. Tests: "album"
    (now with 28 songs added among its 300 steps, at the end or in a place in the order, the
    whole song the same as Tracktion's way to a billionth of a second; failing with a song's
    colour nudged).

    15h-6d-9: the album's renders, loudness and export by id. `Mastering::Album` works on the
    open song: it finds each song's project, its render (the file its clip plays, through
    the bridge) and when it was rendered from the song, renders the ones that changed, puts
    each finished render on its track (a new clip, or the clip's file, offset and length
    replaced), and keeps its measurements on the song without making steps to undo. Matching
    loudness sets each song's chain and the album's by the device's id. The album's export is
    planned from the song, and a new mastering project is made by id (with the bridge's new
    `edits::addMasterDevice`). What's left of Tracktion in `Mastering.h` is opening a song's
    own project to render it. Tracktion's versions move to the checks'
    `MasteringTracktionTests.h`. Mixing 181 to 119; the app 3,202 to 3,140. Tests: "album"
    (now with 37 renders put on songs among its 300 steps, the whole song the same as
    Tracktion's way; failing with a render's length nudged by a millisecond) and the
    mastering tests (the album rendered, measured, matched, rendered again and relinked
    through the song, and its export planned from the song as Tracktion's way planned it).

    15h-6d-10: imports by id. A new `Imports.h` brings files into the song by id: onto a
    track at a time (audio copied into the project; MIDI made into a clip through the
    bridge's new `edits::insertMidiFile`), as new tracks (stems: named, coloured, with their
    slots and sends, the files that couldn't be read taken out again), into a Session slot
    (in place of what was there; audio loops follow the tempo), and a take recorded on a
    paired phone (onto that phone's own track, at the beat it started). The bridge's
    `insertWaveClip` on the open song takes a slot as well as a track. The main window's
    drops, Import, the phone's samples and takes, a new project's first tracks and the first
    focus work on the song by id; Tracktion's versions move to the checks'
    `ImportsTracktionTests.h`. Mixing (which counts the main window) 119 to 88; the bridge up
    1; the app 3,140 to 3,110. Tests: "imports by id" (new: 60 random steps of files onto
    tracks, new tracks, slots, phone takes and undos in two copies of a project, the whole
    song the same as Tracktion's way, and the clips, tracks, unread files and names they give
    back the same; failing with an import nudged by a millisecond).

    15h-6d-11: the drum track by id. `DrumTrack.h` works on the song: a section's notes are
    made again from its settings, its place and the track's kit (`regenerate`), a section is
    made between two beats (`createSection`, with its own seed or one given) and made an
    ordinary MIDI clip (`convertToMidi`, its settings taken away last first, so an undo puts
    them back as they were). The new `DrumTrack::SongWatcher` listens to the song in place of
    Tracktion's tree: a section's settings, place or length, the track's kit notes, an
    instrument added or taken off and a tempo or time signature change make its notes again
    (from the tempo as the song has it then: what's kept from Tracktion's tree may not have
    heard of the change yet), joining the step being made, or not as a step for a
    collaborator's change, and never during an undo. A fix in `EditHistory::EngineEdit`: an
    edit made in answer to another, by something listening to the song (which hears a change
    before the history does), no longer uses up the other's mark as the engine's own edit,
    which had left the first change out of the step. New Drum Track, a section drawn or
    double-clicked in the arrangement, the section editor's kit notes and Convert to MIDI,
    the showcase song and the dev tools work by id; Tracktion's versions move to the checks'
    `DrumTrackTracktionTests.h`. Mixing 88 to 54; views 211 to 210; the app 3,110 to 3,075.
    Tests: "drum sections" (its by-id side now made again by the engine's watcher on the
    song, and with sections moved and resized, tempo and time signature changes and new
    sections among its 300 steps, the whole song the same as Tracktion's way; failing with
    a section's notes nudged).

    15h-6d-12: modulators by id. `Modulators.h` works on the song: an LFO's waves and the
    lengths its rate can be given in are the engine's own (`engine::Lfo`), it's kept centred
    through its SongModulator's controls, and `addLFO (song, track)` puts one on a track by
    id (through the new bridge `edits::insertModulator (OpenSong&, track, type, index)`),
    returning its id. The LFO panel's wave display reads its controls from the song and
    where it is now from `SongModulator::now()` (the engine's, or Tracktion's when the engine
    isn't playing it). A SongModulator keeps Tracktion's modulator alive while it's held, so
    a panel's knobs stay safe to read between an LFO being deleted and the panel letting go
    (what the panel's own hold on it did before). The device menu's LFO, and the dev tools,
    add by id. Tracktion's versions move to the checks' `ModulatorsTracktionTests.h`.
    Mixing 54 to 28; device and control adapters 512 to 514; the app 3,075 to 3,051.
    Tests: "modulators" (its LFOs added by id on the song's side, the song the same as
    Tracktion's way through 300 steps; failing with a new LFO's depth nudged).

    15h-6d-13: tab to transient and Normalize's parts by id. `Transients.h` finds the next
    or previous hit on one of the song's tracks by id, from its clips' places, offsets and
    speeds in the song (clips that follow the tempo still have none), with the transients
    of each clip's file from `engine::transientsOf (OpenSong&, clip)`. A `Normalise::Part` is
    a clip by id and a range of the song: its gain and track are read from the song, and
    where it's read from the new `engine::clipAudioOf` (the file the clip plays and how fast:
    a warped or looped clip plays a file made for it, which Tracktion makes until 15h) and
    `engine::audioReaderFor`. The audio editor's Normalize and the clip and track menus' work
    on parts by id. Tracktion's versions move to the checks' `TransientsTracktionTests.h` and
    `NormaliseTracktionTests.h`. Mixing 28 to 20; views 210 to 209; device and control
    adapters 514 to 516; the app 3,051 to 3,044. Tests: "transients by id" (12 arrangements
    of clips placed, trimmed, sped up, slowed down and following the tempo: 960 tabs to the
    next or previous hit the same as Tracktion's way, to a nanosecond, as the song reads its
    places from their text; 452 parts of clips read from the same samples; failing with a
    clip's offset nudged by a millisecond on either side).

    15h-6d-14: recordings heard and the album's waveforms by id. `Playback::Watch` tells the
    app of a recording finishing with its track or slot and the clips it made by id, so the
    take recorder (`Takes::Recorder`) makes takes from them without Tracktion's clips. The
    album view draws each song's render from the clip's own file by id
    (`engine::originalFileOf`, `engine::waveformOfFile`), moves the play head through
    `Playback (song)`, and knows its own file from the new `Mastering::fileOf`; it no longer
    holds Tracktion's edit. Mixing 20 to 11; app shell 248 to 246; the app 3,044 to 3,033.
    What's left in the mixing area is Tracktion's engine handed to MainComponent, the
    reference device placed after the master meter, the phone's beats built on Tracktion's
    tracks (SomewhereBeat, with the importers) and the album's renders of songs loaded as
    Tracktion edits (with rendering). Tests: the live recording checks now also ask that the
    clips heard by id are found in the song as from Tracktion (34 cases; failing when the
    watch hands on the track's id in place of its clips').

    15h-6g-1: the phone's beats built by id. `SomewhereBeat::build` makes a beat's tracks in
    the song after a track's id: each new track named, coloured, with its slots and sends;
    the drum track marked and given its Drums device with the beat's pad sounds; the keys
    played by the phone's synth on its patch, with the controls Somewhere moved and its pad
    (and Haze's wear); the MIDI files lasting the whole beat; the stems as exported (no
    warping, no fades); and whichever version doesn't play muted. It hands back the tracks
    by id. A beat sent again from the phone takes its old tracks' place by id, and each of
    its tracks gets its Somewhere Control by id (`SomewhereControlDevice::findOrAddTo (song,
    track)`). Tracktion's way moves to the checks' `SomewhereBeatTracktionTests.h`. Importers
    278 to 255; mixing 11 to 7; the app 3,033 to 3,006. Tests: the project audio tests build
    each of their eight beats (drums, mixed and split keys, Haze alone and beside a sampled
    sound, Poly and Mono, a beat with its own sounds, a rendered beat) into two copies of a
    project, into an empty song and then after it, Tracktion's way and by id, and the songs
    come out the same (a new Haze's tape serial aside, which is its own every time by
    design); failing with a synth's patch nudged.

    15h-6g-2: the phone's remote by id. What the remote reads and changes is
    `SomewhereRemote.h`, by id. It reads the selected track's name, colour, fader, pan,
    switches and devices with their knobs, the two controls its Chaos pad moves, and the
    tracks its FX pad can play. It changes the mute, solo and arm switches, turns devices on
    and off, turns knobs, moves the Chaos pad, and gives a track its Somewhere Control (first
    of the track's devices, before the fader, as before). The phone's notes go to the
    selected instrument track through `SongInputs::giveOnlyTo`, and the Haze wear the phone
    and Elsewhere share is found by id. A track with no name of its own is shown "Track 2",
    and the tempo track "Global", as Elsewhere's track headers show them. Left in
    `SomewhereLink.h` are the phone's MIDI input and its monitor's audio callback, which go
    with the device adapters. Tracktion's way moves to the checks'
    `SomewhereRemoteTracktionTests.h`. Checked on two copies of each of the eight beats the
    project audio tests build: every track reads the same both ways, the track lists match,
    and the songs come out the same after each audio track has had its switches flipped, a
    device turned off, a knob turned, the Chaos pad moved and (every other track) the FX pad
    played; failing with the by-id solo switch made to mute.

    15h-6g-3: the old upgrades' Tracktion halves move to the checks. Opening a song saved
    before Elsewhere had its own effects, or one another app made, has gone through the
    engine's own upgrades (`engine::upgrades`) for some time; the app's sources still held
    the upgrades as they were done on Tracktion's tree and edit, which only the checks use
    to compare against. They move to `OldEffectsTracktionTests.cpp` and
    `ImportedFeaturesTracktionTests.cpp`, with `sameAsBefore` and `keysSameAsBefore`
    declared in headers of their own; `OldEffects.cpp` and `ImportedFeatures.cpp` keep what
    the app runs. The checks are unchanged.

    15h-6g-4: songs from other apps imported by id. Each importer (DAWproject, and Cubase
    and Ableton Live through it, Pro Tools and AAF) reads its file as before and makes the
    song through a `SessionImport::Builder`: the tempo and time signatures, tracks and groups
    with their names, colours, faders, mute and solo, MIDI clips and their notes, audio
    clips (played at a speed, or warped to points) with their fades, gain and pitch, and the
    finishing touches (a synth for MIDI tracks, clip slots, sends). The app's `SongBuilder`
    makes them in the song, by id; three new adapters cover a track made inside a group, a
    clip's play speed and warping a clip to points. The DAWproject reader keeps every track
    and clip by id, so its audio is placed track by track in the order the tracks were made
    rather than the order they happened to be in memory. Measuring the mix's headroom stays
    with rendering. The checks build with a `TracktionBuilder`, the old code as it was
    (`SessionImportTracktionTests.h`), and import each session into two copies of one new
    project, Tracktion's way and by id: the DAWproject, Cubase and Ableton Live fixtures and
    ptformat's sample Pro Tools sessions come out the same, and the summaries match. Left
    out of the comparison: the transport's start and loop points, which Tracktion's tempo
    change rewrote where they already were. The AAF check runs where its
    fixture is made. Failing with the by-id fade-in doubled.

    15h-6g-5: what an export writes, chosen by id. Which tracks get a stem (heard, not muted,
    soloed when anything is, not playing into another track or to nothing, and with clips,
    a return's sends or tracks playing in), which tracks a render keeps silent because they
    play to nothing, and the stretch it covers (the loop, or the song to its end) are read
    from the song and its routing. The Export dialog, Export Several Projects and the
    exports' checks plan through the open song; rendering is still planned on Tracktion's
    edit. The checks plan each export both ways (`ExportTracktionTests.h`): the same stems,
    silent tracks and range every time, a soloed track and one playing to nothing among them,
    and the routing suite's buses and submixes too. Failing with the by-id solo ignored.

    15h-6g-6: the app's track helpers on Tracktion's tracks leave `Common.h`. What the app
    still asked of them goes by id: going back to the Arrangement on every track (the
    transport's button), whether any track plays its Session clips, and a time as bars and
    beats (the transport and the audio editor), all from the song. Whether a device is one
    Elsewhere keeps at a chain's end (the fader, the meter, the live tap) is read from its
    type. The input recording onto a track, which only the recording fallbacks still use, is
    the recording adapter's (`Recording::inputOnTrack`). The rest (arming, routing the MIDI
    inputs, a track's inputs, its devices) were used only by the checks, which build songs
    through Tracktion's objects until they're reference tests, so they move to
    `EngineHelpersTracktionTests.h`. App shell 246 to 204. Tests: the full suites.

    15h-6g-7: the control surface's loop and punch by the engine. Setting the loop's in and
    out points where the play head is, jumping to them, and turning looping and punching in
    on and off now go through the engine's transport (`Playback`), as the app's own buttons
    do, not Tracktion's app functions: a loop end set keeps the other, or moves it where it's
    crossed over, as before; a recording stops before punching's changed. The surface's other
    commands still go through Tracktion's app functions for now: the views' (zooming,
    scrolling, the screens), which the app answers, and the song's that still need
    Tracktion's objects or the app's own command (undo, the click, the clipboard, freezing,
    markers and tempo changes inserted). Surfaces 126 to 120; the app 3,217 to 3,211 (the
    two steps before this said the count was unchanged at 3,208; it was 3,213 to 3,217,
    from the engine's guest put in for a device already playing). Tests: the desk's 300
    steps against Tracktion's surface (failing with punching left alone, at its 29th step),
    the full suites.

    15h-6g-8: the control surface's marker buttons by the song. The previous and next marker
    go to the song's marker more than a millisecond before or after the play head
    (`song::markerBefore` and `markerAfter`), staying put with none, as before. Surfaces 120
    to 118; the app 3,211 to 3,209. The desk's steps now press the marker buttons too (they
    weren't among its buttons) and compare where the play head is whenever neither song
    plays, which turned up two things that aren't the engine's to match: a jog snapped down
    to the millisecond leaves Tracktion's play head a millisecond short (it rounds 0.95 s
    down to 0.949, from the double just under 0.95), and Tracktion's surface keeps looping
    and punching in on together, where the app's buttons, and so the engine's surface since
    15h-6g-7, turn each other off. The check counts both and puts Tracktion's song where the
    engine's is, so the steps after them are compared alike. Tests: the desk's 300 steps
    (failing with the markers' directions swapped, at its 53rd step), the full suites.

    15h-6f-7a: the reference (the song to compare the mix with) found and put on the master by
    the song. `Mastering::referenceOf` finds it among the song's master devices and asks the
    song's devices for it by id (`SongDevices::findDevice`), not by looking through
    Tracktion's master plug-ins for one; `Mastering::addReference` puts it on with the
    engine's edits (`edits::addMasterDevice`), after the master's other devices and just
    before its meter, as before, in a step of the song's own. The app 3,209 to 3,208.
    Tests: "Reference on the master, by the song" (new; failing with the reference put
    after the meter), the full suites.

    15h-6f-7b: Somewhere Control found and put on a track by the song alone. The app already
    used `SomewhereControlDevice::findOrAddTo (OpenSong&, track)`; its versions on Tracktion's
    tracks and plug-ins were left for the checks, so they move to the remote's Tracktion
    checks (`SomewhereRemoteTracktionTests.h`), and the device checks ask the song's. The app
    3,208 to 3,206. Tests: "a track gets one Somewhere Control" and "it goes after the track's
    devices, before the fader" by the song (failing with the control put after the fader),
    the full suites.

    15h-6f-7c: a device's presets by its id. Saving, listing and loading them were asked of
    Tracktion's plug-in; the views now ask the song's device (`SongDevice`), and a device's own
    panel its host (`DeviceHost::preset`, `putPreset`, `presetFolder`), both made in one place
    (`engine/adapters/DevicePresets`). Tracktion's plug-in is asked only for what the engine
    keeps no device for. The EQ's Save as Preset and the reference's file chooser held the
    plug-in while their dialog was open; they find the device again by its id once it's
    answered (`DeviceHost::finder`), so nothing's done to one that has gone. The device panel,
    the demo song and the release pictures find their devices by the song too. The special
    case for Tracktion's 4OSC and Sampler goes: a project opens with neither (`OldEffects`).
    Tests: "presets by the engine", asked of the song's device and of the device's own host
    (the same file, put back the same, another kind's refused, none for a device taken out);
    "a preset puts the plug-in's settings back", new, for a CLAP, VST3 and Audio Unit plug-in
    (each failing with its part of the step taken out); the full suites.
    That check found the VST3 host showing the old values after a preset: a plug-in that's
    playing can take a loaded state only as its next block plays, and not say so, and its
    controller was given the state before that. It's given it again once the block's played
    (`vst3/Vst3Plugin`, `syncController`).

    15h-6f-7d: devices' windows by the song. A window finds its device, the device's controls
    and where it was left by the device's id in the song; the grid of knobs shown for a device
    with no panel works `SongControl`s, not Tracktion's parameters, showing each where the
    engine plays it. A drag on one is now a step to undo of its own (it joined whatever step
    was last, and undoing it undid that too). The window still holds Tracktion's plug-in to
    hear of it going, for a hosted plug-in's editor and for its copy of the window's place.
    Tests: "a device with no panel shows a knob for each control" (new; failing with a drag
    joining the last step, and with the place not read), the device chain's 300 steps, the
    full suites.

    15h-6f-7e: no device found from Tracktion's plug-in in the app. Whether the engine moves a
    control asks whether its plug-in shows an engine's device (`ProcessorPlugin`), and where a
    control's shown as it plays no longer goes through the live song for the devices and faders
    the engine keeps: `SongControl` already reads the engine's own control, so those ways went
    unused; only a plug-in Tracktion hosts, behind the fallback, is asked. `deviceOf` and
    `findDevice` move to the checks (`DevicePluginTracktionTests.h`). Tests: "device controls",
    each of the 537 now also shown where the engine plays it with Tracktion's left elsewhere,
    and moved by the engine (each failing with its part taken out), the full suites.

    15h-6h-1: the song edits only the checks still make on Tracktion's objects leave the app.
    With the views, menus and imports editing by the song's ids, 30 of the edits
    `EditSongWriter.h` had for a track, clip, note, curve, tempo or device of Tracktion's had
    no caller left but the checks (the build itself says so: with each marked, every caller
    was listed). They move, as they were, to `EditSongWriterTracktionTests.h`, where the
    checks still compare them with Tracktion's own. One nothing called
    (`insertClipCopy`) is gone, and with it the case of a copy from a clip slot, which a split
    already refuses. Test runs can each have their own settings and temporary files
    (`ELSEWHERE_TEST_FOLDER=2` for "Elsewhere Test 2"), so suites can run side by side. The
    app's `te::` count: 3,201 to 3,096. Tests: the full suites.

    15h-6e, playing and recording with no playback context, planned (18 December 2026). The
    engine already plays each song's blocks, keeps its clock, play head and timing, makes the
    transport's decisions, reads the audio inputs and feeds the takes; Tracktion's playback
    context still hosts all of that. It alone still builds the song's graph (the engine's
    song is made inside Tracktion's graph build), owns the input instances every take starts
    through, does a few chores each block (the file cache, the MIDI clock, each input's
    block), plays the blocks the engine declines, and owns the transport's state. The steps,
    each with Tracktion's way kept for the checks:
    - 15h-6e-1, a track's clips go quiet while something records over them by a flag the
      takes keep (`Recording::ClipsMuting`), not by asking the inputs as it plays.
    - 15h-6e-2, the chores each block done by the engine's guest, not the contexts.
    - 15h-6e-3, blocks split at loops and jumps by the engine's transport alone.
    - 15h-6e-4, MIDI inputs played and recorded with no receiver in Tracktion's graph.
    - 15h-6e-5, the song built from the song and its inputs, not inside Tracktion's build.
    - 15h-6e-6, the guest plays each song itself, with no context in between.
    - 15h-6e-7, the transport the engine's, Tracktion's kept in step for what still reads it.
    - 15h-6e-8 and -9, audio and MIDI takes started and kept with no input instances.
    - 15h-6e-10, Session launching with no launch handles.
    - 15h-6e-11, no playback context made, but for a song the engine can't yet play (until
      it can) and the fallbacks (`--tracktion-engine`, and `--juce-devices`, which has no
      guest to play through).

    15h-6e-1: a track's clips go quiet while something records over them by the takes'
    say-so alone. Each take recording onto a track counts itself on the track's
    `Recording::ClipsMuting` while it silences the clips: an audio take once it has started,
    if the song asks for that, or between its punch markers while replacing what's there; a
    MIDI take that doesn't merge, while it records. What plays the track holds that flag and
    reads it each block, where it used to ask each input instance, which looked the take up
    and let go of the lock before reading it. A take finishing on the main thread could go
    while an audio worker was still reading it, and a context reallocating could leave the
    gate holding inputs that were gone: the likely cause of the intermittent crash in
    `ClipsGate::process`. Tests: the engine suite's recordings, replacing clips between
    punch markers among them, heard the same to the bit as Tracktion plays them. Failing
    with the replacing between punch markers left out.

    15h-6e-10a: the app launches Session clips by the song's ids. Launching a clip, stopping
    it, a track's or every track's, a scene, a track back to its Arrangement and what a clip's
    played go through the song: its slots and their clips, its quantisation (a clip's own, or
    the song's), its tempo and the transport, then the engine's launch handle for the clip.
    Only the handle is still found through Tracktion's clip, where it's still made until the
    engine plays songs itself (15h-6e-10 proper). A track back to its Arrangement is a song
    change that doesn't undo, as it never has. With the engine switched off, Tracktion's
    handles as before. A clip's own quantisation is read within a billionth of the kinds
    there are: the song keeps it as text to 16 places, and read back exactly (as Tracktion
    reads it) a quarter-note triplet became a bar once the song was saved and opened again.
    Tests: the engine suite's Session cases launch through the ids, each clip queued where
    Tracktion would queue it and heard the same. Failing with a clip's own quantisation
    ignored.

    15h-6e-2: Tracktion's audio inputs are left alone while nothing of Tracktion's plays. The
    engine's guest already reads, meters and records the inputs itself; each piece of a block
    it handed them to Tracktion's inputs as well, which copied them, metered them again and
    passed them to the graph's input nodes. Now it hands them only when one of Tracktion's
    graphs played the piece before (a song the engine declined, or one it doesn't play), as
    counted by the playback contexts (`graphBlocksPlayed`, in the hosted-blocks patch;
    `hostBlockStarting`'s `handInputs`, in the songs-played-by-host patch). A graph's input
    node clears what it was last handed each time, and drops it after 150 ms without, so a
    skipped piece never comes back late; at worst one piece is quiet as a song falls back to
    Tracktion's graph. The input meters already took the engine's reading when it was the
    louder of the two; now it's the only one. The file cache's tick and the MIDI inputs'
    stream time stay with Tracktion's device manager while Tracktion has them. Each
    context's own per-block call already went straight to the engine's timing. Tests:
    input through the device layer heard every block, in order, with Tracktion's inputs
    skipped, handed every block, and with Tracktion's graph playing the song, the same in
    each; the counts of pieces handed and skipped. Failing with the inputs never handed,
    on the counts alone: even Tracktion's graph hears a live input through the engine's
    nodes now, so only a song Tracktion builds by itself still needs them handed.

    15h-6e-3: each block the engine plays is split round the end of the loop where the
    engine's transport says it goes (`Transport::referenceSampleRangeToSplitTimelineRange`),
    no longer by Tracktion's reading of the play head. Where Tracktion would have split it
    is still worked out each block and compared, counted with the block states the live
    checks already require to match. The pieces were already split at tempo changes and
    worked out (where they play, whether the play head jumped, the loop's ends) by the
    engine's `BlockState`; Tracktion's process state is still kept up for what reads it
    (the clock's beats, the click, MIDI outputs' clock) until the guest plays songs with
    no context. Tests: every live case's blocks split the same as Tracktion splits them;
    the loop cases heard the same to the bit. Failing with blocks never split: four loop
    cases heard differently.

    15h-6e-4: a MIDI input playing live into a track has nothing in Tracktion's graph. Its
    receiver, which takes the messages Tracktion's input hands its listeners (while
    Tracktion's input instances still take them, for recording: 6e-9), was a node of
    Tracktion's graph that did nothing as it played, there only to live as long as the
    graph. It's now a plain `LiveMidiInputReceiver` kept by the song's node, which starts it
    hearing its input as the graph it's for is prepared, as before; its player in the
    engine's graph plays what comes in. So the song's node no longer stands on any node of
    Tracktion's for a MIDI input. Tests: the engine suite's MIDI inputs, played and
    recorded, heard the same to the bit as Tracktion plays them. Failing with the receivers
    never started: three of the virtual MIDI input's cases heard nothing come in.

    15h-6e-5 builds the song from the song and its inputs, not inside Tracktion's graph
    build, in three: how late it plays as a whole (5a), what it sends to other outputs
    found from the song (5b), and the song built as it changes, the plan for playing it
    with it (5c).

    15h-6e-5a: how late the song plays as a whole, which the engine lines its outputs up
    to and keeps the audible time behind by, is worked out from the song: the latest of its
    main output's and each other output's it sends to. It was read from the root of
    Tracktion's graph, which lines up all the outputs it plays; that's still read and
    compared each time a plan's made. Tests: every plan made in the live cases (171) as
    late as Tracktion's graph has it. Failing with it taken as none: 145 of them differ,
    and tracks sent to another output heard differently. Not covered: an output sent to
    later than the main one, which none of the cases has.

    15h-6e-5b: the other outputs the song sends to (an audio output's channels, a MIDI
    output) are found from the song: each tap its compiled plan has, by number, with how late
    it is, and the device that number is (`otherOutputFor`). They were taken from the nodes
    Tracktion's graph build made for each output it plays; those are still made (they play
    what the song sends while Tracktion's graph plays a block) and compared with the song's
    each time a plan's made. The live checks now count the plans from before each song's
    connected, so each case compares its own. Tests: every live case's other outputs and
    latency as Tracktion's build has them. Failing with the MIDI outputs left out: the
    track sent to a MIDI output found differently, and its MIDI not sent.

    15h-6e-5c: while the engine plays a song's whole block, a change to the song (a device
    added or taken away, a clip moved, a track added) has the engine build the song anew
    alone, with its inputs as they are now, and make the plan it plays the whole block by from
    the song (`planFor`), in place of Tracktion building a graph to ask it for its part
    (Tracktion's transport asks first, `hostRebuilds`, a new patch). Tracktion's last graph
    stays, unplayed. Tracktion still builds one when the engine isn't playing the whole block,
    or wouldn't once it's changed, when the device's rate or block size has changed, or when
    an input's one only Tracktion plays; then the plan's still compared with its build. The
    new plan's swapped in at once, so a change no longer has Tracktion's graph play the blocks
    between its build starting and the song's node being prepared. Tests: the live changes'
    instrument taken away and put back as it plays, heard gone and back, every block played
    whole, built by the engine alone with no graph from Tracktion; and the same heard with
    Tracktion building them. Failing with the song left as it was: the instrument still heard
    once it's gone.

    15h-6e-6 has the guest play each song itself, with no playback context in between, in
    three: the song's clock moved on by the engine's block player (6a); the guest handing
    each song it plays whole its blocks itself, the timing, the block and the MIDI outputs'
    sending, with Tracktion's context left only for the songs it still plays (6b); and
    Tracktion's process state no longer kept in step as the engine plays, once nothing reads
    it (6c, with the transport, 6e-7).

    15h-6e-6a: the song's clock (`BeatClock`, the beats since it started playing, which
    launching and the Session go by) is moved on by the engine's block player for each piece
    it plays, from its own reading of where the piece plays, and the beat count each piece
    plays from is read from it. It was moved on from inside Tracktion's update of its process
    state; that update still runs, for what still reads it, takes the engine's clock and
    compares its own. Tests: in every live case played whole, every piece's clock moved on by
    the block player, and counted as Tracktion counts it. Failing with the clock moved on from
    the device's samples in place of the song's: 31 checks, each case's beats apart from
    Tracktion's.

    6e-6b goes in three: the play head kept on the beat as the tempo changes (6b-1), the
    block stretched or squeezed by the engine when the speed's compensated (6b-2), and the
    guest handing each song it plays whole its blocks itself (6b-3).

    15h-6e-6b-1: when the tempo's changed as the song plays, the engine's timing keeps the play
    head on the beat it had got to: where the last block ended, in beats, is moved to where that
    beat falls in the song's new tempo map, as soon as the map the song plays to says something
    different (each map's tempos and time signatures, as a number kept with it). Tracktion's
    playback context did it, from its own tempo sequence, to the engine's transport; it now
    only works out where it would have moved it, which is compared (`keepsBeatsAcrossTempoChanges`,
    folded into the hosted-timing patch). Unlike Tracktion's, the engine's doesn't move the play
    head to the song's start on a context's first block, before it's kept the tempo. Tests: a
    new live case, the tempo changed from 120 to 96 BPM partway, the same to the bit as
    Tracktion plays it, the play head moved once by the engine, where Tracktion would have moved
    it. Failing with the play head left where it was: the move apart from Tracktion's, and what
    plays apart from sample 63385.

    15h-6e-6b-2: where the speed's compensated (following a MIDI clock, say), the engine plays
    the song's block, longer or shorter than the device's, and stretches or squeezes it to the
    device's itself, with the engine's resampler (`Lagrange`), and goes on stretching every
    block after the first, as Tracktion's context does (`HostBlockPlayer::processWhole`, folded
    into the hosted-blocks patch). Two things better than before: the song's built for blocks
    up to a tenth longer than the device's, so a longer block's played whole, not in two pieces
    (that put notes a sample apart from Tracktion's); and where the resampler reads a sample
    past the end of the block, the block's last is held there, where Tracktion's context reads on
    into the next channel's first sample (or what an earlier, longer block left), a click.
    Tests: a new live case, the speed compensated up 3.5%, down 2.25% and back as it plays, the
    same to the bit as Tracktion plays it but at the 10 samples Tracktion reads past a block
    (where the engine's are smoother: 0.006 against 0.45), and stretched by the engine from the
    block the speed first changes on. Failing with the block not stretched: 379904 samples
    differ; with the song built for the device's block size alone: 990.

    15h-6e-6b-3: the device's whole block is played by the engine, Tracktion's context only
    passing it on (`HostBlockPlayer::playWhole`, folded into the hosted-blocks patch) and having
    what's sent to the MIDI outputs sent (already the engine's, `MidiSendingHost`). The engine
    moves its timing on a block, keeping the beat if the tempo's changed, does what's pending to
    the play head, and plays the song's block, stretched if the speed's compensated: all it did
    before through the context, which no longer runs any of it for the songs the engine plays
    whole. The block's taken only once nothing can turn it down, so the timing never moves on
    twice for a block (none lost). Where the context takes a song back, its record of the tempo
    is brought up to where the engine left the song, so it doesn't move the play head for a
    change it never saw. With the context no longer looking, Tracktion's working-out of where a
    tempo change moves the play head is only compared for songs it still plays; the tempo case
    is still the same to the bit. Tests: every live case played whole taken whole by the engine,
    none lost; the rest the same. Failing with what's pending not done: 36 checks, the play
    heads apart from Tracktion's from the first block. Not covered: the context taking a song
    back just after its tempo's changed.

    15h-6e-6c: Tracktion's process state is no longer kept in step for the songs the engine
    plays whole: nothing reads it there now. What its context read from it comes from the
    engine (folded into the hosted-blocks patch): where the song is (`syncPoint`, for starting
    and stopping recordings, punching in and waiting for the next block), where what's pending
    for the MIDI outputs is sent from, and the beat the context starts from if it takes the
    song back. The engine's clock starts itself where Tracktion's update no longer starts it. A
    test can keep Tracktion's state in step (`keepTracktionInStep`) to compare its working-out of
    each block with the engine's, as the live input and click cases do; the song cases, and the
    rest of the suites, play as the app does, without it. The first run of this step hung on
    Tracktion's "Recording" alert, the context still answering from the state no longer kept:
    test runs now write the engine's alerts to the log rather than show them, so a run fails
    rather than waits on a click. Failing with the engine not saying where the song is: the
    recording suite never finishes (the context's wait for the next block waits for ever, on a
    state that no longer moves), caught by the suites' time limits.

    15h-6e-7, the transport the engine's, split (19 December 2026). The app reads and changes
    the transport through `Playback` and the engine's `SongTransport` alone; Tracktion's
    `TransportControl` is left to the adapters and Tracktion's own insides. The steps:
    - 15h-6e-7a, the brace on the ruler (the loop, or the punch in and out) read from the song.
    - 15h-6e-7b, the engine's transport the one that says where the song is and whether it
      plays, Tracktion's following it.
    - 15h-6e-7c, whether it records, and when it started, the engine's.
    - 15h-6e-7d, what's still Tracktion's (plug-ins' play head, automation recording, the
      control surface's winding) read from the engine.
    - 15h-6e-7e, the last calls on Tracktion's transport (stopping every song's, letting a
      context go) through `Playback`.

    15h-6e-7a: the brace on the ruler is read from the song (`song::loopBraceOf`, on its
    TRANSPORT): whether it loops or punches, and where, the earlier point first, as Tracktion
    has it. The transport's plan, the takes' plans and the end of a recording, the song's
    state, the transport's driver, the control surface and `Playback` all read it there; each
    read's compared with Tracktion's transport, which still keeps it in step (its own looping
    and punching, a song's own MIDI inputs going round a loop, are 7d's). `Playback` read the
    points as written, either way round; now the earlier's always first. Tests: the brace the
    same as Tracktion's however it's set (by the engine's edits or Tracktion's own, the points
    either way round), and every read all through the tests the same, to within a nanosecond:
    the song keeps a point as it's written to the file, to 15 or 16 figures, where Tracktion
    keeps the number it was given (482 of 83336 reads apart by less than that the first time
    round, where a test set the points to fractions of a second, such as 10.02809).
    Failing with the points
    as written: the check fails, Tracktion's first point after its second.

    15h-6e-7b, split: 7b-1 reads where the play head was put from the song; 7b-2 has the engine
    write it there, Tracktion's transport following it through the song (its `position` is a
    cached value on the song's TRANSPORT, not undone). Reading where the play head is from the
    engine's transport while it's stopped was tried first and isn't right: Tracktion's play head
    is put where the song says only as it starts playing, and after a recording the song's
    position moves while the play head doesn't (197 of 1635 reads apart).

    15h-6e-7b-1: where the play head was put is read from the song (`song::putPositionOf`, its
    TRANSPORT's position, which is saved with it): by the transport's driver (where the play
    head is, while it's stopped or just moved) and the transport's plan (where playing starts).
    Each read's compared with Tracktion's transport: none apart in 75308, to within a
    nanosecond. The checks' own way of going to the next marker now goes to the one more than a
    millisecond after the play head, as the app does (`song::markerAfter`); compared exactly, a
    play head on a marker, kept to 15 or 16 figures, could read a hair before it. Failing with
    the position read half a second late: four live checks, each playing from the wrong place.

    15h-6e-7b-2: the engine keeps where the play head is. A move is written on the song by the
    engine (`song::setPutPosition`); Tracktion's transport follows it there, its move asking the
    engine where it lands, as before. As the song plays, where it's been heard is written there
    by the engine too (`keepHeardPosition`), where Tracktion's transport copied it from its play
    head 50 times a second: what's heard while it plays, where the play head stands while it
    doesn't; not while it's dragged or for a fifth of a second after a move, nor stopped in a
    loop; and only off the sample the song has it on, keeping a position put precisely.
    Tracktion's transport asks the engine as it would copy it (`hostKeepsPosition`, folded into
    the transport plan's patch) and writes nothing itself. Each time it's compared with what
    Tracktion would have written: none somewhere else in 897 written; 115 times one of them
    would have written where the other wouldn't (each times a move from when it's made, the
    engine from its own move, Tracktion from its transport's), which come right by the next
    look. Using what's heard while stopped too was tried first: it's a sample behind where the
    play head stands, and would have moved a play head put on a sample back by one. The song's
    position is now compared with Tracktion's tree, which its move reads (its cached position
    catches up only after the move has started). Tests: a move put on the song, Tracktion's
    transport and the engine's play head there; everything else the same. Failing with the
    move not written: that check fails, all three still at the start.

    15h-6e-7c: whether the song plays and records, and where playing last started, are the
    engine's where the app and the engine's adapters read them on the main thread
    (`isPlayingNow`, `isRecordingNow`, `timeWhenStarted`): the engine's moves (whether it's
    playing, to keep a move inside a playing loop; where it started, for where a recording
    thrown away goes back to), the song's state, and the takes starting the song playing.
    Each read's compared with Tracktion's transport: where it started, none apart; whether
    it's playing and recording, apart only as a song starts or stops (the engine's playing
    from when it's due to on the next block), and the same as each live case plays. Still
    Tracktion's: the click's "only while recording", which clicks through a count-in, from
    record being pressed (the engine's recording runs from the punch-in: 7d keeps the
    other), and a take's punch-in time where it has none of its own, which Tracktion asks
    for off the main thread. Tests: a recording thrown away going back where playing started
    (the app never throws one away, so nothing had); failing with where it started read a
    second late: that check fails, back at 2.5 against 1.5.

    15h-6e-7d-1: the click's "only while recording" is heard as the engine has recording asked
    for (`recordAsked` on the song's play head, from the engine setting the play head up to
    record until recording stops: through a count-in or pre-roll, where the engine's
    `recording` runs only from the punch-in). Read on the audio thread by both the engine's
    click and the click node in a song Tracktion's graph builds, each compared with Tracktion's
    transport. It decides only where nothing armed is recording (recording what's launched,
    or automation): an input recording clicks it anyway, and a count-in clicks of its own.
    Tests: a new live case, recording with nothing armed, the click only while recording: the
    same to the bit as Tracktion's; every read all through the tests the same. Failing with
    recording never asked for: that case's click goes missing from sample 12000. Recording
    asked for while the song plays goes straight to the punch-in, with no play head set up, so
    it's asked for there too: without it, 589 of 68704 reads all through the tests were apart
    from Tracktion's, and the click only while recording would have stayed quiet recording
    with nothing armed as the song played.

    15h-6e-7d-2: winding the play head is the engine's (`Winder`, in `SongTransport`): rewind or
    fast forward held moves it as fast as time passes, a tenth faster every step (a twentieth
    of a second apart) up to six times; rewind does nothing while fast forward's held too; a
    jog wheel's step moves it a tenth of a second; never before the start. With snapping on
    (the song's TRANSPORT "snapToTimecode", the surface's Snap button), a press first jumps
    to the next line that way and winds only once it's been held half a second, every step
    landing on a line. Snapping's on unless the song says otherwise, and the grid's a
    millisecond, as Tracktion's has been (nothing in the app sets another): the song's beats
    are for when the app has a grid of its own to choose. While it's held the play head's dragged (Tracktion's transport too, for the play
    head it plays from), and the song's transport's adapter steps it on a timer. The control
    surface winds through `Playback` (`wind`, `jog`), and reads whether it snaps from the
    song. The rest of 7d was the engine's already: plug-ins the engine hosts are given the
    engine's transport each block (recording, the loop, where it is; Tracktion's play head
    is only checked against it, and plays the plug-ins it still hosts), and automation's
    written by the engine's `AutomationWriter`, which reads the transport through
    `Playback`. Still Tracktion's: whether it's safe recording, which the app never turns on.
    Tests: the winding on its own (speeding up, rewind, both held, snapping, the jog wheel)
    and on the surface (fast forward held winds on and drags, rewind winds back, the jog
    wheel, snapping to the millisecond and not). Failing with fast forward and rewind
    swapped: both of the surface's winding checks fail.

    15h-6e-7e: the last calls on Tracktion's transport go through the song's transport: every
    song stopped (`stopEverySong`: a recording that can't be written to disk, and a render
    starting or finishing, letting go of the devices), a song connected to the audio devices
    and let go of them (`SongTransport::connect`, `isConnected`, `disconnect`: `Playback`, and
    an input moved off the tracks that had it). The song's transport hears each, as it hears
    a stop of its own. Outside the adapters, the app now reads and moves the transport through
    `Playback` and the engine's `SongTransport` alone; Tracktion's `TransportControl` is the
    song's transport's driver, and is otherwise read only by its own insides and the checks
    against it. Tests: every song stopped, heard by the engine; a song let go of the devices
    and connected again. Failing with every song left playing: that check fails, the stop never
    heard.

    15h-6e-8, audio takes with no input instances, in four: what an input records onto read
    from the song (8a), its takes started by the engine (8b) and stopped by it (8c), and the
    engine's recordings made for each song and input, not for each of Tracktion's input
    instances (8d). MIDI follows in 6e-9.

    15h-6e-8a: the targets an input records onto as recording starts are read from the song
    (`inputs::targetsRecordedOnto`: where its INPUTDEVICEDESTINATIONs are armed, in the
    song's order, if it makes recordings), less those whose take goes to a Session slot;
    each read compared with Tracktion's input instance's destinations: none apart all
    through the tests. Tracktion's for an input the song doesn't have (a track's own input,
    or one of Tracktion's hosted MIDI inputs). Tests: the full suites. Failing with no
    targets read: the record suite's takes put nothing on the tracks (20 failures).

    15h-6e-8b: as recording starts, the engine gets its audio takes ready and starts them
    itself: for each audio input it records (latest first, as Tracktion's context went
    through them), whether it records is the song's say, its takes are got ready from the
    song's targets, and once playing has started they start. Tracktion's context asks the
    engine (`hostPreparesTakes`, `hostStartsTakes`, in the recording-inputs patch) in place of
    asking those inputs, before it asks any other (a track's own input, MIDI inputs: 6e-9);
    an error getting them ready fails the start as before, and what was got ready is let go.
    Tests: the full suites, every start of a recording all through them the engine's.
    Failing with the takes got ready but never started: the record suite's takes put nothing
    on the tracks (16 failures).

    15h-6e-8c: as recording stops, the engine stops its audio takes itself: all got ready to
    stop before any's stopped (but those left to finish themselves as the song plays on),
    then each stopped and put in, in the order Tracktion's context has them. Tracktion's
    context asks the engine (`hostPreparesToStopTakes`, `hostStopsTakes`, in the stop-takes
    patch) in place of those inputs, and asks the rest as before; what went wrong comes back
    as before (the clips each made, which the transport doesn't use, too). Still Tracktion's
    way: an input stopped on its own, and every take thrown away as the context's let go
    (8d, with the context's own inputs). Tests: the full suites, every stop of a recording
    all through them the engine's. Failing with the engine's takes never stopped: the record
    suite's takes put nothing on the tracks (13 failures).

    15h-6e-8d: the engine's recording of an audio input is the song's, one for each input
    (`recordingFor`, kept by the song's take feed while anything holds it), not one made by
    and for each of Tracktion's input instances. What Tracktion's instance holds is a
    forwarder (`ForwardedRecording`) handing what it asks to the engine's recording, so an
    input stopped on its own, and every take thrown away as the context's let go, are the
    engine's recording's too. The recording keeps no instance: it looks one up (`getInputFor`)
    only to tell Tracktion's listeners a take starts or stops, and to compare what it records
    onto and whether it records with Tracktion's say; with none, it records nothing. So
    6e-11 can make the recordings with no instance at all. Tests: the full suites. Failing
    with the instance never found: the record suite records nothing (20 failures).

    15h-6e-9, MIDI takes with no input instances, in two: the engine's recording of a MIDI
    input the song's, started and stopped by the engine (9a), and what it records heard by
    the engine's own receiver of the input, not handed over by Tracktion's instance (9b).

    15h-6e-9a: as the audio inputs' (8b to 8d), the engine's recording of a MIDI input is the
    song's, one for each input (`midiRecordingFor`), and what Tracktion's instance holds is a
    forwarder (`ForwardedMidiRecording`), which also tells the recording how to have what's
    playing the input let go of what it was recording, while the instance is there. As
    recording starts, the engine gets its MIDI inputs' takes ready after its audio inputs'
    (as Tracktion's context went through them) and starts them once playing has; as it
    stops, it stops them after the audio ones. Tracktion's context leaves every input that
    records through the engine to it (the two patches' hooks, now for MIDI inputs too). The
    recording looks Tracktion's instance up only to tell its listeners, and to compare.
    Tests: the full suites. Failing with the MIDI takes never started: 26 failures in the
    live recording cases (no takes placed, no notes recorded).

    15h-6e-9b: what a MIDI input's recording records is heard by the engine itself, not
    handed over by Tracktion's instance of the input. The input hands each message it
    brings in to the host first (`hostHearsMidi`, in the host-records patch: as it's sent to
    its instances, and as a plug-in's host hands one in stamped for a song's context), and
    the engine's recordings of the input (in that song, if it's for one) put it in their
    takes, timed where it falls in the song by the engine's transport (`songTimesOf`, from
    the play head the song's context plays with). Tracktion's instance still works out
    where it would have put each one, only to compare. A song the engine's transport
    doesn't play, as the tests compare, would be timed by Tracktion's context (none, all
    through the tests). Tests: a global check that every message heard was timed where
    Tracktion's would have it (1141 heard, none apart); the full suites. Failing with the
    engine's times 10 ms late: the live recording cases record different notes from
    Tracktion's (6 failures).

    The click's "only while recording" read from the engine is compared with Tracktion's
    transport allowing one block out of step: the two are set one just after the other on
    the main thread (as recording stops, the engine's first), so a read on the audio thread
    can fall between them. A read that differs counts only if the one before it did too;
    the single ones are counted apart (6 all through the tests). Failing with the engine's
    left unset as recording starts while playing: 594 reads differ.

    15h-6e-10: a Session clip's launch handle is kept by the engine for the song, by the
    clip's id (`Launching::handleFor`), not found inside Tracktion's handle for the clip.
    The app's launching, the song's Session slots (SongFromEdit) and what a clip's played
    all take it by the id. Tracktion's handle for a clip, as it's made, asks the engine for
    the clip's (`hostLaunchesFor`, in the host-launches patch: the clip handed to the
    handle as it's made) and shares it, so what Tracktion's graph would launch is the same.
    Whether the engine keeps a song's handles is settled as the first is asked for, as
    Tracktion's were as each was made; with the engine switched off it keeps none, and
    Tracktion's handles launch as before. The handles go with the song as it closes. Tests:
    each Session case's launches check that the clip's handle is kept by the engine by its
    id and that Tracktion's for it is the same one (and that there's none with the engine
    off); a global check that Tracktion's clips' handles shared the engine's; the full
    suites. Failing with a new handle made each time one's asked for: the Session clips
    never play (37 failures).

    15h-6e-11 has no playback context made for a song the engine plays. What a context
    still does for such a song, each in its own part:
    - 11a: its recordings' reading of the transport (playing, looping, the loop, where it
      is, how late the song plays), now read from the engine's transport and song.
    - 11b: the take feeds and the engine's recordings kept for the song, not the context;
      the count of what's recording, which the click and the transport read, the engine's.
    - 11c: the song's play head, clock, timing and MIDI outputs' dispatch made by the
      engine for the song and kept by its guest, not made through the context's hooks.
    - 11d: each block played by the guest straight to each of its songs (the block
      started, played whole, its MIDI sent), Tracktion's context passed over for them.
    - 11e: the inputs recorded with no input instances made (the engine's recordings made
      for each armed input as recording starts, not as an instance asks).
    - 11f: the transport's playing, stopping and recording with no context (Tracktion's
      transport asking the engine), and no context made.

    15h-6e-11a: the engine's recordings read the song's transport from the engine
    (`LivePlayback::transportNowOf`: whether it plays and loops, its loop, where it is as if
    it hadn't looped, and how late the engine plays the song), not from Tracktion's context,
    which played the same transport through its play head. What the context says is still
    worked out and compared, where the engine keeps the transport. Tests: a global check
    that every reading was the context's (78, latency and all); the full suites. Failing
    with the engine's latency 64 samples late: takes placed apart from Tracktion's (12
    record suite failures, 17 in the live recording cases).

    15h-6e-11b: a song's take feed (its engine recordings, fed by its timing) is kept for
    the song, not for Tracktion's context; a context made again for the song makes its own
    recordings. Each take counts itself as recording in the song's feed while it's kept, and
    the engine's click asks that count whether any take's recording, not the context's
    count (which takes still keep, compared on every read). Tests: global and live-input
    checks that the counts agree on every read (61461 through the engine suite, 30973 in
    the live cases); the full suites. Failing with takes never counted: 6104 of 30973
    reads differ. (The count was first read only when the transport wasn't recording, as
    the second half of an or, where nothing's counted; the sabotage passed until the count
    was read on every block.)

    15h-6e-11c: a song's transport, clock and timing are made by the engine as one set (the
    song's parts), each time the song's made ready to play, and kept as the guest's for the
    song; none of it needs Tracktion's context to be made. The timing plays at the rate what
    plays the song says (its graph's, made again at a new rate as the device's changes, the
    same parts playing on): Tracktion's context, for now, the guest's in 11d; and compared
    with the rate each block's played at. It reads the stream's time from the device. (The
    device's own rate differed from the graph's for 254 of 72671 blocks, as it changed before
    the graph was made again; the rate the last block was played at, for 132 of 31020 in the
    live cases, and placed a take 991 samples short.) The
    context's play head plays the parts' transport and keeps them; its clock, timing and
    block player are the parts' (the latest made for the song, as the context, still being
    made, can't give its play head yet). Tests: a song transport check that the parts the
    guest keeps are the ones the context plays; a global check of the rate; the full suites.
    Failing with the context given a clock of its own, not the parts': the song's beats lost
    (35 failures in the live cases).

    15h-6e-11d is in two parts. 11d-1: the engine's block player takes its transport, clock
    and timing from the song's parts, as they're made, not from Tracktion's process state
    (its play head and clock), and applies what's pending at the timing's own rate; it reads
    Tracktion's process state only to compare, where a test keeps it in step. The block's
    range is no longer put on the play head as it plays: the song's timing has already moved
    the transport on to it (compared for every block: 0 of 23919 differ in the live cases;
    taking that away changed nothing). Where the engine takes a song's clock up, it carries
    on from where the clock's count has got to (Tracktion's moves it on as Tracktion plays
    the song, before it keeps the song's beats), as Tracktion's count has it: compared. (From
    the beginning instead, 64 of 137 differed through the engine suite.) Failing with the block
    player not given the parts' clock: the song's clock never moved on (50 failures in the
    live cases).

    15h-6e-11d-2: the guest plays each block to its songs itself. It keeps its own list of
    the songs it plays (each song's parts, which now know their block player and Tracktion's
    context), changed on the main thread under a lock the device thread only takes if it can
    at once (else the contexts play them, that piece). For each piece, before Tracktion's
    device manager has its turn, each song's block is started by its timing and played whole
    by its block player with no process state of Tracktion's (`playWholeAlone`), the MIDI
    outputs sent what's pending from where the piece starts; the context is told it was
    started and played, and leaves that block alone (where the engine turns the block
    down, Tracktion's graph plays it as before). A context going takes its song off the
    list first (`hostLetsGo`), before the device manager lets go of it. Where a test keeps
    Tracktion's process state in step, the contexts play the songs, with it. Patches: the
    context's block started or played by the host, its audible time for the host, and the
    hook as it goes (hosted-timing); the device manager's held-back state, and its song loop
    passing over a block the host played (songs-played-by-host). The device manager's own
    callback, which the hosted-interface rigs drive, is unchanged. Tests: a device-layer
    check that the guest played the songs' blocks (216, 1 left to Tracktion's graph), each
    with a start for the MIDI outputs; the full suites. Failing with the context not told
    the guest played the block: it plays it again, and what comes out of the device differs
    from Tracktion's. (The full run had 11a's comparison of the transport differ once, by
    a block, in where it is: the two read a moment apart as it played. It now allows a
    block, while playing.)

    15h-6e-11e: the inputs recorded with no input instances needed. As recording starts, the
    engine makes (or finds) its recording of each input the song records from (audio and
    MIDI, enabled, armed in the song and making recordings) and the song's take feed keeps
    it, for the context it was made for, let go of as the context goes. Whether an input
    records is the song's say, the input's instance only compared where there is one.
    Tracktion's instances still hold the same recordings, for what asks them; for tests,
    `ELSEWHERE_RECORD_WITHOUT_INSTANCES` leaves them out of recording altogether (they hold
    nothing). With them left out, the record and takes suites pass, and so do the live
    cases but those recording from the rigs' hosted MIDI input, which the song doesn't have
    (Tracktion's instance says whether it records: 18 checks; the hosted interface is the
    test rigs', which keep their contexts). Tests: a check that the engine kept recordings
    as recording started; the full suites, and the record, takes and live cases with the
    instances left out. Failing with them left out and the engine not keeping its own:
    nothing recorded (20 record suite failures).

    15h-6e-11f-1: the inputs a song may hear, listed by the engine. When the engine builds a
    song anew for a change in what's heard, it lists the inputs from the device manager's own
    (those turned on: audio, then the tracks', then MIDI, then the tracks', as Tracktion's
    context keeps its instances), each with Tracktion's instance where there's one, rather
    than going through the context's list; the context's list is only compared. Next (11f-2
    on): the tracks' own inputs and what's heard without instances, then the transport
    playing, stopping and recording with no context, and no context made for the songs the
    engine plays. Tests: a check that the engine's list is the context's all through the
    tests. Failing with the MIDI inputs left off the list: 13 live failures (instruments
    played live not heard).

    15h-6e-11f-2: the tracks' own inputs read from the song. Whether a track's sound or MIDI
    goes into another track, and is heard there, is the song's say (the INPUTDEVICE whose
    `sourceTrack` is the track, its destinations, and the input's monitoring: always, while
    it's armed anywhere, or never), both as the engine builds the song from Tracktion's
    graph build and as it builds it anew alone; Tracktion's instances only compared. The
    tracks' inputs on the engine's list come from the tracks themselves. Tests: a check in
    the tracks-played-into-tracks case (0 of 14 differ) and one all through the full run.
    Failing with whether it's heard turned round: that case's sound differs, 9 of 14 reads.
    The engine's list can be a moment ahead of the context's: a track's input just turned on
    is on it before the context has made an instance of it (it does so a moment later). Such
    inputs are counted apart, not as a difference (one in a full run).

    What the context still does for a song the engine plays, each taken off it in turn
    (11f-3 on): sending the song's MIDI to its MIDI outputs; its block bookkeeping as the
    guest plays (when a block started, what time's heard); the MIDI inputs, still heard
    through its instances; building the song (through Tracktion's graph build); and playing,
    stopping and recording (Tracktion's transport, the engine deciding through its hooks).
    Then no context is made for the songs the engine plays.

    15h-6e-11f-3: the song's MIDI sent to its MIDI outputs by the engine itself. Each output
    the song plays to has a sender for the song (`MidiSendingHost::senderFor`): what each
    piece plays there is stamped with when in the song it goes out (and the output's delay),
    waits in the sender's queue, and one 1 ms timer sends it once the sender's clock (the
    song's time, set as each block starts) gets there, letting go of what's sounding first
    where the song asks. Tracktion's output instances and its context's dispatcher aren't
    used for it; only outputs of Tracktion's hosted interface (the test rigs') still go
    through them. Tests: a track sent to a test MIDI output through the device layer, notes
    and their ends 8 ms apart, on the engine and on Tracktion: the same 96 messages, each
    gap within about a millisecond on average of what the song has (Tracktion's about 1.4),
    all sent by the engine. Failing with the sender's clock never set (each block's messages
    sent as it's played): gaps 4.3 ms off on average, 70 by more than 3 ms.

    The guest's block bookkeeping for the context (telling it a block was started and played
    by the engine, and the time heard, for Tracktion's transport) goes with the context: it
    only tells the context to stand aside, and the engine keeps its own time heard on its
    play head. It isn't a step of its own.

    15h-6e-11f-4: the MIDI inputs played live hear their inputs themselves. Each live MIDI
    input's receiver hears its input through the engine's hook on the input
    (`hostHearsMidi`, now given the message's source, as the engine's recordings hear it),
    not as a listener of Tracktion's instance. Whether it's recording round a loop is the
    engine's recordings' say (and the song's loop), and which tracks it's recording onto
    too; what a recording lets go of, the engine's recording tells it. Tracktion's instance
    only compared while there is one. Tests: a check in the live cases (312 messages heard,
    every one Tracktion's instances handed on; 0 of 312 recording reads differ; 1 let go of,
    as Tracktion's) and one all through the full run. Failing with the inputs not heard:
    the virtual MIDI input cases' sound differs (3 checks). Failing with the recording state
    ignored: only that check (no live case overdubs round a loop through it).

    15h-6e-11f-5: a MIDI input newly heard made by the engine as it builds the song anew
    alone. Until now a MIDI input the song started hearing as it played (its monitoring
    switched on, say) had Tracktion build a graph, as only Tracktion's graph build made the
    input's receiver. Now the engine makes it, building the song anew alone, and the song
    keeps it (for as long as its inputs have it, and one build more, as the graph before
    plays on until the new one takes over). The receiver plays on the song's own transport
    (the engine's, held weakly: the song keeps the receiver), not Tracktion's graph's play
    head; it has an instance of Tracktion's to compare with only where Tracktion's graph
    build made it (one the engine makes may outlive Tracktion's context's instances). Tests:
    a MIDI input into an instrument through the device layer, its monitoring switched on as
    it plays: heard from then and not before, the engine building the song anew and making
    the input, Tracktion building no graph. Failing with new MIDI inputs left to Tracktion:
    Tracktion builds the graph.
    (The comparisons with Tracktion's instances count only the inputs that have one: a full
    run first failed on the engine telling two inputs it made itself to let go of a
    recording, which no instance of Tracktion's could.)

    15h-6e-11f-6: the song built by the engine itself as Tracktion's context would build its
    graph, no graph built. A patched hook in the context's node creation asks the engine
    first: if it can play the song (its inputs all its own, every block played whole by it),
    it builds the song, its inputs (MIDI inputs made by it, as in 11f-5) and the plan it
    plays by, and hands the context a node that stands in for the graph: it plays nothing,
    as the engine plays every block, and is as late as the engine's plan. Where the engine
    can't, Tracktion builds its graph as before. Should the stand-in ever be asked to play
    (the engine declining a block), Tracktion's graph is built in its place at once, so
    nothing is left unplayed. Tests: a song through the device layer on the engine is built
    by it, Tracktion building no graph; a song the engine built, its blocks then declined:
    Tracktion's graph built in its place, the notes still heard; all through the tests, no
    stand-in asked to play but where a test declined its blocks; Tracktion's context building
    anew as an engine-built song plays (taking a while to build): built by the engine again,
    no stand-in asked to play meanwhile, no graph of Tracktion's. A full run first failed on
    that last: the engine let go of the plan it played by as it began building anew (as it
    does where Tracktion's graph build follows, whose graph before plays on meanwhile), but
    a stand-in has nothing to play on with, so the plan is now kept until the next is ready.
    Failing with the fallback left out: silence. Failing with first builds left to
    Tracktion: Tracktion builds the graph. Failing with the plan let go of as the build
    begins: a stand-in asked to play, and Tracktion's graph built.
    The check all through the tests counts the stand-ins asked to play by why the engine
    declined the block: where a test had it decline them, and where the song stopped being
    one the engine plays (as its devices close, say), handed back to Tracktion's graph as it
    should be, are expected; any other (no timing, a block too long, no plan, the device's
    channels short) is the engine leaving a block of a song it built unplayed, and fails it.
    (A full run found one handed back, which the first count took for a gap.)

    15h-6e-11g-1: a song held by the engine itself, played with no context of Tracktion's.
    Tracktion's transport asks the engine (a patched hook, hostHoldsSong) as it would make a
    context; where the engine holds the song, none is made. The engine makes the song's parts
    (transport, clock, timing) and the play head on them, builds the song as it does for a
    context (11f-6), and hands it to the guest, which plays every block with nothing of
    Tracktion's told: where it's heard is kept in the song's parts, not the context's. Play
    sets up the engine's play head (hostSetsUpPlayHead, at the device's rate), stop stops it
    (hostStops), the transport's timer has the engine keep where it's heard, an edit's
    changes rebuild it (hostRebuilds, as for a context), and freeing the context, or the
    transport going, lets go of it (hostLetsGoOfSong). Where the engine can't hold the song,
    Tracktion makes a context, as before. Off until recording, inputs and the rest go without
    a context too; a test turns it on. Tests: a song through the device layer held alone:
    no context made, no graph built, every block played by the guest, the sound the same to
    the bit as on the engine through Tracktion's hosted interface. Failing with the engine
    refusing to hold songs: a context made. Failing with the held song not handed to the
    guest: nothing comes out.

    15h-6e-11g-2: inputs routed from the device itself, and heard by a song the engine
    holds. With no context there are no instances of Tracktion's to route an input with
    (the edit's list of them is empty), so an input's targets and arming are set from the
    device itself (edits::setTarget, removeTarget and setRecordingEnabled taking the edit
    and the device), written to the song where the device's settings for it are kept, as
    they were for an instance; a track's own input is still Tracktion's. A song the engine
    holds builds its inputs from the song (as the engine already did for a context's), so
    it hears them with nothing more. Tests: an input through the device layer into a song
    held alone, routed from the device: no instance of Tracktion's, every block heard in
    order, at the same level as through a context, and no context made. Failing with the
    routing not written to the song: nothing heard.

    15h-6e-11g-3: the engine's recordings made for the song, Tracktion's context only
    compared with where there is one. Each input's recording (audio and MIDI) belonged to a
    context: it told its listeners through the context's transport, asked the context for
    where the song is, what to keep and Tracktion's instance of the input, and counted its
    takes on the context. Now each is made for the edit, with a context where there is one:
    listeners are told through the edit's transport (the same transport), where the song is
    is the engine's (compared with the context's where there's one), what to keep is the
    engine's own plan where there's no context (the same as Tracktion's, as hostPlansPunch
    already compares), MIDI is timed on the engine's transport, and takes are counted on a
    context only where there's one. Nothing changes while every recording has a context, as
    they all still do: the suites as before are the test. It's what lets a song the engine
    holds record, next.

    15h-6e-11g-4: a song the engine holds records, with no context of Tracktion's. Recording
    went through the context: its sync point, where it is, which inputs record, and starting
    and stopping their takes. Where the engine holds the song, the transport now asks the
    engine for each: its sync point from the engine's clock (once a block has moved it on, as
    the context waits), where it is from the engine's transport, whether any input records
    from the song, and the takes got ready, started and stopped by the engine itself (the
    same functions a context's hooks now call, made for the edit). Stopping recording stops
    playing too, and whichever comes second finds no take recording, so does nothing. A held
    song's clock is lined up with the device's time as it first plays, as the device manager
    lines up a context's: without that, its takes were fed the song's time from where the
    device's clock had got to, and a take opened with as much silence as the device had run.
    Lined up a block out (as the context's is a block ahead), a take opened with a block of
    silence. The recordings kept for a held song are let go of with it: left, a later song
    at the same address fed takes from a device that had gone. Test: the input routed and
    armed with no instance of Tracktion's, recorded from stopped and stopped: no context
    made, the takes started and stopped once each by the engine, one clip, and its take what
    went in, every block of the device's in turn, 1.195 s, as through a context. Failing with
    the takes said to start but not started: none started, no clip.

    15h-6e-11g-5: a track's inputs chosen, armed and listed with no context of Tracktion's.
    The input menu, arming, the MIDI inputs following the selected track and a new track's
    free input (SongInputs) all listed the inputs from Tracktion's context's instances of
    them: where the engine holds the song there are none, so there was nothing to choose.
    Each input is now the device itself, with its INPUTDEVICE in the song and Tracktion's
    instance only while there's a context. With none, they're listed from the device
    manager, audio then MIDI, each followed by the tracks' own, as the context lists them,
    and their INPUTDEVICEs made where they aren't there yet, in the order a context makes
    them (MIDI, audio, then the tracks'), so the song is the same either way. Whether an
    input is recording is the engine's, where there's no instance to ask. Test: the inputs
    and arming comparison (300 random steps of choosing, clearing, arming, following,
    freezing, undo and redo, against Tracktion's instances on a copy of the song) run again
    with the song held by the engine alone: each track shows the same, and the song's the
    same, node for node. Made in the order listed, the song differed in where the MIDI
    inputs' nodes were. Failing with no inputs listed where there's no context: none to
    choose, every track shown differently. A song that isn't playing at all (no context, not
    held) still has none: listed from the device manager, a header showing a track's input
    made the song's INPUTDEVICEs as it drew, and five of the views' comparisons with
    Tracktion's way found the song changed where it hadn't been.

    15h-6e-11g-6: the control surface arms tracks, and shows them armed, from the song. The
    Mackie surface found which inputs go to a track, and whether they're armed, from
    Tracktion's context's instances of them: where the engine holds the song there are
    none, so its record buttons did nothing and its lights stayed out. It now reads the
    song (edits::inputsGoingTo: each INPUTDEVICE going to the track, its device, armed or
    not) and arms each from its device, as the song has it (a track's own input, still
    Tracktion's, through its instance). Arming, unlike choosing an input, isn't refused
    while recording, as Tracktion's instances let it be. Test: the desk comparison, with
    both songs now playing (Tracktion's through its context, the engine's held alone) and
    an input going to two tracks on each, ends with every track shown, the surfaces banked
    to the start and both tracks armed and disarmed from their record buttons: the arming
    reaches the held song (4 times) and every step's lights are Tracktion's. (The random
    steps alone pressed one of those buttons with its track in view about once in 300.)
    Failing with no inputs found going to the track: nothing armed, and the record light
    out where Tracktion's lit.

    15h-6e-11g-7: a move reaches the play head of a song the engine holds. Run with every
    song held (ELSEWHERE_HOLD_SONGS, a switch for finding what's left; 35 of 3249 checks
    failed, most of them tests reaching for Tracktion's instances or asking for a context
    themselves, listed in the notes), two were the transport's: moving the play head, and a
    recording thrown away going back to where playing started. Moving it put the position
    on Tracktion's transport and a context's play head, but where the engine holds the song
    there's no context, so the engine's play head stayed where it was, and the transport,
    keeping where the song's been heard, read the old place back. The move now reaches the
    engine's play head (hostPutsPlayHead, as a context's is moved). Test: a song held by the
    engine alone, moved: its play head there, and read back there; recorded from 1.5 s and
    stopped, thrown away: back at 1.5 s. With every song held, the song transport tests
    now fail only where they ask for a context. Failing with the play head not moved: the
    move check fails (the throwing away still passes, its move coming another way).

    15h-6e-11g-8: what the engine leaves to Tracktion, and what goes quiet while recording,
    read from the song where it holds the song. Whether the engine can play a song live
    (whyNotLive: not with a track recorded on another, or played into another that isn't
    sending) and whether a track's clips go quiet while something records over it asked
    Tracktion's context's instances of the inputs: where the engine holds the song there
    are none, so a song it can't play would have been held anyway. Both now read the song
    where there's no context (edits::songInputRoutes: each input the song has, its device,
    and the targets it goes to, armed or not). A track's own input is kept in the song by
    its track and kind (sourceTrack, type), not a device ID: found that way, as a lookup by
    ID missed it (and so did the surface's arming of one, from 11g-6). Test: a track's
    output armed to record on another, the context freed, and played again with songs held
    alone: not held, turned away before it's built, and Tracktion's context plays it.
    (Disconnecting kept the first context, so holding was never asked until it was freed.)
    Failing with the song's inputs not read: held. Where clips go quiet is the same read,
    not yet tested on its own.

    15h-6e-11g-9: recording into a Session slot, with the song held by the engine. A slot's
    take was found, started and stopped through Tracktion's instance of the track's input:
    where the engine holds the song there's none, so there was "no input". Where there's no
    context, the track's input is now found from the song (the first going to the track),
    and its take started and stopped through the engine's own recording of it (an audio
    input's or a MIDI input's, kept while the song's held), stopped where the engine has the
    song. Test: the slot recording tests (audio, and six notes played on a MIDI input) run
    again with the song held alone all through: each starts, the take's in the slot,
    looping in whole bars and launched, with what was played (the interface's level, the six
    notes, timed on the engine's clock), the input still the track's and armed, nothing
    recorded on the track, and the take counted as one with no context. (Held only as it
    connected, playing let go of the song and made a context, so the test keeps the switch
    on until it stops.) Failing with the held take never stopped: a clip of no length, not
    launched. The check that every MIDI message heard while recording was timed as
    Tracktion's instance would have timed it now counts those heard with no context apart
    (there's no instance to time them): the held take's twelve.

    15h-6e-11g-10: the last of the app's asking Tracktion's instances of the inputs. A
    track's own input is armed and disarmed from its device, as the song has it: the node it
    has in the song (kept by its track and kind) where it goes somewhere; routing one is
    still Tracktion's, as Tracktion switches the track's device on and off with it. The
    control surface arms every input that way, a track's own too. The showcase clears its
    tracks' inputs from the song's routes, and the input check (--input-check) routes and
    arms its input from the device manager's list. Test: a track's own input routed and
    armed onto another, the context freed, then disarmed and armed again from its device:
    the song has it each time. Failing with the track's own input refused: neither. The
    showcase built (its song saved with no input going anywhere) and the input check run
    (Input 3 to the track, the track's meter reading it), by hand.

    15h-6e-11g-11: a song the engine holds restarted with the device. As the device starts
    again (its rate or buffer size changed) or its devices are reloaded, Tracktion's device
    manager restarts each context: lines its clock up with the device's again (the device's
    time starting over) and has its song rebuilt for the device as it is now. A song the
    engine holds has no context, so it kept its first lining up and its first build. The
    device manager now tells the engine once the contexts are restarted (a patch,
    songs-played-by-host: onHostDevicesRestarted, set as a song's first held), and the
    engine does the same for each song it holds: its clock lined up again as it next plays,
    and the song restarted (built again where the device's rate or block size changed, as
    the engine's rebuild in place declines then). Test: a song held alone, playing through
    the device layer, the device's buffer size changed from 512 to 1024 as it plays: the
    song restarted with it, still held with no context, every block played, moving a second
    in a second, the tone after it heard, and its clock 0.02 s from the device's. Failing
    with the clock not lined up again: 0.93 s apart (where the device's time was as it
    restarted). The engine plays on either way, its blocks taken in pieces.

    15h-6e-11g-12: every live song case played held on the device layer, compared with the
    context. Each song the live cases play (those not changed as they play) is also played
    by the engine holding it alone, through the device layer and the pretend device, and
    has to come out the same to the bit as the engine playing it through Tracktion's
    context, from where its sound starts. Two things in the test, not the engine, kept them
    apart at first. The held song sat stopped on the device for a while before it played,
    and devices that run on their own whether a note's playing or not (Mono's oscillators,
    Haze's drift, Echo's and Reverb's movement, Amp's noise) had moved on by the time the
    notes came: it now plays from the first block it's held for, as the context's rig does.
    And the device rig's engine didn't know Elsewhere's plug-ins, so a hosted effect wasn't
    loaded and its sound passed through untouched: it's now told them, as the app's engine
    is. Three more were the same kind of thing: Tracktion restarts playback once each new
    audio clip's sound is ready, so a song with audio is now left until that's happened
    before it's held, rather than rebuilt in the middle of what's compared; automated
    controls start from where their curves have them, as they do by the time the rig
    plays; and the pretend device now offers the block size it's set to when that isn't a
    common one (300 samples fell back to 512). A case that only plays alike or with the
    same sound through the context (a hosted instrument, audio stretched as it plays) is
    held to the same standard here. A track's fader moved by its automation can still come
    out a few millionths apart (below -97 dB), not yet found why, so those pass within
    -80 dB and are counted apart. Three kinds of case aren't the same from one held play to
    the next, so they aren't compared yet and the summary counts them: any played from
    partway in (a race at the jump, which one differs changing from run to run), an
    own-type hosted plug-in's controls moved by modulators, and audio files at other rates
    (in some runs apart from the second block on). All are for finding before songs are
    held by default, the first above all, as the app jumps all the time. For test runs, the app also prints how many songs it held and why it didn't hold the
    others (the engine off, the hosted interface, no device, the song's inputs, what wasn't
    built, its plan), for the survey before songs are held by default. Failing with the
    plug-ins not known: every hosted effect's case differs, its sound up to four times as
    loud.

    15h-6e-11g-13: two of the held races found. Amp's cabinet is a convolution, and an
    impulse response set immediately (as the device is prepared) didn't drop one handed
    over to the audio thread a moment before and not yet picked up, so in some plays the
    older one was faded in over it as the song started, and stayed. An immediate one now
    replaces anything waiting. That was a real fault in the device, not the test: a song
    could start with the cabinet it had a moment before. And the test held a song with the
    restarts asked for by making it still to come, so one of them rebuilt the song a block
    or so into playing; they're now done first, as they would be long before play in the
    app. Still not the same from one held play to the next, so still not compared: a few
    cases from partway in (a song with tempo and time signature changes, and modulators
    kept to the song's time, each about one run in three), a hosted effect's controls moved
    by modulators, and audio files at other rates. Failing with the old convolver: an IR
    set immediately comes out up to 44 apart from what it should.

    15h-6e-11g-14: the last held race found, and every case compared. A held song was built
    again each time play was asked for: once as the play head was set and again as play
    started, a few milliseconds apart. The second build's plan was handed over at the next
    block, and in some plays that was a block into playing, so the song's devices started
    over from the second block on (one sample apart for some songs, the rest of the song for
    others). A context isn't made again when there is one unless it's asked to be, and now
    a held song isn't either: one already held, built for the device as it is and with its
    inputs as they were, is kept as play starts, and built again only when the song, its
    inputs or the device change. Each play
    start is now one build, not two. Every live case played held is compared now: from
    partway in, a hosted effect's controls moved by modulators and audio files at other
    rates were all this race. Failing with a held song built again each time: no play start
    keeps it.

    15h-6e-11g-15: an input routed to a track as a song the engine holds alone plays is
    heard. Through a context, Tracktion's instances of the input see the routing change and
    the graph's built again; a held song has none of them, so an input routed only once it
    was playing was never heard until the next play. The song now listens for its inputs'
    routing itself, as it does for their arming, and builds its inputs anew as it plays.
    The input test now also routes one to a held song that's already playing: every block
    heard, in order. Failing with the song not listening: none heard.

    15h-6e-11g-16: every song the engine plays is held by it alone by default, with no
    context of Tracktion's made for it (ELSEWHERE_HOLD_SONGS=0 goes back to contexts, for
    now). Run with every song held, the engine's checks failed only where a test set a song
    up through Tracktion's context or its instances of the inputs, or checked what the
    context does: twelve tests, each with a held version of its own. Those now ask for
    contexts while they run (WithContexts), and every check passes held by default; turning
    them into held tests is part of the clean-up. A song is still played through a context
    where it can't be held: with no main output (the app's checks run without an audio
    device, so most of their songs are), one rendering, a preview, the hosted interface, or
    a song the engine can't play. Why a song's plan keeps it from being held is now said.

    15h-6e-11g-17: songs held by default play in the app. The app's audio device opens as its
    engine is made, before the engine puts in what plays its songs through the device layer,
    so the device went on playing through JUCE's device manager alone, which plays a song
    only through a context: a held song had nothing playing it, and play did nothing. (The
    checks never saw it, as their devices open after.) The engine's guest is now put in for a
    device already playing as the engine's set up. With it in on a real device for the first
    time, more showed in the checks' runs. Three were of a guest playing what isn't its
    own. Songs are kept in one list for every engine, and each guest played them all, so a
    song was played on two devices' threads at once: each engine's songs are now played
    through its own device alone. An engine had one guest for all its devices, each device
    opened pointing it at itself, so the app's device, still running beside a pretend one,
    played the song with it too (a take recorded with blocks out of turn): each device now
    has a guest of its own. And a device its engine no longer plays through (the hosted
    interface taken over, the device left running) plays nothing. A guest put in late
    plays through the engine only while its engine holds a song itself; anything else goes
    on through Tracktion's device manager as it did. The fourth was older, and only seen
    now a held song plays in the desk's check: a device the engine moved a control of (as
    it does every control while automation's written) left it where it last moved it once
    its graph was gone, so a surface reading the engine's control showed a fader's level
    from before it was changed. A device going now leaves its controls where they're set.
    Failing with the guest not put in: a song held with the device opened first gets no
    blocks; with controls left moved, the desk's check differs at its 108th step.

    15h-6e-11g-18: songs held with no main output. Most songs the app's suites opened weren't
    held: the song's opened as the app starts, before Tracktion's device manager has listed
    the device's outputs, and with no main output the engine turned it down, so Tracktion
    made a context. Now a song the engine holds itself plays with no main output, to nowhere,
    as a context's graph would; once the outputs are listed (or the main one's turned on
    again) the devices reload, the engine builds its songs again, and the song's heard. (A
    song a context plays still needs one: Tracktion's graph plays it otherwise.) Why a plan
    turns a song down is now said apart: the engine off, no main output, or no context and
    not held. Every song the app's suites open is held now, but for audio clips whose sound
    isn't ready yet. Failing as before: the song held with its main output off is turned down,
    and nothing's heard once the output's on again.
    And the app's audio device is closed as it quits, before its engine goes: with the
    engine's guest in it, the device's last block could reach Tracktion's device manager
    after it was gone. With no audio device open at all (the collaboration checks run with
    none), a song isn't held: nothing would play it, so it would never start recording, as
    a context's transport does with no blocks. A check run can now ask for several checks at
    once, between |s.

    The bridge goes last of the app, in one piece, once nothing else reads Tracktion's
    edit; then the tests, then 15h-8. Estimated: 40 to 60 more steps.

    15h-6b-1 is done, the first of the song's upgrades on the engine's tree. Saving already
    goes through the engine's tree and `TreeXml` alone; opening still makes Tracktion's tree
    and runs its upgrades there. Now names from before Elsewhere was renamed (node types,
    properties and devices' types beginning "TANDEM_" or "tandem") are spelt anew on the
    engine's tree as the song's read (`SongUpgrades.h`, plain C++), each property kept in its
    place where the old pass moved it to the end; presets and collaborators' parts go
    through the same. Still on Tracktion's tree as a song opens: Tracktion's own upgrade of
    songs older than Elsewhere, the old effects become devices (`OldEffects`) and what
    another app made becoming what Elsewhere can (`ImportedFeatures`); they follow. Tests:
    the renames, in place, of the root and when there's nothing to do (`CoreTests.cpp`); a
    project saved as Tandem saved it opening as it always has (`ProjectAudioTests.cpp`); the
    full suites.

    15h-6b-2 is done. The old effects (Tracktion's own, from before Elsewhere had devices of
    its own) become Elsewhere's devices on the engine's tree as a song or preset opens
    (`upgradeOldEffects`, `SongUpgrades.h`, plain C++), with their settings, automation,
    modulation and MIDI mappings, and the Sampler goes, its track named. Every number's
    worked out in floats just as before, so a project upgraded here saves exactly as it did.
    The app's pass on Tracktion's tree stays only to compare with, until 15h-7. Tests: an
    old effect becoming its device, its automation converted or let go, a MIDI mapping
    renamed, the Sampler going, and nothing left to do once upgraded (`CoreTests.cpp`); the
    engine's upgrade the same as the app's on both old-effects projects, five kinds and the
    Sampler, and four more with automation and a mapping (`EngineTests.cpp`,
    `DeviceTests.cpp`); the full suites.

    15h-6b-3 is done. What a song saved by another app built on Tracktion uses that
    Elsewhere can't make becomes what it can on the engine's tree as the song opens
    (`upgradeImportedFeatures`, `SongUpgrades.h`, plain C++): a rack that's a plain chain
    becomes its devices, other racks, inserts, clips' effects, clips of clips and the
    output's fades go, stretching becomes Elsewhere's, frozen and comped tracks play live,
    and what sounds different is noted, as before. The app's pass on Tracktion's tree stays
    only to compare with, until 15h-7. Still Tracktion's as a song opens: its own upgrade of
    songs older than Elsewhere, and fixing the transpose of audio that followed the song's
    key (which needs the song's key where each clip starts). Tests: racks unracked, with
    their ids, used twice and switched off; clips, tracks and the output; the notes, once
    each in the order found (`CoreTests.cpp`); the engine's upgrade the same as the app's on
    the imported project (`EngineTests.cpp`); the full suites.

    15h-6b-4 is done. An audio clip following the song's key (one Elsewhere marks as it
    brings in a file that names its key, or one from another app) becomes its transpose
    where it starts, fixed, on the engine's tree as the song's read, before the edit's made
    (`fixKeyFollowingClips`, `SongUpgrades.h`): found with the engine's own key at a time
    and the nearest way to it (`StretchPlan::keyAt`, `followingKey`, now shared with the
    stretch plan), where it was done on Tracktion's clips once the edit was made. The app's
    pass on the edit stays only to compare with, until 15h-7. Left of opening on Tracktion's
    side: its own upgrade of songs from its oldest formats (`updateLegacyEdit`), which turns
    every song into XML and back as it opens even when there's nothing to do; that's next.
    Tests: clips in two keys, one transposed already, fixed the nearest way, one not
    following left alone (`CoreTests.cpp`); the engine's fix the same as the app's on the
    imported project (`EngineTests.cpp`); the full suites.

    15h-6b-5 is done. A song in today's format is brought up to date by the engine as it's
    read (`upgradeTracktionFormat`, `SongUpgrades.h`), with no trip through Tracktion's
    conversion, which turned every song into XML and back as it opened: each device given
    its (empty) list of what modulates it, tracks' tags tidied, marker tracks made one, the
    timecode named as today and inputs' targets named as today, just as Tracktion's did. A
    song with anything only Tracktion's oldest formats had (no project id, the old view,
    tempo, clip, effect, sequence and LFO nodes, items named by "mediaId", folders by
    "parentId": `isInTracktionsOldFormats`), or one in Tracktion's binary form, still goes
    through Tracktion's conversion; whether the engine takes those on or leaves them to an
    import is for 15h-8. Tests: each step, and each sign of an old format
    (`CoreTests.cpp`); a song saved by Elsewhere with something for each step, and the
    old-effects song once saved, the same as by Tracktion's, and every song the engine tests
    read in today's format compared with Tracktion's as it's read (`EngineTests.cpp`); the
    full suites.

    The order of the rest of 15h-6 changes: the views hold devices (each one's window, its
    controls on the strip, its menu), and devices are still Tracktion's plug-ins, wrapped
    round the engine's. So the devices and hosted plug-ins come off Tracktion's plug-in
    (15h-6f) before the views (15h-6c), and mixing, routing and takes (15h-6d) follow the
    devices too, since a track's volume, pan, meter and sends are devices of its.

    15h-6c-0, on the way: the app's fader and gain sums (a level in dB as a fader's position
    and back, a level as a gain) are the engine's (`Fader`, `VolumeAndPan.h`), in the mixer,
    the fader's text box, the control surfaces, the song writer and renders, where they were
    Tracktion's. They're the same sums. Tests: the full suites.

    15h-6f, the devices off Tracktion's plug-in, in these parts. Elsewhere's devices are
    already the engine's (`ElsewhereDevice`, a `DeviceProcessor`), and hosted plug-ins are
    the engine's to play; what stands between the app and them is Tracktion's plug-in
    wrapped round each (`DevicePlugin`, the hosted wrapper, Tracktion's volume and meter),
    about 160 lines of the app naming `te::Plugin` and 110 its parameter, through which
    the app makes devices, opens their windows, keeps their presets and works their
    controls.
    - 15h-6f-1, a device's controls the engine's alone: `SongControl` (every device panel,
      MIDI learn, the control surfaces, modulators) known by device and control id, its
      gestures, automation writing and value the engine's, without Tracktion's parameter.
    - 15h-6f-2, a device turned on and off, removed and moved by the engine alone, with
      what goes with it (its window closed, its automation lanes hidden, its selection let
      go) the views' to do on hearing of it, by id.
    - 15h-6f-3, devices made by the engine: a device's node made from its kind (and a
      hosted plug-in's from its description), put in the song by the engine's edits, in
      place of Tracktion's plug-in cache, for the device menus and the tools that add
      devices (mastering, Showcase, Somewhere's link).
    - 15h-6f-4, windows and editors: a device's window and a hosted plug-in's editor by the
      device's id, with no Tracktion editor component in between.
    - 15h-6f-5, presets kept and put back by the engine, on the device's node.
    - 15h-6f-6, meters, the volume and pan and the key input by id (the mixer, headers,
      surfaces), with the engine's meters and fader.
    - 15h-6f-7, no wrapper: nothing in the app finds an Elsewhere device through Tracktion's
      plug-in (`deviceOf`), and what refreshes Tracktion's copies of controls as the song
      changes (collaboration, undo) goes with them.

    15h-6f-1a: where the song keeps each control's value is the engine's rule
    (`song::keptValueOf`, `SongEdits.h`): a track's or the song's fader keeps its volume and
    pan, a send its level, a modulator whether it's on and an LFO its settings, each under
    its own name, one of Elsewhere's devices each control under the control's id, and a
    hosted plug-in none (the plug-in has them). A control known by id (`SongControl`) finds
    its device's node by id (`song::deviceOrModulatorWithId`, then by where it last was) and
    reads, sets and tells whether it's modulated from there, no longer asking Tracktion's
    parameter where its value is kept. (It still begins and ends gestures, and tells the
    device playing, through Tracktion's parameter: 15h-6f-1b.) Tests: for every control in
    the 74 songs played against Tracktion's (6349 with every song), the modulators' and the
    sends' and folders', the engine's rule keeps it where Tracktion's parameter does
    (`EngineTests.cpp`); the full suites.

    The rest of 15h-6f-1, in order, since each leans on the one before:
    - 15h-6f-1b, the engine plays every modulator: one whose own controls are modulated, and
      one on a control the engine doesn't move yet, which Tracktion plays now, so no control
      takes its value from Tracktion's modulation.
    - 15h-6f-1c, the app moves controls only through `SongControl`: the Somewhere link, the
      plain window for a plug-in with no editor, presets, mastering, the modulators' set-up
      and the mixer's, which set Tracktion's parameters themselves now.
    - 15h-6f-1d, automation writing hears moves from `SongControl` and a hosted plug-in's
      own window, by id, not from Tracktion's parameters.
    - 15h-6f-1e, an engine control takes where it's set from the song (its device's node),
      not from Tracktion's parameter, and `SongControl` holds no Tracktion parameter.

    15h-6f-1c: every live move of a control goes through `SongControl` (its gestures, its
    setting, by value or 0 to 1): the Somewhere link's knobs, fader, pan, chaos pad and
    performance effects, the plain window for a plug-in with no editor, the control
    surfaces' faders, pans and send levels, MIDI learn's mappings, presets, mastering's
    targets and gains, a new LFO's settings, a return's mix and the Showcase's levels, where
    each set Tracktion's parameter itself (the same sums, through `edits::setParameter` and
    the fader and pan helpers). A pan within half a percent of the centre goes on it
    (`Fader::panSnappedToCentre`). Left setting Tracktion's parameters: songs imported from
    other apps' files as they're built, the developer's test commands, and a hosted
    plug-in's own window (15h-6f-1d). Tests: the full suites.

    15h-6f-1d: automation writing hears what moves a control by the control's id
    (`AutomationWriting::touched`, `moved` and `letGo`): `SongControl` says so as it begins
    and ends a gesture and sets a control, and a hosted plug-in as its own window does. It no
    longer listens to Tracktion's parameters, so something that sets one without moving the
    control (an undo, a collaborator's change) isn't written as a move, where it could have
    been. (A plug-in hosted by Tracktion's own type, `--tracktion-hosted-type`, is still
    heard through Tracktion's parameter until that type goes.) Tests: a move heard by id is
    written, and Tracktion's parameter set by something else isn't (`EngineTests.cpp`); the
    full suites.

    What's left of 15h-6f-1 waits on 15h-6a, and on the mixing:
    - 15h-6f-1e needs the song's own tree to hear changes from. An engine control taking
      where it's set from the song means hearing every change to its device's node as it's
      made; today the engine's tree is a mirror of Tracktion's, which can be made again
      (the kept mirror giving way to the history's) while the song's open, so nothing can
      listen to it for the song's life. Once the mirror's turned round (15h-6a) and
      `OpenSong` owns the song's tree, each device's controls follow their node there, and
      Tracktion's parameter is set from them only for what Tracktion still plays.
    - 15h-6f-1b comes down to a folder's fader: the app's modulators only move devices on
      their own track, and the engine moves every one of those but a folder's volume, which
      works on the tracks inside it from Tracktion's folder track. It moves with the folders'
      faders in the mixing (15h-6d). A modulator moving another modulator, or one of
      Tracktion's other kinds, only comes in a song another app made, and is for 15h-8's
      import.
    So 15h-6a goes next.

    15h-6a, the mirror turned round, in these parts. Today changes go one way: the engine's
    edits write Tracktion's tree (`EditSongWriter::apply`), the mirror hears each write and
    changes the engine's tree to match, and the history keeps what came through Tracktion's
    UndoManager; collaborators' changes go straight onto Tracktion's tree.
    - 15h-6a-1, one mirror for the song's life: made the first time anything asks, and the
      history's undo kept on that one, where the history made a second (so the views, the
      routing and the ids saw one tree, then another).
    - 15h-6a-2, the song's tree and history held with the open song, so what listens to the
      tree does for the song's life (and 15h-6f-1e can follow each device's node).
    - 15h-6a-3, the engine's edits applied to the engine's tree first and kept in its
      history, then put to Tracktion's tree for what still reads it, the mirror letting the
      echo by.
    - 15h-6a-4, what still writes Tracktion's tree itself (devices keeping their settings,
      hosted plug-ins, what Tracktion does when the app asks it to make a plug-in or a
      track) coming back as the engine's changes, so undo keeps them with no UndoManager.
    - 15h-6a-5, collaboration sending and applying the engine's changes, not Tracktion's.

    15h-6a-1: the song has one mirror (`songMirrorOf`, `SongState.h`), made the first time
    anything asks for the song's tree and kept for the song's life; the engine's history
    keeps its undo on that one (`EditHistory`), where it made one of its own and the views
    went on seeing the first. Tests: the full suites.

    15h-6f-1e, for Elsewhere's devices: each device's controls take where they're set from
    the song, not from Tracktion's parameters. The song's devices (`SongDevices`) hear every
    change to the song's tree, from the first device kept for the song's life (its one
    mirror, from 15h-6a-1), and set a device's controls from its node as it changes, is put
    back or the tree's made again. Tracktion's value is handed over only where Tracktion
    still moves a control: a modulator Tracktion plays, its automation while automation's
    written, and a device Tracktion plays itself (`--tracktion-engine`, or Tracktion's
    render to compare with), for each block it plays and no longer
    (`TracktionControls::handOver` and `takeBack`). A device not in a song (one made
    alone, or not put in yet) follows its plug-in until it's put in. Hosted plug-ins'
    controls and the faders still follow Tracktion's, for now. Tests: the full suites (the
    songs played against Tracktion's, automation, modulation and undo among them).

    15h-6a-2: most of it came with 15h-6a-1, since everything that reads or listens to the
    song's tree (the views through `OpenSong`, the history, the devices) shares its one
    mirror for the song's life. The open project now holds it too, from when the song's
    opened (`Project`), so the song's tree lives as long as the project does rather than
    for as long as something happens to ask for it. Tests: the full suites.

    15h-6a-3a: the engine's own edits are kept as steps to undo by its history directly
    (`EditHistory::EngineEdit`), not through Tracktion's UndoManager: each one written to
    Tracktion's tree without it, and the first change the song hears while it's written
    (the mirror hears each change before anything answering it) kept as part of the step
    under way. What answers it keeps its own way of being kept, as before. The UndoManager
    still says a change was made, so Tracktion marks the song as changed and closes the
    step once things go quiet, as it always has. With the engine off (no history) the
    UndoManager keeps them as before. Tests: the full suites.

    The rest of 15h-6a waits on the pieces it serves. Every write the app makes through
    Tracktion's objects with its UndoManager (a curve's points where the song doesn't hold
    the curve, a track device's inputs, the drum sections) is already kept by the engine's
    history through the UndoManager's delegate, and goes as each piece moves to the
    engine's edits; applying the engine's edits to its tree before Tracktion's (15h-6a-3b)
    matters once Tracktion's tree stops being read, so it goes with 15h-6h.

    15h-6f-2a: a device turned on and off and taken out by id through the engine's edits
    alone (`SongDevice::setOn` and `remove`, the control surfaces' master devices, and
    `edits::setDeviceEnabled` and `deleteDevice` for a device in the song). Taking one out
    (`song::deleteDevice`) hides any lane a track shows of it or its macros (an automation
    track showing one goes), as Tracktion did; its window and selection go as the views
    hear of it (`PluginWindow` on its node leaving, `EditSelection` dropping what leaves).
    Whether a device can be turned off is the engine's (`song::canBeTurnedOff`: a level
    meter, a freeze point and a patch bay stay on). Nothing reads Tracktion's CPU reading
    for a device, so it's no longer zeroed for one turned off. Tests: "device on and off by
    id", "device taken out by id".

    15h-6f-3a: a new device is made by the engine. Its node comes from its kind
    (`DeviceRegistry::newState`: its type, a new id, and the settings one of Elsewhere's
    starts with, an Amp's home settings), it's put in by the engine's edits
    (`edits::addDevice`), and Tracktion makes its plug-in as it hears of it, as it does for
    a device put back by undo. The device menus (`PluginMenu` hands back what's chosen, not
    a plug-in made for it), the mixer's EQ, Showcase, mastering, the returns, Somewhere's
    beats and controls, the live tap, the master meter and the dev tools all add devices
    this way. A hosted plug-in is still made by Tracktion's cache from its description
    (15h-6f-3b), and so is one going on a folder's list, which takes only a few of
    Tracktion's own kinds. Tests: "device made by the engine".

    15h-6f-3b: a hosted plug-in is made by the engine too. Its node comes from its
    description (`DeviceRegistry::newHostedState`: what it's known by, a new id, on), the
    same properties in the same order as Tracktion's cache starts one, and it's put in by the
    engine's edits (`edits::addHostedDevice`); Elsewhere's own hosted type plays it once
    Tracktion hears of it. Its settings come from the plug-in when it's saved, as before.
    Where Tracktion's own hosting is asked for (`--tracktion-hosted-type`), for a format
    Elsewhere's hosts don't play, and on a folder's list, Tracktion's cache still makes it.
    Tests: "hosted plug-in made by the engine", in each format Surge is found in.

    15h-6f-4: a device's window is kept by the device's id (its song and id, not Tracktion's
    plug-in), and shows Elsewhere's own editor, a `DeviceEditor`: an Elsewhere device's
    panel (made by the window from the device, no longer asked of Tracktion's plug-in), a
    hosted plug-in's own editor, or a grid of knobs. No Tracktion editor component is left
    in between. A window can be closed, and asked if it's showing, by the id alone; one
    still open for a device as it was before an undo brought it back gives way to one for
    the device as it is. The window still reaches the device through Tracktion's plug-in
    for its name, its going and its saved state, until 15h-6f-7. Tests: "device windows by
    id", the device suite's panels, and the host suite's windows.

    15h-6f-5: a device's preset is kept and put back by the engine, on the device's node.
    Saving writes the device's node with every control's value listed
    (`engine::song::presetOf`, written by the engine's XML writer), the same to the byte as
    presets have always been saved. Loading puts each setting on the node, then each
    control's value where the song keeps it (`engine::song::putPreset`), as one step to
    undo; the engine's controls follow the node, as they do for undo and collaboration.
    A control the song doesn't keep (one of Tracktion's own kinds) is set through
    `SongControl`. A hosted plug-in's settings, and Tracktion's own instruments', are still
    given through Tracktion's plug-in, as the plug-in is what reads them. Tests: "presets by
    the engine", an Amp's preset saved, put back and undone.

    15h-6f-6a: the mixer's strips, the track headers and the session view find a track's
    fader, pan and meter from the track's id (`SongMixer::volumeOf`, `panOf`, `meterOf`, on
    the engine's `song::faderOf` and `song::levelMeterOf`, the song's output's included),
    not Tracktion's volume and meter plug-ins. A meter reads the engine's meter for the
    device's id (`Meters::Tap (edit, id)`), and Tracktion's measurer too only while
    Tracktion plays the song. The key input by id (15h-6f-6b) and the control surfaces'
    meters (15h-6f-6c) follow. Tests: "mixer by ids".

    15h-6f-6b: whether a device takes a key, and how many inputs its key is wired for, are
    the engine's to say: its device's channels (`SongDevices::channelsOf`: one of
    Elsewhere's has a pair in and out, and a pair more for a key if its kind takes one; a
    hosted plug-in as many as it says), with Tracktion's plug-in asked only for one of
    Tracktion's own kinds (the fader, a send). `SongMixer::canKey` and `setKey`, which the
    device views use by id, no longer ask Tracktion's plug-in. Tests: "keys by the
    engine", every kind of device, Surge in each format and the fader against Tracktion's
    plug-in, and the routing suite's keys.

    15h-6f-6c: the control surface's meters are found by the engine too: a fader's track's
    level meter from the track's node (`song::levelMeterOf`), its meter read by the
    device's id (`Meters::Tap (edit, id)`), kept by song and id rather than by Tracktion's
    plug-in. Tests: the full suites (the surface against Tracktion's, and "mixer by ids"
    for the meter found).

16. **Benchmarks.** How the engine stands against Tracktion, measured: CPU per block live and the time
    to render, for the songs from step 7's comparison and larger ones, at several block sizes and
    thread counts, growing from `--perf-test` (which runs on both engines from 9d-3). First to look
    at: how the engine shares a block's work among many workers, where it trails Tracktion. Then the same for
    whatever replaces JUCE, against JUCE. Results are kept in the repo so a change that slows the
    engine shows up.

    Done ahead of the rest of 15h, while Tracktion is still there to measure against: `--benchmark
    <folder>` (PerfTest.cpp, see docs/benchmarks/README.md) makes four songs the same every time (8
    and 64 instruments, a mix of 32 with submixes, sends and a return, and 32 audio tracks), plays
    each live as an interface would (buffers of 64, 256 and 1024 on 1, 4 and every thread) and
    renders 60 seconds of each, on both engines, checking each render is the full length and not
    silent. It writes every measurement to benchmark.tsv and a summary; `--against` an earlier
    run sets the engine's times beside it and fails if any is more than 15% slower.
    scripts/benchmarks/report.py makes a PDF of a run, with charts. The first full run on the
    machine the engine is built on is kept in docs/benchmarks (apple-m3.tsv, its summary, notes
    and the PDF): the starting point, made before any work on speed.
    What it shows: on one thread the engine is level with Tracktion live; on several its mean
    time per callback is often higher, though its 99th percentile is often much lower (fewer late
    callbacks); and it renders two to four and a half times slower, because a render plays on one
    thread (its Player is made with no workers). Every shortcoming is fixed before the engine is
    published (the API, 17), each measured against this run: renders on every thread first, then
    how a block's work is shared among the workers live.
    Found by it, and fixed: a device played live was prepared again (reset) each time the song
    changed as it played, on the main thread while the audio thread was still playing it, as each
    new graph wraps its devices afresh and the wrapper prepared what it wraps. Most devices
    clicked or lost a note; Organic crashed (its grains lost their sounds under it). A processor
    now says what its preparing prepares (Processor::preparationKey); a new wrapper of a device
    already prepared for the same rate and block size, and still held, only sets up its own part
    (adopt). Test: core (a device wrapped again isn't prepared again while held; is for another
    rate; is once nothing holds it), the benchmark run through where it crashed; the full suites.

    The order from here: the engine is made faster than Tracktion before Tracktion is taken out,
    so it can still be measured against it. The performance steps (16a on) come before the rest
    of 15h; each is benchmarked against the first run (`--against docs/benchmarks/apple-m3.tsv`)
    and the report remade, until the engine is ahead across the board. Then 15h, then the API.

16a. **Renders on every thread.** A render's Player had no workers, so it played on one core.
    Render::Options::workers (by default one fewer than the machine's threads; 0 for none)
    sets them; a render's workers aren't real-time. Bit-exact as before (every node sums its
    inputs in the same order however many workers). Against the starting point every render is
    2.1 to 4.6 times as fast: 32 audio tracks now renders faster than Tracktion (0.80x its time),
    64 instruments in the same time, a mix of 32 at 1.07x and 8 instruments at 1.31x. Live is
    unchanged. Results: docs/benchmarks/apple-m3-16a.* (the report shows progress against the
    first run: report.py --before). Next, 16b: the engine stops gaining from more threads at
    about four, live and rendering, and a worker can wake up to a millisecond late for a block.
    Test: the render groups, bit-exact; the benchmark against the first run; the full suites.

16b. **Sharing a block among threads.** Timing each worker showed why the engine stopped gaining
    at four threads: playing live with no device, the engine started a real-time worker for
    every thread asked for, and macOS keeps real-time threads on a Mac's performance cores (four
    on the M3), so the others began each block only as it ended. A device's workgroup never
    allows that (on this Mac it runs at most 4 threads at once), so the app was already playing
    with 3 workers; with no device the engine now caps its live workers the same way
    (numFastThreads, RealtimeThread.h). Ordinary-priority workers on the efficiency cores, as
    Tracktion's are in effect (it asks for real time from the thread that makes them), were
    measured too: a third lower mean, but 16-20 ms worst callbacks, as the system can pause
    one mid-node and the block waits. Not taken. Also: workers wait on a count that can't
    miss a block (C++20 atomic wait, in place of a condition variable that could sleep through
    one for 1 ms); the counters every thread touches each have a cache line; each node's cost
    is measured as it plays and a block starts the chains with the most work below them first
    (Plan::rankNodes, every 16 blocks), so what's left at the end is light, and a new plan
    takes its costs from the last. Renders gained from it (8 instruments 4.22 to 3.57 s, 64
    instruments 15.86 to 15.08 s, a mix of 32 8.11 to 7.46 s). On eight threads the engine has
    104 late callbacks against Tracktion's 541; its mean is higher there, as its workers are
    real-time. Renders: faster than Tracktion in three of four songs. Results:
    docs/benchmarks/apple-m3-16b.*. Still behind: one thread at 64 samples on the smaller songs
    (about 10%), the 99th percentile of a mix of 32 at 1024 samples, rendering 8 instruments
    (1.11x). Test: core, live and render groups; the benchmark against the first run; the full
    suites.

16c. **Renders choose how many threads; fairer measurements.** Player::Workers::tune (renders
    only): blocks alternate between every worker and as many as the fast cores hold, the
    faster is kept, and it's tried again every 2048 blocks; workers left out sit blocks out.
    A song of a few heavy chains renders faster on the fast cores alone (a slow core that takes
    one holds the block up); a song of many gains from every core. 8 instruments now renders in
    0.88x Tracktion's time (3.57 s to 2.83 s), 64 instruments 0.96x, 32 audio tracks 0.79x, a
    mix of 32 1.07x (0.99x and 1.03x in other runs). The benchmark alternates which engine goes
    first and plays both briefly before measuring: the first measurement of every run (8
    instruments, 64 samples, one thread) had the engine at 1.1-1.2x, but level in processes of
    their own. A mix of 32's 99th percentile at 1024 is level over alternating runs; its worst
    block (22 ms against 14) is every node about twice as slow, the system slowing the cores,
    to be settled by measuring through a device's workgroup. Late callbacks on four and eight
    threads: 234 against Tracktion's 737. Results: docs/benchmarks/apple-m3-16c.*. Next: one
    thread at 64 samples, 32 audio tracks cost about 9% more a callback. Test: graph (a tuning
    player plays the same to the bit as one with no workers, through its trials); core, render
    and live groups; the benchmark; the full suites.

16d. **Audio files read from memory.** Sampling both engines on 32 audio tracks showed the engine
    reading files with system calls on the audio thread (a read and a seek per track per
    block, through a stream reader): most of its extra time there, and a wait on the disk in
    a callback if it's slow. FileReader now maps a WAV or AIFF into memory (JUCE's memory-mapped
    reader) and asks the system to load it in the background as it's opened (F_RDADVISE on
    macOS); other formats are read as a stream. 32 audio tracks at 64 samples went from
    1.05-1.12x Tracktion's time to 0.88-0.96x, and it renders in 0.74x. The trial that picks
    a render's thread count is longer (128 blocks of each) and keeps fewer workers only if
    they're 3% faster (one run had chosen wrongly). Every song now renders faster than on
    Tracktion (0.74x to 0.99x its time). Late callbacks on four and eight threads: 275
    against 772. The benchmark takes --only <song>. Results: docs/benchmarks/apple-m3-16d.*.
    Next: a mix of 32's 99th percentile at 256 samples on four and eight threads. Test: file
    reading (WAVs of 16, 24 and 32 bits mapped, and read the same to the bit as a stream from
    anywhere in them); graph (a tuning player through two trials); the benchmark; the full
    suites.
16e. **Real songs.** --song-check renders a real song on both engines and compares them, and
    times it live. On three real songs (13 to 17 tracks, recordings, Elsewhere's devices, sends,
    folders, a hosted reverb) the engine plays every one, renders each the same as Tracktion
    (the difference 117 to 131 dB below the music) and was never late live; but two rendered
    slower (1.18x and 1.10x). Two causes: shared among every thread, a dozen tracks spend more
    time waiting on each other than working, and the loudness measured for a WAV's broadcast
    chunk took a fifth of the render thread, a sample at a time. A render's thread trial now
    also tries one worker and none (straight through, waking no one), dropping any half as
    slow again as the best after eight blocks each; the loudness is measured a channel at a
    time over a chunk, adding up in the same order (the same readings); and it and the file's
    writing run on a thread of their own a few blocks behind. The three songs render in 0.71x
    to 0.83x Tracktion's time; the benchmark's renders 0.60x to 1.05x (64 instruments and the
    mix level within noise, as several runs of each showed). Late callbacks on four and eight
    threads: 245 against 613. Results: docs/benchmarks/apple-m3-16e.*. Test: loudness (the
    readings unchanged); graph (the tuning player); three real songs' renders the same to the
    byte as before; the benchmark; the full suites.
17. **A documented API.** The engine's cores as an API other engineers can build on: the song, the
    graph, devices, rendering, playback and recording, with reference documentation from the
    headers, guides and examples, and a promise about what stays stable between versions. The
    documentation is published on the web, at elsewhere.audio/api.

Steps 1 to 3 and 6 don't depend on each other's results and could go in any order; 7 needs 1 to 6; 9 needs
7 and 8; 10 and 11 need 9; 13 needs everything that plays sound.

## Existing projects

Projects keep opening unchanged because the engine reads and writes the file Elsewhere already saves:

- **Same file.** The project stays the same XML, node types, property names and values. The engine reads
  properties it doesn't use yet and writes them back as they were, so nothing is lost on the way through.
- **Same ids.** Item ids, plug-in types (`elsewherePoly`, `volume`, `auxsend` and so on), parameter ids and
  parameter order (automation is kept by position, as with the hosts).
- **Same plug-in state.** Devices save the same properties; hosted plug-ins keep the state format the hosts
  already match.
- **Same file paths.** Clip sources resolve as they do now (relative paths, `Samples/…` beside the project,
  the "Arrived" fallback), and new recordings get the same names.
- **Both directions.** While the fallback exists, a project saved by either engine opens in the other, and
  collaborators on different builds can share a folder.
- **Old names.** The Tandem-name upgrade, snapshot choice and recovery copies keep working on the tree.

The round-trip test from step 1 runs in every later test mode, and before the model switch (step 13) it
also runs on Nicholas's own project folder.

## Testing

Each piece has its own test mode taking an output folder, like `--device-test`:

```
Elsewhere --engine-test <outDir> [--suite tree|tempo|graph|render|transport|record|launch] [--projects <dir>]
```

It writes a report and any rendered files into `<outDir>` and exits non-zero on a failure. The core suites
need no Tracktion; the comparison suites run both engines.

- **Round trips.** Projects read and written back identical (step 1 on).
- **Against Tracktion.** The same conversion, render or recording done by both engines and compared. MIDI,
  devices and mixing must match to the sample; resampled or stretched audio within a set level (about
  -90 dB of difference) and to the sample in timing. Differences are written out as audio so they can be
  heard.
- **Real time against offline.** The same song played through a test device and rendered offline must
  match.
- **The existing test modes** (`--export-test`, `--mastering-test`, `--routing-test`, `--record-test`,
  `--takes-test`, `--midi-lanes-test`, `--project-audio-test`, the importers and the plug-in tests) run on
  both engines once the piece they cover has moved.
- **Builds** with `cmake --build build --target Elsewhere -j8`, on the Mac and in Windows CI, with the
  fallback both on and off.

## Where step 4 picks up

Step 4 replaces JUCE's interface with Elsewhere's own. By then the views no longer talk to Tracktion: they
read the song through `engine::Song`, the transport and meters through the engine, waveforms from the
engine's thumbnails, and plug-in editors through the hosts' native views (`PluginEditorView.mm`), which are
already Elsewhere's. What's still JUCE then: the components themselves, windows, menus, drawing, text,
`EditViewState` and the selection, and the non-interface parts the engine reaches through adapters
(audio-file readers and writers, files, threads, the `lame` encoder).

Step 13 moves each view off `te::` types. Doing that mechanically, without redesigning the views, keeps
step 3 about sound and step 4 about the interface, at the cost of touching the views twice. The other
choice is to rewrite each view as it moves off Tracktion, which merges the end of step 3 into step 4.

## Decisions for Nicholas

- **Tracktion's built-in effects** (step 5). Decided: they open as Elsewhere's devices, and Chorus,
  Phaser, Filter and Pitch are made as new devices.
- **Sampler and 4OSC** (step 5). Decided: 4OSC opens as Poly, with its notes and as much of its sound as
  Poly's controls can carry. The Sampler is dropped: sampling is Somewhere's job. It leaves the menu, and
  the Somewhere beat import stops making a Sampler track for keys played on a sample pad; those keys come
  in as their stem, as they already do when their sound can't be found (keys played by one of Somewhere's
  synths still get that Elsewhere device). A Sampler track in an old project keeps its notes but has no
  instrument, so it goes quiet; Elsewhere says so when the project opens.
- **Step 13 and the views** (above). Decided: they move mechanically first, the views as they are
  reading the engine's song, and are redesigned later, in step 4.
- **Audio-file formats.** Reading and writing WAV, AIFF, FLAC, Ogg and MP3 stays with JUCE behind an
  adapter during this step. Replacing it means Elsewhere's own WAV and AIFF code plus libFLAC and
  libvorbis (both BSD). Is that part of this step, step 4, or later?
- **One switch or several.** The plan uses one `--tracktion-engine` switch for everything finished. Separate
  switches per piece (rendering, playback, recording) would make it easier to pin down a problem, at the
  cost of more combinations to test.
