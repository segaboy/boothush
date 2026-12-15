#pragma once

#include "board_memory.h"

#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

namespace boothush::board {

// Bind to plain memory only after the master map and banks are
// finalized. The bank storage remains shared with other masters and overlays.
// A miss has no side effects. The normal bus must handle it, including faults.
struct FlatMemory {
    template<class Windows, class Banks>
    void init(const Windows &windows, Banks &banks) {
        ranges_.clear();
        if constexpr (std::endian::native != std::endian::little) return;

        // Check the entire decoder, including devices that are never cached.
        // A fast path must not change which window wins a bus transaction.
        constexpr uint64_t space = uint64_t{1} << 32;
        for (const auto &w : windows) {
            if (w.base >= space || !w.size || w.size > space - w.base) return;
        }
        for (const auto &w : windows) {
            if (!w.allow_read || !w.allow_write || w.wait_states ||
                !w.via_id.empty() || !w.byte_lane.empty() || w.alias_mask || w.target_offset ||
                w.bank_register || w.bank_size || w.bank_count || w.master_endian_registers ||
                w.cartridge != decltype(w.cartridge)::None) continue;
            auto it = banks.find(w.target_id);
            if (it == banks.end()) continue;
            MemoryBank &bank = it->second;
            if (bank.read_only || w.size > bank.usable_bytes || w.size > bank.data.size()) continue;
            for (const auto &other : windows) {
                if (&other != &w && w.base < other.base + other.size && other.base < w.base + w.size) {
                    ranges_.clear();
                    return;
                }
            }
            ranges_.push_back({static_cast<uint32_t>(w.base), w.base + w.size, &bank, w.width_mask});
        }
    }

    bool read(uint32_t addr, uint8_t width, uint32_t &val) const {
        const auto *range = find(addr, width);
        if (!range) return false;
        auto &bank = *range->bank;
        const auto *src = bank.data.data() + (addr - range->base);
        // Fixed-size copies also implement the bus's unaligned byte ordering.
        if (width == 4) std::memcpy(&val, src, 4);
        else if (width == 1) val = *src;
        else {
            uint16_t half;
            std::memcpy(&half, src, 2);
            val = half;
        }
        mark_bank_read(bank);
        return true;
    }

    bool write(uint32_t addr, uint8_t width, uint32_t val) const {
        const auto *range = find(addr, width);
        if (!range) return false;
        auto &bank = *range->bank;
        const auto offset = addr - range->base;
        auto *dst = bank.data.data() + offset;
        if (width == 4) std::memcpy(dst, &val, 4);
        else if (width == 1) *dst = static_cast<uint8_t>(val);
        else std::memcpy(dst, &val, 2);
        mark_bank_write(bank, offset, width);
        return true;
    }

private:
    struct Range {
        uint32_t base;
        uint64_t end;
        MemoryBank *bank;
        uint8_t widths;
    };
    std::vector<Range> ranges_;

    const Range *find(uint32_t addr, uint8_t width) const {
        if (width != 4 && width != 1 && width != 2) return nullptr;
        for (const auto &range : ranges_) {
            if (addr >= range.base && uint64_t{addr} + width <= range.end &&
                (range.widths & width)) return &range;
        }
        return nullptr;
    }
};

} // namespace boothush::board
