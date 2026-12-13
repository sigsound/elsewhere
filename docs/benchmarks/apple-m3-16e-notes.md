**Real songs (step 16e).** The benchmark's songs are made up, so this step checked three real ones with a new `--song-check`: it renders a song on both engines and compares the audio, and times it playing live. The songs have 13 to 17 tracks each, with recordings, Elsewhere's own instruments and devices, sends, folders and a hosted reverb.

**What the songs showed:**
- The engine plays all three.
- Each renders the same as on Tracktion: the difference is 117 to 131 dB below the music.
- Live, the engine was never late. Tracktion was late a few times, once taking 16 ms against a 2.9 ms deadline.
- But two of them rendered slower: 1.18x and 1.10x Tracktion's time.

**Why, and what changed.**
- Shared among every thread, a song of a dozen tracks spends more time with threads waiting on each other than working. A render's trial of how many threads to use now also tries one worker and none, where none plays each block straight through without waking anyone. Any count half as slow again as the best is dropped after eight blocks, so a heavy song spends little time on too few threads.
- The loudness kept in a WAV's broadcast chunk was measured a sample at a time and took a fifth of the render thread. It's now measured a channel at a time, adding up in the same order, so the readings are unchanged. It and the writing of the file now run on a thread of their own, a few blocks behind the render.
- The three songs' renders are the same to the byte as before, loudness readings included.

**The real songs, rendered, against Tracktion now:**
- Guitars and vocals, 13 tracks of AIFF recordings (412 s): 0.83x Tracktion's time, from 1.18x
- Vocals, whistles and guitars, mono WAV recordings and a hosted reverb (219 s): 0.71x, from 1.10x
- Instruments, drums, an amp and recordings, 17 tracks (155 s): about 0.75x, from 0.99x

**The benchmark's songs, rendered:**
- 8 instruments: 0.77x Tracktion's time (0.90x in 16d)
- 64 instruments: 1.04x (0.98x)
- a mix of 32: 1.05x (0.99x)
- 32 audio tracks: 0.60x (0.74x)

The two heavy songs vary by several percent between runs. Rendered twice each on their own, with each change switched off in turn, 64 instruments took 0.98x to 0.99x Tracktion's time and the mix 0.98x to 1.07x. Neither change made them slower.

**Late callbacks** with four or eight threads: **245 on the engine against 613 on Tracktion.** A mix of 32 at 256 samples on four threads now has a lower 99th percentile than Tracktion: 4.0 ms against 4.6.

**Live playback didn't change in this step.** In 32 audio tracks, though, Tracktion's average dropped by up to 45% since 16d while its 99th percentile stayed the same. That suggests it played part of each run cheaply, perhaps while its files were still loading. It needs looking into before those rows are read as the engine falling behind.

**Where the engine is still behind.**
- On eight threads its average is higher, by design (see 16b).
- The worst block in a mix of 32 at 1024 samples (see 16c).

**Flagged as more than 15% slower than the starting point,** as before: 64 instruments at 64 samples on eight threads (mean 0.83 to 0.98 ms, late callbacks 962 to about none).
