#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace boothush::board {

// One sampled tag pair represents a single in-flight request. Observe only
// at publication, so several replies between publications count once.
struct ActivityField {
    const uint8_t *bytes = nullptr;
    unsigned width = 0;
    uint32_t value() const {
        uint32_t v = 0;
        for (unsigned i = 0; i < width; ++i) v |= uint32_t(bytes[i]) << (8*i);
        return v;
    }
};

struct JobActivity {
    bool monitored = false, pending = false;
    uint64_t changes = 0, last_reply_ns = 0, pending_since_ns = 0;
};

struct JobProbe {
    ActivityField request, reply;
    uint32_t last_tag = 0;
    JobActivity state;
    uint32_t tag_mask = 0xffffffffu;
    void sample(uint64_t now) {
        const auto tag = reply.value() & tag_mask;
        const bool pending = (request.value() & tag_mask) != tag;
        // A packed mailbox may briefly clear the reply while working.
        // Only a matching phase constitutes a new packed reply.
        if (tag != (last_tag & tag_mask) && (!pending || tag_mask == 0xffffffffu)) {
            last_tag = tag;
            ++state.changes;
            state.last_reply_ns = now;
        }
        if (pending && !state.pending) state.pending_since_ns = now;
        state.monitored = true;
        state.pending = pending;
    }
};

struct ChipActivity {
    std::string id, role, backend;
    uint64_t hz = 0;
    bool disabled = false, implemented = false;
};

struct GpuActivity {
    bool present = false, pending = false;
    uint64_t submitted = 0, completed = 0, aborted = 0;
    uint64_t triangles = 0, rectangles = 0, pixels = 0, texture_bytes = 0;
    bool dreamcast = false;
    uint64_t pvr_commands = 0, pvr_pixels = 0;
    bool saturn = false;
    uint64_t vdp1_sprites = 0;
    bool sega32x = false;
    uint64_t overlay_swaps = 0;
    bool ta = false;
    uint64_t ta_triangles = 0, ta_pixels = 0, ta_tiles = 0, ta_texture_reads = 0;
    bool pce_mixed = false;
    uint16_t scroll_x = 0, scroll_y = 0;
    uint64_t vdc_writes = 0, vce_writes = 0, vdp_ctrl_writes = 0, vdp_data_writes = 0;
    // The PS1's motion decoder at work. All but the squares are bytes.
    bool movie = false;
    uint64_t squares = 0, codes = 0, decoded = 0, uploaded = 0;
};

// Classify completed dispatches by their instruction address. A zero end
// means that this processor did not opt into idle-loop profiling.
struct IdleProfile {
    uint64_t begin = 0, end = 0;
    uint64_t idle = 0, other = 0;
    void account(uint32_t pc, uint64_t elapsed) {
        (pc >= begin && pc < end ? idle : other) += elapsed;
    }
};

// Immutable by convention after publication. Counts are cumulative since
// boot. Cycles include waits and polling, writes exclude read-only polling.
struct CpuActivity {
    std::string id;
    uint64_t hz = 0, cycles = 0, writes = 0, changes = 0;
    bool probed = false;
    JobActivity job{};
    bool command_driven = false; // changes counts commands, cycles is a parent-clock subset
    IdleProfile profile{};
};

struct BankActivity {
    std::string id;
    uint64_t capacity = 0, populated = 0, loaded = 0, written = 0;
    uint64_t reads = 0, writes = 0;
    uint64_t read_end = 0, write_end = 0;
    bool read_end_known = true;
    uint64_t read_bytes = 0, written_bytes = 0;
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
    uint64_t publications = 0, last_interval_ns = 0;
    GpuActivity gpu;
    std::vector<ChipActivity> roster;
    uint32_t phase = 0, simulation = 0;
};

} // namespace boothush::board
