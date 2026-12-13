# Benchmark

Apple M3, 8 cores (8 threads), Mac OSX 26.6.2

## Live: time per audio callback (mean and 99th percentile, ms), the engine against Tracktion

| Song | Buffer | Threads | Tracktion mean | Engine mean | Engine / Tracktion | Tracktion 99% | Engine 99% | Late (T / E) |
|---|---|---|---|---|---|---|---|---|
| 8 instruments | 64 | 1 | 0.780 | 0.940 | 1.21x | 1.564 | 1.570 | 123 / 228 of 6890 |
| 8 instruments | 64 | 4 | 0.408 | 0.406 | 1.00x | 0.606 | 0.443 | 5 / 0 of 6890 |
| 8 instruments | 64 | 8 | 0.404 | 0.401 | 0.99x | 0.619 | 0.446 | 10 / 0 of 6890 |
| 8 instruments | 256 | 1 | 3.015 | 2.846 | 0.94x | 3.767 | 3.253 | 0 / 0 of 1722 |
| 8 instruments | 256 | 4 | 1.317 | 1.320 | 1.00x | 1.835 | 1.595 | 0 / 0 of 1722 |
| 8 instruments | 256 | 8 | 0.986 | 1.313 | 1.33x | 1.706 | 1.592 | 0 / 0 of 1722 |
| 8 instruments | 1024 | 1 | 7.300 | 7.232 | 0.99x | 9.024 | 8.822 | 0 / 0 of 430 |
| 8 instruments | 1024 | 4 | 3.434 | 3.513 | 1.02x | 6.301 | 6.152 | 0 / 0 of 430 |
| 8 instruments | 1024 | 8 | 2.467 | 3.331 | 1.35x | 6.259 | 6.171 | 0 / 0 of 430 |
| 64 instruments | 64 | 1 | 1.338 | 1.360 | 1.02x | 1.938 | 1.888 | 5222 / 5494 of 6890 |
| 64 instruments | 64 | 4 | 0.953 | 0.958 | 1.01x | 1.290 | 1.271 | 31 / 4 of 6890 |
| 64 instruments | 64 | 8 | 0.766 | 0.954 | 1.25x | 1.763 | 1.280 | 428 / 8 of 6890 |
| 64 instruments | 256 | 1 | 5.461 | 5.431 | 0.99x | 7.575 | 6.928 | 1374 / 1424 of 1722 |
| 64 instruments | 256 | 4 | 2.892 | 2.928 | 1.01x | 4.193 | 3.170 | 1 / 0 of 1722 |
| 64 instruments | 256 | 8 | 2.114 | 2.959 | 1.40x | 6.167 | 3.499 | 37 / 0 of 1722 |
| 64 instruments | 1024 | 1 | 21.739 | 21.844 | 1.00x | 27.872 | 28.181 | 350 / 350 of 430 |
| 64 instruments | 1024 | 4 | 9.428 | 9.360 | 0.99x | 10.311 | 10.256 | 0 / 0 of 430 |
| 64 instruments | 1024 | 8 | 7.548 | 9.357 | 1.24x | 9.796 | 10.077 | 0 / 0 of 430 |
| a mix of 32 | 64 | 1 | 0.986 | 0.987 | 1.00x | 1.107 | 1.135 | 9 / 14 of 6890 |
| a mix of 32 | 64 | 4 | 0.872 | 0.702 | 0.81x | 1.577 | 1.478 | 185 / 110 of 6890 |
| a mix of 32 | 64 | 8 | 0.804 | 0.694 | 0.86x | 1.269 | 1.473 | 34 / 112 of 6890 |
| a mix of 32 | 256 | 1 | 3.338 | 3.325 | 1.00x | 3.713 | 3.691 | 0 / 0 of 1722 |
| a mix of 32 | 256 | 4 | 2.259 | 2.154 | 0.95x | 4.248 | 5.114 | 2 / 0 of 1722 |
| a mix of 32 | 256 | 8 | 1.286 | 2.129 | 1.66x | 3.512 | 5.204 | 0 / 0 of 1722 |
| a mix of 32 | 1024 | 1 | 11.606 | 11.716 | 1.01x | 12.377 | 12.487 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 4 | 6.853 | 6.805 | 0.99x | 11.523 | 12.331 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 8 | 5.246 | 6.864 | 1.31x | 12.696 | 12.337 | 0 / 0 of 430 |
| 32 audio tracks | 64 | 1 | 0.741 | 0.808 | 1.09x | 0.823 | 0.925 | 1 / 0 of 6890 |
| 32 audio tracks | 64 | 4 | 0.270 | 0.283 | 1.05x | 0.403 | 0.316 | 2 / 0 of 6890 |
| 32 audio tracks | 64 | 8 | 0.262 | 0.283 | 1.08x | 0.380 | 0.317 | 2 / 0 of 6890 |
| 32 audio tracks | 256 | 1 | 2.300 | 2.364 | 1.03x | 2.783 | 2.876 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 4 | 0.755 | 0.761 | 1.01x | 0.898 | 0.839 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 8 | 0.760 | 0.747 | 0.98x | 0.921 | 0.825 | 0 / 0 of 1722 |
| 32 audio tracks | 1024 | 1 | 5.879 | 5.862 | 1.00x | 10.338 | 10.462 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 4 | 2.323 | 2.397 | 1.03x | 3.147 | 2.876 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 8 | 1.761 | 2.413 | 1.37x | 3.058 | 2.877 | 0 / 0 of 430 |

## Rendered to a file: time to render (ms), with every thread

| Song | Length | Tracktion | Engine | Engine / Tracktion | Engine, times real time |
|---|---|---|---|---|---|
| 8 instruments | 60 s | 3236.95 | 2832.41 | 0.88x | 21.2x |
| 64 instruments | 60 s | 15759.9 | 15177.2 | 0.96x | 4.0x |
| a mix of 32 | 60 s | 7515.37 | 8075.37 | 1.07x | 7.4x |
| 32 audio tracks | 60 s | 1715.19 | 1361.37 | 0.79x | 44.1x |

## Against apple-m3.tsv: the engine then and now

| Song | Test | Buffer | Threads | Then | Now | Now / then |
|---|---|---|---|---|---|---|
| 8 instruments | live | 64 | 1 | 0.831 | 0.940 | 1.13x |
| 8 instruments | live | 64 | 4 | 0.433 | 0.406 | 0.94x |
| 8 instruments | live | 64 | 8 | 0.370 | 0.401 | 1.08x |
| 8 instruments | live | 256 | 1 | 3.044 | 2.846 | 0.94x |
| 8 instruments | live | 256 | 4 | 1.395 | 1.320 | 0.95x |
| 8 instruments | live | 256 | 8 | 1.353 | 1.313 | 0.97x |
| 8 instruments | live | 1024 | 1 | 7.341 | 7.232 | 0.99x |
| 8 instruments | live | 1024 | 4 | 3.880 | 3.513 | 0.91x |
| 8 instruments | live | 1024 | 8 | 3.859 | 3.331 | 0.86x |
| 8 instruments | render | 512 | 8 | 8727.000 | 2832.410 | 0.32x |
| 64 instruments | live | 64 | 1 | 1.390 | 1.360 | 0.98x |
| 64 instruments | live | 64 | 4 | 0.949 | 0.958 | 1.01x |
| 64 instruments | live | 64 | 8 | 0.828 | 0.954 | 1.15x slower |
| 64 instruments | live | 256 | 1 | 5.551 | 5.431 | 0.98x |
| 64 instruments | live | 256 | 4 | 2.842 | 2.928 | 1.03x |
| 64 instruments | live | 256 | 8 | 2.803 | 2.959 | 1.06x |
| 64 instruments | live | 1024 | 1 | 22.196 | 21.844 | 0.98x |
| 64 instruments | live | 1024 | 4 | 8.891 | 9.360 | 1.05x |
| 64 instruments | live | 1024 | 8 | 8.827 | 9.357 | 1.06x |
| 64 instruments | render | 512 | 8 | 72390.500 | 15177.205 | 0.21x |
| a mix of 32 | live | 64 | 1 | 0.996 | 0.987 | 0.99x |
| a mix of 32 | live | 64 | 4 | 0.886 | 0.702 | 0.79x |
| a mix of 32 | live | 64 | 8 | 0.725 | 0.694 | 0.96x |
| a mix of 32 | live | 256 | 1 | 3.361 | 3.325 | 0.99x |
| a mix of 32 | live | 256 | 4 | 2.195 | 2.154 | 0.98x |
| a mix of 32 | live | 256 | 8 | 2.073 | 2.129 | 1.03x |
| a mix of 32 | live | 1024 | 1 | 11.694 | 11.716 | 1.00x |
| a mix of 32 | live | 1024 | 4 | 6.290 | 6.805 | 1.08x |
| a mix of 32 | live | 1024 | 8 | 6.147 | 6.864 | 1.12x |
| a mix of 32 | render | 512 | 8 | 28124.300 | 8075.370 | 0.29x |
| 32 audio tracks | live | 64 | 1 | 0.786 | 0.808 | 1.03x |
| 32 audio tracks | live | 64 | 4 | 0.287 | 0.283 | 0.99x |
| 32 audio tracks | live | 64 | 8 | 0.270 | 0.283 | 1.05x |
| 32 audio tracks | live | 256 | 1 | 2.304 | 2.364 | 1.03x |
| 32 audio tracks | live | 256 | 4 | 0.732 | 0.761 | 1.04x |
| 32 audio tracks | live | 256 | 8 | 0.772 | 0.747 | 0.97x |
| 32 audio tracks | live | 1024 | 1 | 6.268 | 5.862 | 0.94x |
| 32 audio tracks | live | 1024 | 4 | 2.426 | 2.397 | 0.99x |
| 32 audio tracks | live | 1024 | 8 | 2.458 | 2.413 | 0.98x |
| 32 audio tracks | render | 512 | 8 | 4104.000 | 1361.370 | 0.33x |

1 more than 15% slower.
