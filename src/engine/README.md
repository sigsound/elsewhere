# Engine

Elsewhere's own engine: the song, playing it, recording into it, rendering it and saving it, in plain C++20
with no JUCE or Tracktion Engine types. It's being built piece by piece to take over from Tracktion Engine;
`docs/own-engine.md` has the plan and the order.

So far:

- `Tree.h`: the song as a tree. A `Node` has a type, properties (text, in order) and children, the same
  structure the project file has. A live `Tree` changes only through `Op`s (set or remove a property;
  insert, remove or move a child), and each change hands back the `Op` that undoes it. Listeners hear every
  change.
- `TreeXml.h`: reads and writes the tree as XML, character for character as Elsewhere has always saved
  projects, so a project read and written back comes out the same.
- `Values.h`: reads numbers, whole numbers and switches from a property's text, the way projects have
  always been read, and writes numbers as text the way they've always been written.
- `TempoMap.h`: the song's tempo and time signatures, turning seconds into beats, beats into seconds, and
  both into bars and beats, to the last bit the same as Elsewhere always has. It's read from the song and
  never changes; a new one is made when the tempo does.
- `Processor.h`: one thing that makes or changes sound. A `Processor` is prepared for a sample rate and
  block size, then works on blocks: audio in place, MIDI (`MidiBuffer`: any length of message, with its time
  and source) read or rewritten, and where the song is (seconds, beats, tempo, playing, rendering). Its
  controls are `Parameter`s. Elsewhere's devices are processors.
- `VolumeAndPan.h`: the volume and pan on every track, on the song's output and in clips: fader positions
  and gains, pan laws, a gain that glides to each new setting, and the stage itself, which can also scale
  note velocities and take a folder's level on top.
- `Graph.h`: what plays, and playing it. A `Graph` is nodes (each running a processor, or only summing)
  and the connections between them; audio and MIDI travel together, a connection can carry a send's
  level, and a sidechain connection lands in a node's sidechain channels. `Plan::compile` turns a graph
  into something the audio thread can run: nodes in an order they can be processed, feedback refused,
  and every input delayed so that all that reaches a node lines up with its slowest input, to the
  sample. Match Level is a node setting. A `Player` runs plans, with worker threads taking nodes that
  don't depend on each other, and swaps in a new plan between blocks without the audio thread ever
  waiting; delays, send levels and Match Level carry on from one plan to the next, and old plans are
  deleted on the main thread. A node whose processor has automated controls can be played in pieces of
  about 3 ms, each told its own place in the song, so its controls follow their curves closely.
- `Clips.h`: a track's clips played into its chain. MIDI clips: each clip's notes and controllers at
  their times, its level on the velocities, and on a jump or at a clip's start the controllers, program
  and held notes it should be in the middle of. Audio clips: the file from where the clip starts in it,
  at its speed, round its loop, resampled to the song's rate, at its gain and pan, faded in and out on
  its curves, with a short fade wherever playback jumps or stops.
- `AudioReader.h`: what audio clips read their files through, so the core needs no file formats.
- `Stretch.h`: a clip's sound stretched to follow the tempo or its warp markers, or transposed or slowed
  with its pitch kept, rendered once into the file the clip plays from. Each segment of the clip goes
  through Signalsmith Stretch (`libs/signalsmith`), with short crossfades between them.
- `Lagrange.h`: the five-point resampler audio clips are played through.
- `SongGraph.h`: a `Song` (tracks and folders, what's in them, their devices, sends and returns, what's
  heard, the song's output chain) and the `Graph` it plays as, wired, lined up and summed in the order
  songs have always been played, so they come out the same to the bit. A song can ask to be told before
  every block where it is, for whatever keeps its own time (modulators, for now).
- `Render.h`: plays a song's graph offline, from a run-up before the start, through any tail, cutting
  blocks where the tempo changes, as an export always has. A `Render::Session` does it in two halves:
  prepared on the main thread, played through on a render thread.
- `StableSort.h`: a stable sort that doesn't allocate, which MIDI is sorted with so equal times keep the
  order they've always had.
- `History.h`: undo and redo as operations on the tree, in named transactions. Each change kept comes with
  the one that undoes it; changes it doesn't keep (someone else's, or bookkeeping) carry what it keeps
  along with them, so undoing never lands on the wrong node. Old transactions are dropped by the size of
  what they keep, weighed as the app's undo has always weighed it.
- `Collaboration.h`: how people working on the same song name its parts to each other (a path of steps by
  id, by Elsewhere's own cid, or by place among children of a type, and keys for each property), what
  isn't shared, and each collaborator's own range of item ids.
- `Song.h`: typed views over the tree (`engine::song`): tracks in the song's order, their clips, a MIDI
  clip's channel and notes, and what a MIDI clip plays, worked out as songs have always played them; an
  audio clip's place, loop, speed and fades; and `Routing`, which tracks are heard and where each one's
  sound goes.
- `SongEdits.h`: changes to the song, made the way the app makes them (`engine::song`): worked out from the
  tree and made as operations through a `Writer`, whoever holds the song. So far: muting, soloing and
  isolating tracks, clicks on solo, moving tracks (what of a drag can move, where it can go, where each
  lands), and sends (one for each return bus on every track heard on its own, made, taken off and
  switched before or after the fader), making tracks and folders with the devices they start with, and duplicating and deleting
  tracks (a copy's ids given new ones, the way references among them follow), naming and colouring them, clips' places (moved, stretched, offset) and taking them out, making clips
  (a name, a place and an id, with what the app's settings for new clips fill in, on a track or in a clip slot),
  splitting them and clearing regions (a split's copy, how a region covers a clip, trimming one back), and clips'
  gain, fades and loops, takes (added, numbered on and removed), any one setting set or removed as its text,
  a MIDI sequence's notes replaced (a drum section's, regenerated), devices put on, moved, taken out and
  turned on and off, clips moved to another track, tempo and time signatures (set, and new ones put in), and
  automation points (put in, taken out and moved), tracks' outputs, sidechains, modulators, inputs' targets
  and arming, and the loop.
- `MidiControl.h`: MIDI controls (`engine::midi`): which control a message moved, and the song's mappings of
  controls to parameters, read, matched and changed.
- `Mackie.h`: Mackie Control (`engine::mackie`): what a surface sends read as actions for the app, and the
  app's state shown on it, through a `Host` that sends its bytes and runs its timers.
- `MackieDesk.h`: a Mackie Control surface following a song: its faders on a bank of the song's channels,
  the transport, markers and a device's parameters read from a `Mixer` (the app's side) and only what
  changed sent; banking, and what the surface asks for put in the song's terms.
- `LiveMidiInput.h`: what a MIDI input plays live into a track, block by block: what came in since the last
  block, on the input's channel, with its program when the song jumps, and what was played recording round a
  loop played back on the passes after.
- `MidiIntake.h`: how a MIDI input takes in what's played on it: notes tidied and held to its shortest length,
  then filtered by channel and note, stamped, and given full velocity, as the input is set to.
- `RecordedMidi.h`: what a MIDI recording leaves in the song: merged into a clip it overlaps, or a new take of
  a clip, its messages put in at beats from the song's tempo on the clip's channel.
- `MidiSending.h`: what goes out of a MIDI output: messages waiting until they're due (and dropped if left
  from before a jump), the notes and pedal an output leaves on to let go of as playback stops, and the song's
  clock between blocks.
- `adapters/EditSongWriter.h`: the song's `Writer` while Tracktion's edit holds the song, making each change to
  the edit's tree through its UndoManager (or without it, for one that has never undone), so the engine's
  history keeps it and its tree hears of it (a track moved is the very one taken out and put back); and
  `engine::edits`, those changes for a `te::Track`.
- `adapters/LiveMidiInputNode.h`: a MIDI input played live through `LiveMidiInput`, as a node in the live
  graph in place of Tracktion's.
- `adapters/MidiIntakeHost.h`: each MIDI input's intake through `MidiIntake`, in place of Tracktion's.
- `adapters/RecordedMidiPlacement.h`: what MIDI recordings made put in the song through `RecordedMidi`, in
  place of Tracktion's input device.
- `adapters/MidiSendingHost.h`: what goes out of each MIDI output, timed and sent through `MidiSending`, in
  place of Tracktion's.
- `adapters/VolumeAndPanPlugin.h`: plays `VolumeAndPan` as Tracktion's volume and pan, which Tracktion makes
  in its place, so the app still finds a `te::VolumeAndPanPlugin` with the same settings and automation.
- `adapters/OwnEngine.h`: `engine::isOwn()`, whether the finished pieces play (`--tracktion-engine`,
  `ELSEWHERE_TRACKTION_ENGINE` or building with `-DELSEWHERE_OWN_ENGINE=OFF` switch back to Tracktion).
- `adapters/ProcessorPlugin.h`: shows a processor to Tracktion as a `te::Plugin`, turning Tracktion's
  set-up, blocks, MIDI and transport into the engine's and back.
- `adapters/SongFromEdit.h`: describes the song in a Tracktion edit as a `Song`, sharing its devices,
  while Tracktion still holds songs, or only the tracks a render picks (with the muted tracks that
  feed them still playing). Automation and modulators are Tracktion's for now: a device's controls are
  moved along their curves (and modulators) by Tracktion's parameters before each piece it plays, and a
  track's modulators play in its chain where Tracktion plays them. Anything the engine doesn't play yet
  (audio that follows the tempo, automation on sends, sidechains, hosted plug-ins, racks) is refused
  with the reason.
- `adapters/StretchedClips.h`: has the engine's `Stretch` make clips' stretched files (and warped
  copies) in Tracktion's place while the engine plays; Tracktion still works out the segments and when a
  file needs making again.
- `adapters/FileReader.h`: an audio file read as Tracktion's file cache reads it, for clips and `Stretch`.
- `adapters/RenderQueue.h`: runs exports, stems, batches and mastering's renders one after another,
  each played by the engine when it can and by Tracktion when it can't (the reason is logged), and
  written exactly as renders always have been.
- `adapters/ValueTreeMirror.h`: keeps an engine tree in step with a live `juce::ValueTree`, such as a
  Tracktion edit's state, change by change, and finds either's node for the other's. It's how the engine
  sees the song while Tracktion still holds it.
- `adapters/EditHistory.h`: an edit's undo and redo kept by `History`, in place of its UndoManager, with a
  clip or track put back the very one taken out.
- `adapters/EditItemIds.h`: new items' ids handed out by the engine from its tree of the song, from a
  collaborator's range once they've claimed one. Collaboration (`src/Collab.h`) names the song's parts
  through `Collaboration.h` on the same tree.
- `adapters/MackieSurface.h`: the engine's Mackie Control surface (`EngineSurface`) on MIDI ports of its own,
  opened through the device layer, following the open song and doing what it asks.
- `adapters/MidiLearn.h`: MIDI learn: listens to the MIDI inputs, maps controls in MIDI Map mode and moves
  what's mapped, through `MidiControl.h`.

`--engine-test <outDir> [--projects <dir>] [--device-baseline <file>]` runs the engine's own tests (`CoreTests.cpp`, `GraphTests.cpp` and `SongTests.cpp`, no frameworks),
then checks it against JUCE and Tracktion (`adapters/EngineTests.cpp`): random trees and every project file
under `--projects` read and write the same as JUCE reads and writes them, and a mirror of a live edit
matches it through every kind of change, undo and redo. Tempo maps (random ones, each project's and the live
edit's) are compared with Tracktion's at many points and must match exactly. Every one of Elsewhere's devices
plays a set program and its output is fingerprinted into `devices.txt`; given the `devices.txt` of another
build with `--device-baseline`, each device must match it bit for bit. The engine's volume and pan plays
beside Tracktion's through random settings, channel counts, folder levels and MIDI, and must match bit for
bit. The graph is checked on its own: exact sums, feedback and bad connections refused, random graphs
with latencies whose every path lines up to the sample, sends, sidechains, Match Level, the same output to
the bit with any number of worker threads, and a thousand plans swapped in while playing that sound exactly
as playing one. Songs (instruments and their controllers, effect chains, devices that are late, folders
in folders, submixes, tracks sent to tracks, sends and returns, mute, solo and solo-isolate, the song's
own chain and fader, tempo and time-signature changes, other rates and block sizes) are rendered by
Tracktion and by the engine and must match to the bit; any that don't are written out beside Tracktion's
in `songs/`.
