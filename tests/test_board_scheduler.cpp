#include "board_scheduler.h"

#include <array>
#include <cstdio>

using namespace boothush::board;

// Independent, ordered full scan. Keep the reference free of nanosecond
// rounding, even at frequencies where two steps fit in a single nanosecond.
static int exercise(int count, bool high) {
    std::array<RationalClock, 41> clocks;
    BoardScheduler scheduler;
    constexpr uint64_t rates[] = {12500000, 1789773, 3579545, 4194304, 45158400, 3579545, 2400000000};
    for (int i = 0; i <= count; ++i) {
        const uint64_t hz = rates[i % 7];
        clocks[i] = {(high ? 4000000000ULL : 0ULL) * hz, hz};
        if (i != count / 2) scheduler.add(i, clocks[i]);
    }
    scheduler.start();
    const BoardScheduler::Master dynamic{count / 2, &clocks[count / 2]};
    for (unsigned step = 0; step < 12000; ++step) {
        const bool enabled = step % 31 < 21;
        if (count && step && step % 31 == 0) {
            // On reset release another master writes a new epoch, rounded
            // down to a cycle of the independently gated processor.
            const auto &peer = clocks[dynamic.id == 0 ? 1 : 0];
            clocks[dynamic.id].cycles = static_cast<uint64_t>(
                static_cast<__uint128_t>(peer.to_ns()) * dynamic.clock->hz / 1000000000ULL);
        }
        int expected = -1;
        for (int i = 0; i <= count; ++i) {
            if (!enabled && i == dynamic.id) continue;
            if (expected < 0 || static_cast<__uint128_t>(clocks[i].cycles) * clocks[expected].hz <
                    static_cast<__uint128_t>(clocks[expected].cycles) * clocks[i].hz) expected = i;
        }
        const auto selected = scheduler.next(enabled ? &dynamic : nullptr);
        if (selected.id != expected || selected.clock != (expected < 0 ? nullptr : &clocks[expected])) {
            std::fprintf(stderr, "size %d step %u expected %d got %d\n", count, step, expected, selected.id);
            return 1;
        }
        if (expected < 0) continue;
        if (expected != dynamic.id && scheduler.winner_ns() != clocks[expected].to_ns()) {
            std::fprintf(stderr, "cached clock mismatch at size %d step %u\n", count, step);
            return 1;
        }
        auto &clock = clocks[expected];
        clock.cycles += step % 11; // variable bus waits, including zero
        clock.cycles += 1 + step % 19;
        if (expected != dynamic.id) scheduler.refresh();
    }
    return 0;
}

int main() {
    RationalClock first{2, 2400000000}, second{1, 2400000000};
    BoardScheduler subnanosecond;
    subnanosecond.add(0, first);
    subnanosecond.add(1, second);
    subnanosecond.start();
    if (subnanosecond.next().id != 1) return 1;
    ++second.cycles;
    subnanosecond.refresh();
    if (subnanosecond.next().id != 0) return 1;
    // Absolute times beyond 64-bit ns storage must compare at full precision.
    // Both saturated entries share a key prefix but have unequal frequencies.
    RationalClock a{UINT64_MAX - 1, 7}, b{UINT64_MAX, 8};
    BoardScheduler late;
    late.add(10, a);
    late.add(17, b);
    late.start();
    if (late.next().id != 17 || late.winner_ns() != b.to_ns()) return 1;
    b.hz = 7;
    late.refresh();
    if (late.next().id != 10 || late.winner_ns() != a.to_ns()) return 1;
    for (int n : {0, 1, 2, 3, 7, 8, 15, 16, 17, 31, 32, 40})
        if (exercise(n, false) || exercise(n, true)) return 1;
    return 0;
}
