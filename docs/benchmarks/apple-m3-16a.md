# Benchmark

Apple M3, 8 cores (8 threads), Mac OSX 26.6.2

## Live: time per audio callback (mean and 99th percentile, ms), the engine against Tracktion

| Song | Buffer | Threads | Tracktion mean | Engine mean | Engine / Tracktion | Tracktion 99% | Engine 99% | Late (T / E) |
|---|---|---|---|---|---|---|---|---|
| 8 instruments | 64 | 1 | 0.742 | 0.784 | 1.06x | 1.482 | 1.554 | 73 / 84 of 6890 |
| 8 instruments | 64 | 4 | 0.433 | 0.421 | 0.97x | 0.860 | 0.824 | 10 / 0 of 6890 |
| 8 instruments | 64 | 8 | 0.419 | 0.387 | 0.93x | 0.874 | 0.456 | 6 / 0 of 6890 |
| 8 instruments | 256 | 1 | 3.006 | 2.997 | 1.00x | 3.315 | 3.302 | 1 / 0 of 1722 |
| 8 instruments | 256 | 4 | 1.442 | 1.213 | 0.84x | 2.456 | 1.638 | 0 / 0 of 1722 |
| 8 instruments | 256 | 8 | 1.061 | 1.297 | 1.22x | 1.814 | 1.631 | 0 / 0 of 1722 |
| 8 instruments | 1024 | 1 | 7.186 | 7.090 | 0.99x | 8.535 | 8.795 | 0 / 0 of 430 |
| 8 instruments | 1024 | 4 | 3.544 | 3.630 | 1.02x | 6.745 | 6.230 | 0 / 0 of 430 |
| 8 instruments | 1024 | 8 | 2.605 | 3.654 | 1.40x | 6.714 | 6.230 | 0 / 0 of 430 |
| 64 instruments | 64 | 1 | 1.362 | 1.388 | 1.02x | 2.092 | 1.979 | 4940 / 5221 of 6890 |
| 64 instruments | 64 | 4 | 0.948 | 0.939 | 0.99x | 1.263 | 1.415 | 12 / 30 of 6890 |
| 64 instruments | 64 | 8 | 0.745 | 0.815 | 1.09x | 1.952 | 2.144 | 456 / 924 of 6890 |
| 64 instruments | 256 | 1 | 5.509 | 5.554 | 1.01x | 7.627 | 7.310 | 1328 / 1362 of 1722 |
| 64 instruments | 256 | 4 | 2.969 | 2.844 | 0.96x | 3.661 | 3.133 | 1 / 0 of 1722 |
| 64 instruments | 256 | 8 | 2.122 | 2.776 | 1.31x | 6.125 | 3.113 | 23 / 0 of 1722 |
| 64 instruments | 1024 | 1 | 22.127 | 22.300 | 1.01x | 28.901 | 28.306 | 338 / 345 of 430 |
| 64 instruments | 1024 | 4 | 9.376 | 8.920 | 0.95x | 10.243 | 9.261 | 0 / 0 of 430 |
| 64 instruments | 1024 | 8 | 7.433 | 8.834 | 1.19x | 9.556 | 9.183 | 0 / 0 of 430 |
| a mix of 32 | 64 | 1 | 0.985 | 0.987 | 1.00x | 1.103 | 1.124 | 8 / 17 of 6890 |
| a mix of 32 | 64 | 4 | 0.843 | 0.843 | 1.00x | 1.705 | 1.453 | 192 / 73 of 6890 |
| a mix of 32 | 64 | 8 | 0.706 | 0.690 | 0.98x | 1.511 | 2.198 | 88 / 835 of 6890 |
| a mix of 32 | 256 | 1 | 3.360 | 3.349 | 1.00x | 3.716 | 3.746 | 0 / 0 of 1722 |
| a mix of 32 | 256 | 4 | 2.249 | 2.022 | 0.90x | 4.619 | 4.263 | 2 / 0 of 1722 |
| a mix of 32 | 256 | 8 | 1.279 | 2.144 | 1.68x | 3.802 | 6.149 | 0 / 30 of 1722 |
| a mix of 32 | 1024 | 1 | 11.595 | 11.654 | 1.01x | 12.253 | 12.344 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 4 | 6.938 | 6.254 | 0.90x | 9.075 | 9.620 | 0 / 0 of 430 |
| a mix of 32 | 1024 | 8 | 5.400 | 6.185 | 1.15x | 12.902 | 6.698 | 0 / 0 of 430 |
| 32 audio tracks | 64 | 1 | 0.521 | 0.770 | 1.48x | 0.859 | 0.966 | 1 / 0 of 6890 |
| 32 audio tracks | 64 | 4 | 0.265 | 0.277 | 1.04x | 0.478 | 0.376 | 2 / 0 of 6890 |
| 32 audio tracks | 64 | 8 | 0.223 | 0.270 | 1.21x | 0.395 | 0.308 | 5 / 3 of 6890 |
| 32 audio tracks | 256 | 1 | 2.268 | 2.303 | 1.02x | 2.798 | 2.870 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 4 | 0.734 | 0.743 | 1.01x | 1.088 | 0.826 | 0 / 0 of 1722 |
| 32 audio tracks | 256 | 8 | 0.740 | 0.752 | 1.02x | 0.912 | 0.822 | 0 / 0 of 1722 |
| 32 audio tracks | 1024 | 1 | 5.712 | 5.896 | 1.03x | 10.340 | 10.535 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 4 | 2.348 | 2.461 | 1.05x | 3.051 | 2.942 | 0 / 0 of 430 |
| 32 audio tracks | 1024 | 8 | 1.766 | 2.389 | 1.35x | 3.080 | 2.892 | 0 / 0 of 430 |

## Rendered to a file: time to render (ms), with every thread

| Song | Length | Tracktion | Engine | Engine / Tracktion | Engine, times real time |
|---|---|---|---|---|---|
| 8 instruments | 60 s | 3218.51 | 4217.67 | 1.31x | 14.2x |
| 64 instruments | 60 s | 15884.2 | 15862.3 | 1.00x | 3.8x |
| a mix of 32 | 60 s | 7570.08 | 8105.45 | 1.07x | 7.4x |
| 32 audio tracks | 60 s | 1790.22 | 1426.35 | 0.80x | 42.1x |

## Against apple-m3.tsv: the engine then and now

| Song | Test | Buffer | Threads | Then | Now | Now / then |
|---|---|---|---|---|---|---|
| 8 instruments | live | 64 | 1 | 0.831 | 0.784 | 0.94x |
| 8 instruments | live | 64 | 4 | 0.433 | 0.421 | 0.97x |
| 8 instruments | live | 64 | 8 | 0.370 | 0.387 | 1.05x |
| 8 instruments | live | 256 | 1 | 3.044 | 2.997 | 0.98x |
| 8 instruments | live | 256 | 4 | 1.395 | 1.213 | 0.87x |
| 8 instruments | live | 256 | 8 | 1.353 | 1.297 | 0.96x |
| 8 instruments | live | 1024 | 1 | 7.341 | 7.090 | 0.97x |
| 8 instruments | live | 1024 | 4 | 3.880 | 3.630 | 0.94x |
| 8 instruments | live | 1024 | 8 | 3.859 | 3.654 | 0.95x |
| 8 instruments | render | 512 | 8 | 8727.000 | 4217.666 | 0.48x |
| 64 instruments | live | 64 | 1 | 1.390 | 1.388 | 1.00x |
| 64 instruments | live | 64 | 4 | 0.949 | 0.939 | 0.99x |
| 64 instruments | live | 64 | 8 | 0.828 | 0.815 | 0.98x |
| 64 instruments | live | 256 | 1 | 5.551 | 5.554 | 1.00x |
| 64 instruments | live | 256 | 4 | 2.842 | 2.844 | 1.00x |
| 64 instruments | live | 256 | 8 | 2.803 | 2.776 | 0.99x |
| 64 instruments | live | 1024 | 1 | 22.196 | 22.300 | 1.00x |
| 64 instruments | live | 1024 | 4 | 8.891 | 8.920 | 1.00x |
| 64 instruments | live | 1024 | 8 | 8.827 | 8.834 | 1.00x |
| 64 instruments | render | 512 | 8 | 72390.500 | 15862.312 | 0.22x |
| a mix of 32 | live | 64 | 1 | 0.996 | 0.987 | 0.99x |
| a mix of 32 | live | 64 | 4 | 0.886 | 0.843 | 0.95x |
| a mix of 32 | live | 64 | 8 | 0.725 | 0.690 | 0.95x |
| a mix of 32 | live | 256 | 1 | 3.361 | 3.349 | 1.00x |
| a mix of 32 | live | 256 | 4 | 2.195 | 2.022 | 0.92x |
| a mix of 32 | live | 256 | 8 | 2.073 | 2.144 | 1.03x |
| a mix of 32 | live | 1024 | 1 | 11.694 | 11.654 | 1.00x |
| a mix of 32 | live | 1024 | 4 | 6.290 | 6.254 | 0.99x |
| a mix of 32 | live | 1024 | 8 | 6.147 | 6.185 | 1.01x |
| a mix of 32 | render | 512 | 8 | 28124.300 | 8105.450 | 0.29x |
| 32 audio tracks | live | 64 | 1 | 0.786 | 0.770 | 0.98x |
| 32 audio tracks | live | 64 | 4 | 0.287 | 0.277 | 0.96x |
| 32 audio tracks | live | 64 | 8 | 0.270 | 0.270 | 1.00x |
| 32 audio tracks | live | 256 | 1 | 2.304 | 2.303 | 1.00x |
| 32 audio tracks | live | 256 | 4 | 0.732 | 0.743 | 1.01x |
| 32 audio tracks | live | 256 | 8 | 0.772 | 0.752 | 0.97x |
| 32 audio tracks | live | 1024 | 1 | 6.268 | 5.896 | 0.94x |
| 32 audio tracks | live | 1024 | 4 | 2.426 | 2.461 | 1.01x |
| 32 audio tracks | live | 1024 | 8 | 2.458 | 2.389 | 0.97x |
| 32 audio tracks | render | 512 | 8 | 4104.000 | 1426.355 | 0.35x |

0 more than 15% slower.
