#include "../src/cache/lru_cache.h"
#include "../src/cache/lfu_cache.hpp"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

struct BenchmarkOp
{
    enum Type
    {
        Get,
        Put,
        Remove
    };

    Type type;
    std::string key;
    std::string value;
};

struct RunResult
{
    std::string policy;
    std::string workload;
    std::size_t operations;
    std::size_t readOps;
    std::size_t hits;
    std::size_t evictions;
    double hitRate;
    double milliseconds;
    double opsPerSecond;
    std::size_t capacity;
    std::size_t repetition;
    std::uint32_t seed;
};

struct SummaryResult
{
    std::size_t capacity;
    std::string workload;
    std::string policy;
    std::size_t repetitions;
    std::size_t operations;
    std::size_t readOps;
    double meanHits;
    double meanEvictions;
    double meanHitRate;
    double stdHitRate;
    double meanMilliseconds;
    double stdMilliseconds;
    double meanOpsPerSecond;
    double stdOpsPerSecond;
};

static const std::size_t SCAN_HOT_SET_SIZE = 32;
static const std::size_t SCAN_BURST_SIZE = 5000;
static const std::size_t SCAN_ROUNDS = 10;

static std::uint32_t nextRandom(std::uint32_t &state)
{
    state = state * 1664525u + 1013904223u;
    return state;
}

static std::size_t zipfLikeSample(std::uint32_t &state, std::size_t universe)
{
    // Minimum of three uniform draws concentrates accesses on low-numbered keys.
    std::size_t a = (nextRandom(state) >> 8) % universe;
    std::size_t b = (nextRandom(state) >> 8) % universe;
    std::size_t c = (nextRandom(state) >> 8) % universe;
    return a < b ? (a < c ? a : c) : (b < c ? b : c);
}

// All workloads use fixed working-set sizes independent of cache capacity
// so sweeping capacity produces genuine hit-rate vs. capacity curves.
static std::vector<BenchmarkOp> makeWorkload(const std::string &kind,
                                             std::size_t count,
                                             std::uint32_t seed)
{
    std::vector<BenchmarkOp> ops;
    ops.reserve(count);
    std::uint32_t state = seed;

    for (std::size_t i = 0; i < count; ++i)
    {
        BenchmarkOp op;
        op.type = BenchmarkOp::Get;
        op.value = "value";

        if (kind == "sequential")
        {
            // Fixed 512-key loop (deterministic; repetitions measure timing variance).
            op.key = "seq_" + std::to_string(i % 512);
        }
        else if (kind == "random")
        {
            op.key = "rnd_" + std::to_string((nextRandom(state) >> 8) % 4096);
        }
        else if (kind == "zipfian")
        {
            op.key = "zipf_" + std::to_string(zipfLikeSample(state, 4096));
        }
        else if (kind == "mixed_hot_scan")
        {
            // 75% accesses to a 256-key skewed hot set, 25% one-time scan keys.
            if (((nextRandom(state) >> 8) % 100) < 75)
                op.key = "hot_" + std::to_string(zipfLikeSample(state, 256));
            else
                op.key = "scan_" + std::to_string(i);
        }
        else if (kind == "mixed_phase_shift")
        {
            // First half hits 256 phase-1 keys; second half shifts to 256 phase-2 keys.
            const std::size_t keyId = (nextRandom(state) >> 8) % 256;
            op.key = (i < count / 2 ? "p1_" : "p2_") + std::to_string(keyId);
        }
        else
        {
            // mixed_read_write: 70% GET, 20% PUT updates, 10% REMOVE on 2048 skewed keys.
            op.key = "rw_" + std::to_string(zipfLikeSample(state, 2048));
            const std::uint32_t roll = (nextRandom(state) >> 8) % 100;
            if (roll < 70)
            {
                op.type = BenchmarkOp::Get;
            }
            else if (roll < 90)
            {
                op.type = BenchmarkOp::Put;
                op.value = "upd_" + std::to_string(i % 16);
            }
            else
            {
                op.type = BenchmarkOp::Remove;
            }
        }

        ops.push_back(op);
    }

    return ops;
}

// Fixed hot set (32 keys, fits inside every tested capacity >= 64) subjected to
// 10 full-flush scan bursts (5,000 unique PUTs > max capacity 4,096) followed by
// seed-shuffled GET probes of all 32 hot keys.
static std::vector<BenchmarkOp> makeScanResistanceOps(std::uint32_t seed)
{
    std::vector<BenchmarkOp> ops;
    ops.reserve(SCAN_ROUNDS * (SCAN_BURST_SIZE + SCAN_HOT_SET_SIZE));

    std::vector<std::size_t> hotOrder(SCAN_HOT_SET_SIZE);
    for (std::size_t k = 0; k < SCAN_HOT_SET_SIZE; ++k)
        hotOrder[k] = k;

    std::uint32_t state = seed;

    for (std::size_t round = 0; round < SCAN_ROUNDS; ++round)
    {
        for (std::size_t k = 0; k < SCAN_BURST_SIZE; ++k)
        {
            BenchmarkOp scanOp;
            scanOp.type = BenchmarkOp::Put;
            scanOp.key = "scan_" + std::to_string(round * SCAN_BURST_SIZE + k);
            scanOp.value = "cold";
            ops.push_back(scanOp);
        }

        // Fisher-Yates shuffle so probe order varies deterministically with seed.
        for (std::size_t i = SCAN_HOT_SET_SIZE - 1; i > 0; --i)
        {
            const std::size_t j = (nextRandom(state) >> 8) % (i + 1);
            const std::size_t tmp = hotOrder[i];
            hotOrder[i] = hotOrder[j];
            hotOrder[j] = tmp;
        }

        for (std::size_t i = 0; i < SCAN_HOT_SET_SIZE; ++i)
        {
            BenchmarkOp probeOp;
            probeOp.type = BenchmarkOp::Get;
            probeOp.key = "hot_" + std::to_string(hotOrder[i]);
            probeOp.value = "hot_val";
            ops.push_back(probeOp);
        }
    }

    return ops;
}

template <typename Cache>
static RunResult executeOps(Cache &cache,
                            const std::string &policy,
                            const std::string &workload,
                            const std::vector<BenchmarkOp> &ops,
                            std::size_t capacity,
                            std::size_t repetition,
                            std::uint32_t seed)
{
    std::size_t hits = 0;
    std::size_t readOps = 0;
    std::size_t evictions = 0;
    std::string value;
    std::string evictedKey;

    const auto start = std::chrono::steady_clock::now();

    for (std::size_t i = 0; i < ops.size(); ++i)
    {
        const BenchmarkOp &op = ops[i];
        if (op.type == BenchmarkOp::Get)
        {
            ++readOps;
            if (cache.get(op.key, value))
            {
                ++hits;
            }
            else
            {
                evictedKey.clear();
                cache.put(op.key, op.value, &evictedKey);
                if (!evictedKey.empty())
                    ++evictions;
            }
        }
        else if (op.type == BenchmarkOp::Put)
        {
            evictedKey.clear();
            cache.put(op.key, op.value, &evictedKey);
            if (!evictedKey.empty())
                ++evictions;
        }
        else
        {
            cache.remove(op.key);
        }
    }

    const auto finish = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(finish - start).count();
    const double seconds = ms / 1000.0;

    RunResult result;
    result.policy = policy;
    result.workload = workload;
    result.operations = ops.size();
    result.readOps = readOps;
    result.hits = hits;
    result.evictions = evictions;
    result.hitRate = (readOps == 0) ? 0.0 : static_cast<double>(hits) / static_cast<double>(readOps);
    result.milliseconds = ms;
    result.opsPerSecond = (seconds > 0.0) ? static_cast<double>(ops.size()) / seconds : 0.0;
    result.capacity = capacity;
    result.repetition = repetition;
    result.seed = seed;
    return result;
}

template <typename Cache>
static RunResult runWorkload(const std::string &policy,
                             const std::string &name,
                             const std::vector<BenchmarkOp> &ops,
                             std::size_t capacity,
                             std::size_t repetition,
                             std::uint32_t seed)
{
    Cache cache(capacity);
    return executeOps(cache, policy, name, ops, capacity, repetition, seed);
}

template <typename Cache>
static RunResult runScanResistance(const std::string &policy,
                                   const std::vector<BenchmarkOp> &ops,
                                   std::size_t capacity,
                                   std::size_t repetition,
                                   std::uint32_t seed)
{
    Cache cache(capacity);
    std::string value;

    // Untimed warm-up: establish 32 hot keys at frequency 10 before scans begin.
    for (int pass = 0; pass < 10; ++pass)
    {
        for (std::size_t k = 0; k < SCAN_HOT_SET_SIZE; ++k)
        {
            const std::string key = "hot_" + std::to_string(k);
            if (!cache.get(key, value))
                cache.put(key, "hot_val");
        }
    }

    return executeOps(cache, policy, "scan_resistance", ops, capacity, repetition, seed);
}

static double computeMean(const std::vector<double> &values)
{
    if (values.empty())
        return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < values.size(); ++i)
        sum += values[i];
    return sum / static_cast<double>(values.size());
}

static double computeStdDev(const std::vector<double> &values, double mean)
{
    if (values.size() < 2)
        return 0.0;
    double sumSq = 0.0;
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        const double diff = values[i] - mean;
        sumSq += diff * diff;
    }
    return std::sqrt(sumSq / static_cast<double>(values.size() - 1));
}

static SummaryResult summarizeRuns(const std::vector<RunResult> &runs)
{
    SummaryResult s;
    s.capacity = runs[0].capacity;
    s.workload = runs[0].workload;
    s.policy = runs[0].policy;
    s.repetitions = runs.size();
    s.operations = runs[0].operations;
    s.readOps = runs[0].readOps;

    std::vector<double> hits, evictions, hitRates, times, throughputs;
    for (std::size_t i = 0; i < runs.size(); ++i)
    {
        hits.push_back(static_cast<double>(runs[i].hits));
        evictions.push_back(static_cast<double>(runs[i].evictions));
        hitRates.push_back(runs[i].hitRate);
        times.push_back(runs[i].milliseconds);
        throughputs.push_back(runs[i].opsPerSecond);
    }

    s.meanHits = computeMean(hits);
    s.meanEvictions = computeMean(evictions);
    s.meanHitRate = computeMean(hitRates);
    s.stdHitRate = computeStdDev(hitRates, s.meanHitRate);
    s.meanMilliseconds = computeMean(times);
    s.stdMilliseconds = computeStdDev(times, s.meanMilliseconds);
    s.meanOpsPerSecond = computeMean(throughputs);
    s.stdOpsPerSecond = computeStdDev(throughputs, s.meanOpsPerSecond);
    return s;
}

static void writeRawRow(std::ofstream &out, const RunResult &r)
{
    // First 7 columns preserve exact schema required by frontend/server.py and web tests.
    out << r.policy << ','
        << r.workload << ','
        << r.operations << ','
        << r.hits << ','
        << std::fixed << std::setprecision(6) << r.hitRate << ','
        << r.milliseconds << ','
        << r.opsPerSecond << ','
        << r.capacity << ','
        << r.repetition << ','
        << r.seed << ','
        << r.readOps << ','
        << r.evictions << '\n';
}

static void writeSummaryRow(std::ofstream &out, const SummaryResult &s)
{
    out << s.capacity << ','
        << s.workload << ','
        << s.policy << ','
        << s.repetitions << ','
        << s.operations << ','
        << s.readOps << ','
        << std::fixed << std::setprecision(2) << s.meanHits << ','
        << s.meanEvictions << ','
        << std::setprecision(6) << s.meanHitRate << ','
        << s.stdHitRate << ','
        << s.meanMilliseconds << ','
        << s.stdMilliseconds << ','
        << s.meanOpsPerSecond << ','
        << s.stdOpsPerSecond << '\n';
}

static void printSummaryLine(const SummaryResult &s)
{
    std::cout << std::left
              << std::setw(6) << s.capacity
              << std::setw(20) << s.workload
              << std::setw(6) << s.policy
              << "hit=" << std::right << std::fixed << std::setprecision(2)
              << std::setw(6) << (s.meanHitRate * 100.0) << "% +/-"
              << std::setw(5) << (s.stdHitRate * 100.0) << "%  "
              << "time=" << std::setw(6) << s.meanMilliseconds << " ms  "
              << "ops/s=" << std::setprecision(2) << std::setw(5)
              << (s.meanOpsPerSecond / 1e6) << "M  "
              << "evict=" << std::setprecision(0) << std::setw(6)
              << s.meanEvictions << '\n';
}

int main()
{
    const std::size_t capacities[] = {64, 256, 1024, 4096};
    const std::size_t capacityCount = sizeof(capacities) / sizeof(capacities[0]);

    const char *generalWorkloads[] = {
        "sequential",
        "random",
        "zipfian",
        "mixed_hot_scan",
        "mixed_phase_shift",
        "mixed_read_write"
    };
    const std::size_t workloadCount = sizeof(generalWorkloads) / sizeof(generalWorkloads[0]);

    const std::size_t operations = 50000;
    const std::size_t repetitions = 5;

    std::ofstream rawCsv("data/results/workload_results.csv");
    if (!rawCsv)
    {
        std::cerr << "Could not open data/results/workload_results.csv\n";
        return 1;
    }

    std::ofstream summaryCsv("data/results/benchmark_summary.csv");
    if (!summaryCsv)
    {
        std::cerr << "Could not open data/results/benchmark_summary.csv\n";
        return 1;
    }

    rawCsv << "policy,workload,operations,hits,hit_rate,elapsed_ms,"
              "operations_per_second,capacity,repetition,seed,read_ops,evictions\n";

    summaryCsv << "capacity,workload,policy,repetitions,operations,read_ops,"
                  "mean_hits,mean_evictions,mean_hit_rate,std_hit_rate,"
                  "mean_elapsed_ms,std_elapsed_ms,mean_ops_per_second,std_ops_per_second\n";

    std::cout << "Running LRU vs LFU benchmark (" << capacityCount
              << " capacities, " << (workloadCount + 1) << " workloads, "
              << repetitions << " repetitions)\n\n";

    for (std::size_t c = 0; c < capacityCount; ++c)
    {
        const std::size_t capacity = capacities[c];

        for (std::size_t w = 0; w < workloadCount; ++w)
        {
            const std::string workloadName = generalWorkloads[w];
            std::vector<RunResult> lruRuns, lfuRuns;
            lruRuns.reserve(repetitions);
            lfuRuns.reserve(repetitions);

            for (std::size_t rep = 1; rep <= repetitions; ++rep)
            {
                const std::uint32_t seed =
                    123456789u + static_cast<std::uint32_t>(rep) * 2654435761u +
                    static_cast<std::uint32_t>(w) * 10007u;

                const std::vector<BenchmarkOp> ops =
                    makeWorkload(workloadName, operations, seed);

                RunResult lruRes = runWorkload<LRUCache>("LRU", workloadName, ops, capacity, rep, seed);
                RunResult lfuRes = runWorkload<LFUCache>("LFU", workloadName, ops, capacity, rep, seed);

                writeRawRow(rawCsv, lruRes);
                writeRawRow(rawCsv, lfuRes);
                lruRuns.push_back(lruRes);
                lfuRuns.push_back(lfuRes);
            }

            const SummaryResult lruSummary = summarizeRuns(lruRuns);
            const SummaryResult lfuSummary = summarizeRuns(lfuRuns);
            writeSummaryRow(summaryCsv, lruSummary);
            writeSummaryRow(summaryCsv, lfuSummary);
            printSummaryLine(lruSummary);
            printSummaryLine(lfuSummary);
        }

        std::vector<RunResult> lruScanRuns, lfuScanRuns;
        lruScanRuns.reserve(repetitions);
        lfuScanRuns.reserve(repetitions);

        for (std::size_t rep = 1; rep <= repetitions; ++rep)
        {
            const std::uint32_t seed =
                987654321u + static_cast<std::uint32_t>(rep) * 2654435761u;

            const std::vector<BenchmarkOp> ops = makeScanResistanceOps(seed);

            RunResult lruRes = runScanResistance<LRUCache>("LRU", ops, capacity, rep, seed);
            RunResult lfuRes = runScanResistance<LFUCache>("LFU", ops, capacity, rep, seed);

            writeRawRow(rawCsv, lruRes);
            writeRawRow(rawCsv, lfuRes);
            lruScanRuns.push_back(lruRes);
            lfuScanRuns.push_back(lfuRes);
        }

        const SummaryResult lruScanSummary = summarizeRuns(lruScanRuns);
        const SummaryResult lfuScanSummary = summarizeRuns(lfuScanRuns);
        writeSummaryRow(summaryCsv, lruScanSummary);
        writeSummaryRow(summaryCsv, lfuScanSummary);
        printSummaryLine(lruScanSummary);
        printSummaryLine(lfuScanSummary);
        std::cout << '\n';
    }

    std::cout << "Raw CSV:     data/results/workload_results.csv\n";
    std::cout << "Summary CSV: data/results/benchmark_summary.csv\n";
    return 0;
}