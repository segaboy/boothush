#pragma once

#include <algorithm>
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
        size_t index = 0;
    };

    // Append in bus arbitration order. Lower IDs win equal rational times.
    // Returns the index for refresh().
    size_t add(int id, const RationalClock &clock) {
        masters_.push_back({id, &clock, masters_.size()});
        return masters_.size() - 1;
    }

    void start() {
        leaves_ = std::bit_ceil(masters_.size());
        winners_.assign(2 * leaves_, empty);
        bits_ = std::bit_width(leaves_ - 1);
        mask_ = leaves_ - 1;
        scaled_ = prepare_scales();
        for (size_t i = 0; i < masters_.size(); ++i)
            winners_[leaves_ + i] = scaled_ ? scaled_key(i) : key(i);
        for (size_t i = leaves_ - 1; i; --i)
            winners_[i] = scaled_ ? std::min(winners_[i*2], winners_[i*2+1])
                                  : earlier(winners_[i*2], winners_[i*2+1]);
    }

    Master next(const Master *dynamic = nullptr) const {
        if (winners_[1] == empty) return dynamic ? *dynamic : Master{-1, nullptr, 0};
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
        if (scaled_) return epoch_ns_ + (winners_[1] >> (bits_ + fractional_bits));
        const auto ns = winners_[1] >> bits_;
        if (ns < (empty >> bits_) - 1 || winners_[1] == empty) return ns;
        return masters_[winners_[1] & mask_].clock->to_ns();
    }

    // The winner was dispatched and its clock moved on.
    void refresh() { refresh(winners_[1] & mask_); }

    // Any clock changed, also backwards.
    void refresh(size_t index) {
        if (scaled_) {
            const auto &clock = *masters_[index].clock;
            const auto &scale = scales_[index];
            if (clock.hz != scale.hz || clock.cycles < scale.epoch ||
                clock.cycles - scale.epoch > scale.limit) {
                start();
                return;
            }
            uint64_t value = scaled_key(index);
            size_t i = leaves_ + index;
            while (i > 1) {
                winners_[i] = value;
                value = std::min(value, winners_[i ^ 1]);
                i >>= 1;
            }
            winners_[1] = value;
            return;
        }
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
    // The high bits sort by time. Low bits index the leaf, so equal times
    // still follow bus arbitration order.
    static constexpr uint64_t empty = UINT64_MAX;
    std::vector<Master> masters_;
    std::vector<uint64_t> winners_;
    size_t leaves_ = 0, mask_ = 0;
    unsigned bits_ = 0;

    // For distinct times a/h and b/k the separation is at least 1/(h*k)
    // seconds. If all rate products fit in one second of these units, no
    // unequal pair can collapse to one key. Comparisons at every tournament
    // level then reduce to integer min, even for sub-nanosecond differences.
    static constexpr unsigned fractional_bits = 23;
    static constexpr uint64_t unit = 1000000000ULL << fractional_bits;
    struct Scale { uint64_t hz, epoch, limit, whole, fraction; };
    std::vector<Scale> scales_;
    uint64_t epoch_ns_ = 0;
    bool scaled_ = false;

    bool prepare_scales() {
        if (masters_.empty() || bits_ > 6) return false;
        uint64_t seconds = UINT64_MAX, fastest = 0;
        for (const auto &m : masters_) {
            if (m.clock->hz > UINT32_MAX) return false;
            if (m.clock->hz * fastest > unit) return false;
            fastest = std::max(fastest, m.clock->hz);
            seconds = std::min(seconds, m.clock->cycles / m.clock->hz);
        }
        // All leaves use a common whole-second origin. Rebuild on rate
        // changes or when the winner leaves the representable time window.
        epoch_ns_ = seconds * 1000000000ULL;
        scales_.resize(masters_.size());
        for (size_t i = 0; i < masters_.size(); ++i) {
            const auto &clock = *masters_[i].clock;
            const auto hz = clock.hz;
            const auto epoch = hz * seconds;
            // Round unit/hz up in Q64. The error after n cycles is less
            // than n/2^64. Bounding n*hz below 2^64 keeps this under 1/hz,
            // so it cannot carry a non-integral result across an integer.
            // The other bound keeps the packed time below the empty key.
            const auto limit = std::min((empty >> bits_) / unit * hz, UINT64_MAX / hz);
            if (clock.cycles - epoch > limit) return false;
            const auto reciprocal = ((static_cast<__uint128_t>(unit) << 64) + hz - 1) / hz;
            scales_[i] = {hz, epoch, limit, static_cast<uint64_t>(reciprocal >> 64),
                          static_cast<uint64_t>(reciprocal)};
        }
        return true;
    }

    uint64_t scaled_key(size_t index) const {
        const auto &s = scales_[index];
        const uint64_t n = masters_[index].clock->cycles - s.epoch;
        const uint64_t t = n * s.whole + uint64_t(static_cast<__uint128_t>(n) * s.fraction >> 64);
        return t << bits_ | index;
    }

    // For larger boards, high rates or widely separated clocks, cache
    // floor(ns) and break ties (including saturation) by exact products.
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
