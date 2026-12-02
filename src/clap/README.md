# CLAP host

Elsewhere's own host for CLAP plug-ins: plain C++20 on the CLAP SDK headers (`libs/clap`, MIT), with no
JUCE or Tracktion Engine types, so it carries over unchanged when the engine underneath changes.

- `ClapBundle` finds `.clap` files in the standard folders (and `CLAP_PATH`), loads each one once, and lists
  the plug-ins its factory describes.
- `ClapPlugin` is one plug-in instance and the host side it talks to: activation, processing (audio ports,
  note and MIDI events in and out, transport), parameters, state, the embedded editor, latency and tail,
  and the host extensions plug-ins call back into (log, thread-check, params, audio-ports, note-ports, state,
  latency, tail, gui, timer-support, posix-fd-support).

Threads follow CLAP's rules. The host calls `Plugin::idle()` every few milliseconds on the main thread;
that runs the plug-in's timers, file descriptors and requested callbacks, restarts it when it asks, and hands
on the parameter changes and resize requests it made. The audio thread never blocks: it only try-locks,
and outputs silence for a block while the main thread is reactivating the plug-in.

The one place this meets the engine is `src/ClapFormat.cpp`, which presents it as a plug-in format beside
VST3 and AU. That adapter, and the native view in `src/platform/ClapEditorView.mm`, are what to rewrite when
the engine goes. Scanning runs in the `--scan-plugin` helper process like the other formats
(`src/PluginScanner.h`); `--clap-test <dir>` checks the whole path with Surge XT.
