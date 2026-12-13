**Renders choose how many threads to use (step 16c).** A render has no deadline, so it can find out what's fastest as it goes. It alternates blocks between every worker and only as many as the fast cores hold, keeps whichever played faster, and tries again every 2048 blocks as the song changes. The result is the same to the bit either way.
- A song of a few heavy chains plays faster on the fast cores alone, because a slower core that takes one of the chains holds up the block. 8 instruments now renders in 2.83 s against Tracktion's 3.24 s (it was 3.57 s, and 8.73 s at the start).
- A song of many chains gains from every core.

**Renders now, against Tracktion:**
- 8 instruments: 0.88x Tracktion's time
- 64 instruments: 0.96x
- 32 audio tracks: 0.79x
- a mix of 32: 1.07x. This one varies from run to run: it was 0.99x in the last run.

Every render is 2.5 to 4.8 times as fast as at the start.

**Late callbacks** with four or eight threads: **234 on the engine against 737 on Tracktion.**

**The measurements themselves.** The benchmark now alternates which engine is measured first, and from the next run on it plays both briefly before it starts measuring. Two rows had looked worse than they are:
- 8 instruments at 64 samples on one thread is the first measurement of every run. In this run it showed the engine at 1.21x Tracktion's time, yet measured in separate processes the two are level (0.876 against 0.877 ms).
- The 99th percentile of a mix of 32 at 1024 samples is level with Tracktion's over alternating runs (about 12.3 against 11.9 ms). The 8.4 ms Tracktion had in the last run was a lucky run.

**Open.**
- The engine's worst block in a mix of 32 at 1024 samples is about 22 ms, against Tracktion's 14. In those blocks every node runs about twice as slowly, which looks like the system slowing the cores rather than anything in the engine. It's still within the 23 ms deadline. Settling it needs the benchmark to play through an audio device's workgroup, as the app does.
- On one thread at 64 samples, 32 audio tracks cost about 9% more per callback than on Tracktion, consistently across runs. That's per-block cost in playing audio clips, and it's next.
- On eight threads the engine's average is higher than Tracktion's (see step 16b): its workers are real-time and stay on the fast cores, which is why it has a third as many late callbacks.

**Flagged as more than 15% slower than the starting point,** as in 16b: 64 instruments at 64 samples on eight threads, mean 0.83 to 0.95 ms, with late callbacks 962 to 8.
