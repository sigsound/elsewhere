# Benchmark

Apple M3, 8 cores (8 threads), Mac OSX 26.6.2

## Live: time per audio callback (mean and 99th percentile, ms), the engine against Tracktion

| Song | Buffer | Threads | Tracktion mean | Engine mean | Engine / Tracktion | Tracktion 99% | Engine 99% | Late (T / E) |
|---|---|---|---|---|---|---|---|---|
| 8 instruments | 64 | 1 | 0.824 | 0.934 | 1.13x | 1.574 | 1.577 | 173 / 234 of 6890 |
| 8 instruments | 64 | 4 | 0.409 | 0.407 | 0.99x | 0.613 | 0.449 | 4 / 0 of 6890 |
| 8 instruments | 64 | 8 | 0.399 | 0.394 | 0.99x | 0.617 | 0.448 | 9 / 0 of 6890 |
| 8 instruments | 256 | 1 | 3.008 | 3.040 | 1.01x | 3.403 | 3.258 | 1 / 0 of 1722 |
| 8 instruments | 256 | 4 | 1.364 | 1.316 | 0.97x | 1.835 | 1.597 | 0 / 0 of 1722 |
| 8 instruments | 256 | 8 | 1.012 | 1.315 | 1.30x | 1.697 | 1.594 | 0 / 0 of 1722 |
| 8 instruments | 1024 | 1 | 7.259 | 7.217 | 0.99x | 8.793 | 8.483 | 0 / 0 of 430 |
| 8 instruments | 1024 | 4 | 3.430 | 3.603 | 1.05x | 6.322 | 6.169 | 0 / 0 of 430 |
| 8 instruments | 1024 | 8 | 2.539 | 3.677 | 1.45x | 6.283 | 6.164 | 0 / 0 of 430 |
| 64 instruments | 64 | 1 | 1.340 | 1.366 | 1.02x | 1.925 | 1.927 | 5221 / 5450 of 6890 |
| 64 instruments | 64 | 4 | 0.991 | 0.950 | 0.96x | 1.175 | 1.340 | 5 / 15 of 6890 |
| 64 instruments | 64 | 8 | 0.767 | 0.989 | 1.29x | 1.705 | 1.139 | 446 / 0 of 6890 |
| 64 instruments | 256 | 1 | 5.449 | 5.438 | 1.00x | 7.618 | 7.066 | 1375 / 1390 of 1722 |
| 64 instruments | 256 | 4 | 2.958 | 2.935 | 0.99x | 3.546 | 3.533 | 0 / 0 of 1722 |
| 64 instruments | 256 | 8 | 2.199 | 2.958 | 1.35x | 6.537 | 3.396 | 46 / 0 of 1722 |
| 64 instruments | 1024 | 1 | 21.736 | 21.781 | 1.00x | 28.685 | 27.901 | 346 / 349 of 430 |
| 64 instruments | 1024 | 4 | 9.445 | 9.319 | 0.99x | 10.398 | 10.134 | 0 / 0 of 430 |
| 64 instruments | 1024 | 8 | 7.537 | 9.383 | 1.24x | 10.166 | 10.136 | 0 / 0 of 430 |
| a mix of 32 | 64 | 1 | 0.983 | 0.997 | 1.01x | 1.094 | 1.110 | 9 / 0 of 6890 |
| a mix of 32 | 64 | 4 | 0.848 | 0.697 | 0.82x | 1.611 | 1.479 | 172 / 142 of 6890 |
| a mix of 32 | 64 | 8 | 0.801 | 0.686 | 0.86x | 1.250 | 1.472 | 40 / 104 of 6890 |
| a mix of 32 | 256 | 1 | 3.332 | 3.362 | 1.01x | 3.614 | 3.647 | 0 / 0 of 1722 |
| a mix of 32 | 256 | 4 | 2.272 | 2.118 | 0.93x | 5.220 | 4.715 | 6 / 0 of 1722 |
| a mix of 32 | 256 | 8 | 1.281 | 2.163 | 1.69x | 3.502 | 5.316 | 0 / 0 of 1722 |
| a mix of 32 | 1024 | 1 | 11.600 | 11.629 | 1.00x | 12.214 | 12.288 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 4 | 6.931 | 6.759 | 0.98x | 8.352 | 13.648 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 8 | 5.299 | 6.706 | 1.27x | 12.973 | 14.351 | 0 / 0 of 430 |
| 32 audio tracks | 64 | 1 | 0.734 | 0.825 | 1.12x | 0.823 | 0.931 | 1 / 0 of 6890 |
| 32 audio tracks | 64 | 4 | 0.268 | 0.273 | 1.02x | 0.358 | 0.316 | 1 / 0 of 6890 |
| 32 audio tracks | 64 | 8 | 0.261 | 0.283 | 1.08x | 0.387 | 0.322 | 0 / 0 of 6890 |
| 32 audio tracks | 256 | 1 | 2.279 | 2.358 | 1.03x | 2.767 | 2.873 | 1 / 0 of 1722 |
| 32 audio tracks | 256 | 4 | 0.760 | 0.743 | 0.98x | 0.903 | 0.833 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 8 | 0.762 | 0.728 | 0.96x | 0.930 | 0.831 | 0 / 0 of 1722 |
| 32 audio tracks | 1024 | 1 | 5.693 | 5.837 | 1.03x | 10.405 | 10.494 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 4 | 2.336 | 2.425 | 1.04x | 3.029 | 2.870 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 8 | 1.772 | 2.432 | 1.37x | 3.132 | 2.882 | 0 / 0 of 430 |

## Rendered to a file: time to render (ms), with every thread

| Song | Length | Tracktion | Engine | Engine / Tracktion | Engine, times real time |
|---|---|---|---|---|---|
| 8 instruments | 60 s | 3226.51 | 3567.39 | 1.11x | 16.8x |
| 64 instruments | 60 s | 15855.9 | 15075.7 | 0.95x | 4.0x |
| a mix of 32 | 60 s | 7551.89 | 7461.83 | 0.99x | 8.0x |
| 32 audio tracks | 60 s | 1811.95 | 1357.23 | 0.75x | 44.2x |

## Against apple-m3.tsv: the engine then and now

| Song | Test | Buffer | Threads | Then | Now | Now / then |
|---|---|---|---|---|---|---|
| 8 instruments | live | 64 | 1 | 0.831 | 0.934 | 1.12x |
| 8 instruments | live | 64 | 4 | 0.433 | 0.407 | 0.94x |
| 8 instruments | live | 64 | 8 | 0.370 | 0.394 | 1.06x |
| 8 instruments | live | 256 | 1 | 3.044 | 3.040 | 1.00x |
| 8 instruments | live | 256 | 4 | 1.395 | 1.316 | 0.94x |
| 8 instruments | live | 256 | 8 | 1.353 | 1.315 | 0.97x |
| 8 instruments | live | 1024 | 1 | 7.341 | 7.217 | 0.98x |
| 8 instruments | live | 1024 | 4 | 3.880 | 3.603 | 0.93x |
| 8 instruments | live | 1024 | 8 | 3.859 | 3.677 | 0.95x |
| 8 instruments | render | 512 | 8 | 8727.000 | 3567.389 | 0.41x |
| 64 instruments | live | 64 | 1 | 1.390 | 1.366 | 0.98x |
| 64 instruments | live | 64 | 4 | 0.949 | 0.950 | 1.00x |
| 64 instruments | live | 64 | 8 | 0.828 | 0.989 | 1.19x slower |
| 64 instruments | live | 256 | 1 | 5.551 | 5.438 | 0.98x |
| 64 instruments | live | 256 | 4 | 2.842 | 2.935 | 1.03x |
| 64 instruments | live | 256 | 8 | 2.803 | 2.958 | 1.06x |
| 64 instruments | live | 1024 | 1 | 22.196 | 21.781 | 0.98x |
| 64 instruments | live | 1024 | 4 | 8.891 | 9.319 | 1.05x |
| 64 instruments | live | 1024 | 8 | 8.827 | 9.383 | 1.06x |
| 64 instruments | render | 512 | 8 | 72390.500 | 15075.722 | 0.21x |
| a mix of 32 | live | 64 | 1 | 0.996 | 0.997 | 1.00x |
| a mix of 32 | live | 64 | 4 | 0.886 | 0.697 | 0.79x |
| a mix of 32 | live | 64 | 8 | 0.725 | 0.686 | 0.95x |
| a mix of 32 | live | 256 | 1 | 3.361 | 3.362 | 1.00x |
| a mix of 32 | live | 256 | 4 | 2.195 | 2.118 | 0.96x |
| a mix of 32 | live | 256 | 8 | 2.073 | 2.163 | 1.04x |
| a mix of 32 | live | 1024 | 1 | 11.694 | 11.629 | 0.99x |
| a mix of 32 | live | 1024 | 4 | 6.290 | 6.759 | 1.07x |
| a mix of 32 | live | 1024 | 8 | 6.147 | 6.706 | 1.09x |
| a mix of 32 | render | 512 | 8 | 28124.300 | 7461.827 | 0.27x |
| 32 audio tracks | live | 64 | 1 | 0.786 | 0.825 | 1.05x |
| 32 audio tracks | live | 64 | 4 | 0.287 | 0.273 | 0.95x |
| 32 audio tracks | live | 64 | 8 | 0.270 | 0.283 | 1.05x |
| 32 audio tracks | live | 256 | 1 | 2.304 | 2.358 | 1.02x |
| 32 audio tracks | live | 256 | 4 | 0.732 | 0.743 | 1.01x |
| 32 audio tracks | live | 256 | 8 | 0.772 | 0.728 | 0.94x |
| 32 audio tracks | live | 1024 | 1 | 6.268 | 5.837 | 0.93x |
| 32 audio tracks | live | 1024 | 4 | 2.426 | 2.425 | 1.00x |
| 32 audio tracks | live | 1024 | 8 | 2.458 | 2.432 | 0.99x |
| 32 audio tracks | render | 512 | 8 | 4104.000 | 1357.227 | 0.33x |

1 more than 15% slower.
