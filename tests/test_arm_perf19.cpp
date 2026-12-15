#include "board_arm.h"
#include "board_scheduler.h"

#include <array>
#include <bit>
#include <cstdio>

using namespace boothush::board;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed at %d\n", __LINE__); return 1; } } while (0)

// Compare each dispatch against an independent ordered rational scan.
// Cover ordinary dispatch, multiple epoch changes, a frequency change,
// clocks near the fixed-point separation bound, and exact ties.
static int clocks() {
    constexpr uint64_t rates[] = {93750000, 45158400, 23011361, 21477272, 12500000, 1789773};
    std::array<RationalClock, 64> clocks{};
    BoardScheduler scheduler;
    for (unsigned i = 0; i < clocks.size(); ++i) {
        uint64_t hz = i < 6 ? rates[i] : 1000000 + i;
        clocks[i] = {4000000000ULL * hz, hz};
        scheduler.add(i, clocks[i]);
    }
    scheduler.start();
    for (unsigned step = 0; step < 16000; ++step) {
        int expected = 0;
        for (int i = 1; i < 64; ++i) {
            if (static_cast<__uint128_t>(clocks[i].cycles) * clocks[expected].hz <
                static_cast<__uint128_t>(clocks[expected].cycles) * clocks[i].hz)
                expected = i;
        }
        auto &clock = clocks[expected];
        CHECK(scheduler.next().id == expected);
        CHECK(scheduler.winner_ns() == clock.to_ns());
        if (step == 6000 || step == 12000) {
            // A supported new rate, then one that requires rational fallback.
            const uint64_t hz = step == 6000 ? 4194304 : 2400000000;
            clock.cycles = static_cast<uint64_t>(static_cast<__uint128_t>(clock.cycles) * hz / clock.hz);
            clock.hz = hz;
        }
        clock.cycles += clock.hz + (step % 23);
        scheduler.refresh();
    }
    RationalClock a{1, 89999999}, b{1, 90000000};
    BoardScheduler close;
    close.add(0, a);
    close.add(1, b);
    close.start();
    CHECK(a.to_ns() == b.to_ns());
    CHECK(close.next().id == 1);
    b.cycles = b.hz;
    close.refresh();
    CHECK(close.next().id == 0);
    a.cycles = a.hz;
    close.refresh();
    CHECK(close.next().id == 0 && close.winner_ns() == 1000000000);
    a = {UINT64_MAX - 1, 1};
    b = {UINT64_MAX, 1};
    close.start();
    a.cycles = 0;
    close.refresh();
    CHECK(close.next().id == 0 && close.winner_ns() == 0);
    return 0;
}

static int blocks() {
    CpuArm32 cpu;
    std::array<uint32_t, 16> values{}, addresses{};
    uint32_t op = 0;
    unsigned count = 0;
    cpu.read32 = [&](uint32_t addr) {
        if (!addr) return op;
        addresses.at(count++) = addr;
        return addr + 3;
    };
    cpu.write32 = [&](uint32_t addr, uint32_t value) {
        addresses.at(count) = addr;
        values.at(count++) = value;
    };
    for (unsigned mask = 1; mask <= 0xffffu; ++mask) {
        for (bool load : {false, true}) {
            cpu.reset();
            for (unsigned i = 0; i < 15; ++i) cpu.r[i] = i * 128;
            const auto before = cpu.r;
            count = 0;
            op = (load ? 0xe89d0000u : 0xe88d0000u) | mask; // LDMIA or STMIA sp
            unsigned cycles = 2u + std::popcount(mask);
            CHECK(cpu.step() == cycles && cpu.cycles == cycles && cpu.instructions == 1);
            unsigned word = 0;
            for (unsigned reg = 0; reg < 16; ++reg) {
                uint32_t expected = reg == 15 ? 4u : before[reg];
                if (mask & (1u << reg)) {
                    const auto addr = before[13] + 4 * word;
                    CHECK(addresses.at(word) == addr);
                    if (load) expected = reg == 15 ? addr : addr + 3;
                    else CHECK(values.at(word) == (reg == 15 ? 12u : before[reg]));
                    ++word;
                }
                CHECK(cpu.r[reg] == expected);
            }
            CHECK(word == count);
        }
    }
    return 0;
}

int main() { return clocks() || blocks(); }
