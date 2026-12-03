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
- `adapters/ValueTreeMirror.h`: keeps an engine tree in step with a live `juce::ValueTree`, such as a
  Tracktion edit's state, change by change. Nothing uses it yet: it's how the engine will see the song while
  Tracktion still holds it.

`--engine-test <outDir> [--projects <dir>]` runs the engine's own tests (`CoreTests.cpp`, no frameworks),
then checks it against JUCE and Tracktion (`adapters/EngineTests.cpp`): random trees and every project file
under `--projects` read and write the same as JUCE reads and writes them, and a mirror of a live edit
matches it through every kind of change, undo and redo.
