**Sharing a block among threads (step 16b).** Measuring the workers one by one showed why the engine stopped gaining at four threads. The 8-thread runs asked for eight real-time threads. macOS keeps real-time threads on a Mac's performance cores, and this M3 has four. So four of the seven workers began each block only as it ended, and did nothing but get in the way. An audio device never allows that: on this Mac its workgroup runs at most 4 threads at once, so in the app the engine already played with 3 workers. Now, with no device, the engine caps its real-time workers the same way, at one per performance core beside the audio thread. As a result, the engine's 8-thread rows play as its 4-thread rows do.

**Why Tracktion's 8-thread average is lower, and what it costs.** Tracktion's workers ask to be real-time from the wrong thread, so they run at ordinary priority. That lets them use the efficiency cores, which lowers the average. But an ordinary thread can be paused by the system in the middle of its work, and the block waits for it. That shows up as late callbacks. We measured the same layout on the engine, with ordinary-priority workers on the efficiency cores: the average fell by up to a third, but the worst callbacks reached 16 to 20 ms at 256 and 1024 samples. We chose not to make that trade. On eight threads the engine now has **104 late callbacks against Tracktion's 541**. For 64 instruments at 64 samples it's **0 against 446** (962 before this step), and at 256 samples 0 against 46.

**The one measurement flagged as slower than the starting point** is that same row, 64 instruments at 64 samples on eight threads. Its mean went from 0.83 ms to 0.99 ms because three workers now play it instead of seven, while its late callbacks went from 962 to 0. Every other measurement is within 15% of the starting point or better.

**Also in this step.**
- Workers wait on a counter that can't miss a block; before, a worker could sleep through a block's start for up to a millisecond.
- The scheduling counters every thread touches are on cache lines of their own.
- Each node's cost is measured as it plays, and a block starts the chains with the most work below them first. So what's left at a block's end is light. Renders gained from this: 8 instruments 4.22 s to 3.57 s, 64 instruments 15.86 s to 15.08 s, a mix of 32 8.11 s to 7.46 s.

**Where it stands.**
- Renders: faster than Tracktion in three songs (64 instruments 0.95x its time, a mix of 32 0.99x, 32 audio tracks 0.75x); 8 instruments is 1.11x.
- Live on four threads: level with Tracktion's mean (within 5%) or ahead in all 12.
- Late callbacks on four or eight threads: 261 against Tracktion's 729.

**Still to do.**
- On one thread at 64 samples, the smaller songs cost about 10% more per callback than on Tracktion.
- A mix of 32 at 1024 samples has a worse 99th percentile on four and eight threads.
- 8 instruments renders 11% slower.
