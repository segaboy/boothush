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
        winners_.assign(2 * leaves_, nullptr);
        for (size_t i = 0; i < masters_.size(); ++i) winners_[leaves_ + i] = &masters_[i];
        for (size_t i = leaves_ - 1; i; --i) update(i);
    }

    Master next(const Master *dynamic = nullptr) const {
        const auto *winner = winners_[1];
        if (!winner) return dynamic ? *dynamic : Master{-1, nullptr};
        if (dynamic) {
            const bool precedes = dynamic->id < winner->id
                ? !RationalClock::less(*winner->clock, *dynamic->clock)
                : RationalClock::less(*dynamic->clock, *winner->clock);
            if (precedes) return *dynamic;
        }
        return *winner;
    }

    void refresh() {
        // Recompute only the path from the last winning leaf to the root.
        size_t leaf = leaves_ + (winners_[1] - masters_.data());
        for (size_t i = leaf / 2; i; i /= 2) update(i);
    }

private:
    std::vector<Master> masters_;
    std::vector<const Master *> winners_;
    size_t leaves_ = 0;

    void update(size_t i) {
        const auto *left = winners_[2 * i];
        const auto *right = winners_[2 * i + 1];
        // Occupied leaves are a prefix, so a right child always has a left.
        winners_[i] = right && RationalClock::less(*right->clock, *left->clock) ? right : left;
    }
};

} // namespace boothush::board
