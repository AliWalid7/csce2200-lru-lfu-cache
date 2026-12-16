# Experimental Evaluation: LRU vs. LFU Cache Policies

## 1. Experimental Setup

- **Policies:** `LRUCache` (hash table + doubly linked list) vs. `LFUCache` (hash table + frequency-bucket doubly linked list with LRU tie-breaking).
- **Capacities:** 64, 256, 1024, 4096 entries (fixed working sets across all capacities).
- **Build:** C++11 benchmark compiled with `-O2` using `make benchmark`; ordinary test builds retain the normal debug-friendly flags.
- **Repetitions:** 5 paired runs per `(capacity, workload)`. Both policies execute the exact same operation trace in each run.
- **Randomness note:** `random`, `zipfian`, `mixed_hot_scan`, `mixed_phase_shift`, and `mixed_read_write` use distinct deterministic PRNG seeds across the 5 runs. `sequential` is fully deterministic (repetitions measure timing variability), and `scan_resistance` uses a fixed 32-key hot set with 5,000-key scan bursts where only the probe order is seed-shuffled (hit rates are structurally determined; repetitions primarily measure timing variability).
- **Timing & metrics:** Timing wraps only the operation loop (excluding trace generation and `scan_resistance` warm-up). Hit rate uses read (`GET`) operations as the denominator; `PUT` updates and `REMOVE` calls do not count as reads. Raw data is in `data/results/workload_results.csv`; aggregated statistics are in `data/results/benchmark_summary.csv`.

## 2. Hit Rate Results (Mean ± SD)

| Capacity | Workload | LRU Hit Rate (%) | LFU Hit Rate (%) | LFU - LRU (pp) |
|---:|---|---:|---:|---:|
| 64 | `sequential` | 0.00 ± 0.00 | 0.00 ± 0.00 | +0.00 |
| 64 | `random` | 1.60 ± 0.02 | 1.57 ± 0.08 | -0.04 |
| 64 | `zipfian` | 2.83 ± 0.05 | 3.37 ± 0.15 | +0.54 |
| 64 | `mixed_hot_scan` | 22.81 ± 0.27 | 36.39 ± 1.17 | +13.58 |
| 64 | `mixed_phase_shift` | 25.54 ± 0.02 | 12.51 ± 0.11 | -13.04 |
| 64 | `mixed_read_write` | 5.44 ± 0.09 | 5.98 ± 0.28 | +0.54 |
| 64 | `scan_resistance` | 0.00 ± 0.00 | 100.00 ± 0.00 | +100.00 |
| 256 | `sequential` | 0.00 ± 0.00 | 0.00 ± 0.00 | +0.00 |
| 256 | `random` | 6.05 ± 0.07 | 6.16 ± 0.14 | +0.11 |
| 256 | `zipfian` | 11.04 ± 0.18 | 12.82 ± 0.25 | +1.78 |
| 256 | `mixed_hot_scan` | 62.74 ± 0.23 | 73.61 ± 0.15 | +10.88 |
| 256 | `mixed_phase_shift` | 98.98 ± 0.00 | 49.68 ± 0.00 | -49.30 |
| 256 | `mixed_read_write` | 21.62 ± 0.18 | 22.59 ± 0.41 | +0.97 |
| 256 | `scan_resistance` | 0.00 ± 0.00 | 100.00 ± 0.00 | +100.00 |
| 1024 | `sequential` | 98.98 ± 0.00 | 98.98 ± 0.00 | +0.00 |
| 1024 | `random` | 24.40 ± 0.19 | 24.55 ± 0.20 | +0.14 |
| 1024 | `zipfian` | 42.04 ± 0.21 | 47.38 ± 0.37 | +5.35 |
| 1024 | `mixed_hot_scan` | 73.93 ± 0.13 | 74.38 ± 0.11 | +0.46 |
| 1024 | `mixed_phase_shift` | 98.98 ± 0.00 | 98.98 ± 0.00 | +0.00 |
| 1024 | `mixed_read_write` | 73.96 ± 0.19 | 72.93 ± 0.19 | -1.03 |
| 1024 | `scan_resistance` | 0.00 ± 0.00 | 100.00 ± 0.00 | +100.00 |
| 4096 | `sequential` | 98.98 ± 0.00 | 98.98 ± 0.00 | +0.00 |
| 4096 | `random` | 91.81 ± 0.00 | 91.81 ± 0.00 | +0.00 |
| 4096 | `zipfian` | 93.00 ± 0.04 | 93.00 ± 0.04 | +0.00 |
| 4096 | `mixed_hot_scan` | 74.45 ± 0.12 | 74.46 ± 0.11 | +0.02 |
| 4096 | `mixed_phase_shift` | 98.98 ± 0.00 | 98.98 ± 0.00 | +0.00 |
| 4096 | `mixed_read_write` | 86.75 ± 0.08 | 86.75 ± 0.08 | +0.00 |
| 4096 | `scan_resistance` | 0.00 ± 0.00 | 100.00 ± 0.00 | +100.00 |

## 3. Latency, Throughput, and Evictions

| Capacity | Workload | LRU Time (ms) | LFU Time (ms) | LRU Throughput (M ops/s) | LFU Throughput (M ops/s) | LRU Evictions | LFU Evictions |
|---:|---|---:|---:|---:|---:|---:|---:|
| 64 | `sequential` | 2.70 ± 0.11 | 3.09 ± 0.09 | 18.51 ± 0.73 | 16.19 ± 0.45 | 49936 | 49936 |
| 64 | `random` | 3.43 ± 0.12 | 4.04 ± 0.20 | 14.60 ± 0.53 | 12.41 ± 0.61 | 49134 | 49153 |
| 64 | `zipfian` | 3.42 ± 0.07 | 3.85 ± 0.09 | 14.63 ± 0.31 | 13.00 ± 0.30 | 48520 | 48251 |
| 64 | `mixed_hot_scan` | 3.21 ± 0.17 | 3.53 ± 0.08 | 15.62 ± 0.84 | 14.15 ± 0.31 | 38533 | 31742 |
| 64 | `mixed_phase_shift` | 2.96 ± 0.11 | 3.46 ± 0.11 | 16.93 ± 0.63 | 14.48 ± 0.45 | 37164 | 43682 |
| 64 | `mixed_read_write` | 3.27 ± 0.41 | 3.76 ± 0.17 | 15.46 ± 1.72 | 13.32 ± 0.58 | 42267 | 41971 |
| 64 | `scan_resistance` | 2.60 ± 0.02 | 2.48 ± 0.07 | 19.32 ± 0.18 | 20.30 ± 0.52 | 50288 | 49968 |
| 256 | `sequential` | 2.56 ± 0.07 | 3.08 ± 0.10 | 19.57 ± 0.58 | 16.23 ± 0.50 | 49744 | 49744 |
| 256 | `random` | 3.64 ± 0.06 | 3.97 ± 0.10 | 13.74 ± 0.24 | 12.59 ± 0.32 | 46717 | 46662 |
| 256 | `zipfian` | 3.84 ± 0.20 | 4.14 ± 0.25 | 13.04 ± 0.66 | 12.10 ± 0.73 | 44222 | 43332 |
| 256 | `mixed_hot_scan` | 2.21 ± 0.18 | 3.13 ± 0.33 | 22.73 ± 1.86 | 16.09 ± 1.59 | 18375 | 12937 |
| 256 | `mixed_phase_shift` | 0.83 ± 0.04 | 2.93 ± 0.31 | 60.35 ± 3.12 | 17.21 ± 1.72 | 256 | 24905 |
| 256 | `mixed_read_write` | 3.36 ± 0.17 | 3.77 ± 0.24 | 14.93 ± 0.75 | 13.32 ± 0.84 | 33995 | 33458 |
| 256 | `scan_resistance` | 2.79 ± 0.11 | 3.30 ± 0.19 | 18.09 ± 0.68 | 15.29 ± 0.92 | 50096 | 49776 |
| 1024 | `sequential` | 0.79 ± 0.21 | 1.70 ± 0.06 | 66.61 ± 14.12 | 29.38 ± 1.07 | 0 | 0 |
| 1024 | `random` | 3.15 ± 0.06 | 3.88 ± 0.24 | 15.87 ± 0.28 | 12.92 ± 0.76 | 36774 | 36703 |
| 1024 | `zipfian` | 3.00 ± 0.17 | 3.76 ± 0.21 | 16.73 ± 0.95 | 13.32 ± 0.74 | 27957 | 25284 |
| 1024 | `mixed_hot_scan` | 1.83 ± 0.17 | 3.32 ± 0.10 | 27.55 ± 2.32 | 15.07 ± 0.44 | 12013 | 11785 |
| 1024 | `mixed_phase_shift` | 0.76 ± 0.02 | 2.19 ± 0.19 | 65.72 ± 1.45 | 23.00 ± 1.88 | 0 | 0 |
| 1024 | `mixed_read_write` | 2.04 ± 0.29 | 2.97 ± 0.32 | 24.87 ± 3.08 | 17.02 ± 1.82 | 7023 | 7516 |
| 1024 | `scan_resistance` | 2.98 ± 0.50 | 3.63 ± 0.53 | 17.20 ± 2.46 | 14.08 ± 1.79 | 49328 | 49008 |
| 4096 | `sequential` | 0.67 ± 0.13 | 1.89 ± 0.38 | 76.77 ± 13.20 | 27.14 ± 4.44 | 0 | 0 |
| 4096 | `random` | 1.10 ± 0.07 | 2.47 ± 0.23 | 45.47 ± 2.68 | 20.40 ± 1.89 | 0 | 0 |
| 4096 | `zipfian` | 1.25 ± 0.18 | 2.53 ± 0.17 | 40.70 ± 6.03 | 19.83 ± 1.37 | 0 | 0 |
| 4096 | `mixed_hot_scan` | 2.21 ± 1.30 | 3.31 ± 0.18 | 26.78 ± 8.83 | 15.14 ± 0.82 | 8681 | 8672 |
| 4096 | `mixed_phase_shift` | 0.73 ± 0.04 | 2.21 ± 0.18 | 68.78 ± 3.72 | 22.77 ± 1.85 | 0 | 0 |
| 4096 | `mixed_read_write` | 1.21 ± 0.17 | 2.37 ± 0.25 | 41.95 ± 5.34 | 21.34 ± 2.32 | 0 | 0 |
| 4096 | `scan_resistance` | 2.62 ± 0.14 | 3.26 ± 0.18 | 19.22 ± 1.02 | 15.46 ± 0.88 | 46256 | 45936 |

## 4. Charts

![Hit Rate vs Cache Capacity](../data/results/charts/hit_rate_vs_capacity.svg)

![Hit Rate Comparison](../data/results/charts/hit_rate_comparison_cap256.svg)

![Throughput Comparison](../data/results/charts/throughput_comparison_cap256.svg)

## 5. Observed Conclusions (From Measured Data)

- **At capacity = 256:**
  - LFU achieved higher hit rate on: `zipfian` (+1.78 pp), `mixed_hot_scan` (+10.88 pp), `mixed_read_write` (+0.97 pp), `scan_resistance` (+100.00 pp).
  - LRU achieved higher hit rate on: `mixed_phase_shift` (-49.30 pp).
  - Policies tied (within 0.5 pp) on: `sequential` (+0.00 pp), `random` (+0.11 pp).
- **Sequential 512-key loop:** At capacity `64` (< 512), both policies thrashed (LRU 0.00%, LFU 0.00%) because every key stays at frequency 1 and LFU breaks ties with LRU. At capacity `4096` (>= 512), the entire 512-key cycle fits after warm-up (LRU 98.98%, LFU 98.98%, theoretical 49,488 / 50,000 = 98.98%).
- **Throughput at capacity = 256:** Mean throughput across workloads was 23.21M ops/s for LRU vs. 14.69M ops/s for LFU. Both operate in expected O(1) time; LRU's lower constant factor comes from relinking a single node in place rather than moving entries across frequency buckets.
