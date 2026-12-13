# Benchmarks

How fast Elsewhere's engine is, measured the same way every time, and kept here so a change that
slows it down shows up.

## Running it

Build the app (Release), then:

```bash
build/Elsewhere_artefacts/Release/Elsewhere.app/Contents/MacOS/Elsewhere --benchmark <folder>
```

It makes its songs, plays and renders each of them on Tracktion and on Elsewhere's engine, and
writes two files to the folder:

- `benchmark.tsv`: every measurement, one per line, with the machine on the first line. This is
  the file to keep and compare with.
- `benchmark.md`: a summary, with each of the engine's times beside Tracktion's.

It takes about 25 minutes. `--quick` runs a smaller set (three songs, one buffer size, two thread
counts, shorter runs) in about a minute, to check it works. `--only <part of a name>` runs just the songs
whose names have it in them, to look at one closely.

To compare with an earlier run, add `--against <earlier benchmark.tsv>`. The summary then also
shows the engine's times then and now. The run returns 2 if any is more than 15% slower.

Use a machine that's otherwise idle, plugged in, and the same one each time: the numbers only
mean something against others from the same machine.

## Checking a real song

The benchmark's songs are made up. To check a real one, use a copy of it (it's loaded as a
normal project is):

```
Elsewhere --song-check <copy of the song> <outDir> [--render-seconds <s>] [--renders <n>] [--live-seconds <s> | --no-live]
```

It lists the song's tracks and devices and says whether the engine plays it, renders the whole
song on each engine and compares the two (lined up, then the difference second by second), and
plays it live from the start at 256 and 128 samples on one, four and every thread. It writes
`song-check.md` and both renders to the folder. `--renders <n>` renders that many times on each,
taking turns to go first.

## What it measures

The songs are made the same every time:

- **8 instruments** and **64 instruments**: tracks of chords on every beat, each played by a
  polysynth into an echo.
- **a mix of 32**: tracks of chords into three kinds of instrument, with a filter and a
  compressor on each, in submix folders of eight with an EQ each. Every track sends to a reverb
  on a return, and the song's output has an EQ and a compressor.
- **32 audio tracks**: four clips each from a two-minute sound file, with fades, and an EQ and a
  compressor on each track.

Each is measured two ways:

- **Live.** The song is played as an audio interface would play it, one buffer at a time from a
  real-time thread at the buffer's pace, without opening a device. Each callback is timed against
  its deadline. This is done at buffers of 64, 256 and 1024 samples, with 1 thread, 4 threads and
  every thread. The summary gives the mean and the 99th percentile per callback, and how many were
  late.
- **Rendered.** 60 seconds of the song are rendered to a file in blocks of 512, with every
  thread. The run checks the file is as long as asked and not silent.

Which engine is measured first alternates from one measurement to the next, so neither always
plays straight after the other.

Without a device there's no audio workgroup, and macOS can then lower a core's speed or move
work to a slower core between blocks. That shows in the worst callbacks more than the mean or
the 99th percentile, so compare worst times with care. The worst time for a mix of 32 at 1024
samples, for example, comes from blocks where every node took about twice as long.

## Results

One file per machine for each step that changed the engine's speed: `<machine>.tsv` for the
first run, then `<machine>-<step>.tsv`, each with its summary (`.md`), its notes (`-notes.md`:
what that run found) and the report (`.pdf`). To make a report, with progress against the first
run:

```bash
python3 scripts/benchmarks/report.py docs/benchmarks/<run>.tsv docs/benchmarks/<run>.pdf docs/benchmarks/<run>-notes.md --before docs/benchmarks/apple-m3.tsv
```

It needs matplotlib and reportlab.
