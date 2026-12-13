# Benchmark

Apple M3, 8 cores (8 threads), Mac OSX 26.6.2

## Live: time per audio callback (mean and 99th percentile, ms), the engine against Tracktion

| Song | Buffer | Threads | Tracktion mean | Engine mean | Engine / Tracktion | Tracktion 99% | Engine 99% | Late (T / E) |
|---|---|---|---|---|---|---|---|---|
| 8 instruments | 64 | 1 | 0.833 | 0.880 | 1.06x | 1.574 | 1.577 | 160 / 203 of 6890 |
| 8 instruments | 64 | 4 | 0.413 | 0.406 | 0.98x | 0.611 | 0.451 | 2 / 0 of 6890 |
| 8 instruments | 64 | 8 | 0.415 | 0.402 | 0.97x | 0.629 | 0.449 | 8 / 0 of 6890 |
| 8 instruments | 256 | 1 | 3.007 | 3.041 | 1.01x | 3.254 | 3.598 | 0 / 0 of 1722 |
| 8 instruments | 256 | 4 | 1.371 | 1.248 | 0.91x | 1.794 | 1.605 | 0 / 0 of 1722 |
| 8 instruments | 256 | 8 | 1.004 | 1.310 | 1.30x | 1.575 | 1.594 | 0 / 0 of 1722 |
| 8 instruments | 1024 | 1 | 7.289 | 7.222 | 0.99x | 8.983 | 9.018 | 0 / 0 of 430 |
| 8 instruments | 1024 | 4 | 3.428 | 3.593 | 1.05x | 6.279 | 6.169 | 0 / 0 of 430 |
| 8 instruments | 1024 | 8 | 2.487 | 3.587 | 1.44x | 6.306 | 6.177 | 0 / 0 of 430 |
| 64 instruments | 64 | 1 | 1.342 | 1.369 | 1.02x | 1.933 | 1.919 | 5222 / 5484 of 6890 |
| 64 instruments | 64 | 4 | 0.957 | 0.955 | 1.00x | 1.172 | 1.293 | 9 / 10 of 6890 |
| 64 instruments | 64 | 8 | 0.790 | 0.955 | 1.21x | 1.710 | 1.267 | 500 / 1 of 6890 |
| 64 instruments | 256 | 1 | 5.485 | 5.434 | 0.99x | 7.693 | 7.085 | 1356 / 1413 of 1722 |
| 64 instruments | 256 | 4 | 2.974 | 2.928 | 0.98x | 3.648 | 3.442 | 1 / 0 of 1722 |
| 64 instruments | 256 | 8 | 2.169 | 2.931 | 1.35x | 6.207 | 3.540 | 37 / 0 of 1722 |
| 64 instruments | 1024 | 1 | 21.740 | 21.781 | 1.00x | 28.039 | 28.160 | 348 / 348 of 430 |
| 64 instruments | 1024 | 4 | 9.387 | 9.328 | 0.99x | 10.288 | 10.078 | 0 / 0 of 430 |
| 64 instruments | 1024 | 8 | 7.636 | 9.449 | 1.24x | 11.853 | 10.492 | 0 / 0 of 430 |
| a mix of 32 | 64 | 1 | 0.983 | 0.993 | 1.01x | 1.113 | 1.112 | 16 / 8 of 6890 |
| a mix of 32 | 64 | 4 | 0.853 | 0.712 | 0.83x | 1.605 | 1.482 | 176 / 130 of 6890 |
| a mix of 32 | 64 | 8 | 0.796 | 0.689 | 0.87x | 1.248 | 1.477 | 38 / 131 of 6890 |
| a mix of 32 | 256 | 1 | 3.354 | 3.334 | 0.99x | 3.627 | 3.837 | 0 / 0 of 1722 |
| a mix of 32 | 256 | 4 | 2.338 | 2.111 | 0.90x | 4.495 | 5.106 | 1 / 1 of 1722 |
| a mix of 32 | 256 | 8 | 1.280 | 2.174 | 1.70x | 3.361 | 5.277 | 0 / 0 of 1722 |
| a mix of 32 | 1024 | 1 | 11.586 | 11.627 | 1.00x | 12.408 | 12.277 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 4 | 6.919 | 6.706 | 0.97x | 13.080 | 10.518 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 8 | 5.271 | 6.767 | 1.28x | 13.662 | 12.828 | 0 / 0 of 430 |
| 32 audio tracks | 64 | 1 | 0.743 | 0.716 | 0.96x | 0.821 | 0.803 | 1 / 0 of 6890 |
| 32 audio tracks | 64 | 4 | 0.271 | 0.239 | 0.88x | 0.380 | 0.272 | 0 / 0 of 6890 |
| 32 audio tracks | 64 | 8 | 0.263 | 0.241 | 0.91x | 0.396 | 0.271 | 0 / 2 of 6890 |
| 32 audio tracks | 256 | 1 | 2.265 | 2.242 | 0.99x | 2.772 | 2.751 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 4 | 0.741 | 0.711 | 0.96x | 0.891 | 0.800 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 8 | 0.751 | 0.707 | 0.94x | 0.913 | 0.781 | 0 / 0 of 1722 |
| 32 audio tracks | 1024 | 1 | 5.701 | 5.674 | 1.00x | 10.202 | 10.306 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 4 | 2.284 | 2.346 | 1.03x | 3.121 | 2.836 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 8 | 1.765 | 2.395 | 1.36x | 3.047 | 2.821 | 0 / 0 of 430 |

## Rendered to a file: time to render (ms), with every thread

| Song | Length | Tracktion | Engine | Engine / Tracktion | Engine, times real time |
|---|---|---|---|---|---|
| 8 instruments | 60 s | 3244.32 | 2926.72 | 0.90x | 20.5x |
| 64 instruments | 60 s | 15735.8 | 15414.2 | 0.98x | 3.9x |
| a mix of 32 | 60 s | 7519.05 | 7445.71 | 0.99x | 8.1x |
| 32 audio tracks | 60 s | 1764.22 | 1313.92 | 0.74x | 45.7x |

## Against apple-m3.tsv: the engine then and now

| Song | Test | Buffer | Threads | Then | Now | Now / then |
|---|---|---|---|---|---|---|
| 8 instruments | live | 64 | 1 | 0.831 | 0.880 | 1.06x |
| 8 instruments | live | 64 | 4 | 0.433 | 0.406 | 0.94x |
| 8 instruments | live | 64 | 8 | 0.370 | 0.402 | 1.08x |
| 8 instruments | live | 256 | 1 | 3.044 | 3.041 | 1.00x |
| 8 instruments | live | 256 | 4 | 1.395 | 1.248 | 0.90x |
| 8 instruments | live | 256 | 8 | 1.353 | 1.310 | 0.97x |
| 8 instruments | live | 1024 | 1 | 7.341 | 7.222 | 0.98x |
| 8 instruments | live | 1024 | 4 | 3.880 | 3.593 | 0.93x |
| 8 instruments | live | 1024 | 8 | 3.859 | 3.587 | 0.93x |
| 8 instruments | render | 512 | 8 | 8727.000 | 2926.723 | 0.34x |
| 64 instruments | live | 64 | 1 | 1.390 | 1.369 | 0.99x |
| 64 instruments | live | 64 | 4 | 0.949 | 0.955 | 1.01x |
| 64 instruments | live | 64 | 8 | 0.828 | 0.955 | 1.15x slower |
| 64 instruments | live | 256 | 1 | 5.551 | 5.434 | 0.98x |
| 64 instruments | live | 256 | 4 | 2.842 | 2.928 | 1.03x |
| 64 instruments | live | 256 | 8 | 2.803 | 2.931 | 1.05x |
| 64 instruments | live | 1024 | 1 | 22.196 | 21.781 | 0.98x |
| 64 instruments | live | 1024 | 4 | 8.891 | 9.328 | 1.05x |
| 64 instruments | live | 1024 | 8 | 8.827 | 9.449 | 1.07x |
| 64 instruments | render | 512 | 8 | 72390.500 | 15414.167 | 0.21x |
| a mix of 32 | live | 64 | 1 | 0.996 | 0.993 | 1.00x |
| a mix of 32 | live | 64 | 4 | 0.886 | 0.712 | 0.80x |
| a mix of 32 | live | 64 | 8 | 0.725 | 0.689 | 0.95x |
| a mix of 32 | live | 256 | 1 | 3.361 | 3.334 | 0.99x |
| a mix of 32 | live | 256 | 4 | 2.195 | 2.111 | 0.96x |
| a mix of 32 | live | 256 | 8 | 2.073 | 2.174 | 1.05x |
| a mix of 32 | live | 1024 | 1 | 11.694 | 11.627 | 0.99x |
| a mix of 32 | live | 1024 | 4 | 6.290 | 6.706 | 1.07x |
| a mix of 32 | live | 1024 | 8 | 6.147 | 6.767 | 1.10x |
| a mix of 32 | render | 512 | 8 | 28124.300 | 7445.712 | 0.26x |
| 32 audio tracks | live | 64 | 1 | 0.786 | 0.716 | 0.91x |
| 32 audio tracks | live | 64 | 4 | 0.287 | 0.239 | 0.83x |
| 32 audio tracks | live | 64 | 8 | 0.270 | 0.241 | 0.89x |
| 32 audio tracks | live | 256 | 1 | 2.304 | 2.242 | 0.97x |
| 32 audio tracks | live | 256 | 4 | 0.732 | 0.711 | 0.97x |
| 32 audio tracks | live | 256 | 8 | 0.772 | 0.707 | 0.92x |
| 32 audio tracks | live | 1024 | 1 | 6.268 | 5.674 | 0.91x |
| 32 audio tracks | live | 1024 | 4 | 2.426 | 2.346 | 0.97x |
| 32 audio tracks | live | 1024 | 8 | 2.458 | 2.395 | 0.97x |
| 32 audio tracks | render | 512 | 8 | 4104.000 | 1313.925 | 0.32x |

1 more than 15% slower.
