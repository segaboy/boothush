#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace boothush::board {

// Immutable by convention after publication. Counts are cumulative since
// boot. Cycles include waits and polling, writes exclude read-only polling.
struct CpuActivity {
    std::string id;
    uint64_t hz = 0, cycles = 0, writes = 0, changes = 0;
    bool probed = false;
};

struct BankActivity {
    std::string id;
    uint64_t capacity = 0, populated = 0, loaded = 0, written = 0;
    uint64_t reads = 0, writes = 0;
    uint64_t read_end = 0, write_end = 0;
    bool read_end_known = true;
};

// The owner keeps the backing memory stable. Observe the final bytes in a
// frame without making a transaction, advancing a device or consuming input.
struct ActivityProbe {
    const uint8_t *bytes = nullptr;
    std::vector<uint8_t> previous;
    uint64_t changes = 0;

    void sample() {
        if (!std::equal(previous.begin(), previous.end(), bytes)) {
            std::copy_n(bytes, previous.size(), previous.begin());
            ++changes;
        }
    }
};

struct ActivityFrame {
    uint64_t time_ns = 0;
    std::vector<CpuActivity> cpus;
    std::vector<BankActivity> banks;
};

} // namespace boothush::board
