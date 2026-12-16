#!/usr/bin/env python3
"""Generate 3 SVG charts and docs/experimental_results.md from benchmark_summary.csv.

Uses only the Python 3 standard library. Run the benchmark first, then:
    python3 benchmarks/generate_charts.py
"""
import csv
import math
import sys
from pathlib import Path
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parent.parent
SUMMARY_CSV = ROOT / "data" / "results" / "benchmark_summary.csv"
CHARTS_DIR = ROOT / "data" / "results" / "charts"
REPORT_MD = ROOT / "docs" / "experimental_results.md"

LRU_COLOR = "#2563eb"
LFU_COLOR = "#d97706"
GRID_COLOR = "#e5e7eb"
AXIS_COLOR = "#9ca3af"

LABELS = {
    "sequential": "Sequential Loop (512 keys)",
    "random": "Uniform Random (4096 keys)",
    "zipfian": "Zipf-like Skewed (4096 keys)",
    "scan_resistance": "Scan Resistance (32 hot + 5000 scan)",
    "mixed_hot_scan": "Mixed Hot (75%) + Scan (25%)",
    "mixed_phase_shift": "Mixed Phase Shift (256 -> 256)",
    "mixed_read_write": "Mixed Read/Write/Del (70/20/10%)",
}


def load_summary(path: Path):
    if not path.exists():
        sys.exit(f"Missing {path}. Run the benchmark first.")

    by_key, capacities, workloads = {}, [], []
    with path.open(newline="") as f:
        for r in csv.DictReader(f):
            cap = int(r["capacity"])
            w = r["workload"]
            by_key[(cap, w, r["policy"])] = {
                "repetitions": int(r["repetitions"]),
                "operations": int(r["operations"]),
                "read_ops": int(r["read_ops"]),
                "mean_evictions": float(r["mean_evictions"]),
                "mean_hit_rate": float(r["mean_hit_rate"]),
                "std_hit_rate": float(r["std_hit_rate"]),
                "mean_elapsed_ms": float(r["mean_elapsed_ms"]),
                "std_elapsed_ms": float(r["std_elapsed_ms"]),
                "mean_ops_per_second": float(r["mean_ops_per_second"]),
                "std_ops_per_second": float(r["std_ops_per_second"]),
            }
            if cap not in capacities:
                capacities.append(cap)
            if w not in workloads:
                workloads.append(w)

    if not by_key:
        sys.exit(f"{path} is empty.")
    capacities.sort()
    return by_key, capacities, workloads


def svg_open(width, height, title, subtitle):
    return [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}">',
        '<style>text{font-family:Arial,sans-serif}.t{font-size:17px;font-weight:700;fill:#111827}'
        '.s{font-size:12px;fill:#6b7280}.p{font-size:13px;font-weight:600;fill:#1f2937}'
        '.a{font-size:11px;fill:#4b5563}.v{font-size:10.5px;font-weight:600;fill:#1f2937}</style>',
        f'<rect width="{width}" height="{height}" fill="#ffffff"/>',
        f'<text x="24" y="30" class="t">{escape(title)}</text>',
        f'<text x="24" y="48" class="s">{escape(subtitle)}</text>',
        f'<rect x="{width - 170}" y="22" width="12" height="12" rx="2" fill="{LRU_COLOR}"/>',
        f'<text x="{width - 152}" y="32" class="p">LRU</text>',
        f'<rect x="{width - 100}" y="22" width="12" height="12" rx="2" fill="{LFU_COLOR}"/>',
        f'<text x="{width - 82}" y="32" class="p">LFU</text>',
    ]


def write_hit_rate_vs_capacity_svg(by_key, capacities, workloads, out_path: Path):
    cols = 2
    rows = math.ceil(len(workloads) / cols)
    pw, ph, gx, gy = 430, 236, 26, 22
    w = 48 + cols * pw + (cols - 1) * gx
    h = 70 + rows * ph + (rows - 1) * gy + 20

    s = svg_open(w, h, "Hit Rate vs. Cache Capacity (LRU vs. LFU)",
                 "Mean hit rate across 5 repetitions; capacity axis is log-spaced (64, 256, 1024, 4096)")

    for idx, wl in enumerate(workloads):
        r, c = divmod(idx, cols)
        px, py = 24 + c * (pw + gx), 70 + r * (ph + gy)
        x0, x1, y0, y1 = px + 46, px + pw - 20, py + 38, py + ph - 48

        s.append(f'<rect x="{px}" y="{py}" width="{pw}" height="{ph}" rx="6" fill="#fafafa" stroke="{GRID_COLOR}"/>')
        s.append(f'<text x="{px + 12}" y="{py + 22}" class="p">{escape(LABELS.get(wl, wl))}</text>')

        for tick in (0, 25, 50, 75, 100):
            ty = y1 - (tick / 100.0) * (y1 - y0)
            s.append(f'<line x1="{x0}" y1="{ty:.1f}" x2="{x1}" y2="{ty:.1f}" stroke="{GRID_COLOR}"/>')
            s.append(f'<text x="{x0 - 6}" y="{ty + 4:.1f}" text-anchor="end" class="a">{tick}%</text>')
        s.append(f'<line x1="{x0}" y1="{y1}" x2="{x1}" y2="{y1}" stroke="{AXIS_COLOR}"/>')

        xs = [x0 + (i / max(1, len(capacities) - 1)) * (x1 - x0) for i in range(len(capacities))]
        for x, cap in zip(xs, capacities):
            s.append(f'<text x="{x:.1f}" y="{y1 + 18}" text-anchor="middle" class="a">{cap}</text>')
        s.append(f'<text x="{(x0 + x1) / 2:.1f}" y="{py + ph - 8}" '
                 f'text-anchor="middle" class="a">Capacity (log-spaced; x4 per step)</text>')

        for policy, color in (("LRU", LRU_COLOR), ("LFU", LFU_COLOR)):
            pts = []
            for x, cap in zip(xs, capacities):
                row = by_key[(cap, wl, policy)]
                y = y1 - row["mean_hit_rate"] * (y1 - y0)
                err = row["std_hit_rate"] * (y1 - y0)
                pts.append((x, y, err))

            s.append(f'<polyline fill="none" stroke="{color}" stroke-width="2.4" '
                     f'points="{" ".join(f"{x:.1f},{y:.1f}" for x, y, _ in pts)}"/>')
            for x, y, err in pts:
                if err > 0.5:
                    s.append(f'<line x1="{x:.1f}" y1="{max(y0, y - err):.1f}" '
                             f'x2="{x:.1f}" y2="{min(y1, y + err):.1f}" stroke="{color}" stroke-width="1.3"/>')
                s.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="3.6" fill="{color}" stroke="#fff" stroke-width="1"/>')

    s.append("</svg>")
    out_path.write_text("\n".join(s), encoding="utf-8")


def write_bar_svg(by_key, cap, workloads, metric, title, subtitle, fmt, max_val, out_path: Path):
    left, chart_w, right, row_h = 235, 490, 75, 50
    w, h = left + chart_w + right, 72 + len(workloads) * row_h + 30

    if max_val is None:
        vals = [by_key[(cap, wl, p)][metric] for wl in workloads for p in ("LRU", "LFU")]
        max_val = max(vals) * 1.15 if vals and max(vals) > 0 else 1.0

    s = svg_open(w, h, title, subtitle)
    for frac in (0.0, 0.25, 0.5, 0.75, 1.0):
        gx = left + frac * chart_w
        s.append(f'<line x1="{gx:.1f}" y1="70" x2="{gx:.1f}" y2="{h - 28}" stroke="{GRID_COLOR}"/>')
        s.append(f'<text x="{gx:.1f}" y="{h - 10}" text-anchor="middle" class="a">{escape(fmt(frac * max_val))}</text>')

    for idx, wl in enumerate(workloads):
        y0 = 72 + idx * row_h
        s.append(f'<text x="{left - 10}" y="{y0 + 28}" text-anchor="end" class="a">{escape(LABELS.get(wl, wl))}</text>')
        for p_idx, (policy, color) in enumerate((("LRU", LRU_COLOR), ("LFU", LFU_COLOR))):
            val = by_key[(cap, wl, policy)][metric]
            bw = max(0.0, min(chart_w, (val / max_val) * chart_w))
            by = y0 + 7 + p_idx * 18
            s.append(f'<rect x="{left}" y="{by}" width="{bw:.1f}" height="14" rx="2" fill="{color}"/>')
            s.append(f'<text x="{left + bw + 6:.1f}" y="{by + 11}" class="v">{escape(fmt(val))}</text>')

    s.append("</svg>")
    out_path.write_text("\n".join(s), encoding="utf-8")


def write_report(by_key, capacities, workloads, focus_cap, out_path: Path):
    reps = by_key[(capacities[0], workloads[0], "LRU")]["repetitions"]

    lines = [
        "# Experimental Evaluation: LRU vs. LFU Cache Policies",
        "",
        "## 1. Experimental Setup",
        "",
        f"- **Policies:** `LRUCache` (hash table + doubly linked list) vs. `LFUCache` (hash table + frequency-bucket doubly linked list with LRU tie-breaking).",
        f"- **Capacities:** {', '.join(str(c) for c in capacities)} entries (fixed working sets across all capacities).",
        "- **Build:** C++11 benchmark compiled with `-O2` using `make benchmark`; ordinary test builds retain the normal debug-friendly flags.",
        f"- **Repetitions:** {reps} paired runs per `(capacity, workload)`. Both policies execute the exact same operation trace in each run.",
        "- **Randomness note:** `random`, `zipfian`, `mixed_hot_scan`, `mixed_phase_shift`, and `mixed_read_write` use distinct deterministic PRNG seeds across the 5 runs. `sequential` is fully deterministic (repetitions measure timing variability), and `scan_resistance` uses a fixed 32-key hot set with 5,000-key scan bursts where only the probe order is seed-shuffled (hit rates are structurally determined; repetitions primarily measure timing variability).",
        "- **Timing & metrics:** Timing wraps only the operation loop (excluding trace generation and `scan_resistance` warm-up). Hit rate uses read (`GET`) operations as the denominator; `PUT` updates and `REMOVE` calls do not count as reads. Raw data is in `data/results/workload_results.csv`; aggregated statistics are in `data/results/benchmark_summary.csv`.",
        "",
        "## 2. Hit Rate Results (Mean ± SD)",
        "",
        "| Capacity | Workload | LRU Hit Rate (%) | LFU Hit Rate (%) | LFU - LRU (pp) |",
        "|---:|---|---:|---:|---:|",
    ]

    for cap in capacities:
        for wl in workloads:
            lru, lfu = by_key[(cap, wl, "LRU")], by_key[(cap, wl, "LFU")]
            diff = (lfu["mean_hit_rate"] - lru["mean_hit_rate"]) * 100.0
            lines.append(
                f"| {cap} | `{wl}` | "
                f"{lru['mean_hit_rate']*100:.2f} ± {lru['std_hit_rate']*100:.2f} | "
                f"{lfu['mean_hit_rate']*100:.2f} ± {lfu['std_hit_rate']*100:.2f} | {diff:+.2f} |"
            )

    lines += [
        "",
        "## 3. Latency, Throughput, and Evictions",
        "",
        "| Capacity | Workload | LRU Time (ms) | LFU Time (ms) | LRU Throughput (M ops/s) | LFU Throughput (M ops/s) | LRU Evictions | LFU Evictions |",
        "|---:|---|---:|---:|---:|---:|---:|---:|",
    ]

    for cap in capacities:
        for wl in workloads:
            lru, lfu = by_key[(cap, wl, "LRU")], by_key[(cap, wl, "LFU")]
            lines.append(
                f"| {cap} | `{wl}` | "
                f"{lru['mean_elapsed_ms']:.2f} ± {lru['std_elapsed_ms']:.2f} | "
                f"{lfu['mean_elapsed_ms']:.2f} ± {lfu['std_elapsed_ms']:.2f} | "
                f"{lru['mean_ops_per_second']/1e6:.2f} ± {lru['std_ops_per_second']/1e6:.2f} | "
                f"{lfu['mean_ops_per_second']/1e6:.2f} ± {lfu['std_ops_per_second']/1e6:.2f} | "
                f"{lru['mean_evictions']:.0f} | {lfu['mean_evictions']:.0f} |"
            )

    # Data-driven takeaways derived strictly from the measured CSV rows.
    lfu_wins, lru_wins, ties = [], [], []
    for wl in workloads:
        diff = (by_key[(focus_cap, wl, "LFU")]["mean_hit_rate"] -
                by_key[(focus_cap, wl, "LRU")]["mean_hit_rate"]) * 100.0
        if diff > 0.5:
            lfu_wins.append(f"`{wl}` ({diff:+.2f} pp)")
        elif diff < -0.5:
            lru_wins.append(f"`{wl}` ({diff:+.2f} pp)")
        else:
            ties.append(f"`{wl}` ({diff:+.2f} pp)")

    seq_low = by_key[(capacities[0], "sequential", "LRU")]["mean_hit_rate"] * 100.0
    seq_low_lfu = by_key[(capacities[0], "sequential", "LFU")]["mean_hit_rate"] * 100.0
    seq_high = by_key[(capacities[-1], "sequential", "LRU")]["mean_hit_rate"] * 100.0
    seq_high_lfu = by_key[(capacities[-1], "sequential", "LFU")]["mean_hit_rate"] * 100.0

    avg_lru_ops = sum(by_key[(focus_cap, wl, "LRU")]["mean_ops_per_second"] for wl in workloads) / len(workloads) / 1e6
    avg_lfu_ops = sum(by_key[(focus_cap, wl, "LFU")]["mean_ops_per_second"] for wl in workloads) / len(workloads) / 1e6

    lines += [
        "",
        "## 4. Charts",
        "",
        "![Hit Rate vs Cache Capacity](../data/results/charts/hit_rate_vs_capacity.svg)",
        "",
        f"![Hit Rate Comparison](../data/results/charts/hit_rate_comparison_cap{focus_cap}.svg)",
        "",
        f"![Throughput Comparison](../data/results/charts/throughput_comparison_cap{focus_cap}.svg)",
        "",
        "## 5. Observed Conclusions (From Measured Data)",
        "",
        f"- **At capacity = {focus_cap}:**",
        f"  - LFU achieved higher hit rate on: {', '.join(lfu_wins) if lfu_wins else 'none'}.",
        f"  - LRU achieved higher hit rate on: {', '.join(lru_wins) if lru_wins else 'none'}.",
        f"  - Policies tied (within 0.5 pp) on: {', '.join(ties) if ties else 'none'}.",
        f"- **Sequential 512-key loop:** At capacity `{capacities[0]}` (< 512), both policies thrashed (LRU {seq_low:.2f}%, LFU {seq_low_lfu:.2f}%) because every key stays at frequency 1 and LFU breaks ties with LRU. At capacity `{capacities[-1]}` (>= 512), the entire 512-key cycle fits after warm-up (LRU {seq_high:.2f}%, LFU {seq_high_lfu:.2f}%, theoretical 49,488 / 50,000 = 98.98%).",
        f"- **Throughput at capacity = {focus_cap}:** Mean throughput across workloads was {avg_lru_ops:.2f}M ops/s for LRU vs. {avg_lfu_ops:.2f}M ops/s for LFU. Both operate in expected O(1) time; LRU's lower constant factor comes from relinking a single node in place rather than moving entries across frequency buckets.",
    ]

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    by_key, capacities, workloads = load_summary(SUMMARY_CSV)
    focus_cap = 256 if 256 in capacities else capacities[len(capacities) // 2]
    CHARTS_DIR.mkdir(parents=True, exist_ok=True)

    c1 = CHARTS_DIR / "hit_rate_vs_capacity.svg"
    c2 = CHARTS_DIR / f"hit_rate_comparison_cap{focus_cap}.svg"
    c3 = CHARTS_DIR / f"throughput_comparison_cap{focus_cap}.svg"

    write_hit_rate_vs_capacity_svg(by_key, capacities, workloads, c1)
    write_bar_svg(by_key, focus_cap, workloads, "mean_hit_rate",
                  f"Hit Rate by Workload (Capacity = {focus_cap})",
                  "Mean hit rate across 5 repetitions (0% to 100%)",
                  lambda v: f"{v * 100:.1f}%", 1.0, c2)
    write_bar_svg(by_key, focus_cap, workloads, "mean_ops_per_second",
                  f"Throughput by Workload (Capacity = {focus_cap})",
                  "Mean operations per second (in-memory policy benchmark)",
                  lambda v: f"{v / 1e6:.2f}M", None, c3)
    write_report(by_key, capacities, workloads, focus_cap, REPORT_MD)

    for p in (c1, c2, c3, REPORT_MD):
        print("Wrote", p.relative_to(ROOT))


if __name__ == "__main__":
    main()

