# Benchmark

Apple M3, 8 cores (8 threads), Mac OSX 26.6.2

## Live: time per audio callback (mean and 99th percentile, ms), the engine against Tracktion

| Song | Buffer | Threads | Tracktion mean | Engine mean | Engine / Tracktion | Tracktion 99% | Engine 99% | Late (T / E) |
|---|---|---|---|---|---|---|---|---|
| 8 instruments | 64 | 1 | 0.650 | 0.643 | 0.99x | 0.700 | 0.696 | 0 / 2 of 6890 |
| 8 instruments | 64 | 4 | 0.232 | 0.199 | 0.86x | 0.706 | 0.304 | 0 / 0 of 6890 |
| 8 instruments | 64 | 8 | 0.230 | 0.201 | 0.87x | 0.701 | 0.268 | 1 / 0 of 6890 |
| 8 instruments | 256 | 1 | 2.509 | 2.490 | 0.99x | 2.731 | 3.264 | 0 / 0 of 1722 |
| 8 instruments | 256 | 4 | 0.820 | 0.688 | 0.84x | 1.822 | 0.877 | 0 / 0 of 1722 |
| 8 instruments | 256 | 8 | 0.817 | 0.697 | 0.85x | 2.400 | 0.899 | 0 / 0 of 1722 |
| 8 instruments | 1024 | 1 | 7.159 | 7.160 | 1.00x | 8.465 | 7.909 | 0 / 0 of 430 |
| 8 instruments | 1024 | 4 | 3.236 | 3.183 | 0.98x | 5.989 | 4.886 | 0 / 0 of 430 |
| 8 instruments | 1024 | 8 | 2.348 | 3.072 | 1.31x | 5.460 | 4.861 | 0 / 0 of 430 |
| 64 instruments | 64 | 1 | 1.367 | 1.383 | 1.01x | 2.120 | 2.018 | 4894 / 5158 of 6890 |
| 64 instruments | 64 | 4 | 0.958 | 0.965 | 1.01x | 1.171 | 1.147 | 8 / 1 of 6890 |
| 64 instruments | 64 | 8 | 0.731 | 0.984 | 1.35x | 1.908 | 1.142 | 406 / 0 of 6890 |
| 64 instruments | 256 | 1 | 5.476 | 5.513 | 1.01x | 7.680 | 7.361 | 1302 / 1344 of 1722 |
| 64 instruments | 256 | 4 | 2.978 | 2.909 | 0.98x | 3.569 | 3.351 | 0 / 0 of 1722 |
| 64 instruments | 256 | 8 | 2.133 | 2.910 | 1.36x | 6.124 | 3.499 | 23 / 0 of 1722 |
| 64 instruments | 1024 | 1 | 22.116 | 22.259 | 1.01x | 29.096 | 28.778 | 337 / 343 of 430 |
| 64 instruments | 1024 | 4 | 9.387 | 9.384 | 1.00x | 10.183 | 9.839 | 0 / 0 of 430 |
| 64 instruments | 1024 | 8 | 7.382 | 9.402 | 1.27x | 8.994 | 9.990 | 0 / 0 of 430 |
| a mix of 32 | 64 | 1 | 0.973 | 0.996 | 1.02x | 1.160 | 1.104 | 25 / 0 of 6890 |
| a mix of 32 | 64 | 4 | 0.680 | 0.680 | 1.00x | 1.585 | 1.490 | 104 / 133 of 6890 |
| a mix of 32 | 64 | 8 | 0.627 | 0.642 | 1.02x | 1.446 | 1.487 | 67 / 111 of 6890 |
| a mix of 32 | 256 | 1 | 3.349 | 3.315 | 0.99x | 3.675 | 3.665 | 0 / 0 of 1722 |
| a mix of 32 | 256 | 4 | 2.180 | 2.157 | 0.99x | 4.565 | 4.014 | 2 / 0 of 1722 |
| a mix of 32 | 256 | 8 | 1.260 | 2.134 | 1.69x | 3.607 | 3.988 | 0 / 0 of 1722 |
| a mix of 32 | 1024 | 1 | 11.647 | 11.604 | 1.00x | 12.162 | 12.049 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 4 | 6.884 | 6.817 | 0.99x | 7.786 | 12.128 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 8 | 5.287 | 6.683 | 1.26x | 13.063 | 12.413 | 0 / 0 of 430 |
| 32 audio tracks | 64 | 1 | 0.437 | 0.681 | 1.56x | 0.813 | 0.810 | 3 / 0 of 6890 |
| 32 audio tracks | 64 | 4 | 0.126 | 0.109 | 0.87x | 0.298 | 0.151 | 0 / 0 of 6890 |
| 32 audio tracks | 64 | 8 | 0.130 | 0.110 | 0.84x | 0.302 | 0.150 | 2 / 0 of 6890 |
| 32 audio tracks | 256 | 1 | 1.258 | 1.277 | 1.02x | 2.698 | 2.696 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 4 | 0.353 | 0.405 | 1.15x | 0.593 | 0.791 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 8 | 0.346 | 0.322 | 0.93x | 0.499 | 0.399 | 0 / 0 of 1722 |
| 32 audio tracks | 1024 | 1 | 4.464 | 4.739 | 1.06x | 7.564 | 9.010 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 4 | 2.270 | 2.300 | 1.01x | 3.150 | 2.867 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 8 | 1.837 | 2.405 | 1.31x | 4.865 | 2.881 | 0 / 0 of 430 |

## Rendered to a file: time to render (ms), with every thread

| Song | Length | Tracktion | Engine | Engine / Tracktion | Engine, times real time |
|---|---|---|---|---|---|
| 8 instruments | 60 s | 3244.38 | 2502.45 | 0.77x | 24.0x |
| 64 instruments | 60 s | 15947.9 | 16655.3 | 1.04x | 3.6x |
| a mix of 32 | 60 s | 7580.22 | 7933.72 | 1.05x | 7.6x |
| 32 audio tracks | 60 s | 1872.57 | 1121.97 | 0.60x | 53.5x |

## Against apple-m3.tsv: the engine then and now

| Song | Test | Buffer | Threads | Then | Now | Now / then |
|---|---|---|---|---|---|---|
| 8 instruments | live | 64 | 1 | 0.831 | 0.643 | 0.77x |
| 8 instruments | live | 64 | 4 | 0.433 | 0.199 | 0.46x |
| 8 instruments | live | 64 | 8 | 0.370 | 0.201 | 0.54x |
| 8 instruments | live | 256 | 1 | 3.044 | 2.490 | 0.82x |
| 8 instruments | live | 256 | 4 | 1.395 | 0.688 | 0.49x |
| 8 instruments | live | 256 | 8 | 1.353 | 0.697 | 0.52x |
| 8 instruments | live | 1024 | 1 | 7.341 | 7.160 | 0.98x |
| 8 instruments | live | 1024 | 4 | 3.880 | 3.183 | 0.82x |
| 8 instruments | live | 1024 | 8 | 3.859 | 3.072 | 0.80x |
| 8 instruments | render | 512 | 8 | 8727.000 | 2502.450 | 0.29x |
| 64 instruments | live | 64 | 1 | 1.390 | 1.383 | 1.00x |
| 64 instruments | live | 64 | 4 | 0.949 | 0.965 | 1.02x |
| 64 instruments | live | 64 | 8 | 0.828 | 0.984 | 1.19x slower |
| 64 instruments | live | 256 | 1 | 5.551 | 5.513 | 0.99x |
| 64 instruments | live | 256 | 4 | 2.842 | 2.909 | 1.02x |
| 64 instruments | live | 256 | 8 | 2.803 | 2.910 | 1.04x |
| 64 instruments | live | 1024 | 1 | 22.196 | 22.259 | 1.00x |
| 64 instruments | live | 1024 | 4 | 8.891 | 9.384 | 1.06x |
| 64 instruments | live | 1024 | 8 | 8.827 | 9.402 | 1.07x |
| 64 instruments | render | 512 | 8 | 72390.500 | 16655.284 | 0.23x |
| a mix of 32 | live | 64 | 1 | 0.996 | 0.996 | 1.00x |
| a mix of 32 | live | 64 | 4 | 0.886 | 0.680 | 0.77x |
| a mix of 32 | live | 64 | 8 | 0.725 | 0.642 | 0.89x |
| a mix of 32 | live | 256 | 1 | 3.361 | 3.315 | 0.99x |
| a mix of 32 | live | 256 | 4 | 2.195 | 2.157 | 0.98x |
| a mix of 32 | live | 256 | 8 | 2.073 | 2.134 | 1.03x |
| a mix of 32 | live | 1024 | 1 | 11.694 | 11.604 | 0.99x |
| a mix of 32 | live | 1024 | 4 | 6.290 | 6.817 | 1.08x |
| a mix of 32 | live | 1024 | 8 | 6.147 | 6.683 | 1.09x |
| a mix of 32 | render | 512 | 8 | 28124.300 | 7933.716 | 0.28x |
| 32 audio tracks | live | 64 | 1 | 0.786 | 0.681 | 0.87x |
| 32 audio tracks | live | 64 | 4 | 0.287 | 0.109 | 0.38x |
| 32 audio tracks | live | 64 | 8 | 0.270 | 0.110 | 0.41x |
| 32 audio tracks | live | 256 | 1 | 2.304 | 1.277 | 0.55x |
| 32 audio tracks | live | 256 | 4 | 0.732 | 0.405 | 0.55x |
| 32 audio tracks | live | 256 | 8 | 0.772 | 0.322 | 0.42x |
| 32 audio tracks | live | 1024 | 1 | 6.268 | 4.739 | 0.76x |
| 32 audio tracks | live | 1024 | 4 | 2.426 | 2.300 | 0.95x |
| 32 audio tracks | live | 1024 | 8 | 2.458 | 2.405 | 0.98x |
| 32 audio tracks | render | 512 | 8 | 4104.000 | 1121.971 | 0.27x |

1 more than 15% slower.
