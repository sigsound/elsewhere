**Audio files read from memory (step 16d).** Sampling both engines playing 32 audio tracks showed the engine reading its files with ordinary system calls on the audio thread: a `read` and an `lseek` for every track in every block. That was most of the extra time it took, and a slow disk could have held up a callback. Now a WAV or AIFF file is mapped into memory, and the system is asked to start loading it in the background as it's opened. Reading it while playing is just copying memory. It reads the same to the bit as before, which a new check confirms from anywhere in files of 16, 24 and 32 bits. Other formats are still read as a stream.

**32 audio tracks, against Tracktion now:**
- Rendering takes 0.74x Tracktion's time.
- Live, the engine's mean is level with Tracktion's (within 5%) or ahead in 8 of 9 measurements, and its 99th percentile is lower in 8 of 9.
- At 64 samples it's 0.88x to 0.96x Tracktion's time, where it was 1.05x to 1.12x before this step.

**Renders choose their thread count more reliably.** The trial in step 16c compared only 32 blocks of each thread count, which was too few: one run chose wrongly and rendered 64 instruments in 17.2 s. Each count now gets 128 blocks, and fewer workers are kept only when they're at least 3% faster. 64 instruments renders in 15.4 s again.

**All four songs now render faster than on Tracktion:**
- 8 instruments: 0.90x Tracktion's time
- 64 instruments: 0.98x
- a mix of 32: 0.99x
- 32 audio tracks: 0.74x

At the start they took 2.1 to 4.6 times as long as Tracktion.

**Late callbacks** with four or eight threads: **275 on the engine against 772 on Tracktion.**

**Also new.** `--only <song>` runs just the songs whose names contain it. Both engines now play briefly before measuring, and that brings 8 instruments at 64 samples on one thread to 1.06x, from 1.11x to 1.21x in earlier runs. A run made only of the instrument songs measured it at 0.98x.

**Where the engine is still behind.**
- On eight threads the engine's average is higher, because its workers are real-time and stay on the fast cores (see 16b). The same choice gives it far fewer late callbacks.
- In a mix of 32, the 99th percentile at 256 samples on four and eight threads is about 5.1 to 5.3 ms against Tracktion's 3.4 to 4.5 ms. That's next.
- The worst block in a mix of 32 at 1024 samples needs measuring through an audio device's workgroup (see 16c).

**Flagged as more than 15% slower than the starting point,** as in 16b: 64 instruments at 64 samples on eight threads, mean 0.83 to 0.96 ms, late callbacks 962 to 1.
