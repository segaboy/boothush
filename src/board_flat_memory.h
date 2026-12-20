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
    void init(const Windows &windows, Banks &banks, uint64_t *writes = nullptr) {
        writes_ = writes;
        ranges_.clear();
        first_in_page_.clear();
        if constexpr (std::endian::native != std::endian::little) return;

        // Check the entire decoder, including devices that are never cached.
        // A fast path must not change which window wins a bus transaction.
        constexpr uint64_t space = uint64_t{1} << 32;
        for (const auto &w : windows) {
            if (w.base >= space || !w.size || w.size > space - w.base) return;
        }
        for (const auto &w : windows) {
            if (!w.allow_read || w.wait_states ||
                !w.via_id.empty() || !w.byte_lane.empty() || w.target_offset ||
                w.bank_register || w.bank_size || w.bank_count || w.master_endian_registers ||
                w.cartridge != decltype(w.cartridge)::None) continue;
            auto it = banks.find(w.target_id);
            if (it == banks.end()) continue;
            MemoryBank &bank = it->second;
            // Byte-only mirrors can wrap in one masked lookup. A wider bus
            // may straddle the mirror and still needs per-lane decoding.
            if (w.alias_mask && (w.width_mask != 1 || w.alias_mask >= space)) continue;
            const uint64_t span = w.alias_mask ? w.alias_mask + 1 : w.size;
            if (span > bank.usable_bytes || span > bank.data.size()) continue;
            for (const auto &other : windows) {
                if (&other != &w && w.base < other.base + other.size && other.base < w.base + w.size) {
                    ranges_.clear();
                    return;
                }
            }
            ranges_.push_back({static_cast<uint32_t>(w.base), w.base + w.size, &bank,
                               w.alias_mask ? static_cast<uint32_t>(w.alias_mask) : UINT32_MAX,
                               w.width_mask, w.allow_write && !bank.read_only});
        }
        // On wide maps use the high address byte to skip unrelated banks.
        // Several windows may share a page and input order is unrestricted.
        // Start at the first range touching the page and preserve all bounds checks.
        if (ranges_.size() > 3) {
            first_in_page_.assign(256, ranges_.size());
            for (size_t i = 0; i < ranges_.size(); ++i) {
                const auto &range = ranges_[i];
                for (size_t page = range.base >> 24; page <= ((range.end - 1) >> 24); ++page)
                    if (first_in_page_[page] == ranges_.size()) first_in_page_[page] = i;
            }
        }
    }

    bool read(uint32_t addr, uint8_t width, uint32_t &val, bool big_endian = false) const {
        const auto *range = find(addr, width);
        if (!range) return false;
        auto &bank = *range->bank;
        const auto offset = (addr - range->base) & range->mask;
        const auto *src = bank.data.data() + offset;
        // Fixed-size copies also implement the bus's unaligned byte ordering.
        if (width == 4) {
            std::memcpy(&val, src, 4);
            if (big_endian)
                val = val >> 24 | (val >> 8 & 0xff00u) | (val << 8 & 0xff0000u) | val << 24;
        }
        else if (width == 1) val = *src;
        else {
            uint16_t half;
            std::memcpy(&half, src, 2);
            val = big_endian ? static_cast<uint16_t>((half >> 8) | (half << 8)) : half;
        }
        mark_bank_read(bank, offset, width);
        return true;
    }

    bool write(uint32_t addr, uint8_t width, uint32_t val) const {
        const auto *range = find(addr, width);
        if (!range || !range->writable) return false;
        auto &bank = *range->bank;
        const auto offset = (addr - range->base) & range->mask;
        auto *dst = bank.data.data() + offset;
        if (width == 4) std::memcpy(dst, &val, 4);
        else if (width == 1) *dst = static_cast<uint8_t>(val);
        else std::memcpy(dst, &val, 2);
        if (writes_) ++*writes_;
        mark_bank_write(bank, offset, width);
        return true;
    }

    void set_writes(uint64_t *w) { writes_ = w; }

private:
    struct Range {
        uint32_t base;
        uint64_t end;
        MemoryBank *bank;
        uint32_t mask;
        uint8_t widths;
        bool writable;
    };
    std::vector<Range> ranges_;
    std::vector<size_t> first_in_page_;
    uint64_t *writes_ = nullptr;

    const Range *find(uint32_t addr, uint8_t width) const {
        if (width != 4 && width != 1 && width != 2) return nullptr;
        const auto first = first_in_page_.empty() ? 0 : first_in_page_[addr >> 24];
        for (size_t i = first; i < ranges_.size(); ++i) {
            const auto &range = ranges_[i];
            if (addr >= range.base && uint64_t{addr} + width <= range.end &&
                (range.widths & width)) return &range;
        }
        return nullptr;
    }
};

} // namespace boothush::board
