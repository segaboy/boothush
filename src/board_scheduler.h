#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace boothush::board {

struct RationalClock {
    uint64_t cycles = 0;
    uint64_t hz = 1;

    uint64_t to_ns() const {
        if (cycles <= UINT64_MAX / 1000000000ULL) return (cycles * 1000000000ULL) / hz;
        __uint128_t num = static_cast<__uint128_t>(cycles) * 1000000000ULL;
        return static_cast<uint64_t>(num / hz);
    }

    static bool less(const RationalClock &a, const RationalClock &b) {
        return static_cast<__uint128_t>(a.cycles) * b.hz < static_cast<__uint128_t>(b.cycles) * a.hz;
    }
};

// A stable tournament over independent clocks. Once started, only the winner
// can change until refresh(). A master whose clock can be changed by another
// processor (the SH-4 reset controller) is considered separately at dispatch.
class BoardScheduler {
public:
    struct Master {
        int id;
        const RationalClock *clock;
    };

    // Append in bus arbitration order. Lower IDs win equal rational times.
    void add(int id, const RationalClock &clock) { masters_.push_back({id, &clock}); }

    void start() {
        leaves_ = std::bit_ceil(masters_.size());
        winners_.assign(2 * leaves_, empty);
        bits_ = std::bit_width(leaves_ - 1);
        mask_ = leaves_ - 1;
        for (size_t i = 0; i < masters_.size(); ++i) winners_[leaves_ + i] = key(i);
        for (size_t i = leaves_ - 1; i; --i)
            winners_[i] = earlier(winners_[i*2], winners_[i*2+1]);
    }

    Master next(const Master *dynamic = nullptr) const {
        if (winners_[1] == empty) return dynamic ? *dynamic : Master{-1, nullptr};
        const auto &winner = masters_[winners_[1] & mask_];
        if (dynamic) {
            const bool precedes = dynamic->id < winner.id
                ? !RationalClock::less(*winner.clock, *dynamic->clock)
                : RationalClock::less(*dynamic->clock, *winner.clock);
            if (precedes) return *dynamic;
        }
        return winner;
    }

    // The root is an exact nanosecond value except for saturated keys.
    uint64_t winner_ns() const {
        const auto ns = winners_[1] >> bits_;
        if (ns < (empty >> bits_) - 1 || winners_[1] == empty) return ns;
        return masters_[winners_[1] & mask_].clock->to_ns();
    }

    void refresh() {
        const auto index = winners_[1] & mask_;
        uint64_t value = key(index);
        size_t i = leaves_ + index;
        while (i > 1) {
            winners_[i] = value;
            value = earlier(value, winners_[i ^ 1]);
            i >>= 1;
        }
        winners_[1] = value;
    }

private:
    // The high bits sort by floor(time in ns), the low bits index the leaf.
    // Caching the time once avoids chasing two clock pointers and multiplying
    // two 128-bit products at every level of the tournament. A tie inside
    // one ns (including any saturated key) still uses exact rational order.
    static constexpr uint64_t empty = UINT64_MAX;
    std::vector<Master> masters_;
    std::vector<uint64_t> winners_;
    size_t leaves_ = 0, mask_ = 0;
    unsigned bits_ = 0;

    uint64_t key(size_t index) const {
        const auto &clock = *masters_[index].clock;
        const auto limit = (empty >> bits_) - 1;
        uint64_t ns;
        if (clock.cycles <= UINT64_MAX / 1000000000ULL) {
            ns = (clock.cycles * 1000000000ULL) / clock.hz;
            if (ns > limit) ns = limit;
        } else {
            const auto wide = static_cast<__uint128_t>(clock.cycles) * 1000000000ULL / clock.hz;
            ns = wide < limit ? static_cast<uint64_t>(wide) : limit;
        }
        return (ns << bits_) | index;
    }

    uint64_t earlier(uint64_t a, uint64_t b) const {
        if ((a ^ b) > mask_ || a == empty) return a < b ? a : b;
        const auto left = a < b ? a : b, right = a < b ? b : a;
        return RationalClock::less(*masters_[right & mask_].clock, *masters_[left & mask_].clock)
            ? right : left;
    }
};

} // namespace boothush::board
