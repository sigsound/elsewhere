# Plug-in hosts

Elsewhere hosts VST3, Audio Units and CLAP with its own code: plain C++20 (and Objective-C++ for Audio Units)
with no JUCE or Tracktion Engine types, so it carries over unchanged when the engine underneath changes.

- `src/host`: what every hosted plug-in looks like to the rest of Elsewhere, whatever its format.
  `host::Format` finds, scans and creates plug-ins; `host::Plugin` is one instance: activation, processing
  (audio, MIDI in and out, transport), parameters, state, latency and tail, and its editor in a native view.
  `groupedOrder` keeps parameters in the order projects store them.
- `src/vst3`: VST3 on the VST3 SDK's interfaces (`libs/vst3/pluginterfaces`, MIT). `Vst3Module` loads a
  `.vst3` once and lists its classes; `Vst3Plugin` is the component, audio processor and edit controller with
  the host objects they call (parameter changes, events, the component handler, the plug-in frame);
  `Vst3State.cpp` reads and writes the state in the form Elsewhere projects keep it.
- `src/au` (macOS): Audio Units on Apple's AudioToolbox. App-extension units load out of process. Editors come
  from the unit's view controller or Cocoa view, or the system's generic view.
- `src/clap`: CLAP on the CLAP SDK's headers (`libs/clap`, MIT; see its README).

Threads are the same for every format. The host calls `Plugin::idle()` every few milliseconds on the main
thread; that hands on what the plug-in did (parameter changes and gestures, latency, resize requests) and
anything the host set while no audio was running. Host parameter changes reach the plug-in at the start of its
next block. The audio thread never blocks: it only try-locks, and outputs silence for a block while the main
thread is reconfiguring the plug-in. A VST3 edit controller is only ever called on the main thread.

Projects and the plug-in list are the same as with JUCE's hosts, so existing projects open unchanged: the same
format names, identifiers and ids, the same parameter order (automation is kept by position) and the same
saved state (a VST3's component and controller state in a small XML wrapper; an Audio Unit's class info as a
binary property list).

The one place this meets the engine is `src/HostedFormat.cpp`, which presents each format as a JUCE plug-in
format, and `src/platform/PluginEditorView.mm`, the native view editors go in. Those are what to rewrite when
the engine goes. Scanning runs in the `--scan-plugin` helper process (`src/PluginScanner.h`).
`--clap-test`, `--vst3-test` and `--au-test <dir>` check each format with Surge XT. `--juce-plugins` (or
`-DELSEWHERE_OWN_PLUGIN_HOSTS=OFF`) switches VST3 and Audio Units back to JUCE's hosts.
